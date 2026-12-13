#pragma once
/**
 * Shared locations for Windows Instant Replay (C++23 Edition).
 * Everything lives next to WindowsInstantReplay.exe (or $WIR_HOME for isolated testing).
 * Logs are stored in a discrete logs/ directory with a fresh per-startup timestamped file:
 *   logs/wcpp23_log_DD-MM-YYYY_HH-MM-SS-MS.log  (24-hour format)
 */

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <string>

#ifdef _WIN32
#include <windows.h>
#endif

namespace wir {

inline constexpr const char* APP_NAME = "Instant Replay";
inline constexpr const char* APP_VERSION = "9.1.0-cpp23";
inline constexpr int CONFIG_VERSION = 4;
inline constexpr int SEGMENT_SECONDS = 5;

inline std::string make_startup_log_filename() {
    using namespace std::chrono;
    auto now = system_clock::now();
    auto ms_total = duration_cast<milliseconds>(now.time_since_epoch()).count();
    int ms = static_cast<int>(ms_total % 1000);
    if (ms < 0) ms += 1000;
    std::time_t secs = system_clock::to_time_t(now);
    std::tm lt{};
#ifdef _WIN32
    localtime_s(&lt, &secs);
#else
    localtime_r(&secs, &lt);
#endif
    char buf[96]{};
    std::snprintf(buf, sizeof(buf), "wcpp23_log_%02d-%02d-%04d_%02d-%02d-%02d-%03d.log",
                  lt.tm_mday, lt.tm_mon + 1, lt.tm_year + 1900,
                  lt.tm_hour, lt.tm_min, lt.tm_sec, ms);
    return std::string(buf);
}

struct Paths {
    std::filesystem::path app_dir;
    std::filesystem::path essentials_dir;
    std::filesystem::path config_path;
    std::filesystem::path log_dir;
    std::filesystem::path log_path;
    std::filesystem::path thumb_dir;
    std::filesystem::path ffmpeg_log_dir;
    std::filesystem::path clip_meta_path;
    std::filesystem::path ffmpeg_cache_path;

    static std::filesystem::path detect_exe_dir() {
#ifdef _WIN32
        wchar_t buf[MAX_PATH * 4]{};
        DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
        if (n > 0 && n < std::size(buf)) {
            return std::filesystem::path(buf).parent_path();
        }
#endif
        return std::filesystem::current_path();
    }

    static Paths resolve() {
        Paths p;
        const char* env_home = std::getenv("WIR_HOME");
        if (env_home && *env_home) {
            p.app_dir = std::filesystem::path(env_home);
        } else {
            p.app_dir = detect_exe_dir();
        }
        std::error_code ec;
        std::filesystem::create_directories(p.app_dir, ec);
        p.essentials_dir    = p.app_dir / "essentials";
        p.config_path       = p.app_dir / "wir_config.json";
        p.log_dir           = p.app_dir / "logs";
        std::filesystem::create_directories(p.log_dir, ec);
        p.log_path          = p.log_dir / make_startup_log_filename();
        p.thumb_dir         = p.app_dir / "thumbnails";
        p.ffmpeg_log_dir    = p.app_dir / "ffmpeg_logs";
        p.clip_meta_path    = p.app_dir / "clips_meta.json";
        p.ffmpeg_cache_path = p.app_dir / "wir_ffmpeg_cache.json";
        return p;
    }
};

inline Paths& app_paths() {
    static Paths instance = Paths::resolve();
    return instance;
}

inline void reset_app_paths() {
    app_paths() = Paths::resolve();
}

} // namespace wir
