"""
FFmpeg support code (no GUI):

  resolve_tools()      find ffmpeg / ffprobe: tool "essentials" folder, a chosen folder, or PATH
  scan_sources()       check which download sources are reachable
  download()           scan, download, verify and unpack FFmpeg into the essentials folder
  list_encoders()      every video / audio encoder of the installed FFmpeg
  encoder_help()       `ffmpeg -h encoder=NAME` (all options of one encoder)
  command templates    split / join / expand editable FFmpeg command lines
"""

from __future__ import annotations

import hashlib
import json
import os
import re
import shlex
import shutil
import subprocess
import tempfile
import threading
import time
import urllib.request
import zipfile
from collections import deque
from pathlib import Path
from typing import Any, Callable

from pyir_log import hub
from pyir_paths import APP_DIR, ESSENTIALS_DIR, NOWIN

L = hub.logger("ffmpeg")
EXE = ".exe" if os.name == "nt" else ""

# ---------------------------------------------------------------------------
# facts about the installed FFmpeg, cached on disk (keyed by path + size + date): starting a 200 MB ffmpeg.exe
# only to read its version or encoder list costs a second each time, so it is done once per FFmpeg build
# ---------------------------------------------------------------------------
CACHE_PATH = APP_DIR / "pyir_ffmpeg_cache.json"
_cache_lock = threading.Lock()
_cache_data: dict[str, Any] | None = None


def _cache_key(ffmpeg: str) -> str | None:
    try:
        st = os.stat(ffmpeg)
        return f"{ffmpeg}|{st.st_size}|{int(st.st_mtime)}"
    except OSError:
        return None


def _cache_load() -> dict[str, Any]:
    global _cache_data
    if _cache_data is None:
        try:
            _cache_data = json.loads(CACHE_PATH.read_text(encoding="utf-8"))
        except Exception:
            _cache_data = {}
    return _cache_data


def cache_get(ffmpeg: str, name: str) -> Any:
    k = _cache_key(ffmpeg)
    with _cache_lock:
        return _cache_load().get(k, {}).get(name) if k else None


def cache_put(ffmpeg: str, name: str, value: Any) -> None:
    k = _cache_key(ffmpeg)
    if not k:
        return
    with _cache_lock:
        data = _cache_load()
        for old in [x for x in data if x != k]:
            del data[old]                                    # only the current FFmpeg build is remembered
        data.setdefault(k, {})[name] = value
        try:
            tmp = CACHE_PATH.with_suffix(".tmp")
            tmp.write_text(json.dumps(data), encoding="utf-8")
            os.replace(tmp, CACHE_PATH)
        except OSError:
            pass


# ---------------------------------------------------------------------------
# locating FFmpeg
# ---------------------------------------------------------------------------

def _in_dir(d: Path) -> tuple[str | None, str | None]:
    for sub in (d, d / "bin"):
        ff, fp = sub / f"ffmpeg{EXE}", sub / f"ffprobe{EXE}"
        if ff.is_file():
            return str(ff), (str(fp) if fp.is_file() else None)
    return None, None


def resolve_tools(source: str, custom_dir: str = "") -> dict[str, Any]:
    """-> {'ffmpeg','ffprobe','where','error'}. source: essentials | custom | path."""
    out: dict[str, Any] = {"ffmpeg": None, "ffprobe": None, "where": "", "error": ""}
    if source == "custom":
        if not custom_dir:
            out["error"] = "no FFmpeg folder has been chosen"
            return out
        ff, fp = _in_dir(Path(custom_dir))
        out["where"] = f"folder {custom_dir}"
        if not ff:
            out["error"] = f"ffmpeg{EXE} not found in {custom_dir} (or its bin subfolder)"
    elif source == "path":
        ff, fp = shutil.which("ffmpeg"), shutil.which("ffprobe")
        out["where"] = "PATH"
        if not ff:
            out["error"] = "ffmpeg was not found in PATH"
    else:
        ff, fp = _in_dir(ESSENTIALS_DIR)
        out["where"] = f"tool folder {ESSENTIALS_DIR}"
        if not ff:
            out["error"] = f"ffmpeg{EXE} not found in {ESSENTIALS_DIR}"
    out["ffmpeg"], out["ffprobe"] = ff, fp
    if ff and not fp:
        # ffprobe next to ffmpeg is required for the clip length trim; fall back to PATH
        out["ffprobe"] = shutil.which("ffprobe")
    return out


def version(ffmpeg: str) -> str:
    hit = cache_get(ffmpeg, "version")
    if hit:
        return hit
    v = _version_uncached(ffmpeg)
    if v:
        cache_put(ffmpeg, "version", v)
    return v


def _version_uncached(ffmpeg: str) -> str:
    try:
        r = subprocess.run([ffmpeg, "-version"], capture_output=True, text=True, timeout=15, **NOWIN)
        first = (r.stdout or "").splitlines()[0] if r.stdout else ""
        m = re.search(r"version\s+(\S+)", first)
        return m.group(1) if m else first
    except Exception:
        return ""


_filter_names: dict[str, set] = {}


def has_filter(ffmpeg: str, name: str) -> bool:
    try:
        if ffmpeg not in _filter_names:
            names = cache_get(ffmpeg, "filters")
            if names is None:
                r = subprocess.run([ffmpeg, "-hide_banner", "-filters"], capture_output=True, text=True,
                                   encoding="utf-8", errors="replace", timeout=30, **NOWIN)
                names = re.findall(r"^\s[\w.]{3}\s(\S+)\s", r.stdout, re.M)
                if names:
                    cache_put(ffmpeg, "filters", names)
            _filter_names[ffmpeg] = set(names)
        return name in _filter_names[ffmpeg]
    except Exception:
        return False


# ---------------------------------------------------------------------------
# options that newer FFmpeg builds stopped accepting in front of an input
# (FFmpeg 9.x: "-thread_queue_size" became an output/muxer option)
# ---------------------------------------------------------------------------

DISABLED_INPUT_OPTS: set[str] = set()                  # filled by the probe and by the engine's self-healing
_opt_cache: dict[tuple[str, str], bool] = {}
_BAD_OPT_RE = re.compile(r"Option\s+(\w+)\b.*cannot be applied to input|Unrecognized option '-?(\w+)'|"
                         r"Option\s+(\w+)\s+not found", re.I)


def input_option_ok(ffmpeg: str, opt: str, value: str = "8") -> bool:
    """True when `ffmpeg -<opt> <value> -i <input>` is accepted (result cached per binary)."""
    if opt in DISABLED_INPUT_OPTS:
        return False
    try:
        key = (f"{ffmpeg}|{os.path.getmtime(ffmpeg)}", opt)
    except OSError:
        return True                                    # ffmpeg missing: nothing to learn here
    if key in _opt_cache:
        return _opt_cache[key]
    hit = cache_get(ffmpeg, f"opt:{opt}")
    if hit is not None:
        _opt_cache[key] = bool(hit)
        return bool(hit)
    ok = True
    try:
        r = subprocess.run([ffmpeg, "-hide_banner", "-loglevel", "error", f"-{opt}", value, "-f", "lavfi",
                            "-i", "anullsrc=d=0.05", "-t", "0.05", "-f", "null", "-"],
                           capture_output=True, text=True, encoding="utf-8", errors="replace",
                           timeout=20, **NOWIN)
        err = (r.stderr or "")
        ok = r.returncode == 0 and not _BAD_OPT_RE.search(err)
        if not ok:
            L.warning(f"this FFmpeg does not accept -{opt} in front of an input; it is left out "
                      f"({err.strip().splitlines()[0][:160] if err.strip() else 'exit code ' + str(r.returncode)})")
    except Exception as e:
        L.trace(f"option probe for -{opt} failed ({e}); assuming it is accepted")
    _opt_cache[key] = ok
    cache_put(ffmpeg, f"opt:{opt}", ok)
    return ok


def tq(ffmpeg: str, size: int) -> list[str]:
    """['-thread_queue_size', N] for builds that still take it on inputs, [] for newer ones."""
    return ["-thread_queue_size", str(size)] if input_option_ok(ffmpeg, "thread_queue_size") else []


def rejected_option(lines) -> str:
    """Name of an option FFmpeg refused in front of an input (from its error output), or ''."""
    for ln in lines:
        m = _BAD_OPT_RE.search(ln)
        if m:
            return next(g for g in m.groups() if g)
    return ""


def strip_options(cmd: list[str], opts: set[str]) -> list[str]:
    """Remove '-opt value' pairs for every option in opts (used by the engine's self-healing)."""
    out, i = [], 0
    while i < len(cmd):
        if cmd[i].lstrip("-") in opts and cmd[i].startswith("-"):
            i += 2
            continue
        out.append(cmd[i])
        i += 1
    return out


# ---------------------------------------------------------------------------
# encoder catalogue
# ---------------------------------------------------------------------------

_enc_cache: dict[tuple[str, float], dict[str, list]] = {}
_ENC_RE = re.compile(r"^ ([VAS])([.FSXBD]{5}) (\S+)\s+(.*)$")
HW_MARKERS = ("nvenc", "amf", "qsv", "vaapi", "videotoolbox", "_mf", "v4l2m2m", "vulkan", "omx", "rkmpp")


def is_hardware(name: str) -> bool:
    return any(m in name for m in HW_MARKERS)


def list_encoders(ffmpeg: str) -> dict[str, list[tuple[str, str, bool]]]:
    """{'video': [(name, description, hardware)], 'audio': [...]}, sorted by name."""
    try:
        key = (ffmpeg, os.path.getmtime(ffmpeg))
    except OSError:
        key = (ffmpeg, 0.0)
    if key in _enc_cache:
        return _enc_cache[key]
    hit = cache_get(ffmpeg, "encoders")
    if hit:
        res = {k: [tuple(x) for x in v] for k, v in hit.items()}
        _enc_cache[key] = res
        return res
    res: dict[str, list] = {"video": [], "audio": []}
    try:
        r = subprocess.run([ffmpeg, "-hide_banner", "-encoders"], capture_output=True, text=True,
                           encoding="utf-8", errors="replace", timeout=40, **NOWIN)
        for line in r.stdout.splitlines():
            m = _ENC_RE.match(line)
            if not m:
                continue
            kind, _flags, name, desc = m.groups()
            if name == "=":                      # legend line of the FFmpeg output, not an encoder
                continue
            if kind == "V":
                res["video"].append((name, desc.strip(), is_hardware(name)))
            elif kind == "A":
                res["audio"].append((name, desc.strip(), False))
    except Exception as e:
        L.warning(f"could not list encoders: {e}")
    for k in res:
        res[k].sort(key=lambda t: t[0].lower())
    _enc_cache[key] = res
    if res["video"]:
        cache_put(ffmpeg, "encoders", res)
    return res


def encoder_help(ffmpeg: str, name: str) -> str:
    try:
        r = subprocess.run([ffmpeg, "-hide_banner", "-h", f"encoder={name}"], capture_output=True,
                           text=True, encoding="utf-8", errors="replace", timeout=30, **NOWIN)
        return (r.stdout or r.stderr or "").strip() or "(no information)"
    except Exception as e:
        return f"(could not run ffmpeg: {e})"


# Which encoders produce streams that the rolling MPEG-TS buffer can carry.
# Note: MPEG-TS cannot carry raw PCM (pcm_s16le/s24le) or AV1/VP9/FLAC/Vorbis; s302m is the MPEG-TS PCM carrier.
_TS_VIDEO = ("h264", "libx264", "libopenh264", "hevc", "libx265", "mpeg2", "mpeg1", "mpeg4",
             "libxvid", "vc1", "h263", "dirac", "vc2", "libschroedinger")
_TS_AUDIO = ("aac", "libfdk_aac", "mp2", "mp3", "libmp3lame", "libtwolame", "ac3", "ac3_fixed", "eac3", "opus",
             "libopus", "dts", "dca", "s302m", "pcm_bluray", "libshine", "mp3_mf", "aac_mf")


def ts_compatible(name: str, kind: str) -> bool:
    n = name.lower().strip()
    return any(n == p or n.startswith(p) for p in (_TS_VIDEO if kind == "video" else _TS_AUDIO))


def _norm_container(container: str) -> str:
    c = (container or "mpegts").strip().lower()
    if c in ("ts", "mpegtsraw"):
        return "mpegts"
    if c in ("mkv", "matroska,webm"):
        return "matroska"
    return c


def container_supports_video(container: str, encoder: str) -> bool:
    """Return True if `encoder` can be muxed into `container`."""
    c = _norm_container(container)
    n = (encoder or "").strip().lower()
    if not n or n == "copy":
        return True
    if c in ("matroska", "nut"):
        return True
    if c == "mpegts":
        return ts_compatible(n, "video")
    if c == "mp4":
        prefixes = ("h264", "libx264", "libopenh264", "hevc", "libx265", "av1", "libsvtav1",
                    "libaom", "librav1e", "mpeg4", "libxvid", "mpeg2", "vp9", "libvpx-vp9")
        return any(n == p or n.startswith(p) for p in prefixes)
    if c == "mov":
        prefixes = ("h264", "libx264", "libopenh264", "hevc", "libx265", "prores", "mpeg4",
                    "libxvid", "mjpeg", "dnxhd")
        return any(n == p or n.startswith(p) for p in prefixes)
    if c == "webm":
        prefixes = ("vp8", "vp9", "libvpx", "av1", "libsvtav1", "libaom", "librav1e")
        return any(n == p or n.startswith(p) for p in prefixes)
    if c == "flv":
        prefixes = ("h264", "libx264", "libopenh264", "flv")
        return any(n == p or n.startswith(p) for p in prefixes)
    if c == "mpeg":
        prefixes = ("mpeg1", "mpeg2", "h264", "libx264")
        return any(n == p or n.startswith(p) for p in prefixes)
    if c == "ogg":
        prefixes = ("theora", "libtheora", "vp8", "vp9", "libvpx")
        return any(n == p or n.startswith(p) for p in prefixes)
    if c == "avi":
        prefixes = ("h264", "libx264", "mpeg4", "libxvid", "mjpeg", "ffv1", "huffyuv",
                    "utvideo", "wmv1", "wmv2", "msmpeg4")
        return any(n == p or n.startswith(p) for p in prefixes)
    if c == "asf":
        prefixes = ("wmv1", "wmv2", "msmpeg4", "h264", "libx264", "mpeg4")
        return any(n == p or n.startswith(p) for p in prefixes)
    return True


def container_supports_audio(container: str, encoder: str) -> bool:
    """Return True if audio `encoder` can be muxed directly into `container`."""
    c = _norm_container(container)
    n = (encoder or "").strip().lower()
    if not n or n == "copy":
        return True
    alias_map = {"mp3": "libmp3lame", "opus": "libopus", "vorbis": "libvorbis"}
    n_canon = alias_map.get(n, n)
    if c == "mpegts":
        # Raw PCM (pcm_s16le, etc.) is NOT allowed in MPEG-TS; s302m must be used instead.
        if n.startswith("pcm_") and n != "pcm_bluray":
            return False
        return ts_compatible(n_canon, "audio")
    if c in ("matroska", "nut"):
        # s302m is an MPEG-TS private stream; standard containers use pcm_s16le/flac/aac/etc.
        return n_canon != "s302m"
    if c == "mp4":
        allowed = ("aac", "libfdk_aac", "aac_mf", "mp3", "libmp3lame", "mp3_mf", "libshine",
                   "mp2", "libtwolame", "ac3", "ac3_fixed", "eac3", "opus", "libopus", "flac", "alac")
        return n in allowed or n_canon in allowed
    if c == "mov":
        allowed = ("aac", "libfdk_aac", "aac_mf", "alac", "ac3", "ac3_fixed", "eac3",
                   "mp3", "libmp3lame", "mp3_mf", "pcm_s16le", "pcm_s24le", "pcm_s32le", "pcm_f32le")
        return n in allowed or n_canon in allowed
    if c == "webm":
        return n_canon in ("libopus", "opus", "libvorbis", "vorbis")
    if c == "ogg":
        return n_canon in ("libopus", "opus", "libvorbis", "vorbis", "flac", "speex")
    if c == "flv":
        return n_canon in ("aac", "libfdk_aac", "libmp3lame", "mp3", "pcm_s16le")
    if c == "mpeg":
        return n_canon in ("mp2", "libtwolame", "libmp3lame", "mp3", "ac3", "ac3_fixed", "pcm_s16le")
    if c == "avi":
        return n_canon in ("libmp3lame", "mp3", "ac3", "ac3_fixed", "pcm_s16le", "pcm_u8", "aac", "mp2", "libtwolame")
    if c == "asf":
        return n_canon in ("wmav1", "wmav2", "libmp3lame", "mp3", "ac3", "pcm_s16le", "aac")
    return True


def fallback_video_codec_for_container(container: str, current_codec: str) -> str:
    if container_supports_video(container, current_codec):
        return current_codec
    c = _norm_container(container)
    if c == "webm":
        return "libvpx-vp9"
    if c == "ogg":
        return "libtheora"
    if c == "mpeg":
        return "mpeg2video"
    return "h264_nvenc"


def fallback_audio_codec_for_container(container: str, current_codec: str) -> str:
    if container_supports_audio(container, current_codec):
        return current_codec
    c = _norm_container(container)
    cur = (current_codec or "").strip().lower()
    if c == "mpegts" and cur.startswith("pcm_"):
        return "s302m"
    if c != "mpegts" and cur == "s302m":
        return "pcm_s16le" if container_supports_audio(c, "pcm_s16le") else "aac"
    if c in ("webm", "ogg"):
        return "libopus"
    if c == "mpeg":
        return "mp2"
    return "aac"


ALL_SAMPLE_RATES = (22050, 32000, 44100, 48000, 96000)
ALL_CHANNELS = (1, 2, 6)


def allowed_audio_sample_rates(codec: str, container: str = "") -> tuple[int, ...]:
    """Return tuple of valid sample rates (Hz) for the given audio codec."""
    n = (codec or "aac").strip().lower()
    if container and _norm_container(container) == "mpegts" and n.startswith("pcm_"):
        n = "s302m"
    if n == "s302m":
        return (48000,)
    if n in ("libopus", "opus"):
        return (48000,)
    if n in ("ac3", "ac3_fixed", "eac3"):
        return (32000, 44100, 48000)
    if n in ("mp2", "libtwolame", "libmp3lame", "mp3", "mp3_mf", "libshine"):
        return (22050, 32000, 44100, 48000)
    return ALL_SAMPLE_RATES


def allowed_audio_channels(codec: str, container: str = "") -> tuple[int, ...]:
    """Return tuple of valid channel counts for the given audio codec."""
    n = (codec or "aac").strip().lower()
    if container and _norm_container(container) == "mpegts" and n.startswith("pcm_"):
        n = "s302m"
    if n == "s302m":
        return (2, 6)
    if n in ("mp2", "libtwolame", "libmp3lame", "mp3", "mp3_mf", "libshine"):
        return (1, 2)
    return ALL_CHANNELS


def audio_supports_bitrate(codec: str, container: str = "") -> bool:
    """Return False for lossless / uncompressed audio codecs where -b:a is unused."""
    n = (codec or "aac").strip().lower()
    if container and _norm_container(container) == "mpegts" and n.startswith("pcm_"):
        n = "s302m"
    return not n.startswith(("pcm_", "s302m", "flac", "alac", "wavpack", "tta"))


# ---------------------------------------------------------------------------
# download: always the NEWEST build, fetched over several connections
# ---------------------------------------------------------------------------

GH_API_BTBN = "https://api.github.com/repos/BtbN/FFmpeg-Builds/releases/tags/latest"
BTBN_MASTER_URL = "https://github.com/BtbN/FFmpeg-Builds/releases/download/latest/ffmpeg-master-latest-win64-gpl.zip"
GYAN_BASE = "https://www.gyan.dev/ffmpeg/builds"
GYAN_GH = "https://github.com/GyanD/codexffmpeg/releases/download"
CHANNELS = ("stable", "master")          # newest release / newest git master build
CONNECTIONS = 8                           # parallel ranged connections per download
BLOCK = 4 * 1024 * 1024                   # bytes per ranged request
BUILD_INFO = ESSENTIALS_DIR / "pyir_ffmpeg_build.json"     # remembers what was installed (for update checks)
_UA = {"User-Agent": "InstantReplay/3.1 (+ffmpeg-setup)", "Accept": "application/vnd.github+json"}

Progress = Callable[[str, float | None], None]      # (message, fraction 0..1 or None)


def _get(url: str, timeout: float = 15.0, headers: dict | None = None) -> bytes:
    req = urllib.request.Request(url, headers={**_UA, **(headers or {})})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.read()


def _ver_key(v: str) -> tuple:
    return tuple(int(x) for x in re.findall(r"\d+", v)[:4])


PACKAGES = {
    "auto": "Best available for the channel (BtbN gpl, with gyan.dev as a second source)",
    "essentials": "gyan.dev essentials: the common encoders and libraries, smallest download (stable channel only)",
    "full": "gyan.dev full: every library incl. extra codecs and filters (stable channel only)",
    "gpl": "BtbN gpl static build: all codecs incl. x264 / x265, every capture filter",
    "lgpl": "BtbN lgpl static build: no GPL-only codecs (no libx264 / libx265), hardware encoders still work",
}


def latest_candidates(channel: str = "stable", package: str = "auto") -> list[dict[str, Any]]:
    """Every place the NEWEST FFmpeg for this channel and package can be downloaded, resolved live:
    BtbN (GitHub release assets, fast CDN) and gyan.dev (release builds only; its git builds are 7z)."""
    out: list[dict[str, Any]] = []
    errors: list[str] = []
    want_btbn = package in ("auto", "gpl", "lgpl")
    want_gyan = channel == "stable" and package in ("auto", "essentials", "full")
    variant = "lgpl" if package == "lgpl" else "gpl"
    # ---- BtbN: rolling "latest" release lists master and the newest release branch ------------------
    if want_btbn:
        try:
            data = json.loads(_get(GH_API_BTBN))
            best, best_key = None, ()
            for a in data.get("assets", []):
                n = a.get("name", "")
                if not n.endswith(".zip") or f"win64-{variant}" not in n or "shared" in n:
                    continue
                if channel == "master":
                    if n == f"ffmpeg-master-latest-win64-{variant}.zip":
                        best = a
                        break
                else:
                    m = re.fullmatch(rf"ffmpeg-n(\d+(?:\.\d+)+)-latest-win64-{variant}-(\d+(?:\.\d+)+)\.zip", n)
                    if m and _ver_key(m.group(1)) > best_key:
                        best, best_key = a, _ver_key(m.group(1))
            if best:
                dg = str(best.get("digest") or "")
                out.append({"name": f"BtbN {variant} {channel} ({best['name']})", "source": "btbn", "channel": channel,
                            "url": best["browser_download_url"], "size": int(best.get("size") or 0),
                            "sha256": dg.split(":", 1)[1] if dg.startswith("sha256:") else "",
                            "sha_url": "", "published": best.get("updated_at", ""), "package": package,
                            "version": best["name"]})
            else:
                errors.append(f"BtbN: no {variant} asset in the latest release")
        except Exception as e:
            errors.append(f"BtbN API: {type(e).__name__}: {e}")
            if channel == "master" and variant == "gpl":      # fixed URL still works when the API is blocked
                out.append({"name": "BtbN master (direct link)", "source": "btbn", "channel": channel,
                            "url": BTBN_MASTER_URL, "size": 0, "sha256": "", "sha_url": "", "published": "",
                            "package": package, "version": "ffmpeg-master-latest-win64-gpl.zip"})
    # ---- gyan.dev: newest RELEASE (zip). master is only offered as 7z there, which is not used ----------
    if want_gyan:
        try:
            ver = _get(f"{GYAN_BASE}/release-version").decode().strip().splitlines()[0].strip()
            if re.fullmatch(r"\d+(\.\d+)+", ver):
                kinds = ("full", "essentials") if package == "auto" else (package,)
                for kind in kinds:
                    out.append({"name": f"gyan.dev release {ver} ({kind}, GitHub mirror)", "source": "gyan-gh",
                                "channel": channel, "url": f"{GYAN_GH}/{ver}/ffmpeg-{ver}-{kind}_build.zip",
                                "size": 0, "sha256": "", "sha_url": "", "published": "", "package": kind,
                                "version": ver})
                    out.append({"name": f"gyan.dev release {ver} ({kind})", "source": "gyan", "channel": channel,
                                "url": f"{GYAN_BASE}/ffmpeg-release-{kind}.zip", "size": 0, "sha256": "",
                                "sha_url": f"{GYAN_BASE}/ffmpeg-release-{kind}.zip.sha256", "published": "",
                                "package": kind, "version": ver})
        except Exception as e:
            errors.append(f"gyan.dev: {type(e).__name__}: {e}")
    for e in errors:
        L.warning(f"latest-build lookup: {e}")
    return out


def _probe(url: str, timeout: float = 12.0) -> dict[str, Any]:
    """Reachability, size, ranged-request support and a quick throughput sample (first 1 MB)."""
    t0 = time.time()
    try:
        req = urllib.request.Request(url, headers={**_UA, "Accept": "*/*", "Range": "bytes=0-1048575"})
        with urllib.request.urlopen(req, timeout=timeout) as r:
            data = r.read()
            dt = max(time.time() - t0, 0.001)
            cr = r.headers.get("Content-Range", "")
            total = int(cr.rsplit("/", 1)[-1]) if "/" in cr and cr.rsplit("/", 1)[-1].isdigit() else 0
            ranged = r.status == 206 and total > 0
            size = total or int(r.headers.get("Content-Length") or 0)
            return {"reachable": True, "size": size, "ranged": ranged, "speed": len(data) / dt / 1e6,
                    "note": f"HTTP {r.status}"}
    except Exception as e:
        return {"reachable": False, "size": 0, "ranged": False, "speed": 0.0, "note": f"{type(e).__name__}: {e}"}


def scan_sources(channel: str = "stable", progress: Progress | None = None,
                 package: str = "auto") -> list[dict[str, Any]]:
    """Resolve the newest build for the channel, test every download location and sort them fastest first."""
    if progress:
        progress("Looking up the newest FFmpeg release…", None)
    cands = latest_candidates(channel, package)
    for i, s in enumerate(cands):
        if progress:
            progress(f"Testing source {i + 1}/{len(cands)}: {s['name']} …", None)
        s.update(_probe(s["url"]))
        msg = (f"reachable, {s['size'] / 1e6:.0f} MB, {s['speed']:.1f} MB/s sample, "
               f"{'parallel' if s['ranged'] else 'single'} connection" if s["reachable"]
               else f"not reachable ({s['note']})")
        L.info(f"download source: {s['name']} -> {msg}")
        if progress:
            progress("  " + msg, None)
    cands.sort(key=lambda s: (not s["reachable"], -s["speed"]))
    return cands


def _sha_of(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for blk in iter(lambda: f.read(1 << 20), b""):
            h.update(blk)
    return h.hexdigest().lower()


def _fetch_single(url: str, dest: Path, cancel: threading.Event, progress: Progress | None, total: int) -> None:
    req = urllib.request.Request(url, headers={**_UA, "Accept": "*/*"})
    with urllib.request.urlopen(req, timeout=30) as r, open(dest, "wb") as f:
        total = int(r.headers.get("Content-Length") or 0) or total
        done, t0, last = 0, time.time(), 0.0
        while True:
            if cancel.is_set():
                raise InterruptedError("download cancelled")
            chunk = r.read(1 << 20)
            if not chunk:
                break
            f.write(chunk)
            done += len(chunk)
            now = time.time()
            if progress and now - last > 0.25:
                last = now
                sp = done / max(now - t0, 0.01) / 1e6
                progress(f"Downloading… {done / 1e6:.0f}{f' / {total / 1e6:.0f}' if total else ''} MB  "
                         f"({sp:.1f} MB/s, 1 connection)", (done / total) if total else None)


def _fetch_parallel(url: str, dest: Path, size: int, cancel: threading.Event, progress: Progress | None,
                    connections: int = CONNECTIONS) -> None:
    """Split the file into blocks and let N connections pull blocks until none are left."""
    with open(dest, "wb") as f:
        f.truncate(size)
    blocks = deque((o, min(o + BLOCK, size) - 1) for o in range(0, size, BLOCK))
    qlock, wlock = threading.Lock(), threading.Lock()
    state = {"done": 0, "err": None}
    t0 = time.time()
    fh = open(dest, "r+b")

    def worker() -> None:
        while not cancel.is_set() and state["err"] is None:
            with qlock:
                if not blocks:
                    return
                a, b = blocks.popleft()
            for attempt in range(4):
                try:
                    req = urllib.request.Request(url, headers={**_UA, "Accept": "*/*", "Range": f"bytes={a}-{b}"})
                    with urllib.request.urlopen(req, timeout=30) as r:
                        if r.status != 206:
                            raise RuntimeError(f"server ignored the range request (HTTP {r.status})")
                        data = r.read()
                    if len(data) != b - a + 1:
                        raise RuntimeError("short block")
                    with wlock:
                        fh.seek(a)
                        fh.write(data)
                        state["done"] += len(data)
                    break
                except Exception as e:
                    if attempt == 3:
                        state["err"] = e
                        return
                    time.sleep(0.5 * (attempt + 1))

    threads = [threading.Thread(target=worker, name=f"dl-{i}", daemon=True) for i in range(connections)]
    for t in threads:
        t.start()
    last = 0.0
    try:
        while any(t.is_alive() for t in threads):
            time.sleep(0.15)
            now = time.time()
            if progress and now - last > 0.25:
                last = now
                d = state["done"]
                sp = d / max(now - t0, 0.01) / 1e6
                eta = (size - d) / max(sp * 1e6, 1)
                progress(f"Downloading… {d / 1e6:.0f} / {size / 1e6:.0f} MB  ({sp:.1f} MB/s, "
                         f"{connections} connections, ~{eta:.0f} s left)", d / size)
    finally:
        for t in threads:
            t.join(timeout=1)
        fh.close()
    if cancel.is_set():
        raise InterruptedError("download cancelled")
    if state["err"] is not None:
        raise RuntimeError(f"parallel download failed: {state['err']}")
    if state["done"] != size:
        raise RuntimeError(f"incomplete download ({state['done']} of {size} bytes)")


def _extract(zpath: Path, target: Path, progress: Progress | None) -> None:
    with zipfile.ZipFile(zpath) as z:
        bad = z.testzip()
        if bad:
            raise RuntimeError(f"corrupt archive (first bad file: {bad})")
        names = {Path(n).name.lower(): n for n in z.namelist()
                 if "/bin/" in n.replace("\\", "/") and not n.endswith("/")}
        need = [f"ffmpeg{EXE}", f"ffprobe{EXE}"]
        if need[0] not in names:
            raise RuntimeError("the archive does not contain ffmpeg")
        if progress:
            progress("Unpacking ffmpeg and ffprobe…", None)
        for n in need:
            if n in names:
                out = target / (n + ".new")
                with z.open(names[n]) as src, open(out, "wb") as dst:
                    shutil.copyfileobj(src, dst, 1 << 20)
                os.replace(out, target / n)              # fails while the old ffmpeg.exe is running
                try:
                    os.chmod(target / n, 0o755)          # no-op on Windows, needed elsewhere
                except OSError:
                    pass


def download(progress: Progress | None = None, cancel: threading.Event | None = None,
             target: Path = ESSENTIALS_DIR, channel: str = "stable", package: str = "auto",
             connections: int = CONNECTIONS) -> Path:
    """Look up the newest build, pick the fastest reachable source, download it over several connections,
    verify it, unpack ffmpeg + ffprobe and remember what was installed."""
    cancel = cancel or threading.Event()
    scanned = scan_sources(channel, progress, package)
    candidates = [s for s in scanned if s["reachable"]]
    if not scanned:
        hint = ("note: gyan.dev publishes git (master) builds only as 7z, which this tool cannot unpack - use the "
                "'stable' channel or the 'gpl' / 'lgpl' package for master builds"
                if channel == "master" and package in ("essentials", "full") else
                "the lookup sites may be unreachable (no internet, or blocked)")
        raise RuntimeError(f"no download could be resolved for package '{package}' on the '{channel}' channel: {hint}")
    if not candidates:
        raise RuntimeError("no download source is reachable - check your internet connection or choose an "
                           "FFmpeg folder / PATH instead")
    target.mkdir(parents=True, exist_ok=True)
    last_err = ""
    for s in candidates:
        tmp = Path(tempfile.mkdtemp(prefix="pyir_ffmpeg_"))
        try:
            zpath = tmp / "ffmpeg.zip"
            if progress:
                progress(f"Selected: {s['name']}", 0.0)
            L.info(f"downloading FFmpeg from {s['url']}")
            if connections > 1 and s["ranged"] and s["size"] > 2 * BLOCK:
                try:
                    _fetch_parallel(s["url"], zpath, s["size"], cancel, progress, connections)
                except InterruptedError:
                    raise
                except Exception as e:
                    L.warning(f"parallel download failed ({e}); trying a single connection")
                    _fetch_single(s["url"], zpath, cancel, progress, s["size"])
            else:
                _fetch_single(s["url"], zpath, cancel, progress, s["size"])
            if progress:
                progress("Verifying the download…", None)
            want = s.get("sha256", "")
            if not want and s.get("sha_url"):
                try:
                    want = _get(s["sha_url"], 20, {"Accept": "*/*"}).decode().split()[0].strip().lower()
                except Exception as e:
                    L.warning(f"could not fetch the checksum ({e}); relying on the archive test only")
            if want:
                if _sha_of(zpath) != want.lower():
                    raise RuntimeError("SHA-256 checksum mismatch")
                L.info("FFmpeg download: SHA-256 checksum verified")
            _extract(zpath, target, progress)
            exe = target / f"ffmpeg{EXE}"
            v = version(str(exe))
            if not v:
                raise RuntimeError("the unpacked ffmpeg does not run")
            try:
                BUILD_INFO.write_text(json.dumps({
                    "source": s["source"], "channel": channel, "package": s.get("package", package),
                    "asset": s["version"], "published": s["published"],
                    "ffmpeg_version": v, "installed": time.strftime("%Y-%m-%d %H:%M:%S"),
                    "checked": time.time()}, indent=1), encoding="utf-8")
            except OSError:
                pass
            L.info(f"FFmpeg {v} installed into {target}")
            if progress:
                progress(f"Done: FFmpeg {v} installed in {target}", 1.0)
            return target
        except InterruptedError:
            raise
        except PermissionError as e:
            raise RuntimeError(f"cannot replace ffmpeg (is it still running?): {e}")
        except Exception as e:
            last_err = f"{s['name']}: {e}"
            L.warning(f"FFmpeg download failed from {s['name']}: {e}")
            if progress:
                progress(f"Failed ({e}) - trying the next source…", None)
        finally:
            shutil.rmtree(tmp, ignore_errors=True)
    raise RuntimeError(f"all download sources failed (last error: {last_err})")


# ---------------------------------------------------------------------------
# is a newer FFmpeg out?
# ---------------------------------------------------------------------------

def installed_info(ffmpeg: str) -> dict[str, Any]:
    info: dict[str, Any] = {"ffmpeg_version": version(ffmpeg)}
    try:
        info.update(json.loads(BUILD_INFO.read_text(encoding="utf-8")))
    except Exception:
        pass
    return info


def _date_in(text: str) -> str:
    m = re.search(r"(\d{4})-(\d{2})-(\d{2})", text or "")
    return "-".join(m.groups()) if m else ""


def _asset_ver(name: str) -> tuple:
    m = re.search(r"n?(\d+\.\d+(?:\.\d+)*)", name or "")
    return _ver_key(m.group(1)) if m else ()


def check_update(ffmpeg: str, channel: str = "stable", package: str = "auto") -> dict[str, Any]:
    """{'state': current|update|unknown|error, 'latest': str, 'installed': str, 'detail': str}"""
    inst = installed_info(ffmpeg)
    ver = inst.get("ffmpeg_version", "")
    res: dict[str, Any] = {"state": "unknown", "latest": "", "installed": ver, "detail": ""}
    try:
        cands = latest_candidates(channel, package)
    except Exception as e:
        return {**res, "state": "error", "detail": f"{type(e).__name__}: {e}"}
    if not cands:
        return {**res, "state": "error", "detail": "could not look up the newest release (no internet?)"}
    fam = lambda src: "gyan" if str(src).startswith("gyan") else str(src)
    best = next((c for c in cands if fam(c["source"]) == fam(inst.get("source", ""))), cands[0])
    res["latest"] = best["version"]
    if inst.get("asset") and package not in ("auto", inst.get("package", "auto")) and inst.get("package"):
        res["state"] = "update"
        res["detail"] = f"installed package '{inst.get('package')}', you selected '{package}'"
        return res
    if inst.get("channel") == channel and inst.get("asset") and fam(best["source"]) == fam(inst.get("source", "")):
        if channel == "master":
            newer = bool(best["published"]) and best["published"] > str(inst.get("published", ""))
        else:
            newer = _asset_ver(best["version"]) > _asset_ver(str(inst.get("asset", "")))
        res["state"] = "update" if newer else "current"
        res["detail"] = f"installed {inst.get('asset')}, newest {best['version']}"
        return res
    # manually installed / different channel: compare what we can read from `ffmpeg -version`
    if channel == "stable":
        m = re.match(r"(\d+(?:\.\d+)+)", ver)
        newest = ".".join(map(str, max((_asset_ver(c["version"]) for c in cands), default=())))
        if m and newest:
            res["state"] = "update" if _ver_key(newest) > _ver_key(m.group(1)) else "current"
            res["latest"] = newest
            res["detail"] = f"installed {m.group(1)}, newest release {newest}"
            return res
        res["detail"] = f"installed build '{ver}' is not a release number; newest release is {res['latest']}"
        res["state"] = "update" if "git" in ver else "unknown"
        return res
    d_inst, d_new = _date_in(ver), _date_in(best["published"])
    if d_inst and d_new:
        res["state"] = "update" if d_new > d_inst else "current"
        res["detail"] = f"installed build {d_inst}, newest master {d_new}"
    else:
        res["detail"] = "installed build date unknown"
    return res


# ---------------------------------------------------------------------------
# editable command lines
# ---------------------------------------------------------------------------

def split_cmdline(text: str) -> list[str]:
    """Split a command line the way a Windows user writes it (backslashes stay, quotes group)."""
    text = text.replace("\r", " ").replace("\n", " ")
    parts = shlex.split(text, posix=False)
    out = []
    for p in parts:
        if len(p) >= 2 and p[0] == p[-1] and p[0] in "\"'":
            p = p[1:-1]
        out.append(p)
    return out


def join_cmdline(tokens: list[str]) -> str:
    return subprocess.list2cmdline([str(t) for t in tokens])


def expand_tokens(tokens: list[str], singles: dict[str, str], lists: dict[str, list[str]]) -> list[str]:
    """{name} inside a token is replaced by singles[name]; a token that is exactly {name} may expand
    to several (or zero) tokens through lists[name]."""
    out: list[str] = []
    for t in tokens:
        m = re.fullmatch(r"\{(\w+)\}", t)
        if m and m.group(1) in lists:
            out += lists[m.group(1)]
            continue
        for k, v in singles.items():
            t = t.replace("{" + k + "}", str(v))
        out.append(t)
    return out


# ---------------------------------------------------------------------------
# muxers (segment / clip containers)
# ---------------------------------------------------------------------------

MUXER_EXT = {"mpegts": "ts", "matroska": "mkv", "mp4": "mp4", "mov": "mov", "nut": "nut", "flv": "flv",
             "mpeg": "mpg", "avi": "avi", "webm": "webm", "ogg": "ogg", "asf": "asf", "ipod": "m4v",
             "adts": "aac", "mp3": "mp3", "wav": "wav", "mpjpeg": "mjpg", "rawvideo": "yuv", "h264": "h264",
             "hevc": "h265", "avif": "avif", "matroska,webm": "mkv"}
BYTE_CONCAT = ("mpegts", "mpeg")           # segments of these can simply be glued together byte for byte
_mux_cache: dict[tuple[str, float], list[tuple[str, str]]] = {}
_MUX_RE = re.compile(r"^ [D ]E[ ]+(\S+)\s+(.*)$")


def list_muxers(ffmpeg: str) -> list[tuple[str, str, bool]]:
    """[(name, description, hardware=False)] of every muxer of this FFmpeg, sorted by name."""
    try:
        key = (ffmpeg, os.path.getmtime(ffmpeg))
    except OSError:
        key = (ffmpeg, 0.0)
    if key not in _mux_cache and cache_get(ffmpeg, "muxers"):
        _mux_cache[key] = [tuple(x) for x in cache_get(ffmpeg, "muxers")]
    if key not in _mux_cache:
        rows: list[tuple[str, str]] = []
        try:
            r = subprocess.run([ffmpeg, "-hide_banner", "-muxers"], capture_output=True, text=True,
                               encoding="utf-8", errors="replace", timeout=30, **NOWIN)
            for line in r.stdout.splitlines():
                m = _MUX_RE.match(line)
                if m and m.group(1) != "=":
                    rows.append((m.group(1), m.group(2).strip()))
        except Exception as e:
            L.warning(f"could not list muxers: {e}")
        _mux_cache[key] = sorted(rows, key=lambda t: t[0].lower())
        if rows:
            cache_put(ffmpeg, "muxers", _mux_cache[key])
    return [(n, d, False) for n, d in _mux_cache[key]]


def muxer_help(ffmpeg: str, name: str) -> str:
    try:
        r = subprocess.run([ffmpeg, "-hide_banner", "-h", f"muxer={name}"], capture_output=True, text=True,
                           encoding="utf-8", errors="replace", timeout=30, **NOWIN)
        return (r.stdout or r.stderr or "").strip() or "(no information)"
    except Exception as e:
        return f"(could not run ffmpeg: {e})"


_ext_cache: dict[str, str] = {}


def muxer_ext(ffmpeg: str, name: str) -> str:
    """File extension (no dot) FFmpeg uses for this muxer."""
    name = name.strip().lower()
    if name in MUXER_EXT:
        return MUXER_EXT[name]
    if name not in _ext_cache:
        m = re.search(r"Common extensions:\s*([\w,]+)", muxer_help(ffmpeg, name))
        _ext_cache[name] = m.group(1).split(",")[0] if m else re.sub(r"\W", "", name) or "bin"
    return _ext_cache[name]


# ---------------------------------------------------------------------------
# codec / container support test: really encode a tiny file and read it back with ffprobe
# ---------------------------------------------------------------------------

_PROBE_NAME = {"h264_nvenc": "h264", "h264_amf": "h264", "h264_qsv": "h264", "libx264": "h264",
               "libopenh264": "h264", "hevc_nvenc": "hevc", "hevc_amf": "hevc", "hevc_qsv": "hevc",
               "libx265": "hevc", "av1_nvenc": "av1", "av1_amf": "av1", "av1_qsv": "av1", "libsvtav1": "av1",
               "libaom-av1": "av1", "libvpx-vp9": "vp9", "libvpx": "vp8", "mpeg2video": "mpeg2video",
               "libmp3lame": "mp3", "libopus": "opus", "libvorbis": "vorbis", "libfdk_aac": "aac",
               "libtwolame": "mp2", "libshine": "mp3"}


def _run(cmd: list[str], timeout: float) -> tuple[int, str]:
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace",
                           timeout=timeout, **NOWIN)
        return r.returncode, (r.stderr or "") + (r.stdout if r.returncode else "")
    except subprocess.TimeoutExpired:
        return 124, "timed out"
    except OSError as e:
        return 127, str(e)


def _probe_streams(ffprobe: str, path: Path) -> tuple[list[dict], dict, str]:
    rc, out = None, ""
    try:
        r = subprocess.run([ffprobe, "-v", "error", "-count_packets", "-show_entries",
                            "stream=codec_type,codec_name,width,height,sample_rate,channels,nb_read_packets,"
                            "r_frame_rate:format=format_name,duration", "-of", "json", str(path)],
                           capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=40, **NOWIN)
        rc, out = r.returncode, r.stdout
        if rc != 0:
            return [], {}, (r.stderr or "ffprobe failed").strip()
        d = json.loads(out)
        return d.get("streams", []), d.get("format", {}), ""
    except Exception as e:
        return [], {}, f"{type(e).__name__}: {e}"


def test_codec(cfg: dict[str, Any], kind: str, name: str = "", audio_args: list[str] | None = None,
               video_args: list[str] | None = None, segment_fmt: str = "mpegts",
               video_enc: str = "", audio_enc: str = "", clip_container: str = "") -> dict[str, Any]:
    """Encode ~1 s of test signal with the chosen codec / container and check the result with ffprobe.
    kind: video | audio | segment (segment muxer with the selected video + audio codec, joined and remuxed
    into the clip container).  -> {ok, summary, lines[], command, stderr}"""
    ffm, ffp = cfg["ffmpeg_path"], cfg["ffprobe_path"]
    res: dict[str, Any] = {"ok": False, "summary": "", "lines": [], "command": "", "stderr": ""}
    if not cfg.get("_ffmpeg_ok"):
        res["summary"] = "FFmpeg is not available."
        return res
    tmp = Path(tempfile.mkdtemp(prefix="pyir_codectest_"))
    base = [ffm, "-hide_banner", "-loglevel", "error", "-y"]
    vsrc = ["-f", "lavfi", "-i", "testsrc2=size=640x360:rate=30:duration=1.5"]
    asrc = ["-f", "lavfi", "-i", "sine=frequency=440:sample_rate=48000:duration=1.5"]
    try:
        if kind == "video":
            fmt = segment_fmt
            out = tmp / f"t.{muxer_ext(ffm, fmt)}"
            cmd = [*base, *vsrc, "-c:v", name, *(video_args or ["-b:v", "3M"]), "-pix_fmt", "yuv420p",
                   "-an", "-f", fmt, str(out)]
            res["command"] = join_cmdline(cmd)
            rc, err = _run(cmd, 60)
            res["stderr"] = err.strip()[-1200:]
            if rc != 0 or not out.exists() or out.stat().st_size == 0:
                res["summary"] = f"FAILED: '{name}' could not encode a test file into '{fmt}'."
                res["lines"].append(_last_err(err))
                return res
            st, fmtinfo, perr = _probe_streams(ffp, out)
            v = [s for s in st if s.get("codec_type") == "video"]
            if perr or not v or int(v[0].get("nb_read_packets") or 0) < 1:
                res["summary"] = f"FAILED: the test file written by '{name}' is not readable ({perr or 'no video packets'})."
                return res
            res["ok"] = True
            res["summary"] = f"OK: '{name}' encodes and ffprobe reads it back from '{fmt}'."
            res["lines"] = [f"video stream: {v[0].get('codec_name')} {v[0].get('width')}x{v[0].get('height')}, "
                            f"{v[0].get('nb_read_packets')} packets, container {fmtinfo.get('format_name')}",
                            f"expected stream codec: {_PROBE_NAME.get(name, name)}"]
            if v[0].get("codec_name") not in (_PROBE_NAME.get(name, name), name):
                res["lines"].append("note: the stream reports a different codec name than expected")
        elif kind == "audio":
            fmt = segment_fmt
            out = tmp / f"t.{muxer_ext(ffm, fmt)}"
            cmd = [*base, *asrc, "-c:a", name, *(audio_args or ["-b:a", "160k", "-ar", "48000", "-ac", "2"]),
                   "-vn", *(["-strict", "-2"] if name in STRICT_AUDIO else []), "-f", fmt, str(out)]
            res["command"] = join_cmdline(cmd)
            rc, err = _run(cmd, 60)
            res["stderr"] = err.strip()[-1200:]
            if rc != 0 or not out.exists() or out.stat().st_size == 0:
                res["summary"] = f"FAILED: '{name}' cannot be written into '{fmt}'."
                res["lines"].append(_last_err(err))
                if name.startswith("pcm_") and fmt == "mpegts":
                    res["lines"].append("MPEG-TS cannot carry plain PCM; use s302m (needs -strict -2, 48 kHz) - "
                                        "the recorder substitutes it automatically.")
                return res
            st, fmtinfo, perr = _probe_streams(ffp, out)
            a = [s for s in st if s.get("codec_type") == "audio"]
            if perr or not a or int(a[0].get("nb_read_packets") or 0) < 1:
                res["summary"] = f"FAILED: ffprobe cannot read the audio written by '{name}' ({perr or 'no packets'})."
                return res
            res["ok"] = True
            res["summary"] = f"OK: '{name}' works inside '{fmt}'."
            res["lines"] = [f"audio stream: {a[0].get('codec_name')} {a[0].get('sample_rate')} Hz, "
                            f"{a[0].get('channels')} ch, {a[0].get('nb_read_packets')} packets, "
                            f"container {fmtinfo.get('format_name')}"]
        else:                                               # segment
            fmt, ext = segment_fmt, muxer_ext(ffm, segment_fmt)
            sdir = tmp / "seg"
            sdir.mkdir()
            maps = ["-map", "0:v"] + (["-map", "1:a"] if audio_enc else [])
            cmd = [*base, *vsrc, *(asrc if audio_enc else []), "-c:v", video_enc or "libx264",
                   *(video_args or ["-b:v", "3M"]), "-pix_fmt", "yuv420p",
                   "-force_key_frames", "expr:gte(t,n_forced*1)"]
            if audio_enc:
                cmd += ["-c:a", audio_enc, *(audio_args or ["-b:a", "160k", "-ar", "48000", "-ac", "2"])]
            cmd += maps + (["-strict", "-2"] if audio_enc in STRICT_AUDIO else [])
            cmd += ["-output_ts_offset", "0.000", "-f", "segment", "-segment_time", "1", "-segment_format", fmt,
                    str(sdir / f"seg_%03d.{ext}")]
            res["command"] = join_cmdline(cmd)
            rc, err = _run(cmd, 90)
            res["stderr"] = err.strip()[-1200:]
            segs = sorted(sdir.glob(f"seg_*.{ext}"))
            if rc != 0 or not segs:
                res["summary"] = (f"FAILED: segment container '{fmt}' with video '{video_enc}' + audio "
                                  f"'{audio_enc or 'none'}' does not work.")
                res["lines"].append(_last_err(err))
                return res
            st, _fi, perr = _probe_streams(ffp, segs[0])
            kinds = sorted({s.get("codec_type") for s in st})
            res["lines"].append(f"{len(segs)} segment file(s) written; first one holds: "
                                f"{', '.join('{}={}'.format(s.get('codec_type'), s.get('codec_name')) for s in st) or perr}")
            if perr or "video" not in kinds or (audio_enc and "audio" not in kinds):
                res["summary"] = f"FAILED: a segment is missing a stream ({perr or 'found ' + ', '.join(kinds)})."
                return res
            joined = tmp / f"joined.{ext}"
            if fmt in BYTE_CONCAT:
                with open(joined, "wb") as o:
                    for s in segs:
                        o.write(s.read_bytes())
                src = ["-fflags", "+genpts", "-i", str(joined)]
                res["lines"].append("join method: byte-for-byte (the format allows it)")
            else:
                lst = tmp / "list.txt"
                lst.write_text("".join("file '" + str(s).replace("\\", "/").replace("'", "'\\''") + "'\n"
                                       for s in segs), encoding="utf-8")
                src = ["-f", "concat", "-safe", "0", "-i", str(lst)]
                res["lines"].append("join method: concat demuxer")
            cont = clip_container or cfg.get("container", "mp4")
            clip = tmp / f"clip.{cont}"
            cmd2 = [*base, *src, "-c", "copy", *(["-c:a", "pcm_s16le"] if audio_enc == "s302m" else []),
                    "-avoid_negative_ts", "make_zero", str(clip)]
            rc2, err2 = _run(cmd2, 60)
            st2, fi2, perr2 = _probe_streams(ffp, clip) if rc2 == 0 and clip.exists() else ([], {}, _last_err(err2))
            if rc2 != 0 or perr2 or not st2:
                res["summary"] = f"FAILED: segments were written but cannot be saved as a .{cont} clip."
                res["lines"].append(perr2 or _last_err(err2))
                res["stderr"] = (res["stderr"] + "\n" + err2.strip()[-600:]).strip()
                return res
            res["lines"].append(f"clip .{cont}: " + ", ".join('{}={}'.format(s.get('codec_type'), s.get('codec_name')) for s in st2)
                                + f" ({fi2.get('format_name')})")
            res["ok"] = True
            res["summary"] = (f"OK: segments '{fmt}' carry '{video_enc}'"
                              f"{' + ' + audio_enc if audio_enc else ''} and the clip saves as .{cont}.")
        return res
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


STRICT_AUDIO = ("s302m", "opus", "dca", "truehd", "mlp", "vorbis", "ac3_fixed")


_GENERIC_ERR = ("error while filtering", "error opening output", "error opening input", "conversion failed",
                "error initializing", "task finished with error", "error sending frames", "terminating thread",
                "could not write header", "error parsing options", "nothing was written")


def _last_err(text: str) -> str:
    """The most informative error line: the root cause comes before FFmpeg's generic wrap-up lines."""
    lines = [ln.strip() for ln in (text or "").splitlines() if ln.strip()]
    words = ("error", "invalid", "could not", "cannot", "unsupported", "not supported", "only ", "unknown",
             "no such", "failed", "not found", "not ")
    hits = [ln for ln in lines if any(w in ln.lower() for w in words)]
    for ln in hits:
        if not any(g in ln.lower() for g in _GENERIC_ERR):
            return re.sub(r"^\[[^\]]+\]\s*", "", ln)[:300]
    return (hits or lines or ["no output from FFmpeg"])[0][:300]


# ---------------------------------------------------------------------------
# keep a hand-edited command in sync with the GUI (the GUI always wins)
# ---------------------------------------------------------------------------

def patch_tokens(custom: list[str], old_auto: list[str], new_auto: list[str]) -> list[str]:
    """Apply the difference old_auto -> new_auto (what a GUI change did to the automatic command) to the
    user's own command `custom`. Parts the user removed or rewrote beyond recognition are left alone."""
    import difflib
    out = list(custom)
    sm = difflib.SequenceMatcher(None, old_auto, new_auto, autojunk=False)

    def find(seq: list[str], hay: list[str]) -> int:
        n = len(seq)
        for i in range(len(hay) - n + 1):
            if hay[i:i + n] == seq:
                return i
        return -1

    # work from the end so earlier indexes stay valid
    for tag, i1, i2, j1, j2 in reversed(sm.get_opcodes()):
        if tag == "equal":
            continue
        old_seg, new_seg = old_auto[i1:i2], new_auto[j1:j2]
        if tag in ("replace", "delete"):
            ctx = old_auto[max(0, i1 - 1):i1]            # the option name in front of a changed value
            pos = find(ctx + old_seg, out)
            if pos < 0 and ctx:
                pos, ctx = find(old_seg, out), []
            if pos < 0:
                continue
            start = pos + len(ctx)
            out[start:start + len(old_seg)] = new_seg if tag == "replace" else []
        else:                                            # insert
            before = old_auto[max(0, i1 - 2):i1]
            pos = find(before, out) if before else 0
            if pos >= 0:
                at = pos + len(before)
                # never insert behind the output file name
                if at >= len(out) and out:
                    at = len(out) - 1
                out[at:at] = new_seg
    return out


def capture_help(ffmpeg: str, name: str) -> str:
    """`ffmpeg -h ...` text for a capture engine (filter or input device)."""
    topic = "demuxer=gdigrab" if name == "gdigrab" else ("filter=testsrc2" if name == "testpattern" else f"filter={name}")
    try:
        r = subprocess.run([ffmpeg, "-hide_banner", "-h", topic], capture_output=True, text=True,
                           encoding="utf-8", errors="replace", timeout=30, **NOWIN)
        return (r.stdout or r.stderr or "").strip() or "(no information)"
    except Exception as e:
        return f"(could not run ffmpeg: {e})"


def parse_cmdline_to_cfg(cmdline: str, kind: str = "record") -> dict[str, Any]:
    """
    Reverse-parse a hand-edited FFmpeg recording or save command line back into GUI settings keys.
    Distinguishes input options (before the last -i) from output encoder options while detecting any user edits.
    """
    tokens = split_cmdline(cmdline)
    updates: dict[str, Any] = {}
    last_input_idx = -1
    for idx, t in enumerate(tokens):
        if t == "-i":
            last_input_idx = idx
    i = 0
    n = len(tokens)
    ar_candidates: list[tuple[int, int]] = []
    ac_candidates: list[tuple[int, int]] = []
    while i < n:
        tok = tokens[i]
        nxt = tokens[i + 1] if i + 1 < n else ""
        if kind == "record":
            if tok in ("-c:v", "-vcodec") and nxt:
                updates["video_encoder"] = nxt
                i += 2
                continue
            if tok in ("-b:v", "-vb") and nxt:
                if nxt != "0":
                    updates["video_bitrate"] = nxt
                i += 2
                continue
            if tok == "-maxrate" and nxt:
                updates["max_bitrate"] = nxt
                i += 2
                continue
            if tok in ("-cq", "-crf", "-global_quality", "-q:v", "-qp_i") and nxt:
                try:
                    updates["quality"] = int(float(nxt))
                    updates["rate_control"] = "cq"
                except ValueError:
                    pass
                i += 2
                continue
            if tok == "-rc" and nxt:
                rc_low = nxt.lower()
                if "cbr" in rc_low:
                    updates["rate_control"] = "cbr"
                elif "vbr" in rc_low:
                    updates["rate_control"] = "vbr"
                elif rc_low in ("cqp", "cq", "constqp"):
                    updates["rate_control"] = "cq"
                i += 2
                continue
            if tok in ("-preset", "-quality") and nxt:
                updates["preset"] = nxt
                i += 2
                continue
            if tok in ("-tune", "-usage") and nxt:
                updates["tune"] = nxt
                i += 2
                continue
            if tok == "-profile:v" and nxt:
                updates["profile"] = nxt
                i += 2
                continue
            if tok in ("-r", "-framerate") and nxt and i > last_input_idx:
                try:
                    updates["fps"] = int(float(nxt))
                except ValueError:
                    pass
                i += 2
                continue
            if tok in ("-c:a", "-acodec") and nxt:
                updates["audio_codec"] = nxt
                i += 2
                continue
            if tok in ("-b:a", "-ab") and nxt:
                updates["audio_bitrate"] = nxt
                i += 2
                continue
            if tok == "-ar" and nxt and not nxt.startswith("{"):
                try:
                    ar_candidates.append((i, int(nxt)))
                except ValueError:
                    pass
                i += 2
                continue
            if tok == "-ac" and nxt and not nxt.startswith("{"):
                try:
                    ac_candidates.append((i, int(nxt)))
                except ValueError:
                    pass
                i += 2
                continue
            if tok == "-segment_format" and nxt:
                updates["segment_format"] = nxt
                updates["buffer_mode"] = "segments"
                i += 2
                continue
            if tok == "-f" and nxt:
                if nxt == "segment":
                    updates["buffer_mode"] = "segments"
                elif nxt in ("mpegts", "matroska", "nut", "mp4", "mov", "webm", "flv", "avi", "ogg", "mpeg", "asf") and ("pipe:1" in tokens[i:]):
                    updates["buffer_mode"] = "ring"
                    updates["ring_format"] = nxt
                elif nxt == "gdigrab":
                    updates["capture"] = "gdigrab"
                i += 2
                continue
            if tok == "-i" and nxt:
                if nxt.startswith("ddagrab="):
                    updates["capture"] = "ddagrab"
                elif nxt.startswith("gfxcapture="):
                    updates["capture"] = "gfxcapture"
                elif nxt.startswith("testsrc2="):
                    updates["capture"] = "testpattern"
                i += 2
                continue
            if tok == "-vf" and nxt:
                m_sc = re.search(r"scale=(\d+):(\d+)", nxt)
                if m_sc:
                    updates["resolution"] = f"{m_sc.group(1)}x{m_sc.group(2)}"
                i += 2
                continue
        else:
            # save / concatenation command
            if tok in ("-c:v", "-vcodec") and nxt:
                updates["clip_video_codec"] = nxt
                i += 2
                continue
            if tok == "-c" and nxt == "copy":
                updates["clip_video_codec"] = "copy"
                i += 2
                continue
            if tok in ("-c:a", "-acodec") and nxt:
                updates["clip_audio"] = "aac" if nxt == "aac" else "keep"
                i += 2
                continue
            if tok == "-movflags" and "+faststart" in nxt:
                updates["clip_faststart"] = True
                i += 2
                continue
        i += 1

    if kind == "record":
        # Prefer output -ar/-ac (after last -i), or if user edited the input -ar/-ac to a non-48000/2 value, capture that too
        if ar_candidates:
            out_ars = [val for idx, val in ar_candidates if idx > last_input_idx]
            non_def = [val for _idx, val in ar_candidates if val != 48000]
            updates["audio_sample_rate"] = non_def[-1] if non_def else (out_ars[-1] if out_ars else ar_candidates[-1][1])
        if ac_candidates:
            out_acs = [val for idx, val in ac_candidates if idx > last_input_idx]
            non_def = [val for _idx, val in ac_candidates if val != 2]
            updates["audio_channels"] = non_def[-1] if non_def else (out_acs[-1] if out_acs else ac_candidates[-1][1])

    if kind == "save" and tokens:
        last_tok = tokens[-1]
        m_ext = re.search(r"\.(mp4|mkv|mov|webm|avi|ts|nut)$", last_tok, re.I)
        if m_ext:
            updates["container"] = m_ext.group(1).lower()
    return updates


def enforce_and_parse_cmdline(cmdline: str, current_cfg: dict[str, Any], kind: str = "record") -> tuple[str, dict[str, Any], list[str]]:
    """
    Parse manual CLI edits, validate every parameter against the active container and codec compatibility rules,
    reject impossible parameters, and revert those specific parameters in both the command-line string and the
    returned GUI updates dict.
    Returns (sanitized_cmdline, valid_updates_dict, list_of_reversion_notices).
    """
    updates = parse_cmdline_to_cfg(cmdline, kind)
    tokens = split_cmdline(cmdline)
    reversions: list[str] = []
    if kind != "record" or not tokens:
        return cmdline, updates, reversions

    last_input_idx = -1
    for idx, t in enumerate(tokens):
        if t == "-i":
            last_input_idx = idx

    mode = updates.get("buffer_mode", current_cfg.get("buffer_mode", "ring"))
    container = (updates.get("ring_format", current_cfg.get("ring_format", "mpegts"))
                 if mode == "ring"
                 else updates.get("segment_format", current_cfg.get("segment_format", "mpegts")))

    # 1. Validate video encoder against container
    v_enc = updates.get("video_encoder", current_cfg.get("video_encoder", "h264_nvenc"))
    if not container_supports_video(container, v_enc):
        valid_v = fallback_video_codec_for_container(container, current_cfg.get("video_encoder", "h264_nvenc"))
        reversions.append(f"-c:v {v_enc} -> -c:v {valid_v} (not supported in {container})")
        updates["video_encoder"] = valid_v
        v_enc = valid_v
        for idx in range(len(tokens) - 1):
            if tokens[idx] in ("-c:v", "-vcodec"):
                tokens[idx + 1] = valid_v

    # 2. Validate audio codec against container
    a_enc = updates.get("audio_codec", current_cfg.get("audio_codec", "aac"))
    if not container_supports_audio(container, a_enc):
        valid_a = fallback_audio_codec_for_container(container, a_enc)
        reversions.append(f"-c:a {a_enc} -> -c:a {valid_a} ({container} cannot carry {a_enc})")
        updates["audio_codec"] = valid_a
        a_enc = valid_a
        for idx in range(len(tokens) - 1):
            if tokens[idx] in ("-c:a", "-acodec"):
                tokens[idx + 1] = valid_a

    # 3. Validate sample rate (-ar) against audio codec & container
    allowed_rates = allowed_audio_sample_rates(a_enc, container)
    req_rate = updates.get("audio_sample_rate", current_cfg.get("audio_sample_rate", 48000))
    if req_rate not in allowed_rates:
        prev_rate = current_cfg.get("audio_sample_rate", 48000)
        valid_rate = prev_rate if prev_rate in allowed_rates else (48000 if 48000 in allowed_rates else allowed_rates[-1])
        reversions.append(f"-ar {req_rate} -> -ar {valid_rate} ({a_enc} requires { '/'.join(map(str, allowed_rates)) } Hz)")
        updates["audio_sample_rate"] = valid_rate
        for idx in range(len(tokens) - 1):
            if tokens[idx] == "-ar" and not tokens[idx + 1].startswith("{"):
                # Revert any invalid -ar token (and ensure WASAPI s16le input -ar stays 48000)
                if idx < last_input_idx:
                    tokens[idx + 1] = "48000"
                else:
                    tokens[idx + 1] = str(valid_rate)
    else:
        # Even if output -ar is valid, ensure raw WASAPI pipe input -ar before -i pipe:0 was not accidentally corrupted
        for idx in range(len(tokens) - 1):
            if tokens[idx] == "-ar" and idx < last_input_idx and not tokens[idx + 1].startswith("{"):
                if tokens[idx + 1] != "48000" and updates.get("audio_sample_rate") == int(tokens[idx + 1]):
                    tokens[idx + 1] = "48000"
            elif tokens[idx] == "-ar" and idx > last_input_idx and not tokens[idx + 1].startswith("{"):
                tokens[idx + 1] = str(req_rate)

    # 4. Validate channel count (-ac) against audio codec & container
    allowed_chs = allowed_audio_channels(a_enc, container)
    req_ch = updates.get("audio_channels", current_cfg.get("audio_channels", 2))
    if req_ch not in allowed_chs:
        prev_ch = current_cfg.get("audio_channels", 2)
        valid_ch = prev_ch if prev_ch in allowed_chs else (2 if 2 in allowed_chs else allowed_chs[0])
        reversions.append(f"-ac {req_ch} -> -ac {valid_ch} ({a_enc} requires { '/'.join(map(str, allowed_chs)) } ch)")
        updates["audio_channels"] = valid_ch
        for idx in range(len(tokens) - 1):
            if tokens[idx] == "-ac" and not tokens[idx + 1].startswith("{"):
                if idx < last_input_idx:
                    tokens[idx + 1] = "2"
                else:
                    tokens[idx + 1] = str(valid_ch)

    # 5. Strip -b:a if the audio codec is lossless/uncompressed (s302m, pcm_*, flac, alac)
    if not audio_supports_bitrate(a_enc, container):
        cleaned: list[str] = []
        skip_next = False
        for idx, t in enumerate(tokens):
            if skip_next:
                skip_next = False
                continue
            if t in ("-b:a", "-ab") and idx + 1 < len(tokens):
                reversions.append(f"removed {t} {tokens[idx + 1]} (not used by lossless codec {a_enc})")
                skip_next = True
                continue
            cleaned.append(t)
        tokens = cleaned
        updates.pop("audio_bitrate", None)

    sanitized_cmd = join_cmdline(tokens)
    return sanitized_cmd, updates, reversions
