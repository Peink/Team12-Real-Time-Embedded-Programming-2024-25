"""Local lock events, alarm history and authenticated live notifications."""

import asyncio
import hashlib
import json
import logging
import os
import secrets
import socket
import sqlite3
import time
from collections import deque
from contextlib import contextmanager

from aiohttp import web

from captures import CaptureSource
from history import History, now_ms

DEVICE = "__Host-team12-push"
WINDOW = 60
THRESHOLD = 3
MAX_ID = 2**63 - 1


class Attempts:
    """Keep PIN and fingerprint verification independent of viewer logins."""

    def __init__(self):
        self.failed = {kind: deque(maxlen=THRESHOLD) for kind in ("pin", "finger")}
        self.allowed_at = dict.fromkeys(self.failed, 0)

    def receive(self, packet, now):
        if packet not in (b"pin_fail", b"finger_fail", b"pin_ok", b"finger_ok"):
            return None
        kind, outcome = packet.decode("ascii").split("_")
        failures = self.failed[kind]
        if outcome == "ok":
            failures.clear()
            return None
        if now < self.allowed_at[kind]:
            return None
        failures.append(now)
        if len(failures) == THRESHOLD and now - failures[0] <= WINDOW:
            failures.clear()
            self.allowed_at[kind] = now + WINDOW
            return kind
        return None


@contextmanager
def listen(path, receive):
    """A private, one-way Unix datagram socket. The lock never awaits a reply."""
    if os.name != "posix":
        yield  # Non-device development hosts have no Linux lock service.
        return
    loop = asyncio.get_running_loop()
    with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as sock:
        sock.setblocking(False)
        if path.is_socket():
            # Recover after a crash without displacing a running listener.
            with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as probe:
                try:
                    probe.connect(str(path))
                except ConnectionRefusedError:
                    path.unlink()
                else:
                    raise OSError("The device socket is already in use")
        sock.bind(str(path))
        inode = path.stat().st_ino
        try:
            path.chmod(0o600)

            def read():
                try:
                    receive(sock.recv(32))
                except BlockingIOError:
                    pass

            loop.add_reader(sock, read)
            yield
        finally:
            loop.remove_reader(sock)
            if path.is_socket() and path.stat().st_ino == inode:
                path.unlink()


def _device(request):
    token = request.cookies.get(DEVICE)
    return hashlib.sha256(token.encode()).hexdigest() if token else None


def _clear_device(response):
    response.set_cookie(DEVICE, "", max_age=0, secure=True, httponly=True, samesite="Strict")


async def revoke(request, response, alerts, state):
    """Also honor explicit logout after a restart in live-only mode."""
    if device := _device(request):
        if alerts:
            await asyncio.to_thread(alerts.history.unsubscribe, device)
        elif state and (state / "alerts.sqlite3").is_file():
            history = await asyncio.to_thread(History, state)
            await asyncio.to_thread(history.unsubscribe, device)
        _clear_device(response)


def _number(value, maximum=MAX_ID):
    if not value.isascii() or not value.isdecimal() or len(value) > 19 or not 1 <= int(value) <= maximum:
        raise web.HTTPBadRequest()
    return int(value)


class Alerts:
    def __init__(self, folder, video_endpoint, command_endpoint, quality=80, contact=None):
        self.history = History(folder)
        self.push = None
        if contact:
            from push import Push
            self.push = Push(folder, contact)
        self.path = folder / "device.sock"
        self.attempts = Attempts()
        self.pending = asyncio.Queue(maxsize=16)
        self.listeners = set()
        self.deliveries = set()
        self.capture = CaptureSource(video_endpoint, command_endpoint, quality, self._capture)

    def _capture(self, jpeg):
        self.loop.call_soon_threadsafe(self._queue, "proximity", jpeg)

    def device_event(self, packet):
        kind = self.attempts.receive(packet, time.monotonic())
        if kind:
            self._queue(kind, None)

    def _queue(self, kind, jpeg):
        stamp = now_ms()
        # Delivery must still be attempted when photo encoding or storage fails.
        if self.push and kind != "proximity":
            item = dict(kind=kind, count=THRESHOLD, created_ms=stamp)
            task = asyncio.create_task(self._notify(item))
            self.deliveries.add(task)
            task.add_done_callback(self.deliveries.discard)
        try:
            self.pending.put_nowait((kind, stamp, jpeg))
        except asyncio.QueueFull:
            logging.warning("Alarm queue full")

    async def _record(self, kind, stamp, jpeg):
        count = 1 if kind == "proximity" else THRESHOLD
        if kind != "proximity" and 0 <= now_ms() - stamp < 1000:
            try:
                jpeg = await asyncio.to_thread(self.capture.snapshot)
            except (ValueError, OSError):
                logging.warning("No image for verification alert")
        item = await asyncio.to_thread(self.history.record, kind, stamp, count, jpeg)
        data = f"event: alert\ndata: {json.dumps(item)}\n\n".encode()
        for queue in self.listeners:
            if queue.full():
                queue.get_nowait()
            queue.put_nowait(data)

    async def _notify(self, item):
        try:
            await self.push.notify(self.history, item)
        except sqlite3.Error:
            logging.warning("Cannot read push subscriptions")

    async def _run(self):
        while True:
            try:
                args = await asyncio.wait_for(self.pending.get(), 3600)
            except TimeoutError:
                try:
                    await asyncio.to_thread(self.history.prune)
                except sqlite3.Error:
                    logging.warning("Cannot prune alarm history")
                continue
            try:
                await self._record(*args)
            except (OSError, sqlite3.Error):
                logging.warning("Cannot save alarm history")
            finally:
                self.pending.task_done()

    async def lifecycle(self, app):
        self.loop = asyncio.get_running_loop()
        with listen(self.path, self.device_event):
            self.capture.start()
            worker = asyncio.create_task(self._run())
            try:
                yield
            finally:
                await asyncio.to_thread(self.capture.stop)
                await asyncio.sleep(0)  # Drain callbacks posted by the capture thread.
                await self.pending.join()
                worker.cancel()
                for task in self.deliveries:
                    task.cancel()
                await asyncio.gather(worker, *self.deliveries, return_exceptions=True)

    async def shutdown(self, app):
        for queue in self.listeners:
            if queue.full():
                queue.get_nowait()
            queue.put_nowait(None)

    async def page(self, request):
        before = _number(request.query.get("before", str(MAX_ID)))
        limit = _number(request.query.get("limit", "10"), 30)
        return web.json_response(await asyncio.to_thread(self.history.page, before, limit))

    async def image(self, request):
        jpeg = await asyncio.to_thread(self.history.image, _number(request.match_info["id"]))
        if jpeg is None:
            raise web.HTTPNotFound()
        return web.Response(body=jpeg, content_type="image/jpeg")

    async def events(self, request):
        if len(self.listeners) >= 16:
            raise web.HTTPServiceUnavailable()
        response = web.StreamResponse(headers={"Content-Type": "text/event-stream"})
        queue = asyncio.Queue(maxsize=8)
        self.listeners.add(queue)
        try:
            await response.prepare(request)
            await response.write(b": connected\n\n")
            heartbeat = time.monotonic() + 10
            while request.transport and self.authorized(request):
                try:
                    data = await asyncio.wait_for(queue.get(), .5)
                except TimeoutError:
                    if time.monotonic() < heartbeat:
                        continue
                    data = b": ping\n\n"
                if data is None or not self.authorized(request):
                    break
                await asyncio.wait_for(response.write(data), 3)
                heartbeat = time.monotonic() + 10
        except (ConnectionError, TimeoutError):
            pass
        finally:
            self.listeners.discard(queue)
        return response

    async def config(self, request):
        device = _device(request)
        subscribed = bool(device and await asyncio.to_thread(self.history.subscribed, device))
        return web.json_response(dict(enabled=bool(self.push), subscribed=subscribed,
                                      public_key=self.push.public_key if self.push else None))

    async def configure(self, request):
        try:
            data = json.loads(await request.read())
            if not isinstance(data, dict) or not isinstance(data.get("endpoint"), str):
                raise ValueError()
            endpoint = data["endpoint"]
            endpoint.encode()
            response = web.Response(status=204)
            if request.path == "/api/push/unsubscribe":
                await asyncio.to_thread(self.history.unsubscribe, _device(request))
                _clear_device(response)
                return response
            if not self.push:
                raise web.HTTPServiceUnavailable()
            from push import validate
            keys = validate(endpoint, data.get("keys"))
        except (ValueError, RecursionError):
            raise web.HTTPBadRequest() from None
        token = request.cookies.get(DEVICE) or secrets.token_urlsafe(32)
        device = hashlib.sha256(token.encode()).hexdigest()
        if not await asyncio.to_thread(self.history.subscribe, device, endpoint, keys):
            raise web.HTTPServiceUnavailable()
        if not self.authorized(request):
            await asyncio.to_thread(self.history.unsubscribe, device, endpoint)
            raise web.HTTPUnauthorized()
        response.set_cookie(DEVICE, token, secure=True, httponly=True, samesite="Strict",
                            max_age=365 * 86400)
        return response

    def install(self, app, authorized):
        self.authorized = authorized

        def private(handler):
            async def check(request):
                if not authorized(request):
                    raise web.HTTPUnauthorized()
                return await handler(request)
            return check

        app.cleanup_ctx.append(self.lifecycle)
        app.on_shutdown.append(self.shutdown)
        app.router.add_get("/api/alerts", private(self.page))
        app.router.add_get("/api/alerts/{id}/image", private(self.image))
        app.router.add_get("/api/events", private(self.events), allow_head=False)
        app.router.add_get("/api/push", private(self.config))
        app.router.add_post("/api/push/subscribe", private(self.configure))
        app.router.add_post("/api/push/unsubscribe", private(self.configure))
