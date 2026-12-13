#pragma once
/**
 * Central logging for Windows Instant Replay (C++23 Edition).
 * 1:1 port of pyir_log.py:
 *  - Levels: TRACE (5) < INFO (20) < WARNING (30) < ERROR (40)
 *  - Dedicated writer thread, size rotation (pyir.log -> pyir.1.log ...), rotate_on_start
 *  - Periodic integrity checkpoints: "#CHECKPOINT lines=<n> crc32=<hex>" + verify_file()
 *  - Per-level ring buffers (20,000 entries each) so high-volume TRACE never evicts INFO/WARNING/ERROR
 *  - 1:1 parity between GUI console log view and disk log file (including multi-line details)
 *  - export_logs_by_levels() supporting Individual Folder, Individual .zip, and Accumulated .zip
 *    named "Logs for %Day%-%Date%-%Time%[.zip]"
 */

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <mutex>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "json.hpp"

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace wir {

inline constexpr int LVL_TRACE   = 5;
inline constexpr int LVL_INFO    = 20;
inline constexpr int LVL_WARNING = 30;
inline constexpr int LVL_ERROR   = 40;
inline constexpr size_t LOG_RING_SIZE = 20000;

inline int level_from_name(const std::string& name) {
    if (name == "TRACE") return LVL_TRACE;
    if (name == "WARNING" || name == "WARN") return LVL_WARNING;
    if (name == "ERROR") return LVL_ERROR;
    return LVL_INFO;
}

inline std::string level_to_name(int lv) {
    if (lv <= LVL_TRACE) return "TRACE";
    if (lv >= LVL_ERROR) return "ERROR";
    if (lv >= LVL_WARNING) return "WARNING";
    return "INFO";
}

// IEEE 802.3 CRC32 (matches Python zlib.crc32)
inline uint32_t crc32_update(uint32_t crc, const uint8_t* data, size_t len) {
    static uint32_t table[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            table[i] = c;
        }
        init = true;
    }
    uint32_t c = crc ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        c = table[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

inline uint32_t crc32_bytes(const std::string& s) {
    return crc32_update(0, reinterpret_cast<const uint8_t*>(s.data()), s.size());
}

// Minimal self-contained ZIP writer (STORE method, 100% standard PKZIP CRC32 compatible)
class MiniZipWriter {
    struct Entry {
        std::string name;
        uint32_t crc;
        uint32_t size;
        uint32_t offset;
        uint16_t dos_time;
        uint16_t dos_date;
    };
    std::ofstream out_;
    std::vector<Entry> entries_;

    static void write_u16(std::ofstream& f, uint16_t v) {
        char b[2] = { static_cast<char>(v & 0xFF), static_cast<char>((v >> 8) & 0xFF) };
        f.write(b, 2);
    }
    static void write_u32(std::ofstream& f, uint32_t v) {
        char b[4] = {
            static_cast<char>(v & 0xFF),
            static_cast<char>((v >> 8) & 0xFF),
            static_cast<char>((v >> 16) & 0xFF),
            static_cast<char>((v >> 24) & 0xFF)
        };
        f.write(b, 4);
    }
public:
    explicit MiniZipWriter(const std::filesystem::path& p) : out_(p, std::ios::binary | std::ios::trunc) {}
    bool is_open() const { return out_.is_open(); }

    void add_entry(const std::string& name, const std::string& content) {
        if (!out_.is_open()) return;
        std::time_t now = std::time(nullptr);
        std::tm lt{};
#ifdef _WIN32
        localtime_s(&lt, &now);
#else
        localtime_r(&now, &lt);
#endif
        uint16_t dtime = static_cast<uint16_t>(((lt.tm_hour & 0x1F) << 11) | ((lt.tm_min & 0x3F) << 5) | ((lt.tm_sec / 2) & 0x1F));
        uint16_t ddate = static_cast<uint16_t>(((((lt.tm_year + 1900 - 1980) & 0x7F)) << 9) | (((lt.tm_mon + 1) & 0x0F) << 5) | (lt.tm_mday & 0x1F));

        uint32_t offset = static_cast<uint32_t>(out_.tellp());
        uint32_t crc = crc32_bytes(content);
        uint32_t sz = static_cast<uint32_t>(content.size());

        write_u32(out_, 0x04034b50u); // Local file header signature
        write_u16(out_, 20);          // Version needed
        write_u16(out_, 0x0800);      // UTF-8 flag
        write_u16(out_, 0);           // Method: STORE
        write_u16(out_, dtime);
        write_u16(out_, ddate);
        write_u32(out_, crc);
        write_u32(out_, sz);
        write_u32(out_, sz);
        write_u16(out_, static_cast<uint16_t>(name.size()));
        write_u16(out_, 0);
        out_.write(name.data(), static_cast<std::streamsize>(name.size()));
        if (!content.empty()) {
            out_.write(content.data(), static_cast<std::streamsize>(content.size()));
        }
        entries_.push_back({name, crc, sz, offset, dtime, ddate});
    }

    void close() {
        if (!out_.is_open()) return;
        uint32_t cd_offset = static_cast<uint32_t>(out_.tellp());
        for (const auto& e : entries_) {
            write_u32(out_, 0x02014b50u); // Central directory signature
            write_u16(out_, 20);
            write_u16(out_, 20);
            write_u16(out_, 0x0800);
            write_u16(out_, 0);
            write_u16(out_, e.dos_time);
            write_u16(out_, e.dos_date);
            write_u32(out_, e.crc);
            write_u32(out_, e.size);
            write_u32(out_, e.size);
            write_u16(out_, static_cast<uint16_t>(e.name.size()));
            write_u16(out_, 0);
            write_u16(out_, 0);
            write_u16(out_, 0);
            write_u16(out_, 0);
            write_u32(out_, 0);
            write_u32(out_, e.offset);
            out_.write(e.name.data(), static_cast<std::streamsize>(e.name.size()));
        }
        uint32_t cd_size = static_cast<uint32_t>(out_.tellp()) - cd_offset;
        write_u32(out_, 0x06054b50u); // End of central directory
        write_u16(out_, 0);
        write_u16(out_, 0);
        write_u16(out_, static_cast<uint16_t>(entries_.size()));
        write_u16(out_, static_cast<uint16_t>(entries_.size()));
        write_u32(out_, cd_size);
        write_u32(out_, cd_offset);
        write_u16(out_, 0);
        out_.flush();
        out_.close();
    }
};

struct LogOptions {
    double max_mb = 10.0;
    int backups = 3;
    bool compress = false;
    bool rotate_on_start = true;
    bool integrity = true;
    double fsync_s = 5.0;
    double checkpoint_s = 60.0;

    uint64_t max_bytes() const {
        return max_mb > 0.0 ? static_cast<uint64_t>(max_mb * 1024.0 * 1024.0) : 0ULL;
    }
};

struct LogEntry {
    uint64_t seq = 0;
    double ts = 0.0;
    std::string level;
    std::string component;
    std::string thread_name;
    std::string message;
};

struct VerifyReport {
    std::string path;
    bool ok = true;
    uint64_t lines = 0;
    uint64_t checkpoints = 0;
    uint64_t checkpoint_failures = 0;
    uint64_t nul_bytes = 0;
    uint64_t bad_utf8 = 0;
    bool partial_last_line = false;
    uint64_t size = 0;
    std::vector<std::string> problems;

    nlohmann::json to_json() const {
        return {
            {"path", path}, {"ok", ok}, {"lines", lines}, {"checkpoints", checkpoints},
            {"checkpoint_failures", checkpoint_failures}, {"nul_bytes", nul_bytes},
            {"bad_utf8", bad_utf8}, {"partial_last_line", partial_last_line},
            {"size", size}, {"problems", problems}
        };
    }
};

inline VerifyReport verify_log_file(const std::filesystem::path& path) {
    VerifyReport rep;
    rep.path = path.string();
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        rep.ok = false;
        rep.problems.push_back("log file does not exist");
        return rep;
    }
    rep.size = std::filesystem::file_size(path, ec);
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) {
        rep.ok = false;
        rep.problems.push_back("cannot open log file");
        return rep;
    }
    std::regex cp_re(R"(#CHECKPOINT lines=(\d+) crc32=([0-9a-f]{8}))");
    uint32_t crc = 0;
    uint64_t count = 0;
    std::string line;
    std::string last_raw;
    while (std::getline(f, line)) {
        bool has_nl = !f.eof();
        std::string raw = line + (has_nl ? "\n" : "");
        last_raw = raw;
        rep.lines++;
        for (char c : raw) {
            if (c == '\0') rep.nul_bytes++;
        }
        std::smatch m;
        if (raw.find("#CHECKPOINT") != std::string::npos && std::regex_search(raw, m, cp_re)) {
            rep.checkpoints++;
            uint64_t expected_lines = std::stoull(m[1].str());
            uint32_t expected_crc = static_cast<uint32_t>(std::stoul(m[2].str(), nullptr, 16));
            if (expected_lines != count || expected_crc != crc) {
                rep.checkpoint_failures++;
            }
            crc = 0;
            count = 0;
        } else {
            crc = crc32_update(crc, reinterpret_cast<const uint8_t*>(raw.data()), raw.size());
            count++;
        }
    }
    if (!last_raw.empty() && last_raw.back() != '\n') {
        rep.partial_last_line = true;
    }
    if (rep.nul_bytes > 0) rep.problems.push_back(std::to_string(rep.nul_bytes) + " NUL byte(s)");
    if (rep.checkpoint_failures > 0) rep.problems.push_back(std::to_string(rep.checkpoint_failures) + " integrity checkpoint mismatch(es)");
    if (rep.partial_last_line) rep.problems.push_back("file ends mid-line (unclean shutdown)");
    rep.ok = rep.problems.empty();
    return rep;
}

inline std::string format_timestamp(double ts, bool with_date = true) {
    std::time_t secs = static_cast<std::time_t>(ts);
    int ms = static_cast<int>((ts - static_cast<double>(secs)) * 1000.0);
    if (ms < 0) ms = 0;
    if (ms > 999) ms = 999;
    std::tm lt{};
#ifdef _WIN32
    localtime_s(&lt, &secs);
#else
    localtime_r(&secs, &lt);
#endif
    char buf[64]{};
    if (with_date) {
        std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d.%03d",
                      lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday,
                      lt.tm_hour, lt.tm_min, lt.tm_sec, ms);
    } else {
        std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d.%03d",
                      lt.tm_hour, lt.tm_min, lt.tm_sec, ms);
    }
    return buf;
}

inline double now_epoch_seconds() {
    using namespace std::chrono;
    return duration<double>(system_clock::now().time_since_epoch()).count();
}

class LogHub {
    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::deque<LogEntry> pending_;
    std::deque<LogEntry> ring_;
    std::map<std::string, std::deque<LogEntry>> per_level_;
    std::map<std::string, uint64_t> counts_{{"TRACE", 0}, {"INFO", 0}, {"WARNING", 0}, {"ERROR", 0}};

    std::filesystem::path path_;
    std::atomic<int> level_{LVL_TRACE};
    std::string level_name_ = "TRACE";
    LogOptions opts_;
    std::atomic<bool> running_{false};
    std::atomic<uint64_t> seq_{0};
    std::atomic<uint64_t> generation_{0};
    std::atomic<uint64_t> rotations_{0};
    std::atomic<uint64_t> io_errors_{0};
    std::atomic<uint64_t> current_size_{0};

    std::thread writer_;
    FILE* fp_ = nullptr;
    uint32_t cp_crc_ = 0;
    uint64_t cp_lines_ = 0;
    double last_fsync_ = 0.0;
    double last_cp_ = 0.0;

    static std::string current_thread_name() {
        std::ostringstream oss;
        oss << std::this_thread::get_id();
        std::string s = oss.str();
        return s.size() > 12 ? s.substr(s.size() - 12) : s;
    }

    static std::string format_disk_line(const LogEntry& e) {
        std::ostringstream oss;
        std::string ts = format_timestamp(e.ts, true);
        oss << ts << " | " << std::left << std::setw(7) << e.level
            << " | " << std::left << std::setw(8) << e.component
            << " | " << std::left << std::setw(14) << e.thread_name
            << " | " << e.message << "\n";
        return oss.str();
    }

    void rotate_files_locked() {
        if (fp_) {
            std::fflush(fp_);
            std::fclose(fp_);
            fp_ = nullptr;
        }
        std::error_code ec;
        if (opts_.backups > 0 && std::filesystem::exists(path_, ec)) {
            for (int i = opts_.backups; i >= 1; --i) {
                auto dst = path_.parent_path() / (path_.stem().string() + "." + std::to_string(i) + path_.extension().string());
                auto src = (i == 1)
                    ? path_
                    : (path_.parent_path() / (path_.stem().string() + "." + std::to_string(i - 1) + path_.extension().string()));
                if (i == opts_.backups) std::filesystem::remove(dst, ec);
                if (std::filesystem::exists(src, ec)) {
                    std::filesystem::rename(src, dst, ec);
                }
            }
            rotations_++;
        }
        open_file_locked(false);
    }

    void open_file_locked(bool append) {
        std::error_code ec;
        std::filesystem::create_directories(path_.parent_path(), ec);
        fp_ = std::fopen(path_.string().c_str(), append ? "ab" : "wb");
        cp_crc_ = 0;
        cp_lines_ = 0;
        if (fp_) {
            current_size_ = std::filesystem::exists(path_, ec) ? std::filesystem::file_size(path_, ec) : 0;
        }
    }

    void write_raw_locked(const std::string& raw, bool is_checkpoint, bool force_flush) {
        if (!fp_) open_file_locked(true);
        if (!fp_) {
            io_errors_++;
            return;
        }
        size_t written = std::fwrite(raw.data(), 1, raw.size(), fp_);
        if (written != raw.size()) {
            io_errors_++;
            return;
        }
        current_size_ += written;
        if (!is_checkpoint) {
            // Compute CRC per line so verify_log_file matches 1:1 even for multi-line messages
            size_t start = 0;
            while (start < raw.size()) {
                size_t nl = raw.find('\n', start);
                size_t end = (nl == std::string::npos) ? raw.size() : (nl + 1);
                cp_crc_ = crc32_update(cp_crc_, reinterpret_cast<const uint8_t*>(raw.data() + start), end - start);
                cp_lines_++;
                start = end;
            }
        } else {
            cp_crc_ = 0;
            cp_lines_ = 0;
        }
        double now = now_epoch_seconds();
        if (force_flush || (now - last_fsync_ >= opts_.fsync_s)) {
            std::fflush(fp_);
#ifdef _WIN32
            _commit(_fileno(fp_));
#else
            fsync(fileno(fp_));
#endif
            last_fsync_ = now;
        }
        if (opts_.integrity && cp_lines_ > 0 && (now - last_cp_ >= opts_.checkpoint_s)) {
            char cp_buf[128]{};
            std::snprintf(cp_buf, sizeof(cp_buf), "%s | INFO    | log      | log-writer     | #CHECKPOINT lines=%llu crc32=%08x\n",
                          format_timestamp(now, true).c_str(),
                          static_cast<unsigned long long>(cp_lines_),
                          cp_crc_);
            last_cp_ = now;
            write_raw_locked(cp_buf, true, true);
        }
        if (opts_.max_bytes() > 0 && current_size_.load() >= opts_.max_bytes()) {
            rotate_files_locked();
        }
    }

    void writer_loop() {
        while (true) {
            std::vector<LogEntry> batch;
            {
                std::unique_lock<std::mutex> lk(mu_);
                cv_.wait_for(lk, std::chrono::milliseconds(150), [this] {
                    return !pending_.empty() || !running_.load();
                });
                while (!pending_.empty()) {
                    batch.push_back(std::move(pending_.front()));
                    pending_.pop_front();
                }
                if (batch.empty() && !running_.load()) break;
            }
            for (const auto& e : batch) {
                std::string raw = format_disk_line(e);
                bool urgent = (e.level == "WARNING" || e.level == "ERROR");
                write_raw_locked(raw, false, urgent);
            }
        }
        if (fp_) {
            if (opts_.integrity && cp_lines_ > 0) {
                double now = now_epoch_seconds();
                char cp_buf[128]{};
                std::snprintf(cp_buf, sizeof(cp_buf), "%s | INFO    | log      | log-writer     | #CHECKPOINT lines=%llu crc32=%08x\n",
                              format_timestamp(now, true).c_str(),
                              static_cast<unsigned long long>(cp_lines_),
                              cp_crc_);
                write_raw_locked(cp_buf, true, true);
            }
            std::fflush(fp_);
            std::fclose(fp_);
            fp_ = nullptr;
        }
    }

public:
    ~LogHub() { close(); }

    void start(const std::filesystem::path& path, const std::string& level_name, const LogOptions& opts = {}) {
        close();
        {
            std::lock_guard<std::mutex> lk(mu_);
            path_ = path;
            opts_ = opts;
            level_name_ = level_name;
            level_.store(level_from_name(level_name));
            last_fsync_ = now_epoch_seconds();
            last_cp_ = last_fsync_;
            std::error_code ec;
            if (opts_.rotate_on_start && std::filesystem::exists(path_, ec) && std::filesystem::file_size(path_, ec) > 0) {
                auto prev = path_.parent_path() / (path_.stem().string() + ".previous" + path_.extension().string());
                std::filesystem::remove(prev, ec);
                std::filesystem::rename(path_, prev, ec);
            }
            open_file_locked(false);
            running_.store(true);
        }
        writer_ = std::thread(&LogHub::writer_loop, this);
        log("INFO", "app", "=== log started === | log level " + level_name_);
    }

    void reconfigure(const std::string& level_name, const LogOptions& opts, bool restart_file) {
        std::string old_lv;
        {
            std::lock_guard<std::mutex> lk(mu_);
            old_lv = level_name_;
            opts_ = opts;
            level_name_ = level_name;
            level_.store(level_from_name(level_name));
            if (restart_file) {
                if (fp_) {
                    std::fflush(fp_);
                    std::fclose(fp_);
                    fp_ = nullptr;
                }
                open_file_locked(false);
                ring_.clear();
                per_level_.clear();
                counts_ = {{"TRACE", 0}, {"INFO", 0}, {"WARNING", 0}, {"ERROR", 0}};
                generation_++;
            }
        }
        if (restart_file) {
            log("INFO", "log", "log file restarted from scratch: logging level changed " + old_lv + " -> " + level_name);
            log("TRACE", "log", "trace logging stream active (level=" + level_name + ", generation=" + std::to_string(generation_.load()) + ")");
        }
    }

    int log_settings_diff(const nlohmann::json& old_cfg, const nlohmann::json& new_cfg) {
        int changed = 0;
        if (!old_cfg.is_object() || !new_cfg.is_object()) return 0;
        for (auto it = new_cfg.begin(); it != new_cfg.end(); ++it) {
            const std::string& k = it.key();
            if (!old_cfg.contains(k) || old_cfg[k] != it.value()) {
                std::string ov = old_cfg.contains(k) ? old_cfg[k].dump() : "<unset>";
                std::string nv = it.value().dump();
                if (ov.size() > 120) ov = ov.substr(0, 117) + "...";
                if (nv.size() > 120) nv = nv.substr(0, 117) + "...";
                log("INFO", "settings", "changed " + k + ": " + ov + " -> " + nv);
                changed++;
            }
        }
        log("TRACE", "settings", "settings diff complete (" + std::to_string(changed) + " changed key(s))");
        return changed;
    }

    std::string build_diagnostics_text(const nlohmann::json& cfg, const nlohmann::json& status) const {
        std::ostringstream oss;
        oss << "=== Windows Instant Replay v6.0.0-cpp23 Diagnostics ===\n";
        oss << "Timestamp: " << format_timestamp(now_epoch_seconds(), true) << "\n";
        oss << "Log Status: " << status_json().dump(2) << "\n\n";
        oss << "Engine Status: " << status.dump(2) << "\n\n";
        oss << "Settings: " << cfg.dump(2) << "\n\n";
        oss << "=== Recent Log Tail (last 200 lines) ===\n";
        auto entries = snapshot({"ERROR", "WARNING", "INFO", "TRACE"});
        size_t start = entries.size() > 200 ? entries.size() - 200 : 0;
        for (size_t i = start; i < entries.size(); ++i) {
            oss << format_disk_line(entries[i]);
        }
        return oss.str();
    }

    nlohmann::json save_diagnostics_zip(const std::filesystem::path& app_dir,
                                        const nlohmann::json& cfg,
                                        const nlohmann::json& status) const {
        auto diag_dir = app_dir / "Log Exports";
        std::error_code ec;
        std::filesystem::create_directories(diag_dir, ec);
        double now = now_epoch_seconds();
        std::time_t secs = static_cast<std::time_t>(now);
        std::tm lt{};
#ifdef _WIN32
        localtime_s(&lt, &secs);
#else
        localtime_r(&secs, &lt);
#endif
        char tbuf[64]{};
        std::strftime(tbuf, sizeof(tbuf), "Diagnostics_%Y-%m-%d_%H-%M-%S.zip", &lt);
        auto zpath = diag_dir / tbuf;
        MiniZipWriter zw(zpath);
        zw.add_entry("diagnostics.txt", build_diagnostics_text(cfg, status));
        zw.add_entry("settings.json", cfg.dump(2));
        zw.add_entry("engine_status.json", status.dump(2));
        auto entries = snapshot({"ERROR", "WARNING", "INFO", "TRACE"});
        std::ostringstream lss;
        for (const auto& e : entries) lss << format_disk_line(e);
        zw.add_entry("pyir_snapshot.log", lss.str());
        zw.close();
        return {{"ok", true}, {"path", zpath.string()}};
    }

    void flush_and_checkpoint() {
        std::lock_guard<std::mutex> lk(mu_);
        if (!fp_) return;
        while (!pending_.empty()) {
            LogEntry e = std::move(pending_.front());
            pending_.pop_front();
            std::string raw = format_disk_line(e);
            write_raw_locked(raw, false, false);
        }
        if (opts_.integrity && cp_lines_ > 0) {
            double now = now_epoch_seconds();
            char cp_buf[160]{};
            std::snprintf(cp_buf, sizeof(cp_buf), "%s | INFO    | log      | log-writer     | #CHECKPOINT lines=%llu crc32=%08x\n",
                          format_timestamp(now, true).c_str(),
                          static_cast<unsigned long long>(cp_lines_),
                          cp_crc_);
            last_cp_ = now;
            write_raw_locked(cp_buf, true, true);
        }
        std::fflush(fp_);
    }

    void close() {
        if (running_.exchange(false)) {
            cv_.notify_all();
            if (writer_.joinable()) writer_.join();
        }
    }

    void log(const std::string& lv_name, const std::string& comp, const std::string& msg) {
        int lv = level_from_name(lv_name);
        if (lv < level_.load()) return;
        std::string norm_lv = level_to_name(lv);
        LogEntry e;
        e.seq = ++seq_;
        e.ts = now_epoch_seconds();
        e.level = norm_lv;
        e.component = comp;
        e.thread_name = current_thread_name();
        e.message = msg;
        {
            std::lock_guard<std::mutex> lk(mu_);
            counts_[norm_lv]++;
            ring_.push_back(e);
            if (ring_.size() > LOG_RING_SIZE) ring_.pop_front();
            auto& pl = per_level_[norm_lv];
            pl.push_back(e);
            if (pl.size() > LOG_RING_SIZE) pl.pop_front();
            if (running_.load()) {
                pending_.push_back(std::move(e));
            }
        }
        cv_.notify_one();
    }

    std::vector<LogEntry> snapshot(const std::set<std::string>& allowed_levels, const std::string& search = "", uint64_t after_seq = 0) const {
        std::lock_guard<std::mutex> lk(mu_);
        std::vector<LogEntry> out;
        std::string q = search;
        std::transform(q.begin(), q.end(), q.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        for (const auto& lv : allowed_levels) {
            auto it = per_level_.find(lv);
            if (it == per_level_.end()) continue;
            for (const auto& e : it->second) {
                if (e.seq <= after_seq) continue;
                if (!q.empty()) {
                    std::string hay = e.component + " " + e.message;
                    std::transform(hay.begin(), hay.end(), hay.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                    if (hay.find(q) == std::string::npos) continue;
                }
                out.push_back(e);
            }
        }
        std::sort(out.begin(), out.end(), [](const LogEntry& a, const LogEntry& b) { return a.seq < b.seq; });
        return out;
    }

    nlohmann::json status_json() const {
        std::lock_guard<std::mutex> lk(mu_);
        return {
            {"level", level_name_},
            {"path", path_.string()},
            {"size", current_size_.load()},
            {"rotations", rotations_.load()},
            {"io_errors", io_errors_.load()},
            {"generation", generation_.load()},
            {"counts", counts_}
        };
    }

    std::filesystem::path log_path() const {
        std::lock_guard<std::mutex> lk(mu_);
        return path_;
    }

    nlohmann::json export_logs_by_levels(
        const std::filesystem::path& app_dir,
        const std::vector<std::string>& levels,
        const std::string& mode,       // "Individual" | "Accumulated"
        bool do_archive) const
    {
        std::set<std::string> wanted(levels.begin(), levels.end());
        if (wanted.empty()) wanted = {"ERROR", "WARNING", "INFO", "TRACE"};
        auto entries = snapshot(wanted);

        // Format "Logs for %A-%d-%m-%Y-%H-%M-%S-%ms"
        double now = now_epoch_seconds();
        std::time_t secs = static_cast<std::time_t>(now);
        int ms = static_cast<int>((now - static_cast<double>(secs)) * 1000.0);
        std::tm lt{};
#ifdef _WIN32
        localtime_s(&lt, &secs);
#else
        localtime_r(&secs, &lt);
#endif
        char day_buf[64]{};
        std::strftime(day_buf, sizeof(day_buf), "%A-%d-%m-%Y-%H-%M-%S", &lt);
        char folder_name[128]{};
        std::snprintf(folder_name, sizeof(folder_name), "Logs for %s-%03d", day_buf, ms);

        std::map<std::string, std::string> files;
        if (mode == "Accumulated") {
            std::ostringstream oss;
            for (const auto& e : entries) oss << format_disk_line(e);
            files["accumulated_logs.log"] = oss.str();
        } else {
            for (const auto& lv : wanted) {
                std::ostringstream oss;
                for (const auto& e : entries) {
                    if (e.level == lv) oss << format_disk_line(e);
                }
                std::string low = lv;
                std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                files[low + "_logs.log"] = oss.str();
            }
        }

        auto exports_root = app_dir / "Log Exports";
        std::error_code ec;
        std::filesystem::create_directories(exports_root, ec);

        if (do_archive) {
            auto zip_path = exports_root / (std::string(folder_name) + ".zip");
            MiniZipWriter zw(zip_path);
            for (const auto& [fname, content] : files) {
                zw.add_entry(std::string(folder_name) + "/" + fname, content);
            }
            zw.close();
            return {{"ok", true}, {"path", zip_path.string()}, {"count", entries.size()}, {"archive", true}, {"mode", mode}};
        } else {
            auto dir_path = exports_root / folder_name;
            std::filesystem::create_directories(dir_path, ec);
            for (const auto& [fname, content] : files) {
                std::ofstream out(dir_path / fname, std::ios::binary | std::ios::trunc);
                out.write(content.data(), static_cast<std::streamsize>(content.size()));
            }
            return {{"ok", true}, {"path", dir_path.string()}, {"count", entries.size()}, {"archive", false}, {"mode", mode}};
        }
    }
};

inline LogHub& log_hub() {
    static LogHub instance;
    return instance;
}

} // namespace wir
