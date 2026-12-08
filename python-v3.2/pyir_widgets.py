"""
Reusable widgets for the Instant Replay GUI.

  ReflowWidget / ResponsiveScroll   group boxes re-flow into 1-3 columns; only a VERTICAL scrollbar
  SettingsForm                      editors generated from the settings schema
  CodecCombo                        editable codec box with a "?" button
  CommandEditor                     read-only command preview that can be switched to editable
  HelpPanel                         nested (in-window) codec / parameter reference, no window buttons
  FFmpegSetupDialog / DownloadDialog  "FFmpeg not found" flow
"""

from __future__ import annotations

import html
import os
import subprocess
import threading
from pathlib import Path
from typing import Any

from PySide6.QtCore import QEvent, QObject, QPoint, QRect, QSize, Qt, QTimer, QUrl, Signal, Slot
from PySide6.QtGui import QColor, QDesktopServices, QFontDatabase, QGuiApplication, QIcon, QKeySequence, QPainter, QPixmap
from PySide6.QtWidgets import (QAbstractItemView, QApplication, QCheckBox, QColorDialog, QComboBox, QCompleter,
                               QDialog, QDoubleSpinBox, QFileDialog, QFormLayout, QFrame, QGroupBox,
                               QHBoxLayout, QKeySequenceEdit, QLabel, QLineEdit, QListWidget, QPlainTextEdit,
                               QProgressBar, QPushButton, QScrollArea, QSpinBox, QSplitter, QTabWidget,
                               QTextBrowser, QToolButton, QTreeWidget, QTreeWidgetItem, QVBoxLayout, QWidget)

import pyir_core as core
import pyir_ffmpeg as ff
import pyir_helpdata as hd
import pyir_win as win
from pyir_log import hub
from pyir_settings import HEX, SCHEMA

L = hub.logger("gui")

# --------------------------------------------------------------------------- theme
C_BG, C_PANEL, C_BORDER = "#14161a", "#1b1e25", "#2b303c"
C_TEXT, C_MUTED, C_ACCENT = "#e6e8ee", "#8b92a5", "#4f82f5"
C_OK, C_WARN, C_ERR = "#3ecf8e", "#ffb347", "#ff5c6c"

STYLE = f"""
QMainWindow, QDialog {{ background:{C_BG}; }}
QMenuBar {{ background:{C_BG}; color:{C_TEXT}; }}
QMenuBar::item:selected {{ background:#2a3144; }}
QMenu {{ background:#1d2029; color:{C_TEXT}; border:1px solid {C_BORDER}; }}
QMenu::item:selected {{ background:#3569dc; }}
QStatusBar {{ background:{C_BG}; color:{C_MUTED}; }}
QTabWidget::pane {{ border:1px solid {C_BORDER}; border-radius:8px; background:{C_PANEL}; top:-1px; }}
QTabBar::tab {{ background:#1d2129; color:{C_MUTED}; padding:9px 18px; margin-right:3px;
    border-top-left-radius:8px; border-top-right-radius:8px; font-weight:600; }}
QTabBar::tab:selected {{ background:#2a3144; color:#ffffff; }}
QTabBar::tab:hover:!selected {{ color:{C_TEXT}; }}
QGroupBox {{ border:1px solid {C_BORDER}; border-radius:8px; margin-top:16px; padding:14px 10px 8px 10px;
    font-weight:600; }}
QGroupBox::title {{ subcontrol-origin:margin; left:12px; padding:0 6px; color:#b9c1d6; }}
QPushButton {{ background:#262b38; border:1px solid #363c4e; border-radius:6px; padding:6px 12px; }}
QPushButton:hover {{ background:#313850; }}
QPushButton:pressed {{ background:#232838; }}
QPushButton:checked {{ background:#2f4a86; border-color:#4f82f5; }}
QPushButton:disabled {{ color:#667; background:#1c1f28; border-color:#2a2e3a; }}
QPushButton#primary {{ background:#3569dc; border-color:#4f82f5; color:white; font-weight:700; }}
QPushButton#primary:hover {{ background:#4478ee; }}
QPushButton#primary:disabled {{ background:#26324f; color:#7f8aa8; border-color:#2c3857; }}
QPushButton#danger {{ background:#9c3140; border-color:#c0475a; color:white; font-weight:700; }}
QPushButton#danger:hover {{ background:#b53a4c; }}
QToolButton#help {{ background:#2a3144; border:1px solid #4f82f5; border-radius:11px; color:#cfe0ff;
    font-weight:800; min-width:22px; max-width:22px; min-height:22px; max-height:22px; }}
QToolButton#help:hover {{ background:#3569dc; color:white; }}
QFrame#header, QFrame#savebar {{ background:{C_PANEL}; border:1px solid {C_BORDER}; border-radius:10px; }}
QLabel#title {{ font-size:19px; font-weight:800; color:white; }}
QLabel#muted {{ color:{C_MUTED}; }}
QLabel#warnbox {{ background:#3a2f1a; border:1px solid #6b5527; border-radius:6px; color:{C_WARN}; padding:8px 10px; }}
QLabel#errbox {{ background:#3a1d22; border:1px solid #7a2f3a; border-radius:6px; color:#ff9aa6; padding:8px 10px; }}
QLabel#infobox {{ background:#1c2536; border:1px solid #2f4366; border-radius:6px; color:#9cb7e8; padding:8px 10px; }}
QScrollArea {{ border:none; background:transparent; }}
QScrollBar:vertical {{ background:transparent; width:12px; margin:2px; }}
QScrollBar::handle:vertical {{ background:#3a4054; border-radius:5px; min-height:30px; }}
QScrollBar::handle:vertical:hover {{ background:#4a5170; }}
QScrollBar::add-line, QScrollBar::sub-line {{ height:0; width:0; }}
QScrollBar:horizontal {{ background:transparent; height:12px; margin:2px; }}
QScrollBar::handle:horizontal {{ background:#3a4054; border-radius:5px; min-width:30px; }}
QToolTip {{ background:#232838; color:{C_TEXT}; border:1px solid #3a4156; padding:5px; }}
QFrame#helpcard {{ background:#181b22; border:1px solid #3a4156; border-radius:12px; }}
QTextBrowser {{ background:#14161a; border:1px solid {C_BORDER}; border-radius:6px; }}
"""

LABELS = {
    "ffmpeg_source": "FFmpeg location", "ffmpeg_channel": "FFmpeg update channel",
    "ffmpeg_check_updates": "Check for a newer FFmpeg at start", "ffmpeg_dir": "FFmpeg folder", "ffmpeg_report": "FFmpeg report file",
    "capture": "Capture method", "capture_window": "Capture only program", "monitor": "Monitor",
    "region": "Region (gdigrab)", "draw_mouse": "Capture mouse cursor", "fps": "Frame rate (FPS)",
    "resolution": "Resolution", "video_encoder": "Video codec", "rate_control": "Rate control",
    "video_bitrate": "Video bitrate", "max_bitrate": "Peak bitrate (VBR)", "quality": "Quality (CQ / CRF)",
    "preset": "Encoder preset", "tune": "Tune", "profile": "Profile", "zero_copy": "Zero-copy (NVENC)",
    "extra_video_args": "Extra video arguments", "capture_retry": "Auto-recover lost capture",
    "capture_retry_max": "Give up after N restarts", "capture_stall_seconds": "Frame stall limit (s)",
    "audio_codec": "Audio codec", "audio_bitrate": "Audio bitrate", "audio_sample_rate": "Sample rate (Hz)",
    "audio_channels": "Channels", "audio_gain_db": "Volume change (dB)", "audio_offset_ms": "Audio delay (ms)",
    "extra_audio_args": "Extra audio arguments", "container": "Clip format",
    "filename_template": "File name pattern", "buffer_seconds": "Buffer length (s)",
    "save_seconds": "Seconds per clip (0 = all)", "filename_include_window": "Add window title to clip name",
    "buffer_mode": "Buffer type", "keyframe_seconds": "Keyframe every (s)", "ring_storage": "Ring location",
    "ring_size_mb": "Ring size (MB, 0 = auto)", "clip_faststart": "mp4 fast-start (slower save)",
    "clip_audio": "Audio in saved clips", "save_popup_start": "Pop-up when saving starts",
    "player_backend": "Dashboard player backend", "dashboard_external_fallback": "Default player as last resort",
    "ffmpeg_package": "FFmpeg package", "ffmpeg_connections": "Download connections",
    "proc_priority": "CPU priority of this program", "ffmpeg_priority": "CPU priority of FFmpeg",
    "cpu_affinity": "Cores for this program", "ffmpeg_affinity": "Cores for FFmpeg",
    "encoder_threads": "Encoder threads (0 = auto)", "filter_threads": "Filter threads (0 = auto)",
    "background_threads": "Worker threads", "low_io_priority": "Low disk priority",
    "ram_limit_mb": "RAM limit for the ring (MB, 0 = none)", "gpu_encoder_index": "NVENC GPU index (-1 = auto)",
    "trim_memory_in_tray": "Release memory while in the tray", "segment_format": "Segment container",
    "toggle_hotkey": "Recording on / off hotkey", "toggle_popup": "Pop-up when recording is turned on / off",
    "toggle_popup_duration": "On / off pop-up visible for (s)", "notifier_roll_edge": "Roll-in edge",
    "tray_animation": "Tray icon animation", "tray_anim_period_ms": "Tray animation cycle (ms)",
    "embed_metadata": "Write program into file tags", "clip_retention_count": "Keep newest N clips (0 = all)",
    "clip_retention_gb": "Clips folder limit (GB, 0 = off)", "notify_sound": "Beep when a clip is saved",
    "record_on_launch": "Turn Instant Replay on at launch", "close_to_tray": "Close button hides to tray",
    "start_minimized": "Start hidden in the tray", "start_with_windows": "Start with Windows",
    "tray_notifications": "Tray notifications", "hotkey": "Save-clip hotkey",
    "dashboard_hotkey": "Dashboard hotkey", "dashboard_monitor": "Dashboard screen",
    "dashboard_opacity": "Transparency (1.0 = solid)", "dashboard_bg_color": "Background colour",
    "dashboard_fade_in_ms": "Fade-in (ms)", "dashboard_fade_out_ms": "Fade-out (ms)",
    "dashboard_thumb_size": "Thumbnail size", "dashboard_sort": "Default sort",
    "dashboard_volume": "Player volume (%)", "dashboard_capture_keys": "Keyboard control over games",
    "overlay_fullscreen_mode": "Overlays over fullscreen games",
    "notifier_enabled": "Show clip-recorded overlay", "notifier_position": "Position preset",
    "notifier_x": "X (px)", "notifier_y": "Y (px)", "notifier_margin": "Edge margin (px)",
    "notifier_duration": "Visible for (s)", "notifier_monitor": "Screen", "notifier_thumbnail": "Show thumbnail",
    "notifier_opacity": "Transparency (1.0 = solid)", "notifier_scale": "Size (%)",
    "notifier_animation": "Animation", "notifier_fade_in_ms": "Fade-in (ms)",
    "notifier_fade_out_ms": "Fade-out (ms)", "notifier_show_process": "Show program name",
    "notifier_corner_radius": "Corner radius (px)", "notifier_accent": "Accent colour",
    "notifier_click_action": "Click action", "auto_mode": "Enable automatic mode",
    "auto_start_delay": "Start recording after (s)", "auto_stop_delay": "Keep recording after exit (s)",
    "auto_poll_interval": "Check every (s)", "log_level": "Logging level", "log_max_size_mb": "Rotate at size (MB)",
    "log_backups": "Rotated files to keep", "log_compress": "Compress rotated files (gzip)",
    "log_rotate_on_start": "Fresh log on every start", "log_integrity": "Integrity checkpoints",
    "log_fsync_seconds": "Force to disk every (s)", "loglevel": "FFmpeg log level",
    "stats_interval": "Stats line every (s, 0 = off)", "work_dir": "Working folder", "segment_dir": "Buffer folder",
    "clip_dir": "Clips folder", "follow_default_audio": "Follow Windows default output",
    "audio_follow_interval": "Check default every (s)", "audio_source": "Audio source",
    "dshow_device": "DirectShow device",
}


def label_for(key: str) -> str:
    return LABELS.get(key, key.replace("_", " ").capitalize())


# --------------------------------------------------------------------------- helpers
def qt_to_kb(seq: str) -> str:
    m = {"Meta": "windows", "Return": "enter", "Esc": "esc", "Del": "delete", "Ins": "insert",
         "PgUp": "page up", "PgDown": "page down"}
    return "+".join(m.get(p.strip(), p.strip().lower()) for p in seq.split("+") if p.strip())


def kb_to_qt(text: str) -> str:
    m = {"windows": "Meta", "win": "Meta", "ctrl": "Ctrl", "alt": "Alt", "shift": "Shift", "enter": "Return",
         "esc": "Esc", "delete": "Del", "insert": "Ins", "page up": "PgUp", "page down": "PgDown", "space": "Space"}
    out = []
    for p in text.split("+"):
        p = p.strip().lower()
        if p:
            out.append(m.get(p, p.upper() if len(p) == 1 else p.capitalize()))
    return "+".join(out)


def _paint_logo(p: QPainter, s: float, dot: str = "#ff4d5e", dot_alpha: float = 1.0, halo: float = 0.0,
                background: bool = True) -> None:
    """The program logo: a replay arrow circling a record dot. dot_alpha / halo drive the tray animation."""
    import math
    from PySide6.QtCore import QPointF, QRectF
    from PySide6.QtGui import QBrush, QLinearGradient, QPen, QPolygonF, QRadialGradient
    p.setRenderHint(QPainter.RenderHint.Antialiasing)
    p.setPen(Qt.PenStyle.NoPen)
    if background:
        g = QLinearGradient(0, 0, 0, s)
        g.setColorAt(0, QColor("#2c3550"))
        g.setColorAt(1, QColor("#0f121a"))
        p.setBrush(QBrush(g))
        p.drawRoundedRect(QRectF(s * 0.03, s * 0.03, s * 0.94, s * 0.94), s * 0.22, s * 0.22)
    c = QPointF(s / 2, s / 2)
    R = s * 0.33
    arc_col = QColor("#8fb4ff")
    pen = QPen(arc_col, s * 0.085)
    pen.setCapStyle(Qt.PenCapStyle.RoundCap)
    p.setPen(pen)
    p.setBrush(Qt.BrushStyle.NoBrush)
    p.drawArc(QRectF(c.x() - R, c.y() - R, 2 * R, 2 * R), 75 * 16, 275 * 16)      # counter-clockwise arc
    th = math.radians(350)                                                        # arrow head at the arc's end
    end = QPointF(c.x() + R * math.cos(th), c.y() - R * math.sin(th))
    tx, ty = -math.sin(th), -math.cos(th)                                         # travel direction
    nx, ny = -ty, tx
    L, W = s * 0.17, s * 0.115
    tip = QPointF(end.x() + tx * L * 0.55, end.y() + ty * L * 0.55)
    b1 = QPointF(end.x() - tx * L * 0.45 + nx * W, end.y() - ty * L * 0.45 + ny * W)
    b2 = QPointF(end.x() - tx * L * 0.45 - nx * W, end.y() - ty * L * 0.45 - ny * W)
    p.setPen(Qt.PenStyle.NoPen)
    p.setBrush(arc_col)
    p.drawPolygon(QPolygonF([tip, b1, b2]))
    col = QColor(dot)
    if halo > 0:
        rg = QRadialGradient(c, s * 0.34)
        hc = QColor(dot)
        hc.setAlphaF(min(1.0, 0.65 * halo))
        rg.setColorAt(0.0, hc)
        hc2 = QColor(dot)
        hc2.setAlphaF(0.0)
        rg.setColorAt(1.0, hc2)
        p.setBrush(QBrush(rg))
        p.drawEllipse(c, s * 0.34, s * 0.34)
    col.setAlphaF(max(0.0, min(1.0, dot_alpha)))
    p.setBrush(col)
    p.drawEllipse(c, s * 0.155, s * 0.155)


def make_tray_icon(color: str, dot_alpha: float = 1.0, halo: float = 0.0, size: int = 64) -> QIcon:
    pm = QPixmap(size, size)
    pm.fill(Qt.GlobalColor.transparent)
    p = QPainter(pm)
    _paint_logo(p, size, color, dot_alpha, halo)
    p.end()
    return QIcon(pm)


def make_icon(color: str, size: int = 64) -> QIcon:
    return make_tray_icon(color, 1.0, 0.0, size)


def app_icon() -> QIcon:
    """Window / taskbar icon: the shipped pyir_icon.ico when present, otherwise the same artwork painted."""
    from pyir_paths import RES_DIR
    for name in ("pyir_icon.ico", "pyir_icon.png"):
        f = RES_DIR / name
        if f.is_file():
            ic = QIcon(str(f))
            if not ic.isNull():
                return ic
    ic = QIcon()
    for sz in (16, 24, 32, 48, 64, 128, 256):
        pm = QPixmap(sz, sz)
        pm.fill(Qt.GlobalColor.transparent)
        p = QPainter(pm)
        _paint_logo(p, sz)
        p.end()
        ic.addPixmap(pm)
    return ic


def open_path(path) -> None:
    QDesktopServices.openUrl(QUrl.fromLocalFile(str(path)))


def show_in_folder(path: Path) -> None:
    if os.name == "nt":
        try:
            subprocess.Popen(["explorer", "/select,", str(path)], **core.NOWIN)
            return
        except OSError:
            pass
    open_path(path.parent)


class WheelGuard(QObject):
    """Mouse wheel must scroll the page, not silently change a combo box / spin box."""

    def eventFilter(self, obj, ev):
        if ev.type() == QEvent.Type.Wheel and not obj.hasFocus():
            ev.ignore()
            return True
        return False


_WHEEL: WheelGuard | None = None


def guard_wheel(w: QWidget) -> None:
    global _WHEEL
    if _WHEEL is None:
        _WHEEL = WheelGuard()
    w.setFocusPolicy(Qt.FocusPolicy.StrongFocus)
    w.installEventFilter(_WHEEL)


def shrinkable(cb: QComboBox, chars: int = 10) -> None:
    """A combo box must never force the layout wider because of one long item."""
    cb.setSizeAdjustPolicy(QComboBox.SizeAdjustPolicy.AdjustToMinimumContentsLengthWithIcon)
    cb.setMinimumContentsLength(chars)


# --------------------------------------------------------------------------- responsive layout
class ReflowWidget(QWidget):
    """Group boxes flow into 1, 2 or 3 columns depending on the available width."""

    def __init__(self, items: list[QWidget], min_col_width: int = 500) -> None:
        super().__init__()
        self.items, self.min_col, self._cols = items, min_col_width, 0
        self.hbox = QHBoxLayout(self)
        self.hbox.setContentsMargins(8, 4, 8, 12)
        self.hbox.setSpacing(14)
        self._heights = [max(40, w.sizeHint().height()) for w in items]
        self._build(1)

    def _build(self, cols: int) -> None:
        while self.hbox.count():
            it = self.hbox.takeAt(0)
            lay = it.layout()
            if lay is not None:
                while lay.count():
                    lay.takeAt(0)
                lay.deleteLater()
        buckets: list[list[QWidget]] = [[] for _ in range(cols)]
        load = [0] * cols
        for w, h in zip(self.items, self._heights):
            i = load.index(min(load))
            buckets[i].append(w)
            load[i] += h
        for b in buckets:
            v = QVBoxLayout()
            v.setSpacing(8)
            for w in b:
                v.addWidget(w)
            v.addStretch(1)
            self.hbox.addLayout(v, 1)
        self._cols = cols

    def resizeEvent(self, ev) -> None:
        cols = max(1, min(3, (self.width() - 16) // self.min_col))
        if cols != self._cols:
            self._build(cols)
        super().resizeEvent(ev)


class ResponsiveScroll(QScrollArea):
    """Vertical scrolling only; the content always adapts to the width."""

    def __init__(self, items: list[QWidget], min_col_width: int = 500) -> None:
        super().__init__()
        self.setHorizontalScrollBarPolicy(Qt.ScrollBarPolicy.ScrollBarAlwaysOff)
        self.setVerticalScrollBarPolicy(Qt.ScrollBarPolicy.ScrollBarAsNeeded)
        self.setWidgetResizable(True)
        self.inner = ReflowWidget(items, min_col_width)
        self.setWidget(self.inner)


def group(title: str) -> tuple[QGroupBox, QFormLayout]:
    g = QGroupBox(title)
    f = QFormLayout(g)
    f.setLabelAlignment(Qt.AlignmentFlag.AlignRight)
    f.setFieldGrowthPolicy(QFormLayout.FieldGrowthPolicy.AllNonFixedFieldsGrow)
    f.setRowWrapPolicy(QFormLayout.RowWrapPolicy.WrapLongRows)
    f.setHorizontalSpacing(12)
    f.setVerticalSpacing(8)
    return g, f


class NoteLabel(QLabel):
    """Word-wrapped label whose height follows its text even when the text is set after layout."""

    def setText(self, text: str) -> None:
        super().setText(text)
        self.updateGeometry()


def note_label(text: str = "", kind: str = "muted") -> QLabel:
    lab = NoteLabel(text)
    lab.setObjectName(kind)
    lab.setWordWrap(True)
    lab.setTextInteractionFlags(Qt.TextInteractionFlag.TextSelectableByMouse)
    return lab


# --------------------------------------------------------------------------- composite editors
class HotkeyEdit(QWidget):
    changed = Signal()

    def __init__(self) -> None:
        super().__init__()
        lay = QHBoxLayout(self)
        lay.setContentsMargins(0, 0, 0, 0)
        self.edit = QKeySequenceEdit()
        if hasattr(self.edit, "setMaximumSequenceLength"):
            self.edit.setMaximumSequenceLength(1)
        self.edit.keySequenceChanged.connect(self._changed)
        lay.addWidget(self.edit)

    def _changed(self, seq: QKeySequence) -> None:
        if seq.count() > 1:
            self.edit.blockSignals(True)
            self.edit.setKeySequence(QKeySequence(seq[0]))
            self.edit.blockSignals(False)
        self.changed.emit()

    def value(self) -> str:
        seq = self.edit.keySequence()
        return "" if seq.isEmpty() else qt_to_kb(seq.toString(QKeySequence.SequenceFormat.PortableText))

    def set_value(self, text: str) -> None:
        self.edit.blockSignals(True)
        self.edit.setKeySequence(QKeySequence(kb_to_qt(text)))
        self.edit.blockSignals(False)


class PathEdit(QWidget):
    changed = Signal()

    def __init__(self, mode: str = "dir", placeholder: str = "") -> None:
        super().__init__()
        self.mode = mode
        lay = QHBoxLayout(self)
        lay.setContentsMargins(0, 0, 0, 0)
        self.line = QLineEdit()
        self.line.setPlaceholderText(placeholder)
        self.btn = QPushButton("Browse…")
        self.btn.clicked.connect(self._browse)
        self.line.textChanged.connect(lambda _t: self.changed.emit())
        lay.addWidget(self.line, 1)
        lay.addWidget(self.btn)

    def _browse(self) -> None:
        if self.mode == "dir":
            p = QFileDialog.getExistingDirectory(self, "Choose folder", self.line.text() or str(core.APP_DIR))
        else:
            p, _ = QFileDialog.getOpenFileName(self, "Choose file", self.line.text() or str(core.APP_DIR))
        if p:
            self.line.setText(p)

    def value(self) -> str:
        return self.line.text().strip()

    def set_value(self, text: str) -> None:
        self.line.blockSignals(True)
        self.line.setText(text)
        self.line.blockSignals(False)


class ColorEdit(QWidget):
    changed = Signal()

    def __init__(self) -> None:
        super().__init__()
        lay = QHBoxLayout(self)
        lay.setContentsMargins(0, 0, 0, 0)
        self.line = QLineEdit()
        self.line.setMaxLength(7)
        self.line.setPlaceholderText("#RRGGBB")
        self.swatch = QPushButton("")
        self.swatch.setFixedSize(34, 26)
        self.swatch.clicked.connect(self._pick)
        self.line.textChanged.connect(self._text)
        lay.addWidget(self.line, 1)
        lay.addWidget(self.swatch)

    def _text(self, t: str) -> None:
        ok = QColor(t).isValid() and len(t) == 7
        self.swatch.setStyleSheet(f"background:{t if ok else '#444'};border:1px solid #666;")
        self.changed.emit()

    def _pick(self) -> None:
        c = QColorDialog.getColor(QColor(self.line.text() or "#000000"), self, "Choose colour")
        if c.isValid():
            self.line.setText(c.name())

    def value(self) -> str:
        t = self.line.text().strip()
        return t if QColor(t).isValid() and len(t) == 7 else ""

    def set_value(self, t: str) -> None:
        self.line.blockSignals(True)
        self.line.setText(t)
        self.line.blockSignals(False)
        self._text(t)


class ProcessPicker(QDialog):
    def __init__(self, parent: QWidget, names: list[str]) -> None:
        super().__init__(parent)
        self.setWindowTitle("Running programs")
        self.resize(420, 520)
        lay = QVBoxLayout(self)
        self.filter = QLineEdit()
        self.filter.setPlaceholderText("Filter…")
        self.list = QListWidget()
        self.list.setSelectionMode(QAbstractItemView.SelectionMode.ExtendedSelection)
        self.list.addItems(names)
        self.filter.textChanged.connect(self._apply)
        lay.addWidget(self.filter)
        lay.addWidget(self.list, 1)
        row = QHBoxLayout()
        ok, cancel = QPushButton("Add selected"), QPushButton("Cancel")
        ok.setObjectName("primary")
        ok.clicked.connect(self.accept)
        cancel.clicked.connect(self.reject)
        row.addStretch(1)
        row.addWidget(cancel)
        row.addWidget(ok)
        lay.addLayout(row)

    def _apply(self, text: str) -> None:
        t = text.lower()
        for i in range(self.list.count()):
            it = self.list.item(i)
            it.setHidden(t not in it.text().lower())

    def chosen(self) -> list[str]:
        return [i.text() for i in self.list.selectedItems()]


class ProcessListEditor(QWidget):
    changed = Signal()

    def __init__(self) -> None:
        super().__init__()
        lay = QVBoxLayout(self)
        lay.setContentsMargins(0, 0, 0, 0)
        self.list = QListWidget()
        self.list.setMaximumHeight(120)
        self.list.setSelectionMode(QAbstractItemView.SelectionMode.ExtendedSelection)
        row = QHBoxLayout()
        self.entry = QLineEdit()
        self.entry.setPlaceholderText("e.g. cs2.exe")
        add, remove, pick = QPushButton("Add"), QPushButton("Remove"), QPushButton("Running…")
        pick.setToolTip("Pick from the programs that are running right now")
        add.clicked.connect(self._add)
        self.entry.returnPressed.connect(self._add)
        remove.clicked.connect(self._remove)
        pick.clicked.connect(self._pick)
        row.addWidget(self.entry, 1)
        for b in (add, remove, pick):
            row.addWidget(b)
        lay.addWidget(self.list)
        lay.addLayout(row)

    def _add_names(self, names: list[str]) -> None:
        have = {self.list.item(i).text().lower() for i in range(self.list.count())}
        added = False
        for n in names:
            n = n.strip().lower()
            if n and n not in have:
                self.list.addItem(n)
                have.add(n)
                added = True
        if added:
            self.changed.emit()

    def _add(self) -> None:
        from pyir_settings import parse_process_list
        self._add_names(parse_process_list(self.entry.text()))
        self.entry.clear()

    def _remove(self) -> None:
        for it in self.list.selectedItems():
            self.list.takeItem(self.list.row(it))
        self.changed.emit()

    def _pick(self) -> None:
        dlg = ProcessPicker(self, core.running_process_names())
        if dlg.exec():
            self._add_names(dlg.chosen())

    def value(self) -> str:
        return ", ".join(self.list.item(i).text() for i in range(self.list.count()))

    def set_value(self, text: str) -> None:
        from pyir_settings import parse_process_list
        self.list.clear()
        self.list.addItems(parse_process_list(text))


class CodecCombo(QWidget):
    """Editable codec box (type any FFmpeg encoder) with a '?' help button."""
    changed = Signal()
    help_requested = Signal()
    test_requested = Signal()

    def __init__(self, kind: str) -> None:
        super().__init__()
        self.kind = kind
        v = QVBoxLayout(self)
        v.setContentsMargins(0, 0, 0, 0)
        v.setSpacing(3)
        row = QHBoxLayout()
        row.setContentsMargins(0, 0, 0, 0)
        self.combo = QComboBox()
        self.combo.setEditable(True)
        self.combo.setInsertPolicy(QComboBox.InsertPolicy.NoInsert)
        shrinkable(self.combo, 12)
        guard_wheel(self.combo)
        self.btn = QToolButton()
        self.btn.setObjectName("help")
        self.btn.setText("?")
        what = "container" if kind == "segment" else "codec"
        self.btn.setToolTip(f"Show the {kind} {what} reference: every {'muxer' if kind == 'segment' else 'encoder'} "
                            "with parameters, use cases, examples and command options")
        self.btn.clicked.connect(self.help_requested)
        self.btn_test = QPushButton("Test")
        self.btn_test.setToolTip({"video": "Encode a 1.5 s test picture with this video codec and read the file "
                                           "back with ffprobe",
                                  "audio": "Encode a 1.5 s test tone with this audio codec inside the segment "
                                           "container and read it back with ffprobe",
                                  "segment": "Record 1.5 s with your video + audio codec into this segment "
                                             "container, join the segments and save a clip, then check every "
                                             "file with ffprobe"}[kind])
        self.btn_test.clicked.connect(self.test_requested)
        row.addWidget(self.combo, 1)
        row.addWidget(self.btn_test)
        row.addWidget(self.btn)
        v.addLayout(row)
        self.note = note_label("")
        self.note.setVisible(False)
        v.addWidget(self.note)
        self._names: set[str] = set()
        self._result: tuple[str, str] | None = None
        self.combo.editTextChanged.connect(lambda _t: (self.clear_result(), self._check(), self.changed.emit()))

    def clear_result(self) -> None:
        self._result = None

    def show_result(self, ok: bool, text: str) -> None:
        """Result of the Test button (shown under the box until the value changes)."""
        self._result = (text, "infobox" if ok else "warnbox")
        self._check()

    def set_catalog(self, items: list[tuple[str, str, bool]]) -> None:
        cur = self.value()
        self.combo.blockSignals(True)
        self.combo.clear()
        for name, desc, hw in items:
            self.combo.addItem(name)
            self.combo.setItemData(self.combo.count() - 1, f"{desc}{'  [hardware]' if hw else ''}",
                                   Qt.ItemDataRole.ToolTipRole)
        comp = QCompleter([n for n, _d, _h in items], self.combo)
        comp.setCaseSensitivity(Qt.CaseSensitivity.CaseInsensitive)
        comp.setFilterMode(Qt.MatchFlag.MatchContains)
        self.combo.setCompleter(comp)
        self._names = {n for n, _d, _h in items}
        self.combo.setEditText(cur)
        self.combo.blockSignals(False)
        self._check()

    def _check(self) -> None:
        v = self.value()
        msgs, kind = [], "muted"
        what = "muxer" if self.kind == "segment" else "encoder"
        if self._result:
            msgs.append(self._result[0])
            kind = self._result[1]
        elif self._names and v and v not in self._names and core.AUDIO_ALIASES.get(v) not in self._names:
            msgs.append(f"'{v}' is not a {what} of the FFmpeg you are using - press Test to check")
            kind = "warnbox"
        elif v and self.kind != "segment" and not ff.ts_compatible(core.AUDIO_ALIASES.get(v, v), self.kind):
            msgs.append("this codec is probably not carried by an MPEG-TS buffer - press Test to check it "
                        "in your segment container")
            kind = "warnbox"
        self.note.setObjectName(kind)
        self.note.style().unpolish(self.note)
        self.note.style().polish(self.note)
        self.note.setText("\n".join(msgs))
        self.note.setVisible(bool(msgs))

    def value(self) -> str:
        return self.combo.currentText().strip()

    def set_value(self, v: str) -> None:
        self.combo.blockSignals(True)
        self.combo.setEditText(v)
        self.combo.blockSignals(False)
        self.clear_result()
        self._check()


# --------------------------------------------------------------------------- settings form
class SettingsForm(QObject):
    """Builds editors from the schema and reads / writes them as a settings dict."""
    changed = Signal()

    def __init__(self) -> None:
        super().__init__()
        self.w: dict[str, QWidget] = {}
        self.custom: dict[str, tuple] = {}

    def make(self, key: str) -> QWidget:
        s = SCHEMA[key]
        d = s.default
        if s.pattern == HEX:
            ce = ColorEdit()
            return self.register(key, ce, ce.value, ce.set_value, ce.changed)
        if isinstance(d, bool):
            w: QWidget = QCheckBox()
            w.toggled.connect(self.changed)
        elif s.choices is not None:
            w = QComboBox()
            for c in s.choices:
                w.addItem(str(c), c)
            w.currentIndexChanged.connect(self.changed)
            shrinkable(w, 8)
            guard_wheel(w)
        elif isinstance(d, int):
            w = QSpinBox()
            w.setRange(int(s.minimum if s.minimum is not None else -10**9),
                       int(s.maximum if s.maximum is not None else 10**9))
            w.valueChanged.connect(self.changed)
            guard_wheel(w)
        elif isinstance(d, float):
            w = QDoubleSpinBox()
            w.setDecimals(2 if (s.maximum or 0) <= 1.0 else 1)
            w.setSingleStep(0.05 if (s.maximum or 0) <= 1.0 else 0.5)
            w.setRange(float(s.minimum if s.minimum is not None else -1e9),
                       float(s.maximum if s.maximum is not None else 1e9))
            w.valueChanged.connect(self.changed)
            guard_wheel(w)
        else:
            w = QLineEdit()
            w.textChanged.connect(self.changed)
        w.setToolTip(s.help)
        self.w[key] = w
        return w

    def register(self, key: str, widget: QWidget, getter, setter, signal) -> QWidget:
        widget.setToolTip(SCHEMA[key].help)
        self.w[key] = widget
        self.custom[key] = (getter, setter)
        signal.connect(self.changed)
        return widget

    def row(self, layout: QFormLayout, key: str) -> QWidget:
        w = self.make(key)
        if isinstance(w, QCheckBox):
            w.setText(label_for(key))
            layout.addRow(w)
        else:
            layout.addRow(label_for(key) + ":", w)
        return w

    def set_value(self, key: str, val: Any) -> None:
        if key in self.custom:
            self.custom[key][1](val)
            return
        w = self.w[key]
        w.blockSignals(True)
        if isinstance(w, QCheckBox):
            w.setChecked(bool(val))
        elif isinstance(w, QComboBox):
            idx = w.findData(val)
            if idx < 0:
                w.addItem(str(val), val)
                idx = w.count() - 1
            w.setCurrentIndex(idx)
        elif isinstance(w, (QSpinBox, QDoubleSpinBox)):
            w.setValue(val)
        elif isinstance(w, QLineEdit):
            w.setText(str(val))
        w.blockSignals(False)

    def value(self, key: str) -> Any:
        if key in self.custom:
            return self.custom[key][0]()
        w = self.w[key]
        if isinstance(w, QCheckBox):
            return w.isChecked()
        if isinstance(w, QComboBox):
            return w.currentData()
        if isinstance(w, (QSpinBox, QDoubleSpinBox)):
            return w.value()
        return w.text().strip()

    def load(self, cfg: dict[str, Any]) -> None:
        for k in self.w:
            self.set_value(k, cfg[k])

    def collect(self) -> dict[str, Any]:
        return {k: self.value(k) for k in self.w}


# --------------------------------------------------------------------------- command editor
class CommandEditor(QFrame):
    """Shows an FFmpeg command. 'Edit' turns it into an editable template with {placeholders}."""
    changed = Signal()

    def __init__(self, title: str, subtitle: str, placeholders: str) -> None:
        super().__init__()
        self.setObjectName("cmdframe")
        self.setStyleSheet("QFrame#cmdframe{border:1px solid #2b303c;border-radius:8px;}")
        self._override = ""
        self._auto = ""
        self._preview = ""
        self._editing = False
        v = QVBoxLayout(self)
        v.setContentsMargins(10, 8, 10, 8)
        v.setSpacing(6)
        t = QLabel(f"<b>{html.escape(title)}</b>")
        t.setWordWrap(True)
        self.state = QLabel("")
        self.state.setWordWrap(True)
        self.btn_edit = QPushButton("Edit command")
        self.btn_edit.setCheckable(True)
        self.btn_edit.setToolTip("Switch between the read-only preview and an editable template")
        self.btn_reset = QPushButton("Reset")
        self.btn_reset.setToolTip("Go back to the automatic command")
        self.btn_copy = QPushButton("Copy")
        self.btn_edit.toggled.connect(self._toggle_edit)
        self.btn_reset.clicked.connect(self._reset)
        self.btn_copy.clicked.connect(lambda: QApplication.clipboard().setText(self.text.toPlainText()))
        v.addWidget(t)
        v.addWidget(self.state)
        v.addWidget(note_label(subtitle))
        self.text = QPlainTextEdit()
        self.text.setReadOnly(True)
        self.text.setLineWrapMode(QPlainTextEdit.LineWrapMode.WidgetWidth)
        self.text.setFont(QFontDatabase.systemFont(QFontDatabase.SystemFont.FixedFont))
        self.text.setMinimumHeight(86)
        self.text.setMaximumHeight(190)
        self.text.textChanged.connect(self._edited)
        v.addWidget(self.text)
        btns = QHBoxLayout()
        btns.addWidget(self.btn_edit)
        btns.addWidget(self.btn_reset)
        btns.addWidget(self.btn_copy)
        btns.addStretch(1)
        v.addLayout(btns)
        self.hint = note_label("Placeholders you may use: " + placeholders)
        self.hint.setVisible(False)
        v.addWidget(self.hint)
        self.warn = note_label("", "warnbox")
        self.warn.setVisible(False)
        v.addWidget(self.warn)
        self.notice = note_label("", "infobox")
        self.notice.setVisible(False)
        v.addWidget(self.notice)
        self._refresh_state()

    @staticmethod
    def _norm(t: str) -> str:
        return " ".join(t.split())

    def override(self) -> str:
        return self._override

    def set_override(self, text: str) -> None:
        self._override = text
        self._refresh_state()
        self._show()

    def replace_override(self, text: str, notice: str = "") -> None:
        """Programmatic change of the custom command (GUI values win): the visible text follows at once."""
        self._override = text
        self._refresh_state()
        if self._editing:
            self.text.blockSignals(True)
            self.text.setPlainText(text)
            self.text.blockSignals(False)
        else:
            self._show()
        if notice:
            self.notice.setText("↻ " + notice)
            self.notice.setVisible(True)
            QTimer.singleShot(6000, lambda: self.notice.setVisible(False))

    def set_context(self, auto_template: str, preview: str, warnings: list[str]) -> None:
        self._auto, self._preview = auto_template, preview
        self.warn.setText("⚠ " + "\n⚠ ".join(warnings))
        self.warn.setVisible(bool(warnings))
        self._show()

    def _show(self) -> None:
        if self._editing:
            target = None if self._override else self._auto      # never disturb the user's own text
        else:
            target = self._preview
        if target is not None and self.text.toPlainText() != target:
            self.text.blockSignals(True)
            self.text.setPlainText(target)
            self.text.blockSignals(False)

    def _refresh_state(self) -> None:
        if self._override:
            self.state.setText("  ● CUSTOM - overrides the media settings")
            self.state.setStyleSheet(f"color:{C_WARN};font-weight:700;")
        else:
            self.state.setText("  ● automatic")
            self.state.setStyleSheet(f"color:{C_OK};font-weight:700;")
        self.btn_reset.setEnabled(bool(self._override))

    def _toggle_edit(self, on: bool) -> None:
        self._editing = on
        self.text.setReadOnly(not on)
        self.hint.setVisible(on)
        self.btn_edit.setText("Done editing" if on else "Edit command")
        self.text.blockSignals(True)
        self.text.setPlainText((self._override or self._auto) if on else self._preview)
        self.text.blockSignals(False)

    def _edited(self) -> None:
        if not self._editing:
            return
        t = self.text.toPlainText()
        new = "" if self._norm(t) == self._norm(self._auto) else t.strip()
        if new != self._override:
            self._override = new
            self._refresh_state()
            self.changed.emit()

    def _reset(self) -> None:
        self._override = ""
        self._refresh_state()
        self._show()
        if self._editing:
            self.text.blockSignals(True)
            self.text.setPlainText(self._auto)
            self.text.blockSignals(False)
        self.changed.emit()


# --------------------------------------------------------------------------- nested help panel
class HelpPanel(QWidget):
    """Codec / parameter reference shown INSIDE the main window: a dimmed backdrop with a card that
    is smaller than the window and follows its size. No title bar, no window buttons: dismiss it
    with Esc, by clicking outside the card, or by pressing the '?' button again."""
    use_codec = Signal(str, str)
    options_ready = Signal(str, str)
    catalog_ready = Signal(object)

    def __init__(self, host: QWidget, get_cfg) -> None:
        super().__init__(host)
        self.host, self.get_cfg = host, get_cfg
        self.kind = "video"
        self._catalog: dict[str, list] = {"video": [], "audio": [], "segment": []}
        self._loading = False
        self._sel = ""
        self.setFocusPolicy(Qt.FocusPolicy.StrongFocus)
        self.hide()
        host.installEventFilter(self)
        self.options_ready.connect(self._set_options)
        self.catalog_ready.connect(self._set_catalog)

        self.card = QFrame(self)
        self.card.setObjectName("helpcard")
        v = QVBoxLayout(self.card)
        v.setContentsMargins(16, 14, 16, 12)
        v.setSpacing(8)
        head = QHBoxLayout()
        self.title = QLabel("<b style='font-size:16px'>Codec and parameter reference</b>")
        self.b_video, self.b_audio = QPushButton("Video"), QPushButton("Audio")
        self.b_seg, self.b_cap = QPushButton("Segments"), QPushButton("Capture")
        for b in (self.b_video, self.b_audio, self.b_seg, self.b_cap):
            b.setCheckable(True)
        self.b_video.clicked.connect(lambda: self.show_kind("video"))
        self.b_audio.clicked.connect(lambda: self.show_kind("audio"))
        self.b_seg.clicked.connect(lambda: self.show_kind("segment"))
        self.b_cap.clicked.connect(lambda: self.show_kind("capture"))
        self.search = QLineEdit()
        self.search.setPlaceholderText("Search…")
        self.search.setClearButtonEnabled(True)
        self.search.textChanged.connect(self._filter)
        head.addWidget(self.title)
        head.addStretch(1)
        for b in (self.b_video, self.b_audio, self.b_seg, self.b_cap):
            head.addWidget(b)
        v.addLayout(head)
        v.addWidget(self.search)

        split = QSplitter(Qt.Orientation.Horizontal)
        split.setChildrenCollapsible(False)
        self.tree = QTreeWidget()
        self.tree.setColumnCount(3)
        self.tree.setHeaderLabels(["Encoder", "Type", "Buffer"])
        self.tree.setRootIsDecorated(False)
        self.tree.setUniformRowHeights(True)
        self.tree.setMinimumWidth(260)
        self.tree.currentItemChanged.connect(self._selected)
        split.addWidget(self.tree)
        self.tabs = QTabWidget()
        self.t_over, self.t_param, self.t_ex = QTextBrowser(), QTextBrowser(), QTextBrowser()
        self.t_opts = QPlainTextEdit()
        self.t_opts.setReadOnly(True)
        self.t_opts.setFont(QFontDatabase.systemFont(QFontDatabase.SystemFont.FixedFont))
        for tb in (self.t_over, self.t_param, self.t_ex):
            tb.setOpenExternalLinks(False)
        self.tabs.addTab(self.t_over, "About")
        self.tabs.addTab(self.t_param, "Parameters")
        self.tabs.addTab(self.t_opts, "All options (from FFmpeg)")
        self.tabs.addTab(self.t_ex, "Examples")
        split.addWidget(self.tabs)
        split.setStretchFactor(0, 2)
        split.setStretchFactor(1, 5)
        v.addWidget(split, 1)

        foot = QHBoxLayout()
        self.hint = QLabel("Press Esc, click outside this panel or press the ? button again to dismiss it.")
        self.hint.setObjectName("muted")
        self.hint.setWordWrap(True)
        self.btn_use = QPushButton("Use this codec")
        self.btn_use.setObjectName("primary")
        self.btn_use.clicked.connect(self._use)
        foot.addWidget(self.hint, 1)
        foot.addWidget(self.btn_use)
        v.addLayout(foot)

    # ---- geometry follows the host window ------------------------------------------------
    def eventFilter(self, obj, ev) -> bool:
        if obj is self.host and ev.type() == QEvent.Type.Resize and self.isVisible():
            self._place()
        return False

    def _place(self) -> None:
        self.setGeometry(self.host.rect())
        w, h = self.host.width(), self.host.height()
        cw, ch = max(300, int(w * 0.84)), max(260, int(h * 0.84))
        cw, ch = min(cw, w - 16), min(ch, h - 16)
        self.card.setGeometry((w - cw) // 2, (h - ch) // 2, cw, ch)

    def paintEvent(self, ev) -> None:
        p = QPainter(self)
        p.fillRect(self.rect(), QColor(5, 7, 12, 175))

    def mousePressEvent(self, ev) -> None:
        if not self.card.geometry().contains(ev.position().toPoint()):
            self.dismiss()

    def keyPressEvent(self, ev) -> None:
        if ev.key() == Qt.Key.Key_Escape:
            self.dismiss()
        else:
            super().keyPressEvent(ev)

    def dismiss(self) -> None:
        self.hide()

    def toggle(self, kind: str) -> None:
        if self.isVisible() and self.kind == kind:
            self.dismiss()
        else:
            self.open(kind)

    def open(self, kind: str) -> None:
        self._place()
        self.show()
        self.raise_()
        self.setFocus()
        self.show_kind(kind)
        if not self._catalog["video"] and not self._loading:
            self._loading = True
            cfg = dict(self.get_cfg())
            threading.Thread(target=lambda: self.catalog_ready.emit(
                {**ff.list_encoders(cfg["ffmpeg_path"]), "segment": ff.list_muxers(cfg["ffmpeg_path"])}),
                             name="help-catalog", daemon=True).start()

    # ---- content -------------------------------------------------------------------------------
    @Slot(object)
    def _set_catalog(self, cat) -> None:
        self._loading = False
        self._catalog = cat
        self.show_kind(self.kind)

    TITLES = {"video": ("Video codec reference", ["Encoder", "Type", "Buffer"], "Use this codec"),
              "audio": ("Audio codec reference", ["Encoder", "Type", "Buffer"], "Use this codec"),
              "segment": ("Segment container reference", ["Container", "Join", "Ext"], "Use this container"),
              "capture": ("Capture engine reference", ["Engine", "Frames", "Available"], "Use this engine")}

    def _notes(self, kind: str) -> dict:
        return {"video": hd.VIDEO_NOTES, "audio": hd.AUDIO_NOTES, "segment": hd.SEGMENT_NOTES,
                "capture": hd.CAPTURE_NOTES}[kind]

    def show_kind(self, kind: str) -> None:
        self.kind = kind
        for b, k in ((self.b_video, "video"), (self.b_audio, "audio"), (self.b_seg, "segment"),
                     (self.b_cap, "capture")):
            b.setChecked(kind == k)
        title, heads, use_text = self.TITLES[kind]
        self.title.setText(f"<b style='font-size:16px'>{title}</b>")
        self.btn_use.setText(use_text)
        self.tree.setHeaderLabels(heads)
        notes = self._notes(kind)
        self.tree.clear()
        cfgnow = self.get_cfg()
        rows = list(self._catalog.get(kind, []))
        if kind == "capture":
            rows = [(n, v[1], n in ("ddagrab", "gfxcapture")) for n, v in notes.items()]
        elif not rows:
            rows = [(n, v[1], ff.is_hardware(n)) for n, v in notes.items()]
        rows.sort(key=lambda r: (r[0] not in notes, r[0].lower()))
        for name, desc, hw in rows:
            if kind == "segment":
                cols = [name, "byte join" if name in ff.BYTE_CONCAT else "concat", ff.MUXER_EXT.get(name, "")]
                tip2 = "Segments of this format can be glued byte for byte" if name in ff.BYTE_CONCAT \
                    else "Segments are joined with the concat demuxer"
            elif kind == "capture":
                ok = name in ("gdigrab", "testpattern") or ff.has_filter(cfgnow.get("ffmpeg_path", "ffmpeg"), name)
                cols = [name, "GPU" if hw else "CPU", "✔" if ok else "✖"]
                tip2 = "Present in this FFmpeg" if ok else "Not present in this FFmpeg build"
            else:
                ok = ff.ts_compatible(core.AUDIO_ALIASES.get(name, name), kind)
                cols = ["hardware" if hw else "software", "✔" if ok else "✖"]
                cols = [name] + cols
                tip2 = "Works in the rolling MPEG-TS buffer" if ok else "Probably not carried by MPEG-TS"
            it = QTreeWidgetItem([("★ " if name in notes else "") + cols[0], cols[1], cols[2]])
            it.setData(0, Qt.ItemDataRole.UserRole, name)
            it.setToolTip(0, desc)
            it.setToolTip(2, tip2)
            self.tree.addTopLevelItem(it)
        for c in range(3):
            self.tree.resizeColumnToContents(c)
        self.t_param.setHtml(self._params_html(kind))
        self._filter(self.search.text())
        cur = cfgnow.get({"video": "video_encoder", "audio": "audio_codec", "segment": "segment_format",
                          "capture": "capture"}[kind], "")
        for i in range(self.tree.topLevelItemCount()):
            if self.tree.topLevelItem(i).data(0, Qt.ItemDataRole.UserRole) == cur:
                self.tree.setCurrentItem(self.tree.topLevelItem(i))
                break
        else:
            if self.tree.topLevelItemCount():
                self.tree.setCurrentItem(self.tree.topLevelItem(0))

    def _filter(self, text: str) -> None:
        t = text.strip().lower()
        for i in range(self.tree.topLevelItemCount()):
            it = self.tree.topLevelItem(i)
            name = it.data(0, Qt.ItemDataRole.UserRole)
            desc = it.toolTip(0)
            it.setHidden(bool(t) and t not in name.lower() and t not in desc.lower())

    def _selected(self, cur: QTreeWidgetItem | None, _prev) -> None:
        if cur is None:
            return
        name = cur.data(0, Qt.ItemDataRole.UserRole)
        self._sel = name
        notes = self._notes(self.kind)
        n = notes.get(name)
        hw = ff.is_hardware(name)
        ts = ff.ts_compatible(core.AUDIO_ALIASES.get(name, name), self.kind) if self.kind in ("video", "audio") else True
        desc = cur.toolTip(0)
        if self.kind == "segment":
            head = (f"<p><b>Muxer name:</b> <code>{html.escape(name)}</code> &nbsp; <b>Joined by:</b> "
                    f"{'byte-for-byte glue' if name in ff.BYTE_CONCAT else 'concat demuxer'}</p>")
        elif self.kind == "capture":
            head = f"<p><b>Engine:</b> <code>{html.escape(name)}</code></p>"
        else:
            head = (f"<p><b>Encoder name:</b> <code>{html.escape(name)}</code> &nbsp; "
                    f"<b>Type:</b> {'hardware' if hw else 'software'} &nbsp; "
                    f"<b>Rolling buffer:</b> {'works' if ts else '<span style=\"color:#ffb347\">probably not supported</span>'}</p>")
        html_ = [f"<h2>{html.escape(n[0] if n else name)}</h2>", head]
        if desc:
            html_.append(f"<p><b>FFmpeg says:</b> {html.escape(desc)}</p>")
        if n:
            html_ += [f"<p><b>What it is:</b> {html.escape(n[1])}</p>",
                      f"<p><b>Best for:</b> {html.escape(n[2])}</p>"]
            if n[3]:
                html_.append(f"<p><b>Good to know:</b> {html.escape(n[3])}</p>")
        else:
            html_.append("<p>No curated notes for this encoder. Open <b>All options</b> to see every "
                         "parameter FFmpeg offers for it. Unknown encoders are started with generic options "
                         "(<code>-b:v</code>, <code>-maxrate</code>, preset / tune / profile if set); put "
                         "anything special into <i>Extra arguments</i>.</p>")
        if self.kind in ("video", "audio"):
            html_.append(f"<p style='color:#8b92a5'>{html.escape(hd.GENERAL_NOTES)}</p>")
        self.t_over.setHtml("".join(html_))
        ex = [f"<h3>Typical command for {html.escape(name)}</h3>"]
        if n and n[4]:
            ex.append(f"<pre>{html.escape(n[4])}</pre>")
        ex.append("<h3>Recipes</h3><pre>" + html.escape(self._recipes(name)) + "</pre>")
        self.t_ex.setHtml("".join(ex))
        self.t_opts.setPlainText("Loading the option list from FFmpeg …")
        cfg = dict(self.get_cfg())
        kind = self.kind
        getter = {"segment": ff.muxer_help, "capture": ff.capture_help}.get(kind, ff.encoder_help)
        threading.Thread(target=lambda: self.options_ready.emit(name, getter(cfg["ffmpeg_path"], name)),
                         daemon=True).start()

    def _recipes(self, name: str) -> str:
        if self.kind == "segment":
            return (f"Segments as {name}:\n  -f segment -segment_time 5 -segment_format {name} -segment_wrap 62 "
                    f"-segment_start_number 0 <dir>/seg_%03d.{ff.MUXER_EXT.get(name, 'ext')}\n\n"
                    "Always check with the Test button after changing the container, video or audio codec.")
        if self.kind == "capture":
            return {"ddagrab": "-f lavfi -i ddagrab=output_idx=0:framerate=60:draw_mouse=1\n"
                               "  then  -vf hwdownload,format=bgra,format=nv12",
                    "gfxcapture": "One program:  -f lavfi -i gfxcapture=window_exe=cs2.exe:max_framerate=60\n"
                                  "Whole monitor: -f lavfi -i gfxcapture=monitor_idx=0:max_framerate=60",
                    "gdigrab": "-f gdigrab -framerate 60 -offset_x 0 -offset_y 0 -video_size 1920x1080 -i desktop",
                    "testpattern": "-re -f lavfi -i testsrc2=size=1280x720:rate=60"}.get(name, "")
        if self.kind == "video":
            return (f"60 fps, steady 12 Mbit/s (best for the rolling buffer):\n  -c:v {name} -b:v 12M -maxrate 12M -bufsize 12M -r 60\n\n"
                    f"Smaller files, quality-based:\n  -c:v {name} -crf 24      (x264/x265)\n  -c:v {name} -rc vbr -cq 28 -b:v 0      (NVENC)\n\n"
                    f"30 fps desktop capture:\n  -c:v {name} -b:v 6M -r 30\n\n"
                    "Scale to 1280x720 before encoding:\n  -vf scale=1280:720")
        return (f"Game audio, good quality:\n  -c:a {name} -b:a 160k -ar 48000 -ac 2\n\n"
                f"Quieter source, +4 dB:\n  -c:a {name} -b:a 160k -af volume=4dB\n\n"
                "Mono voice:\n  -c:a aac -b:a 96k -ac 1")

    def _params_html(self, kind: str) -> str:
        rows = {"video": hd.VIDEO_PARAMS, "audio": hd.AUDIO_PARAMS, "segment": hd.SEGMENT_PARAMS,
                "capture": hd.CAPTURE_PARAMS}[kind]
        out = ["<h2>Parameters</h2><table cellspacing='0' cellpadding='6' width='100%'>"
               "<tr style='background:#232838'><th align='left'>Parameter</th><th align='left'>FFmpeg option</th>"
               "<th align='left'>What it does</th><th align='left'>Typical values</th>"
               "<th align='left'>Use case / example</th></tr>"]
        for i, (a, b, c, d, e) in enumerate(rows):
            bg = "#181b22" if i % 2 else "#1d2029"
            out.append(f"<tr style='background:{bg}'><td><b>{html.escape(a)}</b></td>"
                       f"<td><code>{html.escape(b)}</code></td><td>{html.escape(c)}</td>"
                       f"<td>{html.escape(d)}</td><td>{html.escape(e)}</td></tr>")
        out.append("</table>")
        return "".join(out)

    @Slot(str, str)
    def _set_options(self, name: str, text: str) -> None:
        if name == self._sel:
            self.t_opts.setPlainText(text)

    def _use(self) -> None:
        if self._sel:
            self.use_codec.emit(self.kind, self._sel)
            self.dismiss()


# --------------------------------------------------------------------------- FFmpeg setup dialogs
class DownloadDialog(QDialog):
    progress = Signal(str, float)
    done = Signal(bool, str)

    def __init__(self, parent: QWidget, channel: str = "stable", package: str = "auto",
                 connections: int = 8) -> None:
        super().__init__(parent)
        self.channel, self.package, self.connections = channel, package, int(connections)
        self.setWindowTitle("Downloading FFmpeg")
        self.resize(560, 380)
        self.setModal(True)
        v = QVBoxLayout(self)
        self.status = QLabel("Looking up the newest FFmpeg release…")
        self.bar = QProgressBar()
        self.bar.setRange(0, 0)
        self.log = QPlainTextEdit()
        self.log.setReadOnly(True)
        self.btn = QPushButton("Cancel")
        self.btn.clicked.connect(self._cancel)
        v.addWidget(self.status)
        v.addWidget(self.bar)
        v.addWidget(self.log, 1)
        row = QHBoxLayout()
        row.addStretch(1)
        row.addWidget(self.btn)
        v.addLayout(row)
        self._cancel_evt = threading.Event()
        self.ok = False
        self.message = ""
        self.progress.connect(self._on_progress)
        self.done.connect(self._on_done)

    def start(self) -> None:
        def work() -> None:
            try:
                ff.download(lambda m, f: self.progress.emit(m, -1.0 if f is None else float(f)), self._cancel_evt,
                            channel=self.channel, package=self.package, connections=self.connections)
                self.done.emit(True, "FFmpeg is ready.")
            except InterruptedError:
                self.done.emit(False, "Download cancelled.")
            except Exception as e:
                L.error(f"FFmpeg download failed: {e}")
                self.done.emit(False, str(e))

        threading.Thread(target=work, name="ffmpeg-download", daemon=True).start()

    def _cancel(self) -> None:
        self._cancel_evt.set()
        self.btn.setEnabled(False)
        self.status.setText("Cancelling…")

    @Slot(str, float)
    def _on_progress(self, msg: str, frac: float) -> None:
        self.status.setText(msg)
        if frac >= 0:
            self.bar.setRange(0, 1000)
            self.bar.setValue(int(frac * 1000))
        elif msg.startswith(("Checking", "Verifying", "Unpacking")):
            self.bar.setRange(0, 0)
        if not msg.startswith("Downloading"):
            self.log.appendPlainText(msg)

    @Slot(bool, str)
    def _on_done(self, ok: bool, msg: str) -> None:
        self.ok, self.message = ok, msg
        self.log.appendPlainText(msg)
        if ok:
            self.accept()
        else:
            self.bar.setRange(0, 1)
            self.btn.setText("Close")
            self.btn.setEnabled(True)
            self.btn.clicked.disconnect()
            self.btn.clicked.connect(self.reject)
            self.status.setText("Could not download FFmpeg: " + msg)


class FFmpegSetupDialog(QDialog):
    """'FFmpeg was not found' alert with the three ways to fix it."""
    ACTIONS = ("download", "choose", "path")

    def __init__(self, parent: QWidget, problem: str) -> None:
        super().__init__(parent)
        self.setWindowTitle("FFmpeg not found")
        self.setModal(True)
        self.setMinimumWidth(480)
        v = QVBoxLayout(self)
        v.setSpacing(10)
        head = QLabel("<b style='font-size:15px'>FFmpeg was not found</b>")
        v.addWidget(head)
        v.addWidget(note_label(problem, "warnbox"))
        v.addWidget(QLabel(f"Instant Replay looks for ffmpeg and ffprobe in its own <b>essentials</b> folder:<br>"
                           f"<code>{html.escape(str(core.ESSENTIALS_DIR))}</code><br><br>"
                           "Do you want to download FFmpeg now?"))
        self.combo = QComboBox()
        shrinkable(self.combo, 10)
        self.combo.addItem("Download FFmpeg now (recommended)", "download")
        self.combo.addItem("Choose the folder that contains FFmpeg…", "choose")
        self.combo.addItem("Look for FFmpeg in PATH", "path")
        v.addWidget(QLabel("What would you like to do?"))
        v.addWidget(self.combo)
        row = QHBoxLayout()
        row.addStretch(1)
        no = QPushButton("Not now")
        ok = QPushButton("Continue")
        ok.setObjectName("primary")
        no.clicked.connect(self.reject)
        ok.clicked.connect(self.accept)
        row.addWidget(no)
        row.addWidget(ok)
        v.addLayout(row)

    def action(self) -> str:
        return self.combo.currentData()
