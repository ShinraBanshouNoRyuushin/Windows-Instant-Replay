"""
Resource control: CPU priority and cores, disk-I/O priority, memory trimming, GPU list.
Windows only (every function is a harmless no-op elsewhere). No Qt.
"""

from __future__ import annotations

import os
import shutil
import subprocess
from typing import Any

from pyir_log import hub
from pyir_paths import NOWIN
from pyir_settings import parse_cpu_list

IS_WIN = os.name == "nt"
L = hub.logger("resources")
PRIORITY_CLASS = {"idle": 0x40, "below_normal": 0x4000, "normal": 0x20, "above_normal": 0x8000, "high": 0x80}
_PROCESS_SET_INFORMATION, _PROCESS_QUERY = 0x0200, 0x0400
_PROCESS_SET_QUOTA = 0x0100


def _open(pid: int, access: int):
    import ctypes
    k = ctypes.windll.kernel32
    k.OpenProcess.restype = ctypes.c_void_p
    h = k.OpenProcess(access, False, pid)
    return k, h


def set_priority(pid: int, name: str) -> bool:
    if not IS_WIN or name not in PRIORITY_CLASS:
        return False
    try:
        k, h = _open(pid, _PROCESS_SET_INFORMATION)
        if not h:
            return False
        try:
            return bool(k.SetPriorityClass(ctypes_handle(h), PRIORITY_CLASS[name]))
        finally:
            k.CloseHandle(ctypes_handle(h))
    except Exception:
        return False


def ctypes_handle(h):
    import ctypes
    return ctypes.c_void_p(h)


def set_affinity(pid: int, cores: list[int]) -> bool:
    """cores = [] means all cores."""
    if not IS_WIN:
        return False
    try:
        import ctypes
        k, h = _open(pid, _PROCESS_SET_INFORMATION | _PROCESS_QUERY)
        if not h:
            return False
        try:
            if not cores:
                proc, sysm = ctypes.c_size_t(), ctypes.c_size_t()
                k.GetProcessAffinityMask(ctypes_handle(h), ctypes.byref(proc), ctypes.byref(sysm))
                mask = sysm.value
            else:
                mask = 0
                for c in cores:
                    mask |= 1 << c
            return bool(k.SetProcessAffinityMask(ctypes_handle(h), ctypes.c_size_t(mask)))
        finally:
            k.CloseHandle(ctypes_handle(h))
    except Exception:
        return False


def set_io_priority(pid: int, low: bool) -> bool:
    if not IS_WIN:
        return False
    try:
        import psutil
        p = psutil.Process(pid)
        p.ionice(psutil.IOPRIO_LOW if low else psutil.IOPRIO_NORMAL)
        return True
    except Exception:
        return False


def apply_self(cfg: dict[str, Any]) -> list[str]:
    """Apply the settings that concern this program. Returns notes (what was done / what failed)."""
    notes: list[str] = []
    pid = os.getpid()
    if cfg["proc_priority"] != "normal" or cfg.get("_prio_applied"):
        ok = set_priority(pid, cfg["proc_priority"])
        notes.append(f"program priority {cfg['proc_priority']}: {'ok' if ok else 'not applied'}")
    cores = _cores(cfg["cpu_affinity"])
    if cores or cfg.get("_aff_applied"):
        ok = set_affinity(pid, cores)
        notes.append(f"program cores {cfg['cpu_affinity'] or 'all'}: {'ok' if ok else 'not applied'}")
    if cfg["low_io_priority"] or cfg.get("_io_applied"):
        ok = set_io_priority(pid, bool(cfg["low_io_priority"]))
        notes.append(f"low disk priority {'on' if cfg['low_io_priority'] else 'off'}: {'ok' if ok else 'not applied'}")
    cfg["_prio_applied"] = cfg["proc_priority"] != "normal"
    cfg["_aff_applied"] = bool(cores)
    cfg["_io_applied"] = bool(cfg["low_io_priority"])
    for n in notes:
        L.info("resources: " + n)
    return notes


def apply_ffmpeg(pid: int, cfg: dict[str, Any]) -> None:
    """Called right after FFmpeg was started (and again when the settings change while recording)."""
    try:
        if cfg["ffmpeg_priority"] != "normal":
            ok = set_priority(pid, cfg["ffmpeg_priority"])
            L.info(f"resources: FFmpeg priority {cfg['ffmpeg_priority']}: {'ok' if ok else 'not applied'}")
        cores = _cores(cfg["ffmpeg_affinity"])
        if cores:
            ok = set_affinity(pid, cores)
            L.info(f"resources: FFmpeg cores {cfg['ffmpeg_affinity']}: {'ok' if ok else 'not applied'}")
    except Exception:
        L.exception("could not apply FFmpeg resource settings")


def _cores(text: str) -> list[int]:
    try:
        return parse_cpu_list(text, os.cpu_count() or None)
    except ValueError:
        return []


def trim_working_set() -> bool:
    """Ask Windows to move this program's idle memory to the page file / standby list."""
    if not IS_WIN:
        return False
    try:
        import ctypes
        ctypes.windll.psapi.EmptyWorkingSet(ctypes.windll.kernel32.GetCurrentProcess())
        return True
    except Exception:
        return False


def total_ram_mb() -> int:
    try:
        import psutil
        return int(psutil.virtual_memory().total / 1048576)
    except Exception:
        return 0


def free_ram_mb() -> int:
    try:
        import psutil
        return int(psutil.virtual_memory().available / 1048576)
    except Exception:
        return 0


_gpu_cache: list[str] | None = None


def list_gpus(force: bool = False) -> list[str]:
    """NVIDIA GPUs in the order NVENC counts them (nvidia-smi -L). Empty list when there are none / no tool."""
    global _gpu_cache
    if _gpu_cache is not None and not force:
        return _gpu_cache
    out: list[str] = []
    exe = shutil.which("nvidia-smi")
    if exe:
        try:
            r = subprocess.run([exe, "-L"], capture_output=True, text=True, timeout=15, **NOWIN)
            for line in r.stdout.splitlines():
                if line.startswith("GPU "):
                    out.append(line.split("(UUID")[0].strip())
        except Exception:
            pass
    _gpu_cache = out
    return out
