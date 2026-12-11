#pragma once
/**
 * Core Replay Engine, FFmpeg command builders, Clip Manager, Thumbnails,
 * Retention, Capture Self-Test, and ProcessWatcher (1:1 port of pyir_core.py).
 */

#include <atomic>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "audio_wasapi.hpp"
#include "ffmpeg.hpp"
#include "json.hpp"
#include "log.hpp"
#include "paths.hpp"
#include "resources.hpp"
#include "ring.hpp"
#include "settings.hpp"
#include "win_platform.hpp"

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
    std::string audio_src = cfg.value("audio_source", std::string("wasapi"));
    std::string acodec = cfg.value("audio_codec", std::string("aac"));
    std::string abr = cfg.value("audio_bitrate", std::string("160k"));
    int asr = cfg.value("audio_sample_rate", 48000);
    int ach = cfg.value("audio_channels", 2);
    double kf = cfg.value("keyframe_seconds", 2.0);
    bool is_ring = cfg.value("buffer_mode", std::string("ring")) == "ring";
    std::string rfmt = norm_container(is_ring ? cfg.value("ring_format", std::string("mpegts"))
                                              : cfg.value("segment_format", std::string("mpegts")));

    std::ostringstream cmd;
    cmd << "\"" << (for_preview ? "{ffmpeg}" : ffmpeg_bin) << "\" -hide_banner -loglevel warning -y -nostats -progress pipe:2 -stats_period 0.5 ";

    if (cap == "ddagrab") {
        cmd << "-f lavfi -i ddagrab=output_idx=" << mon << ":framerate=" << fps << ":draw_mouse=" << (draw_mouse ? 1 : 0) << " ";
    } else if (cap == "gfxcapture") {
        cmd << "-f lavfi -i gfxcapture=framerate=" << fps << ":draw_mouse=" << (draw_mouse ? 1 : 0) << " ";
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
    if (!preset.empty()) cmd << "-preset " << preset << " ";
    if (tune != "none" && tune != "auto" && !tune.empty()) cmd << "-tune " << tune << " ";
    if (rc == "cbr") cmd << "-b:v " << vbr << " -maxrate " << vbr << " -bufsize " << vbr << " ";
    else if (rc == "vbr") cmd << "-b:v " << vbr << (maxbr.empty() ? "" : (" -maxrate " + maxbr)) << " ";
    else cmd << (venc.find("nvenc") != std::string::npos ? "-cq " : "-crf ") << qual << " ";

    if (cap == "ddagrab" && !cfg.value("zero_copy", false)) {
        cmd << "-vf hwdownload,format=bgra,format=nv12 ";
    } else if (res != "native" && res.find('x') != std::string::npos) {
        cmd << "-vf scale=" << res << " ";
    }

    cmd << "-force_key_frames expr:gte(t,n_forced*" << kf << ") -r " << fps << " ";
    if (has_audio) {
        cmd << "-c:a " << acodec << " ";
        if (audio_supports_bitrate(acodec, rfmt)) cmd << "-b:a " << abr << " ";
        cmd << "-ar " << asr << " -ac " << ach << " -map 0:v -map 1:a ";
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
    else if (ca == "aac") cmd << "-c:a aac -b:a 192k ";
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

class ReplayEngine {
    mutable std::mutex mu_;
    nlohmann::json cfg_;
    ResolvedTools tools_;
    std::string state_ = "off";
    std::string state_msg_;
    std::atomic<bool> running_{false};
    std::unique_ptr<ClockRing> ring_;
    WasapiLoopbackCapturer audio_;
    std::thread reader_th_;
    std::thread stderr_th_;
    uint32_t ff_pid_ = 0;
#ifdef _WIN32
    HANDLE ff_proc_ = nullptr;
    HANDLE ff_stdin_wr_ = nullptr;
    HANDLE ff_stdout_rd_ = nullptr;
    HANDLE ff_stderr_rd_ = nullptr;
#endif
    nlohmann::json stats_ = {{"fps", 0.0}, {"bitrate", "0kbits/s"}, {"speed", "0.0x"}, {"drop", 0}, {"dup", 0}, {"buffer_s", 0.0}};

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

    nlohmann::json status_json() const {
        std::lock_guard<std::mutex> lk(mu_);
        nlohmann::json st = stats_;
        if (ring_) {
            st["buffer_s"] = ring_->span();
            st["ring_used_mb"] = static_cast<double>(ring_->used()) / (1024.0 * 1024.0);
            st["ring_cap_mb"] = static_cast<double>(ring_->capacity()) / (1024.0 * 1024.0);
            st["ring_in_ram"] = ring_->is_in_ram();
        }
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

        reader_th_ = std::thread([this] {
            std::vector<uint8_t> buf(TS_PACKET_SIZE * 256);
            DWORD got = 0;
            while (running_.load() && ff_stdout_rd_ && ReadFile(ff_stdout_rd_, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr) && got > 0) {
                if (ring_) ring_->feed(buf.data(), got);
            }
        });

        stderr_th_ = std::thread([this] {
            char buf[2048];
            DWORD got = 0;
            std::string acc;
            while (running_.load() && ff_stderr_rd_ && ReadFile(ff_stderr_rd_, buf, sizeof(buf), &got, nullptr) && got > 0) {
                acc.append(buf, got);
                size_t nl;
                while ((nl = acc.find('\n')) != std::string::npos) {
                    std::string line = trim_copy(acc.substr(0, nl));
                    acc.erase(0, nl + 1);
                    if (line.rfind("fps=", 0) == 0) {
                        std::lock_guard<std::mutex> lk(mu_);
                        try { stats_["fps"] = std::stod(line.substr(4)); } catch (...) {}
                    } else if (line.rfind("bitrate=", 0) == 0) {
                        std::lock_guard<std::mutex> lk(mu_);
                        stats_["bitrate"] = line.substr(8);
                    } else if (line.rfind("speed=", 0) == 0) {
                        std::lock_guard<std::mutex> lk(mu_);
                        stats_["speed"] = line.substr(6);
                    } else if (line.rfind("drop_frames=", 0) == 0) {
                        std::lock_guard<std::mutex> lk(mu_);
                        try { stats_["drop"] = std::stoi(line.substr(12)); } catch (...) {}
                    } else if (!line.empty() && line.find('=') == std::string::npos) {
                        log_hub().log("TRACE", "engine", "[ffmpeg] " + line);
                    }
                }
            }
        });
#endif
        return true;
    }

    void stop() {
        running_.store(false);
        audio_.stop();
#ifdef _WIN32
        if (ff_stdin_wr_) { CloseHandle(ff_stdin_wr_); ff_stdin_wr_ = nullptr; }
        if (ff_proc_) {
            TerminateProcess(ff_proc_, 0);
            WaitForSingleObject(ff_proc_, 2000);
            CloseHandle(ff_proc_);
            ff_proc_ = nullptr;
            ff_pid_ = 0;
        }
        if (ff_stdout_rd_) { CloseHandle(ff_stdout_rd_); ff_stdout_rd_ = nullptr; }
        if (ff_stderr_rd_) { CloseHandle(ff_stderr_rd_); ff_stderr_rd_ = nullptr; }
#endif
        if (reader_th_.joinable()) reader_th_.join();
        if (stderr_th_.joinable()) stderr_th_.join();
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (ring_) { ring_->close(); ring_.reset(); }
            state_ = "off";
            state_msg_.clear();
        }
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
        auto r = run_process_capture(save_cmd, 45000);
        std::filesystem::remove(tmp_in, ec);

        if (r.exit_code != 0 || !std::filesystem::exists(out_path, ec)) {
            log_hub().log("ERROR", "engine", "save clip failed: " + r.stderr_str);
            return {{"ok", false}, {"error", r.stderr_str.empty() ? "FFmpeg save failed" : r.stderr_str}};
        }

        auto meta = load_clip_meta();
        meta[fname] = {{"process", fi.process}, {"title", fi.title}, {"seconds", snap.seconds()}, {"saved", format_timestamp(now, true)}};
        save_clip_meta(meta);
        log_hub().log("INFO", "engine", "clip saved: " + out_path.string() + " (" + human_size(std::filesystem::file_size(out_path, ec)) + ")");
        if (on_clip_saved) on_clip_saved(out_path.string(), snap.seconds());
        return {{"ok", true}, {"path", out_path.string()}, {"name", fname}, {"seconds", snap.seconds()}};
    }
};

} // namespace wir
