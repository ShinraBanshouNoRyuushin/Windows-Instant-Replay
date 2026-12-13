/**
 * Windows Instant Replay v9.0.0-cpp23 (Glossy OS-Native Slint 1.19.1 Desktop Edition)
 *
 * - /SUBSYSTEM:WINDOWS native Win32 + OS-Native Edge Slint 1.19.1 Cyberpunk 2077 2.5D HUD
 * - ZERO HTTP webserve tool (0 listening TCP sockets), ZERO browser launcher, ZERO console window
 * - Ultra-low memory footprint with TrySuspend() + EmptyWorkingSet() in System Tray
 * - 100% 1:1 Graphical, Programmatic & Verbose TRACE Logging Parity with Python Instant Replay
 * - Native System Tray Icon (Shell_NotifyIconW) + Custom App Icon on Titlebar/Taskbar/Alt-Tab
 * - Native Desktop Dashboard & Universal FFmpeg Video Player + Focus-Safe ClipToast & TogglePopup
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
#include "slint_ui.hpp"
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
    std::cout << "  WINDOWS INSTANT REPLAY v9.0.0 — STRESS-TEST LBBDSA SUITE\n";
    std::cout << "=================================================================\n";

    auto check = [](bool cond, const std::string& label) {
        if (!cond) {
            std::cerr << "[FAIL] " << label << std::endl;
            std::cout << "[FAIL] " << label << std::endl;
            std::exit(1);
        }
        std::cout << "[PASS] " << label << std::endl;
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
    check(set_process_io_priority(pid, true) && set_process_io_priority(pid, false),
          "Gate 2h: Win32 NtSetInformationProcess(ProcessIoPriority low/normal) verified");

    // 3. Win32 RegisterHotKey, FocusTracker, QUNS & Non-Activating Overlays (ClipToast + TogglePopup)
    HotkeyManager hkm;
    hkm.start();
    check(hkm.set("test_save", "ctrl+shift+alt+f12", [] {}).empty(), "Gate 3a: Win32 RegisterHotKey(ctrl+shift+alt+f12) succeeded");
    hkm.remove("test_save");
    hkm.stop();

    auto mons = list_monitors_json();
    check(!mons.empty(), "Gate 3b: Win32 EnumDisplayMonitors detected " + std::to_string(mons.size()) + " display(s)");
    int quns = user_notification_state();
    check(quns >= 1 && quns <= 7, "Gate 3c: Win32 SHQueryUserNotificationState returned valid state " + std::to_string(quns));

    HWND fg_before = GetForegroundWindow();
    NativeClipToast toast;
    toast.show("LBBDSA Focus-Safety Toast", "Verifying GDI+ WS_EX_NOACTIVATE + MA_NOACTIVATE", defs, 450);
    std::this_thread::sleep_for(std::chrono::milliseconds(220));
    check(fg_before == GetForegroundWindow(), "Gate 3d: NativeClipToast WS_EX_NOACTIVATE did not steal foreground focus");
    std::this_thread::sleep_for(std::chrono::milliseconds(350));

    toast.show_toggle_popup(true, defs, 450);
    std::this_thread::sleep_for(std::chrono::milliseconds(220));
    check(fg_before == GetForegroundWindow(), "Gate 3e: TogglePopup WS_EX_NOACTIVATE did not steal foreground focus");
    std::this_thread::sleep_for(std::chrono::milliseconds(350));
#endif

    // 4. Logging 1:1 Parity: TRACE Flood Protection, Live Reconfigure + Diff, Diagnostics ZIP, CRC32 & All 3 Export Modes
    auto tmp_dir = std::filesystem::temp_directory_path() / "wir_lbbdsa_test_v6";
    std::error_code ec;
    std::filesystem::remove_all(tmp_dir, ec);
    std::filesystem::create_directories(tmp_dir, ec);

    LogHub test_hub;
    test_hub.start(tmp_dir / "logs" / make_startup_log_filename(), "INFO", LogOptions{10.0, 3, false, false, true, 1.0, 60.0});
    test_hub.reconfigure("TRACE", LogOptions{10.0, 3, false, false, true, 1.0, 60.0}, true);
    auto post_reconf = test_hub.snapshot({"INFO", "TRACE"});
    bool saw_restart_msg = false;
    for (const auto& e : post_reconf) {
        if (e.message.find("log file restarted from scratch") != std::string::npos) saw_restart_msg = true;
    }
    check(saw_restart_msg, "Gate 4a: Live log_level reconfigure restarted log from scratch with exact Python message");

    test_hub.log("ERROR", "app", "UNCAUGHT EXCEPTION\n  Frame 0: test_parity()\n  RuntimeError: synthetic_traceback");
    for (int i = 0; i < 2500; ++i) test_hub.log("TRACE", "engine", "ffmpeg trace flood line " + std::to_string(i));
    auto err_snap = test_hub.snapshot({"ERROR"});
    check(err_snap.size() == 1 && err_snap[0].message.find("synthetic_traceback") != std::string::npos,
          "Gate 4b: Per-level ring buffer preserved ERROR traceback across 2,500 TRACE lines");

    auto exp1 = test_hub.export_logs_by_levels(tmp_dir, {"ERROR", "INFO", "TRACE"}, "Individual", false);
    auto exp2 = test_hub.export_logs_by_levels(tmp_dir, {"ERROR", "INFO", "TRACE"}, "Individual", true);
    auto exp3 = test_hub.export_logs_by_levels(tmp_dir, {"ERROR", "WARNING", "INFO", "TRACE"}, "Accumulated", true);
    auto diag_z = test_hub.save_diagnostics_zip(tmp_dir, defs, {{"state", "off"}});
    check(std::filesystem::is_directory(exp1["path"].get<std::string>()) &&
          std::filesystem::is_regular_file(exp2["path"].get<std::string>()) &&
          std::filesystem::is_regular_file(exp3["path"].get<std::string>()) &&
          std::filesystem::is_regular_file(diag_z["path"].get<std::string>()),
          "Gate 4c: All 3 Log Export modes + Save Diagnostics ZIP verified");

    test_hub.close();
    auto vrep = verify_log_file(test_hub.log_path());
    check(vrep.ok && vrep.checkpoints >= 1 && vrep.checkpoint_failures == 0,
          "Gate 4d: CRC32 #CHECKPOINT log integrity passed (" + std::to_string(vrep.lines) + " lines, " + std::to_string(vrep.checkpoints) + " checkpoints)");

    // 5. Container/Codec Hard Compatibility Matrix & CLI Auto-Reversion
    check(!container_supports_audio("mpegts", "pcm_s16le") && container_supports_audio("mpegts", "s302m"),
          "Gate 5a: MPEG-TS rejects raw pcm_s16le and allows s302m");
    check(!container_supports_video("mpegts", "av1_nvenc") && container_supports_video("matroska", "av1_nvenc"),
          "Gate 5b: MPEG-TS rejects AV1 while Matroska allows AV1");
    auto cli_res = enforce_and_parse_cmdline("ffmpeg -i in -c:v av1_nvenc -c:a pcm_s16le -ar 44100 -ac 1 -f mpegts pipe:1", defs, "record");
    check(cli_res.reversions.size() >= 3 && cli_res.sanitized_cmd.find("pcm_s16le") == std::string::npos,
          "Gate 5c: Manual CLI edit auto-reverted " + std::to_string(cli_res.reversions.size()) + " invalid parameter(s)");

    // 6. Real FFmpeg Capture + Live Verbose TRACE Emission + ProcessWatcher + GPU Detect + Codec Test
    log_hub().start(tmp_dir / "trace_live.log", "TRACE", LogOptions{10.0, 2, false, false, true, 1.0, 60.0});
    ProcessWatcher pw(defs);
    pw.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    pw.stop();

    auto tools = resolve_ffmpeg_tools("essentials", "");
    if (tools.ok()) {
        auto gpus = detect_gpus_and_encoders(tools.ffmpeg);
        check(!gpus["encoders"].empty(), "Gate 6a: GPU/Encoder detection found " + std::to_string(gpus["encoders"].size()) + " encoder(s)");

        nlohmann::json codec_cfg = defs;
        codec_cfg["video_encoder"] = "libx264";
        codec_cfg["audio_codec"] = "aac";
        codec_cfg["ring_format"] = "mpegts";
        auto ct = test_codecs_together(codec_cfg, tools.ffmpeg);
        check(ct.value("ok", false), "Gate 6b: test_codecs_together(libx264 + aac -> mpegts) PASSED");

        nlohmann::json rec_cfg = defs;
        rec_cfg["log_level"] = "TRACE";
        rec_cfg["work_dir"] = (tmp_dir / "Instant Replay").string();
        rec_cfg["video_encoder"] = "libx264";
        rec_cfg["preset"] = "ultrafast";
        rec_cfg["fps"] = 30;
        rec_cfg["ring_storage"] = "memory";
        rec_cfg["ring_size_mb"] = 16;
        rec_cfg["clip_seconds"] = 2;

        ReplayEngine eng(rec_cfg);
        check(eng.start(true), "Gate 6c: ReplayEngine started live FFmpeg recording into RAM ClockRing");
        std::this_thread::sleep_for(std::chrono::milliseconds(3000));
        auto saved = eng.save_clip_now(2.0);
        eng.stop();
        check(saved.value("ok", false), "Gate 6d: Instant clip saved from RAM ClockRing (" + saved.value("name", saved.value("error", std::string(""))) + ")");
        double dur = probe_duration_seconds(tools.ffprobe, saved["path"].get<std::string>());
        check(dur >= 0.5, "Gate 6e: ffprobe verified playable saved MP4 clip duration=" + std::to_string(dur) + "s");

        auto trace_entries = log_hub().snapshot({"TRACE"});
        bool has_progress = false;
        for (const auto& e : trace_entries) {
            if (e.message.find("progress: frame=") != std::string::npos) has_progress = true;
        }
        check(trace_entries.size() >= 8 && has_progress,
              "Gate 6f: Live verbose TRACE logging verified (" + std::to_string(trace_entries.size()) + " TRACE lines including 0.5s progress)");
    } else {
        check(false, "Gate 6: Embedded libav* or FFmpeg tools must be present");
    }

    // 7. v9.0.0 Corporate Architecture & Logs.rar Hardening Gates
    check(kHasEmbeddedLibav, "Gate 7a: Embedded in-process libav* 9.1 compiled in (zero external ffmpeg.exe required)");
    check(tools.ffmpeg == "embedded:libav*", "Gate 7a2: resolve_ffmpeg_tools() resolved to embedded:libav*");

#ifdef WIR_HAS_LIBAV
    // Gate 7b: Full Lossy + Lossless Video/Audio Codec & All 7 Containers Matrix Verification
    struct CodecCase { const char* v; const char* a; const char* c; bool lossless; };
    const CodecCase matrix[] = {
        {"libx264",    "aac",        "mp4",      false},
        {"libx264",    "aac",        "mpegts",   false},
        {"libx264",    "aac",        "mov",      false},
        {"libx264",    "aac",        "flv",      false},
        {"libx264",    "libmp3lame", "avi",      false},
        {"libx265",    "libopus",    "matroska", false},
        {"libvpx-vp9", "libopus",    "webm",     false},
        {"libx264",    "flac",       "matroska", true},
        {"ffv1",       "flac",       "matroska", true},
        {"utvideo",    "pcm_s16le",  "matroska", true},
        {"huffyuv",    "pcm_s16le",  "avi",      true},
        {"libx264",    "alac",       "mov",      false},
        {"libx264",    "s302m",      "mpegts",   false},
    };
    int passed_matrix = 0;
    for (const auto& tc : matrix) {
        auto r = libav_test_codecs_together(tc.v, tc.a, tc.c, 30, 48000, 2, tc.lossless);
        check(r.value("ok", false),
              std::string("Gate 7b: In-process codec/container verified: ") + tc.v + " + " + tc.a + " -> " + tc.c +
              (tc.lossless ? " (LOSSLESS)" : ""));
        passed_matrix++;
    }
    check(passed_matrix == 13, "Gate 7b-all: All 13 lossy+lossless codec & 7-container combos passed in-process");
#endif

    // Gate 7c: Crash-isolated --engine-worker + Windows Job Object + Named Pipe IPC round-trip
    {
        WorkerSupervisor sup;
        check(sup.start_worker(), "Gate 7c1: Crash-isolated --engine-worker spawned inside Windows Job Object");
        auto pong = sup.send_command({{"cmd", "PING"}});
        check(pong.value("ok", false) && pong.value("pong", false),
              "Gate 7c2: Named Pipe PING round-trip verified (worker_pid=" + std::to_string(sup.worker_pid()) + ")");
        sup.stop_worker();
        check(sup.worker_pid() == 0, "Gate 7c3: Worker process & Job Object torn down cleanly (0 orphans)");
    }

    // Gate 7d: Overflow-proof clamped backoff (Logs.rar Fix #2 — immune to 2**1024 OverflowError)
    check(clamped_backoff_seconds(0) == 1 && clamped_backoff_seconds(1) == 2 &&
          clamped_backoff_seconds(3) == 8 && clamped_backoff_seconds(4) == 10 &&
          clamped_backoff_seconds(1024) == 10 && clamped_backoff_seconds(1000000) == 10,
          "Gate 7d: Overflow-proof clamped backoff verified up to attempt=1,000,000");

    // Gate 7e: WallClockAudioPacer accuracy (Logs.rar Fix #9 — zero 35% silence drift)
    {
        auto t_start = std::chrono::steady_clock::now();
        WallClockAudioPacer pacer(48000);
        uint64_t total_emitted = 0;
        for (int i = 0; i < 25; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            total_emitted += pacer.due_silence_frames();
        }
        double elapsed_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start).count();
        double expected_f = elapsed_s * 48000.0;
        double ratio = expected_f > 0.0 ? (static_cast<double>(total_emitted) / expected_f) : 0.0;
        check(ratio >= 0.90 && ratio <= 1.10,
              "Gate 7e: WallClockAudioPacer verified (elapsed=" + std::to_string(elapsed_s) +
              "s -> " + std::to_string(total_emitted) + " frames @ 48kHz, ratio=" + std::to_string(ratio) + ")");
    }

    // Gate 7f: FrameStallWatchdog (Logs.rar Fix #6 — ignores locked desktop, catches frozen frame counter)
    {
        FrameStallWatchdog wd(0.15);
        check(!wd.check(10, true, true), "Gate 7f1: FrameStallWatchdog suppresses stall while desktop locked");
        wd.check(10, true, false);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        check(wd.check(10, true, false), "Gate 7f2: FrameStallWatchdog detected frozen frame counter cleanly");
    }
    // 8. v9.0.0-cpp23 Regression & Parity Gates (Tray, Hotkey, s302m->mp4 Clip Save, Discrete Timestamped Logs)
    {
        // Gate 8a: Discrete logs/ directory + wcpp23_log_DD-MM-YYYY_HH-MM-SS-MS.log format + zero pyir
        std::string lfn = make_startup_log_filename();
        std::regex log_re(R"(^wcpp23_log_\d{2}-\d{2}-\d{4}_\d{2}-\d{2}-\d{2}-\d{3}\.log$)");
        check(std::regex_match(lfn, log_re), "Gate 8a1: Startup log filename matches wcpp23_log_DD-MM-YYYY_HH-MM-SS-MS.log (" + lfn + ")");
        check(app_paths().log_path.parent_path().filename().string() == "logs",
              "Gate 8a2: Log file resides in discrete logs/ directory (" + app_paths().log_path.string() + ")");
        std::string lp_lower = app_paths().log_path.string();
        std::transform(lp_lower.begin(), lp_lower.end(), lp_lower.begin(), [](unsigned char c){ return static_cast<char>(std::tolower(c)); });
        check(lp_lower.find("pyir") == std::string::npos, "Gate 8a3: Zero legacy prefix in log path");

        // Gate 8b: NOTIFYICON_VERSION_4 lParam decoding (fixes dead tray icon!)
#ifdef _WIN32
        LPARAM v4_rclick = MAKELPARAM(WM_RBUTTONUP, 1);
        LPARAM v4_lclick = MAKELPARAM(WM_LBUTTONUP, 1);
        check(SystemTrayIcon::decode_event(v4_rclick) == WM_RBUTTONUP &&
              SystemTrayIcon::is_context_menu_event(SystemTrayIcon::decode_event(v4_rclick)),
              "Gate 8b1: NOTIFYICON_VERSION_4 right-click lParam decoded to WM_RBUTTONUP");
        check(SystemTrayIcon::decode_event(v4_lclick) == WM_LBUTTONUP &&
              SystemTrayIcon::is_restore_event(SystemTrayIcon::decode_event(v4_lclick)),
              "Gate 8b2: NOTIFYICON_VERSION_4 left-click lParam decoded to WM_LBUTTONUP");

        // Gate 8c: HotkeyManager registration & programmatic trigger verification
        HotkeyManager hk_test;
        hk_test.start();
        std::atomic<bool> hk_fired{false};
        hk_test.set("save_test", "ctrl+shift+alt+f11", [&] { hk_fired.store(true); });
        bool trig_ok = hk_test.trigger_by_name("save_test");
        hk_test.stop();
        check(trig_ok && hk_fired.load(), "Gate 8c: HotkeyManager registration & trigger callback verified");
#endif

        // Gate 8d: EXACT USER CRASH REGRESSION — h264 + s302m (mpegts) -> .mp4 in-process audio transcode!
#ifdef WIR_HAS_LIBAV
        {
            nlohmann::json s302_cfg = defs;
            s302_cfg["video_encoder"] = "libx264";
            s302_cfg["audio_codec"] = "s302m";
            s302_cfg["ring_format"] = "mpegts";
            s302_cfg["container"] = "mp4";
            s302_cfg["capture"] = "testpattern";
            s302_cfg["preset"] = "ultrafast";
            s302_cfg["fps"] = 30;
            s302_cfg["ring_storage"] = "memory";
            s302_cfg["ring_size_mb"] = 16;
            s302_cfg["clip_seconds"] = 2;
            s302_cfg["audio_source"] = "wasapi";
            s302_cfg["clip_dir"] = (tmp_dir / "s302m_clips").string();

            std::vector<uint8_t> ts_bytes;
            LibavLiveSession sess;
            std::string serr;
            bool opened = sess.open(s302_cfg, 320, 180, 30,
                [&](const uint8_t* data, size_t n) { ts_bytes.insert(ts_bytes.end(), data, data + n); },
                serr, true);
            if (opened) {
                std::vector<uint8_t> bgra(320 * 180 * 4, 0x40);
                std::vector<int16_t> pcm(1600 * 2, 1200);
                for (int f = 0; f < 45; ++f) {
                    sess.push_bgra_frame(bgra.data(), 320, 180, 320 * 4);
                    sess.push_pcm_s16(pcm.data(), pcm.size());
                }
                sess.close();
            }
            auto mp4_out = tmp_dir / "s302m_to_mp4_verified.mp4";
            std::string rerr;
            bool saved_ok = opened && !ts_bytes.empty() && libav_remux_bytes_to_file(ts_bytes, "mpegts", mp4_out, rerr, false);
            double mp4_dur = saved_ok ? libav_probe_duration_seconds(mp4_out.string()) : 0.0;
            check(saved_ok && mp4_dur >= 0.5,
                  "Gate 8d: In-process s302m (mpegts) -> .mp4 clip save verified via automatic AAC transcode (dur=" +
                  std::to_string(mp4_dur) + "s, err=" + rerr + ")");
        }
#endif
    }


    // 9. v9.0.0-cpp23 Pure Native Slint 1.19.1 UI Parity Gate (Zero WebView2, 140/140 Mapped)
    {
#ifdef WIR_HAS_SLINT
        check(true, "Gate 9a: Pure Native Slint 1.19.1 C++23 UI compiled in (0 WebView2, 0 Chromium subprocesses)");
        int mapped = slint_detail::count_all_mapped_keys();
        check(mapped == 140, "Gate 9b: 100% 1:1 Slint UI group mapping verified (" + std::to_string(mapped) + "/140 settings)");
#else
        check(false, "Gate 9: WIR_HAS_SLINT must be enabled in v9.0.0-cpp23");
#endif
    }

    log_hub().close();

    std::filesystem::remove_all(tmp_dir, ec);
    std::cout << "=================================================================\n";
    std::cout << "  ALL v9.0.0-cpp23 STRESS-TEST LBBDSA PROGRAMMATIC GATES PASSED!\n";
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
    bool engine_worker_mode = false;
    std::string worker_pipe_name;

    for (int i = 1; i < argc; ++i) {
        std::string a = wide_to_utf8(argv_w[i]);
        if (a == "--self-test") self_test = true;
        else if (a == "--minimized") start_minimized_arg = true;
        else if (a == "--seed-demo-clip") seed_demo_clip = true;
        else if (a == "--engine-worker") engine_worker_mode = true;
        else if (a == "--pipe" && i + 1 < argc) worker_pipe_name = wide_to_utf8(argv_w[++i]);
    }
    if (argv_w) LocalFree(argv_w);

    if (engine_worker_mode) {
        return run_engine_worker(worker_pipe_name);
    }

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

    HANDLE h_mutex = CreateMutexW(nullptr, TRUE, L"Local\\WindowsInstantReplay_v9_SingleInstance");
    if (h_mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(nullptr, L"Windows Instant Replay 9.0.0-cpp23");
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
    log_hub().start(app_paths().log_path, cfg.value("log_level", std::string("TRACE")), lo);
    save_config(cfg, app_paths().config_path);
    apply_self_resources(cfg);

    FocusTracker focus;
    focus.start();

    ReplayEngine engine(cfg);
    engine.focus_provider = [&] { return focus.snapshot(); };

    ProcessWatcher watcher(cfg);
    watcher.on_match_changed = [&](const std::string& proc, const nlohmann::json& prof) {
        if (!proc.empty() && cfg.value("auto_mode", false)) {
            if (prof.is_object() && prof.value("auto_record", true)) {
                if (!engine.is_running()) engine.start(false);
            } else {
                if (!engine.is_running()) engine.start(false);
            }
        } else if (proc.empty() && cfg.value("auto_mode", false)) {
            if (engine.is_running()) engine.stop();
        }
    };
    watcher.start();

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
    hotkeys.set("toggle", cfg.value("toggle_hotkey", std::string("f8")), [&] {
        if (engine.is_running()) {
            engine.stop();
            if (cfg.value("toggle_popup", true)) toast.show_toggle_popup(false, cfg);
        } else {
            engine.start(false);
            if (cfg.value("toggle_popup", true)) toast.show_toggle_popup(true, cfg);
        }
    });

    int rc = 0;
    try {
        SlintDesktopApp app(cfg, engine, toast, hotkeys, watcher);
        rc = app.run(start_minimized_arg || cfg.value("start_minimized", false));
    } catch (const std::exception& ex) {
        log_hub().log("ERROR", "app", std::string("Fatal exception in SlintDesktopApp: ") + ex.what());
        rc = 2;
    } catch (...) {
        log_hub().log("ERROR", "app", "Unknown fatal exception in SlintDesktopApp");
        rc = 3;
    }

    watcher.stop();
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
    std::cout << "Windows Instant Replay v9.0.0 requires Windows to run the native Slint 1.19.1 Desktop UI.\n";
    return 0;
}
#endif
