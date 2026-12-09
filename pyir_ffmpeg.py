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
from pathlib import Path
from typing import Any, Callable

from pyir_log import hub
from pyir_paths import ESSENTIALS_DIR, NOWIN

L = hub.logger("ffmpeg")
EXE = ".exe" if os.name == "nt" else ""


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
    try:
        r = subprocess.run([ffmpeg, "-version"], capture_output=True, text=True, timeout=15, **NOWIN)
        first = (r.stdout or "").splitlines()[0] if r.stdout else ""
        m = re.search(r"version\s+(\S+)", first)
        return m.group(1) if m else first
    except Exception:
        return ""


_filter_cache: dict[str, str] = {}


def has_filter(ffmpeg: str, name: str) -> bool:
    try:
        if ffmpeg not in _filter_cache:
            r = subprocess.run([ffmpeg, "-hide_banner", "-filters"], capture_output=True, text=True,
                               encoding="utf-8", errors="replace", timeout=30, **NOWIN)
            _filter_cache[ffmpeg] = r.stdout
        return re.search(rf"\s{re.escape(name)}\s", _filter_cache[ffmpeg]) is not None
    except Exception:
        return False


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
    return res


def encoder_help(ffmpeg: str, name: str) -> str:
    try:
        r = subprocess.run([ffmpeg, "-hide_banner", "-h", f"encoder={name}"], capture_output=True,
                           text=True, encoding="utf-8", errors="replace", timeout=30, **NOWIN)
        return (r.stdout or r.stderr or "").strip() or "(no information)"
    except Exception as e:
        return f"(could not run ffmpeg: {e})"


# Which encoders produce streams that the rolling MPEG-TS buffer can carry.
_TS_VIDEO = ("h264", "libx264", "libopenh264", "hevc", "libx265", "mpeg2", "mpeg1", "mpeg4",
             "libxvid", "vc1", "h263", "dirac", "libschroedinger", "libaom", "libsvtav1", "av1_")
_TS_AUDIO = ("aac", "libfdk_aac", "mp2", "mp3", "libmp3lame", "libtwolame", "ac3", "eac3", "opus",
             "libopus", "dts", "pcm_s16le", "pcm_s24le", "pcm_bluray", "libshine", "mp3_mf", "aac_mf")


def ts_compatible(name: str, kind: str) -> bool:
    n = name.lower()
    return any(n == p or n.startswith(p) for p in (_TS_VIDEO if kind == "video" else _TS_AUDIO))


# ---------------------------------------------------------------------------
# download
# ---------------------------------------------------------------------------

SOURCES: list[dict[str, str]] = [
    {"name": "gyan.dev  release essentials (stable, ~30 MB)",
     "url": "https://www.gyan.dev/ffmpeg/builds/ffmpeg-release-essentials.zip",
     "sha": "https://www.gyan.dev/ffmpeg/builds/ffmpeg-release-essentials.zip.sha256"},
    {"name": "BtbN  latest stable branch (GPL, static)",
     "url": "https://github.com/BtbN/FFmpeg-Builds/releases/download/latest/ffmpeg-n9.0-latest-win64-gpl-9.0.zip",
     "sha": ""},
    {"name": "BtbN  latest master (GPL, static)",
     "url": "https://github.com/BtbN/FFmpeg-Builds/releases/download/latest/ffmpeg-master-latest-win64-gpl.zip",
     "sha": ""},
]
_UA = {"User-Agent": "InstantReplay/3.0 (+ffmpeg-setup)"}

Progress = Callable[[str, float | None], None]      # (message, fraction 0..1 or None)


def _head(url: str, timeout: float = 12.0) -> tuple[bool, int, str]:
    """(reachable, size, note). Falls back to a ranged GET when HEAD is refused."""
    for method, extra in (("HEAD", {}), ("GET", {"Range": "bytes=0-0"})):
        try:
            req = urllib.request.Request(url, method=method, headers={**_UA, **extra})
            with urllib.request.urlopen(req, timeout=timeout) as r:
                size = int(r.headers.get("Content-Range", "/0").split("/")[-1] or 0) \
                    or int(r.headers.get("Content-Length") or 0)
                return True, size, f"HTTP {r.status}"
        except Exception as e:
            note = f"{type(e).__name__}: {e}"
    return False, 0, note


def scan_sources(progress: Progress | None = None) -> list[dict[str, Any]]:
    """Check every download source; returns them annotated with reachable/size/latency."""
    out = []
    for i, s in enumerate(SOURCES):
        t0 = time.time()
        if progress:
            progress(f"Checking source {i + 1}/{len(SOURCES)}: {s['name']} …", None)
        ok, size, note = _head(s["url"])
        item = {**s, "reachable": ok, "size": size, "note": note, "latency": time.time() - t0}
        out.append(item)
        msg = (f"  reachable, {size / 1e6:.0f} MB, {item['latency']:.1f} s" if ok else f"  not reachable ({note})")
        L.info(f"download source scan: {s['name']} -> {msg.strip()}")
        if progress:
            progress(msg, None)
    return out


def _fetch(url: str, dest: Path, cancel: threading.Event, progress: Progress | None,
           total_hint: int = 0) -> None:
    req = urllib.request.Request(url, headers=_UA)
    with urllib.request.urlopen(req, timeout=30) as r, open(dest, "wb") as f:
        total = int(r.headers.get("Content-Length") or 0) or total_hint
        done, t0, last = 0, time.time(), 0.0
        while True:
            if cancel.is_set():
                raise InterruptedError("download cancelled")
            chunk = r.read(256 * 1024)
            if not chunk:
                break
            f.write(chunk)
            done += len(chunk)
            now = time.time()
            if progress and now - last > 0.2:
                last = now
                speed = done / max(now - t0, 0.01) / 1e6
                frac = (done / total) if total else None
                progress(f"Downloading… {done / 1e6:.0f}"
                         f"{f' / {total / 1e6:.0f}' if total else ''} MB  ({speed:.1f} MB/s)", frac)


def download(progress: Progress | None = None, cancel: threading.Event | None = None,
             target: Path = ESSENTIALS_DIR) -> Path:
    """Scan the sources, download the first reachable one, verify it, unpack ffmpeg + ffprobe."""
    cancel = cancel or threading.Event()
    scanned = scan_sources(progress)
    candidates = [s for s in scanned if s["reachable"]]
    if not candidates:
        raise RuntimeError("none of the download sources is reachable - check your internet "
                           "connection or choose an FFmpeg folder / PATH instead")
    target.mkdir(parents=True, exist_ok=True)
    last_err = ""
    for s in candidates:
        tmp = Path(tempfile.mkdtemp(prefix="pyir_ffmpeg_"))
        try:
            zpath = tmp / "ffmpeg.zip"
            if progress:
                progress(f"Selected: {s['name']}", 0.0)
            L.info(f"downloading FFmpeg from {s['url']}")
            _fetch(s["url"], zpath, cancel, progress, s["size"])
            if progress:
                progress("Verifying the download…", None)
            if s["sha"]:
                try:
                    req = urllib.request.Request(s["sha"], headers=_UA)
                    with urllib.request.urlopen(req, timeout=20) as r:
                        want = r.read().decode().split()[0].strip().lower()
                    h = hashlib.sha256()
                    with open(zpath, "rb") as f:
                        for blk in iter(lambda: f.read(1 << 20), b""):
                            h.update(blk)
                    if h.hexdigest().lower() != want:
                        raise RuntimeError("SHA-256 checksum mismatch")
                    L.info("FFmpeg download: SHA-256 checksum verified")
                except RuntimeError:
                    raise
                except Exception as e:
                    L.warning(f"could not fetch the checksum ({e}); relying on the archive test only")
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
                            shutil.copyfileobj(src, dst)
                        os.replace(out, target / n)
                        try:
                            os.chmod(target / n, 0o755)      # no-op on Windows, needed elsewhere
                        except OSError:
                            pass
            v = version(str(target / f"ffmpeg{EXE}"))
            if not v:
                raise RuntimeError("the unpacked ffmpeg does not run")
            L.info(f"FFmpeg {v} installed into {target}")
            if progress:
                progress(f"Done: FFmpeg {v} installed in {target}", 1.0)
            return target
        except InterruptedError:
            raise
        except Exception as e:
            last_err = f"{s['name']}: {e}"
            L.warning(f"FFmpeg download failed from {s['name']}: {e}")
            if progress:
                progress(f"Failed ({e}) - trying the next source…", None)
        finally:
            shutil.rmtree(tmp, ignore_errors=True)
    raise RuntimeError(f"all download sources failed (last error: {last_err})")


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
