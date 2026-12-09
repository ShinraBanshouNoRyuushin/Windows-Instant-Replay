"""Shared locations. Everything lives in the tool directory (or $PYIR_HOME for testing)."""
from __future__ import annotations

import os
import sys
from pathlib import Path
from typing import Any

FROZEN = bool(getattr(sys, "frozen", False)) or "__compiled__" in globals()   # PyInstaller / Nuitka executable


def _exe_dir() -> Path:
    """Folder of the program the user started (for a one-file exe that is NOT the temporary unpack folder)."""
    a = Path(sys.argv[0]) if sys.argv and sys.argv[0] else None
    if a is not None and a.exists():
        return a.resolve().parent
    return Path(sys.executable).resolve().parent


# Data (config, log, essentials, clips) lives next to the .exe when frozen, next to the scripts otherwise.
APP_DIR = Path(os.environ.get("PYIR_HOME") or (_exe_dir() if FROZEN else Path(__file__).resolve().parent))
# Read-only resources shipped with the program (icon files); inside a one-file exe this is the temp unpack dir.
RES_DIR = Path(getattr(sys, "_MEIPASS", None) or Path(__file__).resolve().parent)
ESSENTIALS_DIR = APP_DIR / "essentials"        # ffmpeg / ffprobe are looked for here first
CONFIG_PATH = APP_DIR / "pyir_config.json"
LOG_PATH = APP_DIR / "pyir.log"
THUMB_DIR = APP_DIR / "thumbnails"
FFMPEG_LOG_DIR = APP_DIR / "ffmpeg_logs"       # FFmpeg's own -report files
CLIP_META_PATH = APP_DIR / "clips_meta.json"   # which program was in focus for each clip

# Never pop up a console window when a child process is started from the GUI (Windows)
NOWIN: dict[str, Any] = {"creationflags": 0x08000000} if os.name == "nt" else {}
