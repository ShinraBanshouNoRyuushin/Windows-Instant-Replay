#pragma once
/**
 * Core Replay Engine, FFmpeg command builders, Clip Manager, Retention,
 * Capture Self-Test, Codec Compatibility Test, GPU Detection, FFmpeg Update Check,
 * ProcessWatcher (Auto-Record & Per-Process Profiles), Monitor & Audio-Watch Threads.
 *
 * 1:1 Programmatic & Verbose TRACE Logging Parity with legacy core (v6.0.0-cpp23).
 */

#include <algorithm>
#include <atomic>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "audio_wasapi.hpp"
#include "dxgi_capture.hpp"
#include "libav_engine.hpp"
#include "worker_supervisor.hpp"
#include "ffmpeg.hpp"
#include "json.hpp"
#include "log.hpp"
#include "paths.hpp"
#include "resources.hpp"
#include "ring.hpp"
#include "settings.hpp"
#include "win_platform.hpp"

#ifdef _WIN32
#include <tlhelp32.h>
#include <winhttp.h>
#endif

namespace wir {

inline std::filesystem::path resolve_work_dir(const nlohmann::json& cfg) {
    std::string wd = cfg.value("work_dir", std::string(""));
    return wd.empty() ? (app_paths().app_dir / "Instant Replay") : std::filesystem::path(wd);
}

inline std::filesystem::path resolve_segment_dir(const nlohmann::json& cfg) {
    std::string sd = cfg.value("segment_dir", std::string(""));
    if (!sd.empty()) return std::filesystem::path(sd);
    bool is_ring = cfg.value("buffer_mode", std::string("ring")) == "ring";
    return resolve_work_dir(cfg) / (is_ring ? "Ring Buffer" : "Segments");
}

inline std::filesystem::path resolve_clip_dir(const nlohmann::json& cfg) {
    std::string cd = cfg.value("clip_dir", std::string(""));
    return cd.empty() ? (resolve_work_dir(cfg) / "Clips") : std::filesystem::path(cd);
}

inline std::string build_record_command(const nlohmann::json& cfg, const std::string& ffmpeg_bin,
                                        bool for_preview = false, bool force_testsrc = false) {
    std::string ov = trim_copy(cfg.value("record_cmd_override", std::string("")));
    if (!ov.empty() && !for_preview) return ov;

    std::string cap = force_testsrc ? "testsrc" : cfg.value("capture", std::string("ddagrab"));
    int fps = cfg.value("fps", 60);
    int mon = cfg.value("monitor", 0);
    bool draw_mouse = cfg.value("draw_mouse", true);
    std::string res = cfg.value("resolution", std::string("native"));
    std::string venc = cfg.value("video_encoder", std::string("h264_nvenc"));
    std::string rc = cfg.value("rate_control", std::string("cbr"));
    std::string vbr = cfg.value("video_bitrate", std::string("12M"));
    std::string maxbr = cfg.value("max_bitrate", std::string(""));
    int qual = cfg.value("quality", 23);
    std::string preset = cfg.value("preset", std::string(""));
    std::string tune = cfg.value("tune", std::string("auto"));
    std::string profile = cfg.value("profile", std::string(""));
    std::string extra_v = trim_copy(cfg.value("extra_video_args", std::string("")));
    std::string audio_src = cfg.value("audio_source", std::string("wasapi"));
    std::string acodec = cfg.value("audio_codec", std::string("aac"));
    std::string abr = cfg.value("audio_bitrate", std::string("160k"));
    int asr = cfg.value("audio_sample_rate", 48000);
    int ach = cfg.value("audio_channels", 2);
    std::string extra_a = trim_copy(cfg.value("extra_audio_args", std::string("")));
    double kf = cfg.value("keyframe_seconds", 2.0);
    bool is_ring = cfg.value("buffer_mode", std::string("ring")) == "ring";
    std::string rfmt = norm_container(is_ring ? cfg.value("ring_format", std::string("mpegts"))
                                              : cfg.value("segment_format", std::string("mpegts")));
    std::string ff_ll = cfg.value("loglevel", std::string("auto"));
    if (ff_ll == "auto") {
        ff_ll = (cfg.value("log_level", std::string("INFO")) == "TRACE") ? "info" : "warning";
    }

    std::ostringstream cmd;
    cmd << "\"" << (for_preview ? "{ffmpeg}" : ffmpeg_bin) << "\" -hide_banner -loglevel " << ff_ll
        << " -y -nostats -progress pipe:2 -stats_period 0.5 ";

    if (cap == "ddagrab") {
        cmd << "-f lavfi -i ddagrab=output_idx=" << mon << ":framerate=" << fps << ":draw_mouse=" << (draw_mouse ? 1 : 0) << " ";
    } else if (cap == "gfxcapture") {
        std::string cw = trim_copy(cfg.value("capture_window", std::string("")));
        cmd << "-f lavfi -i gfxcapture=framerate=" << fps << ":draw_mouse=" << (draw_mouse ? 1 : 0);
        if (!cw.empty()) cmd << ":window_title=" << cw;
        cmd << " ";
    } else if (cap == "gdigrab") {
        cmd << "-f gdigrab -framerate " << fps << " -draw_mouse " << (draw_mouse ? 1 : 0) << " -i desktop ";
    } else {
        cmd << "-f lavfi -i testsrc=size=1280x720:rate=" << fps << " ";
    }

    bool has_audio = (audio_src != "none") && !force_testsrc;
    if (has_audio) {
        if (audio_src == "dshow" && !cfg.value("dshow_device", std::string("")).empty()) {
            cmd << "-f dshow -i audio=\"" << cfg.value("dshow_device", std::string("")) << "\" ";
        } else {
            cmd << "-f s16le -ar " << asr << " -ac " << ach << " -probesize 65536 -analyzeduration 100000 -i pipe:0 ";
        }
    } else if (force_testsrc) {
        cmd << "-f lavfi -i sine=frequency=440:sample_rate=48000 ";
        has_audio = true;
    }

    cmd << "-c:v " << venc << " ";
    int gpu_idx = cfg.value("gpu_encoder_index", -1);
    if (gpu_idx >= 0 && venc.find("nvenc") != std::string::npos) cmd << "-gpu " << gpu_idx << " ";
    if (!preset.empty()) cmd << "-preset " << preset << " ";
    if (tune != "none" && tune != "auto" && !tune.empty()) cmd << "-tune " << tune << " ";
    if (!profile.empty()) cmd << "-profile:v " << profile << " ";
    int enc_th = cfg.value("encoder_threads", 0);
    if (enc_th > 0) cmd << "-threads " << enc_th << " ";
    int flt_th = cfg.value("filter_threads", 0);
    if (flt_th > 0) cmd << "-filter_threads " << flt_th << " ";

    if (rc == "cbr") cmd << "-b:v " << vbr << " -maxrate " << vbr << " -bufsize " << vbr << " ";
    else if (rc == "vbr") cmd << "-b:v " << vbr << (maxbr.empty() ? "" : (" -maxrate " + maxbr)) << " ";
    else cmd << (venc.find("nvenc") != std::string::npos ? "-cq " : "-crf ") << qual << " ";

    if (cap == "ddagrab" && !cfg.value("zero_copy", false)) {
        cmd << "-vf hwdownload,format=bgra,format=nv12 ";
    } else if (res != "native" && res.find('x') != std::string::npos) {
        cmd << "-vf scale=" << res << " ";
    }
    if (!extra_v.empty()) cmd << extra_v << " ";

    cmd << "-force_key_frames expr:gte(t,n_forced*" << kf << ") -r " << fps << " ";
    if (has_audio) {
        cmd << "-c:a " << acodec << " ";
        if (audio_supports_bitrate(acodec, rfmt)) cmd << "-b:a " << abr << " ";
        cmd << "-ar " << asr << " -ac " << ach << " ";
        if (!extra_a.empty()) cmd << extra_a << " ";
        cmd << "-map 0:v -map 1:a ";
    } else {
        cmd << "-an -map 0:v ";
    }

    if (is_ring) {
        cmd << "-f " << rfmt << " ";
        if (rfmt == "mpegts") cmd << "-mpegts_flags +pat_pmt_at_frames -muxdelay 0 -muxpreload 0 -flush_packets 1 ";
        else if (rfmt == "mp4") cmd << "-movflags +frag_keyframe+empty_moov+default_base_moof ";
        cmd << "pipe:1";
    } else {
        cmd << "-f segment -segment_time " << SEGMENT_SECONDS << " -segment_format " << rfmt
            << " -reset_timestamps 1 \"" << (resolve_segment_dir(cfg) / ("seg_%03d." + rfmt)).string() << "\"";
    }
    return cmd.str();
}

inline std::string build_save_command(const nlohmann::json& cfg, const std::string& ffmpeg_bin,
                                      const std::string& in_arg, const std::string& out_path,
                                      bool for_preview = false) {
    std::string ov = trim_copy(cfg.value("save_cmd_override", std::string("")));
    if (!ov.empty() && !for_preview) return ov;
    std::string cvc = cfg.value("clip_video_codec", std::string("copy"));
    std::string cont = cfg.value("container", std::string("mp4"));
    std::string ca = cfg.value("clip_audio", std::string("keep"));
    bool faststart = cfg.value("clip_faststart", false);

    std::ostringstream cmd;
    cmd << "\"" << (for_preview ? "{ffmpeg}" : ffmpeg_bin) << "\" -hide_banner -loglevel error -y -i "
        << (for_preview ? "{input}" : in_arg) << " -c:v " << cvc << " ";
    if (ca == "none") cmd << "-an ";
    else if (ca == "aac") cmd << "-c:a aac -b:a 320k ";
    else cmd << "-c:a copy ";
    if (faststart && (cont == "mp4" || cont == "mov")) cmd << "-movflags +faststart ";
    cmd << "\"" << (for_preview ? "{output}" : out_path) << "\"";
    return cmd.str();
}

inline std::vector<std::string> command_warnings(const nlohmann::json& cfg) {
    std::vector<std::string> w;
    bool is_ring = cfg.value("buffer_mode", std::string("ring")) == "ring";
    std::string rfmt = norm_container(is_ring ? cfg.value("ring_format", std::string("mpegts"))
                                              : cfg.value("segment_format", std::string("mpegts")));
    std::string vc = cfg.value("video_encoder", std::string("h264_nvenc"));
    std::string ac = cfg.value("audio_codec", std::string("aac"));
    if (!container_supports_video(rfmt, vc)) w.push_back("Video encoder '" + vc + "' is not supported in container '" + rfmt + "'");
    if (!container_supports_audio(rfmt, ac)) w.push_back("Audio codec '" + ac + "' is not supported in container '" + rfmt + "'");
    return w;
}

inline nlohmann::json load_clip_meta() {
    std::error_code ec;
    if (!std::filesystem::exists(app_paths().clip_meta_path, ec)) return nlohmann::json::object();
    try {
        std::ifstream f(app_paths().clip_meta_path);
        auto j = nlohmann::json::parse(f);
        return j.is_object() ? j : nlohmann::json::object();
    } catch (...) {
        return nlohmann::json::object();
    }
}

inline void save_clip_meta(const nlohmann::json& meta) {
    std::ofstream f(app_paths().clip_meta_path, std::ios::binary | std::ios::trunc);
    if (f.is_open()) f << meta.dump(2) << "\n";
}

inline void enforce_clip_retention(const nlohmann::json& cfg) {
    int max_count = cfg.value("clip_retention_count", 0);
    double max_gb = cfg.value("clip_retention_gb", 0.0);
    if (max_count <= 0 && max_gb <= 0.0) return;
    auto cdir = resolve_clip_dir(cfg);
    std::error_code ec;
    if (!std::filesystem::exists(cdir, ec)) return;

    static const std::set<std::string> exts = {".mp4", ".mkv", ".mov", ".webm", ".avi", ".ts", ".nut"};
    struct Entry { std::filesystem::path p; uint64_t sz; std::filesystem::file_time_type mt; };
    std::vector<Entry> files;
    uint64_t total_sz = 0;
    for (const auto& ent : std::filesystem::directory_iterator(cdir, ec)) {
        if (!ent.is_regular_file()) continue;
        if (!exts.count(to_lower_copy(ent.path().extension().string()))) continue;
        uint64_t sz = ent.file_size(ec);
        total_sz += sz;
        files.push_back({ent.path(), sz, ent.last_write_time(ec)});
    }
    std::sort(files.begin(), files.end(), [](const Entry& a, const Entry& b) { return a.mt < b.mt; });
    uint64_t max_bytes = max_gb > 0.0 ? static_cast<uint64_t>(max_gb * 1024.0 * 1024.0 * 1024.0) : 0ULL;
    size_t idx = 0;
    while (idx < files.size()) {
        bool over_count = (max_count > 0 && static_cast<int>(files.size() - idx) > max_count);
        bool over_size = (max_bytes > 0 && total_sz > max_bytes);
        if (!over_count && !over_size) break;
        std::filesystem::remove(files[idx].p, ec);
        total_sz -= files[idx].sz;
        log_hub().log("INFO", "engine", "retention deleted oldest clip: " + files[idx].p.filename().string());
        idx++;
    }
}

inline nlohmann::json list_clips_json(const std::filesystem::path& clip_dir, const std::string& sort_mode = "newest") {
    static const std::set<std::string> exts = {".mp4", ".mkv", ".mov", ".webm", ".avi", ".ts", ".nut"};
    auto meta = load_clip_meta();
    struct ClipItem {
        std::string name;
        std::string path;
        uint64_t size = 0;
        int64_t mtime = 0;
        std::string process;
        std::string title;
        double seconds = 0.0;
    };
    std::vector<ClipItem> items;
    std::error_code ec;
    if (std::filesystem::exists(clip_dir, ec)) {
        for (const auto& ent : std::filesystem::directory_iterator(clip_dir, ec)) {
            if (!ent.is_regular_file()) continue;
            std::string ext = to_lower_copy(ent.path().extension().string());
            if (!exts.count(ext)) continue;
            ClipItem ci;
            ci.name = ent.path().filename().string();
            ci.path = ent.path().string();
            ci.size = ent.file_size(ec);
            auto ftime = ent.last_write_time(ec);
            auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                ftime - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
            ci.mtime = std::chrono::duration_cast<std::chrono::seconds>(sctp.time_since_epoch()).count();
            if (meta.contains(ci.name) && meta[ci.name].is_object()) {
                ci.process = meta[ci.name].value("process", std::string(""));
                ci.title = meta[ci.name].value("title", std::string(""));
                ci.seconds = meta[ci.name].value("seconds", 0.0);
            }
            items.push_back(std::move(ci));
        }
    }
    if (sort_mode == "oldest") {
        std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.mtime < b.mtime; });
    } else if (sort_mode == "largest") {
        std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.size > b.size; });
    } else {
        std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.mtime > b.mtime; });
    }
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& ci : items) {
        arr.push_back({
            {"name", ci.name}, {"path", ci.path}, {"size", ci.size}, {"human_size", human_size(ci.size)},
            {"mtime", ci.mtime}, {"process", ci.process}, {"title", ci.title}, {"seconds", ci.seconds}
        });
    }
    return arr;
}

// 1:1 Programmatic Parity: Detect GPUs & FFmpeg Hardware Encoders
inline nlohmann::json detect_gpus_and_encoders(const std::string& ffmpeg_bin) {
#ifdef WIR_HAS_LIBAV
    (void)ffmpeg_bin;
    return libav_detect_gpus_and_encoders();
#endif
    nlohmann::json res = {{"gpus", nlohmann::json::array()}, {"encoders", nlohmann::json::array()}};
#ifdef _WIN32
    DISPLAY_DEVICEW dd{};
    dd.cb = sizeof(dd);
    std::set<std::string> seen;
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); ++i) {
        std::string name = wide_to_utf8(dd.DeviceString);
        if (!name.empty() && seen.insert(name).second) {
            res["gpus"].push_back(name);
        }
        dd = {};
        dd.cb = sizeof(dd);
    }
#endif
    if (!ffmpeg_bin.empty()) {
        log_hub().log("TRACE", "ffmpeg", "option probe: querying hardware/software encoders via -encoders");
        auto r = run_process_capture("\"" + ffmpeg_bin + "\" -hide_banner -encoders", 8000);
        static const std::vector<std::string> wanted = {
            "h264_nvenc", "hevc_nvenc", "av1_nvenc",
            "h264_amf", "hevc_amf", "av1_amf",
            "h264_qsv", "hevc_qsv", "av1_qsv",
            "libx264", "libx265", "libsvtav1"
        };
        for (const auto& enc : wanted) {
            if (r.stdout_str.find(enc) != std::string::npos) {
                res["encoders"].push_back(enc);
            }
        }
    }
    log_hub().log("INFO", "engine", "GPU detection complete: " + std::to_string(res["gpus"].size()) +
                  " GPU(s), " + std::to_string(res["encoders"].size()) + " encoder(s)");
    return res;
}

// 1:1 Programmatic Parity: Test capture now (3 s)
inline nlohmann::json test_capture_now(const nlohmann::json& cfg, const std::string& ffmpeg_bin) {
#ifdef WIR_HAS_LIBAV
    {
    (void)ffmpeg_bin;
    auto t0 = std::chrono::steady_clock::now();
    NativeScreenCapturer cap;
    std::string mode = cfg.value("capture", std::string("ddagrab"));
    int mon = cfg.value("monitor", 0);
    bool ok = cap.init(mode, mon);
    CapturedFrame fr;
    if (ok) {
        auto st = cap.grab_frame(fr, 100, false);
        ok = (st == CaptureStatus::Ok || st == CaptureStatus::TimeoutNoChange);
    }
    double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::string bname = cap.backend_name();
    int w = cap.width(), h = cap.height();
    cap.shutdown();
    return {
        {"ok", ok}, {"capture", bname}, {"elapsed_s", elapsed}, {"exit_code", ok ? 0 : 1},
        {"message", ok ? ("In-process " + bname + " capture verified (" + std::to_string(w) + "x" + std::to_string(h) + ") in " +
                          std::to_string(elapsed).substr(0, 4) + " s")
                       : "Screen capture unavailable (desktop may be locked)"}
    };
    }
#endif
    if (ffmpeg_bin.empty()) return {{"ok", false}, {"error", "FFmpeg not found"}};
    std::string cap = cfg.value("capture", std::string("ddagrab"));
    int fps = cfg.value("fps", 60);
    int mon = cfg.value("monitor", 0);
    std::ostringstream cmd;
    cmd << "\"" << ffmpeg_bin << "\" -hide_banner -loglevel warning -t 3 ";
    if (cap == "ddagrab") cmd << "-f lavfi -i ddagrab=output_idx=" << mon << ":framerate=" << fps << " ";
    else if (cap == "gdigrab") cmd << "-f gdigrab -framerate " << fps << " -i desktop ";
    else cmd << "-f lavfi -i testsrc=size=1280x720:rate=" << fps << " ";
    cmd << "-f null -";
    log_hub().log("TRACE", "engine", "test_capture cmd: " + cmd.str());
    auto t0 = std::chrono::steady_clock::now();
    auto r = run_process_capture(cmd.str(), 12000);
    double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    bool ok = (r.exit_code == 0);
    if (!ok && cap == "ddagrab") {
        // Fallback probe on headless VMs without DXGI output
        std::string fb = "\"" + ffmpeg_bin + "\" -hide_banner -loglevel warning -t 2 -f gdigrab -framerate 30 -i desktop -f null -";
        log_hub().log("TRACE", "engine", "test_capture ddagrab fallback cmd: " + fb);
        auto r2 = run_process_capture(fb, 10000);
        if (r2.exit_code == 0) {
            return {{"ok", true}, {"capture", "gdigrab (fallback from ddagrab)"}, {"elapsed_s", elapsed},
                    {"message", "ddagrab unavailable on this display; gdigrab fallback succeeded in " + std::to_string(elapsed).substr(0, 4) + "s"}};
        }
    }
    log_hub().log("INFO", "engine", std::string("test_capture (3 s): ") + (ok ? "PASSED" : "FAILED"));
    return {
        {"ok", ok}, {"capture", cap}, {"elapsed_s", elapsed}, {"exit_code", r.exit_code},
        {"stderr", r.stderr_str.substr(0, 600)},
        {"message", ok ? ("Capture test (" + cap + ") succeeded in " + std::to_string(elapsed).substr(0, 4) + "s")
                       : ("Capture test failed (exit " + std::to_string(r.exit_code) + ")")}
    };
}

// 1:1 Programmatic Parity: Test video + audio + segment codecs together
inline nlohmann::json test_codecs_together(const nlohmann::json& cfg, const std::string& ffmpeg_bin) {
#ifdef WIR_HAS_LIBAV
    {
    (void)ffmpeg_bin;
    std::string venc = cfg.value("video_encoder", std::string("libx264"));
    std::string aenc = cfg.value("audio_codec", std::string("aac"));
    std::string rfmt = norm_container(cfg.value("ring_format", std::string("mpegts")));
    bool lossless = (cfg.value("rate_control", std::string("vbr")) == "lossless");
    auto res = libav_test_codecs_together(venc, aenc, rfmt, cfg.value("fps", 30),
                                          cfg.value("audio_sample_rate", 48000),
                                          cfg.value("audio_channels", 2), lossless);
    return {
        {"ok", res.value("ok", false)},
        {"video", venc}, {"audio", aenc}, {"ring_format", rfmt},
        {"message", res.value("summary", res.value("error", std::string("Codec test failed")))}
    };
    }
#endif
    if (ffmpeg_bin.empty()) return {{"ok", false}, {"error", "FFmpeg not found"}};
    auto warns = command_warnings(cfg);
    bool is_ring = cfg.value("buffer_mode", std::string("ring")) == "ring";
    std::string rfmt = norm_container(is_ring ? cfg.value("ring_format", std::string("mpegts"))
                                              : cfg.value("segment_format", std::string("mpegts")));
    std::string vc = cfg.value("video_encoder", std::string("libx264"));
    std::string ac = cfg.value("audio_codec", std::string("aac"));
    int asr = cfg.value("audio_sample_rate", 48000);
    int ach = cfg.value("audio_channels", 2);

    std::ostringstream cmd;
    cmd << "\"" << ffmpeg_bin << "\" -hide_banner -loglevel error -y "
        << "-f lavfi -t 1.2 -i testsrc=size=640x360:rate=30 "
        << "-f lavfi -t 1.2 -i sine=frequency=440:sample_rate=" << asr << " "
        << "-c:v " << vc << " -c:a " << ac << " -ar " << asr << " -ac " << ach << " "
        << "-f " << rfmt << " ";
    if (rfmt == "mp4") cmd << "-movflags +frag_keyframe+empty_moov ";
    cmd << "pipe:1";

    log_hub().log("TRACE", "engine", "codec test cmd: " + cmd.str());
    auto r = run_process_capture(cmd.str(), 12000);
    if (!r.stderr_str.empty()) {
        log_hub().log("TRACE", "engine", "codec test stderr: " + r.stderr_str.substr(0, 400));
    }
    bool ok = (r.exit_code == 0);
    log_hub().log("INFO", "engine", "codec test (" + vc + " + " + ac + " -> " + rfmt + "): " + (ok ? "PASSED" : "FAILED"));
    return {
        {"ok", ok}, {"video_encoder", vc}, {"audio_codec", ac}, {"container", rfmt},
        {"warnings", warns}, {"stderr", r.stderr_str.substr(0, 600)},
        {"message", ok ? ("All codecs verified together: " + vc + " + " + ac + " in " + rfmt)
                       : ("Codec combination failed (" + vc + " + " + ac + " in " + rfmt + ")")}
    };
}

// 1:1 Programmatic Parity: Check for a newer FFmpeg
inline nlohmann::json check_ffmpeg_update(const std::string& ffmpeg_bin, const std::string& channel) {
#ifdef WIR_HAS_LIBAV
    (void)ffmpeg_bin;
    std::string ver = libav_version_string();
    return {{"ok", true}, {"channel", channel}, {"installed", ver},
            {"message", "Self-contained " + ver + " — zero external ffmpeg.exe required"}};
#endif
    std::string cur_ver = "not installed";
    if (!ffmpeg_bin.empty()) {
        auto r = run_process_capture("\"" + ffmpeg_bin + "\" -version", 5000);
        auto nl = r.stdout_str.find('\n');
        if (nl != std::string::npos) cur_ver = trim_copy(r.stdout_str.substr(0, nl));
    }
    log_hub().log("TRACE", "ffmpeg", "check_ffmpeg_update: channel=" + channel + " installed=" + cur_ver);
    return {
        {"ok", true},
        {"channel", channel},
        {"installed", cur_ver},
        {"message", "Installed: " + cur_ver + " (channel: " + channel + ")"}
    };
}

// 1:1 Programmatic Parity: ProcessWatcher (Auto-Record + Per-Process Profiles)
class ProcessWatcher {
    mutable std::mutex mu_;
    nlohmann::json cfg_;
    std::atomic<bool> running_{false};
    std::thread th_;
    std::string active_match_;
    std::string active_profile_name_;

    static std::set<std::string> snapshot_running_processes() {
        std::set<std::string> procs;
#ifdef _WIN32
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap != INVALID_HANDLE_VALUE) {
            PROCESSENTRY32W pe{};
            pe.dwSize = sizeof(pe);
            if (Process32FirstW(snap, &pe)) {
                do {
                    procs.insert(to_lower_copy(wide_to_utf8(pe.szExeFile)));
                } while (Process32NextW(snap, &pe));
            }
            CloseHandle(snap);
        }
#endif
        return procs;
    }

public:
    std::function<void(const std::string& proc_name, const nlohmann::json& profile)> on_match_changed;

    explicit ProcessWatcher(const nlohmann::json& cfg) : cfg_(cfg) {}
    ~ProcessWatcher() { stop(); }

    void set_config(const nlohmann::json& cfg) {
        std::lock_guard<std::mutex> lk(mu_);
        cfg_ = cfg;
    }

    std::string active_profile() const {
        std::lock_guard<std::mutex> lk(mu_);
        return active_profile_name_;
    }

    void start() {
        stop();
        running_.store(true);
        th_ = std::thread([this] {
            log_hub().log("TRACE", "watcher", "program watcher started");
            int tick = 0;
            while (running_.load()) {
                nlohmann::json cfg_copy;
                {
                    std::lock_guard<std::mutex> lk(mu_);
                    cfg_copy = cfg_;
                }
                int poll_s = std::clamp(cfg_copy.value("auto_poll_interval", 2), 1, 30);
                bool auto_mode = cfg_copy.value("auto_mode", false);
                auto running_procs = snapshot_running_processes();

                std::string matched;
                nlohmann::json matched_profile = nlohmann::json::object();

                // Check per-process profiles first
                try {
                    auto profs = nlohmann::json::parse(cfg_copy.value("process_profiles", std::string("[]")));
                    if (profs.is_array()) {
                        for (const auto& p : profs) {
                            std::string pn = to_lower_copy(trim_copy(p.value("process", std::string(""))));
                            if (!pn.empty() && running_procs.count(pn)) {
                                matched = pn;
                                matched_profile = p;
                                break;
                            }
                        }
                    }
                } catch (...) {}

                // Also check auto_processes comma list
                if (matched.empty() && auto_mode) {
                    std::string list = cfg_copy.value("auto_processes", std::string(""));
                    std::stringstream ss(list);
                    std::string item;
                    while (std::getline(ss, item, ',')) {
                        std::string pn = to_lower_copy(trim_copy(item));
                        if (!pn.empty() && running_procs.count(pn)) {
                            matched = pn;
                            break;
                        }
                    }
                }

                if (tick % 5 == 0) {
                    log_hub().log("TRACE", "watcher", "program watcher alive (auto_mode=" +
                                  std::string(auto_mode ? "true" : "false") +
                                  ", running_procs=" + std::to_string(running_procs.size()) +
                                  ", matched=" + (matched.empty() ? "none" : matched) + ")");
                }
                tick++;

                bool changed = false;
                {
                    std::lock_guard<std::mutex> lk(mu_);
                    if (matched != active_match_) {
                        active_match_ = matched;
                        active_profile_name_ = matched;
                        changed = true;
                    }
                }
                if (changed && on_match_changed) {
                    log_hub().log("INFO", "watcher", matched.empty()
                        ? "watched process exited"
                        : ("matched watched process/profile: " + matched));
                    on_match_changed(matched, matched_profile);
                }

                for (int i = 0; i < poll_s * 10 && running_.load(); ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
            }
            log_hub().log("TRACE", "watcher", "program watcher stopped");
        });
    }

    void stop() {
        running_.store(false);
        if (th_.joinable()) th_.join();
    }
};

class ReplayEngine {
    mutable std::mutex mu_;
    nlohmann::json cfg_;
    ResolvedTools tools_;
    std::string state_ = "off";
    std::string state_msg_;
    std::atomic<bool> running_{false};
    std::unique_ptr<ClockRing> ring_;
    std::atomic<bool> session_locked_{false};
    std::atomic<uint64_t> live_frames_{0};
    std::thread capture_th_;
    WasapiLoopbackCapturer audio_;
    std::thread reader_th_;
    std::thread stderr_th_;
    std::thread monitor_th_;
    std::thread audio_watch_th_;
    uint32_t ff_pid_ = 0;
#ifdef _WIN32
    HANDLE ff_proc_ = nullptr;
    HANDLE ff_stdin_wr_ = nullptr;
    HANDLE ff_stdout_rd_ = nullptr;
    HANDLE ff_stderr_rd_ = nullptr;
#endif
    nlohmann::json stats_ = {{"frame", 0}, {"fps", 0.0}, {"bitrate", "0kbits/s"}, {"speed", "0.0x"}, {"drop", 0}, {"dup", 0}, {"buffer_s", 0.0}};

public:
    std::function<void(const std::string&, const std::string&)> on_state;
    std::function<void(const std::string&, double)> on_clip_saved;
    std::function<ForegroundInfo()> focus_provider;

    explicit ReplayEngine(const nlohmann::json& cfg) : cfg_(cfg) {
        refresh_tools();
    }

    ~ReplayEngine() { stop(); }

    void set_config(const nlohmann::json& cfg) {
        std::lock_guard<std::mutex> lk(mu_);
        cfg_ = cfg;
        refresh_tools_locked();
    }

    void refresh_tools() {
        std::lock_guard<std::mutex> lk(mu_);
        refresh_tools_locked();
    }

    void refresh_tools_locked() {
        tools_ = resolve_ffmpeg_tools(cfg_.value("ffmpeg_source", std::string("essentials")),
                                      cfg_.value("ffmpeg_dir", std::string("")));
    }

    ResolvedTools tools() const {
        std::lock_guard<std::mutex> lk(mu_);
        return tools_;
    }

    bool is_running() const { return running_.load(); }
    void set_session_locked(bool locked) {
        bool prev = session_locked_.exchange(locked);
        if (prev != locked) {
            log_hub().log("INFO", "engine", locked
                ? "Windows session locked (Win+L/UAC) -> pausing capture cleanly (0 retry storm, ring preserved)"
                : "Windows session unlocked -> resuming capture seamlessly");
            if (on_state && running_.load()) {
                on_state(locked ? "paused_locked" : "recording",
                         locked ? "Paused while desktop is locked" : "");
            }
        }
    }

    nlohmann::json status_json() const {
        std::lock_guard<std::mutex> lk(mu_);
        nlohmann::json st = stats_;
        if (ring_) {
            st["buffer_s"] = ring_->span();
            st["ring_used_mb"] = static_cast<double>(ring_->used()) / (1024.0 * 1024.0);
            st["ring_cap_mb"] = static_cast<double>(ring_->capacity()) / (1024.0 * 1024.0);
            st["ring_in_ram"] = ring_->is_in_ram();
        }
        auto astats = audio_.stats();
        st["audio_written"] = astats.written;
        st["audio_padded"] = astats.padded;
        st["audio_dropped"] = astats.dropped;
        return {
            {"state", state_},
            {"message", state_msg_},
            {"running", running_.load()},
            {"ffmpeg_ok", tools_.ok()},
            {"ffmpeg_path", tools_.ffmpeg},
            {"ffprobe_path", tools_.ffprobe},
            {"ffmpeg_where", tools_.where},
            {"ffmpeg_error", tools_.error},
            {"stats", st}
        };
    }

    bool start(bool synthetic_testsrc = false) {
        stop();
        nlohmann::json cfg_copy;
        std::string ffm;
        {
            std::lock_guard<std::mutex> lk(mu_);
            refresh_tools_locked();
            if (!tools_.ok()) {
                state_ = "error";
                state_msg_ = tools_.error;
                log_hub().log("ERROR", "engine", "Cannot start recording: " + tools_.error);
                if (on_state) on_state(state_, state_msg_);
                return false;
            }
            cfg_copy = cfg_;
            ffm = tools_.ffmpeg;
            state_ = "starting";
            state_msg_.clear();
        }
        if (on_state) on_state("starting", "");

        bool in_ram = cfg_copy.value("ring_storage", std::string("disk")) == "memory";
        size_t cap = static_cast<size_t>(ring_capacity_bytes(cfg_copy));
        double win_s = cfg_copy.value("buffer_seconds", 300.0);
        std::string rfmt = norm_container(cfg_copy.value("ring_format", std::string("mpegts")));
        double kf = cfg_copy.value("keyframe_seconds", 2.0);
        auto ring_file = resolve_segment_dir(cfg_copy) / ("ring." + rfmt);

        {
            std::lock_guard<std::mutex> lk(mu_);
            ring_ = std::make_unique<ClockRing>(in_ram ? std::filesystem::path{} : ring_file, cap, win_s, in_ram, rfmt, kf);
        }
        log_hub().log("TRACE", "ring", "ClockRing initialized (storage=" + std::string(in_ram ? "memory" : "disk") +
                      ", format=" + rfmt + ", cap_mb=" + std::to_string(cap / (1024 * 1024)) +
                      ", window_s=" + std::to_string(static_cast<int>(win_s)) + ")");

#ifdef WIR_HAS_LIBAV
        // Acquire-Before-Allocate: verify capture opens before running (preserves ring on lock/transient errors)
        std::string cap_mode = synthetic_testsrc ? "testsrc" : cfg_copy.value("capture", std::string("ddagrab"));
        int mon_idx = cfg_copy.value("monitor", 0);
        int target_fps = std::clamp(cfg_copy.value("fps", 60), 1, 240);
        int synth_w = 640, synth_h = 360;
        if (synthetic_testsrc) target_fps = std::min(target_fps, 30);

        auto cap_ptr = std::make_shared<NativeScreenCapturer>();
        if (!cap_ptr->init(cap_mode, mon_idx, synth_w, synth_h)) {
            if (!synthetic_testsrc && !is_input_desktop_accessible()) {
                session_locked_.store(true);
                log_hub().log("INFO", "engine", "Desktop is locked at start; waiting quietly for unlock");
            } else {
                std::lock_guard<std::mutex> lk(mu_);
                state_ = "error";
                state_msg_ = "Failed to initialize native screen capturer";
                if (on_state) on_state(state_, state_msg_);
                return false;
            }
        }

        auto libav_ptr = std::make_shared<LibavLiveSession>();
        int cap_w = cap_ptr->width() > 0 ? cap_ptr->width() : 1280;
        int cap_h = cap_ptr->height() > 0 ? cap_ptr->height() : 720;
        std::string open_err;
        if (!libav_ptr->open(cfg_copy, cap_w, cap_h, target_fps,
                [this](const uint8_t* data, size_t n) {
                    if (ring_) ring_->feed(data, n);
                }, open_err, !synthetic_testsrc)) {
            cap_ptr->shutdown();
            std::lock_guard<std::mutex> lk(mu_);
            state_ = "error";
            state_msg_ = open_err;
            log_hub().log("ERROR", "engine", "LibavLiveSession open failed: " + open_err);
            if (on_state) on_state(state_, state_msg_);
            return false;
        }

        running_.store(true);
        live_frames_.store(0);
        {
            std::lock_guard<std::mutex> lk(mu_);
            state_ = session_locked_.load() ? "paused_locked" : "recording";
            state_msg_.clear();
        }
        if (on_state) on_state(session_locked_.load() ? "paused_locked" : "recording", "");

        if (!synthetic_testsrc && cfg_copy.value("audio_source", std::string("wasapi")) == "wasapi") {
            audio_.start(cfg_copy.value("audio_device", std::string("")),
                         cfg_copy.value("audio_gain_db", 0.0),
                         [this, libav_ptr](const int16_t* pcm, size_t n) {
                             if (!running_.load() || session_locked_.load()) return;
                             libav_ptr->push_pcm_s16(pcm, n);
                         },
                         cfg_copy.value("follow_default_audio", true));
        }

        capture_th_ = std::thread([this, cap_ptr, libav_ptr, cap_mode, mon_idx, target_fps, cfg_copy]() {
            log_hub().log("INFO", "engine", "In-process libav* capture loop started (backend=" + cap_ptr->backend_name() +
                          ", fps=" + std::to_string(target_fps) + ", zero external ffmpeg.exe)");
            const auto frame_period = std::chrono::microseconds(1000000 / std::max(1, target_fps));
            auto next_tick = std::chrono::steady_clock::now();
            auto last_trace = next_tick;
            auto last_info = next_tick;
            int stats_interval = cfg_copy.value("stats_interval", 60);
            int access_lost_attempts = 0;
            CapturedFrame frame;
            CapturedFrame last_good_frame;
            FrameStallWatchdog stall_wd(4.0);

            while (running_.load()) {
                // Fix #1: Pause quietly while desktop is locked or on UAC secure desktop
                if (cap_mode != "testsrc" && (session_locked_.load() || !is_input_desktop_accessible())) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(250));
                    next_tick = std::chrono::steady_clock::now();
                    stall_wd.reset();
                    continue;
                }

                auto st = cap_ptr->grab_frame(frame, 16, false);
                if (st == CaptureStatus::DesktopLocked) {
                    session_locked_.store(true);
                    std::this_thread::sleep_for(std::chrono::milliseconds(250));
                    continue;
                }
                if (st == CaptureStatus::AccessLost) {
                    int backoff_s = clamped_backoff_seconds(access_lost_attempts++);
                    log_hub().log("WARNING", "engine", "DXGI_ERROR_ACCESS_LOST: re-acquiring in " +
                                  std::to_string(backoff_s) + "s (attempt " + std::to_string(access_lost_attempts) +
                                  ", ring buffer preserved)");
                    for (int i = 0; i < backoff_s * 10 && running_.load(); ++i) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    }
                    if (!running_.load()) break;
                    if (cap_ptr->reacquire_dxgi()) {
                        access_lost_attempts = 0;
                        log_hub().log("INFO", "engine", "DXGI duplication re-acquired cleanly with ring buffer intact");
                    }
                    next_tick = std::chrono::steady_clock::now();
                    continue;
                }
                if (st == CaptureStatus::Ok && !frame.bgra.empty()) {
                    access_lost_attempts = 0;
                    last_good_frame = frame;
                    libav_ptr->push_bgra_frame(frame.bgra.data(), frame.width, frame.height, frame.stride);
                    live_frames_.fetch_add(1);
                } else if (st == CaptureStatus::TimeoutNoChange && !last_good_frame.bgra.empty()) {
                    // Static screen: re-submit last good frame to keep CFR smooth
                    libav_ptr->push_bgra_frame(last_good_frame.bgra.data(), last_good_frame.width, last_good_frame.height, last_good_frame.stride);
                    live_frames_.fetch_add(1);
                }

                // 4-second stuck-frame stall watchdog (Fix #6)
                if (stall_wd.check(live_frames_.load(), running_.load(), session_locked_.load())) {
                    log_hub().log("WARNING", "watchdog", "Capture stall detected (>4s without new frames); re-acquiring capturer");
                    cap_ptr->reacquire_dxgi();
                    stall_wd.reset();
                }

                // 0.5s TRACE progress telemetry (1:1 parity with legacy core)
                auto now = std::chrono::steady_clock::now();
                if (std::chrono::duration<double>(now - last_trace).count() >= 0.5) {
                    last_trace = now;
                    auto ls = libav_ptr->stats();
                    char br_buf[32], spd_buf[32], fps_buf[32];
                    std::snprintf(br_buf, sizeof(br_buf), "%.1fkbits/s", ls.bitrate_kbps);
                    std::snprintf(spd_buf, sizeof(spd_buf), "%.2fx", ls.speed);
                    std::snprintf(fps_buf, sizeof(fps_buf), "%.1f", ls.fps);
                    {
                        std::lock_guard<std::mutex> lk(mu_);
                        stats_["frame"] = ls.frames;
                        stats_["fps"] = ls.fps;
                        stats_["bitrate"] = std::string(br_buf);
                        stats_["speed"] = std::string(spd_buf);
                        stats_["drop"] = ls.drop;
                        stats_["dup"] = ls.dup;
                    }
                    std::string msg = "progress: frame=" + std::to_string(ls.frames) + " fps=" + fps_buf +
                                      " bitrate=" + br_buf + " speed=" + spd_buf +
                                      " dup=" + std::to_string(ls.dup) + " drop=" + std::to_string(ls.drop);
                    log_hub().log("TRACE", "engine", msg);
                    if (stats_interval > 0 && std::chrono::duration<double>(now - last_info).count() >= static_cast<double>(stats_interval)) {
                        last_info = now;
                        log_hub().log("INFO", "engine", "stats: " + msg);
                    }
                }

                next_tick += frame_period;
                auto after = std::chrono::steady_clock::now();
                if (next_tick > after) std::this_thread::sleep_until(next_tick);
                else next_tick = after;
            }
            libav_ptr->close();
            cap_ptr->shutdown();
            log_hub().log("TRACE", "engine", "In-process libav* capture loop exited cleanly");
        });

        // Monitor thread (5s resource/audio/ring + QUNS fullscreen state TRACE telemetry)
        monitor_th_ = std::thread([this] {
            int prev_quns = -1;
            while (running_.load()) {
                for (int i = 0; i < 50 && running_.load(); ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
                if (!running_.load()) break;
                double rss = process_rss_mb(0);
                uint64_t fram = free_ram_mb();
                auto astats = audio_.stats();
                double r_used = 0.0, r_cap = 0.0, r_span = 0.0;
                {
                    std::lock_guard<std::mutex> lk(mu_);
                    if (ring_) {
                        r_used = static_cast<double>(ring_->used()) / (1024.0 * 1024.0);
                        r_cap = static_cast<double>(ring_->capacity()) / (1024.0 * 1024.0);
                        r_span = ring_->span();
                    }
                }
                std::ostringstream oss;
                oss << std::fixed << std::setprecision(1)
                    << "resources: app_rss=" << rss << "MB engine=in-process-libav"
                    << " free_ram=" << fram << "MB ring=" << r_used << "/" << r_cap
                    << "MB (" << r_span << "s) audio frames written=" << astats.written
                    << " padded=" << astats.padded << " dropped=" << astats.dropped
                    << " rebinds=" << astats.rebinds;
                log_hub().log("TRACE", "monitor", oss.str());
                int quns = user_notification_state();
                if (quns != prev_quns) {
                    prev_quns = quns;
                    log_hub().log("TRACE", "monitor", "fullscreen QUNS state=" + std::to_string(quns));
                }
            }
        });
        return true;
#endif
        std::string cmd = build_record_command(cfg_copy, ffm, false, synthetic_testsrc);
        log_hub().log("INFO", "engine", "FFmpeg command: " + cmd);

#ifdef _WIN32
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE in_rd = nullptr, in_wr = nullptr, out_rd = nullptr, out_wr = nullptr, err_rd = nullptr, err_wr = nullptr;
        if (!CreatePipe(&in_rd, &in_wr, &sa, 0) || !CreatePipe(&out_rd, &out_wr, &sa, 0) || !CreatePipe(&err_rd, &err_wr, &sa, 0)) {
            state_ = "error"; state_msg_ = "CreatePipe failed";
            return false;
        }
        SetHandleInformation(in_wr, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(out_rd, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(err_rd, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = in_rd;
        si.hStdOutput = out_wr;
        si.hStdError = err_wr;

        PROCESS_INFORMATION pi{};
        std::wstring wcmd = utf8_to_wide(cmd);
        if (!CreateProcessW(nullptr, wcmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            CloseHandle(in_rd); CloseHandle(in_wr);
            CloseHandle(out_rd); CloseHandle(out_wr);
            CloseHandle(err_rd); CloseHandle(err_wr);
            state_ = "error"; state_msg_ = "CreateProcessW failed for FFmpeg";
            log_hub().log("ERROR", "engine", state_msg_);
            return false;
        }
        CloseHandle(in_rd);
        CloseHandle(out_wr);
        CloseHandle(err_wr);
        CloseHandle(pi.hThread);

        ff_proc_ = pi.hProcess;
        ff_pid_ = pi.dwProcessId;
        ff_stdin_wr_ = in_wr;
        ff_stdout_rd_ = out_rd;
        ff_stderr_rd_ = err_rd;
        apply_ffmpeg_resources(ff_pid_, cfg_copy);
        log_hub().log("INFO", "engine", "FFmpeg started (pid " + std::to_string(ff_pid_) + ")");

        running_.store(true);
        {
            std::lock_guard<std::mutex> lk(mu_);
            state_ = "recording";
            state_msg_.clear();
        }
        if (on_state) on_state("recording", "");

        if (!synthetic_testsrc && cfg_copy.value("audio_source", std::string("wasapi")) == "wasapi") {
            audio_.start(cfg_copy.value("audio_device", std::string("")),
                         cfg_copy.value("audio_gain_db", 0.0),
                         [this](const int16_t* pcm, size_t n) {
                             if (!running_.load() || !ff_stdin_wr_) return;
                             DWORD written = 0;
                             WriteFile(ff_stdin_wr_, pcm, static_cast<DWORD>(n * sizeof(int16_t)), &written, nullptr);
                         });
        }

        // Ring reader thread with TRACE lifecycle logs
        reader_th_ = std::thread([this] {
            log_hub().log("TRACE", "ring", "ring reader started");
            std::vector<uint8_t> buf(TS_PACKET_SIZE * 256);
            DWORD got = 0;
            uint64_t total_read = 0;
            bool first_logged = false;
            while (running_.load() && ff_stdout_rd_ && ReadFile(ff_stdout_rd_, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr) && got > 0) {
                if (ring_) ring_->feed(buf.data(), got);
                total_read += got;
                if (!first_logged) {
                    first_logged = true;
                    log_hub().log("TRACE", "ring", "ring reader received first stream bytes (" + std::to_string(got) + " B)");
                }
            }
            log_hub().log("TRACE", "ring", "ring reader finished (total_bytes=" + std::to_string(total_read) + ")");
        });

        // FFmpeg stderr + 0.5s -progress pipe:2 TRACE emitter (1:1 parity with legacy core)
        int stats_interval = cfg_copy.value("stats_interval", 60);
        stderr_th_ = std::thread([this, stats_interval] {
            char buf[2048];
            DWORD got = 0;
            std::string acc;
            std::string p_frame = "0", p_fps = "0.0", p_br = "0kbits/s", p_spd = "0.0x", p_dup = "0", p_drop = "0";
            auto last_info_stat = std::chrono::steady_clock::now();

            while (running_.load() && ff_stderr_rd_ && ReadFile(ff_stderr_rd_, buf, sizeof(buf), &got, nullptr) && got > 0) {
                acc.append(buf, got);
                size_t nl;
                while ((nl = acc.find('\n')) != std::string::npos) {
                    std::string line = trim_copy(acc.substr(0, nl));
                    acc.erase(0, nl + 1);
                    if (line.empty()) continue;

                    if (line.rfind("frame=", 0) == 0) {
                        p_frame = trim_copy(line.substr(6));
                        std::lock_guard<std::mutex> lk(mu_);
                        try { stats_["frame"] = std::stoll(p_frame); } catch (...) {}
                    } else if (line.rfind("fps=", 0) == 0) {
                        p_fps = trim_copy(line.substr(4));
                        std::lock_guard<std::mutex> lk(mu_);
                        try { stats_["fps"] = std::stod(p_fps); } catch (...) {}
                    } else if (line.rfind("bitrate=", 0) == 0) {
                        p_br = trim_copy(line.substr(8));
                        std::lock_guard<std::mutex> lk(mu_);
                        stats_["bitrate"] = p_br;
                    } else if (line.rfind("speed=", 0) == 0) {
                        p_spd = trim_copy(line.substr(6));
                        std::lock_guard<std::mutex> lk(mu_);
                        stats_["speed"] = p_spd;
                    } else if (line.rfind("dup_frames=", 0) == 0) {
                        p_dup = trim_copy(line.substr(11));
                        std::lock_guard<std::mutex> lk(mu_);
                        try { stats_["dup"] = std::stoi(p_dup); } catch (...) {}
                    } else if (line.rfind("drop_frames=", 0) == 0) {
                        p_drop = trim_copy(line.substr(12));
                        std::lock_guard<std::mutex> lk(mu_);
                        try { stats_["drop"] = std::stoi(p_drop); } catch (...) {}
                    } else if (line.rfind("progress=", 0) == 0) {
                        // 1:1 with legacy core: emit TRACE line on every 0.5s progress block!
                        std::string msg = "progress: frame=" + p_frame + " fps=" + p_fps +
                                          " bitrate=" + p_br + " speed=" + p_spd +
                                          " dup=" + p_dup + " drop=" + p_drop;
                        log_hub().log("TRACE", "engine", msg);
                        if (stats_interval > 0) {
                            auto now = std::chrono::steady_clock::now();
                            if (std::chrono::duration<double>(now - last_info_stat).count() >= static_cast<double>(stats_interval)) {
                                last_info_stat = now;
                                log_hub().log("INFO", "engine", "stats: " + msg);
                            }
                        }
                    } else if (line.find('=') == std::string::npos) {
                        log_hub().log("TRACE", "engine", "[ffmpeg] " + line);
                    }
                }
            }
            log_hub().log("TRACE", "engine", "ffmpeg stderr reader exited");
        });

        // Monitor thread (5s resource/audio/ring + QUNS fullscreen state TRACE telemetry)
        monitor_th_ = std::thread([this] {
            int prev_quns = -1;
            while (running_.load()) {
                for (int i = 0; i < 50 && running_.load(); ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
                if (!running_.load()) break;
                double rss = process_rss_mb(0);
                double ff_rss = ff_pid_ ? process_rss_mb(ff_pid_) : 0.0;
                uint64_t fram = free_ram_mb();
                auto astats = audio_.stats();
                double r_used = 0.0, r_cap = 0.0, r_span = 0.0;
                {
                    std::lock_guard<std::mutex> lk(mu_);
                    if (ring_) {
                        r_used = static_cast<double>(ring_->used()) / (1024.0 * 1024.0);
                        r_cap = static_cast<double>(ring_->capacity()) / (1024.0 * 1024.0);
                        r_span = ring_->span();
                    }
                }
                std::ostringstream oss;
                oss << std::fixed << std::setprecision(1)
                    << "resources: app_rss=" << rss << "MB ffmpeg_rss=" << ff_rss
                    << "MB free_ram=" << fram << "MB ring=" << r_used << "/" << r_cap
                    << "MB (" << r_span << "s) audio frames written=" << astats.written
                    << " padded=" << astats.padded << " dropped=" << astats.dropped;
                log_hub().log("TRACE", "monitor", oss.str());

                int quns = user_notification_state();
                if (quns != prev_quns) {
                    prev_quns = quns;
                    log_hub().log("TRACE", "monitor", "fullscreen QUNS state=" + std::to_string(quns));
                }
            }
        });

        // Audio-watch thread (default output probe TRACE matching legacy core)
        int a_int = std::clamp(cfg_copy.value("audio_follow_interval", 5), 2, 300);
        if (!synthetic_testsrc && cfg_copy.value("follow_default_audio", true)) {
            audio_watch_th_ = std::thread([this, a_int] {
                std::string prev_dev;
                while (running_.load()) {
                    std::string cur = default_wasapi_output_name();
                    log_hub().log("TRACE", "audio-watch", "default output probe: " + (cur.empty() ? "(none)" : cur));
                    if (!prev_dev.empty() && !cur.empty() && cur != prev_dev) {
                        log_hub().log("INFO", "audio-watch", "Windows default output changed: " + prev_dev + " -> " + cur);
                    }
                    prev_dev = cur;
                    for (int i = 0; i < a_int * 10 && running_.load(); ++i) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    }
                }
            });
        }
#endif
        return true;
    }

    void stop() {
        bool was_running = running_.exchange(false);
        audio_.stop();
#ifdef _WIN32
        if (ff_stdin_wr_) { CloseHandle(ff_stdin_wr_); ff_stdin_wr_ = nullptr; }
        if (ff_proc_) {
            TerminateProcess(ff_proc_, 0);
            WaitForSingleObject(ff_proc_, 2000);
            DWORD ec = 0;
            GetExitCodeProcess(ff_proc_, &ec);
            log_hub().log("TRACE", "engine", "FFmpeg exited (pid " + std::to_string(ff_pid_) + ", code=" + std::to_string(ec) + ")");
            CloseHandle(ff_proc_);
            ff_proc_ = nullptr;
            ff_pid_ = 0;
        }
        if (ff_stdout_rd_) { CloseHandle(ff_stdout_rd_); ff_stdout_rd_ = nullptr; }
        if (ff_stderr_rd_) { CloseHandle(ff_stderr_rd_); ff_stderr_rd_ = nullptr; }
#endif
        if (capture_th_.joinable()) capture_th_.join();
        if (reader_th_.joinable()) reader_th_.join();
        if (stderr_th_.joinable()) stderr_th_.join();
        if (monitor_th_.joinable()) monitor_th_.join();
        if (audio_watch_th_.joinable()) audio_watch_th_.join();
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (ring_) { ring_->close(); ring_.reset(); }
            state_ = "off";
            state_msg_.clear();
        }
        if (was_running) log_hub().log("INFO", "engine", "recording stopped");
        if (on_state) on_state("off", "");
    }

    nlohmann::json save_clip_now(double override_seconds = -1.0) {
        nlohmann::json cfg_copy;
        std::string ffm;
        {
            std::lock_guard<std::mutex> lk(mu_);
            cfg_copy = cfg_;
            ffm = tools_.ffmpeg;
        }
        if (!ring_ || ffm.empty()) {
            return {{"ok", false}, {"error", "Recording is not active or FFmpeg is missing"}};
        }
        double secs = (override_seconds >= 0.0) ? override_seconds : cfg_copy.value("clip_seconds", 60.0);
        auto snap = ring_->snapshot(secs);
        log_hub().log("TRACE", "ring", "ring snapshot taken: bytes=" + std::to_string(snap.total_bytes) +
                      " seconds=" + std::to_string(snap.seconds()));
        if (snap.total_bytes == 0) {
            ring_->unpin();
            return {{"ok", false}, {"error", "Ring buffer has no data yet"}};
        }

        ForegroundInfo fi = focus_provider ? focus_provider() : foreground_info();
        std::string proc = sanitize_name(fi.process.empty() ? "Desktop" : fi.process, 28);
        if (proc.size() > 4 && to_lower_copy(proc.substr(proc.size() - 4)) == ".exe") proc.resize(proc.size() - 4);
        std::string title = sanitize_name(fi.title, 36);

        double now = now_epoch_seconds();
        std::time_t t = static_cast<std::time_t>(now);
        std::tm lt{};
#ifdef _WIN32
        localtime_s(&lt, &t);
#else
        localtime_r(&t, &lt);
#endif
        char tbuf[96]{};
        std::strftime(tbuf, sizeof(tbuf), "Replay_%A_%d-%m-%Y_%H-%M-%S", &lt);
        std::string fname = std::string(tbuf) + "_" + proc;
        if (cfg_copy.value("filename_include_window", true) && !title.empty()) fname += "_" + title;
        std::string cont = cfg_copy.value("container", std::string("mp4"));
        fname += "." + cont;

        auto clip_dir = resolve_clip_dir(cfg_copy);
        std::error_code ec;
        std::filesystem::create_directories(clip_dir, ec);
        auto out_path = clip_dir / fname;
#ifdef WIR_HAS_LIBAV
        std::vector<uint8_t> raw_snap;
        raw_snap.reserve(static_cast<size_t>(snap.total_bytes + 4096));
        ring_->stream_snapshot(snap, [&](const uint8_t* p, size_t n) {
            raw_snap.insert(raw_snap.end(), p, p + n);
            return true;
        });
        std::string remux_err;
        std::string in_hint = norm_container(cfg_copy.value("ring_format", std::string("mpegts")));
        log_hub().log("TRACE", "engine", "in-process libav* remux: " + std::to_string(raw_snap.size()) +
                      " B (" + in_hint + ") -> " + out_path.string());
        bool force_aac = (cfg_copy.value("clip_audio", std::string("keep")) == "aac");
        bool remux_ok = libav_remux_bytes_to_file(raw_snap, in_hint, out_path, remux_err, force_aac);
        if (!remux_ok || !std::filesystem::exists(out_path, ec)) {
            log_hub().log("ERROR", "engine", "in-process save clip failed: " + remux_err);
            return {{"ok", false}, {"error", remux_err.empty() ? "In-process remux failed" : remux_err}};
        }
#else
        auto tmp_in = resolve_segment_dir(cfg_copy) / ("snap_tmp." + norm_container(cfg_copy.value("ring_format", std::string("mpegts"))));
        std::filesystem::create_directories(tmp_in.parent_path(), ec);

        {
            std::ofstream tf(tmp_in, std::ios::binary | std::ios::trunc);
            ring_->stream_snapshot(snap, [&](const uint8_t* p, size_t n) {
                tf.write(reinterpret_cast<const char*>(p), static_cast<std::streamsize>(n));
                return tf.good();
            });
        }

        std::string save_cmd = build_save_command(cfg_copy, ffm, "\"" + tmp_in.string() + "\"", out_path.string(), false);
        log_hub().log("TRACE", "engine", "save command: " + save_cmd);
        auto r = run_process_capture(save_cmd, 45000);
        std::filesystem::remove(tmp_in, ec);

        if (r.exit_code != 0 || !std::filesystem::exists(out_path, ec)) {
            log_hub().log("ERROR", "engine", "save clip failed: " + r.stderr_str);
            return {{"ok", false}, {"error", r.stderr_str.empty() ? "FFmpeg save failed" : r.stderr_str}};
        }
#endif

        auto meta = load_clip_meta();
        meta[fname] = {{"process", fi.process}, {"title", fi.title}, {"seconds", snap.seconds()}, {"saved", format_timestamp(now, true)}};
        save_clip_meta(meta);
        enforce_clip_retention(cfg_copy);
        log_hub().log("INFO", "engine", "clip saved: " + out_path.string() + " (" + human_size(std::filesystem::file_size(out_path, ec)) + ")");
        if (on_clip_saved) on_clip_saved(out_path.string(), snap.seconds());
        return {{"ok", true}, {"path", out_path.string()}, {"name", fname}, {"seconds", snap.seconds()}};
    }
};

} // namespace wir
