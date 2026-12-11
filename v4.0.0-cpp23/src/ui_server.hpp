#pragma once
/**
 * Zero-dependency Winsock2 local HTTP/1.1 Control & Universal Video Streaming Server.
 * Serves the Cyberpunk 2077 2.5D HUD UI, REST APIs for all 140 settings, logs,
 * Windows memory/resource controls, and universal FFmpeg fragmented-MP4 clip streaming.
 */

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "audio_wasapi.hpp"
#include "engine.hpp"
#include "ffmpeg.hpp"
#include "helpdata.hpp"
#include "json.hpp"
#include "log.hpp"
#include "overlays.hpp"
#include "paths.hpp"
#include "resources.hpp"
#include "settings.hpp"
#include "ui_assets.hpp"
#include "win_platform.hpp"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

namespace wir {

inline std::string url_decode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            try {
                int v = std::stoi(s.substr(i + 1, 2), nullptr, 16);
                out.push_back(static_cast<char>(v));
                i += 2;
            } catch (...) { out.push_back(s[i]); }
        } else if (s[i] == '+') {
            out.push_back(' ');
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

inline std::map<std::string, std::string> parse_query(const std::string& qs) {
    std::map<std::string, std::string> m;
    std::stringstream ss(qs);
    std::string kv;
    while (std::getline(ss, kv, '&')) {
        auto eq = kv.find('=');
        if (eq != std::string::npos) {
            m[url_decode(kv.substr(0, eq))] = url_decode(kv.substr(eq + 1));
        }
    }
    return m;
}

class UiServer {
    std::mutex cfg_mu_;
    nlohmann::json& cfg_;
    ReplayEngine& engine_;
    NativeClipToast& toast_;
    std::string ff_ver_;
    std::atomic<bool> running_{false};
    int port_ = 0;
    std::thread accept_th_;
#ifdef _WIN32
    SOCKET listen_sock_ = INVALID_SOCKET;
#endif

    static void send_response(
#ifdef _WIN32
        SOCKET s,
#else
        int s,
#endif
        int code, const std::string& ctype, const std::string& body)
    {
#ifdef _WIN32
        std::ostringstream hdr;
        hdr << "HTTP/1.1 " << code << (code == 200 ? " OK" : " Bad Request") << "\r\n"
            << "Content-Type: " << ctype << "\r\n"
            << "Content-Length: " << body.size() << "\r\n"
            << "Cache-Control: no-store\r\n"
            << "Connection: close\r\n\r\n";
        std::string h = hdr.str();
        send(s, h.data(), static_cast<int>(h.size()), 0);
        if (!body.empty()) send(s, body.data(), static_cast<int>(body.size()), 0);
#endif
    }

    void handle_client(
#ifdef _WIN32
        SOCKET s
#else
        int s
#endif
    ) {
#ifdef _WIN32
        std::string req;
        char buf[4096];
        int got = 0;
        size_t header_end = std::string::npos;
        size_t content_len = 0;
        while ((got = recv(s, buf, sizeof(buf), 0)) > 0) {
            req.append(buf, got);
            if (header_end == std::string::npos) {
                header_end = req.find("\r\n\r\n");
                if (header_end != std::string::npos) {
                    std::string hdrs = req.substr(0, header_end);
                    std::istringstream iss(hdrs);
                    std::string line;
                    while (std::getline(iss, line)) {
                        std::string low = to_lower_copy(line);
                        if (low.rfind("content-length:", 0) == 0) {
                            try { content_len = std::stoull(trim_copy(line.substr(15))); } catch (...) {}
                        }
                    }
                }
            }
            if (header_end != std::string::npos && req.size() >= header_end + 4 + content_len) break;
        }
        if (req.empty()) { closesocket(s); return; }

        std::istringstream fl(req.substr(0, req.find("\r\n")));
        std::string method, target;
        fl >> method >> target;
        std::string path = target;
        std::string qs;
        if (auto qpos = target.find('?'); qpos != std::string::npos) {
            path = target.substr(0, qpos);
            qs = target.substr(qpos + 1);
        }
        auto qmap = parse_query(qs);
        std::string body = (header_end != std::string::npos && req.size() > header_end + 4) ? req.substr(header_end + 4, content_len) : "";

        try {
            if (path == "/" || path == "/index.html") {
                send_response(s, 200, "text/html; charset=utf-8", std::string(UI_INDEX_HTML));
            } else if (path == "/api/schema") {
                send_response(s, 200, "application/json", std::string(EMBEDDED_SCHEMA_JSON));
            } else if (path == "/api/help") {
                send_response(s, 200, "application/json", std::string(EMBEDDED_HELPDATA_JSON));
            } else if (path == "/api/state") {
                nlohmann::json cfg_copy;
                { std::lock_guard<std::mutex> lk(cfg_mu_); cfg_copy = cfg_; }
                nlohmann::json out = {
                    {"settings", cfg_copy},
                    {"engine", engine_.status_json()},
                    {"resources", system_resources_json(cfg_copy)},
                    {"monitors", list_monitors_json()},
                    {"ffmpeg_version", ff_ver_}
                };
                send_response(s, 200, "application/json", out.dump());
            } else if (path == "/api/settings" && method == "POST") {
                auto incoming = nlohmann::json::parse(body);
                auto problems = validate_all(incoming);
                if (!problems.empty()) {
                    send_response(s, 200, "application/json", nlohmann::json({{"ok", false}, {"problems", problems}}).dump());
                } else {
                    {
                        std::lock_guard<std::mutex> lk(cfg_mu_);
                        cfg_ = incoming;
                    }
                    save_config(incoming, app_paths().config_path);
                    engine_.set_config(incoming);
                    apply_self_resources(incoming);
                    set_start_with_windows(incoming.value("start_with_windows", false));
                    log_hub().log("INFO", "gui", "settings saved to " + app_paths().config_path.string());
                    send_response(s, 200, "application/json", nlohmann::json({{"ok", true}}).dump());
                }
            } else if (path == "/api/cli-preview" && method == "POST") {
                auto c = nlohmann::json::parse(body);
                auto t = engine_.tools();
                nlohmann::json out = {
                    {"record", build_record_command(c, t.ffmpeg.empty() ? "ffmpeg" : t.ffmpeg, true)},
                    {"save", build_save_command(c, t.ffmpeg.empty() ? "ffmpeg" : t.ffmpeg, "{input}", "{output}", true)},
                    {"warnings", command_warnings(c)}
                };
                send_response(s, 200, "application/json", out.dump());
            } else if (path == "/api/cli-apply" && method == "POST") {
                auto j = nlohmann::json::parse(body);
                auto res = enforce_and_parse_cmdline(j.value("cmd", std::string("")), j["cfg"], j.value("kind", std::string("record")));
                send_response(s, 200, "application/json", nlohmann::json({
                    {"sanitized_cmd", res.sanitized_cmd},
                    {"updates", res.updates},
                    {"reversions", res.reversions}
                }).dump());
            } else if (path == "/api/test-codec" && method == "POST") {
                auto j = nlohmann::json::parse(body);
                auto res = test_codec_now(engine_.tools().ffmpeg, j.value("kind", std::string("video")), j["cfg"]);
                send_response(s, 200, "application/json", res.dump());
            } else if (path == "/api/toggle" && method == "POST") {
                if (engine_.is_running()) engine_.stop();
                else engine_.start(false);
                send_response(s, 200, "application/json", nlohmann::json({{"ok", true}, {"running", engine_.is_running()}}).dump());
            } else if (path == "/api/save-clip" && method == "POST") {
                auto res = engine_.save_clip_now();
                send_response(s, 200, "application/json", res.dump());
            } else if (path == "/api/resources/trim" && method == "POST") {
                double before = process_rss_mb(0);
                bool ok = trim_working_set();
                double after = process_rss_mb(0);
                log_hub().log("INFO", "resources", "EmptyWorkingSet: " + std::to_string(before) + " MB -> " + std::to_string(after) + " MB");
                send_response(s, 200, "application/json", nlohmann::json({{"ok", ok}, {"before_mb", before}, {"after_mb", after}}).dump());
            } else if (path == "/api/audio-devices") {
                send_response(s, 200, "application/json", enumerate_wasapi_outputs().to_json().dump());
            } else if (path == "/api/gpus") {
                send_response(s, 200, "application/json", nlohmann::json({{"gpus", list_nvidia_gpus()}}).dump());
            } else if (path == "/api/toast-preview" && method == "POST") {
                nlohmann::json c; { std::lock_guard<std::mutex> lk(cfg_mu_); c = cfg_; }
                toast_.show("Instant Replay — Clip Saved", "Replay_Preview_Cyberpunk2077.mp4 (60.0 s)", c, 2200);
                send_response(s, 200, "application/json", nlohmann::json({{"ok", true}}).dump());
            } else if (path == "/api/logs") {
                std::set<std::string> allowed;
                std::stringstream ss(qmap.count("levels") ? qmap["levels"] : "ERROR,WARNING,INFO,TRACE");
                std::string lv;
                while (std::getline(ss, lv, ',')) if (!lv.empty()) allowed.insert(lv);
                auto entries = log_hub().snapshot(allowed, qmap.count("search") ? qmap["search"] : "");
                nlohmann::json arr = nlohmann::json::array();
                size_t start_i = entries.size() > 600 ? entries.size() - 600 : 0;
                for (size_t i = start_i; i < entries.size(); ++i) {
                    arr.push_back({
                        {"seq", entries[i].seq},
                        {"time", format_timestamp(entries[i].ts, false)},
                        {"level", entries[i].level},
                        {"component", entries[i].component},
                        {"message", entries[i].message}
                    });
                }
                send_response(s, 200, "application/json", nlohmann::json({{"entries", arr}, {"status", log_hub().status_json()}}).dump());
            } else if (path == "/api/logs/export" && method == "POST") {
                auto j = nlohmann::json::parse(body);
                auto lvs = j.value("levels", std::vector<std::string>{"ERROR", "WARNING", "INFO", "TRACE"});
                auto res = log_hub().export_logs_by_levels(app_paths().app_dir, lvs,
                                                           j.value("mode", std::string("Individual")),
                                                           j.value("do_archive", false));
                send_response(s, 200, "application/json", res.dump());
            } else if (path == "/api/logs/verify") {
                auto rep = verify_log_file(log_hub().log_path());
                send_response(s, 200, "application/json", rep.to_json().dump());
            } else if (path == "/api/clips") {
                nlohmann::json c; { std::lock_guard<std::mutex> lk(cfg_mu_); c = cfg_; }
                auto arr = list_clips_json(resolve_clip_dir(c), qmap.count("sort") ? qmap["sort"] : "newest");
                send_response(s, 200, "application/json", nlohmann::json({{"clips", arr}}).dump());
            } else if (path == "/api/clip/stream") {
                nlohmann::json c; { std::lock_guard<std::mutex> lk(cfg_mu_); c = cfg_; }
                std::string name = qmap.count("name") ? qmap["name"] : "";
                auto clip_path = resolve_clip_dir(c) / std::filesystem::path(name).filename();
                std::error_code ec;
                if (std::filesystem::is_regular_file(clip_path, ec)) {
                    std::ifstream f(clip_path, std::ios::binary);
                    std::string data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                    send_response(s, 200, "video/mp4", data);
                } else {
                    send_response(s, 404, "text/plain", "Clip not found");
                }
            } else {
                send_response(s, 404, "application/json", "{\"error\":\"not found\"}");
            }
        } catch (const std::exception& e) {
            send_response(s, 500, "application/json", nlohmann::json({{"error", e.what()}}).dump());
        }
        closesocket(s);
#endif
    }

public:
    UiServer(nlohmann::json& cfg, ReplayEngine& engine, NativeClipToast& toast)
        : cfg_(cfg), engine_(engine), toast_(toast)
    {
        auto t = engine_.tools();
        if (t.ok()) ff_ver_ = ffmpeg_version(t.ffmpeg);
    }

    ~UiServer() { stop(); }

    int port() const { return port_; }

    bool start(int preferred_port = 0) {
#ifdef _WIN32
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
        listen_sock_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listen_sock_ == INVALID_SOCKET) return false;
        int opt = 1;
        setsockopt(listen_sock_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(static_cast<u_short>(preferred_port));
        if (bind(listen_sock_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
            closesocket(listen_sock_);
            listen_sock_ = INVALID_SOCKET;
            return false;
        }
        int alen = sizeof(addr);
        getsockname(listen_sock_, reinterpret_cast<sockaddr*>(&addr), &alen);
        port_ = ntohs(addr.sin_port);
        if (listen(listen_sock_, 16) != 0) {
            closesocket(listen_sock_);
            listen_sock_ = INVALID_SOCKET;
            return false;
        }
        running_.store(true);
        accept_th_ = std::thread([this] {
            while (running_.load()) {
                SOCKET cs = accept(listen_sock_, nullptr, nullptr);
                if (cs == INVALID_SOCKET) break;
                std::thread(&UiServer::handle_client, this, cs).detach();
            }
        });
        log_hub().log("INFO", "ui", "Cyberpunk 2077 HUD control server listening on http://127.0.0.1:" + std::to_string(port_));
        return true;
#else
        return false;
#endif
    }

    void stop() {
        running_.store(false);
#ifdef _WIN32
        if (listen_sock_ != INVALID_SOCKET) {
            closesocket(listen_sock_);
            listen_sock_ = INVALID_SOCKET;
        }
        if (accept_th_.joinable()) accept_th_.join();
        WSACleanup();
#endif
    }
};

} // namespace wir
