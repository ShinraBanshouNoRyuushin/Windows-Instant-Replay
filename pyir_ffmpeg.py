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


def latest_candidates(channel: str = "stable") -> list[dict[str, Any]]:
    """Every place the NEWEST FFmpeg for this channel can be downloaded, resolved live:
    BtbN (GitHub release assets, fast CDN) and gyan.dev (release builds only; its git builds are 7z)."""
    out: list[dict[str, Any]] = []
    errors: list[str] = []
    # ---- BtbN: rolling "latest" release lists master and the newest release branch ------------------
    try:
        data = json.loads(_get(GH_API_BTBN))
        best, best_key = None, ()
        for a in data.get("assets", []):
            n = a.get("name", "")
            if not n.endswith(".zip") or "win64-gpl" not in n or "shared" in n:
                continue
            if channel == "master":
                if n == "ffmpeg-master-latest-win64-gpl.zip":
                    best = a
                    break
            else:
                m = re.fullmatch(r"ffmpeg-n(\d+(?:\.\d+)+)-latest-win64-gpl-(\d+(?:\.\d+)+)\.zip", n)
                if m and _ver_key(m.group(1)) > best_key:
                    best, best_key = a, _ver_key(m.group(1))
        if best:
            dg = str(best.get("digest") or "")
            out.append({"name": f"BtbN {channel} ({best['name']})", "source": "btbn", "channel": channel,
                        "url": best["browser_download_url"], "size": int(best.get("size") or 0),
                        "sha256": dg.split(":", 1)[1] if dg.startswith("sha256:") else "",
                        "sha_url": "", "published": best.get("updated_at", ""),
                        "version": best["name"]})
        else:
            errors.append("BtbN: no matching asset in the latest release")
    except Exception as e:
        errors.append(f"BtbN API: {type(e).__name__}: {e}")
        if channel == "master":                        # fixed URL still works when the API is blocked
            out.append({"name": "BtbN master (direct link)", "source": "btbn", "channel": channel,
                        "url": BTBN_MASTER_URL, "size": 0, "sha256": "", "sha_url": "", "published": "",
                        "version": "ffmpeg-master-latest-win64-gpl.zip"})
    # ---- gyan.dev: newest RELEASE (zip). master is only offered as 7z there, which is not used ----------
    if channel == "stable":
        try:
            ver = _get(f"{GYAN_BASE}/release-version").decode().strip().splitlines()[0].strip()
            if re.fullmatch(r"\d+(\.\d+)+", ver):
                out.append({"name": f"gyan.dev release {ver} (GitHub mirror, full)", "source": "gyan-gh",
                            "channel": channel, "url": f"{GYAN_GH}/{ver}/ffmpeg-{ver}-full_build.zip",
                            "size": 0, "sha256": "", "sha_url": "", "published": "", "version": ver})
                out.append({"name": f"gyan.dev release {ver} (essentials)", "source": "gyan",
                            "channel": channel, "url": f"{GYAN_BASE}/ffmpeg-release-essentials.zip",
                            "size": 0, "sha256": "", "sha_url": f"{GYAN_BASE}/ffmpeg-release-essentials.zip.sha256",
                            "published": "", "version": ver})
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


def scan_sources(channel: str = "stable", progress: Progress | None = None) -> list[dict[str, Any]]:
    """Resolve the newest build for the channel, test every download location and sort them fastest first."""
    if progress:
        progress("Looking up the newest FFmpeg release…", None)
    cands = latest_candidates(channel)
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
             target: Path = ESSENTIALS_DIR, channel: str = "stable") -> Path:
    """Look up the newest build, pick the fastest reachable source, download it over several connections,
    verify it, unpack ffmpeg + ffprobe and remember what was installed."""
    cancel = cancel or threading.Event()
    scanned = scan_sources(channel, progress)
    candidates = [s for s in scanned if s["reachable"]]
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
            if s["ranged"] and s["size"] > 2 * BLOCK:
                try:
                    _fetch_parallel(s["url"], zpath, s["size"], cancel, progress)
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
                    "source": s["source"], "channel": channel, "asset": s["version"], "published": s["published"],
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


def check_update(ffmpeg: str, channel: str = "stable") -> dict[str, Any]:
    """{'state': current|update|unknown|error, 'latest': str, 'installed': str, 'detail': str}"""
    inst = installed_info(ffmpeg)
    ver = inst.get("ffmpeg_version", "")
    res: dict[str, Any] = {"state": "unknown", "latest": "", "installed": ver, "detail": ""}
    try:
        cands = latest_candidates(channel)
    except Exception as e:
        return {**res, "state": "error", "detail": f"{type(e).__name__}: {e}"}
    if not cands:
        return {**res, "state": "error", "detail": "could not look up the newest release (no internet?)"}
    fam = lambda src: "gyan" if str(src).startswith("gyan") else str(src)
    best = next((c for c in cands if fam(c["source"]) == fam(inst.get("source", ""))), cands[0])
    res["latest"] = best["version"]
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
