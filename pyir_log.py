"""
Central logging for Instant Replay.

Levels: TRACE < INFO < WARNING < ERROR.  Producers call hub.log(...) from any thread (cheap: one
level check + queue.put).  A single writer thread formats lines, writes the file, rotates it, keeps
the in-memory ring buffer for the GUI and takes care of corruption protection:

  * rotation       when the file reaches max size: pyir.log -> pyir.1.log -> pyir.2.log ...
                   (optionally gzip-compressed), oldest backup deleted
  * checkpoints    every N seconds a line "#CHECKPOINT lines=<n> crc32=<hex>" covering everything
                   written since the previous checkpoint; verify_file() recomputes them
  * durability     flush on every warning/error and fsync every few seconds, flush+fsync on rotate/exit
  * crash recovery on start a previous log that ends mid-line is repaired; a log with NUL bytes,
                   invalid UTF-8 or failed checkpoints is kept aside as pyir.corrupt-<time>.log
  * I/O errors     disk full / locked file never crashes the app: lines keep going to the ring buffer,
                   a single warning is raised and writing resumes by itself when possible
"""

from __future__ import annotations

import gzip
import os
import platform
import queue
import re
import sys
import threading
import time
import traceback
import zlib
from collections import deque
from datetime import datetime
from pathlib import Path
from typing import Any

LEVELS = {"TRACE": 5, "INFO": 20, "WARNING": 30, "ERROR": 40}
LEVEL_NAMES = ("TRACE", "INFO", "WARNING", "ERROR")
RING_SIZE = 20000                 # entries kept in memory for the GUI log view
CHECKPOINT_TAG = "#CHECKPOINT"
_CP_RE = re.compile(rb"#CHECKPOINT lines=(\d+) crc32=([0-9a-f]{8})")


class LogOptions:
    def __init__(self, max_mb: float = 10, backups: int = 3, compress: bool = False,
                 rotate_on_start: bool = True, integrity: bool = True, fsync_s: float = 5.0,
                 checkpoint_s: float = 60.0) -> None:
        self.max_mb, self.backups, self.compress = max_mb, backups, compress
        self.rotate_on_start, self.integrity = rotate_on_start, integrity
        self.fsync_s, self.checkpoint_s = fsync_s, checkpoint_s

    @property
    def max_bytes(self) -> int:
        return int(self.max_mb * 1024 * 1024) if self.max_mb and self.max_mb > 0 else 0


class _Ctl:
    def __init__(self, kind: str, level: str, done: threading.Event, note: str = "") -> None:
        self.kind, self.level, self.done, self.note = kind, level, done, note


# ---------------------------------------------------------------------------
# verification (also used by the GUI "Verify integrity" button)
# ---------------------------------------------------------------------------

def verify_file(path: Path) -> dict[str, Any]:
    rep: dict[str, Any] = {"path": str(path), "ok": True, "lines": 0, "checkpoints": 0,
                           "checkpoint_failures": 0, "nul_bytes": 0, "bad_utf8": 0,
                           "partial_last_line": False, "problems": [], "size": 0}
    path = Path(path)
    try:
        opener = gzip.open if path.suffix == ".gz" else open
        rep["size"] = path.stat().st_size
        crc, count = 0, 0
        last_raw = b""
        with opener(path, "rb") as f:
            for raw in f:
                last_raw = raw
                rep["lines"] += 1
                if b"\x00" in raw:
                    rep["nul_bytes"] += raw.count(b"\x00")
                try:
                    raw.decode("utf-8")
                except UnicodeDecodeError:
                    rep["bad_utf8"] += 1
                m = _CP_RE.search(raw)
                if m and CHECKPOINT_TAG.encode() in raw:
                    rep["checkpoints"] += 1
                    if int(m.group(1)) != count or int(m.group(2), 16) != crc:
                        rep["checkpoint_failures"] += 1
                    crc, count = 0, 0
                else:
                    crc = zlib.crc32(raw, crc)
                    count += 1
        if last_raw and not last_raw.endswith(b"\n"):
            rep["partial_last_line"] = True
    except (OSError, EOFError, zlib.error) as e:
        rep["problems"].append(f"cannot read the file completely: {type(e).__name__}: {e}")
    if rep["nul_bytes"]:
        rep["problems"].append(f"{rep['nul_bytes']} NUL byte(s) (typical for a disk or power failure)")
    if rep["bad_utf8"]:
        rep["problems"].append(f"{rep['bad_utf8']} line(s) with invalid text encoding")
    if rep["checkpoint_failures"]:
        rep["problems"].append(f"{rep['checkpoint_failures']} integrity checkpoint(s) do not match "
                               "(lines were lost or altered)")
    if rep["partial_last_line"]:
        rep["problems"].append("the file ends in the middle of a line (unclean shutdown)")
    rep["ok"] = not rep["problems"]
    return rep


def quick_check(path: Path, tail: int = 262144) -> dict[str, Any]:
    """Cheap start-up check of the previous log: NUL bytes, bad text and a half-written last line in the last
    `tail` bytes. (The complete check with the integrity checkpoints is verify_file / the Verify button.)"""
    rep: dict[str, Any] = {"path": str(path), "ok": True, "lines": 0, "checkpoints": 0, "checkpoint_failures": 0,
                           "nul_bytes": 0, "bad_utf8": 0, "partial_last_line": False, "problems": [], "size": 0}
    try:
        size = Path(path).stat().st_size
        rep["size"] = size
        with open(path, "rb") as f:
            f.seek(max(0, size - tail))
            data = f.read()
        if size > tail:
            data = data[data.find(b"\n") + 1:]
        rep["nul_bytes"] = data.count(b"\x00")
        try:
            data.decode("utf-8")
        except UnicodeDecodeError:
            rep["bad_utf8"] = 1
        rep["partial_last_line"] = bool(data) and not data.endswith(b"\n")
    except OSError as e:
        rep["problems"].append(f"cannot read the file completely: {type(e).__name__}: {e}")
    if rep["nul_bytes"]:
        rep["problems"].append(f"{rep['nul_bytes']} NUL byte(s) (typical for a disk or power failure)")
    if rep["bad_utf8"]:
        rep["problems"].append("invalid text encoding")
    if rep["partial_last_line"]:
        rep["problems"].append("the file ends in the middle of a line (unclean shutdown)")
    rep["ok"] = not rep["problems"]
    return rep


def describe_report(rep: dict[str, Any]) -> str:
    head = f"{Path(rep['path']).name}: {rep['lines']} line(s), {rep['size']} bytes, " \
           f"{rep['checkpoints']} checkpoint(s) checked"
    if rep["ok"]:
        return head + " - OK, no corruption found"
    return head + "\n  " + "\n  ".join("PROBLEM: " + p for p in rep["problems"])


# ---------------------------------------------------------------------------
# the hub
# ---------------------------------------------------------------------------

class LogHub:
    def __init__(self) -> None:
        self._q: queue.SimpleQueue = queue.SimpleQueue()
        self._lock = threading.Lock()
        self._level = LEVELS["INFO"]
        self._level_name = "INFO"
        self._ring: deque = deque(maxlen=RING_SIZE)
        self._pending: list = []
        self._fh = None
        self.path: Path | None = None
        self.generation = 0
        self._echo = False
        self.counts = {"WARNING": 0, "ERROR": 0}
        self._writer: threading.Thread | None = None
        self._closing = False
        self.opts = LogOptions()
        self._bytes = 0
        self._crc = 0
        self._lines = 0
        self._last_cp = time.time()
        self._last_sync = time.time()
        self._dirty = False
        self.rotations = 0
        self.io_errors = 0
        self._io_warned = False
        self._startup_notes: list[tuple[str, str]] = []

    # ---- lifecycle -------------------------------------------------------
    def start(self, path: Path, level_name: str, opts: LogOptions | None = None,
              echo: bool = False) -> None:
        self.path = Path(path)
        self.path.parent.mkdir(parents=True, exist_ok=True)
        if opts is not None:
            self.opts = opts
        self._level_name = level_name if level_name in LEVELS else "INFO"
        self._level = LEVELS[self._level_name]
        self._echo = echo
        self._closing = False
        append = self._recover_previous()
        self._open("ab" if append else "wb")
        self._writer = threading.Thread(target=self._run, name="log-writer", daemon=True)
        self._writer.start()
        self._banner(session_append=append)

    def _banner(self, session_append: bool = False) -> None:
        from pyir_paths import APP_DIR
        self.log("INFO", "app", ("=== new session (appending to the existing log) ===" if session_append
                                 else "=== log started ===") + f" | log level {self._level_name}")
        self.log("INFO", "app", f"python {platform.python_version()} on {platform.platform()}")
        self.log("INFO", "app", f"tool directory: {APP_DIR}")
        self.log("INFO", "app", f"log file: {self.path} | rotation: "
                 f"{self.opts.max_mb:g} MB x {self.opts.backups} backup(s)"
                 f"{' gzip' if self.opts.compress else ''} | integrity checkpoints "
                 f"{'on' if self.opts.integrity else 'off'}")
        for lvl, msg in self._startup_notes:
            self.log(lvl, "log", msg)
        self._startup_notes.clear()

    def close(self) -> None:
        if self._writer is None:
            return
        self._closing = True
        self._q.put(None)
        self._writer.join(timeout=4)
        self._writer = None

    @property
    def level_name(self) -> str:
        return self._level_name

    def configure(self, opts: LogOptions) -> None:
        """Change rotation / integrity options on the fly (no restart, log is kept)."""
        self.opts = opts

    # ---- producing -------------------------------------------------------
    def log(self, level: str, component: str, msg: str) -> None:
        if LEVELS[level] < self._level:
            return
        self._q.put((time.time(), level, component, threading.current_thread().name, msg))

    def logger(self, component: str) -> "Logger":
        return Logger(self, component)

    def reset(self, new_level: str, note: str = "") -> None:
        """Discard the CURRENT log file and start over (used when the logging level changes)."""
        old = self._level_name
        self._level_name = new_level if new_level in LEVELS else "INFO"
        self._level = LEVELS[self._level_name]
        done = threading.Event()
        self._q.put(_Ctl("reset", self._level_name, done,
                         note or f"logging level changed {old} -> {self._level_name}"))
        done.wait(5)

    # ---- consuming -------------------------------------------------------
    def drain(self) -> tuple[list, int]:
        with self._lock:
            out, self._pending = self._pending, []
            return out, self.generation

    def snapshot(self, last: int | None = None) -> list:
        with self._lock:
            items = list(self._ring)
        return items[-last:] if last else items

    def file_size(self) -> int:
        try:
            return self.path.stat().st_size if self.path else 0
        except OSError:
            return 0

    def status(self) -> dict[str, Any]:
        return {"path": str(self.path), "size": self.file_size(), "rotations": self.rotations,
                "io_errors": self.io_errors, "level": self._level_name}

    def files(self) -> list[Path]:
        if not self.path:
            return []
        p = self.path
        out = [p] if p.exists() else []
        out += sorted(p.parent.glob(f"{p.stem}.*{p.suffix}*"))
        return out

    def verify(self, path: Path | None = None) -> list[dict[str, Any]]:
        """Verify one file (or the current log and every backup)."""
        self._sync(True)
        targets = [Path(path)] if path else self.files()
        return [verify_file(t) for t in targets]

    # ---- formatting ------------------------------------------------------
    @staticmethod
    def format_entry(e: tuple) -> str:
        ts, level, comp, thread, msg = e
        t = datetime.fromtimestamp(ts)
        head = f"{t:%Y-%m-%d %H:%M:%S}.{int(ts * 1000) % 1000:03d} | {level:<7} | {comp:<8} | {thread:<14} | "
        lines = str(msg).splitlines() or [""]
        return head + lines[0] + "".join("\n" + " " * 4 + ln for ln in lines[1:])

    # ---- file handling (writer thread only) ----------------------------------
    def _open(self, mode: str) -> None:
        try:
            self._fh = open(self.path, mode, buffering=1 << 16)
            self._bytes = self.path.stat().st_size if mode == "ab" else 0
        except OSError as e:
            self._fh = None
            self._io_problem(e)
        self._crc, self._lines = 0, 0
        self._last_cp = time.time()

    def _io_problem(self, e: Exception) -> None:
        self.io_errors += 1
        if not self._io_warned:
            self._io_warned = True
            ent = (time.time(), "WARNING", "log", "log-writer",
                   f"cannot write the log file ({type(e).__name__}: {e}); logging continues in memory "
                   "and the file is retried automatically")
            with self._lock:
                self._ring.append(ent)
                self._pending.append(ent)
                self.counts["WARNING"] += 1

    def _write(self, text: str, count: bool = True) -> None:
        b = (text + "\n").encode("utf-8", "replace")
        if self._fh is None:
            self._reopen_if_possible()
            if self._fh is None:
                return
        try:
            self._fh.write(b)
        except (OSError, ValueError) as e:
            self._io_problem(e)
            self._fh = None
            return
        self._bytes += len(b)
        if count:
            self._crc = zlib.crc32(b, self._crc)
            self._lines += text.count("\n") + 1
        self._dirty = True

    def _reopen_if_possible(self) -> None:
        if time.time() - self._last_sync < 2.0:
            return
        self._last_sync = time.time()
        try:
            self._fh = open(self.path, "ab", buffering=1 << 16)
            self._io_warned = False
            self._bytes = self.path.stat().st_size
        except OSError:
            self._fh = None

    def _flush_py(self) -> None:
        """Hand buffered lines to the OS (cheap). fsync to the disk happens every fsync_s."""
        if self._fh is not None and self._dirty:
            try:
                self._fh.flush()
            except (OSError, ValueError) as e:
                self._io_problem(e)

    def _sync(self, force: bool = False) -> None:
        if self._fh is None or not (self._dirty or force):
            return
        try:
            self._fh.flush()
            os.fsync(self._fh.fileno())
            self._dirty = False
        except (OSError, ValueError) as e:
            self._io_problem(e)
        self._last_sync = time.time()

    def _checkpoint(self) -> None:
        if self._lines == 0 or self._fh is None:
            return
        text = self.format_entry((time.time(), "INFO", "log", "log-writer",
                                  f"{CHECKPOINT_TAG} lines={self._lines} crc32={self._crc:08x}"))
        self._write(text, count=False)
        self._crc, self._lines = 0, 0
        self._last_cp = time.time()
        self._sync(True)

    def _rotate(self) -> None:
        if self._fh is None or self.path is None:
            return
        if self.opts.integrity:
            self._checkpoint()
        self._sync(True)
        try:
            self._fh.close()
        except OSError:
            pass
        self._fh = None
        p, n = self.path, int(self.opts.backups)
        stem, suf = p.stem, p.suffix

        def bk(i: int, gz: bool) -> Path:
            return p.with_name(f"{stem}.{i}{suf}{'.gz' if gz else ''}")
        try:
            if n <= 0:
                p.unlink(missing_ok=True)
            else:
                for gz in (False, True):
                    bk(n, gz).unlink(missing_ok=True)
                for i in range(n - 1, 0, -1):
                    for gz in (False, True):
                        if bk(i, gz).exists():
                            os.replace(bk(i, gz), bk(i + 1, gz))
                os.replace(p, bk(1, False))
                if self.opts.compress:
                    try:
                        with open(bk(1, False), "rb") as src, gzip.open(bk(1, True), "wb", 6) as dst:
                            while True:
                                chunk = src.read(1 << 20)
                                if not chunk:
                                    break
                                dst.write(chunk)
                        bk(1, False).unlink(missing_ok=True)
                    except OSError:
                        pass
        except OSError as e:
            self._io_problem(e)
        self._open("wb")
        self.rotations += 1
        self._write(self.format_entry((time.time(), "INFO", "log", "log-writer",
                                       f"=== log rotated (#{self.rotations}); earlier lines are in "
                                       f"{stem}.1{suf}{'.gz' if self.opts.compress else ''} ===")))

    def _recover_previous(self) -> bool:
        """Check/repair the log left by the previous run. Returns True if we should append to it."""
        p = self.path
        try:
            if not p.exists() or p.stat().st_size == 0:
                return False
        except OSError:
            return False
        rep = quick_check(p)                    # only the tail: a full verify of a 10 MB log costs a second at start
        damaged = bool(rep["nul_bytes"] or rep["bad_utf8"] or rep["checkpoint_failures"]
                       or any(s.startswith("cannot read") for s in rep["problems"]))
        if damaged:
            dest = p.with_name(f"{p.stem}.corrupt-{datetime.now():%Y%m%d-%H%M%S}{p.suffix}")
            try:
                os.replace(p, dest)
                self._startup_notes.append(
                    ("WARNING", f"the previous log file was damaged ({'; '.join(rep['problems'])}); "
                                f"it was kept as {dest.name}"))
            except OSError:
                pass
            return False
        if rep["partial_last_line"]:
            try:
                with open(p, "ab") as f:
                    f.write(b"\n")
                self._startup_notes.append(("WARNING", "the previous log ended in the middle of a line "
                                                       "(unclean shutdown); the line was closed"))
            except OSError:
                pass
        if self.opts.rotate_on_start:
            prev = p.with_name(p.stem + ".previous" + p.suffix)
            try:
                os.replace(p, prev)
            except OSError:
                pass
            return False
        return True

    # ---- writer thread ---------------------------------------------------
    def _handle(self, e: tuple) -> None:
        self._write(self.format_entry(e))
        if e[1] in ("WARNING", "ERROR"):
            self._sync(True)
        with self._lock:
            self._ring.append(e)
            self._pending.append(e)
            if e[1] in self.counts:
                self.counts[e[1]] += 1
        if self._echo and LEVELS[e[1]] >= LEVELS["INFO"]:
            try:
                print(self.format_entry(e), flush=True)
            except Exception:
                pass
        mb = self.opts.max_bytes
        if mb and self._bytes >= mb:
            self._rotate()

    def _housekeeping(self) -> None:
        now = time.time()
        if self.opts.integrity and now - self._last_cp >= self.opts.checkpoint_s:
            self._checkpoint()
        if self._dirty and now - self._last_sync >= max(0.5, float(self.opts.fsync_s)):
            self._sync()

    def _do_reset(self, c: _Ctl) -> None:
        try:
            if self._fh:
                self._fh.close()
        except OSError:
            pass
        self._open("wb")
        with self._lock:
            self._ring.clear()
            self._pending = []
            self.counts = {"WARNING": 0, "ERROR": 0}
            self.generation += 1
        self._handle((time.time(), "INFO", "app", "log-writer",
                      f"log file restarted from scratch: {c.note}"))
        self._sync(True)
        c.done.set()

    def _run(self) -> None:
        while True:
            try:
                item = self._q.get(timeout=0.25)
            except queue.Empty:
                self._flush_py()          # idle: make lines visible to anyone tailing the file
                self._housekeeping()
                if self._closing:
                    break
                continue
            if item is None:
                break
            if isinstance(item, _Ctl):
                if item.kind == "reset":
                    self._do_reset(item)
                continue
            self._handle(item)
            self._housekeeping()
        if self.opts.integrity:
            self._checkpoint()
        self._sync(True)
        try:
            if self._fh:
                self._fh.close()
        except OSError:
            pass


class Logger:
    def __init__(self, hub: LogHub, component: str) -> None:
        self.hub, self.component = hub, component

    def trace(self, msg: str) -> None:
        self.hub.log("TRACE", self.component, msg)

    def info(self, msg: str) -> None:
        self.hub.log("INFO", self.component, msg)

    def warning(self, msg: str) -> None:
        self.hub.log("WARNING", self.component, msg)

    def error(self, msg: str) -> None:
        self.hub.log("ERROR", self.component, msg)

    def exception(self, msg: str) -> None:
        self.hub.log("ERROR", self.component, f"{msg}\n{traceback.format_exc().rstrip()}")


hub = LogHub()


def install_excepthooks() -> None:
    """Route uncaught exceptions (main thread and worker threads) into the log."""
    app = hub.logger("app")

    def _hook(exc_type, exc, tb):
        app.error("UNCAUGHT EXCEPTION\n" + "".join(traceback.format_exception(exc_type, exc, tb)).rstrip())

    def _thook(args):
        app.error(f"UNCAUGHT EXCEPTION in thread {getattr(args.thread, 'name', '?')}\n"
                  + "".join(traceback.format_exception(args.exc_type, args.exc_value,
                                                       args.exc_traceback)).rstrip())
    sys.excepthook = _hook
    threading.excepthook = _thook
