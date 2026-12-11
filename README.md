# Windows Instant Replay (`v5.0.0-cpp23` — Pure Native Windows Desktop Edition)

[![Build & Native Desktop LBBDSA](https://github.com/ShinraBanshouNoRyuushin/Windows-Instant-Replay/actions/workflows/ci_build_and_release.yml/badge.svg)](https://github.com/ShinraBanshouNoRyuushin/Windows-Instant-Replay/actions/workflows/ci_build_and_release.yml)
[![Release](https://img.shields.io/github/v/release/ShinraBanshouNoRyuushin/Windows-Instant-Replay?color=fcee0a&labelColor=0a0b10)](https://github.com/ShinraBanshouNoRyuushin/Windows-Instant-Replay/releases/latest)
[![Platform](https://img.shields.io/badge/Platform-Windows%2010%2F11%20x64-00f0ff?labelColor=0a0b10)](https://github.com/ShinraBanshouNoRyuushin/Windows-Instant-Replay)
[![Architecture](https://img.shields.io/badge/Architecture-Pure%20Native%20Win32%20%2B%20GDI%2B%20C%2B%2B23-00ff9f?labelColor=0a0b10)](https://github.com/ShinraBanshouNoRyuushin/Windows-Instant-Replay)

**Windows Instant Replay** is a **100% Pure Native Windows C++23 Desktop Application** (`/SUBSYSTEM:WINDOWS`, `IMAGE_SUBSYSTEM_WINDOWS_GUI`) for continuous low-latency ShadowPlay-style rolling-buffer screen & audio replay capture.

> **v5.0.0 Architectural Rebuild**: Completely rebuilt from scratch as a standalone native Win32 + GDI+ desktop application with a Cyberpunk 2077 2.5D HUD aesthetic. **Zero local HTTP webserve tool (`0` listening TCP sockets), zero browser launcher (`msedge.exe`), zero console window**, and full custom multi-resolution icon (`IDI_APPICON`) across the executable, titlebar, taskbar, Alt-Tab switcher, native System Tray (`Shell_NotifyIconW`), focus-safe ClipToast, and Dashboard window.

---

## Live Windows Server 2025 Desktop Verification (`v5.0.0-cpp23`)

![Cyberpunk 2077 2.5D HUD Navigation Demo](docs/assets/demo_hud_navigation.gif)

| Media Metrics (54 Settings + Live CLI) | System Settings (86 Settings + Swatches) |
| :---: | :---: |
| ![Media Metrics](docs/assets/live_media_metrics.png) | ![System Settings](docs/assets/live_system_settings.png) |

| Logs, CRC32 Integrity & `[A]` Archive Exporter | Help Reference (All 50 Codec/Container Notes) |
| :---: | :---: |
| ![Logs and Archive Popup](docs/assets/live_logs_and_popups.png) | ![Help Reference](docs/assets/live_help_drawer.png) |

| Focus-Safe `WS_EX_NOACTIVATE` ClipToast + Taskbar Icon | Native Desktop Dashboard & Universal FFmpeg Player |
| :---: | :---: |
| ![Focus-Safe ClipToast](docs/assets/live_clip_toast.png) | ![Dashboard Universal Player](docs/assets/live_dashboard_player.png) |

---

## Core Architecture & Capabilities

- **100% Pure Native Windows Desktop (`/SUBSYSTEM:WINDOWS`)**: Compiled with MSVC C++23 (`std:c++latest`), PerMonitorV2 DPI awareness (`app.manifest`), dark DWM titlebar, and zero HTTP/browser runtime dependencies (`0` listening TCP ports verified in CI).
- **Dual-Icon Native Integration**: Embedded multi-resolution `IDI_APPICON` (`16px`–`256px`) rendered on the `.exe` binary, window titlebar, Windows Taskbar, Alt-Tab switcher, and native **System Tray (`Shell_NotifyIconW`)** with full right-click context menu (Open HUD, Open Dashboard, Start/Stop Recording, Save Clip, Trim RAM, Exit).
- **140/140 Setting Schema & 50 Restart-Key Parity**: Complete 1:1 parity with the original 11-group schema (`video`, `audio`, `output`, `system`, `resources`, `notifier`, `dashboard`, `auto`, `logging`, `general`, `paths`), hard container/codec compatibility matrix, and automatic CLI override sanitization.
- **Native Desktop Dashboard & Universal FFmpeg Player**: Dedicated Win32 + GDI+ Dashboard window with clip browser, seek bar, Play/Pause/Restart controls, and a real-time FFmpeg `bgr24` -> `StretchDIBits` double-buffered decoder (zero Frame-1 freeze; verified live frame progression on Windows Server 2025).
- **Focus-Safe Beveled Cyberpunk `ClipToast` (`WS_EX_NOACTIVATE` + `MA_NOACTIVATE`)**: Anti-aliased GDI+ beveled toast overlay that never steals foreground focus from exclusive-fullscreen or borderless games.
- **Per-Level Ring Logging, CRC32 `#CHECKPOINT` Verification & Glowing `[A]` Archive Exporter**: Flood-protected per-level log rings (`TRACE`, `INFO`, `WARNING`, `ERROR`), instant synchronous flush + CRC32 verification, and all 3 archive export modes (Individual Folder, Individual `.ZIP`, Accumulated `.ZIP`).
- **Windows Resource & Memory Controls**: Native `EmptyWorkingSet` RAM trimming (verified `24.30 MB -> 0.08 MB`), `SetPriorityClass`, `SetProcessAffinityMask`, and `NtSetInformationProcess(ProcessIoPriority)` low disk I/O priority.

---

## Quick Start

1. Download **`WindowsInstantReplay_v5.0.0_Cpp23_Win64.zip`** from the [Latest Release](https://github.com/ShinraBanshouNoRyuushin/Windows-Instant-Replay/releases/latest) and verify its SHA-256 hash against `SHA256SUMS.txt`.
2. Extract and run **`WindowsInstantReplay.exe`** (ensure `ffmpeg.exe` & `ffprobe.exe` are in PATH or configured under `System Settings -> FFmpeg location`).
3. Optional CLI flags:
   - `--minimized` — launch directly into the Windows System Tray.
   - `--self-test` — execute the built-in 6-gate native Windows programmatic LBBDSA verification suite.

---

## Building from Source (Windows x64, MSVC C++23)

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --parallel
.uild\Release\WindowsInstantReplay.exe --self-test
```

---

## Hardware-Only Caveats (CI VM vs. Physical Windows PC)

GitHub Actions `windows-latest` (Windows Server 2025) runners verify every native Win32, GDI+, PE GUI subsystem, System Tray, focus-safe `ClipToast`, `ClockRing` (all 4 containers), live FFmpeg `testpattern` capture -> clip save -> `ffprobe` playback, Dashboard live frame decoding, CRC32 logging, and zero-orphan teardown gate. Physical GPU hardware encoders (`h264_nvenc` / `hevc_nvenc` / `av1_nvenc` / AMF / QSV), `ddagrab` GPU Desktop Duplication, and physical WASAPI audio output speakers require a physical Windows GPU/audio endpoint.

---

## Version History & Archive

- Current release: **`v5.0.0-cpp23`** (Pure Native Windows C++23 Desktop Edition)
- Archived versions: see [`old-versions`](https://github.com/ShinraBanshouNoRyuushin/Windows-Instant-Replay/tree/old-versions) branch and [`CHANGELOG.md`](CHANGELOG.md).
