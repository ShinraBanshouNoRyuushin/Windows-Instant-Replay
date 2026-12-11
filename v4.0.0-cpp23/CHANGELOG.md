# Changelog

## [4.0.0-cpp23] - 2026-12-05
### Added
- Complete 1:1 native Windows C++23 rewrite of `python-instant-replay v4.0` (all 140 settings, 50 restart keys, 16 GUI groups, 50 Help Reference entries).
- Direct Win32 COM WASAPI Loopback audio capture (`IAudioCaptureClient`) with zero Python/`pyaudiowpatch` dependencies.
- Native Win32 memory & resource controls (`EmptyWorkingSet`, `SetPriorityClass`, `SetProcessAffinityMask`, `NtSetInformationProcess` low disk I/O, `GlobalMemoryStatusEx`).
- Native Win32 `RegisterHotKey` manager and focus-safe `WS_EX_NOACTIVATE` Cyberpunk 2077 `ClipToast` overlay.
- Native `windows-latest` GitHub Actions CI/CD + live Win32 LBBDSA (programmatic + pixel-to-pixel visual verification + Permanent Releases).
