<div align="center">
  <img src="docs/assets/hero-banner.webp" alt="Windows Instant Replay" width="100%" />
  <br /><br />
  <a href="https://github.com/ShinraBanshouNoRyuushin/Windows-Instant-Replay/releases/latest"><img src="https://img.shields.io/github/v/release/ShinraBanshouNoRyuushin/Windows-Instant-Replay?style=flat-square&color=FF2E63" alt="Release" /></a>
  <a href="https://github.com/ShinraBanshouNoRyuushin/Windows-Instant-Replay/actions"><img src="https://img.shields.io/github/actions/workflow/status/ShinraBanshouNoRyuushin/Windows-Instant-Replay/ci.yml?branch=Master&style=flat-square" alt="CI" /></a>
  <img src="https://img.shields.io/badge/C%2B%2B-23-00599C?style=flat-square" alt="C++23" />
  <img src="https://img.shields.io/badge/RAM-2.1_MB_idle-10B981?style=flat-square" alt="RAM" />
  <a href="LICENSE"><img src="https://img.shields.io/github/license/ShinraBanshouNoRyuushin/Windows-Instant-Replay?style=flat-square" alt="License" /></a>
  <br /><br />
  <p><b>Always-on instant replay for Windows without Electron, overlay bloat, or background telemetry.</b></p>
  <p><a href="https://github.com/ShinraBanshouNoRyuushin/Windows-Instant-Replay/releases/latest">Download Latest</a> · <a href="https://shinrabanshounoryuushin.github.io/projects/Windows-Instant-Replay/">Project Page</a> · <a href="https://github.com/ShinraBanshouNoRyuushin/Windows-Instant-Replay/tree/old-versions">Archive</a></p>
</div>

<div align="center">
  <img src="docs/assets/demo_hud_navigation.gif" alt="Windows Instant Replay HUD Demo" width="88%" />
</div>

## Why this exists

GPU vendor overlays and Electron recorders eat hundreds of megabytes of RAM, steal focus mid-game, and randomly drop audio tracks. Windows Instant Replay replaces that with a single native C++23 executable using a circular RAM/disk buffer (`ClockRing`), direct COM WASAPI loopback audio, and a focus-safe (`WS_EX_NOACTIVATE`) toast HUD.

## Quick Install

```powershell
$r = Invoke-RestMethod "https://api.github.com/repos/ShinraBanshouNoRyuushin/Windows-Instant-Replay/releases/latest"
$a = $r.assets | Where-Object { $_.name -like "*Win64.zip" } | Select-Object -First 1
Invoke-WebRequest $a.browser_download_url -OutFile "$env:TEMP\wir.zip"
Expand-Archive "$env:TEMP\wir.zip" "$env:LOCALAPPDATA\WindowsInstantReplay" -Force
```

## Specs & Measurements

| Metric | Value |
| --- | --- |
| Idle footprint | `8.9 MB` active / `2.1 MB` after `EmptyWorkingSet` |
| Audio capture | Direct COM WASAPI Loopback (`IAudioCaptureClient`) |
| Replay buffer | Lock-free RAM or Disk `ClockRing` |
| Configurable options | `140` settings across `16` HUD groups + `50` hot-restart keys |
| Toast overlay | `WS_EX_NOACTIVATE` (never steals game focus) |
| Built-in viewer | Universal FFmpeg Dashboard player + `[A]` archive shortcut |

## Screenshots

| Dashboard Player | Media & Metrics |
| :---: | :---: |
| ![Dashboard Player](docs/assets/live_dashboard_player.png) | ![Media Metrics](docs/assets/live_media_metrics.png) |
| **System Settings** | **Logs & Toast Popups** |
| ![System Settings](docs/assets/live_system_settings.png) | ![Logs and Popups](docs/assets/live_logs_and_popups.png) |

<details>
<summary><b>Build from Source & Version History</b></summary>

```powershell
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

- [CHANGELOG.md](CHANGELOG.md) · [Old Versions](https://github.com/ShinraBanshouNoRyuushin/Windows-Instant-Replay/tree/old-versions) · [Legacy Python Prototype](https://github.com/ShinraBanshouNoRyuushin/Application-Development-Laboratory-Repository/tree/python-instant-replay)
- Licensed under [MIT](LICENSE).
</details>
