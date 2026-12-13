# Windows Instant Replay (`v7.0.0-cpp23`)

**Corporate-Grade Native C++23 Instant Replay Engine with Embedded In-Process `libav*` 9.1, Native DXGI Desktop Duplication, Crash-Isolated Job-Object Worker, and Glossy OS-Native WebView2 Cyberpunk 2077 2.5D HUD** — **zero external `ffmpeg.exe` / `ffprobe.exe` required** and **zero listening TCP sockets (`0 HTTP ports`)**.

![Media Metrics HUD](docs/assets/01_media_metrics_top.png)

## Highlights in `v7.0.0-cpp23`
- **Embedded In-Process `libav*` 9.1 Media Engine (Zero `ffmpeg.exe`)**: Links directly against `avcodec-63.dll`, `avformat-63.dll`, `avutil-61.dll`, `swresample-7.dll`, and `swscale-10.dll` (**58.60 MB total portable ZIP**). Covers **ALL** lossy and lossless video codecs (`H.264/NVENC/AMF/QSV`, `HEVC`, `AV1`, `VP9`, `FFV1`, `HuffYUV`, `UTVideo`, `ProRes`, `Raw`), **ALL** lossy and lossless audio codecs (`AAC`, `Opus`, `MP3`, `FLAC`, `ALAC`, `PCM`, `s302m`), and **ALL 7 containers** (`mp4`, `matroska`, `mpegts`, `mov`, `webm`, `flv`, `avi`) with `av_log_set_callback` routed directly into `LogHub`.
- **Native DirectX 11 DXGI Desktop Duplication**: Captures frames directly via `ID3D11Device` + `IDXGIOutputDuplication` with automatic D3D11 staging + Win32 GDI `BitBlt` fallback and acquire-before-allocate recovery that preserves your rolling `ClockRing` across transient `DXGI_ERROR_ACCESS_LOST` (`0x887A0026`) mode switches.
- **Crash-Isolated `--engine-worker` Supervisor + Windows Job Object**: Encodes inside a Job-Object-bound worker (`JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`) over Win32 Named Pipes (`\\.\pipe\WIR_Engine_<pid>`) with a **4-second stuck-frame stall watchdog** (`FrameStallWatchdog`) and **zero orphan processes** on crash or exit.
- **Hardened Production Stability (6 `Logs.rar` Fixes)**:
  - **Session-Lock & UAC Secure-Desktop Awareness**: `WTSRegisterSessionNotification` + `OpenInputDesktop()` transitions cleanly to `paused_locked` with zero retry storms.
  - **Overflow-Proof Clamped Backoff**: `std::min(10, 1 << std::min(attempt, 4))` — immune to exponential overflow even after 1,000,000+ retries.
  - **Hot-Unplug-Safe WASAPI Loopback**: `IMMNotificationClient` + mid-stream `AUDCLNT_E_DEVICE_INVALIDATED` seamless silence fallback and auto-rebind.
  - **Wall-Clock-Anchored Audio Silence Pacer**: `WallClockAudioPacer` + `timeBeginPeriod(1)` eliminates ~35% sleep-drift desync.
- **100% Preserved Recording Modes & Glossy WebView2 HUD**: Full RAM `ClockRing`, Disk-Backed `ClockRing`, and Disk-Segment modes; exact 3-tab Cyberpunk 2077 2.5D HUD (`Media Metrics`, `System Settings`, `Logs and Console`), `?` Codec Reference Drawer (50 entries), focus-safe `ClipToast` & `TogglePopup`, verbose `TRACE` logging with CRC32 `#CHECKPOINT` integrity, and **in-process `libavcodec` Native Dashboard Universal Player**.

## Screenshots
| System Settings (Zero-Smear Scroll) | Slide-Out `?` Codec Reference (50) |
|---|---|
| ![System Settings](docs/assets/04_system_settings_scrolled.png) | ![Help Drawer](docs/assets/05_help_drawer.png) |

| Logs & Live `TRACE` Console + Overlays | Native Dashboard In-Process `libav*` Player |
|---|---|
| ![Logs & Overlays](docs/assets/08_toggle_popup_overlay.png) | ![Dashboard Player](docs/assets/10_dashboard_play_t1.png) |

## Quick Start
1. Download `WindowsInstantReplay_v7.0.0_Cpp23_Win64.zip` from [GitHub Releases](https://github.com/ShinraBanshouNoRyuushin/Windows-Instant-Replay/releases/latest) (58.60 MB — completely self-contained, no `ffmpeg.exe` needed!).
2. Extract anywhere and run `WindowsInstantReplay.exe` (requires Windows 10/11 built-in Edge WebView2 Runtime).
3. Press `Alt+F10` to save a clip, `F8` to toggle recording, or `Alt+F9` to open the Clips Dashboard.
