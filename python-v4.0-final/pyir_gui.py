"""
Instant Replay - GUI (PySide6)  v3

    pip install PySide6 pyaudiowpatch psutil
    python pyir_gui.py            (pythonw pyir_gui.py runs it without a console window)

Files in the tool directory:
    pyir_gui.py pyir_core.py pyir_settings.py pyir_log.py pyir_ffmpeg.py pyir_win.py
    pyir_widgets.py pyir_overlays.py pyir_helpdata.py pyir_paths.py
Created at run time: pyir_config.json, pyir.log (+ rotated logs), essentials/, thumbnails/, clips_meta.json
"""

from __future__ import annotations

import json
import math
import os
import platform
import subprocess
import sys
import threading
import time
import zipfile
from collections import deque
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime
from pathlib import Path
from types import SimpleNamespace
from typing import Any

from pyir_log import boot_early, describe_report, export_logs_by_levels, hub
boot_early()
from PySide6.QtCore import QLockFile, QObject, Qt, QTimer, Signal, Slot, QtMsgType, qInstallMessageHandler
from PySide6.QtGui import (QAction, QColor, QFont, QFontDatabase, QKeySequence, QPalette, QPixmap, QTextCharFormat,
                           QTextCursor)
from PySide6.QtWidgets import (QApplication, QCheckBox, QComboBox, QFileDialog, QFrame, QGridLayout, QHBoxLayout, QToolButton, QLabel,
                               QLineEdit, QMainWindow, QMenu, QMessageBox, QPlainTextEdit, QPushButton,
                               QSystemTrayIcon, QTabWidget, QVBoxLayout, QWidget)

_T0 = time.perf_counter()          # start-up stopwatch (logged as "startup: ..." milestones)
import pyir_core as core
import pyir_ffmpeg as ff
import pyir_resources as rs
import pyir_win as win
from pyir_hotkeys import HotkeyManager
from pyir_overlays import ClipToast, Dashboard
from pyir_widgets import (C_ACCENT, C_BG, C_ERR, C_MUTED, C_OK, C_TEXT, C_WARN, STYLE, CodecCombo, CommandEditor,
                          DownloadDialog, EditableParamCombo, FFmpegSetupDialog, HelpPanel, HotkeyEdit,
                          LogLevelExportPopup, LogViewFilterPopup, PathEdit, ProcessListEditor,
                          ProfileManagerWidget, ReflowWidget, ResponsiveScroll, SettingsForm, _ParamPopupList,
                          group, guard_wheel, hbox_row, kb_to_qt, label_for, make_icon, make_tray_icon,
                          app_icon, note_label, open_path, shrinkable)

L = hub.logger("gui")


# =========================================================================== Media Metrics tab
class MediaTab(QWidget):
    selftest_requested = Signal()
    help_requested = Signal(str)
    test_requested = Signal(str)

    def __init__(self, form: SettingsForm, get_all) -> None:
        super().__init__()
        self.form, self.get_all = form, get_all
        self._last_cfg: dict | None = None
        self._in_refresh = False
        lay = QVBoxLayout(self)
        lay.setContentsMargins(6, 6, 6, 6)

        g_cap, f_cap = group("Screen capture")
        cw = form.make("capture")
        self.btn_cap_help = QToolButton()
        self.btn_cap_help.setObjectName("help")
        self.btn_cap_help.setText("?")
        self.btn_cap_help.setToolTip("Show the capture engine reference: ddagrab, gfxcapture, gdigrab and the test "
                                     "pattern with explanations, parameters and examples")
        self.btn_cap_help.clicked.connect(lambda: self.help_requested.emit("capture"))
        f_cap.addRow(label_for("capture") + ":", hbox_row(cw, self.btn_cap_help, stretch_first=True))
        for k in ("capture_window", "monitor", "region", "draw_mouse", "fps", "resolution"):
            form.row(f_cap, k)
        self.cap_note = note_label("", "infobox")
        f_cap.addRow(self.cap_note)
        self.btn_test = QPushButton("Test capture now (3 s)")
        self.btn_test.setToolTip("Captures a few frames with these settings and checks whether the picture "
                                 "is black or frozen - run it while the game is in front")
        self.btn_test.clicked.connect(self.selftest_requested)
        f_cap.addRow(self.btn_test)

        g_res, f_res = group("Capture recovery (fullscreen games, resolution changes)")
        for k in ("capture_retry", "capture_retry_max", "capture_stall_seconds"):
            form.row(f_res, k)
        f_res.addRow(note_label("When the screen capture dies (FFmpeg stays alive but stops getting frames, as "
                                "happens when a fullscreen game changes the display mode) the capture is restarted "
                                "automatically and the rolling buffer is kept."))

        g_vid, f_vid = group("Video encoding")
        self.cc_video = CodecCombo("video")
        form.register("video_encoder", self.cc_video, self.cc_video.value, self.cc_video.set_value,
                      self.cc_video.changed)
        self.cc_video.help_requested.connect(lambda: self.help_requested.emit("video"))
        f_vid.addRow(label_for("video_encoder") + ":", self.cc_video)
        for k in ("rate_control", "video_bitrate", "max_bitrate", "quality", "preset", "tune", "profile",
                  "zero_copy", "extra_video_args"):
            form.row(f_vid, k)
        self.cc_seg = CodecCombo("segment")
        form.register("segment_format", self.cc_seg, self.cc_seg.value, self.cc_seg.set_value, self.cc_seg.changed)
        self.cc_seg.help_requested.connect(lambda: self.help_requested.emit("segment"))
        f_vid.addRow(label_for("segment_format") + ":", self.cc_seg)
        self.btn_test_all = QPushButton("Test video + audio + segment codecs together")
        self.btn_test_all.setToolTip("Runs the three tests one after the other and shows one report")
        self.btn_test_all.clicked.connect(lambda: self.test_requested.emit("all"))
        f_vid.addRow(self.btn_test_all)
        self.cc_video.test_requested.connect(lambda: self.test_requested.emit("video"))
        self.cc_seg.test_requested.connect(lambda: self.test_requested.emit("segment"))

        g_aud, f_aud = group("Audio encoding")
        self.audio_group = g_aud
        self.cc_audio = CodecCombo("audio")
        form.register("audio_codec", self.cc_audio, self.cc_audio.value, self.cc_audio.set_value,
                      self.cc_audio.changed)
        self.cc_audio.help_requested.connect(lambda: self.help_requested.emit("audio"))
        self.cc_audio.test_requested.connect(lambda: self.test_requested.emit("audio"))
        f_aud.addRow(label_for("audio_codec") + ":", self.cc_audio)
        for k in ("audio_bitrate", "audio_sample_rate", "audio_channels", "audio_gain_db", "audio_offset_ms",
                  "extra_audio_args"):
            form.row(f_aud, k)
        self.audio_note = note_label("Audio is off: choose an audio source in System Settings.")
        self.audio_note.setVisible(False)
        f_aud.addRow(self.audio_note)
        self.audio_warn = note_label("", "warnbox")
        self.audio_warn.setVisible(False)
        f_aud.addRow(self.audio_warn)

        g_out, f_out = group("Buffer and clip output")
        for k in ("buffer_seconds", "clip_seconds", "buffer_mode"):
            form.row(f_out, k)
        # Ring buffer container with Test and '?' Help buttons matching Video / Audio / Segment
        self.cc_ring = CodecCombo("ring")
        self.cc_ring.set_catalog([
            ("mpegts", "MPEG Transport Stream — recommended zero-header circular ring stream", False),
            ("matroska", "Matroska (.mkv) — universal container supporting AV1, VP9, FLAC, raw PCM", False),
            ("nut", "FFmpeg NUT — low-overhead universal stream container", False),
            ("mp4", "Fragmented MP4 — ISO Base Media stream with empty_moov+frag_keyframe", False),
        ])
        form.register("ring_format", self.cc_ring, self.cc_ring.value, self.cc_ring.set_value, self.cc_ring.changed)
        self.cc_ring.help_requested.connect(lambda: self.help_requested.emit("ring"))
        self.cc_ring.test_requested.connect(lambda: self.test_requested.emit("ring"))
        f_out.addRow(label_for("ring_format") + ":", self.cc_ring)
        for k in ("keyframe_seconds", "ring_storage", "ring_size_mb"):
            form.row(f_out, k)
        self.ring_note = note_label("", "infobox")
        f_out.addRow(self.ring_note)
        for k in ("save_seconds", "container", "clip_video_codec", "clip_faststart", "clip_audio", "filename_template",
                  "filename_include_window", "embed_metadata", "clip_retention_count", "clip_retention_gb",
                  "notify_sound"):
            form.row(f_out, k)
        f_out.addRow(note_label("File name tokens: {process} (program that had the focus when you saved), "
                                "{window} (its window title) and any strftime code such as %Y-%m-%d_%H-%M-%S."))

        g_cmd = QFrame()
        self.g_cmd = g_cmd
        v = QVBoxLayout(g_cmd)
        v.setContentsMargins(0, 0, 0, 0)
        v.setSpacing(10)
        title = QLabel("<b>FFmpeg commands</b>")
        v.addWidget(title)
        v.addWidget(note_label("These are the exact commands the tool runs. Use <i>Edit command</i> to change "
                               "them. Values that change from run to run are written as {placeholders}."))
        self.ed_rec = CommandEditor(
            "1) Recording command (segment muxer, runs continuously)",
            "Captures the screen and audio and writes the continuous ring stream or 5-second segments.",
            "{ffmpeg} {segment_dir} {segment_wrap} {segment_start} {ts_offset} {pcm_rate} {pcm_channels}")
        self.ed_save = CommandEditor(
            "2) Save command (concatenation, runs when you press the save hotkey)",
            "The tool first joins the buffered segments byte-for-byte (not an FFmpeg command), then runs this "
            "command to turn the joined stream into the final clip.",
            "{ffmpeg} {input} {output} {trim} {metadata}")
        form.register("record_cmd_override", self.ed_rec, self.ed_rec.override, self.ed_rec.set_override,
                      self.ed_rec.changed)
        form.register("save_cmd_override", self.ed_save, self.ed_save.override, self.ed_save.set_override,
                      self.ed_save.changed)
        self.ed_rec.apply_to_gui.connect(lambda txt: self._apply_cmd_to_gui(txt, "record"))
        self.ed_save.apply_to_gui.connect(lambda txt: self._apply_cmd_to_gui(txt, "save"))
        v.addWidget(self.ed_rec)
        v.addWidget(self.ed_save)
        v.addStretch(0)

        # Pre-populate default encoder catalogues so dropdowns work immediately even before background probe completes
        self.cc_video.set_catalog([
            ("h264_nvenc", "NVIDIA NVENC H.264 encoder", True),
            ("hevc_nvenc", "NVIDIA NVENC HEVC encoder", True),
            ("av1_nvenc", "NVIDIA NVENC AV1 encoder", True),
            ("h264_amf", "AMD AMF H.264 encoder", True),
            ("hevc_amf", "AMD AMF HEVC encoder", True),
            ("av1_amf", "AMD AMF AV1 encoder", True),
            ("h264_qsv", "Intel QuickSync H.264 encoder", True),
            ("hevc_qsv", "Intel QuickSync HEVC encoder", True),
            ("av1_qsv", "Intel QuickSync AV1 encoder", True),
            ("libx264", "x264 H.264 software encoder", False),
            ("libx265", "x265 HEVC software encoder", False),
            ("libsvtav1", "SVT-AV1 software encoder", False),
            ("libvpx-vp9", "VP9 software encoder", False),
            ("mpeg4", "MPEG-4 Part 2 encoder", False),
            ("mpeg2video", "MPEG-2 video encoder", False),
            ("prores_ks", "Apple ProRes encoder", False),
            ("ffv1", "FFV1 lossless encoder", False),
        ])
        self.cc_audio.set_catalog([
            ("aac", "AAC (Advanced Audio Coding)", False),
            ("s302m", "SMPTE 302M uncompressed PCM carrier for MPEG-TS (48 kHz)", False),
            ("libmp3lame", "MP3 (MPEG audio layer 3)", False),
            ("ac3", "ATSC A/52A (AC-3 / Dolby Digital)", False),
            ("eac3", "ATSC A/52 E-AC-3 (Dolby Digital Plus)", False),
            ("libopus", "Opus interactive audio codec", False),
            ("mp2", "MP2 (MPEG audio layer 2)", False),
            ("flac", "FLAC (Free Lossless Audio Codec)", False),
            ("pcm_s16le", "PCM signed 16-bit little-endian (MKV/MOV/NUT/AVI)", False),
            ("pcm_s24le", "PCM signed 24-bit little-endian (MKV/MOV/NUT)", False),
            ("alac", "ALAC (Apple Lossless Audio Codec)", False),
            ("libvorbis", "Vorbis audio codec", False),
        ])
        self.cc_seg.set_catalog([
            ("mpegts", "MPEG-TS (MPEG-2 Transport Stream)", False),
            ("matroska", "Matroska (.mkv)", False),
            ("mp4", "MP4 (MPEG-4 Part 14)", False),
            ("nut", "NUT format", False),
            ("mov", "QuickTime / MOV", False),
            ("webm", "WebM", False),
            ("flv", "FLV (Flash Video)", False),
            ("avi", "AVI (Audio Video Interleaved)", False),
            ("mpeg", "MPEG-1 Systems / MPEG program stream", False),
            ("ogg", "Ogg", False),
            ("asf", "ASF (Advanced / Active Streaming Format)", False),
        ])

        self.scroll = ResponsiveScroll([g_cap, g_res, g_vid, g_aud, g_out, g_cmd], 520)
        lay.addWidget(self.scroll)
        form.changed.connect(self.refresh)

    def set_catalog(self, cat: dict) -> None:
        if cat.get("video"):
            self.cc_video.set_catalog(cat["video"])
        if cat.get("audio"):
            self.cc_audio.set_catalog(cat["audio"])
        if cat.get("segment"):
            self.cc_seg.set_catalog(cat["segment"])
        self.refresh()

    def show_test_results(self, results: dict) -> None:
        combos = {"video": self.cc_video, "audio": self.cc_audio, "segment": self.cc_seg, "ring": self.cc_ring}
        for kind, r in results.items():
            cc = combos.get(kind)
            if cc is None:
                continue
            text = ("– " if r.get("skipped") else "✔ " if r["ok"] else "✖ ") + r["summary"] + ("\n" + "\n".join(r["lines"]) if r["lines"] else "")
            cc.show_result(r["ok"], text)
            cc.note.setToolTip((r.get("command") or "") + ("\n\n" + r["stderr"] if r.get("stderr") else ""))
            cc.btn_test.setEnabled(True)
        self.btn_test_all.setEnabled(True)

    def testing(self, kinds: list[str]) -> None:
        combos = {"video": self.cc_video, "audio": self.cc_audio, "segment": self.cc_seg, "ring": self.cc_ring}
        for k in kinds:
            if k in combos:
                combos[k].btn_test.setEnabled(False)
                combos[k].show_result(True, "Testing …")
        self.btn_test_all.setEnabled(False)

    def _sync_overrides(self, old: dict, new: dict) -> int:
        """The GUI always wins: carry a GUI change into a hand-edited command. Returns how many commands changed."""
        n = 0
        for ed, tmpl in ((self.ed_rec, core.record_template), (self.ed_save, core.save_template)):
            ov = ed.override()
            if not ov:
                continue
            try:
                a, b = ff.split_cmdline(tmpl(old)), ff.split_cmdline(tmpl(new))
            except Exception:
                return -1                                  # values are not valid right now: try again later
            if a == b:
                continue
            text = ff.join_cmdline(ff.patch_tokens(ff.split_cmdline(ov), a, b))
            if text != ov:
                ed.replace_override(text, "GUI settings changed - the matching values in this custom command were updated")
                n += 1
        return n

    def _apply_cmd_to_gui(self, cmd_text: str, kind: str) -> None:
        """
        Parse manual FFmpeg command edits, enforce container/codec/parameter compatibility,
        auto-revert any invalid parameter in the command line, and sync valid settings to the GUI.
        """
        cur_cfg = self.get_all()
        sanitized_cmd, updates, reversions = ff.enforce_and_parse_cmdline(cmd_text, cur_cfg, kind)
        applied = []
        for k, val in updates.items():
            if k in self.form.w:
                try:
                    self.form.set_value(k, val)
                    applied.append(f"{k}={val}")
                except Exception:
                    pass
        target_ed = self.ed_rec if kind == "record" else self.ed_save
        if reversions:
            # If the user was editing a custom override, replace the invalid parameter inside the command text immediately
            if target_ed.override():
                target_ed.replace_override(sanitized_cmd)
            else:
                target_ed.text.blockSignals(True)
                target_ed.text.setPlainText(sanitized_cmd)
                target_ed.text.blockSignals(False)
                target_ed._auto_fit_height()
        self.form.changed.emit()
        if reversions:
            msg = "⇄ Reverted unsupported CLI parameter(s): " + " ; ".join(reversions)
            if applied:
                msg += "  |  Synced: " + ", ".join(applied)
            target_ed.notice.setText(msg)
            target_ed.notice.setVisible(True)
            QTimer.singleShot(8000, lambda: target_ed.notice.setVisible(False))
        elif applied:
            target_ed.notice.setText("⇄ Applied to GUI: " + ", ".join(applied))
            target_ed.notice.setVisible(True)
            QTimer.singleShot(5000, lambda: target_ed.notice.setVisible(False))

    def set_capture_note(self, text: str) -> None:
        self.cap_note.setText(text)

    def _enforce_gui_compatibility(self, cfg: dict[str, Any]) -> bool:
        """
        Grey out incompatible codecs, containers, sample rates, channels, and bitrates in the GUI dropdowns,
        and coerce any incompatible selection to a valid option. Returns True if any value was coerced.
        """
        f = self.form
        changed_any = False
        ring = core.effective_mode(cfg) == "ring"
        active_fmt = (cfg["ring_format"] if ring else cfg["segment_format"]).strip().lower()

        # 1. Filter video & audio encoder dropdowns for the active container
        prev_v, prev_a = self.cc_video.value(), self.cc_audio.value()
        self.cc_video.set_container_filter(active_fmt)
        self.cc_audio.set_container_filter(active_fmt)
        if self.cc_video.value() != prev_v:
            cfg["video_encoder"] = self.cc_video.value()
            changed_any = True
        if self.cc_audio.value() != prev_a:
            cfg["audio_codec"] = self.cc_audio.value()
            changed_any = True

        # 2. Filter audio sample rate (-ar), channels (-ac), and bitrate (-b:a) for the active audio codec & container
        a_codec = cfg["audio_codec"]
        allowed_rates = ff.allowed_audio_sample_rates(a_codec, active_fmt)
        w_sr = f.w.get("audio_sample_rate")
        if isinstance(w_sr, EditableParamCombo):
            w_sr.set_allowed_values(allowed_rates, f"Not supported by {a_codec} in {active_fmt}")
            if cfg["audio_sample_rate"] not in allowed_rates:
                valid_sr = 48000 if 48000 in allowed_rates else allowed_rates[-1]
                f.set_value("audio_sample_rate", valid_sr)
                cfg["audio_sample_rate"] = valid_sr
                changed_any = True

        allowed_chs = ff.allowed_audio_channels(a_codec, active_fmt)
        w_ch = f.w.get("audio_channels")
        if isinstance(w_ch, EditableParamCombo):
            w_ch.set_allowed_values(allowed_chs, f"Not supported by {a_codec}")
            if cfg["audio_channels"] not in allowed_chs:
                valid_ch = 2 if 2 in allowed_chs else allowed_chs[0]
                f.set_value("audio_channels", valid_ch)
                cfg["audio_channels"] = valid_ch
                changed_any = True

        supports_br = ff.audio_supports_bitrate(a_codec, active_fmt)
        if "audio_bitrate" in f.w:
            f.w["audio_bitrate"].setEnabled(supports_br)

        return changed_any

    def refresh(self) -> None:
        if self._in_refresh:
            return
        self._in_refresh = True
        try:
            f = self.form
            cfg = self.get_all()
            if self._enforce_gui_compatibility(cfg):
                cfg = self.get_all()
            if self._last_cfg is not None:
                r = self._sync_overrides(self._last_cfg, cfg)
                if r > 0:
                    cfg = self.get_all()
                if r >= 0:
                    self._last_cfg = dict(cfg)
            else:
                self._last_cfg = dict(cfg)
            rc, cap, enc = cfg["rate_control"], cfg["capture"], cfg["video_encoder"]
            f.w["video_bitrate"].setEnabled(rc in ("cbr", "vbr"))
            f.w["max_bitrate"].setEnabled(rc == "vbr")
            f.w["quality"].setEnabled(rc == "cq")
            f.w["monitor"].setEnabled(cap in ("ddagrab", "gfxcapture") and not (cap == "gfxcapture" and cfg["capture_window"]))
            f.w["capture_window"].setEnabled(cap == "gfxcapture")
            f.w["region"].setEnabled(cap == "gdigrab")
            f.w["zero_copy"].setEnabled(cap in ("ddagrab", "gfxcapture") and "nvenc" in enc)
            f.w["capture_retry_max"].setEnabled(cfg["capture_retry"])
            ring = core.effective_mode(cfg) == "ring"
            for k in ("keyframe_seconds", "ring_storage", "ring_size_mb", "ring_format"):
                if k in f.w:
                    f.w[k].setEnabled(ring)
            self.cc_ring.btn_test.setEnabled(ring)
            self.cc_seg.setEnabled(not ring)
            self.cc_seg.btn_test.setEnabled(not ring)
            was_save_vis = self.ed_save.isVisible()
            self.ed_save.setVisible(not ring)
            cap_mb = core.ring_capacity_bytes(cfg) / 1048576
            if cfg["buffer_mode"] == "ring" and not ring:
                self.ring_note.setText("A custom recording command that does not write to pipe:1 is active, so the "
                                       "classic segment buffer is used. Press Reset in the command box to go back to the ring.")
            elif ring:
                rfmt_up = (cfg.get("ring_format") or "mpegts").upper()
                self.ring_note.setText(
                    f"Circular buffer: ONE continuous {rfmt_up} stream in a ring of about {cap_mb:.0f} MB "
                    f"({'RAM' if cfg['ring_storage'] == 'memory' else 'file in the buffer folder'}). The oldest data is "
                    f"released bit by bit as new data arrives (never in 5-second jumps), so the last {cfg['buffer_seconds']} s "
                    f"are always there, plus at most {cfg['keyframe_seconds']:g} s of lead-in because a clip must start on a "
                    "keyframe. Clips are streamed straight into FFmpeg: no joining, no probing - saving is instant.")
            else:
                self.ring_note.setText("Classic mode: 5-second segment files that are overwritten one by one (the "
                                       "buffer jumps by 5 s each time). Needed only for segment containers.")
            self.audio_group.setEnabled(cfg["audio_source"] != "none")
            self.audio_note.setVisible(cfg["audio_source"] == "none")
            self.audio_warn.setVisible(False)
            warn = core.command_warnings(cfg)
            try:
                self.ed_rec.set_context(core.record_template(cfg), core.record_preview(cfg), warn)
                self.ed_save.set_context(core.save_template(cfg), core.save_preview(cfg), [])
            except Exception as e:
                self.ed_rec.set_context("", f"(cannot build the command yet: {e})", [])
            self.ed_rec._auto_fit_height()
            self.ed_save._auto_fit_height()
            if was_save_vis != (not ring) or hasattr(self, "scroll"):
                self.scroll.inner.refresh_geometries()
        finally:
            self._in_refresh = False


# =========================================================================== System Settings tab
class SystemTab(QWidget):
    scan_done = Signal(object, object)
    ffmpeg_setup_requested = Signal()
    ffmpeg_update_requested = Signal()
    verify_requested = Signal()
    preview_toast = Signal()
    preview_status = Signal()
    preview_dash = Signal()

    gpus_done = Signal(object)

    def __init__(self, form: SettingsForm, get_cfg, get_all=None) -> None:
        super().__init__()
        self.form, self.get_cfg = form, get_cfg
        self.get_all = get_all or get_cfg
        self.gpus_done.connect(self._on_gpus)
        self.scan_done.connect(self._on_scan)
        self._scanning = False

        g1, f1 = group("Behaviour & Cyberpunk 2077 2.5D HUD Graphics")
        for k in ("record_on_launch", "close_to_tray", "start_minimized", "start_with_windows",
                  "tray_notifications", "tray_animation", "tray_anim_period_ms",
                  "gui_accent_color", "tray_icon_color", "gfx_aa_mode", "gfx_aniso_level",
                  "gfx_hud_tilt", "gfx_chromatic_aberration", "gfx_scanlines"):
            form.row(f1, k)

        g2, f2 = group("Hotkeys")
        for key in ("hotkey", "toggle_hotkey", "dashboard_hotkey"):
            he = HotkeyEdit()
            form.register(key, he, he.value, he.set_value, he.changed)
            f2.addRow(label_for(key) + ":", he)
        f2.addRow(note_label("Click a box and press the combination. Hotkeys are registered with Windows itself; "
                             "a combination that another program already uses is refused."))

        g3, f3 = group("FFmpeg location")
        form.row(f3, "ffmpeg_source")
        pe = PathEdit("dir", "folder with ffmpeg and ffprobe")
        form.register("ffmpeg_dir", pe, pe.value, pe.set_value, pe.changed)
        f3.addRow(label_for("ffmpeg_dir") + ":", pe)
        self.ff_status = note_label("")
        f3.addRow(self.ff_status)
        b = QPushButton("Download / locate FFmpeg…")
        b.clicked.connect(self.ffmpeg_setup_requested)
        bu = QPushButton("Check for a newer FFmpeg…")
        bu.clicked.connect(self.ffmpeg_update_requested)
        f3.addRow(hbox_row(b, bu, stretch_first=False))
        form.row(f3, "ffmpeg_channel")
        form.row(f3, "ffmpeg_package")
        self.pkg_note = note_label("", "infobox")
        f3.addRow(self.pkg_note)
        form.row(f3, "ffmpeg_connections")
        f3.addRow(note_label(
            "Use case: the download (100-200 MB) is split into parallel pieces so a fast line is filled completely. "
            "1 = a single stream (slowest, most compatible); 4-8 suits most home connections (default 8); 12-16 for "
            "very fast fibre.\nWarning: above about 16 it rarely helps, and servers (GitHub, gyan.dev) may throttle "
            "or briefly block clients that open many connections; weak routers and VPNs can become unstable. If a "
            "download fails or stalls, lower this to 4 or 1.", "warnbox"))
        form.row(f3, "ffmpeg_check_updates")
        form.row(f3, "loglevel")
        form.row(f3, "ffmpeg_report")
        form.row(f3, "stats_interval")

        g4, f4 = group("Audio device")
        form.row(f4, "audio_source")
        self.dev_combo = QComboBox()
        shrinkable(self.dev_combo, 12)
        guard_wheel(self.dev_combo)
        self.dev_combo.addItem("Follow the Windows default output device", "")
        form.register("audio_device", self.dev_combo, lambda: self.dev_combo.currentData() or "",
                      self._set_device, self.dev_combo.currentIndexChanged)
        self.btn_scan = QPushButton("Rescan")
        self.btn_scan.clicked.connect(self.scan_devices)
        f4.addRow("Output device:", hbox_row(self.dev_combo, self.btn_scan, stretch_first=True))
        self.dev_info = note_label("")
        f4.addRow(self.dev_info)
        form.row(f4, "follow_default_audio")
        form.row(f4, "audio_follow_interval")
        self.dshow_combo = QComboBox()
        self.dshow_combo.setEditable(True)
        shrinkable(self.dshow_combo, 12)
        guard_wheel(self.dshow_combo)
        form.register("dshow_device", self.dshow_combo, lambda: self.dshow_combo.currentText().strip(),
                      lambda v: (self.dshow_combo.blockSignals(True), self.dshow_combo.setEditText(v),
                                 self.dshow_combo.blockSignals(False)), self.dshow_combo.editTextChanged)
        f4.addRow("DirectShow device:", self.dshow_combo)

        g5, f5 = group("Pop-up control (clip saved + recording on / off)")
        f5.addRow(note_label("Position, size, colours and animation below apply to EVERY pop-up. The dashboard has "
                             "its own animation in the next group.", "infobox"))
        for k in ("notifier_enabled", "notifier_thumbnail", "notifier_show_process", "notifier_position",
                  "notifier_x", "notifier_y", "notifier_margin", "notifier_monitor", "notifier_duration",
                  "notifier_opacity", "notifier_scale", "notifier_corner_radius", "notifier_accent",
                  "notifier_animation", "notifier_roll_edge", "notifier_fade_in_ms", "notifier_fade_out_ms",
                  "notifier_click_action", "save_popup_start", "toggle_popup", "toggle_popup_duration"):
            form.row(f5, k)
        self.screens_info = note_label("")
        f5.addRow(self.screens_info)
        bt = QPushButton("Preview clip pop-up")
        bt.clicked.connect(self.preview_toast)
        bt2 = QPushButton("Preview on / off pop-up")
        bt2.clicked.connect(self.preview_status)
        f5.addRow(hbox_row(bt, bt2, stretch_first=False))

        g6, f6 = group("Dashboard overlay (Universal Video Player)")
        for k in ("dashboard_monitor", "dashboard_opacity", "dashboard_bg_color", "dashboard_accent_color",
                  "dashboard_fade_in_ms", "dashboard_fade_out_ms", "dashboard_thumb_size", "dashboard_sort",
                  "dashboard_volume", "player_backend", "dashboard_external_fallback"):
            form.row(f6, k)
        f6.addRow(note_label("Player backend: leave on auto. If clips do not play inside the dashboard, try "
                             "'windows' (Windows Media Foundation) or 'ffmpeg' and restart the program. When a clip "
                             "cannot be opened the dashboard retries through a stream and then through a compatible "
                             "preview copy before it falls back to the default player."))
        bd = QPushButton("Preview dashboard")
        bd.clicked.connect(self.preview_dash)
        f6.addRow(bd)

        g7, f7 = group("Overlays over fullscreen games")
        form.row(f7, "overlay_fullscreen_mode")
        form.row(f7, "dashboard_capture_keys")
        f7.addRow(note_label("Both overlays are created so that clicking them can never take the focus away from a "
                             "game. A window that cannot take the focus cannot receive keystrokes, so over a "
                             "fullscreen game the dashboard is controlled with global keys (Esc, arrows, Enter, "
                             "Space). Whether the MOUSE reaches the dashboard depends on the game: many games "
                             "re-centre the cursor every frame. 'Fullscreen Windowed' mode avoids all of this.",
                             "infobox"))

        g8, f8 = group("Process Profiling & Per-Game Colors (replaces standalone Automatic Mode)")
        form.row(f8, "auto_mode")
        f8.addRow(note_label("Define per-process profiles with custom Buffer Size, Clip Size, Auto-Record toggle, and "
                             "per-application GUI / Dashboard / Pop-up / Tray colors.", "infobox"))
        self.prof_mgr = ProfileManagerWidget()
        form.register("process_profiles", self.prof_mgr, self.prof_mgr.value, self.prof_mgr.set_value,
                      self.prof_mgr.changed)
        f8.addRow(self.prof_mgr)
        self.proc_edit = ProcessListEditor()
        form.register("auto_processes", self.proc_edit, self.proc_edit.value, self.proc_edit.set_value,
                      self.proc_edit.changed)
        self.proc_edit.setVisible(False)
        for k in ("auto_start_delay", "auto_stop_delay", "auto_poll_interval"):
            form.row(f8, k)

        g_res, f_res = group("Resources (what this program may use)")
        f_res.addRow(note_label("Everything here is optional. The defaults leave Windows in charge. Change one thing "
                                "at a time and watch the speed / dropped frames in the header.", "infobox"))
        self.res_info = note_label("")
        f_res.addRow(self.res_info)
        for k in ("proc_priority", "ffmpeg_priority"):
            form.row(f_res, k)
        f_res.addRow(note_label(
            "CPU priority. Use case: raise FFmpeg to 'above normal' if you see dropped frames while gaming; lower this "
            "program to 'below normal' if the game stutters. Warning: 'high' can starve the game when the CPU is fully "
            "loaded, and 'idle' / 'below normal' for FFmpeg causes dropped frames. Normal is right for most PCs.",
            "warnbox"))
        for k in ("cpu_affinity", "ffmpeg_affinity"):
            form.row(f_res, k)
        f_res.addRow(note_label(
            "CPU cores. Use case: keep the recorder off the cores the game uses (game on 0-5, recorder on 6-7). Format: "
            "0-3 or 0,2,4-5; empty = all cores. Warning: too few cores make the encoder fall below real time (speed "
            "under 1.0x). Applies to a running recording at once.", "warnbox"))
        for k in ("encoder_threads", "filter_threads", "background_threads", "low_io_priority"):
            form.row(f_res, k)
        f_res.addRow(note_label(
            "Threads. Use case: limit the CPU threads of software encoders (x264 / x265) and filters; NVENC / AMF hardly "
            "use them. Warning: 0 = automatic is best unless the game needs the cores; too low and the encoder cannot "
            "keep up. Worker threads (thumbnails, file work) and low disk priority apply after a restart / at once. "
            "Low disk priority keeps the game's disk access first but can slow saving a clip on a busy disk.",
            "warnbox"))
        for k in ("ring_storage", "ram_limit_mb", "trim_memory_in_tray"):
            if k == "ring_storage":
                continue
            form.row(f_res, k)
        f_res.addRow(note_label(
            "Memory. Use case: choose 'memory' for the circular buffer (Media Metrics) to keep it in RAM: no disk writes "
            "while recording and clips are read from memory. This limit caps the RAM the ring may use. Warning: a 5-minute "
            "buffer at 12 Mbit/s needs about 0.8 GB, higher bitrates or longer buffers several GB; if the limit or the "
            "free RAM is too small the ring is kept on disk instead. 'Release memory in the tray' returns idle memory "
            "of this program to Windows while the window is hidden.", "warnbox"))
        form.row(f_res, "gpu_encoder_index")
        self.btn_gpus = QPushButton("Detect GPUs")
        self.btn_gpus.clicked.connect(self.detect_gpus)
        f_res.addRow(self.btn_gpus)
        self.gpu_info = note_label("")
        f_res.addRow(self.gpu_info)
        f_res.addRow(note_label(
            "GPU. Use case: on a PC with two NVIDIA cards, let the one that is not rendering the game do the encoding. "
            "Only NVENC takes this index (AMD / Intel encoders use the GPU Windows assigns). Warning: a wrong index "
            "makes FFmpeg fail to start - use the Test button next to the video codec after changing it.", "warnbox"))

        g9, f9 = group("Folders")
        for key, ph in (("work_dir", "<tool directory>/Instant Replay"), ("segment_dir", "<working folder>/Ring Buffer (or Segments)"),
                        ("clip_dir", "<working folder>/Clips")):
            p = PathEdit("dir", ph)
            form.register(key, p, p.value, p.set_value, p.changed)
            f9.addRow(label_for(key) + ":", p)

        g10, f10 = group("Logging")
        form.row(f10, "log_level")
        f10.addRow(note_label("⚠ Changing the logging level discards the CURRENT log file and starts a new log from "
                              "scratch the moment you save. This is not the filter dropdown in the Logs and Console "
                              "tab, which only changes what is displayed.", "warnbox"))
        for k in ("log_max_size_mb", "log_backups", "log_compress", "log_rotate_on_start", "log_integrity",
                  "log_fsync_seconds"):
            form.row(f10, k)
        self.log_status = note_label("")
        f10.addRow(self.log_status)
        bv, bo = QPushButton("Verify log integrity"), QPushButton("Open tool folder")
        bv.clicked.connect(self.verify_requested)
        bo.clicked.connect(lambda: open_path(core.APP_DIR))
        f10.addRow(hbox_row(bv, bo, stretch_first=False))
        f10.addRow("Config file:", self._path_label(core.CONFIG_PATH))
        f10.addRow("Log file:", self._path_label(core.LOG_PATH))

        outer = QVBoxLayout(self)
        outer.setContentsMargins(6, 6, 6, 6)
        self.scroll = ResponsiveScroll([g1, g_res, g2, g3, g4, g5, g6, g7, g8, g9, g10], 520)
        outer.addWidget(self.scroll)
        form.w["ffmpeg_package"].currentIndexChanged.connect(self._pkg_note)
        self._pkg_note()
        for k in ("audio_source", "follow_default_audio", "notifier_position", "ffmpeg_source", "notifier_animation"):
            w = form.w[k]
            (w.currentIndexChanged if hasattr(w, "currentIndexChanged") else w.toggled).connect(self._update_enabled)
        self.dev_combo.currentIndexChanged.connect(self._update_enabled)
        self._fill_screens()

    @staticmethod
    def _path_label(p: Path) -> QLabel:
        return note_label(str(p))

    PKG_TEXT = {
        "auto": "auto - the best build for the chosen channel. Use it unless you need something specific.",
        "essentials": "essentials (gyan.dev, stable channel) - small download (about 30 MB); has NVENC / AMF / QSV, "
                      "x264 / x265 and the capture filters. Use it for a quick, light install. Warning: some rarely "
                      "used libraries (extra AV1 / VP9 encoders, special filters) are left out.",
        "full": "full (gyan.dev, stable channel) - every library, about 100 MB. Use it if you want every encoder "
                "(libsvtav1, libaom, VP9 ...) or extra filters. Warning: bigger download and bigger ffmpeg.exe; not "
                "needed to record with NVENC / H.264.",
        "gpl": "gpl (BtbN) - static build with all codecs including the GPL ones; works on both channels. Use it for "
               "the newest master build. Warning: GPL licence - fine for personal use, redistributing it carries "
               "obligations.",
        "lgpl": "lgpl (BtbN) - no GPL-only libraries, so NO libx264 / libx265 (hardware encoders NVENC / AMF / QSV "
                "still work). Use it if you must avoid GPL code. Warning: if your video codec is libx264 recording "
                "will fail with this package.",
    }

    def _pkg_note(self) -> None:
        pk = self.form.value("ffmpeg_package")
        txt = self.PKG_TEXT.get(pk, "")
        if self.form.value("ffmpeg_channel") == "master" and pk in ("essentials", "full"):
            txt += "\nThe master channel has no essentials / full builds (gyan.dev git builds are 7z): choose gpl or lgpl."
        self.pkg_note.setText(txt)

    def detect_gpus(self) -> None:
        self.btn_gpus.setEnabled(False)
        self.gpu_info.setText("Looking for NVIDIA GPUs …")
        threading.Thread(target=lambda: self.gpus_done.emit(rs.list_gpus(True)), name="gpu-scan", daemon=True).start()

    @Slot(object)
    def _on_gpus(self, gpus: list) -> None:
        self.btn_gpus.setEnabled(True)
        self.gpu_info.setText("\n".join(gpus) if gpus else "No NVIDIA GPU found (nvidia-smi is missing or reports "
                                                         "none). The index only matters for NVENC.")

    def refresh_info(self) -> None:
        try:
            cfg = self.get_all()
            cap = core.ring_capacity_bytes(cfg) / 1048576
            ram = rs.total_ram_mb()
            self.res_info.setText(f"This PC: {os.cpu_count()} logical cores, {ram / 1024:.1f} GB RAM ({rs.free_ram_mb() / 1024:.1f} GB "
                                  f"free). Circular buffer with the current settings: about {cap:.0f} MB "
                                  f"({'in RAM' if cfg['ring_storage'] == 'memory' else 'on disk'}).")
        except Exception:
            pass

    def _fill_screens(self) -> None:
        from PySide6.QtGui import QGuiApplication
        parts = []
        for i, s in enumerate(QGuiApplication.screens()):
            g = s.geometry()
            parts.append(f"{i}: {g.width()}x{g.height()} at ({g.x()}, {g.y()})"
                         + (" [primary]" if s == QGuiApplication.primaryScreen() else ""))
        self.screens_info.setText("Screens: " + "  |  ".join(parts))

    def _update_enabled(self) -> None:
        f = self.form
        src = f.value("audio_source")
        is_default = f.value("audio_device") == ""
        f.w["follow_default_audio"].setEnabled(src == "wasapi" and is_default)
        f.w["audio_follow_interval"].setEnabled(src == "wasapi" and is_default and f.value("follow_default_audio"))
        self.dev_combo.setEnabled(src == "wasapi")
        self.btn_scan.setEnabled(src != "none")
        self.dshow_combo.setEnabled(src == "dshow")
        custom = f.value("notifier_position") == "custom"
        f.w["notifier_x"].setEnabled(custom)
        f.w["notifier_y"].setEnabled(custom)
        f.w["notifier_margin"].setEnabled(not custom)
        f.w["notifier_monitor"].setEnabled(not custom)
        f.w["ffmpeg_dir"].setEnabled(f.value("ffmpeg_source") == "custom")
        f.w["notifier_roll_edge"].setEnabled(f.value("notifier_animation") == "roll")
        f.w["tray_anim_period_ms"].setEnabled(f.value("tray_animation") != "off")

    def _set_device(self, name: str) -> None:
        self.dev_combo.blockSignals(True)
        idx = self.dev_combo.findData(name)
        if idx < 0:
            self.dev_combo.addItem(f"{name}  (saved)", name)
            idx = self.dev_combo.count() - 1
        self.dev_combo.setCurrentIndex(idx)
        self.dev_combo.blockSignals(False)

    def scan_devices(self) -> None:
        if self._scanning:
            return
        self._scanning = True
        self.btn_scan.setEnabled(False)
        self.dev_info.setText("Scanning audio devices…")
        cfg = dict(self.get_cfg())

        def work() -> None:
            w = core.scan_wasapi_subprocess()
            d = core.dshow_devices(cfg) if cfg.get("_ffmpeg_ok") else []
            self.scan_done.emit(w, d)

        threading.Thread(target=work, name="audio-scan", daemon=True).start()

    @Slot(object, object)
    def _on_scan(self, wasapi, dshow) -> None:
        self._scanning = False
        self.btn_scan.setEnabled(self.form.value("audio_source") != "none")
        current = self.form.value("audio_device")
        self.dev_combo.blockSignals(True)
        self.dev_combo.clear()
        self.dev_combo.addItem("Follow the Windows default output device", "")
        if wasapi:
            names, default = wasapi
            for n in names:
                self.dev_combo.addItem(n + ("   ★ Windows default" if n == default else ""), n)
            self.dev_info.setText(f"Windows default output right now: {default or 'unknown'}. "
                                  f"{len(names)} output device(s) found.")
        else:
            self.dev_info.setText("Could not list output devices (is pyaudiowpatch installed?).")
        self.dev_combo.blockSignals(False)
        self._set_device(current)
        cur_ds = self.form.value("dshow_device")
        self.dshow_combo.blockSignals(True)
        self.dshow_combo.clear()
        self.dshow_combo.addItems(dshow or [])
        self.dshow_combo.setEditText(cur_ds)
        self.dshow_combo.blockSignals(False)
        self._update_enabled()
        if hasattr(self, "scroll"):
            self.scroll.inner.refresh_geometries()


# =========================================================================== Logs tab
class LogTab(QWidget):
    COLORS = {"TRACE": "#7d8590", "INFO": "#d6dae3", "WARNING": C_WARN, "ERROR": C_ERR}
    verify_requested = Signal()
    diagnostics_requested = Signal(str)

    def __init__(self) -> None:
        super().__init__()
        self._first = True
        self._gen = hub.generation
        self._search = ""
        self._queue: deque = deque()
        self._rendering = False
        self._fmts = {}
        for lv, col in self.COLORS.items():
            f = QTextCharFormat()
            f.setForeground(QColor(col))
            self._fmts[lv] = f
        lay = QVBoxLayout(self)
        lay.setContentsMargins(8, 8, 8, 8)
        # GUI console view filter levels (completely independent from Export levels)
        self._allowed_levels: set[str] = {"ERROR", "WARNING", "INFO", "TRACE"}
        bar = QHBoxLayout()
        bar.setSpacing(8)
        bar.addWidget(QLabel("Export:"))
        self.btn_levels = QPushButton("📤 Export (ERROR, WARN, INFO, TRACE) ▾")
        self.btn_levels.setObjectName("primary")
        self.btn_levels.setToolTip("Select log levels to export to disk / .zip archive (does not affect the GUI log view)")
        self.level_popup = LogLevelExportPopup(self)
        self.level_popup.selection_changed.connect(self._on_export_selection_changed)
        self.level_popup.export_triggered.connect(self._on_export_levels)
        self.btn_levels.clicked.connect(self._show_level_popup)

        bar.addWidget(self.btn_levels)
        bar.addSpacing(6)
        bar.addWidget(QLabel("Filter View:"))
        self.btn_filter = QPushButton("☑ Filter (ERROR, WARN, INFO, TRACE) ▾")
        self.btn_filter.setToolTip("Checkbox filter for which log levels are displayed in the GUI console")
        self.filter_popup = LogViewFilterPopup(self)
        self.filter_popup.filter_changed.connect(self._on_filter_levels_checked)
        self.btn_filter.clicked.connect(self._show_filter_popup)
        bar.addWidget(self.btn_filter)

        self.search = QLineEdit()
        self.search.setPlaceholderText("Search text…")
        self.search.setClearButtonEnabled(True)
        self.search.textChanged.connect(self._search_changed)
        self.search.setMinimumWidth(80)
        bar.addWidget(self.search, 1)
        lay.addLayout(bar)
        bar2 = QHBoxLayout()
        self.autoscroll = QCheckBox("Auto-scroll")
        self.autoscroll.setChecked(True)
        bar2.addWidget(self.autoscroll)
        for text, fn in (("Clear view", self._clear_view),
                         ("Copy visible", lambda: QApplication.clipboard().setText(self.view.toPlainText())),
                         ("Open log file", lambda: open_path(core.LOG_PATH)),
                         ("Open folder", lambda: open_path(core.APP_DIR)),
                         ("Verify integrity", self.verify_requested.emit),
                         ("Copy diagnostics", lambda: self.diagnostics_requested.emit("copy")),
                         ("Save diagnostics zip", lambda: self.diagnostics_requested.emit("zip"))):
            b = QPushButton(text)
            b.clicked.connect(fn)
            bar2.addWidget(b)
        bar2.addStretch(1)
        lay.addLayout(bar2)
        self.view = QPlainTextEdit()
        self.view.setReadOnly(True)
        self.view.setUndoRedoEnabled(False)
        self.view.setLineWrapMode(QPlainTextEdit.LineWrapMode.WidgetWidth)
        self.view.setMaximumBlockCount(core.RING_SIZE)
        self.view.setFont(QFontDatabase.systemFont(QFontDatabase.SystemFont.FixedFont))
        lay.addWidget(self.view, 1)
        self.status = note_label("")
        lay.addWidget(self.status)
        self.timer = QTimer(self)
        self.timer.setInterval(120)
        self.timer.timeout.connect(self._pump)
        self.timer.start()
        self.stat_timer = QTimer(self)
        self.stat_timer.setInterval(1000)
        self.stat_timer.timeout.connect(self._update_status)
        self.stat_timer.start()
        self._rerender()
        self._update_status()

    @staticmethod
    def _short_lv_list(levels: list[str]) -> str:
        if not levels:
            return "NONE"
        short = ["WARN" if lv == "WARNING" else lv for lv in levels]
        return ", ".join(short)

    def _show_level_popup(self) -> None:
        pos = self.btn_levels.mapToGlobal(self.btn_levels.rect().bottomLeft())
        self.level_popup.move(pos)
        self.level_popup.show()

    def _show_filter_popup(self) -> None:
        pos = self.btn_filter.mapToGlobal(self.btn_filter.rect().bottomLeft())
        self.filter_popup.move(pos)
        self.filter_popup.show()

    def _on_export_selection_changed(self, levels: list[str]) -> None:
        """Update only the Export button label; never alter the GUI console filter."""
        self.btn_levels.setText(f"📤 Export ({self._short_lv_list(levels)}) ▾")

    def _on_filter_levels_checked(self, levels: list[str]) -> None:
        """Update the GUI view filter from the checkbox dropdown and re-render from per-level history."""
        self._allowed_levels = set(levels)
        self.btn_filter.setText(f"☑ Filter ({self._short_lv_list(levels)}) ▾")
        self._rerender()

    def _on_export_levels(self, levels: list[str], mode: str, do_archive: bool) -> None:
        try:
            res = export_logs_by_levels(core.APP_DIR, levels, mode=mode, do_archive=do_archive)
            L.info(f"exported logs ({mode}, archive={do_archive}, levels={levels}) -> {res['path']}")
            QMessageBox.information(
                self, "Log Export Complete",
                f"Mode: {mode}\nArchive (.zip): {'Yes' if do_archive else 'No (Folder)'}\n"
                f"Levels: {', '.join(levels)}\n\nSaved to:\n{res['path']}"
            )
        except Exception as e:
            L.exception("log export failed")
            QMessageBox.warning(self, "Log Export Failed", str(e))

    def _passes(self, e: tuple) -> bool:
        if e[1] not in self._allowed_levels:
            return False
        return not self._search or self._search in (e[2] + " " + str(e[4])).lower()

    @staticmethod
    def _text(e: tuple) -> str:
        ts, level, comp, _t, msg = e
        t = datetime.fromtimestamp(ts)
        return f"{t:%H:%M:%S}.{int(ts * 1000) % 1000:03d}  {level:<7} {comp:<7} {msg}"

    def _search_changed(self, text: str) -> None:
        self._search = text.strip().lower()
        self._rerender()

    def _clear_view(self) -> None:
        self._queue.clear()
        self.view.clear()
        self._first = True

    def _rerender(self) -> None:
        self._clear_view()
        if not self._allowed_levels:
            return
        self._queue.extend(e for e in hub.snapshot(levels=self._allowed_levels) if self._passes(e))
        self._schedule()

    def _pump(self) -> None:
        entries, gen = hub.drain()
        if gen != self._gen:
            self._gen = gen
            self._clear_view()
            entries = hub.snapshot(levels=self._allowed_levels)
        self._queue.extend(e for e in entries if self._passes(e))
        self._schedule()

    def _schedule(self) -> None:
        if self._queue and not self._rendering:
            self._rendering = True
            QTimer.singleShot(0, self._render_chunk)

    def _render_chunk(self) -> None:
        batch = []
        while self._queue and len(batch) < 1500:
            batch.append(self._queue.popleft())
        if batch:
            sb = self.view.verticalScrollBar()
            keep = sb.value()
            cur = QTextCursor(self.view.document())
            cur.movePosition(QTextCursor.MoveOperation.End)
            cur.beginEditBlock()
            for e in batch:
                if not self._first:
                    cur.insertBlock()
                self._first = False
                cur.insertText(self._text(e), self._fmts[e[1]])
            cur.endEditBlock()
            sb.setValue(sb.maximum() if self.autoscroll.isChecked() else keep)
        self._rendering = False
        self._schedule()

    def _update_status(self) -> None:
        c, st = hub.counts, hub.status()
        self.status.setText(f"Logging at {hub.level_name}  |  {core.human_size(st['size'])}  |  rotations "
                            f"{st['rotations']}  |  warnings {c['WARNING']}  errors {c['ERROR']}"
                            + (f"  |  ⚠ {st['io_errors']} write error(s)" if st["io_errors"] else "")
                            + f"  |  {core.LOG_PATH}")


# =========================================================================== main window
class Bridge(QObject):
    engine_state = Signal(str, str)
    engine_clip = Signal(str, float)
    engine_stats = Signal(object)
    proc_changed = Signal(bool, str)
    hotkey_save = Signal(object)
    hotkey_dash = Signal()
    hotkey_toggle = Signal()
    save_started = Signal(float)
    ffmpeg_ver = Signal()
    codec_test_done = Signal(object)
    dash_key = Signal(str)
    toast_ready = Signal(str, str, float)
    selftest_done = Signal(object)
    ffmpeg_status = Signal(object)
    ffmpeg_update = Signal(object, bool)


class MainWindow(QMainWindow):
    STATE_STYLE = {
        "recording": ("●  RECORDING", C_ERR), "off": ("OFF", "#4a5062"),
        "waiting": ("WAITING FOR PROGRAM", "#b9822d"), "starting": ("STARTING…", "#3d6fe0"),
        "recovering": ("RECOVERING CAPTURE", "#b9822d"), "error": ("ERROR", "#a83242"),
    }
    DASH_KEYS = ("esc", "left", "right", "up", "down", "enter", "space")

    def __init__(self, cfg: dict[str, Any], notes: list[str]) -> None:
        super().__init__()
        self.cfg = cfg
        self.setWindowTitle(f"{core.APP_NAME} {core.APP_VERSION}")
        self.resize(1280, 820)
        self.setMinimumSize(620, 520)
        self.setWindowIcon(app_icon())
        self._quitting = False
        self._tray_hint_shown = False
        self._dirty = False
        self._pending_restart: list[str] = []
        self.enabled = bool(cfg["record_on_launch"])
        self.proc_active = False
        self._grace_active = False
        self._auto_ready = False
        self._dash_handles: list = []
        self._last_stats: dict = {}
        self._ctl_pool = ThreadPoolExecutor(max_workers=1, thread_name_prefix="engine-ctl")
        self._io_pool = ThreadPoolExecutor(max_workers=max(2, int(cfg["background_threads"])), thread_name_prefix="gui-io")

        self.bridge = Bridge()
        b = self.bridge
        b.engine_state.connect(self._on_engine_state)
        b.engine_clip.connect(self._on_clip)
        b.engine_stats.connect(lambda st: setattr(self, "_last_stats", st))
        b.proc_changed.connect(self._on_proc_changed)
        b.hotkey_save.connect(self.save_clip_now)
        b.hotkey_dash.connect(self.toggle_dashboard)
        b.hotkey_toggle.connect(self.toggle_enabled)
        b.save_started.connect(self._on_save_started)
        b.ffmpeg_ver.connect(lambda: self._update_ffmpeg_ui())
        b.codec_test_done.connect(self._on_codec_tests)
        b.dash_key.connect(lambda k: self.dashboard.nav(k))
        b.toast_ready.connect(self._show_toast)
        b.selftest_done.connect(self._show_selftest)
        b.ffmpeg_status.connect(self._on_ffmpeg_status)

        self.engine = core.Engine(cfg)
        self.focus = win.FocusTracker()
        self.focus.start()
        self.hotkeys = HotkeyManager()
        self.engine.focus_provider = self.focus.snapshot
        self.engine.on_state = lambda s, m: b.engine_state.emit(s, m)
        self.engine.on_clip = lambda p, secs: b.engine_clip.emit(str(p), float(secs))
        self.engine.on_save_start = lambda secs=0.0: b.save_started.emit(float(secs))
        self.engine.on_stats = lambda st: b.engine_stats.emit(dict(st))
        self.watcher = core.ProcessWatcher(
            lambda: list(dict.fromkeys(
                core.parse_process_list(self.cfg["auto_processes"]) +
                [p["process"] for p in core.parse_profiles(self.cfg) if p.get("auto_record", True)]
            )),
            lambda: self.cfg["auto_poll_interval"],
            lambda a, n: b.proc_changed.emit(a, n)
        )
        self.toast = ClipToast()
        self.toast.activated.connect(self._toast_clicked)
        self.status_toast = ClipToast()
        self.dashboard = Dashboard(lambda: self.cfg, lambda: self.engine.clip_dir)
        self.dashboard.opened.connect(self._dash_opened)
        self.dashboard.closed.connect(self._dash_closed)

        # ---- header
        header = QFrame()
        header.setObjectName("header")
        hv = QVBoxLayout(header)
        hv.setContentsMargins(14, 10, 14, 10)
        hv.setSpacing(6)
        self.hdr_grid = QGridLayout()
        self.hdr_grid.setHorizontalSpacing(8)
        self.hdr_grid.setVerticalSpacing(6)
        self.hdr_title = QLabel("Instant Replay")
        self.hdr_title.setObjectName("title")
        self.pill = QLabel("OFF")
        self.btn_toggle = QPushButton("Turn On")
        self.btn_toggle.setObjectName("primary")
        self.btn_toggle.clicked.connect(self.toggle_enabled)
        self.btn_save_clip = QPushButton("Save clip")
        self.btn_save_clip.clicked.connect(lambda: self.save_clip_now(None))
        self.btn_dash = QPushButton("Dashboard")
        self.btn_dash.clicked.connect(self.dashboard.open_dashboard)
        self._hdr_narrow = None
        self._layout_header(False)
        hv.addLayout(self.hdr_grid)
        self.live = note_label("")
        hv.addWidget(self.live)
        self.banner = QFrame()
        bl = QHBoxLayout(self.banner)
        bl.setContentsMargins(0, 0, 0, 0)
        self.banner_text = note_label("", "warnbox")
        self.banner_btn = QPushButton("Fix…")
        self.banner_btn.clicked.connect(lambda: self.ensure_ffmpeg(force=True))
        bl.addWidget(self.banner_text, 1)
        bl.addWidget(self.banner_btn)
        self.banner.setVisible(False)
        hv.addWidget(self.banner)

        # ---- tabs
        self.media_form, self.system_form = SettingsForm(), SettingsForm()
        self.media = MediaTab(self.media_form, self.collect_all)
        self.system = SystemTab(self.system_form, lambda: self.cfg, self.collect_all)
        self.logs = LogTab()
        self.tabs = QTabWidget()
        self.tabs.addTab(self.media, "Media Metrics")
        self.tabs.addTab(self.system, "System Settings")
        self.tabs.addTab(self.logs, "Logs and Console")
        self.tabs.currentChanged.connect(lambda i: self.savebar.setVisible(i != 2))
        self._devices_scanned = False
        self.tabs.currentChanged.connect(self._tab_changed)
        self.media_form.changed.connect(self._form_changed)
        self.system_form.changed.connect(self._form_changed)
        self.system_form.changed.connect(self.media.refresh)
        self.system_form.changed.connect(self.system.refresh_info)
        self.media_form.changed.connect(self.system.refresh_info)
        self.media.selftest_requested.connect(self.run_selftest)
        self.media.test_requested.connect(self.run_codec_test)
        self.media.help_requested.connect(lambda k: self.help.toggle(k))
        self.system.ffmpeg_setup_requested.connect(lambda: self.ensure_ffmpeg(force=True))
        self.system.ffmpeg_update_requested.connect(lambda: self.check_ffmpeg_update(True))
        self.bridge.ffmpeg_update.connect(self._on_ffmpeg_update)
        self.system.verify_requested.connect(self.verify_logs)
        self.system.preview_toast.connect(self.preview_toast)
        self.system.preview_status.connect(self.preview_status)
        self.system.preview_dash.connect(self.dashboard.open_dashboard)
        self.logs.verify_requested.connect(self.verify_logs)
        self.logs.diagnostics_requested.connect(self.diagnostics)

        # ---- save bar
        self.savebar = QFrame()
        self.savebar.setObjectName("savebar")
        sl = QHBoxLayout(self.savebar)
        sl.setContentsMargins(12, 7, 12, 7)
        self.save_note = note_label("")
        self.btn_revert, self.btn_save = QPushButton("Revert"), QPushButton("Save settings")
        self.btn_save.setObjectName("primary")
        self.btn_revert.clicked.connect(lambda: self.load_forms(self.cfg))
        self.btn_save.clicked.connect(self.save_settings)
        sl.addWidget(self.save_note, 1)
        sl.addWidget(self.btn_revert)
        sl.addWidget(self.btn_save)

        central = QWidget()
        cl = QVBoxLayout(central)
        cl.setContentsMargins(12, 10, 12, 8)
        cl.setSpacing(8)
        cl.addWidget(header)
        cl.addWidget(self.tabs, 1)
        cl.addWidget(self.savebar)
        self.setCentralWidget(central)

        # nested help panel (child of the central widget: no window frame, scales with it)
        self.help = HelpPanel(central, self.collect_all)
        self.help.use_codec.connect(self._use_codec)

        self._build_menus()
        self._build_status_bar()
        self.load_forms(cfg)
        self._build_tray()
        for n in notes:
            L.warning(f"config: {n}")

        self.tick = QTimer(self)
        self.tick.setInterval(1000)
        self.tick.timeout.connect(self._tick)
        self.tick.start()

        self.trim_timer = QTimer(self)
        self.trim_timer.setInterval(60000)
        self.trim_timer.timeout.connect(lambda: rs.trim_working_set()
                                        if (self.cfg["trim_memory_in_tray"] and not self.isVisible()) else None)
        self.trim_timer.start()
        # recording starts at once (in a worker thread); everything else follows when the event loop runs
        if cfg.get("_ffmpeg_ok"):
            self.reconcile()
        QTimer.singleShot(0, self._start_background)
        self.register_hotkeys()
        if cfg["auto_mode"]:
            self.watcher.start()
        self.refresh_state_ui()
        self.savebar.setVisible(True)

    # ------------------------------------------------------------------ startup helpers
    def _tab_changed(self, i: int) -> None:
        """The audio-device list is only looked up when the System Settings tab is first opened (it starts a
        helper process, which is wasted work at program start)."""
        if _ParamPopupList._active_popup is not None:
            _ParamPopupList._active_popup.hide()
        if i == 1 and not self._devices_scanned:
            self._devices_scanned = True
            self.system.scan_devices()
        w = self.tabs.widget(i)
        if w is not None:
            for rw in w.findChildren(ReflowWidget):
                QTimer.singleShot(0, rw.refresh_geometries)

    def _start_background(self) -> None:
        rs.apply_self(self.cfg)
        self._io_pool.submit(self._load_catalog)                # cached: reads a small file after the first run
        self.ensure_ffmpeg()
        if self.cfg.get("_ffmpeg_ok") and self.cfg["ffmpeg_check_updates"]:
            self.check_ffmpeg_update(False)

    def _load_catalog(self) -> None:
        try:
            if not self.cfg.get("_ffmpeg_ok"):
                return
            cat = {**ff.list_encoders(self.cfg["ffmpeg_path"]), "segment": ff.list_muxers(self.cfg["ffmpeg_path"])}
            has_gfx = ff.has_filter(self.cfg["ffmpeg_path"], "gfxcapture")
            ver = ff.version(self.cfg["ffmpeg_path"])
            L.info(f"FFmpeg {ver}: {len(cat['video'])} video and {len(cat['audio'])} audio encoders; "
                   f"gfxcapture {'available' if has_gfx else 'not available'}")
            self.bridge.ffmpeg_status.emit({"cat": cat, "gfx": has_gfx, "ver": ver})
        except Exception:
            L.exception("encoder catalogue failed")

    # ------------------------------------------------------------------ FFmpeg setup flow
    def ensure_ffmpeg(self, force: bool = False) -> None:
        core.apply_tools(self.cfg)
        self._update_ffmpeg_ui()
        if self.cfg["_ffmpeg_ok"] and not force:
            self.reconcile()
            return
        problem = self.cfg["_ffmpeg_error"] or "ffmpeg was not found"
        L.warning(f"FFmpeg problem: {problem}")
        dlg = FFmpegSetupDialog(self, problem)
        if not dlg.exec():
            self.banner_text.setText(f"FFmpeg is not available ({problem}). Recording is off.")
            self.banner.setVisible(not self.cfg["_ffmpeg_ok"])
            return
        act = dlg.action()
        changed = False
        if act == "download":
            dd = DownloadDialog(self, self.cfg["ffmpeg_channel"], self.cfg["ffmpeg_package"], self.cfg["ffmpeg_connections"])
            dd.start()
            if dd.exec() and dd.ok:
                self.cfg["ffmpeg_source"] = "essentials"
                changed = True
            else:
                QMessageBox.warning(self, "FFmpeg download", dd.message or "The download did not finish.")
        elif act == "choose":
            d = QFileDialog.getExistingDirectory(self, "Choose the folder that contains ffmpeg and ffprobe")
            if d:
                r = ff.resolve_tools("custom", d)
                if r["ffmpeg"]:
                    self.cfg["ffmpeg_source"], self.cfg["ffmpeg_dir"] = "custom", d
                    changed = True
                else:
                    QMessageBox.warning(self, "FFmpeg", r["error"])
        else:
            r = ff.resolve_tools("path")
            if r["ffmpeg"]:
                self.cfg["ffmpeg_source"] = "path"
                changed = True
            else:
                QMessageBox.warning(self, "FFmpeg", "ffmpeg was not found in PATH.")
        core.apply_tools(self.cfg)
        if changed and self.cfg["_ffmpeg_ok"]:
            core.save_config(self.cfg, core.CONFIG_PATH)
            self.engine.set_config(self.cfg)
            self.load_forms(self.cfg)
            self._io_pool.submit(self._load_catalog)
            L.info(f"FFmpeg ready: {self.cfg['_ffmpeg_where']}")
        self._update_ffmpeg_ui()
        self.reconcile()

    # ------------------------------------------------------------------ FFmpeg update check / update
    def check_ffmpeg_update(self, interactive: bool) -> None:
        """Ask the internet (in a worker thread) whether a newer FFmpeg than the installed one exists."""
        if not self.cfg.get("_ffmpeg_ok"):
            if interactive:
                self.ensure_ffmpeg(force=True)
            return
        ffm, ch, pk = self.cfg["ffmpeg_path"], self.cfg["ffmpeg_channel"], self.cfg["ffmpeg_package"]
        if interactive:
            self.statusBar().showMessage("Checking for a newer FFmpeg…", 4000)

        def work() -> None:
            try:
                r = ff.check_update(ffm, ch, pk)
            except Exception as e:
                r = {"state": "error", "latest": "", "installed": "", "detail": f"{type(e).__name__}: {e}"}
            L.info(f"FFmpeg update check ({ch}): {r['state']} - {r['detail']}")
            self.bridge.ffmpeg_update.emit(r, interactive)

        self._io_pool.submit(work)

    @Slot(object, bool)
    def _on_ffmpeg_update(self, r: dict, interactive: bool) -> None:
        self._ff_update = r
        if r["state"] == "update":
            self.ffver.setText(f"FFmpeg {r['installed'].split(' ')[0]}  ⬆ newer available")
            self.ffver.setToolTip(f"{r['detail']} - Tools > Check for a newer FFmpeg")
            self.ffver.setStyleSheet(f"color:{C_WARN};")
            if not interactive:
                self.tray_msg("A newer FFmpeg is available", r["detail"])
        else:
            self.ffver.setStyleSheet("")
            self.ffver.setToolTip(r["detail"])
        if not interactive:
            return
        if r["state"] == "update":
            ans = QMessageBox.question(
                self, "FFmpeg update",
                f"A newer FFmpeg is available.\n\n{r['detail']}\n\nDownload and install it now? "
                "(Recording is paused while the files are replaced.)")
            if ans == QMessageBox.StandardButton.Yes:
                self.update_ffmpeg()
        elif r["state"] == "current":
            QMessageBox.information(self, "FFmpeg update", f"FFmpeg is up to date.\n\n{r['detail']}")
        elif r["state"] == "unknown":
            ans = QMessageBox.question(self, "FFmpeg update", f"{r['detail']}\n\nDownload the newest {self.cfg['ffmpeg_channel']} "
                                       "build anyway?")
            if ans == QMessageBox.StandardButton.Yes:
                self.update_ffmpeg()
        else:
            QMessageBox.warning(self, "FFmpeg update", f"Could not check: {r['detail']}")

    def update_ffmpeg(self) -> None:
        """Download the newest FFmpeg into the essentials folder (recording is stopped while files are replaced)."""
        was_running = self.engine.running
        if was_running:
            self.engine.stop()
        dd = DownloadDialog(self, self.cfg["ffmpeg_channel"], self.cfg["ffmpeg_package"], self.cfg["ffmpeg_connections"])
        dd.start()
        ok = bool(dd.exec() and dd.ok)
        if not ok:
            QMessageBox.warning(self, "FFmpeg update", dd.message or "The download did not finish.")
        else:
            self.cfg["ffmpeg_source"] = "essentials"
            core.apply_tools(self.cfg)
            core.save_config(self.cfg, core.CONFIG_PATH)
            self.engine.set_config(self.cfg)
            self.load_forms(self.cfg)
            self._io_pool.submit(self._load_catalog)
            self.ffver.setStyleSheet("")
            L.info(f"FFmpeg updated: {ff.version(self.cfg['ffmpeg_path'])}")
        self._update_ffmpeg_ui()
        self.reconcile()

    def _update_ffmpeg_ui(self) -> None:
        ok = bool(self.cfg.get("_ffmpeg_ok"))
        self.banner.setVisible(not ok)
        if not ok:
            self.banner_text.setText(f"FFmpeg is not available ({self.cfg.get('_ffmpeg_error')}). Recording is off.")
            self.system.ff_status.setText("✖ " + (self.cfg.get("_ffmpeg_error") or "not found"))
            self.ffver.setText("FFmpeg: not found")
        else:
            v = ff.cache_get(self.cfg["ffmpeg_path"], "version")
            if not v:                                          # first run with this build: ask in the background
                self._io_pool.submit(lambda: (ff.version(self.cfg["ffmpeg_path"]), self.bridge.ffmpeg_ver.emit()))
                v = "…"
            self.system.ff_status.setText(f"✔ FFmpeg {v} - {self.cfg['_ffmpeg_where']}")
            self.ffver.setText(f"FFmpeg {v}")

    @Slot(object)
    def _on_ffmpeg_status(self, st: dict) -> None:
        self.media.set_catalog(st["cat"])
        gfx = st["gfx"]
        self.media.set_capture_note(
            "Desktop Duplication (ddagrab) and Windows Graphics Capture (gfxcapture) capture games that run in "
            "'Fullscreen Windowed' (borderless) mode. A game in true EXCLUSIVE fullscreen shows up as a black or "
            "frozen picture - use Test capture now while the game is in front. "
            + ("gfxcapture is available in this FFmpeg." if gfx else
               "gfxcapture needs FFmpeg 8.1 or newer (not in this build)."))

    # ------------------------------------------------------------------ forms / settings
    def _layout_header(self, narrow: bool) -> None:
        """Wide: one row. Narrow: title + status on top, buttons on a second row."""
        if narrow == self._hdr_narrow:
            return
        self._hdr_narrow = narrow
        g = self.hdr_grid
        for wd in (self.hdr_title, self.pill, self.btn_toggle, self.btn_save_clip, self.btn_dash):
            g.removeWidget(wd)
        for c in range(8):
            g.setColumnStretch(c, 0)
        g.addWidget(self.hdr_title, 0, 0)
        g.addWidget(self.pill, 0, 1)
        if narrow:
            g.setColumnStretch(2, 1)
            g.addWidget(self.btn_toggle, 1, 0, 1, 2)
            g.addWidget(self.btn_save_clip, 1, 2)
            g.addWidget(self.btn_dash, 1, 3)
        else:
            g.setColumnStretch(2, 1)
            g.addWidget(self.btn_toggle, 0, 3)
            g.addWidget(self.btn_save_clip, 0, 4)
            g.addWidget(self.btn_dash, 0, 5)

    def resizeEvent(self, ev) -> None:
        super().resizeEvent(ev)
        if hasattr(self, "hdr_grid"):
            self._layout_header(self.width() < 780)

    def load_forms(self, cfg: dict[str, Any]) -> None:
        self.media._last_cfg = None                    # loading values is not a GUI edit: do not patch commands
        self.media_form.load(cfg)
        self.system_form.load(cfg)
        self.system._update_enabled()
        self.media.refresh()
        self._dirty = False
        self._update_savebar()

    def collect_all(self) -> dict[str, Any]:
        d = dict(self.cfg)
        d.update(self.media_form.collect())
        d.update(self.system_form.collect())
        if (d["ffmpeg_source"], d["ffmpeg_dir"]) != (self.cfg["ffmpeg_source"], self.cfg["ffmpeg_dir"]):
            core.apply_tools(d)
        return d

    def _form_changed(self) -> None:
        self._dirty = True
        self._update_savebar()

    def _update_savebar(self) -> None:
        parts = []
        if self._dirty:
            parts.append("● Unsaved changes")
        if self._pending_restart:
            parts.append(f"↻ saved changes wait for a recording restart ({len(self._pending_restart)})")
        if not parts:
            parts.append(f"Settings file: {core.CONFIG_PATH}")
        self.save_note.setText("    ".join(parts))
        self.btn_save.setEnabled(self._dirty)
        self.btn_revert.setEnabled(self._dirty)

    def _use_codec(self, kind: str, name: str) -> None:
        if kind == "capture":
            self.media_form.set_value("capture", name)
            self.media_form.changed.emit()
            return
        {"video": self.media.cc_video, "audio": self.media.cc_audio,
         "segment": self.media.cc_seg, "ring": self.media.cc_ring}[kind].set_value(name)
        self.media_form.changed.emit()

    def save_settings(self) -> bool:
        new = self.collect_all()
        problems = core.validate_all(new)
        if problems:
            QMessageBox.warning(self, "Cannot save settings", "\n".join("• " + p for p in problems))
            return False
        old = self.cfg
        level_changed = new["log_level"] != old["log_level"]
        if level_changed:
            r = QMessageBox.warning(
                self, "Change logging level?",
                f"You are changing the logging level from {old['log_level']} to {new['log_level']}.\n\n"
                "The CURRENT log file will be DISCARDED and a new log will start from scratch right now. "
                "Everything logged so far (including earlier warnings and errors) will be lost.\n\nContinue?",
                QMessageBox.StandardButton.Yes | QMessageBox.StandardButton.Cancel,
                QMessageBox.StandardButton.Cancel)
            if r != QMessageBox.StandardButton.Yes:
                return False
        core.apply_tools(new)
        try:
            core.save_config(new, core.CONFIG_PATH)
        except OSError as e:
            L.error(f"could not write the config file: {e}")
            QMessageBox.critical(self, "Cannot save", str(e))
            return False
        hub.configure(core.log_options(new))
        if level_changed:
            hub.reset(new["log_level"], f"logging level changed {old['log_level']} -> {new['log_level']}")
        changed = [k for k in core.SCHEMA if new[k] != old.get(k)]
        L.info("settings saved: " + (", ".join(f"{k}: {old.get(k)!r} -> {new[k]!r}" for k in changed)
                                      or "(no changes)"))
        self.cfg = new
        self.engine.set_config(new)
        self._dirty = False
        if any(k in changed for k in ("hotkey", "dashboard_hotkey", "toggle_hotkey")):
            problems = self.register_hotkeys()
            if problems:
                QMessageBox.warning(self, "Hotkey problem", "These hotkeys could not be registered:\n\n• "
                                    + "\n• ".join(problems) + "\n\nChoose another combination.")
        if any(k in changed for k in ("proc_priority", "cpu_affinity", "low_io_priority")):
            rs.apply_self(new)
        if any(k in changed for k in ("ffmpeg_priority", "ffmpeg_affinity")) and self.engine.proc is not None \
                and self.engine.proc.poll() is None:
            rs.apply_ffmpeg(self.engine.proc.pid, new)
        if any(k in changed for k in ("tray_animation", "tray_anim_period_ms")):
            self._tray_icons.clear()
            self._update_tray_anim()
        if "start_with_windows" in changed:
            ok = win.start_with_windows(new["start_with_windows"], win.autostart_command())
            L.info(f"start with Windows {'enabled' if new['start_with_windows'] else 'disabled'}"
                   f"{'' if ok else ' - FAILED (registry not writable)'}")
        if "auto_mode" in changed or "auto_processes" in changed:
            if new["auto_mode"]:
                self.watcher.start()
            else:
                self.watcher.stop()
                self.proc_active = False
        if any(k in changed for k in ("ffmpeg_source", "ffmpeg_dir")):
            self._io_pool.submit(self._load_catalog)
        self._update_ffmpeg_ui()
        restart = core.restart_needed(old, new) if self.engine.running else []
        if restart:
            self._pending_restart = sorted(set(self._pending_restart) | set(restart))
            r = QMessageBox.question(
                self, "Restart recording?",
                "These changes need FFmpeg to restart, which clears the rolling buffer:\n\n  "
                + ", ".join(restart) + "\n\nRestart recording now?",
                QMessageBox.StandardButton.Yes | QMessageBox.StandardButton.No)
            if r == QMessageBox.StandardButton.Yes:
                self._pending_restart = []
                self._ctl_pool.submit(self.engine.restart)
        elif not self.engine.running:
            self._pending_restart = []
        self._update_savebar()
        self.reconcile()
        return True

    def export_settings(self) -> None:
        p, _ = QFileDialog.getSaveFileName(self, "Export settings", str(core.APP_DIR / "pyir_settings_export.json"),
                                           "JSON (*.json)")
        if p:
            core.save_config(self.collect_all(), Path(p))
            L.info(f"settings exported to {p}")

    def import_settings(self) -> None:
        p, _ = QFileDialog.getOpenFileName(self, "Import settings", str(core.APP_DIR), "JSON (*.json)")
        if not p:
            return
        cfg, notes, _ex = core.load_config(Path(p))
        if notes:
            QMessageBox.information(self, "Import notes", "\n".join(notes))
        core.apply_tools(cfg)
        self.load_forms(cfg)
        self._dirty = True
        self._update_savebar()
        L.info(f"settings imported from {p} (not saved yet)")

    def reset_defaults(self) -> None:
        if QMessageBox.question(self, "Reset settings", "Load the default settings into the forms? "
                                "Nothing is saved until you press Save settings.") == QMessageBox.StandardButton.Yes:
            cfg = core.defaults()
            core.apply_tools(cfg)
            self.load_forms(cfg)
            self._dirty = True
            self._update_savebar()

    # ------------------------------------------------------------------ recording control
    def toggle_enabled(self) -> None:
        self.enabled = not self.enabled
        L.info(f"Instant Replay turned {'ON' if self.enabled else 'OFF'} by the user")
        self.reconcile()
        # Verify true live state after reconciliation so rapid hotkey presses never show inverted pop-ups (Req 13)
        QTimer.singleShot(80, lambda: self._toggle_popup(bool(self.enabled and (self.want_recording() or self.engine.running))))

    def _toggle_popup(self, on: bool, preview: bool = False) -> None:
        """Pop-up 'Recording ON / OFF' (same look and animation as every other pop-up)."""
        if not self.cfg["toggle_popup"] and not preview:
            return
        mode = "show" if preview else self._overlay_allowed()
        if mode != "show":
            L.info(f"on/off pop-up suppressed: exclusive fullscreen detected, mode '{mode}'")
            if mode == "sound":
                try:
                    import winsound
                    winsound.Beep(1300 if on else 650, 130)
                except Exception:
                    pass
            return
        hk = kb_to_qt(self.cfg["toggle_hotkey"])
        if on:
            waiting = self.cfg["auto_mode"] and not (self.proc_active and self._auto_ready)
            title, color = ("◐  Armed" if waiting else "●  Recording ON"), C_OK
            text = ("Waiting for a listed program to start" if waiting
                    else f"Keeping the last {self.cfg['buffer_seconds']} s")
        else:
            title, color, text = "■  Recording OFF", C_WARN, "The buffer is cleared"
        self.status_toast.show_status(self.cfg, title, text, color, f"{hk} turns recording {'off' if on else 'on'}",
                                      float(self.cfg["toggle_popup_duration"]))

    @Slot(float)
    def _on_save_started(self, expected_secs: float = 0.0) -> None:
        """The hotkey was pressed: show at once the exact captured duration being written (Req 12)."""
        if not self.cfg["save_popup_start"] or self._overlay_allowed() != "show":
            return
        secs_shown = expected_secs if expected_secs > 0 else float(self.cfg.get("clip_seconds") or self.cfg["buffer_seconds"])
        self.status_toast.show_status(self.cfg, "●  Saving clip …", f"Writing the last {secs_shown:.1f} s",
                                      self.cfg.get("notifier_accent", C_ACCENT), "", 1.6)

    def preview_status(self) -> None:
        cfg = self.collect_all()
        old, self.cfg = self.cfg, cfg
        try:
            self._toggle_popup(not getattr(self, "_prev_on", False), preview=True)
        finally:
            self.cfg = old
        self._prev_on = not getattr(self, "_prev_on", False)

    def want_recording(self) -> bool:
        if not self.enabled:
            return False
        if not self.cfg["auto_mode"]:
            return True
        return (self.proc_active and self._auto_ready) or self._grace_active

    def reconcile(self) -> None:
        want, running = self.want_recording(), self.engine.running
        if want and not self.cfg.get("_ffmpeg_ok"):
            want = False
        if want and not running:
            self._pending_restart = []
            self._ctl_pool.submit(self.engine.start)
        elif running and not want:
            self._ctl_pool.submit(self.engine.stop)
        self.refresh_state_ui()

    def save_clip_now(self, payload=None) -> None:
        if self.engine.state not in ("recording", "recovering"):
            L.warning("save requested but Instant Replay is not recording")
            return
        if isinstance(payload, dict) and "_press_dt" in payload:
            focus = payload.get("focus")
            press_pts = payload.get("_press_pts")
            press_dt = payload.get("_press_dt")
        else:
            focus = payload
            press_pts = self.engine.ring.last_time if (self.engine.mode == "ring" and self.engine.ring) else None
            press_dt = datetime.now()
        L.info(f"save clip requested (press_pts={press_pts}, press_dt={press_dt:%H:%M:%S.%f})")
        threading.Thread(
            target=self.engine.save_clip,
            kwargs={"focus": focus, "press_pts": press_pts, "press_dt": press_dt},
            name="save-clip",
            daemon=True,
        ).start()

    @Slot(bool, str)
    def _on_proc_changed(self, active: bool, name: str) -> None:
        self.proc_active = active
        if active and name:
            # Apply per-process profile colors and buffer/clip sizes dynamically (Req 2 & 3)
            for prof in core.parse_profiles(self.cfg):
                if prof["process"] == name.lower():
                    self.cfg["buffer_seconds"] = prof["buffer_seconds"]
                    self.cfg["clip_seconds"] = prof["clip_seconds"]
                    self.cfg["gui_accent_color"] = prof["gui_accent_color"]
                    self.cfg["dashboard_bg_color"] = prof["dashboard_bg_color"]
                    self.cfg["dashboard_accent_color"] = prof["dashboard_accent_color"]
                    self.cfg["notifier_accent"] = prof["notifier_accent"]
                    self.cfg["tray_icon_color"] = prof["tray_icon_color"]
                    self.engine.set_config(self.cfg)
                    L.info(f"applied process profile for {name}: buffer={prof['buffer_seconds']}s, clip={prof['clip_seconds']}s")
                    break
        if active:
            self._grace_active = False
            delay = int(self.cfg["auto_start_delay"])
            if delay > 0 and not self.engine.running:
                L.info(f"{name} started - recording begins in {delay} s (lets the game finish its screen-mode switch)")
                QTimer.singleShot(delay * 1000, self._auto_start_ready)
            else:
                self._auto_ready = True
                self.reconcile()
        else:
            self._auto_ready = False
            delay = int(self.cfg["auto_stop_delay"])
            if self.engine.running and delay > 0:
                self._grace_active = True
                L.info(f"program closed - recording continues for {delay}s")
                QTimer.singleShot(delay * 1000, self._grace_end)
            self.reconcile()

    def _auto_start_ready(self) -> None:
        if self.proc_active:
            self._auto_ready = True
            self.reconcile()

    def _grace_end(self) -> None:
        if not self.proc_active:
            self._grace_active = False
            self.reconcile()

    @Slot(str, str)
    def _on_engine_state(self, state: str, msg: str) -> None:
        if state == "recording" and not getattr(self, "_logged_first", False):
            self._logged_first = True
            L.info(f"startup: recording is running {(time.perf_counter() - _T0) * 1000:.0f} ms after launch")
        if state == "error":
            self.enabled = False
            self.tray_msg("Instant Replay error", msg or "recording stopped, see the log")
        self.refresh_state_ui()

    def _tick(self) -> None:
        st, es = self._last_stats, self.engine.state
        if es in ("recording", "recovering"):
            parts = [f"Buffer {self.engine.buffer_filled:.0f}/{self.cfg['buffer_seconds']} s"]
            if st:
                parts += [f"{st.get('fps', '?')} fps", f"dup {st.get('dup_frames', '0')} drop {st.get('drop_frames', '0')}",
                          f"speed {st.get('speed', '?')}"]
            if self.engine.audio is not None:
                parts.append("audio: " + self.engine.audio.device_name.replace(" [Loopback]", ""))
            if self.engine.recoveries:
                parts.append(f"capture recoveries: {self.engine.recoveries}")
            self.live.setText("   •   ".join(parts))
        elif es == "error":
            self.live.setText(self.engine.state_msg)
        else:
            self.live.setText("")
        # banner for exclusive fullscreen
        if self.cfg.get("_ffmpeg_ok"):
            if self.engine.exclusive_fs and es in ("recording", "recovering"):
                self.banner.setVisible(True)
                self.banner_btn.setVisible(False)
                self.banner_text.setText(f"⚠ {self.engine.fs_process or 'A game'} is in EXCLUSIVE fullscreen. Desktop "
                                         "capture often shows black / frozen video for these. Set the game to "
                                         "'Fullscreen Windowed' (borderless) - or use Media Metrics → Test capture.")
            else:
                self.banner.setVisible(False)
        self._update_status_bar()
        self.refresh_state_ui(light=True)

    def refresh_state_ui(self, light: bool = False) -> None:
        es = self.engine.state
        if es == "error":
            key = "error"
        elif es in ("starting", "recording", "recovering"):
            key = es
        elif self.enabled and self.cfg["auto_mode"] and not (self.proc_active and self._auto_ready):
            key = "waiting"
        else:
            key = "off"
        text, color = self.STATE_STYLE[key]
        if getattr(self, "_last_key", None) == key and light:
            return
        self._last_key = key
        self.pill.setText(text)
        self.pill.setStyleSheet(f"background:{color};color:white;border-radius:11px;padding:4px 14px;font-weight:800;")
        self.btn_toggle.setText("Turn Off" if self.enabled else "Turn On")
        self.btn_save_clip.setEnabled(es in ("recording", "recovering"))
        if hasattr(self, "tray"):
            self._tray_color = {"recording": C_ERR, "waiting": C_WARN, "starting": C_ACCENT,
                                "recovering": C_WARN, "error": "#a83242", "off": "#7d8590"}[key]
            if not self._tray_anim_wanted():
                self.tray.setIcon(make_icon(self._tray_color))
            self.tray.setToolTip(f"Instant Replay - {text.strip('● …')}")
            self.act_toggle.blockSignals(True)
            self.act_toggle.setChecked(self.enabled)
            self.act_toggle.blockSignals(False)
            self.act_save.setEnabled(es in ("recording", "recovering"))
            self._update_tray_anim()

    # ------------------------------------------------------------------ tray animation
    def _tray_anim_wanted(self) -> bool:
        return (self.cfg["tray_animation"] != "off" and self.engine.state in ("recording", "recovering")
                and getattr(self, "_tray_ok", False))

    def _update_tray_anim(self) -> None:
        if not hasattr(self, "tray_anim"):
            return
        if self._tray_anim_wanted():
            if not self.tray_anim.isActive():
                self._tray_t0 = time.monotonic()
                self.tray_anim.start()
        elif self.tray_anim.isActive():
            self.tray_anim.stop()
            self.tray.setIcon(make_icon(getattr(self, "_tray_color", "#7d8590")))

    def _tray_anim_tick(self) -> None:
        mode, period = self.cfg["tray_animation"], max(0.4, self.cfg["tray_anim_period_ms"] / 1000.0)
        t = ((time.monotonic() - self._tray_t0) % period) / period
        pulse = 0.30 + 0.70 * (0.5 - 0.5 * math.cos(2 * math.pi * t))        # smooth fade in / out
        if mode == "pulse":
            alpha, halo = pulse, pulse
        elif mode == "blink":
            on = t < 0.5
            alpha, halo = (1.0 if on else 0.10), (1.0 if on else 0.0)
        else:                                                                  # pulse+blink: dot fades, glow blinks twice
            alpha, halo = pulse, (1.0 if (t * 2) % 1 < 0.5 else 0.0)
        color = self._tray_color
        key = (color, round(alpha * 12), round(halo * 6))
        ic = self._tray_icons.get(key)
        if ic is None:
            ic = self._tray_icons[key] = make_tray_icon(color, key[1] / 12, key[2] / 6)
        self.tray.setIcon(ic)

    # ------------------------------------------------------------------ clips / overlays
    @Slot(str, float)
    def _on_clip(self, path: str, secs: float) -> None:
        cfg = dict(self.cfg)

        def work() -> None:
            thumb = ""
            try:
                t = core.make_thumbnail(cfg, Path(path))
                thumb = str(t) if t else ""
            except Exception:
                L.exception("thumbnail for the overlay failed")
            self.bridge.toast_ready.emit(path, thumb, secs)

        self._io_pool.submit(work)

    def _overlay_allowed(self) -> str:
        """'show' | 'sound' | 'off' given the fullscreen state and the user's choice."""
        if win.exclusive_fullscreen():
            return self.cfg["overlay_fullscreen_mode"]
        return "show"

    @Slot(str, str, float)
    def _show_toast(self, path: str, thumb: str, secs: float) -> None:
        if self.dashboard.isVisible():
            self.dashboard.refresh()
        if not self.cfg["notifier_enabled"]:
            return
        mode = self._overlay_allowed()
        if mode != "show":
            L.info(f"overlay suppressed: exclusive fullscreen detected, mode '{mode}'")
            if mode == "sound":
                try:
                    import winsound
                    winsound.Beep(1200, 120)
                except Exception:
                    pass
            return
        p = Path(path)
        meta = core.clip_meta_load().get(p.name, {})
        try:
            size = core.human_size(p.stat().st_size)
        except OSError:
            size = ""
        action = self.cfg["notifier_click_action"]
        hint = {"dashboard": f"Click to open your clips  ({kb_to_qt(self.cfg['dashboard_hotkey'])})",
                "folder": "Click to open the clips folder", "none": ""}[action]
        self.toast.show_clip(self.cfg, QPixmap(thumb) if thumb else None, p.name, meta.get("process", ""),
                             f"{secs:.0f} s  •  {size}", hint)
        L.trace(f"overlay shown for {p.name}")

    def preview_toast(self) -> None:
        cfg = self.collect_all()
        clips = core.list_clips(self.engine.clip_dir)
        pm, name, meta, prog = None, "Replay_cs2_preview.mp4", "30 s  •  45.2 MB", "cs2.exe"
        if clips:
            c = clips[0]
            name, meta = c["name"], core.human_size(c["size"])
            prog = (core.clip_meta_load().get(c["name"], {}) or {}).get("process", "") or prog
            try:
                t = core.thumbnail_path(c["path"])
                pm = QPixmap(str(t)) if t.exists() else None
            except OSError:
                pm = None
        self.toast.show_clip(cfg, pm, name, prog, meta, "This is how the overlay will look")

    def _toast_clicked(self, action: str) -> None:
        if action == "dashboard":
            self.toggle_dashboard()
        elif action == "folder":
            open_path(self.engine.clip_dir)

    def toggle_dashboard(self) -> None:
        if not self.dashboard.isVisible() and self._overlay_allowed() == "off":
            L.info("dashboard not opened: exclusive fullscreen detected and overlays are set to 'off'")
            return
        self.dashboard.toggle()

    def _dash_opened(self, global_keys: bool) -> None:
        if global_keys:
            self._install_dash_keys()

    def _dash_closed(self) -> None:
        self._remove_dash_keys()

    def _install_dash_keys(self) -> None:
        """While the dashboard is open over a game it cannot take the focus, so Esc / arrows / Enter / Space
        are registered as system hotkeys (Windows keeps them away from the game) until it closes."""
        self._remove_dash_keys()
        for k in self.DASH_KEYS:
            name = "dash_" + k
            err = self.hotkeys.set(name, k, lambda key=k: self.bridge.dash_key.emit(key))
            if err:
                L.error(f"could not capture key {k!r} for the dashboard: {err}")
            else:
                self._dash_handles.append(name)
        L.trace(f"dashboard key capture installed ({len(self._dash_handles)} keys)")

    def _remove_dash_keys(self) -> None:
        for name in self._dash_handles:
            self.hotkeys.remove(name)
        if self._dash_handles:
            L.trace("dashboard key capture removed")
        self._dash_handles = []

    # ------------------------------------------------------------------ hotkeys
    def register_hotkeys(self) -> list[str]:
        """Register save / on-off / dashboard hotkeys with Windows (RegisterHotKey: no keyboard hook, so the
        Alt / Esc state of the system is never touched). Returns readable problems."""
        problems: list[str] = []
        if not self.hotkeys.start():
            L.error("global hotkeys are not available on this system")
            return ["global hotkeys are not available (Windows only)"]
        # the focused program is captured at the moment of the key press, not later
        for name, key, cb, what in (
                ("save", self.cfg["hotkey"], lambda: self.bridge.hotkey_save.emit({
                    "focus": self.focus.snapshot(),
                    "_press_pts": self.engine.ring.last_time if (self.engine.mode == "ring" and self.engine.ring) else None,
                    "_press_dt": datetime.now(),
                }), "save clip"),
                ("toggle", self.cfg["toggle_hotkey"], lambda: self.bridge.hotkey_toggle.emit(), "recording on / off"),
                ("dashboard", self.cfg["dashboard_hotkey"], lambda: self.bridge.hotkey_dash.emit(), "dashboard")):
            err = self.hotkeys.set(name, key, cb)
            if err:
                L.error(f"could not register hotkey {key!r} ({what}): {err}")
                problems.append(f"{kb_to_qt(key)} ({what}): {err}")
            else:
                L.info(f"hotkey registered: {key} ({what})")
        if problems:
            self.tray_msg("Hotkey problem", "; ".join(problems))
        return problems

    # ------------------------------------------------------------------ codec / container tests
    def run_codec_test(self, which: str) -> None:
        cfg = self.collect_all()
        if not cfg.get("_ffmpeg_ok"):
            QMessageBox.warning(self, "Codec test", "FFmpeg is not available yet.")
            return
        kinds = ["video", "audio", "segment"] if which == "all" else [which]
        self.media.testing(kinds)
        L.info(f"codec test started: {', '.join(kinds)} (segment container {cfg['segment_format']})")

        def work() -> None:
            res: dict[str, Any] = {}
            for k in kinds:
                try:
                    res[k] = core.codec_test(cfg, k)
                except Exception as e:
                    L.exception(f"codec test {k} crashed")
                    res[k] = {"ok": False, "summary": f"the test could not run: {e}", "lines": [], "command": "",
                              "stderr": ""}
                L.info(f"codec test {k}: {'OK' if res[k]['ok'] else 'FAILED'} - {res[k]['summary']} | "
                       + " | ".join(res[k]["lines"]))
                if res[k].get("command"):
                    L.trace(f"codec test {k} command: {res[k]['command']}")
                if not res[k]["ok"] and res[k].get("stderr"):
                    L.trace(f"codec test {k} FFmpeg output: {res[k]['stderr']}")
            self.bridge.codec_test_done.emit((which, res))

        self._io_pool.submit(work)

    @Slot(object)
    def _on_codec_tests(self, payload) -> None:
        which, res = payload
        self.media.show_test_results(res)
        if which == "all":
            text = "\n\n".join(f"{k.upper()}: " + ("SKIPPED" if r.get("skipped") else "OK" if r["ok"] else "FAILED") + "\n" + r["summary"]
                                + ("\n" + "\n".join(r["lines"]) if r["lines"] else "") for k, r in res.items())
            box = QMessageBox(QMessageBox.Icon.Information if all(r["ok"] for r in res.values())
                              else QMessageBox.Icon.Warning, "Codec test", text, parent=self)
            box.setDetailedText("\n\n".join(f"[{k}] {r.get('command', '')}\n{r.get('stderr', '')}" for k, r in res.items()))
            box.exec()

    # ------------------------------------------------------------------ self-test, logs, diagnostics
    def run_selftest(self) -> None:
        cfg = self.collect_all()
        if not cfg.get("_ffmpeg_ok"):
            QMessageBox.warning(self, "Capture test", "FFmpeg is not available yet.")
            return
        self.media.btn_test.setEnabled(False)
        self.media.btn_test.setText("Testing… (3 s)")
        L.info("capture self-test started")

        def work() -> None:
            r = core.capture_selftest(cfg)
            self.bridge.selftest_done.emit(r)

        threading.Thread(target=work, name="selftest", daemon=True).start()

    @Slot(object)
    def _show_selftest(self, r: dict) -> None:
        self.media.btn_test.setEnabled(True)
        self.media.btn_test.setText("Test capture now (3 s)")
        L.info(f"capture self-test: {r['summary']} | hints: {r['hints']}")
        fg = r.get("foreground") or {}
        text = (r["summary"] + "\n\n" + ("\n".join("• " + h for h in r["hints"]) if r["hints"] else "")
                + f"\n\nWindows state: {r.get('state')}\nIn front: {fg.get('process', '?')} "
                  f"'{fg.get('title', '')}'")
        box = QMessageBox(QMessageBox.Icon.Information if r["ok"] else QMessageBox.Icon.Warning, "Capture test",
                          text.strip(), parent=self)
        if r.get("stderr"):
            box.setDetailedText(r["stderr"])
        box.exec()

    def verify_logs(self) -> None:
        reps = hub.verify()
        text = "\n\n".join(describe_report(r) for r in reps) or "No log files found."
        L.info("log integrity check: " + ("; ".join(("OK" if r["ok"] else "PROBLEMS") + " " + Path(r["path"]).name
                                                     for r in reps)))
        ok = all(r["ok"] for r in reps)
        QMessageBox(QMessageBox.Icon.Information if ok else QMessageBox.Icon.Warning, "Log integrity",
                    text, parent=self).exec()

    def diagnostic_report(self) -> str:
        c = {k: v for k, v in self.cfg.items() if not k.startswith("_")}
        fg = win.foreground_info()
        lines = [f"{core.APP_NAME} {core.APP_VERSION} diagnostic report  {datetime.now():%Y-%m-%d %H:%M:%S}",
                 f"python {platform.python_version()} | {platform.platform()}",
                 f"ffmpeg: {self.cfg.get('ffmpeg_path')} ({self.cfg.get('_ffmpeg_where')}) "
                 f"{ff.version(self.cfg['ffmpeg_path']) if self.cfg.get('_ffmpeg_ok') else 'NOT FOUND'}",
                 f"engine state: {self.engine.state} {self.engine.state_msg} | recoveries {self.engine.recoveries} "
                 f"| buffer {self.engine.buffer_filled:.0f}s",
                 f"windows state: {win.QUNS.get(win.user_notification_state(), '?')} | in front: "
                 f"{fg.get('process', '?')} '{fg.get('title', '')}' fullscreen={fg.get('fullscreen')}",
                 f"log: {json.dumps(hub.status())}", "", "--- settings ---", json.dumps(c, indent=1), "",
                 "--- last 300 log entries ---"]
        lines += [hub.format_entry(e) for e in hub.snapshot(300)]
        return "\n".join(lines)

    def diagnostics(self, mode: str) -> None:
        report = self.diagnostic_report()
        if mode == "copy":
            QApplication.clipboard().setText(report)
            self.statusBar().showMessage("Diagnostic report copied to the clipboard", 5000)
            return
        out = core.APP_DIR / f"diagnostics-{datetime.now():%Y%m%d-%H%M%S}.zip"
        try:
            with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
                z.writestr("report.txt", report)
                if core.CONFIG_PATH.exists():
                    z.write(core.CONFIG_PATH, core.CONFIG_PATH.name)
                for f in hub.files():
                    z.write(f, f.name)
            L.info(f"diagnostics saved: {out}")
            QMessageBox.information(self, "Diagnostics", f"Saved:\n{out}")
            open_path(core.APP_DIR)
        except OSError as e:
            QMessageBox.warning(self, "Diagnostics", str(e))

    # ------------------------------------------------------------------ menus, status bar, tray
    def _build_menus(self) -> None:
        mb = self.menuBar()
        m_file = mb.addMenu("&File")
        for text, fn in (("Import settings…", self.import_settings), ("Export settings…", self.export_settings),
                         ("Reset to defaults…", self.reset_defaults)):
            m_file.addAction(text, fn)
        m_file.addSeparator()
        m_file.addAction("Open tool folder", lambda: open_path(core.APP_DIR))
        m_file.addAction("Open clips folder", lambda: open_path(self.engine.clip_dir))
        m_file.addSeparator()
        m_file.addAction("Quit", self.quit_app)
        m_tools = mb.addMenu("&Tools")
        m_tools.addAction("Clips dashboard", self.dashboard.open_dashboard)
        m_tools.addAction("Test capture now", self.run_selftest)
        m_tools.addAction("Set up / download FFmpeg…", lambda: self.ensure_ffmpeg(force=True))
        m_tools.addAction("Check for a newer FFmpeg…", lambda: self.check_ffmpeg_update(True))
        m_tools.addAction("Video codec reference (?)", lambda: self.help.open("video"))
        m_tools.addAction("Audio codec reference (?)", lambda: self.help.open("audio"))
        m_tools.addAction("Ring buffer container reference (?)", lambda: self.help.open("ring"))
        m_tools.addAction("Segment container reference (?)", lambda: self.help.open("segment"))
        m_tools.addAction("Capture engine reference (?)", lambda: self.help.open("capture"))
        m_tools.addAction("Test video + audio + segment codecs", lambda: self.run_codec_test("all"))
        m_tools.addSeparator()
        m_tools.addAction("Verify log integrity", self.verify_logs)
        m_tools.addAction("Copy diagnostic report", lambda: self.diagnostics("copy"))
        m_tools.addAction("Save diagnostics zip", lambda: self.diagnostics("zip"))
        m_help = mb.addMenu("&Help")
        m_help.addAction("Fullscreen games & overlays…", self._help_fullscreen)
        m_help.addAction("About", self._about)

    def _help_fullscreen(self) -> None:
        QMessageBox.information(
            self, "Fullscreen games",
            "• Desktop capture (ddagrab / gfxcapture) records games in 'Fullscreen Windowed' (borderless) mode.\n"
            "• A game in true exclusive fullscreen can not be captured by any desktop capture: the picture is black "
            "or freezes. Switch the game to 'Fullscreen Windowed', or keep Windows' 'fullscreen optimizations' "
            "enabled for it.\n"
            "• When a game switches the display mode the capture is lost; this app detects that, restarts the "
            "capture and keeps your buffer.\n"
            "• The overlays never take the focus, so clicking them does not minimise the game. Because a window "
            "that cannot take focus cannot receive keystrokes, the dashboard is operated with global keys "
            "(Esc, arrows, Enter, Space) over a game.\n"
            "• Use Media Metrics → Test capture now while the game is in front to see whether it is captured.")

    def _about(self) -> None:
        QMessageBox.about(self, "About", f"<b>{core.APP_NAME} {core.APP_VERSION}</b><br>Rolling replay recorder "
                          f"built on FFmpeg.<br><br>Tool folder: {core.APP_DIR}")

    def _build_status_bar(self) -> None:
        sb = self.statusBar()
        self.ffver = QLabel("FFmpeg …")
        self.disk = QLabel("")
        self.clips = QLabel("")
        self.res = QLabel("")
        for w in (self.ffver, self.disk, self.clips, self.res):
            sb.addPermanentWidget(w)
        self._ps = None

    def _update_status_bar(self) -> None:
        try:
            import shutil
            free = shutil.disk_usage(self.engine.seg_dir if self.engine.seg_dir.exists() else core.APP_DIR).free / 1e9
            self.disk.setText(f"  Disk free {free:.0f} GB  ")
            self.clips.setText(f"  Clips {len(core.list_clips(self.engine.clip_dir))}  ")
            if core.psutil:
                if self._ps is None:
                    self._ps = core.psutil.Process()
                    self._ps.cpu_percent(None)
                self.res.setText(f"  App CPU {self._ps.cpu_percent(None):.0f}%  RAM {self._ps.memory_info().rss / 1e6:.0f} MB  ")
        except Exception:
            pass

    def _build_tray(self) -> None:
        self.tray = QSystemTrayIcon(make_icon("#7d8590"), self)
        self._tray_color, self._tray_icons, self._tray_t0 = "#7d8590", {}, time.monotonic()
        self.tray_anim = QTimer(self)
        self.tray_anim.setInterval(80)
        self.tray_anim.timeout.connect(self._tray_anim_tick)
        self._tray_ok = QSystemTrayIcon.isSystemTrayAvailable()
        if not self._tray_ok:
            L.warning("no system tray available: the close button will quit the app")
        menu = QMenu()
        menu.addAction("Open Instant Replay", self.show_window)
        self.act_toggle = menu.addAction("Instant Replay on")
        self.act_toggle.setCheckable(True)
        self.act_toggle.triggered.connect(lambda _c: self.toggle_enabled())
        self.act_save = menu.addAction("Save clip now")
        self.act_save.triggered.connect(lambda: self.save_clip_now(self.focus.snapshot()))
        menu.addAction("Clips dashboard", self.dashboard.open_dashboard)
        menu.addAction("Open clips folder", lambda: open_path(self.engine.clip_dir))
        menu.addSeparator()
        menu.addAction("Quit", self.quit_app)
        self.tray.setContextMenu(menu)
        self._tray_menu = menu
        self.tray.activated.connect(lambda r: self.show_window() if r in (
            QSystemTrayIcon.ActivationReason.Trigger, QSystemTrayIcon.ActivationReason.DoubleClick) else None)
        if self._tray_ok:
            self.tray.show()

    def tray_msg(self, title: str, text: str) -> None:
        if self._tray_ok and self.cfg["tray_notifications"] and self.tray.supportsMessages():
            self.tray.showMessage(title, text, QSystemTrayIcon.MessageIcon.Information, 5000)

    def show_window(self) -> None:
        self.showNormal()
        self.raise_()
        self.activateWindow()

    def keyPressEvent(self, ev) -> None:
        if ev.key() == Qt.Key.Key_Escape and self.help.isVisible():
            self.help.dismiss()
        else:
            super().keyPressEvent(ev)

    def closeEvent(self, ev) -> None:
        if not self._quitting and self.cfg["close_to_tray"] and self._tray_ok:
            ev.ignore()
            self.hide()
            L.info("window hidden to the tray")
            if not self._tray_hint_shown:
                self._tray_hint_shown = True
                self.tray_msg("Instant Replay is still running", "Use the tray icon to open it again or to quit.")
            return
        ev.accept()
        self.quit_app()

    def quit_app(self) -> None:
        if self._quitting:
            return
        self._quitting = True
        L.info("quit requested")
        QApplication.setOverrideCursor(Qt.CursorShape.WaitCursor)
        try:
            self.watcher.stop()
            self.focus.stop()
            self._remove_dash_keys()
            if self.dashboard.isVisible():
                self.dashboard.hide()
            self.engine.stop()
            self.hotkeys.stop()
            self.tray.hide()
        finally:
            QApplication.restoreOverrideCursor()
        L.info("bye")
        hub.close()
        QApplication.quit()


# =========================================================================== application
def apply_dark_palette(app: QApplication) -> None:
    app.setStyle("Fusion")
    p = QPalette()
    roles = {QPalette.ColorRole.Window: C_BG, QPalette.ColorRole.WindowText: C_TEXT,
             QPalette.ColorRole.Base: "#1d2029", QPalette.ColorRole.AlternateBase: "#20242e",
             QPalette.ColorRole.Text: C_TEXT, QPalette.ColorRole.Button: "#262b38",
             QPalette.ColorRole.ButtonText: C_TEXT, QPalette.ColorRole.Highlight: "#3569dc",
             QPalette.ColorRole.HighlightedText: "#ffffff", QPalette.ColorRole.ToolTipBase: "#232838",
             QPalette.ColorRole.ToolTipText: C_TEXT, QPalette.ColorRole.PlaceholderText: "#7d8590",
             QPalette.ColorRole.Link: C_ACCENT, QPalette.ColorRole.BrightText: "#ffffff"}
    for role, col in roles.items():
        p.setColor(role, QColor(col))
    for role in (QPalette.ColorRole.Text, QPalette.ColorRole.ButtonText, QPalette.ColorRole.WindowText):
        p.setColor(QPalette.ColorGroup.Disabled, role, QColor("#667"))
    app.setPalette(p)
    app.setStyleSheet(STYLE)
    app.setFont(QFont("Segoe UI", 10))


def qt_message_handler(mode, context, message) -> None:
    lvl = {QtMsgType.QtDebugMsg: "TRACE", QtMsgType.QtInfoMsg: "INFO", QtMsgType.QtWarningMsg: "WARNING",
           QtMsgType.QtCriticalMsg: "ERROR", QtMsgType.QtFatalMsg: "ERROR"}.get(mode, "INFO")
    hub.log(lvl, "qt", str(message))


def main() -> int:
    if "--pyir-probe" in sys.argv:                 # helper mode of the frozen exe: print audio-device info and exit
        core.probe_main(sys.argv[sys.argv.index("--pyir-probe") + 1])
        return 0
    cfg, notes, existed = core.load_config(core.CONFIG_PATH)
    if cfg["player_backend"] != "auto":                    # must be set before QtMultimedia is first used
        os.environ["QT_MEDIA_BACKEND"] = cfg["player_backend"]
    # boot_early() already started logging before Qt import; apply user's configured level & rotation options
    hub.configure(core.log_options(cfg))
    hub._level_name = cfg["log_level"]
    hub._level = core.LEVELS.get(cfg["log_level"], core.LEVELS["INFO"])
    core.install_excepthooks()
    qInstallMessageHandler(qt_message_handler)
    try:                                       # the config file exists from the first moment
        core.save_config(cfg, core.CONFIG_PATH)
        L.info(f"config {'updated' if existed else 'created'}: {core.CONFIG_PATH}")
    except OSError as e:
        L.error(f"could not write the config file: {e}")
    app = QApplication(sys.argv)
    app.setApplicationName("Instant Replay")
    win.set_app_id("InstantReplay.PyIR")
    app.setWindowIcon(app_icon())
    app.setQuitOnLastWindowClosed(False)
    apply_dark_palette(app)
    lock = QLockFile(str(core.APP_DIR / "pyir.lock"))
    lock.setStaleLockTime(0)
    if not lock.tryLock(300):
        L.error("another instance is already running - exiting")
        QMessageBox.warning(None, "Instant Replay", "Instant Replay is already running (check the tray).")
        hub.close()
        return 1
    win_ = MainWindow(cfg, notes)
    L.info(f"startup: window built {(time.perf_counter() - _T0) * 1000:.0f} ms after launch")
    if cfg["start_minimized"] and QSystemTrayIcon.isSystemTrayAvailable():
        L.info("starting hidden in the tray")
    else:
        win_.show()
    code = app.exec()
    lock.unlock()
    return code


if __name__ == "__main__":
    sys.exit(main())
