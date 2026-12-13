#pragma once
/**
 * FFmpeg tool resolution, compatibility enforcement, CLI patching/auto-reversion,
 * codec self-testing, and update checking (1:1 port of pyir_ffmpeg.py).
 */

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "json.hpp"
#include "log.hpp"
#include "libav_engine.hpp"
#include "paths.hpp"

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#endif

namespace wir {

inline std::string to_lower_copy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

inline std::string trim_copy(std::string s) {
    auto b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    auto e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

inline bool starts_with_any(const std::string& n, const std::vector<std::string>& prefixes) {
    for (const auto& p : prefixes) {
        if (n == p || n.rfind(p, 0) == 0) return true;
    }
    return false;
}

// ---- Exact Container / Codec Compatibility Matrix (1:1 with pyir_ffmpeg.py) ----
inline std::string norm_container(const std::string& container) {
    std::string c = to_lower_copy(trim_copy(container.empty() ? "mpegts" : container));
    if (c == "ts" || c == "mpegtsraw") return "mpegts";
    if (c == "mkv" || c == "matroska,webm") return "matroska";
    return c;
}

inline bool ts_compatible(const std::string& name, const std::string& kind) {
    std::string n = to_lower_copy(trim_copy(name));
    if (kind == "video") {
        return starts_with_any(n, {"h264", "libx264", "libopenh264", "hevc", "libx265", "mpeg2", "mpeg4", "libxvid", "mpeg1", "cavs", "vc1"});
    }
    return starts_with_any(n, {"aac", "libfdk_aac", "aac_mf", "ac3", "eac3", "mp2", "libtwolame", "mp3", "libmp3lame", "libshine", "opus", "libopus", "s302m", "pcm_bluray"});
}

inline bool container_supports_video(const std::string& container, const std::string& encoder) {
    std::string c = norm_container(container);
    std::string n = to_lower_copy(trim_copy(encoder));
    if (n.empty() || n == "copy") return true;
    if (c == "matroska" || c == "nut") return true;
    if (c == "mpegts") return ts_compatible(n, "video");
    if (c == "mp4") return starts_with_any(n, {"h264", "libx264", "libopenh264", "hevc", "libx265", "av1", "libsvtav1", "libaom", "librav1e", "mpeg4", "libxvid", "mpeg2", "vp9", "libvpx-vp9"});
    if (c == "mov") return starts_with_any(n, {"h264", "libx264", "libopenh264", "hevc", "libx265", "prores", "mpeg4", "libxvid", "mjpeg", "dnxhd"});
    if (c == "webm") return starts_with_any(n, {"vp8", "vp9", "libvpx", "av1", "libsvtav1", "libaom", "librav1e"});
    if (c == "flv") return starts_with_any(n, {"h264", "libx264", "libopenh264", "flv"});
    if (c == "mpeg") return starts_with_any(n, {"mpeg1", "mpeg2", "h264", "libx264"});
    if (c == "ogg") return starts_with_any(n, {"theora", "libtheora", "vp8", "vp9", "libvpx"});
    if (c == "avi") return starts_with_any(n, {"h264", "libx264", "mpeg4", "libxvid", "mjpeg", "ffv1", "huffyuv", "utvideo", "wmv1", "wmv2", "msmpeg4"});
    if (c == "asf") return starts_with_any(n, {"wmv1", "wmv2", "msmpeg4", "h264", "libx264", "mpeg4"});
    return true;
}

inline bool container_supports_audio(const std::string& container, const std::string& encoder) {
    std::string c = norm_container(container);
    std::string n = to_lower_copy(trim_copy(encoder));
    if (n.empty() || n == "copy") return true;
    std::string nc = (n == "mp3") ? "libmp3lame" : (n == "opus") ? "libopus" : (n == "vorbis") ? "libvorbis" : n;
    if (c == "mpegts") {
        if (n.rfind("pcm_", 0) == 0 && n != "pcm_bluray") return false;
        return ts_compatible(nc, "audio");
    }
    if (c == "matroska" || c == "nut") return nc != "s302m";
    auto in_set = [&](const std::set<std::string>& s) { return s.count(n) > 0 || s.count(nc) > 0; };
    if (c == "mp4") return in_set({"aac", "libfdk_aac", "aac_mf", "mp3", "libmp3lame", "mp3_mf", "libshine", "mp2", "libtwolame", "ac3", "ac3_fixed", "eac3", "opus", "libopus", "flac", "alac"});
    if (c == "mov") return in_set({"aac", "libfdk_aac", "aac_mf", "alac", "ac3", "ac3_fixed", "eac3", "mp3", "libmp3lame", "mp3_mf", "pcm_s16le", "pcm_s24le", "pcm_s32le", "pcm_f32le"});
    if (c == "webm") return in_set({"libopus", "opus", "libvorbis", "vorbis"});
    if (c == "ogg") return in_set({"libopus", "opus", "libvorbis", "vorbis", "flac", "speex"});
    if (c == "flv") return in_set({"aac", "libfdk_aac", "libmp3lame", "mp3", "pcm_s16le"});
    if (c == "mpeg") return in_set({"mp2", "libtwolame", "libmp3lame", "mp3", "ac3", "ac3_fixed", "pcm_s16le"});
    if (c == "avi") return in_set({"libmp3lame", "mp3", "ac3", "ac3_fixed", "pcm_s16le", "pcm_u8", "aac", "mp2", "libtwolame"});
    if (c == "asf") return in_set({"wmav1", "wmav2", "libmp3lame", "mp3", "ac3", "pcm_s16le", "aac"});
    return true;
}

inline std::string fallback_video_codec_for_container(const std::string& container, const std::string& current_codec) {
    if (container_supports_video(container, current_codec)) return current_codec;
    std::string c = norm_container(container);
    if (c == "webm") return "libvpx-vp9";
    if (c == "ogg") return "libtheora";
    if (c == "mpeg") return "mpeg2video";
    return "h264_nvenc";
}

inline std::string fallback_audio_codec_for_container(const std::string& container, const std::string& current_codec) {
    if (container_supports_audio(container, current_codec)) return current_codec;
    std::string c = norm_container(container);
    std::string cur = to_lower_copy(trim_copy(current_codec));
    if (c == "mpegts" && cur.rfind("pcm_", 0) == 0) return "s302m";
    if (c != "mpegts" && cur == "s302m") return container_supports_audio(c, "pcm_s16le") ? "pcm_s16le" : "aac";
    if (c == "webm" || c == "ogg") return "libopus";
    if (c == "mpeg") return "mp2";
    return "aac";
}

inline std::vector<int> allowed_audio_sample_rates(const std::string& codec, const std::string& container = "") {
    std::string n = to_lower_copy(trim_copy(codec.empty() ? "aac" : codec));
    if (!container.empty() && norm_container(container) == "mpegts" && n.rfind("pcm_", 0) == 0) n = "s302m";
    if (n == "s302m" || n == "libopus" || n == "opus") return {48000};
    if (n == "ac3" || n == "ac3_fixed" || n == "eac3") return {32000, 44100, 48000};
    if (n == "mp2" || n == "libtwolame" || n == "libmp3lame" || n == "mp3" || n == "mp3_mf" || n == "libshine") {
        return {22050, 32000, 44100, 48000};
    }
    return {22050, 32000, 44100, 48000, 96000};
}

inline std::vector<int> allowed_audio_channels(const std::string& codec, const std::string& container = "") {
    std::string n = to_lower_copy(trim_copy(codec.empty() ? "aac" : codec));
    if (!container.empty() && norm_container(container) == "mpegts" && n.rfind("pcm_", 0) == 0) n = "s302m";
    if (n == "s302m") return {2, 6};
    if (n == "mp2" || n == "libtwolame" || n == "libmp3lame" || n == "mp3" || n == "mp3_mf" || n == "libshine") {
        return {1, 2};
    }
    return {1, 2, 6};
}

inline bool audio_supports_bitrate(const std::string& codec, const std::string& container = "") {
    std::string n = to_lower_copy(trim_copy(codec.empty() ? "aac" : codec));
    if (!container.empty() && norm_container(container) == "mpegts" && n.rfind("pcm_", 0) == 0) n = "s302m";
    return !starts_with_any(n, {"pcm_", "s302m", "flac", "alac", "wavpack", "tta"});
}

// ---- Command line tokenization & CLI auto-reversion ----
inline std::vector<std::string> split_cmdline(const std::string& cmd) {
    std::vector<std::string> out;
    std::string cur;
    bool in_q = false;
    char qch = 0;
    for (size_t i = 0; i < cmd.size(); ++i) {
        char c = cmd[i];
        if (in_q) {
            if (c == qch) in_q = false;
            else cur.push_back(c);
        } else if (c == '"' || c == '\'') {
            in_q = true;
            qch = c;
        } else if (std::isspace(static_cast<unsigned char>(c))) {
            if (!cur.empty()) { out.push_back(cur); cur.clear(); }
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

inline std::string join_cmdline(const std::vector<std::string>& toks) {
    std::ostringstream oss;
    for (size_t i = 0; i < toks.size(); ++i) {
        if (i) oss << ' ';
        bool need_q = toks[i].empty() || toks[i].find_first_of(" \t\"") != std::string::npos;
        if (need_q) oss << '"' << toks[i] << '"';
        else oss << toks[i];
    }
    return oss.str();
}

struct CliEnforceResult {
    std::string sanitized_cmd;
    nlohmann::json updates = nlohmann::json::object();
    std::vector<std::string> reversions;
};

inline CliEnforceResult enforce_and_parse_cmdline(const std::string& cmd_text, const nlohmann::json& cur_cfg, const std::string& kind) {
    CliEnforceResult res;
    auto toks = split_cmdline(cmd_text);
    bool is_ring = cur_cfg.value("buffer_mode", std::string("ring")) == "ring";
    std::string active_fmt = norm_container(is_ring ? cur_cfg.value("ring_format", std::string("mpegts"))
                                                    : cur_cfg.value("segment_format", std::string("mpegts")));

    // First detect any explicit -f <container> override
    for (size_t i = 0; i + 1 < toks.size(); ++i) {
        if (toks[i] == "-f" && toks[i + 1] != "lavfi" && toks[i + 1] != "s16le" && toks[i + 1] != "gdigrab" && toks[i + 1] != "dshow") {
            active_fmt = norm_container(toks[i + 1]);
            res.updates[is_ring ? "ring_format" : "segment_format"] = active_fmt;
        }
    }

    std::string active_a_codec = cur_cfg.value("audio_codec", std::string("aac"));
    for (size_t i = 0; i + 1 < toks.size(); ++i) {
        if (toks[i] == "-c:v" || toks[i] == "-vcodec") {
            std::string vc = toks[i + 1];
            if (!container_supports_video(active_fmt, vc)) {
                std::string fb = fallback_video_codec_for_container(active_fmt, cur_cfg.value("video_encoder", std::string("h264_nvenc")));
                res.reversions.push_back("-c:v " + vc + " unsupported in " + active_fmt + " -> reverted to " + fb);
                toks[i + 1] = fb;
                res.updates[kind == "save" ? "clip_video_codec" : "video_encoder"] = fb;
            } else {
                res.updates[kind == "save" ? "clip_video_codec" : "video_encoder"] = vc;
            }
        } else if (toks[i] == "-c:a" || toks[i] == "-acodec") {
            std::string ac = toks[i + 1];
            if (!container_supports_audio(active_fmt, ac)) {
                std::string fb = fallback_audio_codec_for_container(active_fmt, ac);
                res.reversions.push_back("-c:a " + ac + " unsupported in " + active_fmt + " -> reverted to " + fb);
                toks[i + 1] = fb;
                active_a_codec = fb;
                res.updates["audio_codec"] = fb;
            } else {
                active_a_codec = ac;
                res.updates["audio_codec"] = ac;
            }
        }
    }

    // Validate -ar, -ac, -b:v, -b:a
    auto valid_srs = allowed_audio_sample_rates(active_a_codec, active_fmt);
    auto valid_chs = allowed_audio_channels(active_a_codec, active_fmt);
    for (size_t i = 0; i + 1 < toks.size(); ++i) {
        if (toks[i] == "-ar") {
            try {
                int sr = std::stoi(toks[i + 1]);
                if (std::find(valid_srs.begin(), valid_srs.end(), sr) == valid_srs.end()) {
                    int fb = valid_srs.back();
                    res.reversions.push_back("-ar " + std::to_string(sr) + " invalid for " + active_a_codec + " -> reverted to " + std::to_string(fb));
                    toks[i + 1] = std::to_string(fb);
                    res.updates["audio_sample_rate"] = fb;
                } else {
                    res.updates["audio_sample_rate"] = sr;
                }
            } catch (...) {}
        } else if (toks[i] == "-ac") {
            try {
                int ch = std::stoi(toks[i + 1]);
                if (std::find(valid_chs.begin(), valid_chs.end(), ch) == valid_chs.end()) {
                    int fb = valid_chs.front();
                    res.reversions.push_back("-ac " + std::to_string(ch) + " invalid for " + active_a_codec + " -> reverted to " + std::to_string(fb));
                    toks[i + 1] = std::to_string(fb);
                    res.updates["audio_channels"] = fb;
                } else {
                    res.updates["audio_channels"] = ch;
                }
            } catch (...) {}
        } else if (toks[i] == "-b:v") {
            res.updates["video_bitrate"] = toks[i + 1];
        } else if (toks[i] == "-b:a") {
            res.updates["audio_bitrate"] = toks[i + 1];
        } else if (toks[i] == "-r") {
            try { res.updates["fps"] = std::stoi(toks[i + 1]); } catch (...) {}
        }
    }

    res.sanitized_cmd = join_cmdline(toks);
    return res;
}

// ---- Tool resolution & subprocess runner ----
struct ProcResult {
    int exit_code = -1;
    std::string stdout_str;
    std::string stderr_str;
};

inline ProcResult run_process_capture(const std::string& cmdline, uint32_t timeout_ms = 15000) {
    ProcResult r;
#ifdef _WIN32
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE out_rd = nullptr, out_wr = nullptr, err_rd = nullptr, err_wr = nullptr;
    if (!CreatePipe(&out_rd, &out_wr, &sa, 0) || !CreatePipe(&err_rd, &err_wr, &sa, 0)) {
        if (out_rd) CloseHandle(out_rd);
        if (out_wr) CloseHandle(out_wr);
        return r;
    }
    SetHandleInformation(out_rd, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(err_rd, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = out_wr;
    si.hStdError = err_wr;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    PROCESS_INFORMATION pi{};
    std::wstring wcmd = utf8_to_wide(cmdline);
    if (CreateProcessW(nullptr, wcmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(out_wr); out_wr = nullptr;
        CloseHandle(err_wr); err_wr = nullptr;
        std::thread t_out([&] {
            char buf[4096]; DWORD got = 0;
            while (ReadFile(out_rd, buf, sizeof(buf), &got, nullptr) && got > 0) r.stdout_str.append(buf, got);
        });
        std::thread t_err([&] {
            char buf[4096]; DWORD got = 0;
            while (ReadFile(err_rd, buf, sizeof(buf), &got, nullptr) && got > 0) r.stderr_str.append(buf, got);
        });
        DWORD wres = WaitForSingleObject(pi.hProcess, timeout_ms);
        if (wres == WAIT_TIMEOUT) {
            TerminateProcess(pi.hProcess, 1);
            r.exit_code = -2;
        } else {
            DWORD ec = 0;
            GetExitCodeProcess(pi.hProcess, &ec);
            r.exit_code = static_cast<int>(ec);
        }
        t_out.join();
        t_err.join();
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    if (out_wr) CloseHandle(out_wr);
    if (err_wr) CloseHandle(err_wr);
    CloseHandle(out_rd);
    CloseHandle(err_rd);
#endif
    return r;
}

struct ResolvedTools {
    std::string ffmpeg;
    std::string ffprobe;
    std::string where;
    std::string error;
    bool ok() const { return !ffmpeg.empty(); }
};

inline std::string find_in_path_exe(const std::string& exe_name) {
#ifdef _WIN32
    wchar_t buf[MAX_PATH * 4]{};
    DWORD n = SearchPathW(nullptr, utf8_to_wide(exe_name).c_str(), L".exe", static_cast<DWORD>(std::size(buf)), buf, nullptr);
    if (n > 0 && n < std::size(buf)) return wide_to_utf8(buf);
#endif
    return {};
}

inline std::pair<std::string, std::string> find_ffmpeg_in_dir(const std::filesystem::path& d) {
    std::error_code ec;
    for (const auto& sub : {d, d / "bin"}) {
        auto ff = sub / "ffmpeg.exe";
        auto fp = sub / "ffprobe.exe";
        if (std::filesystem::is_regular_file(ff, ec)) {
            return {ff.string(), std::filesystem::is_regular_file(fp, ec) ? fp.string() : std::string()};
        }
    }
    return {{}, {}};
}

inline ResolvedTools resolve_ffmpeg_tools(const std::string& source, const std::string& custom_dir = "") {
    ResolvedTools out;
#ifdef WIR_HAS_LIBAV
    (void)source; (void)custom_dir;
    init_libav_logging();
    out.ffmpeg = "embedded:libav*";
    out.ffprobe = "embedded:libav*";
    out.where = "embedded in-process libav* 9.1 (zero external exe)";
    return out;
#endif
    if (source == "custom") {
        if (custom_dir.empty()) { out.error = "no FFmpeg folder has been chosen"; return out; }
        auto [ff, fp] = find_ffmpeg_in_dir(custom_dir);
        out.ffmpeg = ff; out.ffprobe = fp; out.where = "folder " + custom_dir;
        if (ff.empty()) out.error = "ffmpeg.exe not found in " + custom_dir;
    } else if (source == "path") {
        out.ffmpeg = find_in_path_exe("ffmpeg");
        out.ffprobe = find_in_path_exe("ffprobe");
        out.where = "PATH";
        if (out.ffmpeg.empty()) out.error = "ffmpeg.exe was not found in PATH";
    } else {
        auto [ff, fp] = find_ffmpeg_in_dir(app_paths().essentials_dir);
        out.ffmpeg = ff; out.ffprobe = fp; out.where = "essentials folder";
        if (ff.empty()) {
            // Automatic fallback to PATH so out-of-the-box Windows VM runs seamlessly
            auto pff = find_in_path_exe("ffmpeg");
            if (!pff.empty()) {
                out.ffmpeg = pff;
                out.ffprobe = find_in_path_exe("ffprobe");
                out.where = "PATH (auto-detected)";
            } else {
                out.error = "ffmpeg.exe not found in essentials/ or PATH";
            }
        }
    }
    if (!out.ffmpeg.empty() && out.ffprobe.empty()) {
        out.ffprobe = find_in_path_exe("ffprobe");
    }
    return out;
}

inline std::string ffmpeg_version(const std::string& ffmpeg_path) {
#ifdef WIR_HAS_LIBAV
    (void)ffmpeg_path;
    return libav_version_string();
#endif
    if (ffmpeg_path.empty()) return {};
    auto r = run_process_capture("\"" + ffmpeg_path + "\" -version", 8000);
    if (r.exit_code != 0) return {};
    std::istringstream iss(r.stdout_str);
    std::string first;
    std::getline(iss, first);
    std::smatch m;
    static const std::regex ver_re(R"(version\s+(\S+))");
    if (std::regex_search(first, m, ver_re)) return m[1].str();
    return trim_copy(first);
}

inline bool ffmpeg_has_filter(const std::string& ffmpeg_path, const std::string& filter_name) {
    if (ffmpeg_path.empty()) return false;
    auto r = run_process_capture("\"" + ffmpeg_path + "\" -hide_banner -filters", 8000);
    return r.stdout_str.find(" " + filter_name + " ") != std::string::npos;
}

inline double probe_duration_seconds(const std::string& ffprobe_path, const std::filesystem::path& media_path) {
#ifdef WIR_HAS_LIBAV
    (void)ffprobe_path;
    return libav_probe_duration_seconds(media_path);
#endif
    if (ffprobe_path.empty()) return 0.0;
    auto r = run_process_capture(
        "\"" + ffprobe_path + "\" -v error -show_entries format=duration -of default=nw=1:nk=1 \"" + media_path.string() + "\"",
        8000);
    try { return std::max(0.0, std::stod(trim_copy(r.stdout_str))); } catch (...) { return 0.0; }
}

inline nlohmann::json test_codec_now(const std::string& ffmpeg_path, const std::string& kind, const nlohmann::json& cfg) {
#ifdef WIR_HAS_LIBAV
    (void)ffmpeg_path;
    if (kind == "video") {
        std::string enc = cfg.value("video_encoder", std::string("libx264"));
        auto r = libav_test_codecs_together(enc, "none", "matroska", 30, 48000, 2, cfg.value("rate_control", std::string("vbr")) == "lossless");
        return {{"ok", r.value("ok", false)}, {"summary", r.value("summary", r.value("error", std::string("failed")))},
                {"lines", nlohmann::json::array({r.value("summary", r.value("error", std::string("")))})}};
    } else if (kind == "audio") {
        std::string ac = cfg.value("audio_codec", std::string("aac"));
        std::string cont = (ac == "s302m") ? "mpegts" : "matroska";
        auto r = libav_test_codecs_together("libx264", ac, cont, 30, cfg.value("audio_sample_rate", 48000), cfg.value("audio_channels", 2), false);
        return {{"ok", r.value("ok", false)}, {"summary", r.value("summary", r.value("error", std::string("failed")))},
                {"lines", nlohmann::json::array({r.value("summary", r.value("error", std::string("")))})}};
    } else {
        std::string fmt = (kind == "ring") ? cfg.value("ring_format", std::string("mpegts")) : cfg.value("segment_format", std::string("mpegts"));
        auto r = libav_test_codecs_together("libx264", "aac", fmt, 30, 48000, 2, false);
        return {{"ok", r.value("ok", false)}, {"summary", r.value("summary", r.value("error", std::string("failed")))},
                {"lines", nlohmann::json::array({r.value("summary", r.value("error", std::string("")))})}};
    }
#endif
    if (ffmpeg_path.empty()) return {{"ok", false}, {"summary", "FFmpeg not found"}, {"lines", nlohmann::json::array()}};
    std::string cmd;
    if (kind == "video") {
        std::string enc = cfg.value("video_encoder", std::string("libx264"));
        cmd = "\"" + ffmpeg_path + "\" -hide_banner -loglevel error -y -f lavfi -i testsrc=duration=1:size=640x360:rate=30 -c:v " + enc + " -f null -";
    } else if (kind == "audio") {
        std::string ac = cfg.value("audio_codec", std::string("aac"));
        int sr = cfg.value("audio_sample_rate", 48000);
        int ch = cfg.value("audio_channels", 2);
        cmd = "\"" + ffmpeg_path + "\" -hide_banner -loglevel error -y -f lavfi -i sine=frequency=440:duration=1:sample_rate="
            + std::to_string(sr) + " -ac " + std::to_string(ch) + " -c:a " + ac + " -f null -";
    } else {
        std::string fmt = (kind == "ring") ? cfg.value("ring_format", std::string("mpegts"))
                                           : cfg.value("segment_format", std::string("mpegts"));
        cmd = "\"" + ffmpeg_path + "\" -hide_banner -loglevel error -y -f lavfi -i testsrc=duration=1:size=320x180:rate=30 "
              "-f lavfi -i sine=frequency=440:duration=1:sample_rate=48000 -c:v libx264 -preset ultrafast -c:a aac -f " + fmt + " -";
    }
    auto r = run_process_capture(cmd, 15000);
    bool ok = (r.exit_code == 0);
    return {
        {"ok", ok},
        {"summary", ok ? (kind + " codec test passed") : (kind + " codec test failed (exit " + std::to_string(r.exit_code) + ")")},
        {"lines", ok ? nlohmann::json::array({"1.0 s synthetic encode verified cleanly"}) : nlohmann::json::array({trim_copy(r.stderr_str).substr(0, 260)})},
        {"command", cmd}
    };
}

} // namespace wir
