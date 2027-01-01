"""V3.1.1 packet contract and real local ZeroMQ transport, no camera needed."""

import io
import struct
import time
import unittest
from functools import reduce
from operator import xor

import zmq
from PIL import Image

from video import VideoSource, _decode


RED = bytes((240, 30, 10)) * (640 * 480)
BLUE = bytes((10, 30, 240)) * (640 * 480)


def compact(number, rgb=RED):
    return struct.pack("=H", number & 0xffff) + rgb


def timed(number, captured_ns, pressure=False):
    # As in video_packet.hpp encodeTimed: native u16, RGB888, then LE trailer.
    tag = struct.pack("<4sQQ", b"T12\x02" if pressure else b"T12\x01",
                      number, captured_ns)
    if pressure:
        tag += b"\x01"
        tag += bytes([reduce(xor, tag)])
    return compact(number) + tag


class PacketTests(unittest.TestCase):
    def test_wire_formats(self):
        now = 10_000_000_000
        sample = compact(65535)
        self.assertEqual(_decode(sample, now), (now, False))
        self.assertEqual(_decode(sample + bytes(len(RED)), now), (now, False))
        for pressure in (False, True):
            message = timed(2**48 + 7, now - 200, pressure)
            self.assertEqual(_decode(message, now), (now - 200, pressure))

    def test_invalid_frame_metadata_and_expiry(self):
        now = 10_000_000_000
        valid = timed(8, now)
        pressure = timed(9, now, True)
        for message in (b"", compact(8)[:-1], valid + b"X", valid[:-1],
                        timed(8, 0), timed(8, now + 1), timed(8, now - 1_500_000_000)):
            self.assertIsNone(_decode(message, now))
        for message in (valid, pressure):
            for index in (0, 2 + len(RED), 2 + len(RED) + 3, 2 + len(RED) + 4):
                broken = bytearray(message)
                broken[index] ^= 1
                self.assertIsNone(_decode(broken, now))
        wrong_flags = bytearray(pressure)
        wrong_flags[-2] ^= 2
        wrong_flags[-1] ^= 2  # Even a matching checksum cannot authorize other flags.
        self.assertIsNone(_decode(wrong_flags, now))
        self.assertIsNone(_decode(pressure[:-1] + bytes([pressure[-1] ^ 1]), now))

    def test_configuration(self):
        for endpoint in ("tcp://0.0.0.0:5557", "tcp://192.0.2.1:5557",
                         "tcp://127.0.0.1:65536", "ipc:///local"):
            with self.assertRaises(ValueError):
                VideoSource(endpoint)
        for fps, quality in ((0, 80), (31, 80), (20, 0), (20, 96)):
            with self.assertRaises(ValueError):
                VideoSource("tcp://127.0.0.1:5557", fps, quality)


class LoopbackTests(unittest.TestCase):
    def setUp(self):
        self.context = zmq.Context()
        self.addCleanup(self.context.destroy, linger=0)
        self.pub = self.context.socket(zmq.XPUB)
        port = self.pub.bind_to_random_port("tcp://127.0.0.1")
        self.endpoint = f"tcp://127.0.0.1:{port}"

    def start(self, fps=20):
        self.source = VideoSource(self.endpoint, fps)
        self.source.start()
        self.addCleanup(self.source.stop)
        self.assertIsNone(self.source.latest())
        self.assertFalse(self.pub.poll(50))
        self.source.set_active(True)
        self.subscription(True)

    def subscription(self, active):
        # XPUB acknowledges SUB and UNSUB. Avoid sleeps to guess connection time.
        self.assertTrue(self.pub.poll(3000), "subscription did not change")
        self.assertEqual(self.pub.recv(), bytes([int(active)]))

    def wait_frame(self, after=0, expected_rgb=RED):
        end = time.monotonic() + 3
        while time.monotonic() < end:
            current = self.source.latest()
            if current and current[0] > after:
                with Image.open(io.BytesIO(current[1])) as image:
                    self.assertEqual(image.format, "JPEG")
                    self.assertEqual(image.size, (640, 480))
                    for value, expected in zip(image.getpixel((320, 240)), expected_rgb):
                        self.assertAlmostEqual(value, expected, delta=4)
                return current
            time.sleep(.005)
        self.fail("No fresh JPEG received")

    def test_shared_jpeg_rollover_pressure_and_reactivation(self):
        self.start()
        self.pub.send(compact(65535) + bytes(len(RED)))
        first = self.wait_frame()
        self.assertIs(first, self.source.latest())
        self.pub.send(compact(0, BLUE))
        second = self.wait_frame(first[0], BLUE)
        mark = time.monotonic_ns()
        self.pub.send(timed(65537, mark, pressure=True))
        deadline = time.monotonic() + 2
        while self.source.latest() and time.monotonic() < deadline:
            time.sleep(.005)
        self.assertIsNone(self.source.latest())
        self.pub.send(timed(65536, mark - 1))
        time.sleep(.1)
        self.assertIsNone(self.source.latest())
        self.pub.send(timed(65538, time.monotonic_ns()))
        third = self.wait_frame(second[0])
        self.source.set_active(False)
        self.assertIsNone(self.source.latest())
        self.subscription(False)
        self.source.set_active(True)
        self.subscription(True)
        self.assertIsNone(self.source.latest())
        self.pub.send(compact(0))
        self.wait_frame(third[0])

    def test_stale_frame_and_publisher_restart(self):
        self.start()
        self.pub.send(compact(23))
        first = self.wait_frame()
        self.pub.close(linger=0)
        time.sleep(1.55)
        self.assertIsNone(self.source.latest())
        self.pub = self.context.socket(zmq.XPUB)
        self.pub.bind(self.endpoint)
        self.subscription(True)
        self.pub.send(compact(0, BLUE))
        self.wait_frame(first[0], BLUE)
        self.source.stop()
        self.assertIsNone(self.source.latest())

    def test_rate_limit_keeps_newest_and_does_not_repeat_it(self):
        self.start(fps=4)
        self.pub.send(compact(1))
        first = self.wait_frame()
        self.pub.send(compact(2))
        self.pub.send(compact(3, BLUE))
        time.sleep(.05)
        self.assertIs(first, self.source.latest())
        last = self.wait_frame(first[0], BLUE)
        self.assertEqual(last[0], first[0] + 1)
        time.sleep(.3)
        self.assertIs(last, self.source.latest())


if __name__ == "__main__":
    unittest.main()
