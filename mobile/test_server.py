"""Exercise the TLS listener and actual cookie/WebSocket protocol on loopback."""

import asyncio
import io
import secrets
import ssl
import struct
import tempfile
import unittest
from pathlib import Path

import aiohttp
import zmq
from aiohttp import web
from PIL import Image

from server import COOKIE, Viewer, allowed
from settings import Settings, initialize, interface, tls_context
from video import VideoSource


class Source:
    active = False
    frame = None

    def start(self):
        self.running = True

    def stop(self):
        self.running = False

    def set_active(self, value):
        self.active = value

    def latest(self):
        return self.frame


class HTTPSFixture(unittest.IsolatedAsyncioTestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        cls.state = Path(temp.name) / "viewer"
        cls.password = secrets.token_urlsafe()
        initialize(cls.state, "127.0.0.1/32", cls.password)
        cls.settings = Settings.read(cls.state)
        cls.client_tls = ssl.create_default_context(cafile=str(cls.state / "viewer-ca.crt"))

    async def start(self, source, alerts=None):
        self.source = source
        self.viewer = Viewer(self.settings, self.source, alerts)
        runner = web.AppRunner(self.viewer.application(), access_log=None)
        await runner.setup()
        self.addAsyncCleanup(runner.cleanup)
        site = web.TCPSite(runner, "127.0.0.1", 0, ssl_context=tls_context(self.state))
        await site.start()
        self.base = f"https://127.0.0.1:{runner.addresses[0][1]}"
        self.origin = {"Origin": self.base}
        # aiohttp's test client needs explicit permission to retain cookies for IPs.
        self.client = aiohttp.ClientSession(
            self.base, cookie_jar=aiohttp.CookieJar(unsafe=True),
            connector=aiohttp.TCPConnector(ssl=self.client_tls))
        self.addAsyncCleanup(self.client.close)

    async def login(self):
        response = await self.client.post("/api/login", json={"password": self.password},
                                          headers=self.origin)
        self.assertEqual(response.status, 204)
        cookie = response.cookies[COOKIE]
        self.assertTrue(cookie["secure"] and cookie["httponly"])
        self.assertEqual(cookie["samesite"], "Strict")
        return cookie.value

    async def connect(self):
        return await self.client.ws_connect("/api/live", origin=self.base)


class ViewerTests(HTTPSFixture):
    async def asyncSetUp(self):
        await self.start(Source())

    async def test_lan_and_setup(self):
        for ip in ("0.0.0.0/0", "192.168.0.255/24", "203.0.113.8/24", "10.0.0.1/7",
                   "10.0.0.1", "192.168.0.0/24", "::/0"):
            with self.assertRaises(ValueError):
                interface(ip)
        cfg = Settings(interface("192.168.4.50/24"), b"", b"")
        self.assertTrue(allowed(cfg, "192.168.4.8"))
        self.assertFalse(allowed(cfg, "192.168.5.8"))
        self.assertNotIn(self.password, (self.state / "viewer.json").read_text())
        with self.assertRaises(ValueError):
            initialize(self.state, "127.0.0.1/32", "short")
        with self.assertRaises(FileExistsError):
            await asyncio.to_thread(initialize, self.state, "127.0.0.1/32", self.password)

    async def test_assets_and_private_files(self):
        for path in ("/", "/viewer.js", "/viewer.css", "/alerts.js", "/sw.js",
                     "/manifest.webmanifest", "/icon.svg"):
            async with self.client.get(path) as result:
                self.assertEqual(result.status, 200)
                self.assertEqual(result.headers["Cache-Control"], "no-store")
                self.assertIn("frame-ancestors 'none'", result.headers["Content-Security-Policy"])
                self.assertTrue(await result.read())
        for path in ("/viewer.json", "/server.key", "/api/unlock", "/password.txt",
                     "/api/alerts", "/api/push", "/api/events", "/alerts.sqlite3", "/push.key"):
            self.assertEqual((await self.client.get(path)).status, 404)
        self.assertFalse(self.source.active)

    async def test_origin_and_input(self):
        self.assertEqual((await self.client.get("/", headers={"Host": "localhost"})).status, 403)
        for origin in ({}, {"Origin": "https://localhost"}):
            self.assertEqual((await self.client.post("/api/login", json={}, headers=origin)).status, 403)
        r = await self.client.post("/api/login", data="{}", headers=self.origin)
        self.assertEqual(r.status, 415)
        for value in (None, [1], 0, "x"*129):
            r = await self.client.post("/api/login", json={"password": value}, headers=self.origin)
            self.assertEqual(r.status, 400)
        r = await self.client.post("/api/login", json={"password": "x"*3000}, headers=self.origin)
        self.assertEqual(r.status, 413)

    async def test_login_limit(self):
        for expected in (401, 401, 401, 401, 401, 429):
            r = await self.client.post("/api/login", json={"password": "wrong"}, headers=self.origin)
            self.assertEqual(r.status, expected)
        self.assertFalse(self.viewer.sessions)

    async def test_login_logout(self):
        with self.assertRaises(aiohttp.WSServerHandshakeError) as err:
            await self.connect()
        self.assertEqual(err.exception.status, 401)
        await self.login()
        with self.assertRaises(aiohttp.WSServerHandshakeError) as err:
            await self.client.ws_connect("/api/live", origin="https://localhost")
        self.assertEqual(err.exception.status, 403)
        self.assertTrue((await (await self.client.get("/api/session")).json())["authenticated"])
        ws = await self.connect()
        self.assertEqual(await ws.receive_str(timeout=2), "offline")
        self.assertTrue(self.source.active)
        self.assertEqual((await self.client.post("/api/logout", json={}, headers=self.origin)).status, 204)
        self.assertEqual((await ws.receive(timeout=2)).data, 4001)
        self.assertFalse((await (await self.client.get("/api/session")).json())["authenticated"])

    async def test_slow_peer_skips_frames_and_session_expires(self):
        token = await self.login()
        self.source.frame = 1, b"first"
        slow, fast = await self.connect(), await self.connect()
        for ws in (slow, fast):
            self.assertEqual(await ws.receive_bytes(timeout=2), b"first")
        for i in (2, 3):
            self.source.frame = i, bytes([i])
            await fast.send_str("next")
            self.assertEqual(await fast.receive_bytes(timeout=2), bytes([i]))
        await slow.send_str("next")
        self.assertEqual(await slow.receive_bytes(timeout=2), bytes([3]))
        await slow.close()
        self.assertTrue(self.source.active)
        self.viewer.sessions[token] = 0
        self.assertEqual((await fast.receive(timeout=2)).data, 4001)

    async def test_capacity_and_read_only_protocol(self):
        await self.login()
        peers = [await self.connect() for _ in range(4)]
        with self.assertRaises(aiohttp.WSServerHandshakeError) as err:
            await self.connect()
        self.assertEqual(err.exception.status, 503)
        ws = peers.pop()
        self.assertEqual(await ws.receive_str(timeout=2), "offline")
        await ws.send_str("unknown")
        self.assertEqual((await ws.receive(timeout=2)).data, 1008)
        await asyncio.gather(*(peer.close() for peer in peers))
        for _ in range(100):
            if not self.source.active:
                break
            await asyncio.sleep(.01)
        self.assertFalse(self.source.active)


class FanoutTests(HTTPSFixture):
    async def test_four_streams_alongside_existing_subscriber(self):
        context = zmq.Context()
        self.addCleanup(context.destroy, linger=0)
        publisher = context.socket(zmq.XPUB)
        self.addCleanup(publisher.close, linger=0)
        publisher.xpub_verbose = 1
        port = publisher.bind_to_random_port("tcp://127.0.0.1")
        endpoint = f"tcp://127.0.0.1:{port}"
        other = context.socket(zmq.SUB)
        self.addCleanup(other.close, linger=0)
        other.subscribe(b"")
        other.connect(endpoint)

        async def read(sock):
            for _ in range(300):
                if sock.poll(0, zmq.POLLIN):
                    return sock.recv()
                await asyncio.sleep(.01)
            self.fail("local ZeroMQ message timed out")

        self.assertEqual(await read(publisher), b"\x01")
        await self.start(VideoSource(endpoint))
        await self.login()
        peers = [await self.connect() for _ in range(4)]
        for ws in peers:
            self.assertEqual(await ws.receive_str(timeout=2), "offline")
        self.assertEqual(await read(publisher), b"\x01")
        for i in range(3):
            packet = struct.pack("=H", i) + bytes((25, 70*i, 200)) * (640*480)
            publisher.send(packet)
            self.assertEqual(await read(other), packet)
            awake = peers if i == 0 else peers[1:]  # One phone stops acknowledging.
            frames = await asyncio.gather(*(ws.receive_bytes(timeout=3) for ws in awake))
            self.assertEqual(len(set(frames)), 1)
            with Image.open(io.BytesIO(frames[0])) as image:
                self.assertEqual(image.size, (640, 480))
                self.assertAlmostEqual(image.getpixel((15, 15))[1], 70*i, delta=4)
            await asyncio.gather(*(ws.send_str("next") for ws in peers[1:]))
        self.assertFalse(publisher.poll(0, zmq.POLLIN), "Only one extra SUB is needed")
        await peers[0].send_str("next")
        self.assertEqual(await peers[0].receive_bytes(timeout=2), frames[0])
        await asyncio.gather(*(ws.close() for ws in peers))
