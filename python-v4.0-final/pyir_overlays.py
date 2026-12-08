"""
Overlay windows for Instant Replay.

Both overlays are created so that they can NEVER take the keyboard focus from a fullscreen game:
  * WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | topmost are set on the native window,
  * WM_MOUSEACTIVATE is answered with MA_NOACTIVATE (clicking never activates the window),
  * they are shown without activation and never call activateWindow().
Because a window that cannot take focus cannot receive keystrokes, the dashboard is driven by global
keys (Esc / arrows / Enter / Space) installed by the main window while it is open over a game.
"""

from __future__ import annotations

import ctypes
from datetime import datetime
from pathlib import Path
from typing import Any

import hashlib
import json
import os
import shutil
import subprocess
import threading
import time
from PySide6.QtCore import (QEasingCurve, QObject, QParallelAnimationGroup, QPoint, QPropertyAnimation,
                            QRunnable, QSize, Qt, QThreadPool, QTimer, QUrl, Signal, Slot)
from PySide6.QtGui import QColor, QFont, QGuiApplication, QIcon, QImage, QPainter, QPixmap
from PySide6.QtWidgets import (QAbstractItemView, QApplication, QComboBox, QFrame, QGraphicsDropShadowEffect,
                               QHBoxLayout, QLabel, QLineEdit, QListView, QListWidget, QListWidgetItem, QMenu,
                               QMessageBox, QPushButton, QSlider, QStackedWidget, QStyle, QVBoxLayout, QWidget)

import pyir_core as core
import pyir_win as win
from pyir_log import hub
from pyir_widgets import C_MUTED, C_OK, kb_to_qt, open_path, shrinkable, show_in_folder

L = hub.logger("overlay")

# --------------------------------------------------------------------------- Universal Player DLL / Binary Discovery
_DLL_DIRS_REGISTERED = False


def _candidate_player_dirs() -> list[Path]:
    """Return all likely folders containing libmpv-2.dll / mpv.exe / libvlc.dll / vlc.exe / MPC."""
    dirs: list[Path] = [core.ESSENTIALS_DIR, core.APP_DIR, core.APP_DIR / "mpv", core.APP_DIR / "vlc"]
    if os.name == "nt":
        for env_k in ("ProgramFiles", "ProgramFiles(x86)", "LOCALAPPDATA", "USERPROFILE", "ChocolateyInstall"):
            base = os.environ.get(env_k, "")
            if not base:
                continue
            bp = Path(base)
            dirs.extend([
                bp / "mpv",
                bp / "mpv.net",
                bp / "VideoLAN" / "VLC",
                bp / "MPC-BE x64",
                bp / "MPC-BE",
                bp / "MPC-HC",
                bp / "Programs" / "mpv",
                bp / "scoop" / "apps" / "mpv" / "current",
                bp / "scoop" / "apps" / "vlc" / "current",
                bp / "lib" / "mpv" / "tools",
            ])
    return [d for d in dirs if d.is_dir()]


def _ensure_player_dll_paths() -> None:
    """Register essentials/ and standard install paths so python-mpv and python-vlc locate their native DLLs."""
    global _DLL_DIRS_REGISTERED
    if _DLL_DIRS_REGISTERED:
        return
    _DLL_DIRS_REGISTERED = True
    cur_path = os.environ.get("PATH", "")
    extra_paths: list[str] = []
    for d in _candidate_player_dirs():
        ds = str(d)
        if ds not in cur_path:
            extra_paths.append(ds)
        if hasattr(os, "add_dll_directory"):
            try:
                os.add_dll_directory(ds)
            except Exception:
                pass
        # If libvlc.dll is inside this folder, set PYTHON_VLC_MODULE_PATH
        if (d / "libvlc.dll").is_file() and "PYTHON_VLC_MODULE_PATH" not in os.environ:
            os.environ["PYTHON_VLC_MODULE_PATH"] = ds
            if (d / "libvlccore.dll").is_file():
                os.environ["PYTHON_VLC_LIB_PATH"] = str(d / "libvlc.dll")
    if extra_paths:
        os.environ["PATH"] = os.pathsep.join(extra_paths) + os.pathsep + cur_path


def _find_player_binary(names: tuple[str, ...]) -> str | None:
    """Locate a local player executable (mpv, vlc, mpc-be64, mpc-hc64, ffplay) in essentials/, PATH, or Program Files."""
    _ensure_player_dll_paths()
    for n in names:
        hit = shutil.which(n)
        if hit and Path(hit).is_file():
            return hit
    for d in _candidate_player_dirs():
        for n in names:
            exe = d / (n + (".exe" if os.name == "nt" and not n.endswith(".exe") else ""))
            if exe.is_file():
                return str(exe)
    return None


def _make_bmp_header(w: int, h: int) -> bytes:
    """Create a 54-byte top-down 24-bit uncompressed BMP header so QImage.fromData decodes BGR24 zero-copy."""
    import struct
    raw_size = w * h * 3
    return struct.pack(
        "<2sIHHIiiiHHIIiiII",
        b"BM",
        54 + raw_size,
        0,
        0,
        54,
        40,
        w,
        -h,  # negative height = top-down scanlines
        1,
        24,
        0,
        raw_size,
        2835,
        2835,
        0,
        0,
    )


def _read_exact(pipe, n: int) -> bytes:
    """Read exactly n bytes from a pipe until n bytes are gathered or EOF is reached."""
    buf = bytearray()
    while len(buf) < n:
        chunk = pipe.read(n - len(buf))
        if not chunk:
            break
        buf.extend(chunk)
    return bytes(buf)


class _FFmpegDirectWidget(QWidget):
    """
    Built-in Universal FFmpeg Pipe Player Widget.
    Decodes ANY codec / container supported by FFmpeg (including MPEG-TS with s302m, raw PCM in MP4/MKV/NUT,
    HEVC, AV1, VP9, ProRes, FFV1) directly via ffmpeg.exe and paints frames inside Qt's QWidget pipeline,
    working reliably even inside translucent (WS_EX_LAYERED) and no-activate (WS_EX_NOACTIVATE) overlays.
    """
    position_changed = Signal(int, int)       # (pos_ms, duration_ms)
    state_changed = Signal(bool)              # playing?
    playback_failed = Signal(str)
    frame_ready = Signal(int, int)            # (pos_ms, duration_ms) delivered to GUI thread

    def __init__(self, parent: QWidget | None = None) -> None:
        super().__init__(parent)
        self.setStyleSheet("background:black;")
        self._frame: QImage | None = None
        self._latest_bmp: bytes | None = None
        self._stop_evt = threading.Event()
        self._pause_evt = threading.Event()
        self._pause_evt.set()  # set = playing, clear = paused
        self._proc_v: subprocess.Popen | None = None
        self._proc_a: subprocess.Popen | None = None
        self._duration_ms = 0
        self._pos_ms = 0
        self._volume = 0.7
        self._path: Path | None = None
        self._cfg: dict[str, Any] = {}
        self._seek_gen = 0
        self._eof = False
        self._pending_seek_ms: int | None = None
        self._seek_timer = QTimer(self)
        self._seek_timer.setSingleShot(True)
        self._seek_timer.setInterval(60)
        self._seek_timer.timeout.connect(self._apply_pending_seek)
        self.frame_ready.connect(self._on_frame_ready, Qt.ConnectionType.QueuedConnection)

    @Slot(int, int)
    def _on_frame_ready(self, pos_ms: int, dur_ms: int) -> None:
        bmp = self._latest_bmp
        if bmp is not None:
            self._latest_bmp = None
            img = QImage.fromData(bmp, "BMP")
            if not img.isNull():
                self._frame = img
                self.update()
        self.position_changed.emit(pos_ms, dur_ms)

    def paintEvent(self, ev) -> None:
        p = QPainter(self)
        p.fillRect(self.rect(), Qt.GlobalColor.black)
        img = self._frame
        if img is not None and not img.isNull():
            scaled = img.scaled(self.size(), Qt.AspectRatioMode.KeepAspectRatio,
                                Qt.TransformationMode.SmoothTransformation)
            x = (self.width() - scaled.width()) // 2
            y = (self.height() - scaled.height()) // 2
            p.drawImage(x, y, scaled)

    def start_media(self, cfg: dict[str, Any], path: Path, start_ms: int = 0, volume: int = 70) -> bool:
        same_path = (self._path == path and self._duration_ms > 0)
        self.stop_media()
        self._cfg = dict(cfg)
        self._path = path
        self._volume = max(0.0, min(1.0, volume / 100.0))
        if not same_path:
            dur_s = core.probe_duration(cfg, path) or 0.0
            self._duration_ms = int(dur_s * 1000)
        self._pos_ms = max(0, min(start_ms, self._duration_ms if self._duration_ms > 0 else start_ms))
        self._eof = False
        self._stop_evt.clear()
        self._pause_evt.set()
        self._seek_gen += 1
        gen = self._seek_gen
        L.info(f"universal player: starting FFmpeg direct playback for {path.name} "
               f"(start={self._pos_ms / 1000.0:.2f}s, duration={self._duration_ms / 1000.0:.2f}s)")
        t = threading.Thread(target=self._decode_loop, args=(self._cfg, path, self._pos_ms / 1000.0, gen),
                             name="ff-universal-player", daemon=True)
        t.start()
        self.state_changed.emit(True)
        return True

    def is_playing(self) -> bool:
        return not self._stop_evt.is_set() and self._pause_evt.is_set() and not self._eof

    def toggle_pause(self) -> None:
        if self._path is not None and (self._eof or self._stop_evt.is_set()):
            restart_ms = 0 if self._pos_ms >= max(1, self._duration_ms - 300) else self._pos_ms
            self.start_media(self._cfg, self._path, start_ms=restart_ms, volume=int(self._volume * 100))
            return
        if self._pause_evt.is_set():
            self._pause_evt.clear()
            self.state_changed.emit(False)
        else:
            self._pause_evt.set()
            self.state_changed.emit(True)

    def set_volume(self, v: int) -> None:
        self._volume = max(0.0, min(1.0, v / 100.0))

    def seek_ms(self, ms: int) -> None:
        if self._path is None:
            return
        self._pending_seek_ms = max(0, int(ms))
        if not self._seek_timer.isActive():
            self._seek_timer.start()

    def _apply_pending_seek(self) -> None:
        if self._pending_seek_ms is None or self._path is None:
            return
        ms = self._pending_seek_ms
        self._pending_seek_ms = None
        self.start_media(self._cfg, self._path, start_ms=ms, volume=int(self._volume * 100))

    def stop_media(self) -> None:
        self._seek_timer.stop()
        self._pending_seek_ms = None
        self._stop_evt.set()
        self._pause_evt.set()
        for attr in ("_proc_v", "_proc_a"):
            p = getattr(self, attr, None)
            setattr(self, attr, None)
            if p is not None and p.poll() is None:
                try:
                    p.kill()
                except Exception:
                    pass

    def _resolve_ffmpeg(self, cfg: dict[str, Any]) -> str:
        ffm = cfg.get("ffmpeg_path") or ""
        if ffm and Path(ffm).is_file():
            return str(ffm)
        cand = core.ESSENTIALS_DIR / ("ffmpeg.exe" if os.name == "nt" else "ffmpeg")
        if cand.is_file():
            return str(cand)
        return shutil.which("ffmpeg") or "ffmpeg"

    def _decode_loop(self, cfg: dict[str, Any], path: Path, start_s: float, gen: int) -> None:
        ffm = self._resolve_ffmpeg(cfg)
        w, h, fps = 960, 540, 30.0
        frame_bytes = w * h * 3
        bmp_hdr = _make_bmp_header(w, h)
        seek_args = ["-ss", f"{start_s:.3f}"] if start_s > 0.05 else []
        cmd_v = [
            ffm, "-hide_banner", "-loglevel", "error",
            "-threads", "4",
            *seek_args, "-i", str(path),
            "-an", "-sn", "-dn",
            "-vf", f"scale={w}:{h}:force_original_aspect_ratio=decrease,pad={w}:{h}:(ow-iw)/2:(oh-ih)/2,fps={fps:g}",
            "-pix_fmt", "bgr24", "-f", "rawvideo", "pipe:1"
        ]
        proc_v: subprocess.Popen | None = None
        try:
            proc_v = subprocess.Popen(cmd_v, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                      stdin=subprocess.DEVNULL, bufsize=frame_bytes * 2, **core.NOWIN)
            if self._stop_evt.is_set() or gen != self._seek_gen:
                proc_v.kill()
                return
            self._proc_v = proc_v
        except Exception as e:
            L.error(f"universal player failed to launch ffmpeg ({ffm}): {e}")
            if gen == self._seek_gen:
                self.playback_failed.emit(str(e))
            return

        t0: float | None = None
        frame_idx = 0
        paused_accum = 0.0
        try:
            while not self._stop_evt.is_set() and gen == self._seek_gen:
                if not self._pause_evt.is_set():
                    t_pause = time.perf_counter()
                    while not self._pause_evt.wait(0.04):
                        if self._stop_evt.is_set() or gen != self._seek_gen:
                            return
                    if t0 is not None:
                        paused_accum += time.perf_counter() - t_pause
                if proc_v.stdout is None:
                    break
                raw = _read_exact(proc_v.stdout, frame_bytes)
                if len(raw) < frame_bytes:
                    break
                if t0 is None:
                    t0 = time.perf_counter()
                    L.info(f"universal player: first video frame decoded for {path.name} ({w}x{h} @ {fps:g} fps)")
                    threading.Thread(target=self._audio_loop, args=(ffm, path, start_s, gen),
                                     name="ff-universal-audio", daemon=True).start()
                self._latest_bmp = bmp_hdr + raw
                cur_s = start_s + frame_idx / fps
                self._pos_ms = int(cur_s * 1000)
                dur_ms = max(self._duration_ms, self._pos_ms, 1000)
                self.frame_ready.emit(self._pos_ms, dur_ms)
                frame_idx += 1
                target_t = t0 + paused_accum + frame_idx / fps
                sleep_s = target_t - time.perf_counter()
                if sleep_s > 0.002:
                    time.sleep(min(0.05, sleep_s))
        except Exception:
            L.exception("universal player decode loop exception")
        finally:
            if frame_idx == 0 and gen == self._seek_gen and not self._stop_evt.is_set():
                err_txt = ""
                try:
                    if proc_v and proc_v.stderr:
                        err_txt = proc_v.stderr.read().decode("utf-8", "replace").strip()[-300:]
                except Exception:
                    pass
                L.error(f"universal player decoded 0 frames for {path.name}: {err_txt}")
                self.playback_failed.emit(err_txt or "0 frames decoded")
            elif gen == self._seek_gen and not self._stop_evt.is_set():
                self._eof = True
                if self._duration_ms > 0:
                    self._pos_ms = self._duration_ms
                    self.frame_ready.emit(self._duration_ms, self._duration_ms)
                self.state_changed.emit(False)
            if proc_v is not None and proc_v.poll() is None:
                try:
                    proc_v.kill()
                except Exception:
                    pass

    def _audio_loop(self, ffm: str, path: Path, start_s: float, gen: int) -> None:
        seek_args = ["-ss", f"{start_s:.3f}"] if start_s > 0.05 else []
        cmd_a = [
            ffm, "-hide_banner", "-loglevel", "error",
            *seek_args, "-i", str(path),
            "-vn", "-sn", "-dn", "-ac", "2", "-ar", "48000", "-f", "s16le", "pipe:1"
        ]
        pa = None
        stream = None
        try:
            if core.pyaudio is None:
                return
            pa = core.pyaudio.PyAudio()
            stream = pa.open(format=core.pyaudio.paInt16, channels=2, rate=48000, output=True, frames_per_buffer=2048)
            proc_a = subprocess.Popen(cmd_a, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                      stdin=subprocess.DEVNULL, bufsize=65536, **core.NOWIN)
            if self._stop_evt.is_set() or gen != self._seek_gen:
                proc_a.kill()
                return
            self._proc_a = proc_a
            import array
            while not self._stop_evt.is_set() and gen == self._seek_gen:
                if not self._pause_evt.is_set():
                    time.sleep(0.04)
                    continue
                if proc_a.stdout is None:
                    break
                chunk = proc_a.stdout.read(4096)
                if not chunk:
                    break
                vol = self._volume
                if vol <= 0.005:
                    chunk = b"\x00" * len(chunk)
                elif abs(vol - 1.0) > 0.02 and len(chunk) % 2 == 0:
                    samples = array.array("h", chunk)
                    for i in range(len(samples)):
                        samples[i] = int(max(-32768, min(32767, samples[i] * vol)))
                    chunk = samples.tobytes()
                stream.write(chunk)
        except Exception as e:
            L.trace(f"universal player audio loop note: {e}")
        finally:
            try:
                if "proc_a" in locals() and proc_a is not None and proc_a.poll() is None:
                    proc_a.kill()
            except Exception:
                pass
            try:
                if stream:
                    stream.stop_stream()
                    stream.close()
                if pa:
                    pa.terminate()
            except Exception:
                pass


class NoActivateMixin:
    """Answer WM_MOUSEACTIVATE with MA_NOACTIVATE so a click cannot pull focus from a game."""
    _no_activate = True

    def nativeEvent(self, eventType, message):          # noqa: N802 (Qt API)
        if win.IS_WIN and self._no_activate:
            try:
                from ctypes import wintypes
                msg = wintypes.MSG.from_address(int(message))
                if msg.message == 0x0021:               # WM_MOUSEACTIVATE
                    return True, 3                      # MA_NOACTIVATE
            except Exception:
                pass
        return super().nativeEvent(eventType, message)


def _screen(index: int):
    screens = QGuiApplication.screens()
    return screens[min(max(0, int(index)), len(screens) - 1)]


# =========================================================================== toast
class ClipToast(NoActivateMixin, QWidget):
    activated = Signal(str)          # click action: dashboard | folder | none

    def __init__(self) -> None:
        super().__init__(None, Qt.WindowType.Tool | Qt.WindowType.FramelessWindowHint
                         | Qt.WindowType.WindowStaysOnTopHint | Qt.WindowType.WindowDoesNotAcceptFocus)
        self.setAttribute(Qt.WidgetAttribute.WA_TranslucentBackground, True)
        self.setAttribute(Qt.WidgetAttribute.WA_ShowWithoutActivating, True)
        self.setCursor(Qt.CursorShape.PointingHandCursor)
        self._action = "dashboard"
        outer = QVBoxLayout(self)
        outer.setContentsMargins(14, 14, 14, 14)
        self.card = QFrame()
        self.card.setObjectName("toastCard")
        shadow = QGraphicsDropShadowEffect(self)
        shadow.setBlurRadius(24)
        shadow.setOffset(0, 4)
        shadow.setColor(QColor(0, 0, 0, 170))
        self.card.setGraphicsEffect(shadow)
        outer.addWidget(self.card)
        row = QHBoxLayout(self.card)
        row.setSpacing(14)
        self.thumb = QLabel()
        self.thumb.setAlignment(Qt.AlignmentFlag.AlignCenter)
        row.addWidget(self.thumb)
        col = QVBoxLayout()
        col.setSpacing(3)
        self.title, self.name = QLabel("● Clip recorded"), QLabel("")
        self.prog, self.meta, self.hint = QLabel(""), QLabel(""), QLabel("")
        for w in (self.title, self.name, self.prog, self.meta, self.hint):
            col.addWidget(w)
        col.addStretch(1)
        row.addLayout(col, 1)
        self._group = QParallelAnimationGroup(self)
        self._fade = QPropertyAnimation(self, b"windowOpacity", self)
        self._slide = QPropertyAnimation(self, b"pos", self)
        self._group.addAnimation(self._fade)
        self._group.addAnimation(self._slide)
        self._group.finished.connect(self._anim_done)
        self._timer = QTimer(self)
        self._timer.setSingleShot(True)
        self._timer.timeout.connect(self._fade_out)
        self._fading_out = False
        self._cfg: dict[str, Any] = {}

    # ---- appearance from the settings ------------------------------------------------------
    def _style(self, cfg: dict[str, Any]) -> None:
        s = cfg["notifier_scale"] / 100.0
        r, accent = int(cfg["notifier_corner_radius"]), cfg.get("notifier_accent", "#fcee0a")
        self.card.setStyleSheet(f"#toastCard{{background:rgba(10,11,16,245);border:2px solid {accent};"
                                f"border-left:5px solid #00f0ff;border-radius:{r}px;}} QLabel{{background:transparent;}}")
        self.card.layout().setContentsMargins(int(12 * s), int(12 * s), int(16 * s), int(12 * s))
        self.thumb.setFixedSize(int(160 * s), int(90 * s))
        self.thumb.setStyleSheet(f"background:#0e1014;border-radius:{max(0, r - 6)}px;")
        self.title.setStyleSheet(f"color:{accent};font-size:{int(15 * s)}px;font-weight:800;")
        self.name.setStyleSheet(f"color:white;font-weight:600;font-size:{int(13 * s)}px;")
        self.prog.setStyleSheet(f"color:#b9c1d6;font-size:{int(12 * s)}px;")
        self.meta.setStyleSheet(f"color:{C_MUTED};font-size:{int(12 * s)}px;")
        self.hint.setStyleSheet(f"color:#6f86b8;font-size:{int(11 * s)}px;")
        self.setFixedWidth(int(480 * s))

    def show_clip(self, cfg: dict[str, Any], pixmap: QPixmap | None, name: str, program: str,
                  meta: str, hint: str) -> None:
        self._cfg, self._action = dict(cfg), cfg["notifier_click_action"]
        self._style(cfg)
        fm = self.name.fontMetrics()
        self.name.setText(fm.elidedText(name, Qt.TextElideMode.ElideMiddle, int(250 * cfg["notifier_scale"] / 100)))
        self.prog.setText(f"▶ {program}" if (program and cfg["notifier_show_process"]) else "")
        self.prog.setVisible(bool(self.prog.text()))
        self.meta.setText(meta)
        self.hint.setText(hint)
        self.meta.setVisible(True)
        self.hint.setVisible(True)
        self.setMinimumWidth(0)
        self.thumb.setVisible(cfg["notifier_thumbnail"])
        if cfg["notifier_thumbnail"]:
            if pixmap and not pixmap.isNull():
                self.thumb.setPixmap(pixmap.scaled(self.thumb.size(), Qt.AspectRatioMode.KeepAspectRatioByExpanding,
                                                   Qt.TransformationMode.SmoothTransformation))
            else:
                self.thumb.setPixmap(QPixmap())
                self.thumb.setText("no preview")
        self._present(cfg, float(cfg["notifier_duration"]))

    def show_status(self, cfg: dict[str, Any], title: str, text: str, color: str, hint: str = "",
                    duration: float = 2.0) -> None:
        """Small text-only pop-up (recording turned on / off). Same look, position and animation as the
        clip pop-up: all pop-ups share the pop-up settings."""
        self._cfg, self._action = dict(cfg), "none"
        self._style(cfg)
        self.title.setText(title)
        self.title.setStyleSheet(f"color:{color};font-size:{int(18 * cfg['notifier_scale'] / 100)}px;font-weight:800;")
        self.name.setText(text)
        self.prog.setVisible(False)
        self.meta.setVisible(False)
        self.hint.setText(hint)
        self.hint.setVisible(bool(hint))
        self.thumb.setVisible(False)
        self.setFixedWidth(int(340 * cfg["notifier_scale"] / 100))
        self._present(cfg, duration)

    def _edge_start(self, cfg: dict[str, Any], target: QPoint) -> QPoint:
        """Where the pop-up sits fully outside the screen, for the roll animation."""
        w, h = self.width(), self.height()
        g = (QGuiApplication.screenAt(target + QPoint(w // 2, h // 2)) or QGuiApplication.primaryScreen()).geometry()
        edge = cfg.get("notifier_roll_edge", "auto")
        if edge == "auto":
            edge = "left" if target.x() + w // 2 < g.center().x() else "right"
        if edge == "left":
            return QPoint(g.left() - w, target.y())
        if edge == "right":
            return QPoint(g.right() + 1, target.y())
        if edge == "top":
            return QPoint(target.x(), g.top() - h)
        return QPoint(target.x(), g.bottom() + 1)

    def _present(self, cfg: dict[str, Any], seconds: float) -> None:
        self.adjustSize()
        target = self._target_pos(cfg)
        self._timer.stop()
        self._group.stop()
        self._fading_out = False
        final = float(cfg["notifier_opacity"])
        anim = cfg["notifier_animation"]
        dur = int(cfg["notifier_fade_in_ms"]) if anim != "none" else 0
        self._roll_start = self._edge_start(cfg, target) if anim == "roll" else None
        self.move(self._roll_start if (anim == "roll" and dur) else target)
        self.setWindowOpacity(final if (dur == 0 or anim == "roll") else 0.0)
        self.show()
        win.set_noactivate(int(self.winId()), True)
        self._fade.setDuration(max(1, dur))
        self._fade.setStartValue(final if anim == "roll" else (0.0 if dur else final))
        self._fade.setEndValue(final)
        self._slide.setDuration(max(1, dur))
        self._slide.setEasingCurve(QEasingCurve.Type.OutCubic)
        if anim == "roll" and dur:
            self._slide.setStartValue(self._roll_start)
        elif anim == "slide" and dur:
            from_top = "top" in cfg["notifier_position"]
            self._slide.setStartValue(target + QPoint(0, -36 if from_top else 36))
        else:
            self._slide.setStartValue(target)
        self._slide.setEndValue(target)
        self._group.start()
        self._timer.start(int(seconds * 1000))

    def _target_pos(self, cfg: dict[str, Any]) -> QPoint:
        w, h = self.width(), self.height()
        pos = cfg["notifier_position"]
        if pos == "custom":
            x, y = int(cfg["notifier_x"]), int(cfg["notifier_y"])
            g = (QGuiApplication.screenAt(QPoint(x, y)) or QGuiApplication.primaryScreen()).geometry()
            x = max(g.left() - w + 40, min(x, g.right() - 40))
            y = max(g.top(), min(y, g.bottom() - 40))
        else:
            g = _screen(cfg["notifier_monitor"]).availableGeometry()
            m = int(cfg["notifier_margin"])
            x = g.left() + m if "left" in pos else g.right() - w - m + 1
            y = g.top() + m if "top" in pos else g.bottom() - h - m + 1
        return QPoint(x, y)

    def _fade_out(self) -> None:
        anim = self._cfg.get("notifier_animation", "fade")
        dur = int(self._cfg.get("notifier_fade_out_ms", 450)) if anim != "none" else 0
        if dur == 0:
            self.hide()
            return
        self._fading_out = True
        self._group.stop()
        self._fade.setDuration(dur)
        self._fade.setStartValue(self.windowOpacity())
        self._fade.setEndValue(0.0)
        self._slide.setDuration(dur)
        self._slide.setStartValue(self.pos())
        end = self.pos()
        if anim == "slide":
            end = self.pos() + QPoint(0, -30 if "top" in self._cfg.get("notifier_position", "") else 30)
        if anim == "roll" and getattr(self, "_roll_start", None) is not None:
            end = self._roll_start
            self._fade.setStartValue(self.windowOpacity())
            self._fade.setEndValue(self.windowOpacity())
            self._slide.setEasingCurve(QEasingCurve.Type.InCubic)
        else:
            self._slide.setEasingCurve(QEasingCurve.Type.OutCubic)
        self._slide.setEndValue(end)
        self._group.start()

    def _anim_done(self) -> None:
        if self._fading_out:
            self.hide()

    def mousePressEvent(self, ev) -> None:
        self._timer.stop()
        self.hide()
        self.activated.emit(self._action)


# =========================================================================== dashboard
class SeekSlider(QSlider):
    """A slider that jumps to the clicked position and keeps seeking while dragged."""
    seek_requested = Signal(int)

    def __init__(self) -> None:
        super().__init__(Qt.Orientation.Horizontal)
        self.dragging = False
        self.setMouseTracking(True)

    def _value_at(self, x: float) -> int:
        w = max(1, self.width())
        return QStyle.sliderValueFromPosition(self.minimum(), self.maximum(), int(max(0, min(x, w))), w)

    def mousePressEvent(self, ev) -> None:
        if ev.button() == Qt.MouseButton.LeftButton:
            self.dragging = True
            v = self._value_at(ev.position().x())
            self.setValue(v)
            self.seek_requested.emit(v)
            ev.accept()
        else:
            super().mousePressEvent(ev)

    def mouseMoveEvent(self, ev) -> None:
        if self.dragging:
            v = self._value_at(ev.position().x())
            self.setValue(v)
            self.seek_requested.emit(v)
            ev.accept()
        else:
            super().mouseMoveEvent(ev)

    def mouseReleaseEvent(self, ev) -> None:
        if self.dragging:
            self.dragging = False
            ev.accept()
        else:
            super().mouseReleaseEvent(ev)


class ThumbSignals(QObject):
    ready = Signal(str, QImage)


class ThumbTask(QRunnable):
    def __init__(self, cfg: dict, path: Path, size: QSize, sigs: ThumbSignals) -> None:
        super().__init__()
        self.cfg, self.path, self.size, self.sigs = cfg, path, size, sigs

    def run(self) -> None:
        try:
            tp = core.make_thumbnail(self.cfg, self.path)
            if tp:
                img = QImage(str(tp))
                if not img.isNull():
                    img = img.scaled(self.size, Qt.AspectRatioMode.KeepAspectRatioByExpanding,
                                     Qt.TransformationMode.SmoothTransformation)
                    self.sigs.ready.emit(str(self.path), img.copy(0, 0, self.size.width(), self.size.height()))
        except Exception:
            L.exception(f"thumbnail task failed for {self.path}")


def fmt_clock(ms: int) -> str:
    s = max(0, ms // 1000)
    return f"{s // 60}:{s % 60:02d}"


THUMB_SIZES = {"small": QSize(240, 135), "medium": QSize(320, 180), "large": QSize(400, 225)}


class Dashboard(NoActivateMixin, QWidget):
    """Full-screen clip browser with an in-app Universal Video Player."""
    opened = Signal(bool)            # safe (never takes focus) mode?
    closed = Signal()
    preview_done = Signal(str, str)  # clip path, compatible preview copy ('' = failed)

    def __init__(self, get_cfg, get_clip_dir) -> None:
        super().__init__(None, Qt.WindowType.Tool | Qt.WindowType.FramelessWindowHint
                         | Qt.WindowType.WindowStaysOnTopHint)
        self.get_cfg, self.get_clip_dir = get_cfg, get_clip_dir
        self.setAttribute(Qt.WidgetAttribute.WA_ShowWithoutActivating, True)
        self.setWindowTitle("Instant Replay - Clips")
        self._bg = QColor("#0b0d11")
        self._items: dict[str, QListWidgetItem] = {}
        self._signature: tuple = ()
        self._sigs = ThumbSignals()
        self._sigs.ready.connect(self._set_thumb)
        self.preview_done.connect(self._on_preview)
        self._attempt = 0
        self._handled = -1
        self._qfile = None
        self._watch = QTimer(self)                          # a player that neither plays nor reports an error
        self._watch.setSingleShot(True)
        self._watch.timeout.connect(lambda: self._on_error("no response", "within 8 s"))
        self._uni_poll = QTimer(self)
        self._uni_poll.setInterval(200)
        self._uni_poll.timeout.connect(self._poll_universal_state)
        self._pool = QThreadPool(self)
        self._pool.setMaxThreadCount(int(get_cfg()["background_threads"]))
        self._tsize = THUMB_SIZES["medium"]
        self._placeholder = self._make_placeholder(self._tsize)
        self._player = self._audio = self._video = None
        self._uni_surface: QWidget | None = None
        self._ff_widget: _FFmpegDirectWidget | None = None
        self._mpv_player = None
        self._vlc_instance = None
        self._vlc_player = None
        self._ext_proc: subprocess.Popen | None = None
        self._mpv_ipc_path: str = ""
        self._active_engine: str = "none"   # "mpv_lib" | "vlc_lib" | "mpv_exe" | "vlc_exe" | "ff_pipe" | "qt"
        self._uni_paused: bool = False
        self._uni_duration_ms: int = 0
        self._uni_pos_ms: int = 0
        self._current: Path | None = None
        self._safe = False
        self._closing = False
        self._cursor_n = 0
        self._anim = QPropertyAnimation(self, b"windowOpacity", self)
        self._anim.finished.connect(self._anim_done)
        self.setStyleSheet("QLabel{background:transparent;color:#d6dae3;} QWidget#dashroot{background:transparent;}")

        root = QVBoxLayout(self)
        root.setContentsMargins(56, 32, 56, 24)
        head = QHBoxLayout()
        title = QLabel("Clips")
        title.setStyleSheet("font-size:28px;font-weight:800;color:white;")
        self.count = QLabel("")
        self.count.setStyleSheet(f"color:{C_MUTED};font-size:14px;")
        self.search = QLineEdit()
        self.search.setPlaceholderText("Search clips or programs…")
        self.search.setClearButtonEnabled(True)
        self.search.setMaximumWidth(260)
        self.search.textChanged.connect(self._apply_filter)
        self.sort = QComboBox()
        shrinkable(self.sort, 8)
        for t in ("Newest first", "Oldest first", "Largest first"):
            self.sort.addItem(t)
        self.sort.currentIndexChanged.connect(lambda _i: self.refresh(force=True))
        b_folder, b_refresh, b_close = QPushButton("Open folder"), QPushButton("Refresh"), QPushButton("✕  Close")
        b_close.setObjectName("danger")
        b_folder.clicked.connect(lambda: open_path(self.get_clip_dir()))
        b_refresh.clicked.connect(lambda: self.refresh(force=True))
        b_close.clicked.connect(self.close_dashboard)
        head.addWidget(title)
        head.addSpacing(12)
        head.addWidget(self.count)
        head.addStretch(1)
        for w in (self.search, self.sort, b_folder, b_refresh, b_close):
            head.addWidget(w)
        root.addLayout(head)
        root.addSpacing(8)

        self.stack = QStackedWidget()
        root.addWidget(self.stack, 1)
        self.grid = QListWidget()
        self.grid.setViewMode(QListView.ViewMode.IconMode)
        self.grid.setResizeMode(QListView.ResizeMode.Adjust)
        self.grid.setMovement(QListView.Movement.Static)
        self.grid.setUniformItemSizes(True)
        self.grid.setSpacing(6)
        self.grid.setWordWrap(True)
        self.grid.setVerticalScrollMode(QAbstractItemView.ScrollMode.ScrollPerPixel)
        self.grid.setHorizontalScrollBarPolicy(Qt.ScrollBarPolicy.ScrollBarAlwaysOff)
        self.grid.setContextMenuPolicy(Qt.ContextMenuPolicy.CustomContextMenu)
        self.grid.customContextMenuRequested.connect(self._menu)
        self.grid.itemClicked.connect(lambda it: self.play(Path(it.data(Qt.ItemDataRole.UserRole))))
        self.grid.setStyleSheet("QListWidget{background:transparent;border:none;outline:none;}"
                                "QListWidget::item{color:#d6dae3;padding:6px;border-radius:10px;}"
                                "QListWidget::item:hover{background:#1c2130;}"
                                "QListWidget::item:selected{background:#26324f;color:white;}")
        self.empty = QLabel("No clips yet.\nPress your save hotkey while recording to create one.")
        self.empty.setAlignment(Qt.AlignmentFlag.AlignCenter)
        self.empty.setStyleSheet(f"color:{C_MUTED};font-size:16px;")
        page0 = QWidget()
        v0 = QVBoxLayout(page0)
        v0.setContentsMargins(0, 0, 0, 0)
        v0.addWidget(self.grid)
        v0.addWidget(self.empty)
        self.stack.addWidget(page0)

        self.page1 = QWidget()
        v1 = QVBoxLayout(self.page1)
        v1.setContentsMargins(0, 0, 0, 0)
        top = QHBoxLayout()
        self.btn_back = QPushButton("←  Back to clips")
        self.play_title = QLabel("")
        self.play_title.setStyleSheet("color:white;font-size:15px;font-weight:600;")
        self.btn_ext = QPushButton("Open in default player")
        self.btn_back.clicked.connect(self.back_to_grid)
        self.btn_ext.clicked.connect(lambda: open_path(self._current) if self._current else None)
        top.addWidget(self.btn_back)
        top.addSpacing(12)
        top.addWidget(self.play_title, 1)
        top.addWidget(self.btn_ext)
        v1.addLayout(top)
        self.video_holder = QVBoxLayout()
        self.video_stack = QStackedWidget()
        self._uni_surface = QWidget()
        self._uni_surface.setStyleSheet("background:black;border:1px solid #00f0ff;")
        self._ff_widget = _FFmpegDirectWidget()
        self._ff_widget.position_changed.connect(self._on_ff_pos)
        self._ff_widget.state_changed.connect(
            lambda playing: self.btn_play.setText("Pause" if playing else "Play")
        )
        self._ff_widget.playback_failed.connect(lambda msg: self._on_error("FFmpegPipeError", msg))
        self.video_stack.addWidget(self._uni_surface)   # index 0: native HWND surface (libmpv/libvlc/mpv.exe/vlc.exe)
        self.video_stack.addWidget(self._ff_widget)     # index 1: built-in universal FFmpeg direct pipe surface
        self.video_holder.addWidget(self.video_stack, 1)
        v1.addLayout(self.video_holder, 1)
        ctl = QHBoxLayout()
        self.btn_play = QPushButton("Pause")
        self.btn_play.clicked.connect(self._toggle_play)
        self.pos = SeekSlider()
        self.pos.seek_requested.connect(self._seek)
        self.time = QLabel("0:00 / 0:00")
        self.vol = QSlider(Qt.Orientation.Horizontal)
        self.vol.setRange(0, 100)
        self.vol.setMaximumWidth(120)
        self.vol.valueChanged.connect(self._volume)
        ctl.addWidget(self.btn_play)
        ctl.addWidget(self.pos, 1)
        ctl.addWidget(self.time)
        ctl.addWidget(QLabel("🔊"))
        ctl.addWidget(self.vol)
        v1.addLayout(ctl)
        self.stack.addWidget(self.page1)
        self.foot = QLabel("")
        self.foot.setStyleSheet(f"color:{C_MUTED};")
        root.addWidget(self.foot)

    # ---- appearance / geometry ---------------------------------------------------------------
    @staticmethod
    def _make_placeholder(size: QSize) -> QIcon:
        pm = QPixmap(size)
        pm.fill(QColor("#161a22"))
        p = QPainter(pm)
        p.setPen(QColor("#3a4156"))
        p.setFont(QFont("Segoe UI", 28))
        p.drawText(pm.rect(), Qt.AlignmentFlag.AlignCenter, "▶")
        p.end()
        return QIcon(pm)

    def paintEvent(self, ev) -> None:
        p = QPainter(self)
        p.fillRect(self.rect(), self._bg)

    def _apply_cfg(self, cfg: dict[str, Any]) -> None:
        self._bg = QColor(cfg["dashboard_bg_color"])
        self._tsize = THUMB_SIZES[cfg["dashboard_thumb_size"]]
        self._placeholder = self._make_placeholder(self._tsize)
        self.grid.setIconSize(self._tsize)
        self.grid.setGridSize(QSize(self._tsize.width() + 26, self._tsize.height() + 66))
        self.vol.setValue(int(cfg["dashboard_volume"]))

    # ---- open / close with fades --------------------------------------------------------------
    def open_dashboard(self) -> None:
        if self.isVisible() and not self._closing:
            return
        cfg = self.get_cfg()
        self._apply_cfg(cfg)
        # over a fullscreen game the window must never take the focus
        self._safe = win.fullscreen_app_running()
        self._no_activate = self._safe
        self.setWindowFlag(Qt.WindowType.WindowDoesNotAcceptFocus, self._safe)
        self.setAttribute(Qt.WidgetAttribute.WA_ShowWithoutActivating, self._safe)
        g = _screen(cfg["dashboard_monitor"]).geometry()
        self.setGeometry(g)
        self.back_to_grid()
        self.sort.blockSignals(True)
        self.sort.setCurrentIndex({"newest": 0, "oldest": 1, "largest": 2}[cfg["dashboard_sort"]])
        self.sort.blockSignals(False)
        self.search.setEnabled(not self._safe)
        self.search.setPlaceholderText("Search (not available over a fullscreen game)" if self._safe
                                       else "Search clips or programs…")
        self.refresh(force=True)
        self._closing = False
        final = float(cfg["dashboard_opacity"])
        dur = int(cfg["dashboard_fade_in_ms"])
        self.setWindowOpacity(0.0 if dur else final)
        self.show()
        if self._safe:
            win.set_noactivate(int(self.winId()), True)
            if cfg["dashboard_capture_keys"]:
                self._cursor_n = win.release_cursor()
        else:
            self.raise_()
            self.activateWindow()
        self.foot.setText(
            "Click a clip to play  •  Right-click for more  •  "
            + ("Keys: ←/→/↑/↓ select or seek, Enter play, Space pause, Esc back / close"
               if self._safe and cfg["dashboard_capture_keys"] else "Esc goes back / closes")
            + f"  •  {kb_to_qt(cfg['dashboard_hotkey'])} toggles the dashboard")
        self._anim.stop()
        self._anim.setDuration(max(1, dur))
        self._anim.setStartValue(0.0 if dur else final)
        self._anim.setEndValue(final)
        self._anim.start()
        L.info(f"dashboard opened (focus-safe mode: {self._safe}; fade-in {dur} ms)")
        self.opened.emit(self._safe and bool(cfg["dashboard_capture_keys"]))

    def toggle(self) -> None:
        if self.isVisible() and not self._closing:
            self.close_dashboard()
        else:
            self.open_dashboard()

    def close_dashboard(self) -> None:
        if not self.isVisible() or self._closing:
            return
        self._stop_player()
        cfg = self.get_cfg()
        dur = int(cfg["dashboard_fade_out_ms"])
        self._closing = True
        if self._cursor_n:
            win.restore_cursor(self._cursor_n)
            self._cursor_n = 0
        self.closed.emit()
        if dur == 0:
            self._finish_close()
            return
        self._anim.stop()
        self._anim.setDuration(dur)
        self._anim.setStartValue(self.windowOpacity())
        self._anim.setEndValue(0.0)
        self._anim.start()

    def _anim_done(self) -> None:
        if self._closing:
            self._finish_close()

    def _finish_close(self) -> None:
        self.hide()
        self._closing = False
        L.info("dashboard closed")

    # ---- keyboard (focus-safe mode: called from global key hooks) ---------------------------------
    def nav(self, key: str) -> None:
        if not self.isVisible():
            return
        if key == "esc":
            if self.stack.currentIndex() == 1:
                self.back_to_grid()
            else:
                self.close_dashboard()
            return
        if self.stack.currentIndex() == 1:
            if key == "space":
                self._toggle_play()
            elif key in ("left", "right"):
                cur_pos = self.pos.value()
                self._seek(cur_pos + (5000 if key == "right" else -5000))
            elif key in ("up", "down"):
                self.vol.setValue(self.vol.value() + (5 if key == "up" else -5))
            return
        n = self.grid.count()
        if not n:
            return
        r = max(0, self.grid.currentRow())
        cols = max(1, self.grid.viewport().width() // max(1, self.grid.gridSize().width()))
        step = {"left": -1, "right": 1, "up": -cols, "down": cols}.get(key, 0)
        if key == "enter":
            it = self.grid.currentItem() or self.grid.item(0)
            self.play(Path(it.data(Qt.ItemDataRole.UserRole)))
        elif step:
            r = min(n - 1, max(0, r + step))
            self.grid.setCurrentRow(r)
            self.grid.scrollToItem(self.grid.item(r))

    def keyPressEvent(self, ev) -> None:
        mapping = {Qt.Key.Key_Escape: "esc", Qt.Key.Key_Left: "left", Qt.Key.Key_Right: "right",
                   Qt.Key.Key_Up: "up", Qt.Key.Key_Down: "down", Qt.Key.Key_Return: "enter",
                   Qt.Key.Key_Enter: "enter", Qt.Key.Key_Space: "space"}
        if ev.key() in mapping and not isinstance(self.focusWidget(), QLineEdit):
            self.nav(mapping[ev.key()])
        elif ev.key() == Qt.Key.Key_Escape:
            self.nav("esc")
        else:
            super().keyPressEvent(ev)

    # ---- clip grid ----------------------------------------------------------------------------------
    def refresh(self, force: bool = False) -> None:
        clips = core.list_clips(Path(self.get_clip_dir()))
        meta = core.clip_meta_load()
        mode = self.sort.currentIndex()
        if mode == 1:
            clips.sort(key=lambda c: c["mtime"])
        elif mode == 2:
            clips.sort(key=lambda c: c["size"], reverse=True)
        sig = tuple((str(c["path"]), c["mtime"], c["size"]) for c in clips) + (mode, self._tsize.width())
        if sig == self._signature and not force:
            return
        self._signature = sig
        self.grid.setUpdatesEnabled(False)
        self.grid.clear()
        self._items.clear()
        for c in clips:
            when = datetime.fromtimestamp(c["mtime"]).strftime("%d %b %Y  %H:%M")
            prog = (meta.get(c["name"], {}) or {}).get("process", "")
            second = "  •  ".join(x for x in (prog, core.human_size(c["size"]), when) if x)
            it = QListWidgetItem(self._placeholder, f"{c['name']}\n{second}")
            it.setData(Qt.ItemDataRole.UserRole, str(c["path"]))
            it.setSizeHint(QSize(self._tsize.width() + 20, self._tsize.height() + 60))
            self.grid.addItem(it)
            self._items[str(c["path"])] = it
        self.grid.setUpdatesEnabled(True)
        if clips:
            self.grid.setCurrentRow(0)
        self.count.setText(f"{len(clips)} clip(s)")
        self.empty.setVisible(not clips)
        self.grid.setVisible(bool(clips))
        cfg = dict(self.get_cfg())
        for c in clips:
            self._pool.start(ThumbTask(cfg, c["path"], self._tsize, self._sigs))
        self._apply_filter(self.search.text())

    @Slot(str, QImage)
    def _set_thumb(self, path: str, img: QImage) -> None:
        it = self._items.get(path)
        if it is not None:
            it.setIcon(QIcon(QPixmap.fromImage(img)))

    def _apply_filter(self, text: str) -> None:
        t = text.strip().lower()
        for i in range(self.grid.count()):
            it = self.grid.item(i)
            it.setHidden(bool(t) and t not in it.text().lower())

    def _menu(self, pos) -> None:
        it = self.grid.itemAt(pos)
        if it is None:
            return
        path = Path(it.data(Qt.ItemDataRole.UserRole))
        m = QMenu(self)
        a_play, a_ext = m.addAction("Play"), m.addAction("Open in default player")
        a_dir, a_copy = m.addAction("Show in folder"), m.addAction("Copy path")
        m.addSeparator()
        a_del = m.addAction("Delete…")
        act = m.exec(self.grid.mapToGlobal(pos))
        if act == a_play:
            self.play(path)
        elif act == a_ext:
            open_path(path)
        elif act == a_dir:
            show_in_folder(path)
        elif act == a_copy:
            QApplication.clipboard().setText(str(path))
        elif act == a_del:
            self._delete(path)

    def _delete(self, path: Path) -> None:
        r = QMessageBox.question(self, "Delete clip", f"Delete this clip permanently?\n\n{path.name}")
        if r != QMessageBox.StandardButton.Yes:
            return
        try:
            tp = core.thumbnail_path(path)
            path.unlink()
            tp.unlink(missing_ok=True)
            L.info(f"clip deleted: {path}")
        except OSError as e:
            L.error(f"could not delete {path}: {e}")
            QMessageBox.warning(self, "Delete failed", str(e))
        self.refresh(force=True)

    # ---- universal player ----------------------------------------------------------------------------
    def _send_mpv_ipc(self, cmd_list: list[Any]) -> Any:
        """Send a JSON IPC command to an embedded mpv.exe instance."""
        if not self._mpv_ipc_path:
            return None
        payload = (json.dumps({"command": cmd_list}) + "\n").encode("utf-8")
        try:
            if os.name == "nt":
                with open(self._mpv_ipc_path, "r+b", buffering=0) as pipe:
                    pipe.write(payload)
                    resp = pipe.readline()
                    if resp:
                        return json.loads(resp.decode("utf-8", "replace")).get("data")
            else:
                import socket as _sock
                with _sock.socket(_sock.AF_UNIX, _sock.SOCK_STREAM) as s:
                    s.settimeout(0.2)
                    s.connect(self._mpv_ipc_path)
                    s.sendall(payload)
                    resp = s.recv(4096)
                    if resp:
                        return json.loads(resp.decode("utf-8", "replace").splitlines()[0]).get("data")
        except Exception:
            return None
        return None

    def _poll_universal_state(self) -> None:
        """Keep SeekSlider, clock label, and Play/Pause button synced for libmpv / libvlc / mpv.exe."""
        if self.stack.currentIndex() != 1:
            return
        try:
            if self._active_engine == "mpv_lib" and self._mpv_player is not None:
                pos_s = float(getattr(self._mpv_player, "time_pos", 0.0) or 0.0)
                dur_s = float(getattr(self._mpv_player, "duration", 0.0) or (self._uni_duration_ms / 1000.0))
                paused = bool(getattr(self._mpv_player, "pause", False))
                dur_ms = max(1, int(dur_s * 1000))
                pos_ms = max(0, min(dur_ms, int(pos_s * 1000)))
                self.pos.setRange(0, dur_ms)
                if not self.pos.dragging:
                    self.pos.setValue(pos_ms)
                self.time.setText(f"{fmt_clock(pos_ms)} / {fmt_clock(dur_ms)}")
                self.btn_play.setText("Play" if paused else "Pause")
            elif self._active_engine == "vlc_lib" and self._vlc_player is not None:
                pos_ms = max(0, int(self._vlc_player.get_time() or 0))
                dur_ms = max(1, int(self._vlc_player.get_length() or self._uni_duration_ms or 1))
                playing = bool(self._vlc_player.is_playing())
                self.pos.setRange(0, dur_ms)
                if not self.pos.dragging:
                    self.pos.setValue(pos_ms)
                self.time.setText(f"{fmt_clock(pos_ms)} / {fmt_clock(dur_ms)}")
                self.btn_play.setText("Pause" if playing else "Play")
            elif self._active_engine == "mpv_exe" and self._ext_proc is not None and self._ext_proc.poll() is None:
                pos_s = self._send_mpv_ipc(["get_property", "time-pos"])
                dur_s = self._send_mpv_ipc(["get_property", "duration"])
                if isinstance(dur_s, (int, float)) and dur_s > 0:
                    self._uni_duration_ms = int(dur_s * 1000)
                if isinstance(pos_s, (int, float)) and pos_s >= 0:
                    self._uni_pos_ms = int(pos_s * 1000)
                elif not self._uni_paused:
                    self._uni_pos_ms = min(self._uni_duration_ms, self._uni_pos_ms + 200)
                self.pos.setRange(0, max(1, self._uni_duration_ms))
                if not self.pos.dragging:
                    self.pos.setValue(self._uni_pos_ms)
                self.time.setText(f"{fmt_clock(self._uni_pos_ms)} / {fmt_clock(self._uni_duration_ms)}")
                self.btn_play.setText("Play" if self._uni_paused else "Pause")
        except Exception:
            pass

    def _try_universal_engine(self, path: Path) -> bool:
        """
        Play any clip using the built-in Universal FFmpeg Direct Pipe Decoder (_FFmpegDirectWidget).
        Because Dashboard uses WS_EX_LAYERED (windowOpacity) and WS_EX_NOACTIVATE, foreign child HWNDs
        (such as vlc.exe --drawable-hwnd) freeze on the first frame under Windows DWM, whereas
        _FFmpegDirectWidget decodes every codec/container supported by FFmpeg and renders directly
        via Qt's QPainter pipeline with full Seek, Play/Pause, and Volume control.
        """
        cfg = self.get_cfg()
        if cfg.get("player_backend", "universal") not in ("universal", "auto"):
            return False
        dur_s = core.probe_duration(cfg, path) or 0.0
        self._uni_duration_ms = int(dur_s * 1000)
        self.pos.setRange(0, max(1, self._uni_duration_ms))
        self.pos.setValue(0)
        self.time.setText(f"0:00 / {fmt_clock(self._uni_duration_ms)}")
        return self._play_via_ffmpeg_pipe(path)

    def _clip_needs_preview_for_qt(self, path: Path) -> bool:
        """
        Return True if the clip uses a container or codec (such as s302m, pcm_s16le in mp4, opus, flac,
        .ts, .nut, .mkv, av1, vp9) that QtMultimedia/WMF cannot decode natively without a fast FFmpeg remux.
        """
        if path.suffix.lower() not in (".mp4", ".mov"):
            return True
        cfg = self.get_cfg()
        try:
            r = subprocess.run(
                [cfg["ffprobe_path"], "-v", "error", "-show_entries", "stream=codec_type,codec_name",
                 "-of", "json", str(path)],
                capture_output=True, text=True, timeout=8, stdin=subprocess.DEVNULL, **core.NOWIN
            )
            if r.returncode == 0:
                streams = json.loads(r.stdout).get("streams", [])
                for st in streams:
                    ct = st.get("codec_type")
                    cn = (st.get("codec_name") or "").lower()
                    if ct == "video" and cn not in ("h264", "hevc"):
                        return True
                    if ct == "audio" and cn not in ("aac", "mp3", "ac3", "eac3"):
                        return True
        except Exception:
            pass
        return False

    def _ensure_player(self) -> bool:
        if self._player is not None:
            return True
        try:
            from PySide6.QtMultimedia import QAudioOutput, QMediaPlayer
            from PySide6.QtMultimediaWidgets import QVideoWidget
        except Exception as e:
            L.warning(f"QtMultimedia is not available ({e}); using built-in FFmpeg universal pipe player")
            return False
        self._video = QVideoWidget()
        self._video.setStyleSheet("background:black;")
        self.video_stack.addWidget(self._video)
        self._audio = QAudioOutput(self)
        self._audio.setVolume(self.vol.value() / 100)
        self._player = QMediaPlayer(self)
        self._player.setAudioOutput(self._audio)
        self._player.setVideoOutput(self._video)
        self._player.positionChanged.connect(self._on_pos)
        self._player.durationChanged.connect(lambda d: self.pos.setRange(0, int(d)))
        self._player.errorOccurred.connect(self._on_error)
        self._player.mediaStatusChanged.connect(self._on_status)
        self._player.playbackStateChanged.connect(
            lambda s: self.btn_play.setText("Pause" if s == QMediaPlayer.PlaybackState.PlayingState else "Play"))
        return True

    def play(self, path: Path) -> None:
        L.info(f"play clip: {path}")
        self._stop_player()
        self._current = path
        self._attempt = 0
        self.play_title.setText(path.name)
        self.stack.setCurrentIndex(1)
        if self._try_universal_engine(path):
            return
        if not self._ensure_player():
            self._play_via_ffmpeg_pipe(path)
            return
        self.video_stack.setCurrentWidget(self._video)
        self._active_engine = "qt"
        # If clip has non-WMF codecs (like pcm_s16le/s302m audio or .ts/.mkv/.nut container), jump straight to fast remux
        if self._clip_needs_preview_for_qt(path):
            L.info(f"clip {path.name} uses non-standard codecs/container for QtMultimedia; preparing fast universal preview")
            self._open_source(path, 2)
        else:
            self._open_source(path, 0)

    def _play_via_ffmpeg_pipe(self, path: Path) -> bool:
        """Play any clip directly inside the Dashboard using the built-in FFmpeg universal decoder."""
        if self._ff_widget is None:
            return False
        L.info(f"universal player: playing {path.name} via built-in FFmpeg direct pipe decoder")
        self._active_engine = "ff_pipe"
        self.video_stack.setCurrentWidget(self._ff_widget)
        self.play_title.setText(path.name)
        return self._ff_widget.start_media(self.get_cfg(), path, 0, self.vol.value())

    @Slot(int, int)
    def _on_ff_pos(self, pos_ms: int, dur_ms: int) -> None:
        self.pos.setRange(0, max(1, dur_ms))
        if not self.pos.dragging:
            self.pos.setValue(pos_ms)
        self.time.setText(f"{fmt_clock(pos_ms)} / {fmt_clock(dur_ms)}")

    def _open_source(self, path: Path, attempt: int, preview: Path | None = None) -> None:
        """attempt 0: let Qt open the file; 1: hand Qt the open file as a stream (bypasses FFmpeg's own file
        handling: odd paths, sharing problems); 2: a compatible preview copy made by our FFmpeg."""
        self._attempt, self._handled = attempt, -1
        self._watch.start(8000)
        if self._player is not None:
            self._player.stop()
        if attempt == 1:
            from PySide6.QtCore import QFile, QIODevice
            f = QFile(str(path))
            if not f.open(QIODevice.OpenModeFlag.ReadOnly):
                L.error(f"stream retry: cannot open {path}: {f.errorString()}")
                self._open_source(path, 2)
                return
            self._qfile = f                                   # must stay alive while playing
            self._player.setSourceDevice(f, QUrl.fromLocalFile(str(path)))
        elif attempt == 2:
            self._watch.stop()
            src = preview or self._preview_path(path)
            self.play_title.setText(f"{path.name}  -  preparing universal preview …")
            threading.Thread(target=self._make_preview, args=(path, src), name="preview-copy", daemon=True).start()
            return
        elif attempt == 3:
            self._player.setSource(QUrl.fromLocalFile(str(preview)))
        else:
            self._qfile = None
            self._player.setSource(QUrl.fromLocalFile(str(path)))
        self._player.play()

    # ---- preview copy: universal H.264/HEVC + AAC MP4 remux/transcode -------------------
    def _preview_path(self, path: Path) -> Path:
        key = f"{path.resolve()}|{path.stat().st_size}|{int(path.stat().st_mtime)}"
        return core.THUMB_DIR / ("preview_" + hashlib.sha1(key.encode("utf-8", "replace")).hexdigest()[:16] + ".mp4")

    def _make_preview(self, src: Path, out: Path) -> None:
        cfg = dict(self.get_cfg())
        try:
            core.THUMB_DIR.mkdir(parents=True, exist_ok=True)
            if out.exists() and out.stat().st_size > 0:
                self.preview_done.emit(str(src), str(out))
                return
            t0 = time.time()
            # First try fast video stream copy + AAC audio
            cmd = [cfg["ffmpeg_path"], "-hide_banner", "-loglevel", "error", "-y", "-i", str(src), "-map", "0:v:0",
                   "-map", "0:a:0?", "-c:v", "copy", "-c:a", "aac", "-b:a", "192k", "-movflags", "+faststart", str(out)]
            r = subprocess.run(cmd, capture_output=True, text=True, stdin=subprocess.DEVNULL, timeout=300, **core.NOWIN)
            if r.returncode != 0 or not out.exists() or out.stat().st_size == 0:
                # Fallback if video codec (e.g. AV1/VP9/FFV1) cannot be stream-copied into MP4 for WMF
                out.unlink(missing_ok=True)
                cmd2 = [cfg["ffmpeg_path"], "-hide_banner", "-loglevel", "error", "-y", "-i", str(src),
                        "-map", "0:v:0", "-map", "0:a:0?", "-c:v", "libx264", "-preset", "ultrafast",
                        "-pix_fmt", "yuv420p", "-c:a", "aac", "-b:a", "192k", "-movflags", "+faststart", str(out)]
                r = subprocess.run(cmd2, capture_output=True, text=True, stdin=subprocess.DEVNULL, timeout=300, **core.NOWIN)
            if r.returncode == 0 and out.exists() and out.stat().st_size > 0:
                L.info(f"preview copy made in {time.time() - t0:.1f}s: {out.name}")
                for old in sorted(core.THUMB_DIR.glob("preview_*.mp4"), key=lambda p: p.stat().st_mtime)[:-4]:
                    old.unlink(missing_ok=True)               # keep only the newest few
                self.preview_done.emit(str(src), str(out))
                return
            L.error(f"preview copy failed (code {r.returncode}): {r.stderr.strip()[-300:]}")
        except Exception:
            L.exception("preview copy crashed")
        out.unlink(missing_ok=True)
        self.preview_done.emit(str(src), "")

    @Slot(str, str)
    def _on_preview(self, src: str, preview: str) -> None:
        if self._current is None or str(self._current) != src or self.stack.currentIndex() != 1:
            return
        if preview:
            self.play_title.setText(f"{Path(src).name}")
            self._open_source(Path(src), 3, Path(preview))
        else:
            # Preview failed -> use built-in FFmpeg direct pipe decoder
            if not self._play_via_ffmpeg_pipe(Path(src)):
                self._give_up()

    def _diagnose(self, path: Path, err, msg: str) -> None:
        """One line per fact in the log, so a failure can be understood from pyir.log alone."""
        cfg = dict(self.get_cfg())
        try:
            from PySide6 import __version__ as pyside_version
        except Exception:
            pyside_version = "?"
        L.error(f"player error ({'url' if self._attempt == 0 else 'stream' if self._attempt == 1 else 'preview'}): "
                f"{err} {msg} | PySide6 {pyside_version} | backend env {os.environ.get('QT_MEDIA_BACKEND', 'auto')}")
        if self._attempt != 0:
            return
        try:
            st = path.stat()
            r = subprocess.run([cfg["ffprobe_path"], "-v", "error", "-show_entries",
                                "format=format_name,duration:stream=codec_type,codec_name,profile,width,height,"
                                "sample_rate,channels,codec_tag_string", "-of", "compact=p=0", str(path)],
                               capture_output=True, text=True, timeout=30, stdin=subprocess.DEVNULL, **core.NOWIN)
            L.error(f"clip facts: {st.st_size} bytes, path length {len(str(path))} | "
                    + " ; ".join(r.stdout.split()) + (f" | ffprobe: {r.stderr.strip()[:200]}" if r.returncode else ""))
        except Exception as e:
            L.error(f"clip facts unavailable: {e}")

    def _on_status(self, status) -> None:
        from PySide6.QtMultimedia import QMediaPlayer
        S = QMediaPlayer.MediaStatus
        if status in (S.LoadedMedia, S.BufferedMedia, S.BufferingMedia, S.StalledMedia, S.EndOfMedia):
            self._watch.stop()
        elif status == S.InvalidMedia:
            self._on_error("InvalidMedia", "")

    def _on_error(self, err, msg: str = "") -> None:
        path = self._current
        if path is None or self.stack.currentIndex() != 1 or self._handled == self._attempt:
            return
        self._handled = self._attempt
        self._watch.stop()
        threading.Thread(target=self._diagnose, args=(path, err, msg), daemon=True).start() if self._attempt == 0 \
            else L.error(f"player error again (attempt {self._attempt}): {err} {msg}")
        if self._attempt in (0, 1):
            QTimer.singleShot(0, lambda: self._open_source(path, self._attempt + 1))
        elif self._active_engine != "ff_pipe":
            # Before giving up, play directly inside Dashboard via built-in FFmpeg pipe player
            if not self._play_via_ffmpeg_pipe(path):
                self._give_up()
        else:
            self._give_up()

    def _give_up(self) -> None:
        path = self._current
        self._watch.stop()
        self._stop_player()
        if path is None:
            return
        if self.get_cfg()["dashboard_external_fallback"]:
            L.warning("clip cannot be played inside the dashboard even after retries; opening it in the default player")
            self.back_to_grid()
            open_path(path)
        else:
            self.play_title.setText(f"{path.name}  -  cannot be played here (see the log)")

    def _on_pos(self, ms: int) -> None:
        if not self.pos.dragging:
            self.pos.setValue(int(ms))
        if self._player is not None:
            self.time.setText(f"{fmt_clock(ms)} / {fmt_clock(self._player.duration())}")

    def _seek(self, ms: int) -> None:
        ms = max(0, int(ms))
        if self._active_engine == "mpv_lib" and self._mpv_player is not None:
            try:
                self._mpv_player.seek(ms / 1000.0, reference="absolute")
                self.pos.setValue(ms)
            except Exception:
                pass
            return
        if self._active_engine == "vlc_lib" and self._vlc_player is not None:
            try:
                self._vlc_player.set_time(ms)
                self.pos.setValue(ms)
            except Exception:
                pass
            return
        if self._active_engine == "mpv_exe":
            self._send_mpv_ipc(["seek", ms / 1000.0, "absolute"])
            self._uni_pos_ms = ms
            self.pos.setValue(ms)
            return
        if self._active_engine == "ff_pipe" and self._ff_widget is not None:
            self._ff_widget.seek_ms(ms)
            self.pos.setValue(ms)
            return
        if self._player is None:
            return
        ms = max(0, min(ms, int(self._player.duration() or ms)))
        self._player.setPosition(ms)
        self.pos.setValue(ms)

    def _toggle_play(self) -> None:
        if self._active_engine == "mpv_lib" and self._mpv_player is not None:
            try:
                self._mpv_player.pause = not bool(self._mpv_player.pause)
                self.btn_play.setText("Play" if self._mpv_player.pause else "Pause")
            except Exception:
                pass
            return
        if self._active_engine == "vlc_lib" and self._vlc_player is not None:
            try:
                self._vlc_player.pause()
            except Exception:
                pass
            return
        if self._active_engine == "mpv_exe":
            self._uni_paused = not self._uni_paused
            self._send_mpv_ipc(["set_property", "pause", self._uni_paused])
            self.btn_play.setText("Play" if self._uni_paused else "Pause")
            return
        if self._active_engine == "ff_pipe" and self._ff_widget is not None:
            self._ff_widget.toggle_pause()
            return
        if self._player is None:
            return
        from PySide6.QtMultimedia import QMediaPlayer
        if self._player.playbackState() == QMediaPlayer.PlaybackState.PlayingState:
            self._player.pause()
        else:
            self._player.play()

    def _volume(self, v: int) -> None:
        v = max(0, min(100, int(v)))
        if self._mpv_player is not None:
            try:
                self._mpv_player.volume = v
            except Exception:
                pass
        if self._vlc_player is not None:
            try:
                self._vlc_player.audio_set_volume(v)
            except Exception:
                pass
        if self._active_engine == "mpv_exe":
            self._send_mpv_ipc(["set_property", "volume", v])
        if self._ff_widget is not None:
            self._ff_widget.set_volume(v)
        if self._audio is not None:
            self._audio.setVolume(v / 100)

    def _stop_player(self) -> None:
        self._uni_poll.stop()
        if self._mpv_player is not None:
            try:
                self._mpv_player.command("stop")
            except Exception:
                pass
        if self._vlc_player is not None:
            try:
                self._vlc_player.stop()
            except Exception:
                pass
        if self._ext_proc is not None and self._ext_proc.poll() is None:
            try:
                self._ext_proc.terminate()
                self._ext_proc.wait(timeout=1.5)
            except Exception:
                try:
                    self._ext_proc.kill()
                except Exception:
                    pass
            self._ext_proc = None
        if self._ff_widget is not None:
            self._ff_widget.stop_media()
        if self._player is not None:
            self._player.stop()
            self._player.setSource(QUrl())
        self._active_engine = "none"

    def back_to_grid(self) -> None:
        self._watch.stop()
        self._stop_player()
        self.stack.setCurrentIndex(0)
