"""Read-only HTTPS viewer and optional alarm archive for the Team 12 door lock."""

import argparse
import asyncio
import getpass
import ipaddress
import json
import secrets
import sqlite3
import time
from pathlib import Path

from aiohttp import WSMsgType, web

from alerts import Alerts, revoke
from settings import Settings, initialize, tls_context
from video import VideoSource

COOKIE = "__Host-team12"
LIFETIME = 1800
MAX_VIEWERS = 4
STATIC = Path(__file__).resolve().parent / "static"


def allowed(settings: Settings, peer: str) -> bool:
    try:
        return ipaddress.IPv4Address(peer) in settings.lan.network
    except ipaddress.AddressValueError:
        return False


def authority(request):
    transport = request.transport
    if transport is None:
        raise ConnectionResetError("Client disconnected")
    host, port = transport.get_extra_info("sockname")[:2]
    return host if port == 443 else f"{host}:{port}"


async def headers(request, response):
    # The browser can cancel a history or thumbnail request during logout.
    if request.transport is None:
        return
    response.headers.update({
        "Cache-Control": "no-store",
        "X-Content-Type-Options": "nosniff",
        "Referrer-Policy": "no-referrer",
        "Permissions-Policy": "camera=(), microphone=(), geolocation=()",
        "Content-Security-Policy": (
            "default-src 'none'; style-src 'self'; script-src 'self'; img-src 'self' blob:; "
            f"connect-src 'self' wss://{authority(request)}; frame-ancestors 'none'; "
            "worker-src 'self'; manifest-src 'self'; form-action 'none'; base-uri 'none'"
        ),
    })


class Viewer:
    def __init__(self, settings: Settings, source: VideoSource, alerts=None, state=None):
        self.settings = settings
        self.source = source
        self.alerts = alerts
        self.state = state
        self.sessions: dict[str, float] = {}
        self.streams: set[web.WebSocketResponse] = set()
        self.attempts: list[tuple[str, float]] = []
        self.verifying = asyncio.Lock()

    @web.middleware
    async def guard(self, request, handler):
        # Only the actual TLS socket and its peer count. Ignore forwarding headers.
        host = authority(request)
        if (not request.secure or not allowed(self.settings, request.remote)
                or request.headers.getall("Host", []) != [host]):
            raise web.HTTPForbidden()
        if request.method == "POST" or request.path == "/api/live" or "Origin" in request.headers:
            if request.headers.getall("Origin", []) != ["https://" + host]:
                raise web.HTTPForbidden()
        if request.method == "POST" and request.content_type != "application/json":
            raise web.HTTPUnsupportedMediaType()
        return await handler(request)

    def active(self, token):
        return self.sessions.get(token, 0) > time.monotonic()

    async def session(self, request):
        return web.json_response({"authenticated": self.active(request.cookies.get(COOKIE))})

    async def login(self, request):
        try:
            body = json.loads(await request.read())
            password = body.get("password") if isinstance(body, dict) else None
            if not isinstance(password, str) or len(password) > 128:
                raise web.HTTPBadRequest()
            password.encode()  # Reject unpaired surrogate escapes before hashing.
        except (ValueError, RecursionError):
            raise web.HTTPBadRequest() from None
        now = time.monotonic()
        peer = request.remote
        self.attempts = [(ip, t) for ip, t in self.attempts if t > now - 60]
        if (self.verifying.locked() or len(self.attempts) >= 30
                or sum(ip == peer for ip, _ in self.attempts) >= 5):
            raise web.HTTPTooManyRequests()
        # Keep costly password checks off the streaming loop and bound memory use.
        self.attempts.append((peer, now))
        async with self.verifying:
            if not await asyncio.to_thread(self.settings.verify, password):
                raise web.HTTPUnauthorized()
        self.attempts.remove((peer, now))
        self.sessions.pop(request.cookies.get(COOKIE), None)
        self.sessions = {k: v for k, v in self.sessions.items() if self.active(k)}
        if len(self.sessions) >= 16:
            del self.sessions[next(iter(self.sessions))]
        token = secrets.token_urlsafe(32)
        self.sessions[token] = time.monotonic() + LIFETIME
        response = web.Response(status=204)
        response.set_cookie(COOKIE, token, max_age=LIFETIME, path="/",
                            secure=True, httponly=True, samesite="Strict")
        return response

    async def logout(self, request):
        self.sessions.pop(request.cookies.get(COOKIE), None)
        response = web.Response(status=204)
        await revoke(request, response, self.alerts, self.state)
        response.set_cookie(COOKIE, "", max_age=0, path="/",
                            secure=True, httponly=True, samesite="Strict")
        return response

    async def live(self, request):
        token = request.cookies.get(COOKIE)
        if not self.active(token):
            raise web.HTTPUnauthorized()
        if len(self.streams) >= MAX_VIEWERS:
            raise web.HTTPServiceUnavailable()
        ws = web.WebSocketResponse(compress=False, max_msg_size=32, timeout=1)
        self.streams.add(ws)
        try:
            await ws.prepare(request)
            self.source.set_active(True)
            await self._stream(ws, token)
        except (ConnectionError, TimeoutError):
            if ws.prepared:
                await ws.close(code=1001)
        finally:
            self.streams.discard(ws)
            if not self.streams:
                self.source.set_active(False)
        return ws

    async def _stream(self, ws, token):
        # At most one JPEG in flight per phone. Slow viewers skip to the newest
        # frame on ACK and cannot stall other viewers or the door lock.
        last_id = 0
        deadline = offline_due = 0
        incoming = asyncio.create_task(ws.receive())
        try:
            while not ws.closed:
                if not self.active(token):
                    await ws.close(code=4001)
                    return
                now = time.monotonic()
                if incoming.done():
                    message = incoming.result()
                    if message.type != WSMsgType.TEXT or message.data != "next" or not deadline:
                        await ws.close(code=1008)
                        return
                    deadline = 0
                    incoming = asyncio.create_task(ws.receive())
                if deadline:
                    if now >= deadline:
                        await ws.close(code=1001)
                        return
                else:
                    frame = self.source.latest()
                    if frame and frame[0] != last_id:
                        last_id, jpeg = frame
                        await asyncio.wait_for(ws.send_bytes(jpeg), timeout=3)
                        deadline = now + 5
                        offline_due = 0
                    elif frame is None and now >= offline_due:
                        await asyncio.wait_for(ws.send_str("offline"), timeout=3)
                        offline_due = now + 5
                await asyncio.wait([incoming], timeout=0.05 if deadline else 0.01)
        finally:
            incoming.cancel()
            await asyncio.gather(incoming, return_exceptions=True)

    async def shutdown(self, app):
        await asyncio.gather(*(ws.close(code=1001) for ws in list(self.streams)))

    async def lifecycle(self, app):
        self.source.start()
        try:
            yield
        finally:
            await asyncio.to_thread(self.source.stop)

    def application(self):
        app = web.Application(middlewares=[self.guard], client_max_size=2048,
                              handler_args={"auto_decompress": False})
        app.on_response_prepare.append(headers)
        app.cleanup_ctx.append(self.lifecycle)
        app.on_shutdown.append(self.shutdown)
        for name, mime in (("index.html", "text/html"), ("viewer.js", "text/javascript"),
                           ("alerts.js", "text/javascript"), ("sw.js", "text/javascript"),
                           ("manifest.webmanifest", "application/manifest+json"),
                           ("icon.svg", "image/svg+xml"),
                           ("viewer.css", "text/css")):
            async def serve(request, data=(STATIC / name).read_bytes(), kind=mime):
                return web.Response(body=data, content_type=kind, charset="utf-8")
            app.router.add_get("/" if name == "index.html" else "/" + name, serve)
        app.router.add_get("/api/session", self.session)
        app.router.add_post("/api/login", self.login)
        app.router.add_post("/api/logout", self.logout)
        app.router.add_get("/api/live", self.live, allow_head=False)
        if self.alerts:
            self.alerts.install(app, lambda request: self.active(request.cookies.get(COOKIE)))
        return app


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--state", type=Path, default=Path.home() / ".config/team12-viewer")
    commands = parser.add_subparsers(dest="command", required=True)
    init = commands.add_parser("init", help="create a new viewer identity")
    init.add_argument("--lan", required=True, help="Pi IPv4 address with prefix, e.g. 192.168.1.50/24")
    serve = commands.add_parser("serve", help="start the HTTPS viewer")
    serve.add_argument("--port", type=int, default=8443)
    serve.add_argument("--fps", type=int, default=20)
    serve.add_argument("--quality", type=int, default=80)
    serve.add_argument("--alerts", action="store_true",
                       help="record local alarms and photos for up to 7 days (100 events)")
    serve.add_argument("--push-contact", metavar="mailto:EMAIL",
                       help="enable alerts and optional Web Push with this VAPID contact")
    serve.add_argument("--lan-publisher", action="store_true",
                       help="only for an existing publisher bound to the same LAN address")
    args = parser.parse_args()
    try:
        if args.command == "init":
            password = getpass.getpass("New viewer password (12–128 characters): ")
            if getpass.getpass("Confirm viewer password: ") != password:
                parser.error("Passwords differ")
            fingerprint = initialize(args.state, args.lan, password)
            print(f"Phone trust certificate: {args.state / 'viewer-ca.crt'}\nSHA-256: {fingerprint}")
            return
        if not 1 <= args.port <= 65535:
            parser.error("Invalid port")
        settings = Settings.read(args.state)
        host = str(settings.lan.ip)
        source_host = host if args.lan_publisher else "127.0.0.1"
        video = f"tcp://{source_host}:5557"
        source = VideoSource(video, args.fps, args.quality)
        alerts = None
        if args.alerts or args.push_contact:
            alerts = Alerts(args.state, video, f"tcp://{source_host}:5558",
                            args.quality, args.push_contact)
        web.run_app(Viewer(settings, source, alerts, args.state).application(), host=host, port=args.port,
                    ssl_context=tls_context(args.state), access_log=None,
                    shutdown_timeout=3, keepalive_timeout=15)
    except (OSError, ValueError, KeyError, sqlite3.Error) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
