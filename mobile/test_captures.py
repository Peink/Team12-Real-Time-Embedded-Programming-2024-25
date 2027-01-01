"""Alarm frame matching and real loopback video/command subscriptions."""

import io
import queue
import struct
import time
import unittest
from unittest.mock import patch

import zmq
from PIL import Image

from captures import CaptureSource, _Matcher
from test_video import BLUE, RED, compact, timed


SECOND = 1_000_000_000


def command(event, number, full=False, remaining=SECOND):
    return struct.pack("<5sBQQQ", b"T12C\x01", full, event, number, remaining)


class MatchTests(unittest.TestCase):
    def setUp(self):
        self.matcher = _Matcher()
        self.feed = self.matcher.feed

    def test_frame_first_wrap_legacy_padding_and_duplicate(self):
        original = memoryview(compact(0) + bytes(len(RED)))
        self.feed(1, packet=original)
        self.feed(2, packet=memoryview(compact(1, BLUE)))
        message = command(1, 65536)
        [(frame, deadline)] = self.feed(3, message, memoryview(compact(2, BLUE)))
        self.assertIs(frame.packet, original)
        self.assertEqual(deadline, 1 + SECOND)
        self.assertEqual(self.feed(4, message), [])
        self.assertEqual(self.feed(5, command(2, 3)), [])
        self.assertEqual(self.feed(6, message), [])
        [(frame, _)] = self.feed(7, packet=memoryview(compact(3)))
        self.assertEqual(frame.key, (False, 3))
        self.assertEqual(len(self.matcher.frames), 2)

    def test_timed_requires_full_id_and_valid_metadata(self):
        number = 2**48 + 3
        self.assertEqual(self.feed(1, command(1, number, True, 100)), [])
        broken = bytearray(timed(number, 2, pressure=True))
        broken[-1] ^= 1
        for sample in (compact(3), timed(3, 2), broken, b""):
            self.assertEqual(self.feed(10, packet=memoryview(sample)), [])
        [(frame, deadline)] = self.feed(11, packet=memoryview(timed(number, 5, True)))
        self.assertEqual((frame.key, deadline), ((True, number), 101))

    def test_expired_or_missing_never_falls_back_to_latest(self):
        self.feed(1, packet=memoryview(compact(17)))
        self.assertEqual(self.feed(51, command(1, 17, remaining=50)), [None])
        self.assertEqual(self.feed(60, command(2, 19, remaining=10)), [])
        self.assertEqual(self.feed(61, packet=memoryview(compact(20))), [])
        self.assertEqual(self.feed(70, packet=memoryview(compact(19))), [None])
        old = memoryview(timed(33, 100))
        self.assertEqual(self.feed(SECOND + 100, command(3, 33, True), old), [None])
        self.assertEqual(self.feed(SECOND + 101, command(3, 33, True)), [])

    def test_pending_alarms_survive_malformed_messages(self):
        self.feed(1, command(4, 10))
        self.feed(2, command(5, 11))
        for invalid in (b"start_capture!", b"start_capture", command(1, 2)[:-1],
                        command(0, 1), command(1, 2, 2), command(2, 1, remaining=0),
                        command(3, 2, remaining=SECOND + 1), b"x" + command(6, 7)[1:]):
            self.assertEqual(self.feed(3, invalid), [])
        for number in (11, 10):
            [(frame, _)] = self.feed(4, packet=memoryview(compact(number)))
            self.assertEqual(frame.key, (False, number))
        self.assertEqual(self.feed(SECOND + 5), [])

    def test_old_trigger_only_uses_next_frame(self):
        self.feed(1, packet=memoryview(compact(7)))
        self.assertEqual(self.feed(2, b"start_capture"), [])
        self.assertEqual(self.feed(3, b"start_capture"), [])
        [(frame, deadline)] = self.feed(4, packet=memoryview(compact(8)))
        self.assertEqual((frame.key, deadline), ((False, 8), SECOND + 2))
        self.assertEqual(self.feed(5, packet=memoryview(compact(9))), [])
        self.assertEqual(self.feed(6, b"start_capture"), [])
        self.assertEqual(self.feed(SECOND + 6, b"start_capture"), [None])
        self.assertFalse(self.matcher.frames)
        [(frame, _)] = self.feed(SECOND + 7, packet=memoryview(compact(10)))
        self.assertEqual(frame.key, (False, 10))

    def test_endpoint_and_quality(self):
        local = "tcp://127.0.0.1:5557"
        for args in ((local, "ipc:///device", 80), ("tcp://192.0.2.1:5557", local, 80),
                     (local, local, 0), (local, local, 96)):
            with self.assertRaises(ValueError):
                CaptureSource(*args, on_capture=lambda image: None)


class CaptureLoopbackTests(unittest.TestCase):
    def setUp(self):
        context = zmq.Context()
        self.addCleanup(context.destroy, linger=0)
        self.video, self.commands = context.socket(zmq.XPUB), context.socket(zmq.XPUB)
        endpoints = []
        for channel in (self.video, self.commands):
            port = channel.bind_to_random_port("tcp://127.0.0.1")
            endpoints.append(f"tcp://127.0.0.1:{port}")
        self.received = queue.Queue()
        self.source = CaptureSource(*endpoints, 80, self.received.put_nowait)
        self.source.start()
        self.addCleanup(self.source.stop)
        for channel in (self.video, self.commands):
            self.assertTrue(channel.poll(3000), "No subscription")
            self.assertEqual(channel.recv(), b"\x01")

    def check_jpeg(self, jpeg, rgb):
        self.assertIsNotNone(jpeg)
        with Image.open(io.BytesIO(jpeg)) as image:
            self.assertEqual(image.format, "JPEG")
            self.assertEqual(image.size, (640, 480))
            for got, expected in zip(image.getpixel((320, 240)), rgb):
                self.assertAlmostEqual(got, expected, delta=4)

    def test_independent_alarm_and_authentication_snapshots(self):
        self.assertIsNone(self.source.snapshot())
        self.video.send(compact(12))
        self.commands.send(command(1, 12))
        self.check_jpeg(self.received.get(timeout=3), RED)
        self.commands.send(command(1, 12))  # One photo per numbered command.
        self.commands.send(command(2, 13))
        self.video.send(compact(13, BLUE))
        self.check_jpeg(self.received.get(timeout=3), BLUE)
        self.check_jpeg(self.source.snapshot(), BLUE)
        self.commands.send(command(3, 14, remaining=40_000_000))
        self.assertIsNone(self.received.get(timeout=3))
        with patch("captures.monotonic_ns", return_value=time.monotonic_ns() + SECOND):
            self.assertIsNone(self.source.snapshot())
        self.source.stop()
        self.assertIsNone(self.source.snapshot())

    def test_no_background_jpeg_and_expiry_during_encoding(self):
        with patch("captures._jpeg", return_value=b"encoded") as encode:
            self.video.send(compact(8))
            self.commands.send(command(1, 9, remaining=40_000_000))
            self.assertIsNone(self.received.get(timeout=3))
            encode.assert_not_called()

            def slow_encoder(packet, quality):
                clock.return_value += SECOND
                return b"late"

            encode.side_effect = slow_encoder
            with patch("captures.monotonic_ns", return_value=time.monotonic_ns()) as clock:
                self.commands.send(command(2, 10))
                self.video.send(compact(10))
                self.assertIsNone(self.received.get(timeout=3))
            encode.assert_called_once()


if __name__ == "__main__":
    unittest.main()
