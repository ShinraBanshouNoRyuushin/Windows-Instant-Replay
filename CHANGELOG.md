# Changelog

All notable changes to **Windows Instant Replay** are documented in this file.

## [v6.0.0-cpp23] — 2026-12-13
### Fixed
- **Scroll/Drag Smear Artifact (#8)**: Permanently eliminated Win32 child-control white-border smearing during scrolling by migrating the desktop UI canvas to GPU-composited OS-Native Microsoft Edge WebView2 (`ICoreWebView2`).
- **Crippled Logging System (#13)**: Restored full verbose `TRACE` logging across the engine (`0.5s` FFmpeg `-progress pipe:2`), `monitor` (5s RSS/RAM/ring/audio telemetry + QUNS fullscreen state), `audio-watch` (default output probe), `watcher` (`ProcessWatcher`), `ring` (reader/snapshot), `audio` (WASAPI open/pump/close), and `overlay`, plus live `log_level` switch restarting `pyir.log` from scratch with field-by-field settings diff.
- **Overlays & HUD Polish (#12)**: Added focus-safe `Recording ON/OFF` `TogglePopup`, widened toast title rects to prevent truncation, clamped initial window dimensions to the monitor work area so the sticky Save Bar is always visible, and deduplicated console log streaming.

### Added
- **Glossy Low-Memory OS-Native WebView2 GUI (#9)**: Statically linked `WebView2LoaderStatic.lib` (single portable `.exe`, 0 extra DLLs, ~27 MB active RAM, `0` listening TCP sockets via in-memory `WebResourceRequested` on `https://wir.local/`, `TrySuspend()` + `EmptyWorkingSet()` when hidden to tray).
- **100% 1:1 Graphical Parity with Python Instant Replay (#10)**: Exact 3 tabs (`Media Metrics`, `System Settings`, `Logs and Console`), all 17 card groups, slide-out `?` Codec & Capture Reference Drawer (all 50 entries), `CommandEditor`, `ProfileManagerWidget`, `HotkeyEdit`, `PathEdit`, `ColorEdit`, independent Export/Filter dropdowns, and glowing `[A]` Archive Mode modal.
- **100% 1:1 Programmatic Backend Parity (#11)**: `ProcessWatcher` auto-record & per-process profiles, `Test capture now (3 s)`, `Test video + audio + segment codecs together`, `Detect GPUs`, `Rescan` WASAPI outputs, `Check for a newer FFmpeg…`, `Copy diagnostics`, `Save diagnostics zip`, and clip retention enforcement.
- **Packaged-Archive Clean-Room Unpack LBBDSA**: Verified on `windows-latest` (`Run #24`, 0 CI annotations, 30/30 programmatic gates, live Dashboard FFmpeg playback progression, 0 TCP ports, 0 lingering processes).

## [v5.0.0-cpp23] — 2026-12-12
- Initial pure native `/SUBSYSTEM:WINDOWS` Win32 + GDI+ desktop build replacing the earlier HTTP webserve tool.
