# Changelog

## [v5.0.0-cpp23] — 2026-12-11 (Pure Native Windows Desktop Edition)

### Complete Architectural Rebuild (Zero Webserve / Zero Browser)
- **Removed** the `v4.0.0-cpp23` local HTTP webserve tool (`src/ui_server.hpp`, `src/ui_assets.hpp`, `ws2_32` socket server, and `msedge.exe --app=...` launcher) and `/SUBSYSTEM:CONSOLE`.
- **Built** a 100% Pure Native Windows C++23 Desktop Application (`/SUBSYSTEM:WINDOWS`, `IMAGE_SUBSYSTEM_WINDOWS_GUI`, PerMonitorV2 DPI `app.manifest`, dark DWM titlebar, `0` listening TCP sockets).
- **Added** native **System Tray (`Shell_NotifyIconW`)** (`src/tray.hpp`) with right-click menu + custom multi-resolution `IDI_APPICON` across `.exe`, titlebar, taskbar, Alt-Tab, System Tray, ClipToast, and Dashboard.
- **Added** native Win32 + GDI+ **Cyberpunk 2077 2.5D HUD Main Window** (`src/desktop_ui.hpp`) covering all 140/140 settings, 50 restart keys, color swatches, live FFmpeg CLI preview, Logs with CRC32 flush/verify & Glowing `[A]` Archive Logs Exporter popup, and all 50/50 Help Reference entries.
- **Added** native Win32 **Desktop Dashboard & Universal FFmpeg Video Player** (`src/dashboard_wnd.hpp`) using real-time `bgr24` -> `StretchDIBits` double-buffered decoding with zero Frame-1 freeze.
- **Upgraded** `NativeClipToast` (`src/overlays.hpp`) to anti-aliased GDI+ beveled Cyberpunk HUD geometry with `WS_EX_NOACTIVATE` + `MA_NOACTIVATE` focus safety.
- **LBBDSA Loop 1 -> Loop 2 Verified** on Windows Server 2025 (`windows-latest`): 0 CI annotations, 0 listening TCP ports, 0 lingering processes, verified pixel-to-pixel across all 6 views + 14.2s `gdigrab` MP4 desktop walkthrough.

## [4.0.0-cpp23] - 2026-12-05
### Added
- Complete 1:1 native Windows C++23 rewrite of `python-instant-replay v4.0` (all 140 settings, 50 restart keys, 16 GUI groups, 50 Help Reference entries).
- Direct Win32 COM WASAPI Loopback audio capture (`IAudioCaptureClient`) with zero Python/`pyaudiowpatch` dependencies.
- Native Win32 memory & resource controls (`EmptyWorkingSet`, `SetPriorityClass`, `SetProcessAffinityMask`, `NtSetInformationProcess` low disk I/O, `GlobalMemoryStatusEx`).
- Native Win32 `RegisterHotKey` manager and focus-safe `WS_EX_NOACTIVATE` Cyberpunk 2077 `ClipToast` overlay.
- Native `windows-latest` GitHub Actions CI/CD + live Win32 LBBDSA (programmatic + pixel-to-pixel visual verification + Permanent Releases).
