"""
Instant Replay - core engine (no GUI)  v3

  Engine           one long-lived FFmpeg process + WASAPI loopback audio + rolling segments.
                   NEW: detects a lost screen capture (DXGI_ERROR_ACCESS_LOST when a fullscreen game
                   starts, resolution change ...) even though FFmpeg keeps running audio-only, restarts
                   the capture and KEEPS the buffer (timestamps continue seamlessly).
  commands         automatic recording / save commands + editable templates
  ProcessWatcher   turns recording on only while chosen programs (cs2.exe ...) are running
  clip helpers     list clips, thumbnails, focus metadata, retention
  capture_selftest records a few frames and checks they are not black / empty

Console mode:  python pyir_core.py --help        (the GUI is pyir_gui.py)
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import queue
import re
import shutil
import subprocess
import sys
import threading
import time
from collections import deque
from datetime import datetime
from pathlib import Path
from types import SimpleNamespace
from typing import Any, Callable

try:
    import pyaudiowpatch as pyaudio
except ImportError:
    pyaudio = None
try:
    import psutil
except ImportError:
    psutil = None

import pyir_ffmpeg as ff
import pyir_resources as rs
import pyir_win as win
from pyir_ring import ClockRing
from pyir_log import (LEVEL_NAMES, LEVELS, RING_SIZE, LogOptions, boot_early, describe_report, export_logs_by_levels, hub,
                      install_excepthooks, verify_file)
from pyir_paths import (FROZEN, APP_DIR, CLIP_META_PATH, CONFIG_PATH, ESSENTIALS_DIR, FFMPEG_LOG_DIR,
                        LOG_PATH, NOWIN, THUMB_DIR)
from pyir_settings import (SCHEMA, SEGMENT_SECONDS, SETTINGS, RESTART_KEYS, apply_tools, coerce,
                           defaults, load_config, parse_bitrate, parse_process_list, parse_profiles, parse_region,
                           parse_resolution, restart_needed, save_config, soft_warnings, validate_all)

APP_NAME = "Instant Replay"
APP_VERSION = "4.0"
_applog = hub.logger("app")


def log_options(cfg: dict[str, Any]) -> LogOptions:
    return LogOptions(max_mb=cfg["log_max_size_mb"], backups=cfg["log_backups"],
                      compress=cfg["log_compress"], rotate_on_start=cfg["log_rotate_on_start"],
                      integrity=cfg["log_integrity"], fsync_s=cfg["log_fsync_seconds"])


# ===========================================================================
# Audio devices
# ===========================================================================

PROBE_CODE = (
    "import json,pyaudiowpatch as p;a=p.PyAudio();d=a.get_default_wasapi_loopback();"
    "print(json.dumps({'name':d['name'],'rate':int(d['defaultSampleRate']),"
    "'ch':int(d['maxInputChannels'])}));a.terminate()"
)
SCAN_CODE = """
import json, pyaudiowpatch as p
a = p.PyAudio()
names = [d['name'] for d in a.get_loopback_device_info_generator()]
try:
    default = a.get_default_wasapi_loopback()['name']
except Exception:
    default = None
print(json.dumps({'devices': names, 'default': default}))
a.terminate()
"""


def _probe_argv(kind: str) -> list[str]:
    """How to run a probe in a fresh process: `python -c` from source, the exe itself when frozen."""
    if FROZEN:
        return [sys.executable, "--pyir-probe", kind]
    return [sys.executable, "-c", PROBE_CODE if kind == "default" else SCAN_CODE]


def probe_main(kind: str) -> None:
    """Entry point of `pyir_gui.exe --pyir-probe default|scan` (used by the frozen build)."""
    exec(PROBE_CODE if kind == "default" else SCAN_CODE, {})


def probe_default_loopback() -> dict | None:
    """Ask a fresh Python process which device is the Windows default output right now
    (PortAudio caches its device list inside a running process)."""
    try:
        r = subprocess.run(_probe_argv("default"), capture_output=True, text=True,
                           timeout=20, **NOWIN)
        return json.loads(r.stdout.strip().splitlines()[-1]) if r.returncode == 0 else None
    except Exception:
        return None


def scan_wasapi_subprocess() -> tuple[list[str], str | None] | None:
    try:
        r = subprocess.run(_probe_argv("scan"), capture_output=True, text=True,
                           timeout=25, **NOWIN)
        if r.returncode != 0:
            hub.log("WARNING", "audio", f"device scan failed: {r.stderr.strip()[-300:]}")
            return None
        d = json.loads(r.stdout.strip().splitlines()[-1])
        return d["devices"], d["default"]
    except Exception as e:
        hub.log("WARNING", "audio", f"device scan failed: {type(e).__name__}: {e}")
        return None


def dshow_devices(cfg: dict[str, Any]) -> list[str]:
    try:
        r = subprocess.run([cfg["ffmpeg_path"], "-hide_banner", "-list_devices", "true", "-f", "dshow",
                            "-i", "dummy"], capture_output=True, text=True, encoding="utf-8",
                           errors="replace", timeout=15, **NOWIN)
    except (OSError, subprocess.TimeoutExpired):
        return []
    names: list[str] = []
    in_audio = False
    for line in (r.stderr or "").splitlines():
        m = re.search(r'"(.+?)" \(audio\)', line)
        if m:
            names.append(m.group(1))
            continue
        if "DirectShow audio devices" in line:
            in_audio = True
        elif "DirectShow video devices" in line:
            in_audio = False
        elif in_audio:
            m = re.search(r'"(.+?)"', line)
            if m and not m.group(1).startswith("@device") and "Alternative name" not in line:
                names.append(m.group(1))
    return list(dict.fromkeys(names))


def find_loopback(pa, name: str):
    if not name or name.lower() == "default":
        return pa.get_default_wasapi_loopback()
    devs = list(pa.get_loopback_device_info_generator())
    for d in devs:
        if name.lower() in d["name"].lower():
            return d
    raise RuntimeError(f'no loopback device matching "{name}". Available: {[d["name"] for d in devs]}')


def find_loopback_exact(pa, name: str):
    for d in pa.get_loopback_device_info_generator():
        if d["name"] == name:
            return d
    return pa.get_default_wasapi_loopback()


class FormatChanged(Exception):
    """The new default device uses a different sample rate / channel count."""


class LoopbackAudio:
    """WASAPI loopback -> raw s16le PCM on a gap-free, wall-clock-paced timeline."""

    def __init__(self, name: str, offset_ms: int) -> None:
        self.L = hub.logger("audio")
        if pyaudio is None:
            raise RuntimeError("pyaudiowpatch is missing:  pip install pyaudiowpatch")
        self.pa = pyaudio.PyAudio()
        self.lock = threading.RLock()
        try:
            self.dev = find_loopback(self.pa, name)
        except Exception:
            self.pa.terminate()
            raise
        self.follow_default = not name or name.lower() == "default"
        self.rate = int(self.dev["defaultSampleRate"])
        self.ch = int(self.dev["maxInputChannels"])
        self.offset = max(0, offset_ms) / 1000.0
        self.q: queue.Queue[bytes] = queue.Queue()
        self.stop_evt = threading.Event()
        self.stream = None
        self.stat = {"frames_written": 0, "frames_padded": 0, "frames_dropped": 0, "chunks": 0}
        tag = "  (Windows default output)" if self.follow_default else ""
        self.L.info(f"capturing {self.dev['name']} | {self.rate} Hz, {self.ch} ch{tag}")

    @property
    def device_name(self) -> str:
        return self.dev["name"]

    def open_stream(self) -> None:
        def cb(data, frames, t, status):
            self.q.put(data)
            return (None, pyaudio.paContinue)

        with self.lock:
            self.stream = self.pa.open(format=pyaudio.paInt16, channels=self.ch, rate=self.rate,
                                       input=True, input_device_index=self.dev["index"],
                                       frames_per_buffer=self.rate // 100, stream_callback=cb)
        self.L.trace(f"audio stream opened on device index {self.dev['index']}")

    def switch_device(self, name: str) -> None:
        """Move the capture to another loopback device without touching the pump / FFmpeg."""
        with self.lock:
            try:
                if self.stream:
                    self.stream.stop_stream()
                    self.stream.close()
            except Exception:
                pass
            self.stream = None
            self.pa.terminate()                    # forces a fresh device enumeration
            self.pa = pyaudio.PyAudio()
            dev = find_loopback_exact(self.pa, name)
            if int(dev["defaultSampleRate"]) != self.rate or int(dev["maxInputChannels"]) != self.ch:
                raise FormatChanged(dev["name"])
            self.dev = dev
            self.open_stream()
            while not self.q.empty():
                try:
                    self.q.get_nowait()
                except queue.Empty:
                    break
        self.L.info(f"now recording: {dev['name']}")

    def start_pump(self, sink) -> None:
        threading.Thread(target=self._pump, args=(sink,), name="audio-pump", daemon=True).start()

    def _pump(self, sink) -> None:
        fb = self.ch * 2
        try:
            # The audio clock starts the moment FFmpeg is launched so the audio timeline can never
            # begin AFTER the video timeline (that would stall the video capture).
            t0 = time.perf_counter() - self.offset
            written = 0
            while not self.stop_evt.is_set():
                time.sleep(0.01)
                try:
                    while True:
                        data = self.q.get_nowait()
                        expected = int((time.perf_counter() - t0) * self.rate)
                        n = len(data) // fb
                        if written - expected > self.rate // 4:
                            self.stat["frames_dropped"] += n
                            continue
                        sink.write(data)
                        written += n
                        self.stat["frames_written"] += n
                        self.stat["chunks"] += 1
                except queue.Empty:
                    pass
                deficit = int((time.perf_counter() - t0) * self.rate) - written
                if deficit > int(self.rate * 0.03):       # silence / stall -> pad with zeros
                    sink.write(b"\0" * deficit * fb)
                    written += deficit
                    self.stat["frames_padded"] += deficit
                sink.flush()
        except (BrokenPipeError, OSError, ValueError) as e:
            self.L.trace(f"audio pump ended: {type(e).__name__}: {e}")

    def stop(self) -> None:
        self.stop_evt.set()
        with self.lock:
            try:
                if self.stream:
                    self.stream.stop_stream()
                    self.stream.close()
                self.pa.terminate()
            except Exception:
                pass
        self.L.trace("audio capture stopped")


# ===========================================================================
# FFmpeg commands
# ===========================================================================

DEFAULT_PRESET = {"nvenc": "p4", "amf": "", "qsv": "", "libx264": "veryfast", "libx265": "veryfast"}
LOSSLESS_AUDIO = ("flac", "alac", "wavpack", "tta", "pcm_", "s302m")
AUDIO_ALIASES = {"mp3": "libmp3lame", "opus": "libopus", "vorbis": "libvorbis"}


class _PcmFormat:
    rate, ch = 48000, 2


def encoder_family(enc: str) -> str:
    for fam in ("nvenc", "amf", "qsv"):
        if fam in enc:
            return fam
    return enc if enc in ("libx264", "libx265") else "generic"


def scale_bitrate(text: str, k: float) -> str:
    m = re.fullmatch(r"([\d.]+)\s*([kKmM]?)", str(text).strip())
    return f"{float(m.group(1)) * k:g}{m.group(2)}" if m else str(text)


def ffmpeg_loglevel(cfg: dict[str, Any]) -> str:
    if cfg["loglevel"] == "auto":
        return "info" if cfg["log_level"] == "TRACE" else "warning"
    return cfg["loglevel"]


def capture_input_args(c: SimpleNamespace) -> tuple[list[str], bool]:
    """(FFmpeg input arguments, produces GPU frames?)"""
    if c.capture == "ddagrab":
        return (["-f", "lavfi", "-i",
                 f"ddagrab=output_idx={c.monitor}:framerate={c.fps}:draw_mouse={int(c.draw_mouse)}"], True)
    if c.capture == "gfxcapture":
        target = f"window_exe={c.capture_window}" if c.capture_window else f"monitor_idx={c.monitor}"
        return (["-f", "lavfi", "-i",
                 f"gfxcapture={target}:max_framerate={c.fps}:capture_cursor={int(c.draw_mouse)}"], True)
    if c.capture == "gdigrab":
        a = [*ff.tq(c.ffmpeg_path, 512), "-f", "gdigrab", "-framerate", str(c.fps),
             "-draw_mouse", str(int(c.draw_mouse))]
        if c.region:
            x, y, w, h = parse_region(c.region)
            a += ["-offset_x", str(x), "-offset_y", str(y), "-video_size", f"{w}x{h}"]
        return a + ["-i", "desktop"], False
    return ["-re", "-f", "lavfi", "-i", f"testsrc2=size=1280x720:rate={c.fps}"], False


def video_filter(c: SimpleNamespace, gpu_frames: bool) -> str | None:
    fam = encoder_family(c.video_encoder)
    res = parse_resolution(c.resolution)
    pix = "nv12" if fam in ("nvenc", "amf", "qsv") else "yuv420p"
    if gpu_frames and c.zero_copy and fam == "nvenc" and res is None:
        return None
    chain: list[str] = []
    if gpu_frames:
        chain += ["hwdownload", "format=bgra"]
    if res is not None:
        chain.append(f"scale={res[0]}:{res[1]}:flags=bicubic")
    chain.append(f"format={pix}")
    return ",".join(chain)


def video_encoder_args(c: SimpleNamespace) -> list[str]:
    enc, fam, rc = c.video_encoder, encoder_family(c.video_encoder), c.rate_control
    br = c.video_bitrate
    peak = c.max_bitrate or scale_bitrate(br, 1.5)
    q = str(c.quality)
    preset = c.preset or DEFAULT_PRESET.get(fam, "")
    tune = c.tune.strip()
    a: list[str] = ["-c:v", enc]
    if fam == "nvenc":
        if preset:
            a += ["-preset", preset]
        t = "ll" if tune.lower() == "auto" else ("" if tune.lower() == "none" else tune)
        if t:
            a += ["-tune", t]
        a += {"cbr": ["-rc", "cbr", "-b:v", br, "-maxrate", br, "-bufsize", br],
              "vbr": ["-rc", "vbr", "-b:v", br, "-maxrate", peak, "-bufsize", scale_bitrate(br, 2)],
              "cq": ["-rc", "vbr", "-cq", q, "-b:v", "0"]}[rc]
        a += ["-forced-idr", "1"]
    elif fam == "amf":
        usage = "lowlatency" if tune.lower() == "auto" else ("" if tune.lower() == "none" else tune)
        if usage:
            a += ["-usage", usage]
        if preset:
            a += ["-quality", preset]
        a += {"cbr": ["-rc", "cbr", "-b:v", br],
              "vbr": ["-rc", "vbr_peak", "-b:v", br, "-maxrate", peak],
              "cq": ["-rc", "cqp", "-qp_i", q, "-qp_p", q, "-qp_b", q]}[rc]
        a += ["-forced_idr", "1"]
    elif fam == "qsv":
        if preset:
            a += ["-preset", preset]
        a += {"cbr": ["-b:v", br, "-maxrate", br], "vbr": ["-b:v", br, "-maxrate", peak],
              "cq": ["-global_quality", q]}[rc]
    elif fam in ("libx264", "libx265"):
        if preset:
            a += ["-preset", preset]
        if tune.lower() not in ("auto", "none", ""):
            a += ["-tune", tune]
        a += {"cbr": ["-b:v", br, "-maxrate", br, "-bufsize", br],
              "vbr": ["-b:v", br, "-maxrate", peak, "-bufsize", scale_bitrate(br, 2)],
              "cq": ["-crf", q]}[rc]
        if enc == "libx265":
            a += ["-x265-params", "log-level=error"]
    else:                                        # any other encoder: generic, conservative options
        if preset:
            a += ["-preset", preset]
        if tune.lower() not in ("auto", "none", ""):
            a += ["-tune", tune]
        a += {"cbr": ["-b:v", br, "-maxrate", br, "-bufsize", br], "vbr": ["-b:v", br, "-maxrate", peak],
              "cq": ["-q:v", q]}[rc]
    if fam == "nvenc" and getattr(c, "gpu_encoder_index", -1) >= 0:
        a += ["-gpu", str(c.gpu_encoder_index)]
    if getattr(c, "encoder_threads", 0):
        a += ["-threads", str(c.encoder_threads)]
    if c.profile:
        a += ["-profile:v", c.profile]
    if c.extra_video_args.strip():
        a += c.extra_video_args.split()
    return a


def _get(c: Any, key: str, default: Any = None) -> Any:
    return c.get(key, default) if isinstance(c, dict) else getattr(c, key, default)


def effective_mode(c: Any) -> str:
    """'ring' (continuous circular buffer) or 'segments' (classic files). A hand-written recording command
    that does not write to pipe:1 forces segments, because the ring needs the stream on stdout."""
    if _get(c, "buffer_mode", "ring") != "ring":
        return "segments"
    ov = (_get(c, "record_cmd_override", "") or "").strip()
    return "segments" if ov and "pipe:1" not in ov else "ring"


def seg_format(c: Any) -> str:
    if effective_mode(c) == "ring":
        return (_get(c, "ring_format", "mpegts") or "mpegts").strip()
    return (_get(c, "segment_format", "mpegts") or "mpegts").strip()


def ring_capacity_bytes(c: Any) -> int:
    """Size of the ring: the data of buffer + keyframe lead + slack, from the bitrates (or the setting)."""
    mb = int(_get(c, "ring_size_mb", 0) or 0)
    if mb:
        return mb << 20
    vb = parse_bitrate(_get(c, "video_bitrate", "12M")) or 12e6
    rc = _get(c, "rate_control", "cbr")
    if rc == "vbr":
        vb = parse_bitrate(_get(c, "max_bitrate", "")) or vb * 1.5
    elif rc == "cq":
        vb = 40e6                                    # unknown: assume a busy picture
    ab = 0.0
    if _get(c, "audio_source", "wasapi") != "none":
        name = audio_codec_name(c if not isinstance(c, dict) else SimpleNamespace(**c))
        ab = 48000 * 2 * 16 if name == "s302m" or name.startswith("pcm_") else (
            parse_bitrate(_get(c, "audio_bitrate", "160k")) or 160e3)
    bps = (vb + ab) * 1.12                           # transport stream overhead
    secs = float(_get(c, "buffer_seconds", 300)) + 2 * float(_get(c, "keyframe_seconds", 2.0)) + 10
    return max(32 << 20, int(bps / 8 * secs * 1.35))  # +35 %: bitrate peaks, and a clip being read


def audio_codec_name(c: SimpleNamespace) -> str:
    """The encoder that is really used. MPEG-TS cannot carry plain PCM: SMPTE 302M (s302m) is the PCM
    carrier it accepts (48 kHz, 2/4/6/8 channels, needs -strict -2)."""
    name = AUDIO_ALIASES.get(c.audio_codec, c.audio_codec)
    if name.startswith("pcm_") and seg_format(c).lower() in ("mpegts", "mpegtsraw"):
        return "s302m"
    return name


def segment_ext(c: SimpleNamespace) -> str:
    return ff.muxer_ext(c.ffmpeg_path, seg_format(c) or "mpegts")


def audio_encoder_args(c: SimpleNamespace) -> list[str]:
    codec = audio_codec_name(c)
    filters = []
    if abs(c.audio_gain_db) > 1e-9:
        filters.append(f"volume={c.audio_gain_db:g}dB")
    filters.append("aresample=async=1000:first_pts=0")
    a = ["-c:a", codec]
    if not codec.startswith(LOSSLESS_AUDIO):
        a += ["-b:a", c.audio_bitrate]
    rate, chans = c.audio_sample_rate, c.audio_channels
    if codec == "s302m":                              # SMPTE 302M: 48 kHz and 2 / 4 / 6 / 8 channels only
        rate, chans = 48000, (2 if chans == 1 else chans)
    a += ["-ar", str(rate), "-ac", str(chans), "-af", ",".join(filters)]
    if c.extra_audio_args.strip():
        a += c.extra_audio_args.split()
    return a


def build_cmd(c: SimpleNamespace, seg_dir: Path, nseg: int, audio: Any | None, start_number: int = 0,
              ts_offset: float = 0.0, template: bool = False) -> list[str]:
    """The automatic recording command. template=True keeps {placeholders} for the values that change
    from run to run (executable, folders, PCM format, segment numbering, timestamp offset)."""
    cmd: list[str] = ["{ffmpeg}" if template else c.ffmpeg_path, "-hide_banner",
                      "-loglevel", ffmpeg_loglevel(vars(c)), "-y",
                      "-nostats", "-progress", "pipe:2", "-stats_period", "0.5"]
    if getattr(c, "filter_threads", 0):
        cmd += ["-filter_threads", str(c.filter_threads)]
    ring = effective_mode(c) == "ring"
    inp, gpu_frames = capture_input_args(c)
    cmd += inp
    have_audio = c.audio_source != "none"
    if c.audio_source == "wasapi":
        cmd += ["-f", "s16le", "-ar", "{pcm_rate}" if template else str(audio.rate),
                "-ac", "{pcm_channels}" if template else str(audio.ch),
                *ff.tq(c.ffmpeg_path, 4096), "-probesize", "65536", "-analyzeduration", "100000",
                "-i", "pipe:0"]
    elif c.audio_source == "dshow":
        cmd += [*ff.tq(c.ffmpeg_path, 4096), "-use_wallclock_as_timestamps", "1",
                "-audio_buffer_size", "50", "-f", "dshow", "-i", f"audio={c.dshow_device}"]
    cmd += video_encoder_args(c)
    vf = video_filter(c, gpu_frames)
    if vf:
        cmd += ["-vf", vf]
    kf = float(getattr(c, "keyframe_seconds", SEGMENT_SECONDS)) if ring else SEGMENT_SECONDS
    cmd += ["-force_key_frames", f"expr:gte(t,n_forced*{kf:g})", "-fps_mode", "cfr",
            "-r", str(c.fps)]
    if have_audio:
        cmd += audio_encoder_args(c) + ["-map", "0:v", "-map", "1:a"]
    if have_audio and audio_codec_name(c) in ff.STRICT_AUDIO:
        cmd += ["-strict", "-2"]                         # experimental encoders (s302m ...)
    cmd += ["-output_ts_offset", "{ts_offset}" if template else f"{ts_offset:.3f}"]
    if ring:                                   # ONE continuous stream on stdout; the ring stores it
        rfmt = getattr(c, "ring_format", "mpegts") or "mpegts"
        if rfmt == "mpegts":
            cmd += ["-f", "mpegts", "-mpegts_flags", "+pat_pmt_at_frames", "-muxdelay", "0", "-muxpreload", "0",
                    "-flush_packets", "1", "pipe:1"]
        elif rfmt == "mp4":
            cmd += ["-f", "mp4", "-movflags", "frag_keyframe+empty_moov+default_base_moof", "-flush_packets", "1", "pipe:1"]
        else:
            cmd += ["-f", rfmt, "-flush_packets", "1", "pipe:1"]
        return cmd
    fmt = seg_format(c)
    ext = segment_ext(c)
    cmd += ["-f", "segment", "-segment_time", str(SEGMENT_SECONDS), "-segment_format", fmt,
            "-segment_wrap", "{segment_wrap}" if template else str(nseg),
            "-segment_start_number", "{segment_start}" if template else str(start_number),
            f"{{segment_dir}}/seg_%03d.{ext}" if template else str(seg_dir / f"seg_%03d.{ext}")]
    return cmd


def _record_values(c, seg_dir: Path, nseg: int, audio, start_number: int, ts_offset: float) -> dict[str, str]:
    return {"ffmpeg": c.ffmpeg_path, "segment_dir": str(seg_dir), "segment_wrap": str(nseg),
            "segment_start": str(start_number), "ts_offset": f"{ts_offset:.3f}",
            "pcm_rate": str(getattr(audio, "rate", 48000)), "pcm_channels": str(getattr(audio, "ch", 2))}


def record_argv(c: SimpleNamespace, seg_dir: Path, nseg: int, audio: Any | None, start_number: int = 0,
                ts_offset: float = 0.0) -> list[str]:
    """What actually runs: the custom command if one is set, otherwise the automatic one."""
    if c.record_cmd_override.strip():
        toks = ff.split_cmdline(c.record_cmd_override)
        return ff.expand_tokens(toks, _record_values(c, seg_dir, nseg, audio, start_number, ts_offset), {})
    return build_cmd(c, seg_dir, nseg, audio, start_number, ts_offset)


def record_template(cfg: dict[str, Any]) -> str:
    c = SimpleNamespace(**cfg)
    return ff.join_cmdline(build_cmd(c, Path("<segments>"), 62, _PcmFormat(), template=True))


def record_preview(cfg: dict[str, Any]) -> str:
    c = SimpleNamespace(**cfg)
    seg = Path(cfg["segment_dir"]) if cfg["segment_dir"] else Path("<segments>")
    return ff.join_cmdline(record_argv(c, seg, cfg["buffer_seconds"] // SEGMENT_SECONDS + 2, _PcmFormat()))


def save_template(cfg: dict[str, Any]) -> str:
    vc = (cfg.get("clip_video_codec") or "copy").strip()
    c_args = ["-c", "copy"] if vc == "copy" else ["-c:v", vc, "-c:a", "copy"]
    toks = ["{ffmpeg}", "-hide_banner", "-loglevel", "error", "-y", "-fflags", "+genpts", "{input_opts}", "-i", "{input}",
            *c_args]
    if cfg["audio_source"] != "none":
        if cfg["clip_audio"] == "aac":
            toks += ["-c:a", "aac", "-b:a", "320k"]
        elif audio_codec_name(SimpleNamespace(**cfg)) == "s302m":
            toks += ["-c:a", "pcm_s16le"]        # s302m (the PCM carrier of MPEG-TS) cannot go into mp4 / mkv as is
    toks += ["-avoid_negative_ts", "make_zero", "{trim}", "{metadata}"]
    if cfg["container"] == "mp4":
        if cfg["clip_faststart"]:
            toks += ["-movflags", "+faststart"]
        if "hevc" in cfg["video_encoder"] or cfg["video_encoder"] == "libx265":
            toks += ["-tag:v", "hvc1"]
    toks.append("{output}")
    return ff.join_cmdline(toks)


def save_argv(cfg: dict[str, Any], src: Path, out: Path, trim: list[str], meta: list[str],
              input_opts: list[str] | None = None) -> list[str]:
    text = cfg["save_cmd_override"].strip() or save_template(cfg)
    return ff.expand_tokens(ff.split_cmdline(text),
                            {"ffmpeg": cfg["ffmpeg_path"], "input": str(src), "output": str(out)},
                            {"trim": trim, "metadata": meta, "input_opts": input_opts or []})


def save_preview(cfg: dict[str, Any]) -> str:
    return ff.join_cmdline(save_argv(cfg, Path("<segments>/_join." + ff.muxer_ext(cfg["ffmpeg_path"], cfg["segment_format"])), Path("<clips>/Replay.mp4"),
                                     ["-t", "299.900"],
                                     ["-metadata", "title=Window title", "-metadata", "comment=Program: game.exe"]))


def command_warnings(cfg: dict[str, Any]) -> list[str]:
    """Advice about codec / container combinations (never blocks)."""
    w: list[str] = []
    if cfg["buffer_mode"] == "ring" and effective_mode(cfg) == "segments":
        w.append("this custom recording command does not write to pipe:1, so the circular buffer cannot be used: "
                 "the classic segment buffer is used instead (press Reset to go back to the ring)")
        return w + _custom_cmd_warnings(cfg)
    if effective_mode(cfg) == "segments" and cfg["segment_format"].strip().lower() not in ("mpegts", "mpegtsraw"):
        w.append(f"segment container '{cfg['segment_format']}': use the codec test button to make sure it carries "
                 "your video and audio codec; segments are joined with the concat demuxer")
        return w + _custom_cmd_warnings(cfg)
    if AUDIO_ALIASES.get(cfg["audio_codec"], cfg["audio_codec"]).startswith("pcm_") and cfg["audio_source"] != "none":
        w.append("MPEG-TS cannot carry plain PCM: s302m (48 kHz, needs -strict -2) is used automatically instead")
    if not ff.ts_compatible(cfg["video_encoder"], "video"):
        w.append(f"video encoder '{cfg['video_encoder']}' is probably not carried by the rolling MPEG-TS "
                 "buffer; recording may fail (H.264 / HEVC / MPEG-2 / MPEG-4 are safe)")
    if cfg["audio_source"] != "none" and not ff.ts_compatible(
            AUDIO_ALIASES.get(cfg["audio_codec"], cfg["audio_codec"]), "audio"):
        w.append(f"audio codec '{cfg['audio_codec']}' is probably not carried by the rolling MPEG-TS "
                 "buffer (AAC, MP3, MP2, AC3, E-AC3, Opus and PCM are safe)")
    return w + _custom_cmd_warnings(cfg)


def _custom_cmd_warnings(cfg: dict[str, Any]) -> list[str]:
    w: list[str] = []
    cmd = cfg["record_cmd_override"].strip()
    if cmd:
        if effective_mode(cfg) == "segments":
            if "segment" not in cmd:
                w.append("the custom recording command has no segment muxer: the segment buffer needs "
                         "'-f segment ... {segment_dir}/seg_%03d.ts'")
            if "{segment_dir}" not in cmd and "seg_%03d" not in cmd:
                w.append("the custom recording command does not write seg_%03d.ts files into the buffer folder")
        elif "mpegts" not in cmd:
            w.append("the ring buffer needs the stream as MPEG-TS on stdout:  ... -f mpegts ... pipe:1")
        if cfg["audio_source"] == "wasapi" and "pipe:0" not in cmd:
            w.append("audio source is WASAPI but the custom command has no '-i pipe:0' input")
        if "{ts_offset}" not in cmd:
            w.append("without '-output_ts_offset {ts_offset}' the buffer is cleared whenever the capture "
                     "restarts (the timeline cannot continue)")
    return w


# ===========================================================================
# clips: names, metadata, retention, thumbnails
# ===========================================================================

VIDEO_EXTS = {".mp4", ".mkv"}
_meta_lock = threading.Lock()


def clip_meta_load() -> dict[str, dict]:
    try:
        return json.loads(CLIP_META_PATH.read_text(encoding="utf-8"))
    except Exception:
        return {}


def clip_meta_set(name: str, data: dict) -> None:
    with _meta_lock:
        m = clip_meta_load()
        m[name] = data
        try:
            tmp = CLIP_META_PATH.with_suffix(".tmp")
            tmp.write_text(json.dumps(m, indent=1, ensure_ascii=False), encoding="utf-8")
            os.replace(tmp, CLIP_META_PATH)
        except OSError as e:
            hub.log("WARNING", "clips", f"could not write clip metadata: {e}")


def expand_clip_name(template: str, focus: dict | None, tag: bool = True, include_window: bool = True, now_dt: datetime | None = None) -> str:
    """Clip name formatted as Replay_DAY_DD-MM-YYYY_HH-MM-SS-MS_Process-Name_Window-Title."""
    f = focus or {}
    dt = now_dt or datetime.now()
    ms = f"{int(dt.microsecond / 1000):03d}"
    proc = win.sanitize_name(Path(f.get("process", "")).stem, 35).replace("_", "-") if f.get("process") else "Desktop"
    title = win.sanitize_name(f.get("title", ""), 45).replace("_", "-") if f.get("title") else "Screen"
    if not include_window:
        title = ""
    t = (template or "").strip()
    # Upgrade legacy default template automatically to the v4 standard
    if not t or t in ("Replay_{process}_%Y-%m-%d_%H-%M-%S", "Replay_%Y-%m-%d_%H-%M-%S"):
        t = "Replay_%A_%d-%m-%Y_%H-%M-%S-%f_{process}_{window}"
    t = t.replace("%f", ms).replace("{ms}", ms).replace("{day}", dt.strftime("%A"))
    if "{process}" not in t:
        t += "_{process}"
    if include_window and title and "{window}" not in t:
        t += "_{window}"
    name = t.replace("{process}", proc).replace("{window}", title)
    name = dt.strftime(name)
    return re.sub(r"_{2,}", "_", name).strip(" ._") or "Replay"


def clip_target(clip_dir: Path, name: str, container: str) -> Path:
    target = clip_dir / f"{name}.{container}"
    n = 1
    while target.exists():
        target = clip_dir / f"{name}_{n}.{container}"
        n += 1
    return target


def list_clips(clip_dir: Path) -> list[dict]:
    out = []
    try:
        for p in clip_dir.iterdir():
            if p.suffix.lower() in VIDEO_EXTS and p.is_file():
                st = p.stat()
                out.append({"path": p, "name": p.name, "size": st.st_size, "mtime": st.st_mtime})
    except OSError:
        pass
    out.sort(key=lambda d: d["mtime"], reverse=True)
    return out


def apply_retention(clip_dir: Path, keep_count: int, keep_gb: float) -> int:
    """Delete the oldest clips beyond the limits. Returns how many were removed."""
    if not keep_count and not keep_gb:
        return 0
    clips = list_clips(clip_dir)                       # newest first
    doomed: list[dict] = []
    if keep_count and len(clips) > keep_count:
        doomed += clips[keep_count:]
        clips = clips[:keep_count]
    if keep_gb:
        total = sum(c["size"] for c in clips)
        while clips and total > keep_gb * 1e9:
            c = clips.pop()
            doomed.append(c)
            total -= c["size"]
    for c in doomed:
        try:
            tp = thumbnail_path(c["path"])
            c["path"].unlink()
            tp.unlink(missing_ok=True)
            hub.log("INFO", "clips", f"retention: deleted {c['name']} ({human_size(c['size'])})")
        except OSError as e:
            hub.log("WARNING", "clips", f"retention: could not delete {c['name']}: {e}")
    return len(doomed)


def thumbnail_path(clip: Path) -> Path:
    st = clip.stat()
    key = f"{clip.resolve()}|{st.st_size}|{int(st.st_mtime)}"
    return THUMB_DIR / (hashlib.sha1(key.encode("utf-8", "replace")).hexdigest()[:20] + ".jpg")


def make_thumbnail(cfg: dict[str, Any], clip: Path, width: int = 480) -> Path | None:
    L = hub.logger("thumbs")
    try:
        out = thumbnail_path(clip)
    except OSError as e:
        L.warning(f"thumbnail: cannot stat {clip}: {e}")
        return None
    if out.exists() and out.stat().st_size > 0:
        return out
    THUMB_DIR.mkdir(parents=True, exist_ok=True)
    for seek in (["-sseof", "-2"], ["-ss", "1"], []):
        cmd = [cfg["ffmpeg_path"], "-hide_banner", "-loglevel", "error", "-y", *seek, "-i", str(clip),
               "-frames:v", "1", "-vf", f"scale={width}:-2", "-q:v", "4", str(out)]
        try:
            r = subprocess.run(cmd, capture_output=True, text=True, timeout=30, **NOWIN)
        except (OSError, subprocess.TimeoutExpired) as e:
            L.warning(f"thumbnail attempt failed for {clip.name}: {e}")
            continue
        if r.returncode == 0 and out.exists() and out.stat().st_size > 0:
            L.trace(f"thumbnail created for {clip.name} ({' '.join(seek) or 'start'})")
            return out
    L.warning(f"could not create a thumbnail for {clip.name}")
    return None


def probe_duration(cfg: dict[str, Any], clip: Path) -> float | None:
    try:
        r = subprocess.run([cfg["ffprobe_path"], "-v", "error", "-show_entries", "format=duration",
                            "-of", "csv=p=0", str(clip)], capture_output=True, text=True, timeout=20, **NOWIN)
        return float(r.stdout.strip())
    except Exception:
        return None


def human_size(n: float) -> str:
    for unit in ("B", "KB", "MB", "GB"):
        if n < 1024 or unit == "GB":
            return f"{n:.0f} {unit}" if unit == "B" else f"{n:.1f} {unit}"
        n /= 1024
    return f"{n:.1f} GB"


def chronological_segments(files: list[Path], nseg: int) -> tuple[list[Path], Path | None]:
    """Segments oldest -> newest and the one being written (the head), worked out from the segment NUMBERS
    (the ring of files is numbered consecutively) - no probing, no reliance on file times of the newest files."""
    nums: dict[int, Path] = {}
    for p in files:
        m = re.search(r"seg_(\d+)", p.name)
        if m:
            nums[int(m.group(1))] = p
    if not nums:
        return [], None
    keys = sorted(nums)
    if len(keys) < nseg and keys[-1] - keys[0] + 1 == len(keys):
        order = keys                                    # not wrapped yet: numeric order is time order
    else:                                               # wrapped: the oldest file follows the one being written
        def mt(k: int) -> float:
            try:
                return nums[k].stat().st_mtime
            except OSError:
                return 0.0
        by_time = sorted(keys, key=mt)
        cand = by_time[:-2] or by_time                  # the two newest files by time are the ambiguous ones
        i = keys.index(cand[0])
        order = keys[i:] + keys[:i]
    return [nums[k] for k in order], nums[order[-1]]


# ===========================================================================
# Engine
# ===========================================================================

PROGRESS_KEYS = re.compile(r"^(frame|fps|stream_\d+_\d+_q|bitrate|total_size|out_time\w*|"
                           r"dup_frames|drop_frames|speed|progress)=(.*)$")
ERROR_WORDS = ("error", "failed", "invalid", "cannot", "could not", "no such", "unable", "not found",
               "denied", "unsupported")
WARN_WORDS = ("warning", "dup", "drop", "deprecated", "overrun", "underrun", "late", "discard")
HARMLESS = ("duplicated output frame", "dup!", "returning internal buffer")
CAPTURE_LOSS = ("acquirenextframe failed", "887a0026", "dxgi_error_access_lost", "access_lost", "desktop duplication access denied", "failed to configure output pad on parsed_ddagrab")
FF_LEVELS = {"quiet": -8, "panic": 0, "fatal": 8, "error": 16, "warning": 24, "info": 32,
             "verbose": 40, "debug": 48, "trace": 56}


class Engine:
    """Records continuously; save_clip() turns the buffer into a file.

    Callbacks (called from worker threads):
      on_state(state, message)   state: stopped | starting | recording | recovering | error
      on_clip(path, seconds)
      on_stats(stats)            about once per second while recording
    """
    STALL_GRACE = 15.0

    def __init__(self, cfg: dict[str, Any]) -> None:
        self.L = hub.logger("engine")
        self.on_state: Callable[[str, str], None] | None = None
        self.on_clip: Callable[[Path, float], None] | None = None
        self.on_stats: Callable[[dict], None] | None = None
        self.focus_provider: Callable[[], dict] | None = None
        self.state, self.state_msg = "stopped", ""
        self.proc: subprocess.Popen | None = None
        self.audio: LoopbackAudio | None = None
        self.tail: deque[str] = deque(maxlen=60)
        self.stats: dict[str, str] = {}
        self.buffer_filled = 0.0
        self.recoveries = 0
        self.exclusive_fs = False
        self.fs_process = ""
        self.saving = threading.Lock()
        self.lifecycle = threading.RLock()
        self._run_stop = threading.Event()
        self._threads: list[threading.Thread] = []
        self._planned_restart = False
        self._capture_lost = threading.Event()
        self._last_progress_emit = 0.0
        self._block: dict[str, str] = {}
        self._sc: SimpleNamespace | None = None      # settings of the running session
        self._s_seg_dir: Path | None = None
        self._s_nseg = 0
        self.ring: ClockRing | None = None
        self.mode = "segments"
        self.on_save_start: Callable[[], None] | None = None
        self.set_config(cfg)

    # ---- configuration -------------------------------------------------------
    def set_config(self, cfg: dict[str, Any]) -> None:
        self.cfg = dict(cfg)
        if not self.cfg.get("clip_seconds") and self.cfg.get("save_seconds"):
            self.cfg["clip_seconds"] = self.cfg["save_seconds"]
        self.c = SimpleNamespace(**self.cfg)
        self.nseg = self.c.buffer_seconds // SEGMENT_SECONDS + 2
        work = Path(self.c.work_dir) if self.c.work_dir else APP_DIR / "Instant Replay"
        default_sub = "Ring Buffer" if effective_mode(self.cfg) == "ring" else "Segments"
        if self.c.segment_dir:
            sd = Path(self.c.segment_dir)
            if sd.name in ("Segments", "Ring Buffer"):
                sd = sd.parent / default_sub
            self.seg_dir = sd
        else:
            self.seg_dir = work / default_sub
        self.clip_dir = Path(self.c.clip_dir) if self.c.clip_dir else work / "Clips"

    @property
    def running(self) -> bool:
        return self.state in ("starting", "recording", "recovering")

    def _set_state(self, state: str, msg: str = "") -> None:
        if state != self.state or msg != self.state_msg:
            self.L.info(f"state: {self.state} -> {state}" + (f" ({msg})" if msg else ""))
        self.state, self.state_msg = state, msg
        if self.on_state:
            try:
                self.on_state(state, msg)
            except Exception:
                self.L.exception("on_state callback failed")

    # ---- start / stop ----------------------------------------------------------
    def start(self) -> bool:
        with self.lifecycle:
            if self.running:
                return True
            if not self.cfg.get("_ffmpeg_ok", True):
                self._set_state("error", self.cfg.get("_ffmpeg_error") or "FFmpeg was not found")
                return False
            self._set_state("starting")
            self._run_stop = threading.Event()
            self._sc, self._s_seg_dir, self._s_nseg = self.c, self.seg_dir, self.nseg
            self.recoveries = 0
            try:
                self.seg_dir.mkdir(parents=True, exist_ok=True)
                self.clip_dir.mkdir(parents=True, exist_ok=True)
                self._launch(keep_buffer=False)
            except Exception as e:
                self.L.exception("could not start recording")
                self._set_state("error", str(e))
                return False
            stop = self._run_stop
            self._threads = []
            workers = [("watchdog", self._watchdog), ("monitor", self._monitor)]
            sc = self._sc
            if sc.audio_source == "wasapi" and not sc.audio_device and sc.follow_default_audio:
                workers.append(("audio-watch", self._watch_default_audio))
            for name, fn in workers:
                t = threading.Thread(target=fn, args=(stop,), name=name, daemon=True)
                t.start()
                self._threads.append(t)
            self._set_state("recording")
            return True

    def stop(self) -> None:
        with self.lifecycle:
            if not self.running and self.state != "error":
                return
            self.L.info("stopping recording")
            self._run_stop.set()
            self._kill_process()
            for t in self._threads:
                t.join(timeout=2)
            self._threads = []
            self._close_ring()
            self.buffer_filled = 0.0
            self._set_state("stopped")

    def restart(self) -> bool:
        self.L.info("restarting recording (buffer will be cleared)")
        self.stop()
        return self.start()

    # ---- launching FFmpeg ---------------------------------------------------------
    def _prepare_continuation(self, seg_dir: Path) -> tuple[int, float]:
        """Keep the existing buffer across a restart. Drops the newest segment (it was being written
        when the capture broke and may hold a long audio-only tail), then returns the segment number
        to continue from and the timestamp offset that makes the new timeline follow the old one."""
        files = list(seg_dir.glob(f"seg_*.{self._seg_ext()}"))
        if (self._sc.segment_format or "mpegts").strip().lower() in ff.BYTE_CONCAT:
            segs = sorted(files, key=lambda p: p.stat().st_mtime)
            if len(segs) < 2:
                self._wipe(seg_dir)
                return 0, 0.0
            last = segs[-1]
            m = re.search(r"seg_(\d+)", last.name)
            prev = segs[-2]
        else:
            order, head = chronological_segments(files, self._s_nseg)
            if len(order) < 2 or head is None:
                self._wipe(seg_dir)
                return 0, 0.0
            last, segs, prev = head, order, order[-2]
            m = re.search(r"seg_(\d+)", last.name)
        try:
            last.unlink()
        except OSError:
            pass
        try:
            r = subprocess.run([self._sc.ffprobe_path, "-v", "error", "-show_entries",
                                "format=start_time,duration", "-of", "csv=p=0", str(prev)],
                               capture_output=True, text=True, timeout=30, **NOWIN)
            start, dur = (float(x) for x in r.stdout.strip().split(",")[:2])
            end = start + dur
        except Exception as e:
            self.L.warning(f"cannot measure the buffer end ({e}); the buffer is cleared instead")
            self._wipe(seg_dir)
            return 0, 0.0
        n = int(m.group(1)) if m else 0
        self.L.info(f"keeping {len(segs) - 1} buffered segments; continuing at segment {n}, "
                    f"timeline offset {end:.2f}s")
        return n, end + 0.02

    def _seg_ext(self) -> str:
        return segment_ext(self._sc or self.c)

    def _wipe(self, seg_dir: Path) -> None:
        for old in seg_dir.glob("seg_*.*"):
            try:
                old.unlink()
            except OSError:
                pass

    def _launch(self, keep_buffer: bool = False) -> None:
        c, seg_dir, nseg = self._sc, self._s_seg_dir, self._s_nseg
        start_num, offset = 0, 0.0
        custom = c.record_cmd_override.strip()
        self.mode = effective_mode(c)
        if self.mode == "ring":
            if keep_buffer and self.ring is not None and self.ring.last_pts is not None:
                offset = self.ring.last_pts + 0.05      # the new stream continues the old timeline
                self.ring.new_run()
            else:
                self._close_ring()
                self._wipe(seg_dir)
                self.ring = self._make_ring(c, seg_dir)
        elif keep_buffer and (not custom or "{ts_offset}" in custom):
            start_num, offset = self._prepare_continuation(seg_dir)
        else:
            self._wipe(seg_dir)
        self.tail.clear()
        self.stats.clear()
        self._block.clear()
        self._capture_lost.clear()
        if not keep_buffer:
            self.buffer_filled = 0.0

        self.audio = None
        if c.audio_source == "wasapi":
            self.audio = LoopbackAudio(c.audio_device, c.audio_offset_ms)
            self.audio.open_stream()

        cmd = record_argv(c, seg_dir, nseg, self.audio, start_num, offset)
        if ff.DISABLED_INPUT_OPTS:                      # options this FFmpeg build refused earlier
            cmd = ff.strip_options(cmd, ff.DISABLED_INPUT_OPTS)
        self.L.info("FFmpeg command: " + ff.join_cmdline(cmd))
        env = os.environ.copy()
        if c.ffmpeg_report:
            FFMPEG_LOG_DIR.mkdir(parents=True, exist_ok=True)
            path = str(FFMPEG_LOG_DIR / "ffmpeg-%p-%t.log").replace("\\", "/").replace(":", r"\:")
            lvl = FF_LEVELS.get(ffmpeg_loglevel(vars(c)), 32)
            env["FFREPORT"] = f"file={path}:level={lvl}"
            self.L.info(f"FFmpeg report file enabled: {FFMPEG_LOG_DIR}")
        self.proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stderr=subprocess.PIPE,
                                     stdout=subprocess.PIPE if self.mode == "ring" else None, env=env, **NOWIN)
        self.L.info(f"FFmpeg started (pid {self.proc.pid})")
        threading.Thread(target=self._read_stderr, args=(self.proc,), name="ffmpeg-stderr", daemon=True).start()
        if self.mode == "ring":
            threading.Thread(target=self._ring_reader, args=(self.proc, self.ring), name="ring-reader",
                             daemon=True).start()
        rs.apply_ffmpeg(self.proc.pid, self.cfg)
        if self.audio:
            self.audio.start_pump(self.proc.stdin)
        if self.mode == "ring":
            r = self.ring
            self.L.info(f"circular buffer: {c.buffer_seconds}s window, keyframe every {c.keyframe_seconds:g}s, ring "
                        f"{r.cap / 1048576:.0f} MB in {'memory' if r.in_ram else 'a file in ' + str(seg_dir)} | "
                        f"clips {self.clip_dir}")
        else:
            self.L.info(f"rolling buffer: {c.buffer_seconds}s in {nseg} slots of {SEGMENT_SECONDS}s | "
                        f"segments {seg_dir} | clips {self.clip_dir}")

    def _make_ring(self, c: SimpleNamespace, seg_dir: Path) -> ClockRing:
        cap = ring_capacity_bytes(c)
        in_ram = c.ring_storage == "memory"
        if in_ram:
            free = rs.free_ram_mb()
            limit = c.ram_limit_mb or (int(free * 0.5) if free else 0)
            need = cap >> 20
            if (limit and need > limit) or (free and need > free * 0.7):
                self.L.warning(f"the ring needs {need} MB of RAM but only {limit or free} MB may be used "
                               f"(free {free} MB): the ring is kept on disk instead")
                in_ram = False
        rfmt = getattr(c, "ring_format", "mpegts") or "mpegts"
        rext = ff.muxer_ext(c.ffmpeg_path, rfmt)
        return ClockRing(None if in_ram else seg_dir / f"ring.{rext}", cap, float(c.buffer_seconds), in_ram, fmt=rfmt, keyframe_interval=float(getattr(c, "keyframe_seconds", 2.0)))

    def _close_ring(self) -> None:
        r, self.ring = self.ring, None
        if r is not None:
            try:
                r.close()
            except Exception:
                self.L.exception("closing the ring failed")

    def _ring_reader(self, proc: subprocess.Popen, ring: ClockRing) -> None:
        """FFmpeg's stdout (one MPEG-TS stream) -> whole 188-byte packets -> the ring, in small chunks so the
        ring advances continuously, like the hand of a clock."""
        pend, acc, t_last = bytearray(), bytearray(), time.monotonic()
        synced = False
        try:
            while True:
                data = proc.stdout.read1(1 << 16)
                if not data:
                    break
                pend += data
                if ring.fmt in ("mpegts", "mpegtsraw", "ts"):
                    if not synced:
                        i = pend.find(b"\x47")
                        while i >= 0 and len(pend) > i + 188 and pend[i + 188] != 0x47:
                            i = pend.find(b"\x47", i + 1)
                        if i < 0 or len(pend) <= i + 188:
                            continue
                        del pend[:i]
                        synced = True
                    n = len(pend) // 188 * 188
                    if n:
                        acc += pend[:n]
                        del pend[:n]
                else:
                    acc += pend
                    pend.clear()
                now = time.monotonic()
                if len(acc) >= 32768 or (acc and now - t_last >= 0.04):
                    ring.feed(bytes(acc))
                    acc.clear()
                    t_last = now
            if acc:
                ring.feed(bytes(acc))
        except (ValueError, OSError) as e:
            self.L.trace(f"ring reader ended: {type(e).__name__}: {e}")
        except Exception:
            self.L.exception("ring reader failed")
        self.L.trace(f"ring reader finished (pid {proc.pid})")

    def _kill_process(self) -> None:
        if self.audio:
            self.audio.stop()
        p = self.proc
        if p is not None:
            if p.poll() is None:
                if (self._sc or self.c).audio_source != "wasapi":
                    try:
                        if p.stdin:
                            p.stdin.write(b"q")
                            p.stdin.flush()
                        p.wait(timeout=6)
                        self.L.trace("FFmpeg exited after 'q'")
                    except Exception:
                        pass
                if p.poll() is None:
                    try:
                        p.terminate()
                        p.wait(timeout=4)
                    except subprocess.TimeoutExpired:
                        self.L.warning("FFmpeg did not exit after terminate(); killing it")
                        try:
                            p.kill()
                        except Exception:
                            pass
                    except Exception:
                        pass
                self.L.trace(f"FFmpeg ended with code {p.returncode}")
            # Explicitly detach/close pipes so Python's GC never triggers BufferedWriter flush OSError(22)
            for stream_attr in ("stdin", "stdout", "stderr"):
                st_obj = getattr(p, stream_attr, None)
                if st_obj is not None:
                    try:
                        if hasattr(st_obj, "detach"):
                            raw_io = st_obj.detach()
                            if raw_io is not None:
                                raw_io.close()
                        else:
                            st_obj.close()
                    except Exception:
                        pass

    # ---- FFmpeg output ----------------------------------------------------------------
    def _read_stderr(self, proc: subprocess.Popen) -> None:
        chatty = ffmpeg_loglevel(vars(self._sc or self.c)) in ("info", "verbose", "debug", "trace")
        for raw in iter(proc.stderr.readline, b""):
            line = raw.decode("utf-8", errors="replace").rstrip()
            if not line:
                continue
            m = PROGRESS_KEYS.match(line)
            if m:
                self._progress_line(m.group(1), m.group(2).strip())
                continue
            low = line.lower()
            self.tail.append(line)
            if proc is self.proc and any(w in low for w in CAPTURE_LOSS):
                self._capture_lost.set()
            if any(w in low for w in HARMLESS):
                self.L.trace(f"[ffmpeg] {line}")                # counted in the stats line, not a warning
            elif any(w in low for w in ERROR_WORDS):
                self.L.error(f"[ffmpeg] {line}")
            elif any(w in low for w in WARN_WORDS) or not chatty:
                self.L.warning(f"[ffmpeg] {line}")
            else:
                self.L.trace(f"[ffmpeg] {line}")
        self.L.trace(f"FFmpeg stderr closed (pid {proc.pid})")

    def _progress_line(self, key: str, val: str) -> None:
        self._block[key] = val
        if key != "progress":
            return
        b, self._block = self._block, {}
        for k in ("fps", "dup_frames", "drop_frames", "speed", "bitrate", "frame", "total_size"):
            if k in b:
                self.stats[k] = b[k]
        self.L.trace("progress: " + " ".join(f"{k}={b[k]}" for k in
                     ("frame", "fps", "bitrate", "speed", "dup_frames", "drop_frames", "out_time") if k in b))
        now = time.time()
        if self.on_stats and now - self._last_progress_emit >= 1.0:
            self._last_progress_emit = now
            try:
                self.on_stats(dict(self.stats))
            except Exception:
                self.L.exception("on_stats callback failed")

    # ---- supervision: dead FFmpeg OR dead capture ----------------------------------------
    def _last_error_line(self) -> str:
        """Most useful FFmpeg error line of the last launch (what to tell the user)."""
        for ln in reversed(self.tail):
            low = ln.lower()
            if any(w in low for w in ERROR_WORDS) and "error parsing options" not in low:
                return re.sub(r"^\[[^\]]+\]\s*", "", ln)[:240]
        return (self.tail[-1] if self.tail else "no output from FFmpeg")[:240]

    def _frame_count(self) -> int:
        try:
            return int(self.stats.get("frame", 0) or 0)
        except ValueError:
            return 0

    def _watchdog(self, stop: threading.Event) -> None:
        sc = self._sc
        fails: deque[float] = deque(maxlen=8)
        launch_t = time.time()
        last_frame, last_adv = -1, time.time()
        consecutive = 0
        startup_fails = 0
        while not stop.wait(0.5):
            p = self.proc
            if p is None:
                continue
            now = time.time()
            dead = p.poll() is not None
            fr = self._frame_count()
            if fr != last_frame:
                if self.state in ("recovering", "starting") and fr > 0:
                    self.L.info(f"capture is delivering frames again (frame {fr})")
                    self._set_state("recording")
                last_frame, last_adv = fr, now
            lost, reason = False, ""
            if not dead:
                if self._capture_lost.is_set():
                    lost, reason = True, ("the screen capture reported an error (DXGI_ERROR_ACCESS_LOST: a "
                                          "fullscreen game started, the resolution changed, or the desktop switched)")
                elif now - launch_t > self.STALL_GRACE and now - last_adv > sc.capture_stall_seconds:
                    lost, reason = True, (f"no new video frame for {now - last_adv:.0f} s (frame counter "
                                          f"stuck at {fr}) although FFmpeg is still running")
            if not (dead or lost):
                continue
            planned, self._planned_restart = self._planned_restart, False
            quick = (dead and not lost and not planned and fr <= 0 and now - launch_t < 12
                     and not self._capture_lost.is_set())
            if lost:
                self.L.error(f"VIDEO CAPTURE LOST: {reason}")
            else:
                code = p.returncode if p.returncode is None or p.returncode < 2 ** 31 else p.returncode - 2 ** 32
                self.L.warning(f"FFmpeg exited (code {code})" + (" - planned restart" if planned else "")
                               + (" - during start-up, before any frame" if quick else ""))
            if quick:
                # FFmpeg never got going: this is a command / device problem, NOT a lost screen capture.
                bad = ff.rejected_option(self.tail)
                if bad and bad not in ff.DISABLED_INPUT_OPTS:
                    ff.DISABLED_INPUT_OPTS.add(bad)
                    self.L.warning(f"this FFmpeg build refuses -{bad} in front of an input - it is removed and "
                                   "FFmpeg is started again")
                    delay, startup_fails = 0.0, 0
                else:
                    startup_fails += 1
                    why = self._last_error_line()
                    self.L.error(f"FFmpeg could not start (attempt {startup_fails}/3): {why}")
                    if startup_fails >= 3:
                        self._kill_process()
                        self._set_state("error", f"FFmpeg cannot start: {why}")
                        return
                    self._set_state("starting", why)
                    delay = 1.5 * startup_fails
                self._kill_process()
                try:
                    p.stdin.close()
                except Exception:
                    pass
                if delay and stop.wait(delay):
                    return
                with self.lifecycle:
                    if stop.is_set():
                        return
                    try:
                        self._launch(keep_buffer=True)
                        launch_t = time.time()
                        last_frame, last_adv = -1, launch_t
                    except Exception as e:
                        self.L.exception("restart failed")
                        self._set_state("error", f"restart failed: {e}")
                        return
                continue
            startup_fails = 0
            if not planned:
                tail = " ".join(self.tail).lower()
                if "no encode device" in tail or "openencodesessionex" in tail:
                    self.L.error("NVENC could not open. If zero-copy is on, turn it off. Otherwise check the "
                                 "NVIDIA driver and that the GPU is not out of encode sessions.")
                fails.append(now)
                consecutive = consecutive + 1 if now - launch_t < 20 else 1
                if not sc.capture_retry and len(fails) >= 3 and fails[-1] - fails[-3] < 45:
                    self.L.error("FFmpeg keeps failing - giving up (see the lines above)")
                    self._set_state("error", "FFmpeg keeps failing, see the log")
                    return
                if sc.capture_retry_max and consecutive > sc.capture_retry_max:
                    self.L.error(f"capture could not be restarted {sc.capture_retry_max} times - giving up")
                    self._set_state("error", "the screen capture cannot be restarted, see the log")
                    return
                self._set_state("recovering", reason or "restarting FFmpeg")
                self.recoveries += 1
            self._kill_process()
            try:
                p.stdin.close()
            except Exception:
                pass
            if not planned:
                delay = min(10.0, 1.0 * (2 ** max(0, consecutive - 1)))
                self.L.info(f"restarting the capture in {delay:.0f} s (attempt {consecutive})")
                if stop.wait(delay):
                    return
            with self.lifecycle:
                if stop.is_set():
                    return
                try:
                    self._launch(keep_buffer=True)
                    launch_t = time.time()
                    last_frame, last_adv = -1, launch_t
                except Exception as e:
                    self.L.exception("restart failed")
                    consecutive += 1
                    if not sc.capture_retry:
                        self._set_state("error", f"restart failed: {e}")
                        return

    def _watch_default_audio(self, stop: threading.Event) -> None:
        interval = max(2, int(self._sc.audio_follow_interval))
        while not stop.wait(interval):
            a = self.audio
            if a is None or not a.follow_default or a.stop_evt.is_set():
                continue
            info = probe_default_loopback()
            self.L.trace(f"default output probe: {info}")
            if not info or info["name"] == a.dev["name"]:
                continue
            self.L.info(f"Windows default output changed: {a.dev['name']} -> {info['name']}")
            try:
                if info["rate"] != a.rate or info["ch"] != a.ch:
                    raise FormatChanged(info["name"])
                a.switch_device(info["name"])
            except FormatChanged:
                self.L.warning(f"{info['name']} uses {info['rate']} Hz / {info['ch']} ch while the capture uses "
                               f"{a.rate} Hz / {a.ch} ch -> restarting FFmpeg (the buffer is kept)")
                self._planned_restart = True
                if self.proc and self.proc.poll() is None:
                    self.proc.terminate()
            except Exception:
                self.L.exception("could not switch audio device")

    def _monitor(self, stop: threading.Event) -> None:
        sc, seg_dir = self._sc, self._s_seg_dir
        last_seg, last_info, last_res, last_fs = None, 0.0, 0.0, 0.0
        last_drop = last_dup = 0
        slow_since = None
        fs_state = None
        ps_self = None
        try:
            ps_self = psutil.Process() if psutil else None
            if ps_self:
                ps_self.cpu_percent(None)
        except Exception:
            ps_self = None
        ps_ff = None
        while not stop.wait(1.0):
            try:
                if self.mode == "ring" and self.ring is not None:
                    self.buffer_filled = float(min(sc.buffer_seconds, self.ring.span()))
                else:
                    segs = sorted(seg_dir.glob(f"seg_*.{self._seg_ext()}"), key=lambda p: p.stat().st_mtime)
                    self.buffer_filled = float(min(sc.buffer_seconds, len(segs) * SEGMENT_SECONDS))
                    if segs and segs[-1].name != last_seg:
                        last_seg = segs[-1].name
                        self.L.trace(f"segment {last_seg} started ({len(segs)} on disk, buffer ~{self.buffer_filled:.0f}s)")
                now = time.time()
                st = self.stats
                try:
                    drop, dup = int(st.get("drop_frames", 0) or 0), int(st.get("dup_frames", 0) or 0)
                    if drop > last_drop:
                        self.L.warning(f"encoder dropped {drop - last_drop} frame(s) (total {drop})")
                    if dup - last_dup > max(30, sc.fps):
                        self.L.warning(f"encoder duplicated {dup - last_dup} frames in the last second "
                                       f"(capture is slower than {sc.fps} fps)")
                    last_drop, last_dup = drop, dup
                    sp = float(str(st.get("speed", "1x")).replace("x", "").strip() or 1)
                    if sp < 0.95:
                        slow_since = slow_since or now
                        if now - slow_since > 5:
                            self.L.warning(f"encoding speed {sp:.2f}x is below real time for >5 s")
                            slow_since = now
                    else:
                        slow_since = None
                except ValueError:
                    pass
                iv = self.c.stats_interval
                if iv and now - last_info >= iv and st:
                    last_info = now
                    self.L.info(f"stats: fps={st.get('fps', '?')} dup={st.get('dup_frames', '?')} "
                                f"drop={st.get('drop_frames', '?')} speed={st.get('speed', '?')} "
                                f"bitrate={st.get('bitrate', '?')} buffer={self.buffer_filled:.0f}s")
                if now - last_fs >= 2.0 and win.IS_WIN:
                    last_fs = now
                    s = win.user_notification_state()
                    if s != fs_state:
                        fs_state = s
                        fg = win.foreground_info()
                        self.L.trace(f"fullscreen state: {win.QUNS.get(s, s)} | foreground: "
                                     f"{fg.get('process', '?')} '{fg.get('title', '')}' fullscreen={fg.get('fullscreen')}")
                        self.exclusive_fs = (s == 3)
                        self.fs_process = fg.get("process", "") if self.exclusive_fs else ""
                        if self.exclusive_fs:
                            self.L.warning(f"an EXCLUSIVE-FULLSCREEN Direct3D application is running "
                                           f"({self.fs_process}). Desktop capture often cannot see these; if the "
                                           "clips are black or frozen, set the game to 'Fullscreen Windowed' "
                                           "(borderless) or enable Windows' fullscreen optimizations for it.")
                if now - last_res >= 10:
                    last_res = now
                    parts = []
                    if self.audio:
                        s = self.audio.stat
                        parts.append(f"audio frames written={s['frames_written']} padded={s['frames_padded']} "
                                     f"dropped={s['frames_dropped']} q={self.audio.q.qsize()}")
                    if psutil:
                        try:
                            if ps_ff is None or not ps_ff.is_running():
                                ps_ff = psutil.Process(self.proc.pid) if self.proc else None
                                if ps_ff:
                                    ps_ff.cpu_percent(None)
                            if ps_ff:
                                parts.append(f"ffmpeg cpu={ps_ff.cpu_percent(None):.0f}% rss={ps_ff.memory_info().rss / 1e6:.0f}MB")
                            if ps_self:
                                parts.append(f"app cpu={ps_self.cpu_percent(None):.0f}% rss={ps_self.memory_info().rss / 1e6:.0f}MB")
                            free = shutil.disk_usage(seg_dir).free / 1e9
                            parts.append(f"disk free={free:.1f}GB")
                            if free < 2.0:
                                self.L.warning(f"only {free:.1f} GB free on the buffer drive")
                        except Exception as e:
                            parts.append(f"(resource sample failed: {type(e).__name__})")
                    if parts:
                        self.L.trace("resources: " + " | ".join(parts))
            except Exception:
                self.L.exception("monitor loop error")

    # ---- saving ---------------------------------------------------------------------------
    def save_clip(self, seconds: int | None = None, focus: dict | None = None, press_pts: float | None = None, press_dt: datetime | None = None) -> Path | None:
        # Capture exact hotkey-press timestamp BEFORE waiting or running I/O
        if press_pts is None and self.mode == "ring" and self.ring is not None:
            press_pts = self.ring.last_time
        if press_dt is None:
            press_dt = datetime.now()
        if not self.saving.acquire(blocking=False):
            self.L.warning("save requested while another save is running - ignored")
            return None
        t_start = time.time()
        try:
            if focus is None and self.focus_provider:
                try:
                    focus = self.focus_provider()
                except Exception:
                    focus = None
            if focus:
                self.L.info(f"clip attributed to: {focus.get('process', '?')} - '{focus.get('title', '')}' "
                            f"(fullscreen={focus.get('fullscreen')})")
            want = seconds or getattr(self.c, "clip_seconds", 0) or self.c.save_seconds or self.c.buffer_seconds
            avail = self.ring.span() if (self.mode == "ring" and self.ring is not None) else self.buffer_filled
            expected_secs = max(0.5, min(float(want), float(avail) if avail > 0 else float(want)))
            if self.on_save_start:
                try:
                    self.on_save_start(expected_secs)
                except TypeError:
                    self.on_save_start()
                except Exception:
                    self.L.exception("on_save_start callback failed")
            if self.mode == "ring" and self.ring is not None:
                return self._save_ring(int(want), focus, t_start, press_pts=press_pts, press_dt=press_dt)
            return self._save_segments(int(want), focus, t_start, press_dt=press_dt)
        except Exception:
            self.L.exception("saving the clip failed")
            return None
        finally:
            self.saving.release()

    # ---- shared pieces of a save -------------------------------------------------------------------
    def _clip_meta_args(self, focus: dict | None) -> list[str]:
        c = self.c
        if not (c.embed_metadata and focus):
            return []
        prog, title = focus.get("process", ""), focus.get("title", "")
        return ["-metadata", f"title={title or prog or 'Instant Replay clip'}",
                "-metadata", f"comment=Program: {prog} | Window: {title} | Saved: {datetime.now():%Y-%m-%d %H:%M:%S}",
                "-metadata", "encoder=Instant Replay"]

    def _new_clip_path(self, focus: dict | None, press_dt: datetime | None = None) -> Path:
        c = self.c
        self.clip_dir.mkdir(parents=True, exist_ok=True)
        name = expand_clip_name(c.filename_template, focus, True, bool(c.filename_include_window), now_dt=press_dt)
        return clip_target(self.clip_dir, name, c.container)

    def _finish_clip(self, target: Path, length: float, focus: dict | None, t_start: float) -> Path:
        c = self.c
        self.L.info(f"clip saved: {target} ({length:.1f}s, {target.stat().st_size / 1e6:.1f} MB, "
                    f"took {time.time() - t_start:.2f}s)")
        clip_meta_set(target.name, {"process": (focus or {}).get("process", ""),
                                    "title": (focus or {}).get("title", ""),
                                    "saved": datetime.now().isoformat(timespec="seconds"),
                                    "seconds": round(length, 1)})
        if c.clip_retention_count or c.clip_retention_gb:
            apply_retention(self.clip_dir, c.clip_retention_count, c.clip_retention_gb)
        if c.notify_sound:
            try:
                import winsound
                winsound.Beep(1000, 150)
            except Exception:
                pass
        if self.on_clip:
            try:
                self.on_clip(target, length)
            except Exception:
                self.L.exception("on_clip callback failed")
        return target

    # ---- ring: stream the circular buffer straight into FFmpeg ----------------------------------------
    def _save_ring(self, seconds: int | None, focus: dict | None, t_start: float, press_pts: float | None = None, press_dt: datetime | None = None) -> Path | None:
        c, ring = self.c, self.ring
        want = seconds or getattr(c, "clip_seconds", 0) or c.save_seconds or c.buffer_seconds
        snap = ring.snapshot(want, t_end=press_pts)
        if snap is None:
            self.L.warning("save requested but the buffer has no keyframe yet (recording just started?)")
            return None
        target = self._new_clip_path(focus, press_dt=press_dt)
        proc = None
        try:
            self.L.info(f"saving clip: {snap.seconds:.1f}s from the circular buffer ({snap.total / 1e6:.0f} MB, "
                        f"read straight into FFmpeg, sliced at hotkey press)")
            rfmt = getattr(c, "ring_format", "mpegts") or "mpegts"
            opts = ["-f", rfmt, "-probesize", "2000000", "-analyzeduration", "1000000"]
            cmd = save_argv(self.cfg, Path("pipe:0"), target, [], self._clip_meta_args(focus), opts)
            self.L.trace("save command: " + ff.join_cmdline(cmd))
            proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
                                    **NOWIN)
            err: list[str] = []
            te = threading.Thread(target=lambda: err.append(proc.stderr.read().decode("utf-8", "replace")),
                                  name="save-stderr", daemon=True)
            te.start()
            limit = max(90.0, snap.total / 2e6)                      # a stuck FFmpeg can never hold the save lock
            killer = threading.Timer(limit, proc.kill)
            killer.start()
            try:
                for block in ring.read_snapshot(snap):
                    try:
                        proc.stdin.write(block)
                    except (BrokenPipeError, OSError):
                        break
                try:
                    proc.stdin.close()
                except OSError:
                    pass
                rc = proc.wait()
            finally:
                killer.cancel()
            te.join(3)
            if rc != 0 or not target.exists() or target.stat().st_size == 0:
                self.L.error(f"saving failed (ffmpeg code {rc}): {(err[0] if err else '').strip()[-600:]}")
                target.unlink(missing_ok=True)
                return None
            return self._finish_clip(target, snap.seconds, focus, t_start)
        finally:
            ring.release()
            if proc is not None and proc.poll() is None:
                proc.kill()

    # ---- classic segment files (buffer_mode = segments) -----------------------------------------------
    def _save_segments(self, seconds: int | None, focus: dict | None, t_start: float, press_dt: datetime | None = None) -> Path | None:
        c = self.c
        seg_dir = self._s_seg_dir or self.seg_dir
        ext, fmt = self._seg_ext(), seg_format(self._sc or c).lower()
        byte_join = fmt in ff.BYTE_CONCAT
        files = list(seg_dir.glob(f"seg_*.{ext}"))
        if byte_join:
            segs = sorted(files, key=lambda p: p.stat().st_mtime)
        else:                                         # numbers give the order; the newest file is still being written
            order, _head = chronological_segments(files, self._s_nseg or self.nseg)
            segs = order[:-1]
        want = seconds or c.save_seconds or c.buffer_seconds
        segs = segs[-(int(want) // SEGMENT_SECONDS + 1):]
        if not segs:
            self.L.warning("save requested but the buffer is empty")
            return None
        self.L.info(f"saving clip: {len(segs)} segments (~{len(segs) * SEGMENT_SECONDS}s, "
                    f"{'byte join' if byte_join else 'concat demuxer'})")
        joined = seg_dir / f"_join_{datetime.now().strftime('%H%M%S%f')}.{ext if byte_join else 'txt'}"
        input_opts: list[str] = []
        target = self._new_clip_path(focus, press_dt=press_dt)
        try:
            if byte_join:
                with open(joined, "wb") as out:
                    for sf in segs:
                        try:
                            with open(sf, "rb") as f:
                                shutil.copyfileobj(f, out, 1 << 20)
                        except OSError as e:
                            self.L.warning(f"could not read {sf.name}: {e}")
            else:
                joined.write_text("".join("file '" + str(sf).replace("\\", "/").replace("'", "'\\''") + "'\n"
                                          for sf in segs), encoding="utf-8")
                input_opts = ["-f", "concat", "-safe", "0"]
            cmd = save_argv(self.cfg, joined, target, [], self._clip_meta_args(focus), input_opts)
            self.L.trace("save command: " + ff.join_cmdline(cmd))
            try:
                r = subprocess.run(cmd, capture_output=True, text=True, stdin=subprocess.DEVNULL,
                                   timeout=max(120.0, len(segs) * 4.0), **NOWIN)
            except subprocess.TimeoutExpired:
                self.L.error("saving failed: FFmpeg did not finish in time and was stopped")
                target.unlink(missing_ok=True)
                return None
            if r.returncode != 0:
                self.L.error(f"saving failed (ffmpeg code {r.returncode}): {r.stderr.strip()[-600:]}")
                target.unlink(missing_ok=True)
                return None
            return self._finish_clip(target, float(len(segs) * SEGMENT_SECONDS), focus, t_start)
        finally:
            joined.unlink(missing_ok=True)


# ===========================================================================
# codec / container tests (the Test buttons)
# ===========================================================================

def codec_test(cfg: dict[str, Any], kind: str) -> dict[str, Any]:
    """Really encode ~1.5 s with the CURRENT settings and read the result back with ffprobe.
    kind: video | audio | segment. See pyir_ffmpeg.test_codec for the result layout."""
    c = SimpleNamespace(**cfg)
    fmt = seg_format(cfg)
    has_audio = cfg["audio_source"] != "none"
    aenc = audio_codec_name(c) if has_audio else ""
    rate, chans = cfg["audio_sample_rate"], cfg["audio_channels"]
    if aenc == "s302m":
        rate, chans = 48000, (2 if chans == 1 else chans)
    aargs = ["-ar", str(rate), "-ac", str(chans)] + ([] if aenc.startswith(LOSSLESS_AUDIO) else ["-b:a", cfg["audio_bitrate"]])
    vargs = video_encoder_args(c)[2:]                         # everything after "-c:v <encoder>"
    if kind == "audio" and not has_audio:
        return {"ok": True, "skipped": True, "summary": "Audio is switched off (audio source = none): nothing to test.",
                "lines": [], "command": "", "stderr": ""}
    if kind == "video":
        return ff.test_codec(cfg, "video", cfg["video_encoder"], video_args=vargs, segment_fmt=fmt)
    if kind == "audio":
        r = ff.test_codec(cfg, "audio", aenc, audio_args=aargs, segment_fmt=fmt)
        if aenc != AUDIO_ALIASES.get(cfg["audio_codec"], cfg["audio_codec"]):
            r["lines"].append(f"'{cfg['audio_codec']}' is replaced by '{aenc}' for {fmt} segments")
        return r
    return ff.test_codec(cfg, "segment", cfg["video_encoder"], video_args=vargs, audio_args=aargs if has_audio else None,
                         segment_fmt=fmt, video_enc=cfg["video_encoder"], audio_enc=aenc, clip_container=cfg["container"])


# ===========================================================================
# Program watcher (automatic mode)
# ===========================================================================

class ProcessWatcher:
    """Calls on_change(active, matched_name) when any of the target programs starts / stops."""

    def __init__(self, get_targets: Callable[[], list[str]], get_interval: Callable[[], float],
                 on_change: Callable[[bool, str], None]) -> None:
        self.L = hub.logger("watch")
        self.get_targets, self.get_interval, self.on_change = get_targets, get_interval, on_change
        self._stop = threading.Event()
        self._thread: threading.Thread | None = None
        self.active, self.matched = False, ""

    def start(self) -> None:
        if psutil is None:
            self.L.error("psutil is not installed (pip install psutil): automatic mode cannot work")
            return
        if self._thread and self._thread.is_alive():
            return
        self._stop.clear()
        self._thread = threading.Thread(target=self._run, name="proc-watch", daemon=True)
        self._thread.start()
        self.L.info(f"program watcher started: {self.get_targets()}")

    def stop(self) -> None:
        self._stop.set()
        self.active, self.matched = False, ""

    def _scan(self) -> str:
        targets = self.get_targets()
        if not targets:
            return ""
        wanted = set(targets) | {t + ".exe" for t in targets if not t.endswith(".exe")}
        for p in psutil.process_iter(["name"]):
            try:
                n = (p.info.get("name") or "").lower()
            except Exception:
                continue
            if n in wanted:
                return n
        return ""

    def _run(self) -> None:
        last_log = 0.0
        while not self._stop.is_set():
            try:
                hit = self._scan()
            except Exception:
                self.L.exception("process scan failed")
                hit = ""
            active = bool(hit)
            if active != self.active or (active and hit != self.matched):
                self.active, self.matched = active, hit
                self.L.info(f"program watcher: {hit} is running" if active
                            else "program watcher: no listed program is running")
                try:
                    self.on_change(active, hit)
                except Exception:
                    self.L.exception("on_change callback failed")
            elif time.time() - last_log > 60:
                last_log = time.time()
                self.L.trace(f"program watcher alive; active={self.active} matched={self.matched!r}")
            self._stop.wait(max(1.0, float(self.get_interval())))
        self.L.trace("program watcher stopped")


def running_process_names() -> list[str]:
    if psutil is None:
        return []
    names = set()
    for p in psutil.process_iter(["name"]):
        try:
            n = p.info.get("name")
            if n:
                names.add(n)
        except Exception:
            pass
    return sorted(names, key=str.lower)


# ===========================================================================
# capture self-test
# ===========================================================================

def capture_selftest(cfg: dict[str, Any], seconds: float = 3.0) -> dict[str, Any]:
    """Capture a few frames with the selected method and check that they are not black."""
    c = SimpleNamespace(**cfg)
    res: dict[str, Any] = {"ok": False, "frames": 0, "yavg": [], "hints": [], "summary": "", "stderr": ""}
    inp, gpu = capture_input_args(c)
    chain = (["hwdownload", "format=bgra"] if gpu else []) + ["signalstats", "metadata=print:key=lavfi.signalstats.YAVG"]
    cmd = [c.ffmpeg_path, "-hide_banner", "-loglevel", "info", "-y", *inp, "-t", f"{seconds:g}",
           "-vf", ",".join(chain), "-an", "-f", "null", "-"]
    fg = win.foreground_info()
    state = win.user_notification_state()
    t0 = time.time()
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace",
                           timeout=seconds + 25, **NOWIN)
    except (OSError, subprocess.TimeoutExpired) as e:
        res["summary"] = f"the test could not run: {e}"
        return res
    out = (r.stderr or "") + (r.stdout or "")
    res["stderr"] = "\n".join(out.strip().splitlines()[-12:])
    vals = [float(x) for x in re.findall(r"lavfi\.signalstats\.YAVG=([\d.]+)", out)]
    res["frames"], res["yavg"] = len(vals), vals
    took = time.time() - t0
    low = out.lower()
    if any(w in low for w in CAPTURE_LOSS):
        res["hints"].append("The capture reported DXGI_ERROR_ACCESS_LOST: the desktop / display mode changed "
                            "while capturing (typical when a fullscreen game starts).")
    if r.returncode != 0 or not vals:
        res["summary"] = f"FAILED - no frames captured (ffmpeg code {r.returncode})."
        if cfg["capture"] in ("ddagrab", "gfxcapture"):
            res["hints"].append("Try the other capture method, or update FFmpeg (gfxcapture needs 8.1+).")
    else:
        med = sorted(vals)[len(vals) // 2]
        black = med < 6.0
        res["ok"] = not black
        res["summary"] = (f"{len(vals)} frame(s) in {took:.1f} s; average brightness {med:.0f}/255 - "
                          + ("BLACK picture" if black else "picture looks fine"))
        if black:
            res["hints"].append("All frames are black: the program is probably in EXCLUSIVE fullscreen, which "
                                "desktop capture cannot see.")
    if state == 3:
        res["hints"].append(f"Windows reports an exclusive-fullscreen Direct3D application right now "
                            f"({fg.get('process', 'unknown')}). Switch that game to 'Fullscreen Windowed' "
                            "(borderless) and run the test again.")
    elif fg.get("fullscreen"):
        res["hints"].append(f"A fullscreen window is in front ({fg.get('process', '?')}). That is fine for "
                            "borderless windows; true exclusive mode would show as a black picture here.")
    res["foreground"] = fg
    res["state"] = win.QUNS.get(state, str(state))
    return res


# ===========================================================================
# Console mode:  python pyir_core.py
# ===========================================================================

def _build_cli_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(description="Instant Replay - console mode (the GUI is pyir_gui.py)",
                                formatter_class=argparse.RawDescriptionHelpFormatter,
                                epilog="Settings come from pyir_config.json (shared with the GUI).")
    p.add_argument("--no-save", action="store_true", help="do not write the config file this run")
    p.add_argument("--show-config", action="store_true")
    p.add_argument("--list-audio", action="store_true")
    p.add_argument("--list-encoders", action="store_true")
    p.add_argument("--download-ffmpeg", action="store_true", help="download FFmpeg into the essentials folder")
    p.add_argument("--selftest", action="store_true", help="capture self-test (black / frozen detection)")
    p.add_argument("--verify-log", nargs="?", const="", metavar="FILE", help="check a log file for corruption")
    p.add_argument("--audio", default=None, metavar="NAME")
    p.add_argument("--no-audio", action="store_true")
    groups: dict[str, Any] = {}
    for s in SETTINGS:
        g = groups.setdefault(s.group, p.add_argument_group(f"{s.group} settings"))
        flags = ["--" + s.key.replace("_", "-"), *s.aliases]
        shown = f"{s.help}  [default: {s.default!r}]".replace("%", "%%")
        if isinstance(s.default, bool):
            g.add_argument(*flags, dest=s.key, action=argparse.BooleanOptionalAction, default=None, help=shown)
        else:
            g.add_argument(*flags, dest=s.key, default=None, metavar=s.key.upper(), help=shown)
    return p


def cli_main() -> None:
    parser = _build_cli_parser()
    args = parser.parse_args()
    cfg, notes, existed = load_config(CONFIG_PATH)
    for key, s in SCHEMA.items():
        v = getattr(args, key)
        if v is None:
            continue
        try:
            cfg[key] = coerce(s, v)
        except ValueError as e:
            parser.error(f"--{key.replace('_', '-')}: {e}")
    if args.no_audio:
        cfg["audio_source"] = "none"
    if args.audio is not None:
        cfg["dshow_device" if cfg["audio_source"] == "dshow" else "audio_device"] = args.audio.strip()
    apply_tools(cfg)
    if args.show_config:
        print(json.dumps({k: v for k, v in cfg.items() if not k.startswith("_")}, indent=2))
        return
    if args.verify_log is not None:
        for r in ([verify_file(Path(args.verify_log))] if args.verify_log else [verify_file(LOG_PATH)]):
            print(describe_report(r))
        return
    if args.download_ffmpeg:
        ff.download(lambda m, f: print(m))
        return
    if not cfg["_ffmpeg_ok"]:
        sys.exit(f"{cfg['_ffmpeg_error']}\nRun with --download-ffmpeg, or set --ffmpeg-source path/custom.")
    if args.list_audio:
        info = scan_wasapi_subprocess()
        print("WASAPI loopback devices (* = Windows default output):")
        for n in (info[0] if info else []):
            print(f"  {'*' if info and n == info[1] else ' '} {n}")
        print("DirectShow audio inputs:", ", ".join(dshow_devices(cfg)) or "(none)")
        return
    if args.list_encoders:
        enc = ff.list_encoders(cfg["ffmpeg_path"])
        print("video:", ", ".join(n for n, _d, _h in enc["video"]))
        print("audio:", ", ".join(n for n, _d, _h in enc["audio"]))
        return
    if args.selftest:
        r = capture_selftest(cfg)
        print(r["summary"])
        for h in r["hints"]:
            print(" -", h)
        return
    hub.start(LOG_PATH, cfg["log_level"], log_options(cfg), echo=True)
    install_excepthooks()
    for n in notes:
        _applog.warning(f"config: {n}")
    problems = validate_all(cfg)
    if problems:
        for pr in problems:
            _applog.error(f"settings problem: {pr}")
        hub.close()
        sys.exit("fix the settings problems above")
    if not args.no_save:
        save_config(cfg, CONFIG_PATH)
    eng = Engine(cfg)
    eng.focus_provider = lambda: win.foreground_info()
    if not eng.start():
        hub.close()
        sys.exit("could not start recording - see the log")
    from pyir_hotkeys import HotkeyManager
    hk = HotkeyManager()
    hk.start()
    err = hk.set("save", cfg["hotkey"], lambda: threading.Thread(
        target=eng.save_clip, kwargs={"focus": win.foreground_info()}, daemon=True).start())
    if err:
        _applog.error(f"hotkey {cfg['hotkey']!r} not registered: {err}")
    _applog.info(f"press {cfg['hotkey']} to save a clip | Ctrl+C to quit")
    try:
        while eng.state != "error":
            time.sleep(0.5)
    except KeyboardInterrupt:
        pass
    finally:
        eng.stop()
        hub.close()


if __name__ == "__main__":
    cli_main()
