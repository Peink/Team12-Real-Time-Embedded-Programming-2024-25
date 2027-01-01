"""Match local alarm commands to camera frames, independent of live viewers."""

import logging
import struct
import threading
from collections import deque
from collections.abc import Callable
from dataclasses import dataclass
from time import monotonic_ns

import zmq

from video import COMPACT, LEGACY, PRESSURE, TIMED, _decode, _jpeg, _validate_endpoint


# See mutex/modules/camera/capture_timing.hpp. Event IDs are opaque, even
# when they look like a timestamp. Only the remaining lifetime is portable.
_COMMAND = struct.Struct("<5sBQQQ")
_LIFETIME = 1_000_000_000


@dataclass(frozen=True)
class _Frame:
    key: tuple[bool, int]
    received: int
    captured: int
    packet: memoryview


@dataclass(frozen=True)
class _Request:
    key: tuple[bool, int] | None
    received: int
    budget: int


class _Matcher:
    """Pair the two independent PUB streams in either arrival order."""

    def __init__(self):
        self.frames = deque(maxlen=2)  # Memoryviews keep their ZeroMQ buffers alive.
        self.recent = deque(maxlen=64)
        self.pending: list[_Request] = []

    def _command(self, data: bytes, now: int) -> None:
        if data == b"start_capture":
            if not self.pending:
                self.pending.append(_Request(None, now, _LIFETIME))
            return
        if len(data) != _COMMAND.size:
            return
        tag, timed, event, number, remaining = _COMMAND.unpack(data)
        if (tag != b"T12C\x01" or timed > 1 or not 0 < remaining <= _LIFETIME
                or not event or event in self.recent):
            return
        self.recent.append(event)
        key = bool(timed), number if timed else number & 0xffff
        self.pending.append(_Request(key, now, remaining))

    def feed(self, now: int, command: bytes = b"", packet: memoryview | None = None):
        """Return matched (frame, deadline) pairs or None for missing photos."""
        active = [r for r in self.pending if now < r.received + r.budget]
        results = [None] * (len(self.pending) - len(active))
        self.pending = active
        if command:
            self._command(command, now)
            if len(self.pending) > 8:
                self.pending.pop(0)
                results.append(None)
        current = None
        if packet is not None and (metadata := _decode(packet, now)) is not None:
            # Pressure hints pause continuous streaming. As in aiView, these
            # packets still contain valid pixels for a single alarm photo.
            timed = len(packet) in (TIMED, PRESSURE)
            number = (struct.unpack_from("<Q", packet, COMPACT + 4)[0] if timed
                      else struct.unpack_from("=H", packet)[0])
            current = _Frame((timed, number), now, metadata[0], packet)

        waiting = []
        for request in self.pending:
            # Unnumbered legacy commands can use only an incoming frame.
            frame = current
            if request.key is not None and (not frame or frame.key != request.key):
                frame = next((f for f in reversed(self.frames) if f.key == request.key), None)
            if frame is None:
                waiting.append(request)
                continue
            # Start the budget at whichever half arrived first.
            deadline = request.received + request.budget
            deadline = min(deadline, frame.received + request.budget,
                           frame.captured + _LIFETIME)
            results.append((frame, deadline) if now < deadline else None)
        self.pending = waiting
        if current:
            self.frames.append(current)
        while self.frames and now >= self.frames[0].received + _LIFETIME:
            self.frames.popleft()
        return results


class CaptureSource:
    """Keep a bounded RGB window. Only encode JPEG when an alarm fires."""

    def __init__(self, video_endpoint: str, command_endpoint: str, quality: int,
                 on_capture: Callable[[bytes | None], None]):
        _validate_endpoint(video_endpoint)
        _validate_endpoint(command_endpoint)
        if not 1 <= quality <= 95:
            raise ValueError("Expected 1..95 JPEG quality")
        self._video = video_endpoint
        self._commands = command_endpoint
        self._quality = quality
        self._on_capture = on_capture
        self._lock = threading.Lock()
        self._latest: _Frame | None = None
        self._closed = threading.Event()
        self._worker = threading.Thread(target=self._run, name="mobile-captures", daemon=True)

    def start(self) -> None:
        self._worker.start()

    def stop(self) -> None:
        self._closed.set()
        if self._worker.is_alive():
            self._worker.join()
        with self._lock:
            self._latest = None

    def snapshot(self) -> bytes | None:
        """Get a fresh JPEG for an authentication alarm, without waiting for video."""
        with self._lock:
            frame = self._latest
        return self._encode(frame, frame.captured + _LIFETIME) if frame else None

    def _encode(self, frame: _Frame, deadline: int) -> bytes | None:
        if self._closed.is_set() or monotonic_ns() >= deadline:
            return None
        try:
            jpeg = _jpeg(frame.packet, self._quality)
        except (OSError, ValueError):
            logging.exception("Cannot encode alarm photo")
            return None
        return jpeg if not self._closed.is_set() and monotonic_ns() < deadline else None

    def _run(self) -> None:
        while not self._closed.is_set():
            try:
                with (zmq.Context() as context, context.socket(zmq.SUB) as video,
                      context.socket(zmq.SUB) as commands):
                    self._receive(video, commands)
            except (zmq.ZMQError, OSError):
                logging.exception("Capture subscriber retrying")
                with self._lock:
                    self._latest = None
                self._closed.wait(1)

    def _receive(self, video: zmq.Socket, commands: zmq.Socket) -> None:
        poller = zmq.Poller()
        for socket, address, size, limit in (
            (video, self._video, LEGACY, 2),
            (commands, self._commands, _COMMAND.size, 16),
        ):
            socket.linger = 0
            socket.maxmsgsize = size
            socket.rcvhwm = limit
            socket.rcvtimeo = 50
            socket.subscribe(b"")
            socket.connect(address)
            poller.register(socket, zmq.POLLIN)

        matcher = _Matcher()
        while not self._closed.is_set():
            ready = dict(poller.poll(50))
            command = commands.recv() if commands in ready else b""
            packet = video.recv(copy=False).buffer if video in ready else None
            matches = matcher.feed(monotonic_ns(), command, packet)
            with self._lock:
                self._latest = matcher.frames[-1] if matcher.frames else None
            self._deliver(matches)

    def _deliver(self, matches) -> None:
        for match in matches:
            image = self._encode(*match) if match else None
            if self._closed.is_set():
                return
            try:
                self._on_capture(image)
            except Exception:
                logging.exception("Alarm callback failed")
