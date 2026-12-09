"""
Continuous circular buffer ("clock ring") for the recorded MPEG-TS stream.

FFmpeg writes ONE continuous MPEG-TS stream to a pipe; this module stores it in a ring of fixed size (a file
on disk, or RAM) exactly like the hand of a clock sweeping around a dial:

  * New data is written at the head; the oldest data is released from the tail as time moves on, 1:1.
    There are no 5-second files that vanish all at once. The ring always holds the last `window` seconds
    plus the part of the GOP before it that is needed to start decoding (at most one keyframe interval).
  * Every keyframe is indexed while the stream arrives (video PID found from PAT/PMT, random-access flag and
    PTS read from the transport packets) - saving a clip needs NO ffprobe: the start is the last keyframe at or
    before (now - seconds) and the bytes are streamed straight into FFmpeg.
  * While a clip is being read the region is pinned: the writer never overwrites it.

Pure Python, no Qt, no FFmpeg calls.
"""

from __future__ import annotations

import os
import threading
from collections import deque
from pathlib import Path
from typing import Any

TS = 188
_VIDEO_TYPES = {0x01, 0x02, 0x10, 0x1B, 0x24, 0x42}          # MPEG-1/2/4 video, H.264, HEVC, CAVS


# =============================================================================== transport stream scanner
class TsScanner:
    """Finds the video PID (PAT -> PMT), remembers the PAT / PMT packets, reports keyframes and PTS."""

    def __init__(self) -> None:
        self._wrap, self._prev = 0, None
        self.frame_off: int | None = None           # offset (in the last scanned chunk) of its newest video frame start
        self.last_pts: float | None = None         # seconds, unwrapped, of the newest video PES seen
        self.new_run()

    def new_run(self) -> None:
        """A new FFmpeg process starts a new stream (new tables). PTS unwrapping is kept: time continues."""
        self.pmt_pid: int | None = None
        self.video_pid: int | None = None
        self.tables: list[bytes] = []
        self._pat: bytes | None = None
        self._pmt: bytes | None = None
        self._needle: bytes | None = None

    def _unwrap(self, raw: int) -> int:
        if self._prev is not None:
            if raw + (1 << 32) < self._prev:
                self._wrap += 1
            elif raw > self._prev + (1 << 32) and self._wrap > 0:
                self._wrap -= 1
        self._prev = raw
        return raw + self._wrap * (1 << 33)

    @staticmethod
    def _payload_start(chunk: bytes, i: int) -> int:
        afc = (chunk[i + 3] >> 4) & 3
        if not afc & 1:
            return -1
        return i + 5 + chunk[i + 4] if afc & 2 else i + 4

    def _find_tables(self, chunk: bytes) -> None:
        for i in range(0, len(chunk) - TS + 1, TS):
            if chunk[i] != 0x47 or not chunk[i + 1] & 0x40:
                continue
            pid = ((chunk[i + 1] & 0x1F) << 8) | chunk[i + 2]
            ps = self._payload_start(chunk, i)
            if ps < 0 or ps >= i + TS - 1:
                continue
            sec = ps + 1 + chunk[ps]
            try:
                if pid == 0 and self.pmt_pid is None and chunk[sec] == 0x00:
                    slen = ((chunk[sec + 1] & 0x0F) << 8) | chunk[sec + 2]
                    for p in range(sec + 8, min(sec + 3 + slen - 4, i + TS - 3), 4):
                        prog = (chunk[p] << 8) | chunk[p + 1]
                        if prog != 0:
                            self.pmt_pid = ((chunk[p + 2] & 0x1F) << 8) | chunk[p + 3]
                            self._pat = bytes(chunk[i:i + TS])
                            break
                elif self.pmt_pid is not None and pid == self.pmt_pid and self.video_pid is None \
                        and chunk[sec] == 0x02:
                    slen = ((chunk[sec + 1] & 0x0F) << 8) | chunk[sec + 2]
                    pil = ((chunk[sec + 10] & 0x0F) << 8) | chunk[sec + 11]
                    p, end = sec + 12 + pil, min(sec + 3 + slen - 4, i + TS - 5)
                    while p + 5 <= end:
                        st, epid = chunk[p], ((chunk[p + 1] & 0x1F) << 8) | chunk[p + 2]
                        if st in _VIDEO_TYPES:
                            self.video_pid = epid
                            self._pmt = bytes(chunk[i:i + TS])
                            break
                        p += 5 + (((chunk[p + 3] & 0x0F) << 8) | chunk[p + 4])
            except IndexError:
                continue
        if self.video_pid is not None and self._pat and self._pmt:
            self.tables = [self._pat, self._pmt]
            self._needle = bytes([0x47, 0x40 | (self.video_pid >> 8), self.video_pid & 0xFF])

    def scan(self, chunk: bytes) -> list[tuple[int, float]]:
        """chunk: whole 188-byte packets. -> [(byte offset of the packet, pts seconds)] for every keyframe."""
        keys: list[tuple[int, float]] = []
        self.frame_off = None
        if self._needle is None:
            self._find_tables(chunk)
            if self._needle is None:
                return keys
        needle, pos = self._needle, 0
        while True:
            i = chunk.find(needle, pos)
            if i < 0:
                break
            pos = i + 1
            if i % TS or i + TS > len(chunk):
                continue
            afc = (chunk[i + 3] >> 4) & 3
            key, off = False, i + 4
            if afc & 2:
                alen = chunk[i + 4]
                key = alen > 0 and bool(chunk[i + 5] & 0x40)
                off = i + 5 + alen
            if not afc & 1 or off + 14 > i + TS:
                continue
            if chunk[off:off + 3] == b"\x00\x00\x01" and chunk[off + 7] & 0x80:
                p = chunk[off + 9:off + 14]
                raw = (((p[0] >> 1) & 7) << 30) | (p[1] << 22) | ((p[2] >> 1) << 15) | (p[3] << 7) | (p[4] >> 1)
                t = self._unwrap(raw) / 90000.0
                self.last_pts = t
                self.frame_off = i
                if key:
                    keys.append((i, t))
        return keys


# =============================================================================== storage back-ends
class _DiskStore:
    def __init__(self, path: Path, cap: int) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        self.path = path
        self.w = open(path, "w+b", buffering=0)
        self.w.truncate(cap)
        self.r = open(path, "rb", buffering=0)

    def write(self, off: int, data: bytes) -> None:
        self.w.seek(off)
        self.w.write(data)

    def read(self, off: int, n: int) -> bytes:
        self.r.seek(off)
        return self.r.read(n)

    def close(self) -> None:
        for f in (self.w, self.r):
            try:
                f.close()
            except OSError:
                pass
        try:
            self.path.unlink()
        except OSError:
            pass


class _RamStore:
    def __init__(self, cap: int) -> None:
        self.buf = bytearray(cap)

    def write(self, off: int, data: bytes) -> None:
        self.buf[off:off + len(data)] = data

    def read(self, off: int, n: int) -> bytes:
        return bytes(self.buf[off:off + n])

    def close(self) -> None:
        self.buf = bytearray()


# =============================================================================== the ring
class Snapshot:
    def __init__(self, spans: list[tuple[int, int]], tables: list[bytes], t0: float, t1: float, total: int) -> None:
        self.spans, self.tables, self.t0, self.t1, self.total = spans, tables, t0, t1, total

    @property
    def seconds(self) -> float:
        return max(0.0, self.t1 - self.t0)


class ClockRing:
    """capacity bytes, `window` seconds. Thread safe: feed() from the reader thread, everything else anywhere."""

    def __init__(self, path: Path | None, capacity: int, window: float, in_ram: bool = False, fmt: str = "mpegts", keyframe_interval: float = 2.0) -> None:
        self.fmt = (fmt or "mpegts").lower()
        self.kf_interval = max(0.5, float(keyframe_interval))
        self._t0_wall = None
        self._last_synthetic_kf = -999.0
        self._stream_header = bytearray()
        self.cap = int(capacity)
        self.window = float(window)
        self.store: Any = _RamStore(self.cap) if in_ram or path is None else _DiskStore(path, self.cap)
        self.in_ram = isinstance(self.store, _RamStore)
        self.scanner = TsScanner()
        self.lock = threading.RLock()
        self.entries: deque[list] = deque()          # [seq, offset, length, t_end]
        self.keys: deque[tuple[int, int, float]] = deque()   # (entry seq, offset inside entry, pts)
        self.head = 0
        self.seq = 0
        self.pins = 0
        self.mark: tuple[int, int] | None = None        # (entry seq, offset) where the newest frame starts
        self.overflow: deque[tuple[bytes, list, float | None, int | None]] = deque()
        self.forced_evictions = 0
        self.bytes_in = 0
        self.last_time: float | None = None
        self.closed = False

    # ---- info --------------------------------------------------------------------------------------
    @property
    def last_pts(self) -> float | None:
        return self.scanner.last_pts

    def used(self) -> int:
        with self.lock:
            return sum(e[2] for e in self.entries)

    def span(self) -> float:
        """Seconds of media currently held (newest video time - oldest keyframe time)."""
        with self.lock:
            if self.keys and self.last_time is not None:
                return max(0.0, self.last_time - self.keys[0][2])
            return 0.0

    def new_run(self) -> None:
        with self.lock:
            self.scanner.new_run()

    # ---- writing -----------------------------------------------------------------------------------
    def feed(self, data: bytes) -> None:
        """data: stream chunk in order (188-byte packets for mpegts, or arbitrary muxer blocks for matroska/nut/mp4)."""
        if not data or self.closed:
            return
        import time as _time
        if self.fmt in ("mpegts", "mpegtsraw", "ts"):
            keys = self.scanner.scan(data)
            fo = self.scanner.frame_off
            t = self.scanner.last_pts
        else:
            now_w = _time.monotonic()
            if self._t0_wall is None:
                self._t0_wall = now_w
            t = now_w - self._t0_wall
            self.scanner.last_pts = t
            if len(self._stream_header) < 65536 and self.bytes_in < 65536:
                take = min(len(data), 65536 - len(self._stream_header))
                self._stream_header.extend(data[:take])
                self.scanner.tables = [bytes(self._stream_header)]
            keys = []
            # Detect EBML Cluster (0x1F43B675) for matroska, NUT syncpoint, or periodic interval
            idx_cl = data.find(b"\x1f\x43\xb6\x75")
            if idx_cl >= 0:
                keys.append((idx_cl, t))
                self._last_synthetic_kf = t
            elif t - self._last_synthetic_kf >= self.kf_interval:
                keys.append((0, t))
                self._last_synthetic_kf = t
            fo = len(data)
        with self.lock:
            self.bytes_in += len(data)
            if t is not None:
                self.last_time = t
            if self.overflow and not self.pins:
                self._flush_overflow()
            if self.pins and not self._room(len(data)):
                self.overflow.append((data, keys, t, fo))      # a clip is being read: never overwrite it
                return
            self._store(data, keys, t, fo)
            self._release()

    def _flush_overflow(self) -> None:
        while self.overflow and not self.pins:
            data, keys, t, fo = self.overflow.popleft()
            self._store(data, keys, t, fo)
        self._release()

    def _tail_off(self) -> int:
        return self.entries[0][1]

    def _room(self, n: int) -> bool:
        """Is there free space for n bytes at the head (wrapping if needed)?"""
        if n > self.cap:
            return False
        if not self.entries:
            return True
        tail = self._tail_off()
        if self.head >= tail:
            return self.head + n <= self.cap or n <= tail
        return self.head + n <= tail

    def _store(self, data: bytes, keys: list[tuple[int, float]], t: float | None, fo: int | None = None) -> None:
        n = len(data)
        while not self._room(n):
            if not self.entries:
                break
            self._evict_front(forced=True)
        if self.entries and self.head >= self._tail_off() and self.head + n > self.cap:
            self.head = 0                                       # wrap: the dial comes round
        elif not self.entries:
            self.head = 0
        self.store.write(self.head, data)
        self.seq += 1
        self.entries.append([self.seq, self.head, n, t])
        for off, kt in keys:
            self.keys.append((self.seq, off, kt))
        if fo is not None:
            self.mark = (self.seq, fo)
        self.head += n
        if self.head >= self.cap:
            self.head = 0

    def _evict_front(self, forced: bool = False) -> None:
        e = self.entries.popleft()
        if forced:
            self.forced_evictions += 1
        while self.keys and self.keys[0][0] <= e[0]:
            self.keys.popleft()

    def _release(self) -> None:
        """Let the oldest data go as time moves on: keep everything from the last keyframe at or before
        (newest - window); drop whole entries before it."""
        if self.pins or self.last_time is None:
            return
        limit = self.last_time - self.window
        while len(self.keys) >= 2 and self.keys[1][2] <= limit:
            seq1 = self.keys[1][0]
            self.keys.popleft()
            while self.entries and self.entries[0][0] < seq1:
                self.entries.popleft()

    # ---- reading (saving a clip) ------------------------------------------------------------------
    def snapshot(self, seconds: float | None = None, t_end: float | None = None) -> Snapshot | None:
        """Pin the data of the last `seconds` up to `t_end` (the exact hotkey press timestamp). Call release() when finished."""
        with self.lock:
            if not self.keys or self.last_time is None or not self.entries:
                return None
            end_pts = min(self.last_time, float(t_end)) if t_end is not None else self.last_time
            want = float(seconds) if seconds else self.window
            target = max(self.keys[0][2], end_pts - want)
            key = self.keys[0]
            for k in self.keys:
                if k[2] <= target:
                    key = k
                else:
                    break
            spans: list[tuple[int, int]] = []
            started = False
            total = 0
            mark = self.mark
            actual_end = end_pts
            for e in self.entries:
                if mark and e[0] > mark[0] and t_end is None:
                    break                                          # after the newest frame start: incomplete frame
                if t_end is not None and e[3] is not None and e[3] > end_pts + 0.05 and started:
                    actual_end = e[3]
                    break                                          # strictly stop at hotkey press timestamp
                if not started:
                    if e[0] != key[0]:
                        continue
                    started = True
                    off, ln = e[1] + key[1], e[2] - key[1]
                    if t_end is None and mark and e[0] == mark[0]:
                        ln = max(0, mark[1] - key[1])
                else:
                    off, ln = e[1], e[2]
                    if t_end is None and mark and e[0] == mark[0]:
                        ln = mark[1]
                if ln <= 0:
                    continue
                if spans and spans[-1][0] + spans[-1][1] == off:
                    spans[-1] = (spans[-1][0], spans[-1][1] + ln)
                else:
                    spans.append((off, ln))
                total += ln
                if e[3] is not None:
                    actual_end = e[3]
            if not spans:
                return None
            self.pins += 1
            return Snapshot(spans, list(self.scanner.tables), key[2], max(key[2], min(end_pts, actual_end)), total)

    def read_snapshot(self, snap: Snapshot, block: int = 4 << 20):
        """Generator of byte blocks: the PAT/PMT packets first, then the snapshot data in order."""
        if snap.tables:
            yield b"".join(snap.tables)
        for off, ln in snap.spans:
            done = 0
            while done < ln:
                n = min(block, ln - done)
                chunk = self.store.read(off + done, n)
                if not chunk:
                    return
                yield chunk
                done += len(chunk)

    def release(self) -> None:
        with self.lock:
            self.pins = max(0, self.pins - 1)
            if not self.pins:
                self._flush_overflow()
                self._release()

    # ---- end ---------------------------------------------------------------------------------------
    def close(self) -> None:
        with self.lock:
            self.closed = True
            self.store.close()
            self.entries.clear()
            self.keys.clear()
            self.overflow.clear()
