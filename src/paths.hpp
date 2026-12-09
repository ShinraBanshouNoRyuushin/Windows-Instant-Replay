#pragma once
/**
 * Shared locations for Windows Instant Replay (C++23 Edition).
 * Everything lives next to WindowsInstantReplay.exe (or $PYIR_HOME for isolated testing).
 */

#include <cstdlib>
#include <filesystem>
#include <string>

#ifdef _WIN32
#include <windows.h>
#endif

namespace wir {

inline constexpr const char* APP_NAME = "Instant Replay";
inline constexpr const char* APP_VERSION = "4.0.0-cpp23";
inline constexpr int CONFIG_VERSION = 4;
inline constexpr int SEGMENT_SECONDS = 5;

struct Paths {
    std::filesystem::path app_dir;
    std::filesystem::path essentials_dir;
    std::filesystem::path config_path;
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
        const char* env_home = std::getenv("PYIR_HOME");
        if (env_home && *env_home) {
            p.app_dir = std::filesystem::path(env_home);
        } else {
            p.app_dir = detect_exe_dir();
        }
        std::error_code ec;
        std::filesystem::create_directories(p.app_dir, ec);
        p.essentials_dir    = p.app_dir / "essentials";
        p.config_path       = p.app_dir / "pyir_config.json";
        p.log_path          = p.app_dir / "pyir.log";
        p.thumb_dir         = p.app_dir / "thumbnails";
        p.ffmpeg_log_dir    = p.app_dir / "ffmpeg_logs";
        p.clip_meta_path    = p.app_dir / "clips_meta.json";
        p.ffmpeg_cache_path = p.app_dir / "pyir_ffmpeg_cache.json";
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
