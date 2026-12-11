#pragma once
/**
 * Continuous circular buffer ("clock ring") for MPEG-TS / Matroska / MP4 / NUT streams.
 * 1:1 port of pyir_ring.py:
 *  - TsScanner: PAT -> PMT -> Video PID discovery, 33-bit PTS unwrapping, RAI keyframe indexing
 *  - _RamStore / _DiskStore: fixed-size circular ring in RAM or on disk
 *  - ClockRing: thread-safe feed(), pinned snapshot() so saves never overwrite active reads
 */

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace wir {

inline constexpr size_t TS_PACKET_SIZE = 188;

class TsScanner {
    int wrap_ = 0;
    bool has_prev_ = false;
    int64_t prev_raw_ = 0;
    int pmt_pid_ = -1;
    int video_pid_ = -1;
    std::vector<uint8_t> pat_;
    std::vector<uint8_t> pmt_;
    bool has_needle_ = false;
    uint8_t needle_[3]{};

    static bool is_video_stream_type(uint8_t st) {
        return st == 0x01 || st == 0x02 || st == 0x10 || st == 0x1B || st == 0x24 || st == 0x42;
    }

    int64_t unwrap_pts(int64_t raw) {
        if (has_prev_) {
            if (raw + (1LL << 32) < prev_raw_) wrap_++;
            else if (raw > prev_raw_ + (1LL << 32) && wrap_ > 0) wrap_--;
        }
        has_prev_ = true;
        prev_raw_ = raw;
        return raw + static_cast<int64_t>(wrap_) * (1LL << 33);
    }

    static int payload_start(const uint8_t* chunk, size_t i) {
        uint8_t afc = (chunk[i + 3] >> 4) & 3u;
        if (!(afc & 1u)) return -1;
        return (afc & 2u) ? static_cast<int>(i + 5 + chunk[i + 4]) : static_cast<int>(i + 4);
    }

    void find_tables(const uint8_t* chunk, size_t len) {
        for (size_t i = 0; i + TS_PACKET_SIZE <= len; i += TS_PACKET_SIZE) {
            if (chunk[i] != 0x47 || !(chunk[i + 1] & 0x40)) continue;
            int pid = ((chunk[i + 1] & 0x1F) << 8) | chunk[i + 2];
            int ps = payload_start(chunk, i);
            if (ps < 0 || static_cast<size_t>(ps) >= i + TS_PACKET_SIZE - 1) continue;
            size_t sec = static_cast<size_t>(ps) + 1 + chunk[ps];
            if (sec + 12 >= i + TS_PACKET_SIZE) continue;
            if (pid == 0 && pmt_pid_ < 0 && chunk[sec] == 0x00) {
                size_t slen = ((chunk[sec + 1] & 0x0F) << 8) | chunk[sec + 2];
                size_t end = std::min(sec + 3 + slen - 4, i + TS_PACKET_SIZE - 3);
                for (size_t p = sec + 8; p + 4 <= end; p += 4) {
                    int prog = (chunk[p] << 8) | chunk[p + 1];
                    if (prog != 0) {
                        pmt_pid_ = ((chunk[p + 2] & 0x1F) << 8) | chunk[p + 3];
                        pat_.assign(chunk + i, chunk + i + TS_PACKET_SIZE);
                        break;
                    }
                }
            } else if (pmt_pid_ >= 0 && pid == pmt_pid_ && video_pid_ < 0 && chunk[sec] == 0x02) {
                size_t slen = ((chunk[sec + 1] & 0x0F) << 8) | chunk[sec + 2];
                size_t pil = ((chunk[sec + 10] & 0x0F) << 8) | chunk[sec + 11];
                size_t p = sec + 12 + pil;
                size_t end = std::min(sec + 3 + slen - 4, i + TS_PACKET_SIZE - 5);
                while (p + 5 <= end) {
                    uint8_t st = chunk[p];
                    int epid = ((chunk[p + 1] & 0x1F) << 8) | chunk[p + 2];
                    if (is_video_stream_type(st)) {
                        video_pid_ = epid;
                        pmt_.assign(chunk + i, chunk + i + TS_PACKET_SIZE);
                        break;
                    }
                    p += 5 + (((chunk[p + 3] & 0x0F) << 8) | chunk[p + 4]);
                }
            }
        }
        if (video_pid_ >= 0 && !pat_.empty() && !pmt_.empty()) {
            tables = {pat_, pmt_};
            needle_[0] = 0x47;
            needle_[1] = static_cast<uint8_t>(0x40 | ((video_pid_ >> 8) & 0x1F));
            needle_[2] = static_cast<uint8_t>(video_pid_ & 0xFF);
            has_needle_ = true;
        }
    }

public:
    std::vector<std::vector<uint8_t>> tables;
    std::optional<size_t> frame_off;
    std::optional<double> last_pts;

    void new_run() {
        pmt_pid_ = -1;
        video_pid_ = -1;
        tables.clear();
        pat_.clear();
        pmt_.clear();
        has_needle_ = false;
    }

    std::vector<std::pair<size_t, double>> scan(const uint8_t* chunk, size_t len) {
        std::vector<std::pair<size_t, double>> keys;
        frame_off.reset();
        if (!has_needle_) {
            find_tables(chunk, len);
            if (!has_needle_) return keys;
        }
        for (size_t i = 0; i + TS_PACKET_SIZE <= len; i += TS_PACKET_SIZE) {
            if (chunk[i] != needle_[0] || chunk[i + 1] != needle_[1] || chunk[i + 2] != needle_[2]) continue;
            uint8_t afc = (chunk[i + 3] >> 4) & 3u;
            bool is_key = false;
            size_t off = i + 4;
            if (afc & 2u) {
                uint8_t alen = chunk[i + 4];
                is_key = (alen > 0) && ((chunk[i + 5] & 0x40) != 0);
                off = i + 5 + alen;
            }
            if (!(afc & 1u) || off + 14 > i + TS_PACKET_SIZE) continue;
            if (chunk[off] == 0x00 && chunk[off + 1] == 0x00 && chunk[off + 2] == 0x01 && (chunk[off + 7] & 0x80)) {
                const uint8_t* p = chunk + off + 9;
                int64_t raw = (static_cast<int64_t>((p[0] >> 1) & 7) << 30)
                            | (static_cast<int64_t>(p[1]) << 22)
                            | (static_cast<int64_t>(p[2] >> 1) << 15)
                            | (static_cast<int64_t>(p[3]) << 7)
                            | (static_cast<int64_t>(p[4] >> 1));
                double t = static_cast<double>(unwrap_pts(raw)) / 90000.0;
                last_pts = t;
                frame_off = i;
                if (is_key) keys.emplace_back(i, t);
            }
        }
        return keys;
    }
};

struct RingSnapshot {
    std::vector<std::pair<size_t, size_t>> spans; // (offset, length)
    std::vector<std::vector<uint8_t>> tables;
    double t0 = 0.0;
    double t1 = 0.0;
    uint64_t total_bytes = 0;
    double seconds() const { return std::max(0.0, t1 - t0); }
};

class ClockRing {
    struct Entry {
        uint64_t seq = 0;
        size_t offset = 0;
        size_t length = 0;
        std::optional<double> t_end;
    };
    struct KeyIdx {
        uint64_t seq = 0;
        size_t rel_off = 0;
        double pts = 0.0;
    };

    mutable std::recursive_mutex mu_;
    std::string fmt_;
    double kf_interval_ = 2.0;
    size_t cap_ = 0;
    double window_ = 300.0;
    bool in_ram_ = true;
    std::filesystem::path disk_path_;
    FILE* disk_fp_ = nullptr;
    std::vector<uint8_t> ram_buf_;

    TsScanner scanner_;
    std::deque<Entry> entries_;
    std::deque<KeyIdx> keys_;
    size_t head_ = 0;
    uint64_t seq_ = 0;
    int pins_ = 0;
    uint64_t bytes_in_ = 0;
    std::optional<double> last_time_;
    bool closed_ = false;
    bool has_wall_t0_ = false;
    std::chrono::steady_clock::time_point wall_t0_;
    double last_synth_kf_ = -999.0;
    std::vector<uint8_t> stream_hdr_;

    void store_write(size_t off, const uint8_t* data, size_t len) {
        if (in_ram_) {
            std::memcpy(ram_buf_.data() + off, data, len);
        } else if (disk_fp_) {
            std::fseek(disk_fp_, static_cast<long>(off), SEEK_SET);
            std::fwrite(data, 1, len, disk_fp_);
        }
    }

    std::vector<uint8_t> store_read(size_t off, size_t len) const {
        std::vector<uint8_t> buf(len);
        if (in_ram_) {
            std::memcpy(buf.data(), ram_buf_.data() + off, len);
        } else if (disk_fp_) {
            std::fseek(disk_fp_, static_cast<long>(off), SEEK_SET);
            size_t n = std::fread(buf.data(), 1, len, disk_fp_);
            buf.resize(n);
        }
        return buf;
    }

    size_t used_locked() const {
        size_t u = 0;
        for (const auto& e : entries_) u += e.length;
        return u;
    }

    void evict_oldest_locked() {
        if (entries_.empty()) return;
        uint64_t dead_seq = entries_.front().seq;
        entries_.pop_front();
        while (!keys_.empty() && keys_.front().seq <= dead_seq) keys_.pop_front();
    }

    void release_expired_locked() {
        if (!last_time_.has_value() || keys_.size() < 2) return;
        double cutoff = *last_time_ - window_;
        while (keys_.size() > 1 && keys_[1].pts <= cutoff) {
            uint64_t keep_seq = keys_[1].seq;
            while (!entries_.empty() && entries_.front().seq < keep_seq) {
                entries_.pop_front();
            }
            keys_.pop_front();
        }
    }

public:
    ClockRing(const std::filesystem::path& disk_path, size_t capacity_bytes, double window_s,
              bool in_ram, const std::string& fmt = "mpegts", double kf_interval = 2.0)
        : fmt_(fmt), kf_interval_(std::max(0.5, kf_interval)),
          cap_(std::max<size_t>(1024 * 1024, capacity_bytes)), window_(window_s),
          in_ram_(in_ram || disk_path.empty()), disk_path_(disk_path)
    {
        if (in_ram_) {
            ram_buf_.resize(cap_);
        } else {
            std::error_code ec;
            std::filesystem::create_directories(disk_path_.parent_path(), ec);
            disk_fp_ = std::fopen(disk_path_.string().c_str(), "w+b");
            if (!disk_fp_) {
                in_ram_ = true;
                ram_buf_.resize(cap_);
            }
        }
    }

    ~ClockRing() { close(); }

    bool is_in_ram() const { return in_ram_; }
    size_t capacity() const { return cap_; }
    uint64_t bytes_in() const { std::lock_guard<std::recursive_mutex> lk(mu_); return bytes_in_; }

    size_t used() const {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        return used_locked();
    }

    double span() const {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        if (!keys_.empty() && last_time_.has_value()) {
            return std::max(0.0, *last_time_ - keys_.front().pts);
        }
        return 0.0;
    }

    void new_run() {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        scanner_.new_run();
    }

    void feed(const uint8_t* data, size_t len) {
        if (!data || len == 0) return;
        std::lock_guard<std::recursive_mutex> lk(mu_);
        if (closed_) return;
        std::vector<std::pair<size_t, double>> found_keys;
        std::optional<double> t;
        if (fmt_ == "mpegts" || fmt_ == "mpegtsraw" || fmt_ == "ts") {
            found_keys = scanner_.scan(data, len);
            t = scanner_.last_pts;
        } else {
            auto now = std::chrono::steady_clock::now();
            if (!has_wall_t0_) { wall_t0_ = now; has_wall_t0_ = true; }
            double elapsed = std::chrono::duration<double>(now - wall_t0_).count();
            t = elapsed;
            scanner_.last_pts = elapsed;
            if (stream_hdr_.size() < 65536 && bytes_in_ < 65536) {
                size_t take = std::min(len, 65536 - stream_hdr_.size());
                stream_hdr_.insert(stream_hdr_.end(), data, data + take);
                scanner_.tables = {stream_hdr_};
            }
            // Look for Matroska EBML Cluster (0x1F 0x43 0xB6 0x75) or synthetic keyframe interval
            bool cluster_found = false;
            for (size_t i = 0; i + 4 <= len; ++i) {
                if (data[i] == 0x1F && data[i + 1] == 0x43 && data[i + 2] == 0xB6 && data[i + 3] == 0x75) {
                    found_keys.emplace_back(i, elapsed);
                    last_synth_kf_ = elapsed;
                    cluster_found = true;
                    break;
                }
            }
            if (!cluster_found && (elapsed - last_synth_kf_ >= kf_interval_)) {
                found_keys.emplace_back(0, elapsed);
                last_synth_kf_ = elapsed;
            }
        }

        bytes_in_ += len;
        if (t.has_value()) last_time_ = t;

        if (len >= cap_) return;
        while (pins_ == 0 && (used_locked() + len > cap_) && !entries_.empty()) {
            evict_oldest_locked();
        }
        if (head_ + len > cap_) head_ = 0;
        uint64_t my_seq = ++seq_;
        store_write(head_, data, len);
        entries_.push_back({my_seq, head_, len, t});
        for (const auto& [rel_off, pts] : found_keys) {
            keys_.push_back({my_seq, rel_off, pts});
        }
        head_ = (head_ + len) % cap_;
        if (pins_ == 0) release_expired_locked();
    }

    RingSnapshot snapshot(double seconds_back) {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        RingSnapshot snap;
        if (entries_.empty()) return snap;
        pins_++;
        snap.tables = scanner_.tables;
        double t1 = last_time_.value_or(0.0);
        double target_t0 = (seconds_back > 0.0) ? (t1 - seconds_back) : -1e18;

        uint64_t start_seq = entries_.front().seq;
        size_t start_rel = 0;
        double t0 = keys_.empty() ? 0.0 : keys_.front().pts;

        for (const auto& k : keys_) {
            if (k.pts <= target_t0) {
                start_seq = k.seq;
                start_rel = k.rel_off;
                t0 = k.pts;
            } else {
                break;
            }
        }

        snap.t0 = t0;
        snap.t1 = t1;
        for (const auto& e : entries_) {
            if (e.seq < start_seq) continue;
            size_t off = e.offset;
            size_t ln = e.length;
            if (e.seq == start_seq && start_rel < ln) {
                off += start_rel;
                ln -= start_rel;
            }
            snap.spans.emplace_back(off, ln);
            snap.total_bytes += ln;
        }
        return snap;
    }

    void stream_snapshot(const RingSnapshot& snap, const std::function<bool(const uint8_t*, size_t)>& sink) {
        for (const auto& tbl : snap.tables) {
            if (!tbl.empty() && !sink(tbl.data(), tbl.size())) break;
        }
        for (const auto& [off, ln] : snap.spans) {
            auto buf = store_read(off, ln);
            if (!buf.empty() && !sink(buf.data(), buf.size())) break;
        }
        std::lock_guard<std::recursive_mutex> lk(mu_);
        if (pins_ > 0) pins_--;
    }

    void unpin() {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        if (pins_ > 0) pins_--;
    }

    void close() {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        closed_ = true;
        if (disk_fp_) {
            std::fclose(disk_fp_);
            disk_fp_ = nullptr;
            std::error_code ec;
            std::filesystem::remove(disk_path_, ec);
        }
        ram_buf_.clear();
        entries_.clear();
        keys_.clear();
    }
};

} // namespace wir
