<p align="center">
  <img src="docs/assets/hero-banner.svg" alt="Windows Instant Replay C++23 Banner" width="100%" />
</p>

<p align="center">
  <img src="https://img.shields.io/badge/C%2B%2B-23-00f0ff?style=for-the-badge&logo=cplusplus" alt="C++23" />
  <img src="https://img.shields.io/badge/Platform-Windows%2010%2F11%20x64-fcee0a?style=for-the-badge&logo=windows" alt="Windows x64" />
  <img src="https://img.shields.io/badge/Build-GitHub%20Actions%20Win2025-ff003c?style=for-the-badge&logo=githubactions" alt="Windows VM CI" />
  <img src="https://img.shields.io/badge/License-MIT-00f0ff?style=for-the-badge" alt="MIT License" />
</p>

# Windows Instant Replay (`v4.0.0-cpp23`)

A **100% native Windows C++23** circular-buffer screen and WASAPI loopback audio recorder with a **Cyberpunk 2077 2.5D HUD** control suite, focus-safe overlays, and a Universal FFmpeg Dashboard Video Player — ported 1:1 from `python-instant-replay v4.0` with **zero Python runtime** and **zero PySide6/Qt6 DLL bloat**.

## Perpetual One-Liner Windows Download (PowerShell)

Paste this into **Windows PowerShell** to always download and extract the latest Permanent GitHub Release into `WindowsInstantReplay_Latest`:

```powershell
$r = Invoke-RestMethod 'https://api.github.com/repos/ShinraBanshouNoRyuushin/Windows-Instant-Replay/releases/latest'; $a = $r.assets | Where-Object { $_.name -like 'WindowsInstantReplay_*_Win64.zip' } | Select-Object -First 1; $z = Join-Path $env:TEMP $a.name; Invoke-WebRequest -Uri $a.browser_download_url -OutFile $z; Expand-Archive -Path $z -DestinationPath "$PWD\WindowsInstantReplay_Latest" -Force; Remove-Item $z -Force; Write-Host "Ready ($($r.tag_name)): $PWD\WindowsInstantReplay_Latest\WindowsInstantReplay-Cpp23\WindowsInstantReplay.exe" -ForegroundColor Green
```

## Architecture & 1:1 Python-to-C++23 Parity

| Python v4.0 Module | Native C++23 Module | Key Capabilities Preserved & Upgraded |
| :--- | :--- | :--- |
| `pyir_paths.py` | `src/paths.hpp` | Portable exe-adjacent storage + `PYIR_HOME` isolated test mode |
| `pyir_log.py` | `src/log.hpp` | Dedicated writer thread, rotation, IEEE CRC32 `#CHECKPOINT` verification, 20,000-entry per-level ring buffers, 1:1 parity, Individual/Accumulated Folder & `.zip` exporter |
| `pyir_settings.py` | `src/settings.hpp` + `src/settings_data.hpp` | All **140 settings**, **50 restart keys**, v4 `pyir_config.json` backward compatibility, validators, per-game profiles |
| `pyir_win.py` | `src/win_platform.hpp` | Native `GetForegroundWindow`, `SHQueryUserNotificationState` (QUNS), `WS_EX_NOACTIVATE`, `FocusTracker`, `HKCU\...\Run` autostart |
| `pyir_resources.py` | `src/resources.hpp` | Native `EmptyWorkingSet`, `SetPriorityClass`, `SetProcessAffinityMask`, `NtSetInformationProcess` (low disk I/O), `GlobalMemoryStatusEx`, `GetProcessMemoryInfo`, `nvidia-smi` |
| `pyir_hotkeys.py` | `src/hotkeys.hpp` | Native `RegisterHotKey` (`MOD_NOREPEAT`) message-loop thread — zero stuck-Alt keyboard hooks |
| `pyir_ring.py` | `src/ring.hpp` | Native `TsScanner` (PAT/PMT/PTS unwrapping/RAI) + RAM & Disk `ClockRing` (`mpegts`, `matroska`, `mp4`, `nut`) with snapshot pinning |
| `pyir_ffmpeg.py` | `src/ffmpeg.hpp` | Full container/codec compatibility matrix, sample-rate/channel/bitrate enforcement, manual CLI auto-reversion (`enforce_and_parse_cmdline`), codec self-tester |
| `pyir_core.py` | `src/audio_wasapi.hpp` + `src/engine.hpp` | Direct COM **WASAPI Loopback** (`IAudioCaptureClient`), FFmpeg recorder, instant clip saving, metadata, clip listing |
| `pyir_helpdata.py` | `src/helpdata.hpp` | All **50** searchable Video/Audio/Segment/Ring/Capture reference entries |
| `pyir_gui.py` + `pyir_widgets.py` + `pyir_overlays.py` | `src/overlays.hpp` + `src/ui_assets.hpp` + `src/ui_server.hpp` | Native `WS_EX_NOACTIVATE` Cyberpunk `ClipToast`, Cyberpunk 2077 2.5D HUD (all **16 groups**, dynamic accent/contour/scanlines/chromatic aberration/HUD tilt, Checkbox Log Filter, Glowing `[A]` Export Popup), and Dashboard Universal Video Player |

## Building From Source (Windows x64)

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel
.\build\Release\WindowsInstantReplay.exe --self-test
```

## License

MIT License — see [LICENSE](LICENSE).

## Live Windows Server 2025 VM Verification & Screenshots

<p align="center">
  <img src="docs/assets/demo_hud_navigation.gif" alt="Live Windows VM HUD Walkthrough GIF" width="95%" />
</p>

| Media Metrics (Cyberpunk 2077 2.5D HUD) | System Settings & Win32 RAM Trim (`8.9 MB -> 2.1 MB`) |
| :---: | :---: |
| ![Media Metrics](docs/assets/live_media_metrics.png) | ![System Settings](docs/assets/live_system_settings.png) |

| Logs & Console (Glowing `[A]` Archive Export Popup) | Dashboard Overlay (Universal Video Player at Frame 27) |
| :---: | :---: |
| ![Logs and Popups](docs/assets/live_logs_and_popups.png) | ![Dashboard Player](docs/assets/live_dashboard_player.png) |
