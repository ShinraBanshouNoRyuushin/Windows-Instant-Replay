#pragma once
/**
 * Settings schema, validation, coercion, profiles, and wir_config.json v4 persistence.
 * 100% 1:1 parity with all 140 settings from legacy settings.
 */

#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "json.hpp"
#include "log.hpp"
#include "paths.hpp"
#include "settings_data.hpp"

namespace wir {

inline const nlohmann::json& schema_bundle() {
    static const nlohmann::json b = nlohmann::json::parse(EMBEDDED_SCHEMA_JSON);
    return b;
}

inline nlohmann::json default_settings() {
    nlohmann::json out = nlohmann::json::object();
    for (const auto& s : schema_bundle()["settings"]) {
        out[s["key"].get<std::string>()] = s["default"];
    }
    return out;
}

inline std::set<std::string> restart_keys_set() {
    std::set<std::string> out;
    for (const auto& k : schema_bundle()["restart_keys"]) {
        out.insert(k.get<std::string>());
    }
    return out;
}

inline std::vector<std::string> restart_needed(const nlohmann::json& old_cfg, const nlohmann::json& new_cfg) {
    auto rkeys = restart_keys_set();
    std::vector<std::string> changed;
    for (const auto& k : rkeys) {
        if (old_cfg.contains(k) && new_cfg.contains(k) && old_cfg[k] != new_cfg[k]) {
            changed.push_back(k);
        }
    }
    return changed;
}

inline std::vector<std::string> parse_process_list(const std::string& text) {
    std::vector<std::string> out;
    std::set<std::string> seen;
    std::string cur;
    for (char c : text) {
        if (c == ',' || c == ';' || c == '\n' || c == '\r') {
            auto s = cur;
            s.erase(0, s.find_first_not_of(" \t"));
            if (!s.empty()) s.erase(s.find_last_not_of(" \t") + 1);
            std::transform(s.begin(), s.end(), s.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            if (!s.empty() && seen.insert(s).second) out.push_back(s);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) {
        auto s = cur;
        s.erase(0, s.find_first_not_of(" \t"));
        if (!s.empty()) s.erase(s.find_last_not_of(" \t") + 1);
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (!s.empty() && seen.insert(s).second) out.push_back(s);
    }
    return out;
}

inline std::vector<int> parse_cpu_list(const std::string& text, int max_cores = 0) {
    std::vector<int> out;
    std::set<int> seen;
    std::string trimmed = text;
    trimmed.erase(0, trimmed.find_first_not_of(" \t\r\n"));
    if (trimmed.empty()) return out;
    trimmed.erase(trimmed.find_last_not_of(" \t\r\n") + 1);
    std::stringstream ss(trimmed);
    std::string tok;
    while (std::getline(ss, tok, ',')) {
        tok.erase(0, tok.find_first_not_of(" \t"));
        if (tok.empty()) continue;
        tok.erase(tok.find_last_not_of(" \t") + 1);
        auto dash = tok.find('-');
        if (dash != std::string::npos) {
            int a = std::stoi(tok.substr(0, dash));
            int b = std::stoi(tok.substr(dash + 1));
            if (a > b) std::swap(a, b);
            for (int c = a; c <= b; ++c) {
                if (c >= 0 && (max_cores <= 0 || c < max_cores) && seen.insert(c).second) out.push_back(c);
            }
        } else {
            int c = std::stoi(tok);
            if (c >= 0 && (max_cores <= 0 || c < max_cores) && seen.insert(c).second) out.push_back(c);
        }
    }
    return out;
}

inline double parse_bitrate_bps(const std::string& text) {
    std::string s = text;
    s.erase(0, s.find_first_not_of(" \t"));
    if (s.empty()) return 12'000'000.0;
    s.erase(s.find_last_not_of(" \t") + 1);
    double mult = 1.0;
    char last = static_cast<char>(std::tolower(static_cast<unsigned char>(s.back())));
    if (last == 'k') { mult = 1'000.0; s.pop_back(); }
    else if (last == 'm') { mult = 1'000'000.0; s.pop_back(); }
    else if (last == 'g') { mult = 1'000'000'000.0; s.pop_back(); }
    try {
        return std::max(1000.0, std::stod(s) * mult);
    } catch (...) {
        return 12'000'000.0;
    }
}

inline nlohmann::json parse_profiles(const nlohmann::json& cfg) {
    if (!cfg.contains("process_profiles")) return nlohmann::json::array();
    try {
        if (cfg["process_profiles"].is_string()) {
            auto s = cfg["process_profiles"].get<std::string>();
            if (s.empty()) return nlohmann::json::array();
            auto arr = nlohmann::json::parse(s);
            return arr.is_array() ? arr : nlohmann::json::array();
        }
        if (cfg["process_profiles"].is_array()) return cfg["process_profiles"];
    } catch (...) {}
    return nlohmann::json::array();
}

inline uint64_t ring_capacity_bytes(const nlohmann::json& cfg) {
    int manual_mb = cfg.value("ring_size_mb", 0);
    if (manual_mb > 0) return static_cast<uint64_t>(manual_mb) * 1024ULL * 1024ULL;
    double buf_s = cfg.value("buffer_seconds", 300.0);
    double kf_s = cfg.value("keyframe_seconds", 2.0);
    double vb = parse_bitrate_bps(cfg.value("video_bitrate", std::string("12M")));
    double ab = parse_bitrate_bps(cfg.value("audio_bitrate", std::string("160k")));
    double total_bytes = ((vb + ab) / 8.0) * (buf_s + kf_s + 4.0) * 1.5;
    uint64_t cap = static_cast<uint64_t>(std::max(16.0 * 1024.0 * 1024.0, total_bytes));
    int ram_lim = cfg.value("ram_limit_mb", 0);
    if (cfg.value("ring_storage", std::string("disk")) == "memory" && ram_lim > 0) {
        cap = std::min<uint64_t>(cap, static_cast<uint64_t>(ram_lim) * 1048576ULL);
    }
    return cap;
}

inline std::vector<std::string> validate_all(const nlohmann::json& cfg) {
    std::vector<std::string> problems;
    static const std::regex hex_re(R"(^#[0-9a-fA-F]{6}$)");
    for (const auto& s : schema_bundle()["settings"]) {
        std::string key = s["key"].get<std::string>();
        if (!cfg.contains(key)) continue;
        const auto& val = cfg[key];
        if (!s["choices"].is_null() && val.is_string()) {
            bool ok = false;
            std::string vs = val.get<std::string>();
            for (const auto& c : s["choices"]) {
                if (c.is_string() && c.get<std::string>() == vs) { ok = true; break; }
            }
            if (!ok) problems.push_back(key + ": invalid choice '" + vs + "'");
        }
        if (!s["pattern"].is_null() && val.is_string()) {
            std::string vs = val.get<std::string>();
            if (!vs.empty() && !std::regex_match(vs, hex_re)) {
                problems.push_back(key + ": must be #RRGGBB hex color");
            }
        }
        if ((val.is_number_integer() || val.is_number_float())) {
            double dv = val.get<double>();
            if (!s["min"].is_null() && dv < s["min"].get<double>()) {
                problems.push_back(key + ": below minimum " + std::to_string(s["min"].get<double>()));
            }
            if (!s["max"].is_null() && dv > s["max"].get<double>()) {
                problems.push_back(key + ": above maximum " + std::to_string(s["max"].get<double>()));
            }
        }
    }
    return problems;
}

struct LoadedConfig {
    nlohmann::json cfg;
    std::vector<std::string> notes;
    bool existed = false;
};

inline LoadedConfig load_config(const std::filesystem::path& path) {
    log_hub().log("TRACE", "io", "load_config() reading: " + path.string());
    LoadedConfig res;
    res.cfg = default_settings();
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return res;
    res.existed = true;
    try {
        std::ifstream f(path);
        nlohmann::json raw = nlohmann::json::parse(f);
        nlohmann::json src = raw.contains("settings") && raw["settings"].is_object() ? raw["settings"] : raw;
        for (auto it = src.begin(); it != src.end(); ++it) {
            if (res.cfg.contains(it.key())) {
                res.cfg[it.key()] = it.value();
            }
        }
    } catch (const std::exception& e) {
        res.notes.push_back(std::string("config parse error, using defaults: ") + e.what());
    }
    return res;
}

inline bool save_config(const nlohmann::json& cfg, const std::filesystem::path& path) {
    log_hub().log("TRACE", "io", "save_config() writing: " + path.string());
    std::time_t now = std::time(nullptr);
    std::tm lt{};
#ifdef _WIN32
    localtime_s(&lt, &now);
#else
    localtime_r(&now, &lt);
#endif
    char tbuf[32]{};
    std::strftime(tbuf, sizeof(tbuf), "%Y-%m-%d %H:%M:%S", &lt);

    nlohmann::json clean = default_settings();
    for (auto it = clean.begin(); it != clean.end(); ++it) {
        if (cfg.contains(it.key())) clean[it.key()] = cfg[it.key()];
    }
    nlohmann::json envelope = {
        {"version", CONFIG_VERSION},
        {"saved", std::string(tbuf)},
        {"settings", clean}
    };
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    auto tmp = path;
    tmp += ".tmp";
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f.is_open()) return false;
    f << envelope.dump(2) << "\n";
    f.close();
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(path, ec);
        std::filesystem::rename(tmp, path, ec);
    }
    return !ec;
}

inline std::string human_size(uint64_t bytes) {
    const char* units[] = {"B", "KB", "MB", "GB", "TB"};
    double v = static_cast<double>(bytes);
    int u = 0;
    while (v >= 1024.0 && u < 4) { v /= 1024.0; ++u; }
    char buf[48]{};
    if (u == 0) std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    else std::snprintf(buf, sizeof(buf), "%.1f %s", v, units[u]);
    return buf;
}

} // namespace wir
