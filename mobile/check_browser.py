"""Optional mobile browser check with a synthetic camera, no lock or phone required."""

import argparse
import asyncio
import contextlib
import csv
import math
import random
import secrets
import statistics
import struct
import subprocess
import tempfile
import time
from pathlib import Path

import zmq
from aiohttp import web
from PIL import Image, ImageDraw
from playwright.async_api import async_playwright, expect

from server import Viewer
from settings import Settings, initialize, tls_context
from video import VideoSource


class Camera:
    """Mark each frame with 16 high-contrast blocks to identify the actual canvas pixels."""

    def __init__(self):
        self.paused = False
        self.published = {}
        self.context = zmq.Context()
        self.publisher = self.context.socket(zmq.PUB)
        self.publisher.sndhwm = 2
        port = self.publisher.bind_to_random_port("tcp://127.0.0.1")
        self.endpoint = f"tcp://127.0.0.1:{port}"
        # Reproducible synthetic texture, no recordings or photos.
        texture = random.Random(12).randbytes(320 * 240)
        tiles = Image.frombytes("L", (320, 240), texture).resize((640, 480))
        self.picture = Image.merge("RGB", [tiles.point(lambda n: n * f + c)
                                            for f, c in ((.33, 0), (.43, 30), (.52, 50))])

    async def publish(self):
        i = 0
        start = time.perf_counter()
        while True:
            i += 1
            if not self.paused:
                picture = self.picture.copy()
                draw = ImageDraw.Draw(picture)
                x = i * 4 % 600
                draw.rectangle((x, 206, x+39, 245), fill="#73ffd4")
                draw.text((230, 268), "TEAM 12    TEST CAMERA", fill="white", font_size=17)
                for bit in range(16):
                    draw.rectangle((bit*16, 0, bit*16+15, 15),
                                   fill="white" if i & (1 << bit) else "black")
                raw = struct.pack("=H", i) + picture.tobytes()
                self.published[i] = time.time_ns() / 1e6
                self.publisher.send(raw)
            await asyncio.sleep(max(0, start + i / 30 - time.perf_counter()))


@contextlib.asynccontextmanager
async def rig():
    with tempfile.TemporaryDirectory() as tmp:
        state = Path(tmp) / "state"
        password = secrets.token_urlsafe(24)
        initialize(state, "127.0.0.1/32", password)
        camera = Camera()
        viewer = Viewer(Settings.read(state), VideoSource(camera.endpoint))
        runner = web.AppRunner(viewer.application(), access_log=None)
        await runner.setup()
        site = web.TCPSite(runner, "127.0.0.1", 0, ssl_context=tls_context(state))
        await site.start()
        task = asyncio.create_task(camera.publish())
        try:
            yield camera, f"https://127.0.0.1:{runner.addresses[0][1]}", password, viewer
        finally:
            task.cancel()
            with contextlib.suppress(asyncio.CancelledError):
                await task
            await runner.cleanup()
            camera.context.destroy(linger=0)


PROBE = """
window.draws = [];
const paint = CanvasRenderingContext2D.prototype.drawImage;
CanvasRenderingContext2D.prototype.drawImage = function(...args) {
  paint.apply(this, args);
  const stamp = performance.timeOrigin + performance.now();
  const data = this.getImageData(0, 8, 256, 1).data;
  let id = 0;
  for (let i = 0; i < 16; ++i)
    if (data[(i*16+8)*4] > 128) id |= 1 << i;
  window.draws.push([id, stamp]);
};
"""


def metrics(camera, draws, path=None):
    samples = [(n, t, t-camera.published[n]) for n, t in draws]
    assert len(samples) > 2 and all(a[0] < b[0] for a, b in zip(samples, samples[1:]))
    fps = (len(samples)-1) * 1000 / (samples[-1][1] - samples[0][1])
    delays = sorted(row[2] for row in samples)
    if path:
        with path.open("w", newline="") as f:
            w = csv.writer(f)
            w.writerow(["frame", "draw_epoch_ms", "publish_to_draw_ms"])
            w.writerows(samples)
    print(f"{len(samples)} frames, {fps:.2f} fps, publish to draw in ms: "
          f"median {statistics.median(delays):.2f}, p95 {delays[math.ceil(.95*len(delays))-1]:.2f}, "
          f"max {max(delays):.2f}", flush=True)


async def login(page, password):
    await page.fill("#password", password)
    await page.click("#submit")
    await expect(page.locator("#status")).to_have_text("直播中", timeout=10000)


async def paired_replay(page, camera, viewer, password, executable, out):
    """Keep the publisher and HTTPS service running in both arms of each pair."""
    for i in range(1, 6):
        for live in ((False, True) if i % 2 else (True, False)):
            label = "live" if live else "idle"
            if live:
                await login(page, password)
                await page.evaluate("window.draws = []")
            else:
                async with asyncio.timeout(5):
                    while viewer.streams:
                        await asyncio.sleep(.05)
            path = out / f"{label}_{i}.csv"
            # Leave the event loop free to publish, serve and draw during the replay.
            await asyncio.to_thread(subprocess.run,
                                    [executable, path, "25", "200", "1", "1000"],
                                    check=True, timeout=20)
            if live:
                draws = await page.evaluate("window.draws")
                metrics(camera, draws, out / f"frames_{i}.csv")
                if draws[-1][1] - draws[0][1] < 5000:
                    raise RuntimeError("Insufficient live coverage of keypad replay")
                await page.click("#logout")
                await expect(page.locator("#login")).to_be_visible()
            with path.open(newline="") as log:
                keys = [r for r in csv.DictReader(log) if r["kind"] == "input"]
            if len(keys) != 25 or any(r["status"] != "ok" for r in keys):
                raise RuntimeError(f"Missing or late keypad response in {path}")


async def check(engine, channel, out, keypad_replay):
    async with rig() as (camera, url, password, viewer), async_playwright() as pw:
        browser = await getattr(pw, engine).launch(channel=channel)
        print(engine, browser.version, flush=True)
        # The test CA exists only for this invocation. The protocol suite separately
        # validates the trust chain and IP without installing any root on the host.
        page = await browser.new_page(viewport={"width": 390, "height": 844},
                                      is_mobile=True, has_touch=True, ignore_https_errors=True)
        errors = []
        page.on("pageerror", lambda exc: errors.append(str(exc)))
        page.set_default_timeout(8000)
        await page.add_init_script(PROBE)
        await page.goto(url)
        await expect(page.locator("#login")).to_be_visible()
        if out:
            await page.screenshot(path=out / f"{engine}-login.png")
        await page.fill("#password", "wrong")
        await page.click("#submit")
        await expect(page.locator("#error")).to_contain_text("密码错误")
        await login(page, password)
        await page.evaluate("window.draws = []")
        await asyncio.sleep(5)
        metrics(camera, await page.evaluate("window.draws"), out / f"{engine}.csv" if out else None)
        if out:
            await page.screenshot(path=out / f"{engine}-live.png")
        await page.click("#capture")
        await expect(page.locator("#snapshot")).to_be_visible()
        assert await page.eval_on_selector("#photo", "img=>img.decode().then(()=>img.naturalWidth===640 && img.naturalHeight===480)")
        assert await page.eval_on_selector("#download", "a=>a.href.startsWith('blob:') && a.download.endsWith('.jpg')")
        async with page.expect_download() as saving:
            await page.click("#download")
        download = await saving.value
        with Image.open(await download.path()) as photo:
            assert photo.size == (640, 480) and photo.format == "JPEG"
        await page.click("#closePhoto")
        await page.set_viewport_size({"width": 844, "height": 390})
        await page.click("#fullscreen")
        await expect(page.locator("#player.expanded")).to_be_visible()
        if out:
            await page.screenshot(path=out / f"{engine}-wide.png")
        await page.click("#fullscreen")
        await expect(page.locator("#player.expanded")).to_have_count(0)
        await page.set_viewport_size({"width": 320, "height": 568})
        assert await page.evaluate("document.documentElement.scrollWidth <= innerWidth")
        camera.paused = True
        await expect(page.locator("#status")).to_have_text("摄像头离线")
        await expect(page.locator("#capture")).to_be_disabled()
        assert await page.evaluate("document.querySelector('canvas').getContext('2d').getImageData(320,240,1,1).data[1] === 0")
        camera.paused = False
        await expect(page.locator("#status")).to_have_text("直播中")
        # Simulate a broken WebSocket. A recovering phone must recheck its
        # session, subscribe again and paint fresh frames without a reload.
        await viewer.shutdown(None)
        await page.evaluate("window.draws = []")
        # Poll in the test process. wait_for_function uses window.eval, which
        # the viewer's content security policy deliberately disallows.
        async with asyncio.timeout(8):
            while await page.evaluate("window.draws.length") < 3:
                await asyncio.sleep(.1)
        await expect(page.locator("#status")).to_have_text("直播中")
        await page.reload()
        await expect(page.locator("#status")).to_have_text("直播中")
        await page.click("#logout")
        await expect(page.locator("#login")).to_be_visible()
        await page.reload()
        await expect(page.locator("#login")).to_be_visible()
        if keypad_replay:
            await page.set_viewport_size({"width": 390, "height": 844})
            await paired_replay(page, camera, viewer, password, keypad_replay, out)
        assert not errors, errors
        await browser.close()
        print("PASS login, rendering, JPEG download, fullscreen, outage, recovery, reconnect, reload, logout")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("engine", choices=["chromium", "webkit"])
    parser.add_argument("--channel", help="e.g. chrome for an installed Chromium browser")
    parser.add_argument("--out", type=Path, help="optional directory for PNG and CSV results")
    parser.add_argument("--keypad-replay", type=Path, help="also run five idle/live keypad pairs")
    args = parser.parse_args()
    if args.keypad_replay and not args.out:
        parser.error("--keypad-replay requires --out")
    if args.out:
        args.out.mkdir(exist_ok=True, parents=True)
    asyncio.run(check(args.engine, args.channel, args.out, args.keypad_replay))
