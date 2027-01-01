"""Real HTTPS sessions, private archive, SSE and offline Web Push checks."""

import asyncio
import base64
import json
import os
import secrets
import socket
import sqlite3
import tempfile
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

import requests
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import ec

from alerts import Alerts, Attempts, MAX_ID, listen
from history import MAX_ALERTS, MAX_DEVICES, RETENTION_MS, History, now_ms
from push import Push, validate
from test_server import HTTPSFixture, Source

CONTACT = "mailto:admin@example.org"


def subscription():
    def encode(data):
        return base64.urlsafe_b64encode(data).decode().rstrip("=")
    public = ec.generate_private_key(ec.SECP256R1()).public_key().public_bytes(
        serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint)
    return {"endpoint": "https://fcm.googleapis.com/fcm/send/test-only",
            "keys": {"p256dh": encode(public), "auth": encode(secrets.token_bytes(16))}}


class AttemptTests(unittest.TestCase):
    def test_only_repeated_failures_in_same_window(self):
        attempts = Attempts()
        for packet in (b"pin_fail", b"finger_fail", b"pin_fail", b"pin_ok", b"pin_fail",
                       b"pin_fail", b"pin_fail\n", b"finger_fail", b"finger_ok", b"\xff"):
            self.assertIsNone(attempts.receive(packet, 0))
        self.assertIsNone(attempts.receive(b"pin_fail", 61))
        self.assertIsNone(attempts.receive(b"pin_fail", 62))
        self.assertEqual(attempts.receive(b"pin_fail", 121), "pin")
        for i in range(59):
            self.assertIsNone(attempts.receive(b"pin_fail", 122 + i))
        for i in range(2):
            self.assertIsNone(attempts.receive(b"pin_fail", 181 + i))
        self.assertEqual(attempts.receive(b"pin_fail", 183), "pin")

    def test_independent_channels(self):
        attempts = Attempts()
        for packet in (b"finger_fail", b"pin_fail", b"pin_fail", b"finger_fail"):
            self.assertIsNone(attempts.receive(packet, 1))
        self.assertEqual(attempts.receive(b"finger_fail", 5), "finger")
        self.assertEqual(attempts.receive(b"pin_fail", 6), "pin")


class HistoryTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)
        self.store = History(self.folder)

    def test_restart_retention_and_cursor(self):
        stamp = now_ms()
        for number in range(MAX_ALERTS + 1):
            self.store.record("proximity", stamp, 1, bytes([number]))
        again = History(self.folder)
        self.assertIsNone(again.image(1))
        self.assertEqual(again.image(2), b"\x01")
        page = again.page(MAX_ID, 2)
        self.assertTrue(page["has_more"])
        self.assertEqual([r["id"] for r in page["items"]], [101, 100])
        again.record("finger", stamp, 3, None)
        self.assertEqual(again.page(100, 1)["items"][0]["id"], 99)
        with patch("history.now_ms", return_value=stamp + RETENTION_MS):
            self.assertIsNone(again.image(100))
            self.assertEqual(again.page(MAX_ID, 30), {"items": [], "has_more": False})
            again.prune()
        self.assertFalse(again.page(MAX_ID, 1)["items"])

    def test_device_limit_and_replacement(self):
        for n in range(MAX_DEVICES):
            self.assertTrue(self.store.subscribe(str(n), str(n), {}))
        self.assertFalse(self.store.subscribe("extra", "extra", {}))
        self.assertTrue(self.store.subscribe("0", "new", {}))
        self.store.unsubscribe("0", "0")  # Gone reply from an earlier subscription.
        self.assertTrue(self.store.subscribed("0"))
        self.store.unsubscribe("0", "new")
        self.assertFalse(self.store.subscribed("0"))

    def test_provider_allowlist_and_keys(self):
        sub = subscription()
        for host in ("fcm.googleapis.com", "updates.push.services.mozilla.com",
                     "web.push.apple.com"):
            self.assertEqual(validate("https://" + host + "/abc", sub["keys"]), sub["keys"])
        for url in ("http://fcm.googleapis.com/a", "https://other.example/a",
                    "https://fcm.googleapis.com:8080/a", "https://127.0.0.1/api/",
                    "https://fcm.googleapis.com@localhost/a", "https://fcm.googleapis.com/a\n"):
            with self.assertRaises(ValueError):
                validate(url, sub["keys"])
        for keys in (None, {}, {"auth": "bad", "p256dh": sub["keys"]["p256dh"]},
                     dict(sub["keys"], p256dh="a" * 87)):
            with self.assertRaises(ValueError):
                validate(sub["endpoint"], keys)
        with self.assertRaises(ValueError):
            Push(self.folder, "wrong")
        self.assertEqual(Push(self.folder, CONTACT).public_key, Push(self.folder, CONTACT).public_key)

    def test_actual_webpush_encryption_without_network(self):
        push = Push(self.folder, CONTACT)
        sub = subscription()
        with patch.object(requests.Session, "send") as send:
            send.return_value = Mock(status_code=201, text="", headers={})
            self.assertEqual(push._send(sub, "test-alert-only"), 201)
        request = send.call_args.args[0]
        self.assertEqual(request.url, sub["endpoint"])
        self.assertEqual(request.headers["Content-Encoding"], "aes128gcm")
        self.assertTrue(request.headers["Authorization"].startswith("vapid "))
        self.assertIn(push.public_key, request.headers["Authorization"])
        self.assertNotIn(b"test-alert-only", request.body)
        self.assertFalse(send.call_args.kwargs["allow_redirects"])


@unittest.skipUnless(os.name == "posix", "Linux lock uses Unix datagrams")
class SocketTests(unittest.IsolatedAsyncioTestCase):
    async def test_private_datagram_restart_and_duplicate_listener(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "device.sock"
            with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as stale:
                stale.bind(str(path))
            received = asyncio.Queue()
            with listen(path, received.put_nowait):
                with self.assertRaises(OSError):
                    with listen(path, received.put_nowait):
                        self.fail("replaced an active listener")
                self.assertEqual(path.stat().st_mode & 0o777, 0o600)
                with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as device:
                    device.sendto(b"pin_fail", str(path))
                self.assertEqual(await asyncio.wait_for(received.get(), 1), b"pin_fail")
                if sender := os.environ.get("TEAM12_TEST_NOTIFIER"):
                    process = await asyncio.create_subprocess_exec(sender, "--fixture", str(path))
                    self.assertEqual(await asyncio.wait_for(process.wait(), 5), 0)
                    for packet in (b"pin_ok", b"pin_fail", b"finger_ok", b"finger_fail"):
                        self.assertEqual(await asyncio.wait_for(received.get(), 2), packet)
            self.assertFalse(path.exists())


class AlertHTTPTests(HTTPSFixture):
    async def asyncSetUp(self):
        # Separate storage per test, retaining the HTTPS fixture's trusted CA.
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.alerts = Alerts(Path(temp.name), "tcp://127.0.0.1:5557",
                             "tcp://127.0.0.1:5558", contact=CONTACT)
        self.alerts.capture = Mock()
        self.alerts.capture.snapshot.return_value = b"local-test"
        # Even a regression must not contact a push provider.
        offline = patch.object(requests.Session, "send", side_effect=AssertionError("No network"))
        offline.start()
        self.addCleanup(offline.stop)
        await self.start(Source(), self.alerts)

    async def post(self, action, sub):
        return await self.client.post("/api/push/" + action, json=sub, headers=self.origin)

    async def fire(self, packet):
        for _ in range(3):
            self.alerts.device_event(packet)
        await asyncio.wait_for(self.alerts.pending.join(), 2)
        await asyncio.gather(*self.alerts.deliveries)

    async def test_private_read_only_routes(self):
        for path in ("/api/alerts", "/api/alerts/1/image", "/api/events", "/api/push"):
            self.assertEqual((await self.client.get(path)).status, 401)
        self.assertEqual((await self.post("subscribe", subscription())).status, 401)
        await self.login()
        for query in ("?limit=0", "?limit=31", "?before=-1", "?before=x", "?before=9223372036854775808"):
            self.assertEqual((await self.client.get("/api/alerts" + query)).status, 400)
        for path in ("/alerts.sqlite3", "/push.key", "/device.sock", "/api/alerts/1/image"):
            self.assertEqual((await self.client.get(path)).status, 404)
        self.assertEqual((await self.client.post("/api/push/subscribe", json={})).status, 403)
        self.assertEqual((await self.post("subscribe", {})).status, 400)
        self.assertEqual((await self.post("subscribe", dict(subscription(), endpoint=""))).status, 400)
        self.alerts.push = None
        self.assertEqual((await self.post("subscribe", subscription())).status, 503)
        self.assertFalse((await (await self.client.get("/api/push")).json())["enabled"])

    async def test_history_stream_and_logout(self):
        await self.login()
        async with self.client.get("/api/events") as stream:
            self.assertEqual(stream.content_type, "text/event-stream")
            await stream.content.readuntil(b"\n\n")
            await self.fire(b"pin_fail")
            notice = await asyncio.wait_for(stream.content.readuntil(b"\n\n"), 2)
            self.assertTrue(notice.startswith(b"event: alert\ndata: "))
            event = json.loads(notice.split(b"data: ")[1])
            self.assertEqual((event["kind"], event["count"], event["has_image"]), ("pin", 3, True))
            self.assertEqual((await (await self.client.get("/api/alerts")).json())["items"], [event])
            photo = await self.client.get("/api/alerts/1/image")
            self.assertEqual(photo.headers["Cache-Control"], "no-store")
            self.assertEqual((photo.content_type, await photo.read()), ("image/jpeg", b"local-test"))
            await self.client.post("/api/logout", json={}, headers=self.origin)
            self.assertFalse(await asyncio.wait_for(stream.content.read(), 2))
            self.assertEqual((await self.client.get("/api/alerts/1/image")).status, 401)

    async def test_session_expiry_stops_sse(self):
        token = await self.login()
        async with self.client.get("/api/events") as stream:
            await stream.content.readuntil(b"\n\n")
            self.viewer.sessions[token] = 0
            await self.fire(b"finger_fail")
            self.assertFalse(await asyncio.wait_for(stream.content.read(), 2))

    async def test_delivery_without_viewers_or_photo_and_gone_cleanup(self):
        await self.login()
        sub = subscription()
        self.assertEqual((await self.post("subscribe", sub)).status, 204)
        self.assertTrue((await (await self.client.get("/api/push")).json())["subscribed"])
        self.alerts.capture.snapshot.return_value = None
        with patch.object(self.alerts.push, "_send", return_value=410) as send:
            self.alerts._queue("proximity", b"camera")
            await self.fire(b"finger_fail")
            self.assertEqual(send.call_count, 1)
            data = json.loads(send.call_args.args[1])
            self.assertEqual(set(data), {"kind", "count", "created_ms"})
            self.assertEqual(data["kind"], "finger")
        self.assertFalse(self.alerts.history.devices())
        self.assertFalse(self.source.active)
        events = (await (await self.client.get("/api/alerts")).json())["items"]
        self.assertEqual([event["has_image"] for event in events], [False, True])
        self.assertEqual((await self.client.get("/api/alerts/2/image")).status, 404)

    async def test_unsubscribe_logout_and_provider_failure(self):
        await self.login()
        sub = subscription()
        self.assertEqual((await self.post("subscribe", sub)).status, 204)
        self.assertEqual((await self.post("unsubscribe", sub)).status, 204)
        self.assertFalse(self.alerts.history.devices())
        self.assertEqual((await self.post("subscribe", sub)).status, 204)
        with patch.object(self.alerts.push, "_send", side_effect=TimeoutError(sub["endpoint"])):
            with self.assertLogs(level="WARNING") as logs:
                await self.fire(b"pin_fail")
        self.assertNotIn(sub["endpoint"], str(logs.output))
        self.assertTrue(self.alerts.history.devices())
        await self.client.post("/api/logout", json={}, headers=self.origin)
        self.assertFalse(self.alerts.history.devices())

    async def test_push_does_not_wait_for_storage(self):
        await self.login()
        self.assertEqual((await self.post("subscribe", subscription())).status, 204)
        with (patch.object(self.alerts.push, "_send", return_value=201) as send,
              patch.object(self.alerts.history, "record", side_effect=sqlite3.OperationalError),
              self.assertLogs(level="WARNING")):
            await self.fire(b"pin_fail")
            self.assertEqual(send.call_count, 1)

    async def test_logout_after_switching_to_live_only_mode(self):
        await self.login()
        self.assertEqual((await self.post("subscribe", subscription())).status, 204)
        self.viewer.state = self.alerts.path.parent
        self.viewer.alerts = None
        self.assertEqual((await self.client.post("/api/logout", json={}, headers=self.origin)).status, 204)
        self.assertFalse(self.alerts.history.devices())
