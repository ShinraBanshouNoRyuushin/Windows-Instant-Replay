/**
 * Windows Instant Replay v5.0.0-cpp23 (Pure Native Windows Desktop Edition)
 *
 * - /SUBSYSTEM:WINDOWS native Win32 + GDI+ Cyberpunk 2077 2.5D HUD Desktop Application
 * - ZERO HTTP webserve tool, ZERO browser launcher, ZERO console window
 * - Native System Tray Icon (Shell_NotifyIconW) + Custom App Icon on Titlebar/Taskbar/Alt-Tab
 * - Native Desktop Dashboard & Universal FFmpeg Video Player + Focus-Safe ClipToast
 * - Built-in Native Windows VM LBBDSA programmatic self-test suite (--self-test)
 */

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "audio_wasapi.hpp"
#include "dashboard_wnd.hpp"
#include "desktop_ui.hpp"
#include "engine.hpp"
#include "ffmpeg.hpp"
#include "helpdata.hpp"
#include "hotkeys.hpp"
#include "log.hpp"
#include "overlays.hpp"
#include "paths.hpp"
#include "resources.hpp"
#include "ring.hpp"
#include "settings.hpp"
#include "tray.hpp"
#include "win_platform.hpp"

#ifdef _WIN32
#include <objidl.h>
#include <shellapi.h>
#include <windows.h>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>
#endif

using namespace wir;

static int run_windows_self_test() {
    std::cout << "=================================================================\n";
    std::cout << "  WINDOWS INSTANT REPLAY v5.0.0 — PURE NATIVE DESKTOP LBBDSA\n";
    std::cout << "=================================================================\n";

    auto check = [](bool cond, const std::string& label) {
        if (!cond) {
            std::cerr << "[FAIL] " << label << "\n";
            std::exit(1);
        }
        std::cout << "[PASS] " << label << "\n";
    };

    // 1. Settings & Schema Parity (all 140 settings, 50 restart keys, 50 helpdata entries)
    auto defs = default_settings();
    check(defs.size() == 140, "Gate 1a: Exact 140-setting schema parity verified (" + std::to_string(defs.size()) + " keys)");
    check(restart_keys_set().size() == 50, "Gate 1b: Exact 50 restart keys verified");
    check(helpdata_json()["video"].size() == 17 && helpdata_json()["audio"].size() == 14 &&
          helpdata_json()["segment"].size() == 11 && helpdata_json()["ring"].size() == 4 &&
          helpdata_json()["capture"].size() == 4,
          "Gate 1c: All 50 HelpPanel reference entries verified");
    check(validate_all(defs).empty(), "Gate 1d: Default settings pass validate_all() with 0 errors");

    // 2. Native Windows Desktop Binary, Dual-Icon & Memory/Process Controls
#ifdef _WIN32
    wchar_t exe_path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe_path, MAX_PATH);
    UINT icon_count = ExtractIconExW(exe_path, -1, nullptr, nullptr, 0);
    HICON h_big = load_app_icon(32);
    HICON h_sm  = load_app_icon(16);
    check(icon_count >= 1 && h_big != nullptr && h_sm != nullptr,
          "Gate 2a: Embedded multi-res IDI_APPICON verified (ExtractIconExW=" + std::to_string(icon_count) + ")");
    if (h_big) DestroyIcon(h_big);
    if (h_sm)  DestroyIcon(h_sm);

    uint32_t pid = GetCurrentProcessId();
    uint64_t tram = total_ram_mb();
    uint64_t fram = free_ram_mb();
    check(tram > 1024 && fram > 128, "Gate 2b: GlobalMemoryStatusEx telemetry (total=" + std::to_string(tram) + " MB, free=" + std::to_string(fram) + " MB)");

    {
        std::vector<uint8_t> scratch(32 * 1024 * 1024, 0x5A);
        double rss_before = process_rss_mb(0);
        bool trimmed = trim_working_set();
        double rss_after = process_rss_mb(0);
        check(trimmed && rss_before > 20.0 && rss_after < rss_before,
              "Gate 2c: Win32 EmptyWorkingSet memory trim verified (" + std::to_string(rss_before) + " MB -> " + std::to_string(rss_after) + " MB)");
    }

    check(set_process_priority(pid, "above_normal") && get_process_priority(pid) == ABOVE_NORMAL_PRIORITY_CLASS,
          "Gate 2d: Win32 SetPriorityClass(ABOVE_NORMAL) verified");
    check(set_process_priority(pid, "normal") && get_process_priority(pid) == NORMAL_PRIORITY_CLASS,
          "Gate 2e: Win32 SetPriorityClass(NORMAL) restored");

    check(set_process_affinity(pid, {0}) && get_process_affinity(pid) == 1ULL,
          "Gate 2f: Win32 SetProcessAffinityMask(core 0) verified");
    check(set_process_affinity(pid, {}), "Gate 2g: Win32 SetProcessAffinityMask(all cores) restored");

    bool io_low = set_process_io_priority(pid, true);
    bool io_norm = set_process_io_priority(pid, false);
    check(io_low && io_norm, "Gate 2h: Win32 NtSetInformationProcess(ProcessIoPriority low/normal) verified");

    // 3. Win32 RegisterHotKey, FocusTracker, QUNS & Non-Activating GDI+ ClipToast
    HotkeyManager hkm;
    hkm.start();
    std::string hk_err = hkm.set("test_save", "ctrl+shift+alt+f12", [] {});
    check(hk_err.empty(), "Gate 3a: Win32 RegisterHotKey(ctrl+shift+alt+f12) succeeded");
    hkm.remove("test_save");
    hkm.stop();

    auto mons = list_monitors_json();
    check(!mons.empty(), "Gate 3b: Win32 EnumDisplayMonitors detected " + std::to_string(mons.size()) + " display(s)");
    int quns = user_notification_state();
    check(quns >= 1 && quns <= 7, "Gate 3c: Win32 SHQueryUserNotificationState returned valid state " + std::to_string(quns));

    HWND fg_before = GetForegroundWindow();
    NativeClipToast toast;
    toast.show("LBBDSA Focus-Safety Toast", "Verifying GDI+ WS_EX_NOACTIVATE + MA_NOACTIVATE", defs, 500);
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    HWND fg_during = GetForegroundWindow();
    check(fg_before == fg_during, "Gate 3d: NativeClipToast WS_EX_NOACTIVATE did not steal foreground focus");
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
#endif

    // 4. Logging 1:1 Parity, Per-Level Flood Protection, CRC32 Checkpoints & All 3 Export Modes
    auto tmp_dir = std::filesystem::temp_directory_path() / "wir_lbbdsa_test";
    std::error_code ec;
    std::filesystem::remove_all(tmp_dir, ec);
    std::filesystem::create_directories(tmp_dir, ec);

    LogHub test_hub;
    test_hub.start(tmp_dir / "pyir.log", "TRACE", LogOptions{10.0, 3, false, false, true, 1.0, 60.0});
    test_hub.log("ERROR", "app", "UNCAUGHT EXCEPTION\n  Frame 0: test_parity()\n  RuntimeError: synthetic_traceback");
    for (int i = 0; i < 2500; ++i) test_hub.log("TRACE", "engine", "ffmpeg trace flood line " + std::to_string(i));
    auto err_snap = test_hub.snapshot({"ERROR"});
    check(err_snap.size() == 1 && err_snap[0].message.find("synthetic_traceback") != std::string::npos,
          "Gate 4a: Per-level ring buffer preserved ERROR traceback across 2,500 TRACE lines");

    auto exp1 = test_hub.export_logs_by_levels(tmp_dir, {"ERROR", "INFO"}, "Individual", false);
    auto exp2 = test_hub.export_logs_by_levels(tmp_dir, {"ERROR", "INFO"}, "Individual", true);
    auto exp3 = test_hub.export_logs_by_levels(tmp_dir, {"ERROR", "WARNING", "INFO"}, "Accumulated", true);
    check(std::filesystem::is_directory(exp1["path"].get<std::string>()) &&
          std::filesystem::is_regular_file(exp2["path"].get<std::string>()) &&
          std::filesystem::is_regular_file(exp3["path"].get<std::string>()),
          "Gate 4b: All 3 Log Export modes (Individual Folder, Individual ZIP, Accumulated ZIP) verified");

    test_hub.close();
    auto vrep = verify_log_file(tmp_dir / "pyir.log");
    check(vrep.ok && vrep.checkpoints >= 1 && vrep.checkpoint_failures == 0,
          "Gate 4c: CRC32 #CHECKPOINT log integrity verification passed (" + std::to_string(vrep.lines) + " lines, " + std::to_string(vrep.checkpoints) + " checkpoints)");

    // 5. Container/Codec Hard Compatibility Matrix & CLI Auto-Reversion
    check(!container_supports_audio("mpegts", "pcm_s16le") && container_supports_audio("mpegts", "s302m"),
          "Gate 5a: MPEG-TS rejects raw pcm_s16le and allows s302m");
    check(!container_supports_video("mpegts", "av1_nvenc") && container_supports_video("matroska", "av1_nvenc"),
          "Gate 5b: MPEG-TS rejects AV1 while Matroska allows AV1");
    auto cli_res = enforce_and_parse_cmdline("ffmpeg -i in -c:v av1_nvenc -c:a pcm_s16le -ar 44100 -ac 1 -f mpegts pipe:1", defs, "record");
    check(cli_res.reversions.size() >= 3 && cli_res.sanitized_cmd.find("pcm_s16le") == std::string::npos,
          "Gate 5c: Manual CLI edit auto-reverted " + std::to_string(cli_res.reversions.size()) + " invalid parameter(s)");

    // 6. ClockRing (RAM & Disk) + Real FFmpeg Synthetic Capture -> Ring -> Clip Save -> ffprobe
    for (const auto& fmt : std::vector<std::string>{"mpegts", "matroska", "mp4", "nut"}) {
        ClockRing cr({}, 2 * 1024 * 1024, 30.0, true, fmt, 2.0);
        std::vector<uint8_t> dummy(4096, 0x47);
        cr.feed(dummy.data(), dummy.size());
        check(cr.bytes_in() == 4096, "Gate 6a: ClockRing RAM buffer verified for format=" + fmt);
        cr.close();
    }

    auto tools = resolve_ffmpeg_tools("essentials", "");
    if (tools.ok()) {
        nlohmann::json rec_cfg = defs;
        rec_cfg["work_dir"] = (tmp_dir / "Instant Replay").string();
        rec_cfg["video_encoder"] = "libx264";
        rec_cfg["preset"] = "ultrafast";
        rec_cfg["fps"] = 30;
        rec_cfg["ring_storage"] = "memory";
        rec_cfg["ring_size_mb"] = 16;
        rec_cfg["clip_seconds"] = 2;

        ReplayEngine eng(rec_cfg);
        check(eng.start(true), "Gate 6b: ReplayEngine started live FFmpeg recording into RAM ClockRing");
        std::this_thread::sleep_for(std::chrono::milliseconds(2600));
        auto saved = eng.save_clip_now(2.0);
        eng.stop();
        check(saved.value("ok", false), "Gate 6c: Instant clip saved from RAM ClockRing (" + saved.value("name", std::string("")) + ")");
        double dur = probe_duration_seconds(tools.ffprobe, saved["path"].get<std::string>());
        check(dur >= 0.5, "Gate 6d: ffprobe verified playable saved MP4 clip duration=" + std::to_string(dur) + "s");
    } else {
        std::cout << "[INFO] Gate 6b-d skipped: ffmpeg.exe not found\n";
    }

    std::filesystem::remove_all(tmp_dir, ec);
    std::cout << "=================================================================\n";
    std::cout << "  ALL PURE NATIVE DESKTOP C++23 LBBDSA PROGRAMMATIC GATES PASSED!\n";
    std::cout << "=================================================================\n";
    return 0;
}

#ifdef _WIN32
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argv_w = CommandLineToArgvW(GetCommandLineW(), &argc);

    bool self_test = false;
    bool start_minimized_arg = false;
    bool seed_demo_clip = false;

    for (int i = 1; i < argc; ++i) {
        std::string a = wide_to_utf8(argv_w[i]);
        if (a == "--self-test") self_test = true;
        else if (a == "--minimized") start_minimized_arg = true;
        else if (a == "--seed-demo-clip") seed_demo_clip = true;
    }
    if (argv_w) LocalFree(argv_w);

    // Initialize GDI+ for anti-aliased Cyberpunk 2077 2.5D HUD rendering
    Gdiplus::GdiplusStartupInput gdip_in{};
    ULONG_PTR gdip_tok = 0;
    Gdiplus::GdiplusStartup(&gdip_tok, &gdip_in, nullptr);

    if (self_test) {
        HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD ft = hOut ? GetFileType(hOut) : FILE_TYPE_UNKNOWN;
        if (ft != FILE_TYPE_PIPE && ft != FILE_TYPE_DISK) {
            if (AttachConsole(ATTACH_PARENT_PROCESS)) {
                FILE* fp = nullptr;
                freopen_s(&fp, "CONOUT$", "w", stdout);
                freopen_s(&fp, "CONOUT$", "w", stderr);
            }
        }
        int rc = run_windows_self_test();
        std::cout.flush();
        std::cerr.flush();
        Gdiplus::GdiplusShutdown(gdip_tok);
        return rc;
    }

    // Single-instance guard: bring existing native window to front if already running
    HANDLE h_mutex = CreateMutexW(nullptr, TRUE, L"Local\\WindowsInstantReplay_v5_SingleInstance");
    if (h_mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(L"WIR_NativeDesktopMainWnd", nullptr);
        if (existing) {
            ShowWindow(existing, SW_SHOWNORMAL);
            SetForegroundWindow(existing);
        }
        CloseHandle(h_mutex);
        Gdiplus::GdiplusShutdown(gdip_tok);
        return 0;
    }

    set_app_id("InstantReplay.WinCpp23.Desktop");
    auto loaded = load_config(app_paths().config_path);
    nlohmann::json cfg = loaded.cfg;

    LogOptions lo{
        cfg.value("log_max_size_mb", 10.0),
        cfg.value("log_backups", 3),
        cfg.value("log_compress", false),
        cfg.value("log_rotate_on_start", true),
        cfg.value("log_integrity", true),
        static_cast<double>(cfg.value("log_fsync_seconds", 5)),
        60.0
    };
    log_hub().start(app_paths().log_path, cfg.value("log_level", std::string("INFO")), lo);
    save_config(cfg, app_paths().config_path);
    apply_self_resources(cfg);

    FocusTracker focus;
    focus.start();

    ReplayEngine engine(cfg);
    engine.focus_provider = [&] { return focus.snapshot(); };

    // Optional synthetic clip seed for CI LBBDSA Dashboard video playback verification
    if (seed_demo_clip) {
        nlohmann::json rec_cfg = cfg;
        rec_cfg["video_encoder"] = "libx264";
        rec_cfg["preset"] = "ultrafast";
        rec_cfg["fps"] = 30;
        rec_cfg["ring_storage"] = "memory";
        rec_cfg["ring_size_mb"] = 16;
        rec_cfg["clip_seconds"] = 3;
        ReplayEngine seeder(rec_cfg);
        if (seeder.start(true)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(3200));
            seeder.save_clip_now(3.0);
            seeder.stop();
        }
    }

    NativeClipToast toast;
    engine.on_clip_saved = [&](const std::string& path, double secs) {
        if (cfg.value("notifier_enabled", true)) {
            toast.show("Instant Replay — Clip Saved",
                       std::filesystem::path(path).filename().string() + " (" + std::to_string(static_cast<int>(secs)) + " s)",
                       cfg);
        }
    };

    HotkeyManager hotkeys;
    hotkeys.start();
    hotkeys.set("save", cfg.value("hotkey", std::string("alt+f10")), [&] { engine.save_clip_now(); });
    hotkeys.set("toggle", cfg.value("toggle_hotkey", std::string("ctrl+shift+f10")), [&] {
        if (engine.is_running()) engine.stop();
        else engine.start(false);
    });

    int rc = 0;
    try {
        NativeDesktopApp app(cfg, engine, toast, hotkeys);
        rc = app.run(start_minimized_arg || cfg.value("start_minimized", false));
    } catch (const std::exception& ex) {
        log_hub().log("ERROR", "app", std::string("Fatal exception in NativeDesktopApp: ") + ex.what());
        rc = 2;
    } catch (...) {
        log_hub().log("ERROR", "app", "Unknown fatal exception in NativeDesktopApp");
        rc = 3;
    }

    hotkeys.stop();
    engine.stop();
    focus.stop();
    log_hub().close();
    if (h_mutex) CloseHandle(h_mutex);
    Gdiplus::GdiplusShutdown(gdip_tok);
    return rc;
}
#else
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--self-test") return run_windows_self_test();
    }
    std::cout << "Windows Instant Replay v5.0.0 requires Windows to run the native Win32 Desktop UI.\n";
    return 0;
}
#endif
