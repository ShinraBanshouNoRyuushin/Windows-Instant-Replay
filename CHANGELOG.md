## [9.1.0-cpp23] — 2026-12-13 (1920x1080 Max-Res ScrollView, Column-Clamping & 100% 1:1 Python Parity Polish)
### Fixed
- **Missing Vertical Scrollbars & Cut-Off Lower Groups (#34)**: Replaced conditional direct children inside `ScrollView` with a single unconditional `VerticalLayout` bound via `content-y` and `vertical-scrollbar-policy: always-on`, restoring smooth vertical scrolling to `Buffer and clip output`, `Apply record/save cmd to GUI`, `Folders`, and `Logging`.
- **1920x1080 System Settings 2-Column Blowout & Loose Scaling (#35)**: Strictly clamped 2-column widths (`(parent.width - 30px) / 2`) with `min-width: 0px` across every `GroupCard` and `FieldRow`; made left labels responsive (`210px` at 1080p) to eliminate label truncation; constrained header action buttons and `"Made with Slint"` pill (`horizontal-stretch: 0; width: 124px`).
- **Logs & Console Glyphs & Stale Header (#36)**: Replaced unsupported Unicode glyphs (`▾`, `☑`, `☐`) with crisp ASCII (`v`, `[x]`, `[ ]`), wired programmatic Export/Filter Levels popovers, and fixed the stale `v8.0.0-cpp23` header in `src/log.hpp`.

### Added
- **1:1 Top Menu Bar & Bottom Status Bar (#37)**: Added `File`, `Tools`, and `Help` dropdown menus plus bottom status bar (`FFmpeg: Embedded libav* 9.1` | live `Disk free: XXX.X GB` | live `Clips: N`) matching Python Instant Replay.
- **Interactive Native Win32 Color Picker, Hotkey Recorder & Process Profiles Editor (#38)**: Clickable color swatches (`ChooseColorW`), interactive `Record` hotkey key-capture buttons, and a structured `Process Profiles & Per-Game Colors` modal editor.
- **Max-Resolution 1920x1080 Top/Bottom Scroll LBBDSA Gate (#39)**: Upgraded CI LBBDSA harness to switch `windows-latest` to `1920x1080`, test all 3 tabs side-by-side against Python, and enforce `--strict-scroll` (`media_scroll_diff > 1.5`, `system_scroll_diff > 1.5`).

# Changelog

## v9.0.0-cpp23 — Pure Native Slint 1.19.1 C++23 Cyberpunk 2077 2.5D HUD (Zero WebView2)
- **Removed WebView2 Completely**: Replaced Microsoft Edge WebView2 (`src/webview_ui.hpp`, `src/ui_html.hpp`) with an official **Slint 1.19.1 C++23** native GPU/software-accelerated Cyberpunk 2077 2.5D HUD (`ui/*.slint`, `src/slint_ui.hpp`) — zero Chromium/Edge subprocesses, zero HTTP ports, ultra-low native RAM footprint, and Royalty-Free `"Made with Slint"` attribution badge.
- **100% 1:1 Parity with Original Python Instant Replay (PySide6)**: Mapped all **140 settings** across all **17 groups** (6 Media Metrics + 11 System Settings), all **50 restart keys**, all **50 codec/capture Help Drawer entries**, custom `CodecCombo` (`[value ▾][Test][?]`), `EditableParamCombo`, `CyberToggle`, `CyberColorPicker`, `CyberPathPicker`, interactive `?` Field Help Popovers, and virtualized `TRACE` Logs & Console with Export/Filter/Archive `[A]`.
- **Dedicated Tray Helper Window & Thread-Safe Marshaling**: All background threads marshal updates via `slint::invoke_from_event_loop` + `ComponentWeakHandle`, while a dedicated hidden Win32 helper `HWND` owns `NOTIFYICON_VERSION_4` tray recovery, WTS session lock awareness, and native GDI+ overlays/dashboard.
- **Side-by-Side Pixel-to-Pixel LBBDSA**: Verified side-by-side against original Python Instant Replay (PySide6) running simultaneously on `windows-latest`.

All notable changes to **Windows Instant Replay** are documented in this file.

## [v7.0.0-cpp23] — 2026-12-13
### Added
- **Embedded In-Process C++23 `libav*` 9.1 Media Engine (#14)**: Eliminated external `ffmpeg.exe` / `ffprobe.exe` process spawning by statically linking FFmpeg 9.1 headers and dynamically linking only the 5 core shared libraries (`avcodec-63.dll`, `avformat-63.dll`, `avutil-61.dll`, `swresample-7.dll`, `swscale-10.dll`) — **58.60 MB total portable ZIP** (`0` `ffmpeg.exe` / `ffprobe.exe` required on `PATH`). Supports ALL lossy and lossless video codecs (`H.264/NVENC/AMF/QSV`, `HEVC`, `AV1`, `VP9`, `FFV1`, `HuffYUV`, `UTVideo`, `ProRes`, `Raw`), ALL lossy and lossless audio codecs (`AAC`, `Opus`, `MP3`, `FLAC`, `ALAC`, `PCM S16LE/S24LE`, `s302m`), and ALL 7 containers (`mp4`, `matroska`, `mpegts`, `mov`, `webm`, `flv`, `avi`). Routes `av_log_set_callback` directly into `LogHub` (eliminating `ffmpeg_logs/` disk spam).
- **Native DirectX 11 DXGI Desktop Duplication & Fallback Capture (#15)**: Implemented native `ID3D11Device` + `IDXGIOutputDuplication` capture (`src/dxgi_capture.hpp`) with zero-copy GPU surface handoff, D3D11 staging + Win32 GDI `BitBlt` fallback, and synthetic animated test-pattern generator for headless CI.
- **Crash-Isolated `--engine-worker` Supervisor & Windows Job Object (#16)**: Added supervisor architecture (`src/worker_supervisor.hpp`) with `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`, Win32 Named Pipe (`\\.\pipe\WIR_Engine_<pid>`) JSON IPC, 4-second stuck-frame stall detector (`FrameStallWatchdog`), and zero-orphan teardown.
- **100% Preserved Recording Mechanisms & In-Process Dashboard Player (#17)**: Preserved RAM `ClockRing`, Disk-Backed `ClockRing`, and Disk-Segment modes with zero regression, and upgraded `NativeDashboardWindow` (`src/dashboard_wnd.hpp`) to decode any codec/container in-process via `libavcodec` + `libswscale` (`WM_WIR_DASH_FRAME` live multi-frame rendering, verified `33.702` mean pixel diff across 2.0s playback).

### Fixed (All 6 Production Bugs Audited from `Logs.rar`)
- **Session-Lock / UAC Secure-Desktop Awareness (#18)**: Added `WTSRegisterSessionNotification` (`WM_WTSSESSION_CHANGE`) + `OpenInputDesktop()` detection to cleanly enter `paused_locked` state on lockscreen/UAC with zero retry storms, plus overflow-proof clamped exponential backoff (`std::min(10, 1 << std::min(attempt, 4))`, eliminating `2**1024` `OverflowError`).
- **Transient DXGI Ring Preservation, Hot-Unplug WASAPI & Wall-Clock Audio Pacing (#19)**: Implemented acquire-before-allocate DXGI recovery preserving `ClockRing` history across `DXGI_ERROR_ACCESS_LOST` (`0x887A0026`), `IMMNotificationClient` + `AUDCLNT_E_DEVICE_INVALIDATED` seamless silence fallback & auto-rebind for WASAPI loopback, and `WallClockAudioPacer` with `timeBeginPeriod(1)` eliminating ~35% silence drift.

## [v6.0.0-cpp23] — 2026-12-13
### Fixed
- **Scroll/Drag Smear Artifact (#8)**: Permanently eliminated Win32 child-control white-border smearing during scrolling by migrating the desktop UI canvas to GPU-composited OS-Native Microsoft Edge WebView2 (`ICoreWebView2`).
- **Crippled Logging System (#13)**: Restored full verbose `TRACE` logging across the engine, `monitor`, `audio-watch`, `watcher`, `ring`, `audio`, and `overlay`, plus live `log_level` switch restarting `pyir.log` from scratch with field-by-field settings diff.
- **Overlays & HUD Polish (#12)**: Added focus-safe `Recording ON/OFF` `TogglePopup`, widened toast title rects to prevent truncation, clamped initial window dimensions to the monitor work area, and deduplicated console log streaming.

### Added
- **Glossy Low-Memory OS-Native WebView2 GUI (#9)**: Statically linked `WebView2LoaderStatic.lib` (`0` listening TCP sockets via in-memory `WebResourceRequested` on `https://wir.local/`, `TrySuspend()` + `EmptyWorkingSet()` when hidden to tray).
- **100% 1:1 Graphical & Programmatic Parity with Python Instant Replay (#10, #11)**.

## [v5.0.0-cpp23] — 2026-12-12
- Initial pure native `/SUBSYSTEM:WINDOWS` Win32 + GDI+ desktop build replacing the earlier HTTP webserve tool.
