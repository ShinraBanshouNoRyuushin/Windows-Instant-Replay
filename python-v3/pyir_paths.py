"""Shared locations. Everything lives in the tool directory (or $PYIR_HOME for testing)."""
from __future__ import annotations

import os
from pathlib import Path
from typing import Any

APP_DIR = Path(os.environ.get("PYIR_HOME") or Path(__file__).resolve().parent)
ESSENTIALS_DIR = APP_DIR / "essentials"        # ffmpeg / ffprobe are looked for here first
CONFIG_PATH = APP_DIR / "pyir_config.json"
LOG_PATH = APP_DIR / "pyir.log"
THUMB_DIR = APP_DIR / "thumbnails"
FFMPEG_LOG_DIR = APP_DIR / "ffmpeg_logs"       # FFmpeg's own -report files
CLIP_META_PATH = APP_DIR / "clips_meta.json"   # which program was in focus for each clip

# Never pop up a console window when a child process is started from the GUI (Windows)
NOWIN: dict[str, Any] = {"creationflags": 0x08000000} if os.name == "nt" else {}
