# Windows Instant Replay (`v6.0.0-cpp23`)

**Glossy OS-Native Microsoft Edge WebView2 Cyberpunk 2077 2.5D HUD Desktop Application** written in modern **C++23** — delivering **100% 1:1 graphical, programmatic, and verbose `TRACE` logging parity** with Python Instant Replay at a **~27 MB RAM footprint** and **zero listening TCP sockets (`0 HTTP ports`)**.

![Media Metrics HUD](docs/assets/01_media_metrics_top.png)

## Highlights in `v6.0.0-cpp23`
- **Zero Scroll-Smear Artifacts**: Replaced native Win32 child-control scroll panes with GPU-composited **OS-Native Microsoft Edge WebView2 (`ICoreWebView2`)** statically linked via `WebView2LoaderStatic.lib` (single portable `.exe`, 0 extra DLLs).
- **Zero HTTP Server (`0` Listening TCP Ports)**: Serves the Cyberpunk 2077 2.5D HUD purely in-memory via `WebResourceRequested` (`https://wir.local/`) + native bidirectional `PostWebMessageAsJson` IPC.
- **Ultra-Low Memory Footprint**: ~27 MB active working set + `ICoreWebView2_3::TrySuspend()` and Win32 `EmptyWorkingSet()` when hidden to the System Tray.
- **100% 1:1 Graphical Parity**: Exact 3 tabs (`Media Metrics` 6 groups, `System Settings` 11 groups, `Logs and Console`), slide-out `?` Codec & Capture Reference Drawer (50 entries), `CommandEditor` with auto-reversion, interactive `ProfileManagerWidget`, `HotkeyEdit`, `PathEdit`, `ColorEdit`, independent Export & Filter popups, and glowing `[A]` Archive Modal (Individual Folder, Individual `.ZIP`, Accumulated `.ZIP`).
- **100% 1:1 Programmatic Backend Parity**: `ProcessWatcher` (Auto-Record & per-process game profiles), `Test capture now (3 s)`, `Test video + audio + segment codecs together`, `Detect GPUs`, `Rescan` WASAPI outputs, `Check for a newer FFmpeg…`, `Copy diagnostics` & `Save diagnostics zip`, live `log_level` restart-from-scratch with field-by-field settings diff, and clip retention enforcement.
- **Full Verbose `TRACE` Logging**: Live 0.5s FFmpeg `-progress pipe:2`, 5s `monitor` resource/audio/ring telemetry, `audio-watch` default output probe, `ProcessWatcher` heartbeat, ring reader/snapshot traces, and overlay traces — backed by CRC32 `#CHECKPOINT` integrity verification.
- **Focus-Safe Overlays & Native Dashboard**: Chamfered Cyberpunk 2077 `ClipToast` & `Recording ON/OFF` `TogglePopup` (`WS_EX_NOACTIVATE | MA_NOACTIVATE`) + Native Desktop Dashboard with Universal FFmpeg Video Player.

## Screenshots
| System Settings (Zero-Smear Scroll) | Slide-Out `?` Codec Reference (50) |
|---|---|
| ![System Settings](docs/assets/04_system_settings_scrolled.png) | ![Help Drawer](docs/assets/05_help_drawer.png) |

| Logs & Live `TRACE` Console + Overlays | Native Dashboard Universal Player |
|---|---|
| ![Logs & Overlays](docs/assets/08_toggle_popup_overlay.png) | ![Dashboard Player](docs/assets/10_dashboard_play_t1.png) |

## Quick Start
1. Download `WindowsInstantReplay_v6.0.0_Cpp23_Win64.zip` from [GitHub Releases](https://github.com/ShinraBanshouNoRyuushin/Windows-Instant-Replay/releases/latest).
2. Extract anywhere and run `WindowsInstantReplay.exe` (single portable binary, requires Windows 10/11 built-in Edge WebView2 Runtime).
3. Press `Alt+F10` to save a clip, `F8` to toggle recording, or `Alt+F9` to open the Clips Dashboard.
