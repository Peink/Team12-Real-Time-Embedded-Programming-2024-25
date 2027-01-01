"""One on-demand JPEG encoder for all viewers of the local door camera."""

import io
import logging
import re
import struct
import threading
from functools import reduce
from ipaddress import IPv4Address, IPv4Network
from operator import xor
from time import monotonic_ns, perf_counter_ns

import zmq
from PIL import Image


# Keep in sync with mutex/modules/camera/video_packet.hpp. The publisher
# sends one message per frame and uses native byte order for the sequence.
SIZE = (640, 480)
COMPACT = 2 + SIZE[0] * SIZE[1] * 3
LEGACY = 2 * COMPACT - 2
TIMED = COMPACT + 20
PRESSURE = TIMED + 2
FRESH_NS = 1_500_000_000


def _decode(packet: memoryview, received: int) -> tuple[int, bool] | None:
    """Return the frame time and keypad pressure flag for a valid packet."""
    if len(packet) in (COMPACT, LEGACY):
        return received, False
    if len(packet) not in (TIMED, PRESSURE):
        return None
    pressure = len(packet) == PRESSURE
    tag, version, number, captured = struct.unpack_from("<3sBQQ", packet, COMPACT)
    if tag != b"T12" or version != (2 if pressure else 1):
        return None
    if pressure and (packet[-2] != 1 or reduce(xor, packet[COMPACT:]) != 0):
        return None
    if number & 0xFFFF != struct.unpack_from("=H", packet)[0]:
        return None
    # Both processes run on the same Pi, sharing CLOCK_MONOTONIC.
    if not captured or not 0 <= received - captured < FRESH_NS:
        return None
    return captured, pressure


def _jpeg(packet: memoryview, quality: int) -> bytes:
    # Do not include the sequence, legacy padding or timed metadata.
    image = Image.frombytes("RGB", SIZE, bytes(packet[2:COMPACT]))
    output = io.BytesIO()
    image.save(output, "JPEG", quality=quality)
    return output.getvalue()


def _validate_endpoint(endpoint: str) -> None:
    # The server selects the local interface. Never accept arbitrary transports.
    match = re.fullmatch(r"tcp://([0-9.]+):([1-9][0-9]{0,4})", endpoint)
    if not match or int(match[2]) > 65535:
        raise ValueError("Expected a local TCP/IPv4 video endpoint")
    host = IPv4Address(match[1])
    private = ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16")
    if not host.is_loopback and not any(host in IPv4Network(net) for net in private):
        raise ValueError("Expected a loopback or private IPv4 address")


class VideoSource:
    """Start once. Activate with the first viewer and deactivate with the last."""

    def __init__(self, endpoint: str, fps: int = 20, quality: int = 80):
        _validate_endpoint(endpoint)
        if not 1 <= fps <= 30 or not 1 <= quality <= 95:
            raise ValueError("Expected 1..30 fps and 1..95 JPEG quality")
        self._endpoint = endpoint
        self._period = 1_000_000_000 // fps
        self._quality = quality
        self._condition = threading.Condition()
        self._active = self._closed = False
        self._generation = 0
        self._number = 0
        self._stamp = 0
        self._frame: tuple[int, bytes] | None = None
        self._worker = threading.Thread(target=self._run, name="mobile-video", daemon=True)

    def start(self) -> None:
        self._worker.start()

    def stop(self) -> None:
        with self._condition:
            self._closed = True
            self._frame = None
            self._condition.notify()
        if self._worker.is_alive():
            self._worker.join()

    def set_active(self, active: bool) -> None:
        with self._condition:
            if self._closed or self._active == active:
                return
            self._active = active
            self._generation += 1  # Invalidate in-flight work across rapid reconnects.
            self._frame = None
            self._condition.notify()

    def latest(self) -> tuple[int, bytes] | None:
        """Return the same immutable JPEG to every client until the next frame."""
        with self._condition:
            if monotonic_ns() - self._stamp >= FRESH_NS:
                self._frame = None
            return self._frame

    def _run(self) -> None:
        while True:
            with self._condition:
                self._condition.wait_for(lambda: self._active or self._closed)
                if self._closed:
                    return
                generation = self._generation
            try:
                # Close the SUB socket when idle to avoid even the RGB traffic.
                with zmq.Context() as context, context.socket(zmq.SUB) as sub:
                    sub.linger = 0
                    sub.maxmsgsize = LEGACY
                    sub.conflate = 1
                    sub.subscribe(b"")
                    sub.connect(self._endpoint)
                    self._receive(sub, generation)
            except (zmq.ZMQError, OSError):
                logging.exception("Video worker retrying")
                with self._condition:
                    self._frame = None
                    self._condition.wait_for(
                        lambda: self._closed or self._generation != generation, 1)

    def _receive(self, sub: zmq.Socket, generation: int) -> None:
        due = barrier = 0
        pending = None
        while True:
            with self._condition:
                if self._closed or self._generation != generation:
                    return
            # Keep only the newest sample during a rate-limit interval. Still
            # consume pressure signals promptly, even at a configured 1 fps.
            timeout = 50
            if pending is not None:
                wait_ms = (due - perf_counter_ns() + 999_999) // 1_000_000
                timeout = min(timeout, max(0, wait_ms))
            if sub.poll(timeout, zmq.POLLIN):
                try:
                    packet = sub.recv(flags=zmq.DONTWAIT, copy=False).buffer
                except zmq.Again:
                    continue
                metadata = _decode(packet, monotonic_ns())
                if metadata is not None:
                    captured, pressure = metadata
                    if pressure:
                        barrier = max(barrier, captured)
                        pending = None
                        with self._condition:
                            self._frame = None
                    elif captured > barrier:
                        # Distinct legacy/compact frames can arrive within
                        # the same clock tick. Always replace the pending one.
                        pending = packet, captured
            now = perf_counter_ns()
            if pending is None or now < due:
                continue
            due = now + self._period
            packet, captured = pending
            jpeg = _jpeg(packet, self._quality)
            pending = None
            with self._condition:
                if self._closed or self._generation != generation:
                    return
                self._number += 1  # Independent of 16-bit rollover or a restarted PUB.
                self._stamp = captured
                self._frame = self._number, jpeg
