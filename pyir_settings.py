"""
Settings schema (single source of truth for the config file, the CLI and the GUI),
validation, config file load/save and FFmpeg tool resolution.
"""

from __future__ import annotations

import json
import os
import re
import shutil
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path
from typing import Any

import pyir_ffmpeg
from pyir_log import LEVEL_NAMES

CONFIG_VERSION = 4
SEGMENT_SECONDS = 5          # fixed: keyframes are forced on this grid


@dataclass(frozen=True)
class Setting:
    key: str
    default: Any
    help: str
    group: str
    choices: tuple | None = None
    minimum: float | None = None
    maximum: float | None = None
    aliases: tuple = ()          # extra CLI spellings
    pattern: str | None = None   # regex the whole value must match (strings)


NOTIFIER_POSITIONS = ("top-left", "top-right", "bottom-left", "bottom-right", "custom")
FFMPEG_LOGLEVELS = ("auto", "quiet", "panic", "fatal", "error", "warning", "info", "verbose",
                    "debug", "trace")
HEX = r"#[0-9a-fA-F]{6}"
PRIORITIES = ("idle", "below_normal", "normal", "above_normal", "high")
FFMPEG_PACKAGES = ("auto", "essentials", "full", "gpl", "lgpl")

SETTINGS: list[Setting] = [
    # ---- FFmpeg location / general -------------------------------------------
    Setting("ffmpeg_source", "essentials", "where FFmpeg is taken from: the tool's essentials folder, "
            "a folder you choose, or PATH", "general", choices=("essentials", "custom", "path")),
    Setting("ffmpeg_dir", "", "folder that contains ffmpeg and ffprobe (source = custom)", "general"),
    Setting("ffmpeg_channel", "stable", "which FFmpeg to download / update to: stable = newest release, "
            "master = newest git build (newest features, less tested)", "general", choices=("stable", "master")),
    Setting("ffmpeg_package", "auto", "which FFmpeg package to download: auto (best for the channel), essentials "
            "(small, gyan.dev), full (everything, gyan.dev), gpl (BtbN, all codecs) or lgpl (BtbN, no GPL "
            "codecs such as x264 / x265)", "general", choices=FFMPEG_PACKAGES),
    Setting("ffmpeg_connections", 8, "parallel connections used to download FFmpeg (more = faster on a fast "
            "line, but servers may throttle or refuse too many)", "general", minimum=1, maximum=32),
    Setting("ffmpeg_check_updates", True, "check at start whether a newer FFmpeg is out (it is never replaced "
            "without asking)", "general"),
    Setting("loglevel", "auto", "FFmpeg's own log level (auto = info while logging at TRACE, otherwise "
            "warning). trace/debug/verbose are extremely chatty.", "general", choices=FFMPEG_LOGLEVELS),
    Setting("ffmpeg_report", False, "also let FFmpeg write its own -report file into the ffmpeg_logs "
            "folder (full detail for bug reports)", "general"),
    Setting("stats_interval", 60, "log an INFO line with encoder stats every N seconds (0 = off)",
            "general", minimum=0, maximum=3600, aliases=("--stats",)),
    Setting("work_dir", "", "working folder (empty = <tool directory>/Instant Replay)", "paths"),
    Setting("segment_dir", "", "rolling buffer folder (empty = <work_dir>/Segments)", "paths"),
    Setting("clip_dir", "", "saved clips folder (empty = <work_dir>/Clips)", "paths"),
    # ---- buffer / output -----------------------------------------------------
    Setting("buffer_seconds", 300, "rolling buffer length in seconds", "output",
            minimum=10, maximum=7200, aliases=("--buffer",)),
    Setting("save_seconds", 0, "seconds to save per hotkey press (0 = whole buffer)", "output",
            minimum=0, maximum=7200),
    Setting("hotkey", "alt+f10", "save-clip hotkey, e.g. alt+f10", "output"),
    Setting("filename_template", "Replay_%A_%d-%m-%Y_%H-%M-%S-%f_{process}_{window}",
            "clip file name, no extension. strftime codes and {process} / {window} (the program that "
            "had the focus when you saved) are allowed", "output"),
    Setting("container", "mp4", "clip container", "output", choices=("mp4", "mkv", "mov", "webm", "avi", "ts", "nut")),
    Setting("ring_format", "mpegts", "ring buffer stream container (mpegts recommended; matroska, nut, mp4 also supported)", "output", choices=("mpegts", "matroska", "nut", "mp4")),
    Setting("clip_video_codec", "copy", "video codec when saving clips (copy = instant lossless stream copy, or specify h264_nvenc, libx264, etc.)", "output"),
    Setting("clip_seconds", 60, "target clip duration in seconds when saving (independent of total buffer_seconds; 0 = save entire buffer)", "output", minimum=0, maximum=7200),
    Setting("buffer_mode", "ring", "rolling buffer: ring = one continuous circular buffer that lets the oldest "
            "data go bit by bit, never in 5-second jumps (recommended, MPEG-TS); segments = classic segment "
            "files (needed for other containers)", "output", choices=("ring", "segments")),
    Setting("ring_storage", "disk", "ring mode: keep the ring in a file on disk, or in memory (RAM): no disk "
            "writes while recording and clips are read from memory", "output", choices=("disk", "memory")),
    Setting("ring_size_mb", 0, "ring mode: size of the ring in MB (0 = automatic, about 1.5 x the data of the "
            "buffer length). Too small and the oldest data is dropped early", "output", minimum=0, maximum=65536),
    Setting("clip_faststart", False, "mp4 clips: move the index to the front so the clip can be streamed "
            "(rewrites the whole file: adds seconds to every save)", "output"),
    Setting("clip_audio", "keep", "audio in saved clips: keep = as recorded (PCM stays lossless), aac = convert "
            "to AAC 320k (plays everywhere, a little slower)", "output", choices=("keep", "aac")),
    Setting("segment_format", "mpegts", "container (muxer) of the rolling-buffer segments: mpegts is the safe "
            "default; any other FFmpeg muxer can be typed in and is joined with the concat demuxer", "output"),
    Setting("filename_include_window", True, "also append the focused window's title to the clip name "
            "(the program name is always appended)", "output"),
    Setting("notify_sound", False, "beep when a clip has been saved", "output"),
    Setting("embed_metadata", True, "write the focused program and window title into the clip's "
            "metadata tags", "output"),
    Setting("clip_retention_count", 0, "keep only the newest N clips (0 = keep all). Older clips in "
            "the clips folder are DELETED.", "output", minimum=0, maximum=100000),
    Setting("clip_retention_gb", 0.0, "keep the clips folder under N GB (0 = unlimited). Oldest clips "
            "are DELETED first.", "output", minimum=0.0, maximum=100000.0),
    Setting("record_cmd_override", "", "custom recording (segment) command; empty = automatic",
            "output"),
    Setting("save_cmd_override", "", "custom save (concatenation) command; empty = automatic",
            "output"),
    # ---- video capture -----------------------------------------------------
    Setting("capture", "ddagrab", "ddagrab = Desktop Duplication, gfxcapture = Windows Graphics Capture "
            "(FFmpeg 8.1+), gdigrab = GDI polling, testpattern = diagnostic picture", "video",
            choices=("ddagrab", "gdigrab", "gfxcapture", "testpattern")),
    Setting("capture_window", "", "gfxcapture only: capture just this program, e.g. cs2.exe "
            "(empty = the whole monitor)", "video"),
    Setting("monitor", 0, "monitor index for ddagrab / gfxcapture (0 = primary)", "video",
            minimum=0, maximum=15),
    Setting("region", "", 'gdigrab only: capture area "x,y,WxH" (empty = whole virtual desktop)',
            "video"),
    Setting("draw_mouse", True, "capture the mouse cursor", "video"),
    Setting("fps", 60, "capture and encode frame rate", "video", minimum=1, maximum=240),
    Setting("resolution", "native", 'output size: "native" or WxH such as 1920x1080 '
            "(scaling runs on the CPU)", "video"),
    Setting("keyframe_seconds", 2.0, "ring mode: seconds between keyframes. A clip always starts on a keyframe, "
            "so this is the most the ring keeps beyond the buffer length (smaller = tighter start)", "video",
            minimum=0.5, maximum=10.0),
    Setting("capture_retry", True, "when the screen capture is lost (fullscreen game starts, resolution "
            "change, UAC prompt ...) restart it automatically and keep the buffer", "video"),
    Setting("capture_retry_max", 0, "give up after N failed restarts in a row (0 = never give up)",
            "video", minimum=0, maximum=1000),
    Setting("capture_stall_seconds", 4, "treat the capture as lost when no new video frame arrived "
            "for this many seconds", "video", minimum=2, maximum=60),
    # ---- video encoding ----------------------------------------------------
    Setting("video_encoder", "h264_nvenc", "FFmpeg video encoder (any encoder of your FFmpeg build; "
            "see the ? help)", "video", aliases=("--encoder",)),
    Setting("rate_control", "cbr", "rate control: cbr, vbr or cq (constant quality)", "video",
            choices=("cbr", "vbr", "cq")),
    Setting("video_bitrate", "12M", "video bitrate for cbr/vbr, e.g. 12M or 8000k", "video",
            aliases=("--bitrate",)),
    Setting("max_bitrate", "", "vbr peak bitrate (empty = 1.5x video_bitrate)", "video"),
    Setting("quality", 23, "quality value for cq mode (CQ/CRF/QP, lower = better)", "video",
            minimum=0, maximum=63),
    Setting("preset", "", "encoder preset (empty = default: nvenc p4, x264/x265 veryfast)", "video"),
    Setting("tune", "auto", "encoder tune: auto, none, or a value such as ll, hq, ull, "
            "zerolatency, film (nvenc default ll, amf default lowlatency)", "video"),
    Setting("profile", "", "H.264/HEVC profile, e.g. high, main (empty = encoder default)", "video"),
    Setting("zero_copy", False, "ddagrab/gfxcapture + NVENC only: pass GPU frames directly "
            "(fails with 'no encode device' on hybrid-GPU PCs)", "video"),
    Setting("extra_video_args", "", "extra FFmpeg output options for the video encoder "
            "(space separated)", "video"),
    # ---- audio -------------------------------------------------------------
    Setting("audio_source", "wasapi", "wasapi = desktop audio loopback, dshow = a DirectShow input "
            "device, none = no audio", "audio", choices=("wasapi", "dshow", "none"),
            aliases=("--audio-backend",)),
    Setting("audio_device", "", "wasapi: part of the output device name to record "
            "(empty = Windows default output)", "audio"),
    Setting("follow_default_audio", True, "when audio_device is empty, follow changes of the "
            "Windows default output device", "audio"),
    Setting("audio_follow_interval", 5, "seconds between default-device checks", "audio",
            minimum=2, maximum=300),
    Setting("dshow_device", "", "dshow only: exact DirectShow audio device name", "audio"),
    Setting("audio_codec", "aac", "FFmpeg audio encoder (any encoder of your build; see the ? help)",
            "audio"),
    Setting("audio_bitrate", "160k", "audio bitrate, e.g. 160k (AAC stereo tops out near 320k)",
            "audio"),
    Setting("audio_sample_rate", 48000, "audio sample rate in Hz", "audio",
            choices=(22050, 32000, 44100, 48000, 96000)),
    Setting("audio_channels", 2, "audio channels in the clip", "audio", choices=(1, 2, 6)),
    Setting("audio_gain_db", 0.0, "volume change in dB (0 = unchanged)", "audio",
            minimum=-30.0, maximum=30.0),
    Setting("audio_offset_ms", 0, "delay audio by N ms if the sound plays BEFORE the picture "
            "(keep small)", "audio", minimum=0, maximum=2000),
    Setting("extra_audio_args", "", "extra FFmpeg output options for the audio encoder "
            "(space separated)", "audio"),
    # ---- system / behaviour ---------------------------------------------------
    Setting("record_on_launch", True, "turn Instant Replay on when the app starts", "system"),
    Setting("close_to_tray", True, "closing the window keeps the app running in the tray", "system"),
    Setting("start_minimized", False, "start hidden in the tray", "system"),
    Setting("start_with_windows", False, "start the app when you sign in to Windows", "system"),
    Setting("tray_notifications", True, "show tray balloon messages (errors, still-running hint)",
            "system"),
    # ---- resources ---------------------------------------------------------------
    Setting("proc_priority", "normal", "CPU priority of this program", "resources", choices=PRIORITIES),
    Setting("ffmpeg_priority", "normal", "CPU priority of the recording FFmpeg", "resources", choices=PRIORITIES),
    Setting("cpu_affinity", "", "CPU cores this program may use, e.g. 0-3 or 0,2,4-5 (empty = all)", "resources"),
    Setting("ffmpeg_affinity", "", "CPU cores the recording FFmpeg may use, e.g. 6-7 (empty = all)", "resources"),
    Setting("encoder_threads", 0, "threads for the video encoder (0 = automatic)", "resources",
            minimum=0, maximum=64),
    Setting("filter_threads", 0, "threads for FFmpeg's video filters (0 = automatic)", "resources",
            minimum=0, maximum=64),
    Setting("background_threads", 2, "worker threads for thumbnails and file work", "resources",
            minimum=1, maximum=8),
    Setting("low_io_priority", False, "low disk-I/O priority for this program (the game keeps first access "
            "to the disk)", "resources"),
    Setting("ram_limit_mb", 0, "maximum RAM the memory ring may use (0 = no limit); a larger ring falls back "
            "to disk", "resources", minimum=0, maximum=262144),
    Setting("gpu_encoder_index", -1, "NVENC only: which GPU encodes (-1 = automatic)", "resources",
            minimum=-1, maximum=15),
    Setting("trim_memory_in_tray", False, "release this program's working memory while it is hidden in the "
            "tray", "resources"),
    # ---- logging ---------------------------------------------------------------
    Setting("log_level", "INFO", "logging level written to the log file and shown in the app "
            "(changing it discards the current log)", "logging", choices=LEVEL_NAMES),
    Setting("log_max_size_mb", 10.0, "rotate the log file when it reaches this size in MB",
            "logging", minimum=0.1, maximum=500.0),
    Setting("log_backups", 3, "number of rotated log files to keep (0 = just restart the file)",
            "logging", minimum=0, maximum=20),
    Setting("log_compress", False, "gzip rotated log files", "logging"),
    Setting("log_rotate_on_start", True, "keep the previous run's log as pyir.previous.log and "
            "start a fresh pyir.log (off = append to the existing log)", "logging"),
    Setting("log_integrity", True, "write integrity checkpoints (line count + CRC32) so corruption "
            "can be detected later", "logging"),
    Setting("log_fsync_seconds", 5, "force the log to disk at most this many seconds after a line "
            "was written", "logging", minimum=1, maximum=60),
    # ---- dashboard overlay -------------------------------------------------------
    Setting("toggle_hotkey", "f8", "hotkey that turns recording on / off", "system"),
    Setting("save_popup_start", True, "show a 'Saving clip' pop-up the moment the save hotkey is pressed",
            "notifier"),
    Setting("toggle_popup", True, "show a pop-up when recording is turned on or off", "notifier"),
    Setting("toggle_popup_duration", 2.0, "seconds the on / off pop-up stays visible", "notifier",
            minimum=0.5, maximum=15.0),
    Setting("tray_animation", "pulse", "tray icon while recording: off, pulse (fade in / out), blink, "
            "or pulse+blink", "system", choices=("off", "pulse", "blink", "pulse+blink")),
    Setting("tray_anim_period_ms", 1400, "length of one tray animation cycle in milliseconds", "system",
            minimum=400, maximum=6000),
    Setting("dashboard_hotkey", "alt+f9", "hotkey that opens / closes the clips dashboard", "dashboard"),
    Setting("dashboard_monitor", 0, "screen the dashboard covers (0 = primary)", "dashboard",
            minimum=0, maximum=15),
    Setting("dashboard_opacity", 1.0, "dashboard transparency: 1.0 = solid, lower = see-through",
            "dashboard", minimum=0.3, maximum=1.0),
    Setting("dashboard_bg_color", "#0a0b10", "dashboard background colour", "dashboard", pattern=HEX),
    Setting("dashboard_accent_color", "#00f0ff", "dashboard neon accent colour", "dashboard", pattern=HEX),
    Setting("gui_accent_color", "#fcee0a", "main GUI Cyberpunk accent colour", "system", pattern=HEX),
    Setting("tray_icon_color", "#ff003c", "system tray active recording colour", "system", pattern=HEX),
    Setting("gfx_aa_mode", "MSAA 4x", "2.5D HUD Anti-Aliasing mode (Off, FXAA, SMAA, MSAA 2x, MSAA 4x, MSAA 8x)", "system", choices=("Off", "FXAA", "SMAA", "MSAA 2x", "MSAA 4x", "MSAA 8x")),
    Setting("gfx_aniso_level", "16x", "Anisotropic thumbnail mipmap filtering level", "system", choices=("1x", "2x", "4x", "8x", "16x")),
    Setting("gfx_hud_tilt", 2.5, "2.5D Cyberpunk diegetic HUD perspective tilt angle (degrees)", "system", minimum=0.0, maximum=8.0),
    Setting("gfx_chromatic_aberration", True, "enable Cyberpunk 2077 RGB chromatic aberration edge split", "system"),
    Setting("gfx_scanlines", True, "enable subtle CRT optics scanline overlay on HUD panels", "system"),
    Setting("dashboard_fade_in_ms", 220, "dashboard fade-in time (0 = instant)", "dashboard",
            minimum=0, maximum=3000),
    Setting("dashboard_fade_out_ms", 220, "dashboard fade-out time (0 = instant)", "dashboard",
            minimum=0, maximum=3000),
    Setting("dashboard_thumb_size", "medium", "thumbnail size", "dashboard",
            choices=("small", "medium", "large")),
    Setting("dashboard_sort", "newest", "default sort order", "dashboard",
            choices=("newest", "oldest", "largest")),
    Setting("dashboard_volume", 70, "initial player volume (%)", "dashboard", minimum=0, maximum=100),
    Setting("player_backend", "universal", "video player used inside the dashboard: universal = libmpv/libvlc/embedded HWND universal engine + Qt fallback, auto = Qt default, ffmpeg = Qt FFmpeg, windows = WMF", "dashboard",
            choices=("universal", "auto", "ffmpeg", "windows")),
    Setting("dashboard_external_fallback", True, "when a clip cannot be played in the dashboard even after the "
            "automatic retries, open it in the default player", "dashboard"),
    Setting("dashboard_capture_keys", True, "while the dashboard is open over a fullscreen game, use "
            "Esc / arrows / Enter / Space globally (the game does not receive them)", "dashboard"),
    Setting("overlay_fullscreen_mode", "show", "overlays over an exclusive-fullscreen game: show them "
            "(never takes focus), only play a sound, or stay off", "dashboard",
            choices=("show", "sound", "off")),
    # ---- clip-recorded overlay (notifier) ----------------------------------------
    Setting("notifier_enabled", True, "show the 'clip recorded' overlay", "notifier"),
    Setting("notifier_position", "bottom-right", "overlay position preset", "notifier",
            choices=NOTIFIER_POSITIONS),
    Setting("notifier_x", 100, "overlay X in screen pixels (position = custom)", "notifier",
            minimum=-20000, maximum=20000),
    Setting("notifier_y", 100, "overlay Y in screen pixels (position = custom)", "notifier",
            minimum=-20000, maximum=20000),
    Setting("notifier_margin", 24, "distance from the screen edge for presets (px)", "notifier",
            minimum=0, maximum=500),
    Setting("notifier_duration", 5.0, "seconds the overlay stays visible", "notifier",
            minimum=1.0, maximum=30.0),
    Setting("notifier_monitor", 0, "screen for the overlay presets (0 = primary)", "notifier",
            minimum=0, maximum=15),
    Setting("notifier_thumbnail", True, "show a thumbnail in the overlay", "notifier"),
    Setting("notifier_opacity", 0.95, "overlay transparency: 1.0 = solid, lower = see-through",
            "notifier", minimum=0.2, maximum=1.0),
    Setting("notifier_scale", 100, "overlay size in percent", "notifier", minimum=60, maximum=250),
    Setting("notifier_animation", "fade", "appear / disappear animation", "notifier",
            choices=("fade", "slide", "roll", "none")),
    Setting("notifier_roll_edge", "auto", "roll animation: which screen edge the pop-up rolls out of and "
            "back into (auto = nearest side edge)", "notifier",
            choices=("auto", "left", "right", "top", "bottom")),
    Setting("notifier_fade_in_ms", 180, "overlay fade-in time", "notifier", minimum=0, maximum=3000),
    Setting("notifier_fade_out_ms", 450, "overlay fade-out time", "notifier", minimum=0, maximum=3000),
    Setting("notifier_show_process", True, "show the focused program's name in the overlay", "notifier"),
    Setting("notifier_corner_radius", 12, "overlay corner radius (px)", "notifier", minimum=0, maximum=40),
    Setting("notifier_accent", "#fcee0a", "overlay accent colour", "notifier", pattern=HEX),
    Setting("notifier_click_action", "dashboard", "what clicking the overlay does", "notifier",
            choices=("dashboard", "folder", "none")),
    # ---- automatic mode ------------------------------------------------------------
    Setting("auto_mode", False, "keep Instant Replay off until one of the listed programs is running",
            "auto"),
    Setting("auto_processes", "csgo.exe, cs2.exe, dota2.exe",
            "comma separated program names that switch recording on", "auto"),
    Setting("auto_start_delay", 15, "seconds to wait after the program appeared before recording "
            "starts (lets a game finish its screen-mode switch)", "auto", minimum=0, maximum=300),
    Setting("auto_stop_delay", 10, "seconds to keep recording after the program closed", "auto",
            minimum=0, maximum=600),
    Setting("auto_poll_interval", 2, "seconds between program checks", "auto", minimum=1, maximum=30),
    Setting("process_profiles", '[{"process": "cs2.exe", "auto_record": true, "buffer_seconds": 300, "clip_seconds": 60, "gui_accent_color": "#fcee0a", "dashboard_bg_color": "#0a0b10", "dashboard_accent_color": "#00f0ff", "notifier_accent": "#fcee0a", "tray_icon_color": "#ff003c"}, {"process": "cyberpunk2077.exe", "auto_record": true, "buffer_seconds": 600, "clip_seconds": 90, "gui_accent_color": "#00f0ff", "dashboard_bg_color": "#0d0914", "dashboard_accent_color": "#fcee0a", "notifier_accent": "#ff003c", "tray_icon_color": "#00f0ff"}, {"process": "dota2.exe", "auto_record": true, "buffer_seconds": 300, "clip_seconds": 45, "gui_accent_color": "#ff003c", "dashboard_bg_color": "#0a0d12", "dashboard_accent_color": "#3ecf8e", "notifier_accent": "#3ecf8e", "tray_icon_color": "#fcee0a"}]', "JSON list of per-process profiles (process, auto_record, buffer_seconds, clip_seconds, gui_accent_color, dashboard_bg_color, dashboard_accent_color, notifier_accent, tray_icon_color)", "auto"),
]
SCHEMA: dict[str, Setting] = {s.key: s for s in SETTINGS}
LEGACY_KEYS = {"ffmpeg_path", "ffprobe_path", "tag_focused_window"}       # replaced by ffmpeg_source / ffmpeg_dir

# Changing any of these requires restarting FFmpeg (and clears the rolling buffer).
RESTART_KEYS = frozenset({
    "ffmpeg_source", "ffmpeg_dir", "loglevel", "ffmpeg_report", "buffer_seconds", "work_dir",
    "segment_dir", "capture", "capture_window", "monitor", "region", "draw_mouse", "fps",
    "resolution", "video_encoder", "rate_control", "video_bitrate", "max_bitrate", "quality",
    "preset", "tune", "profile", "zero_copy", "extra_video_args", "audio_source", "audio_device",
    "follow_default_audio", "audio_follow_interval", "dshow_device", "audio_codec", "audio_bitrate",
    "audio_sample_rate", "audio_channels", "audio_gain_db", "audio_offset_ms", "extra_audio_args",
    "record_cmd_override", "segment_format", "ring_format", "buffer_mode", "ring_storage", "ring_size_mb", "keyframe_seconds",
    "encoder_threads", "filter_threads", "gpu_encoder_index", "ram_limit_mb", "capture_retry", "capture_retry_max", "capture_stall_seconds",
})


def defaults() -> dict[str, Any]:
    return {s.key: s.default for s in SETTINGS}


def restart_needed(old: dict[str, Any], new: dict[str, Any]) -> list[str]:
    return sorted(k for k in RESTART_KEYS if old.get(k) != new.get(k))


def coerce(s: Setting, value: Any) -> Any:
    """Convert/validate a value for setting s. Raises ValueError with a readable message."""
    d = s.default
    if isinstance(d, bool):
        if isinstance(value, bool):
            v = value
        elif isinstance(value, (int, float)):
            v = bool(value)
        elif isinstance(value, str) and value.strip().lower() in ("1", "true", "yes", "on", "y"):
            v = True
        elif isinstance(value, str) and value.strip().lower() in ("0", "false", "no", "off", "n"):
            v = False
        else:
            raise ValueError("must be true or false")
    elif isinstance(d, int):
        try:
            v = int(float(value))
        except (TypeError, ValueError):
            raise ValueError("must be a whole number")
    elif isinstance(d, float):
        try:
            v = float(value)
        except (TypeError, ValueError):
            raise ValueError("must be a number")
    else:
        v = "" if value is None else str(value).strip()
        if s.pattern and not re.fullmatch(s.pattern, v):
            raise ValueError("has the wrong format" + (" (expected #RRGGBB)" if s.pattern == HEX else ""))

    if s.choices is not None:
        if isinstance(v, str):
            lookup = {str(c).lower(): c for c in s.choices}
            if v.lower() not in lookup:
                raise ValueError(f"must be one of {list(s.choices)}")
            v = lookup[v.lower()]
        elif v not in s.choices:
            raise ValueError(f"must be one of {list(s.choices)}")
    if isinstance(v, (int, float)) and not isinstance(v, bool):
        if s.minimum is not None and v < s.minimum:
            raise ValueError(f"must be >= {s.minimum:g}")
        if s.maximum is not None and v > s.maximum:
            raise ValueError(f"must be <= {s.maximum:g}")
    return v


# ---------------------------------------------------------------------------
# small parsers shared with the engine
# ---------------------------------------------------------------------------

def parse_region(text: str) -> tuple[int, int, int, int]:
    m = re.fullmatch(r"\s*(-?\d+)\s*,\s*(-?\d+)\s*,\s*(\d+)\s*x\s*(\d+)\s*", text)
    if not m:
        raise ValueError('region must look like "0,0,1920x1080"')
    return tuple(int(v) for v in m.groups())  # type: ignore[return-value]


def parse_resolution(text: str) -> tuple[int, int] | None:
    if not text or text.lower() == "native":
        return None
    m = re.fullmatch(r"\s*(\d+)\s*[xX]\s*(\d+)\s*", text)
    if not m:
        raise ValueError('resolution must be "native" or WxH such as 1920x1080')
    return int(m.group(1)), int(m.group(2))


def parse_process_list(text: str) -> list[str]:
    items = [p.strip().lower() for p in re.split(r"[,;\n]+", text or "")]
    return [p for p in dict.fromkeys(items) if p]


def parse_cpu_list(text: str, limit: int | None = None) -> list[int]:
    """'0-3,6' -> [0,1,2,3,6]. Raises ValueError. limit = number of cores (indexes must be below it)."""
    out: list[int] = []
    for part in re.split(r"[,;\s]+", (text or "").strip()):
        if not part:
            continue
        m = re.fullmatch(r"(\d+)(?:-(\d+))?", part)
        if not m:
            raise ValueError(f"'{part}' is not a core number or range like 0-3")
        a = int(m.group(1))
        b = int(m.group(2)) if m.group(2) else a
        if b < a:
            raise ValueError(f"range '{part}' runs backwards")
        out += range(a, b + 1)
    out = sorted(set(out))
    if limit is not None and out and out[-1] >= limit:
        raise ValueError(f"core {out[-1]} does not exist (this PC has {limit} logical cores: 0-{limit - 1})")
    return out


def parse_bitrate(text: str) -> float | None:
    m = re.fullmatch(r"\s*([\d.]+)\s*([kKmM]?)\s*", str(text))
    if not m:
        return None
    return float(m.group(1)) * {"": 1, "k": 1e3, "m": 1e6}[m.group(2).lower()]


def validate_all(cfg: dict[str, Any]) -> list[str]:
    """Cross-field checks. Returns human readable problems (empty list = fine)."""
    problems: list[str] = []
    try:
        parse_resolution(cfg["resolution"])
    except ValueError as e:
        problems.append(str(e))
    if cfg["region"]:
        try:
            parse_region(cfg["region"])
        except ValueError as e:
            problems.append(str(e))
    if cfg["audio_source"] == "dshow" and not cfg["dshow_device"]:
        problems.append("audio source is DirectShow but no DirectShow device name is set")
    for k in ("hotkey", "dashboard_hotkey", "toggle_hotkey"):
        if not cfg[k].strip():
            problems.append(f"the {k.replace('_', ' ')} must not be empty")
    keys = [cfg[k].strip().lower() for k in ("hotkey", "dashboard_hotkey", "toggle_hotkey") if cfg[k].strip()]
    if len(set(keys)) != len(keys):
        problems.append("save, dashboard and on/off hotkeys must all be different")
    if not cfg["segment_format"].strip():
        problems.append("the segment container is empty")
    if cfg["auto_mode"] and not parse_process_list(cfg["auto_processes"]):
        problems.append("automatic mode is on but the program list is empty")
    if cfg["ffmpeg_source"] == "custom" and not cfg["ffmpeg_dir"]:
        problems.append("FFmpeg source is 'custom folder' but no folder is set")
    if not cfg["video_encoder"].strip():
        problems.append("the video encoder name is empty")
    if cfg["audio_source"] != "none" and not cfg["audio_codec"].strip():
        problems.append("the audio codec name is empty")
    for k in ("video_bitrate", "audio_bitrate", "max_bitrate"):
        if cfg[k] and parse_bitrate(cfg[k]) is None:
            problems.append(f"{k.replace('_', ' ')} '{cfg[k]}' is not a bitrate (examples: 12M, 8000k)")
    n_cpu = os.cpu_count() or None
    for k in ("cpu_affinity", "ffmpeg_affinity"):
        try:
            parse_cpu_list(cfg[k], n_cpu)
        except ValueError as e:
            problems.append(f"{k.replace('_', ' ')}: {e}")
    if cfg["capture"] == "gfxcapture" and cfg["capture_window"] and "." not in cfg["capture_window"]:
        problems.append("capture window should be a program name such as cs2.exe")
    return problems


def soft_warnings(cfg: dict[str, Any]) -> list[str]:
    """Compatibility notes are shown inside the ? Help window; GUI enforces valid options directly."""
    return []


# ---------------------------------------------------------------------------
# FFmpeg tool resolution
# ---------------------------------------------------------------------------

def apply_tools(cfg: dict[str, Any]) -> dict[str, Any]:
    """Fill the runtime-only keys ffmpeg_path / ffprobe_path (+ status) from ffmpeg_source."""
    r = pyir_ffmpeg.resolve_tools(cfg["ffmpeg_source"], cfg["ffmpeg_dir"])
    cfg["ffmpeg_path"] = r["ffmpeg"] or "ffmpeg"
    cfg["ffprobe_path"] = r["ffprobe"] or "ffprobe"
    cfg["_ffmpeg_ok"] = bool(r["ffmpeg"])
    cfg["_ffmpeg_where"] = r["where"]
    cfg["_ffmpeg_error"] = r["error"]
    return r


# ---------------------------------------------------------------------------
# config file
# ---------------------------------------------------------------------------

def load_config(path: Path) -> tuple[dict[str, Any], list[str], bool]:
    """-> (settings, notes, existed). Bad/unknown values are reported and replaced by defaults."""
    cfg = defaults()
    notes: list[str] = []
    existed = path.exists()
    if existed:
        try:
            raw = json.loads(path.read_text(encoding="utf-8"))
            data = raw.get("settings", {}) if isinstance(raw, dict) else {}
            if not isinstance(data, dict):
                raise ValueError("'settings' must be an object")
        except Exception as e:
            bad = path.with_suffix(path.suffix + ".bad")
            try:
                shutil.copyfile(path, bad)
                notes.append(f"{path.name} is unreadable ({e}); backed up to {bad.name}, using defaults")
            except OSError:
                notes.append(f"{path.name} is unreadable ({e}); using defaults")
            data = {}
        for k, v in data.items():
            if k in LEGACY_KEYS:
                continue
            s = SCHEMA.get(k)
            if s is None:
                notes.append(f"unknown setting ignored: {k}")
                continue
            try:
                cfg[k] = coerce(s, v)
            except ValueError as e:
                notes.append(f"{k}={v!r} {e}; using default {s.default!r}")
        # old configs stored one of the 3 codecs as a short name
        if cfg["audio_codec"] == "mp3":
            cfg["audio_codec"] = "libmp3lame"
        # Enforce strict container / codec / sample-rate / channel compatibility on loaded config
        active_fmt = cfg["ring_format"] if cfg.get("buffer_mode", "ring") == "ring" else cfg["segment_format"]
        if not pyir_ffmpeg.container_supports_video(active_fmt, cfg["video_encoder"]):
            cfg["video_encoder"] = pyir_ffmpeg.fallback_video_codec_for_container(active_fmt, cfg["video_encoder"])
        if not pyir_ffmpeg.container_supports_audio(active_fmt, cfg["audio_codec"]):
            cfg["audio_codec"] = pyir_ffmpeg.fallback_audio_codec_for_container(active_fmt, cfg["audio_codec"])
        allowed_sr = pyir_ffmpeg.allowed_audio_sample_rates(cfg["audio_codec"], active_fmt)
        if cfg["audio_sample_rate"] not in allowed_sr:
            cfg["audio_sample_rate"] = 48000 if 48000 in allowed_sr else allowed_sr[-1]
        allowed_ch = pyir_ffmpeg.allowed_audio_channels(cfg["audio_codec"], active_fmt)
        if cfg["audio_channels"] not in allowed_ch:
            cfg["audio_channels"] = 2 if 2 in allowed_ch else allowed_ch[0]
    apply_tools(cfg)
    return cfg, notes, existed


def save_config(cfg: dict[str, Any], path: Path) -> None:
    doc = {
        "version": CONFIG_VERSION,
        "saved": datetime.now().strftime("%Y-%m-%d %H:%M:%S"),
        "settings": {s.key: cfg[s.key] for s in SETTINGS},
        "descriptions": {s.key: s.help for s in SETTINGS},
    }
    tmp = path.with_suffix(path.suffix + ".tmp")
    tmp.write_text(json.dumps(doc, indent=2, ensure_ascii=False), encoding="utf-8")
    os.replace(tmp, path)


def parse_profiles(cfg: dict[str, Any]) -> list[dict[str, Any]]:
    """Return validated list of per-process profile dicts from cfg['process_profiles']."""
    raw = cfg.get("process_profiles", "[]")
    try:
        items = json.loads(raw) if isinstance(raw, str) else list(raw)
    except Exception:
        items = []
    out: list[dict[str, Any]] = []
    for it in items:
        if not isinstance(it, dict) or not it.get("process"):
            continue
        out.append({
            "process": str(it["process"]).strip().lower(),
            "auto_record": bool(it.get("auto_record", True)),
            "buffer_seconds": max(10, int(it.get("buffer_seconds", cfg.get("buffer_seconds", 300)))),
            "clip_seconds": max(0, int(it.get("clip_seconds", cfg.get("clip_seconds", 60)))),
            "gui_accent_color": str(it.get("gui_accent_color", cfg.get("gui_accent_color", "#fcee0a"))),
            "dashboard_bg_color": str(it.get("dashboard_bg_color", cfg.get("dashboard_bg_color", "#0a0b10"))),
            "dashboard_accent_color": str(it.get("dashboard_accent_color", cfg.get("dashboard_accent_color", "#00f0ff"))),
            "notifier_accent": str(it.get("notifier_accent", cfg.get("notifier_accent", "#fcee0a"))),
            "tray_icon_color": str(it.get("tray_icon_color", cfg.get("tray_icon_color", "#ff003c"))),
        })
    return out
