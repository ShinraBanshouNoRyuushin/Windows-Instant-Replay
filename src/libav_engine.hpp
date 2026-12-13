#pragma once
/**
 * Embedded In-Process C++23 libav* Media Engine (v7.0.0-cpp23).
 *
 * ZERO external ffmpeg.exe or ffprobe.exe subprocesses required!
 * Links directly against FFmpeg 9.1 shared C libraries:
 *   libavcodec, libavformat, libavutil, libswscale, libswresample
 *
 * Capabilities:
 *  - av_log_set_callback() -> LogHub (eliminates 9,585-file ffmpeg_logs/ disk explosion)
 *  - Full Lossy + Lossless Video Codecs:
 *      GPU: h264_nvenc, hevc_nvenc, av1_nvenc, h264_amf, hevc_amf, av1_amf, h264_qsv, hevc_qsv, av1_qsv
 *      SW Lossy: libx264, libx265, libsvtav1, libvpx-vp9
 *      SW Lossless: libx264 (crf=0), ffv1, utvideo, huffyuv, rawvideo
 *  - Full Lossy + Lossless Audio Codecs:
 *      aac, libopus, libmp3lame, flac, alac, pcm_s16le, pcm_s24le, s302m
 *  - All 7 Containers: mp4, matroska, mpegts, mov, webm, flv, avi
 *  - Custom AVIOContext direct-to-ClockRing muxing (both RAM Ring and Disk-Backed Ring)
 *  - Rolling Disk-Segment mode with zero-reencode in-process concat/remux
 *  - In-process instant clip remux, duration probing, GPU/encoder detection, codec self-test,
 *    and BGR24 frame decoding for the Native Dashboard Universal Video Player
 */

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include "json.hpp"

#include "dxgi_capture.hpp"
#include "log.hpp"
#include "ring.hpp"

#ifdef _WIN32
#include <dxgi.h>
#include <windows.h>
#endif

#ifdef WIR_HAS_LIBAV
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/error.h>
#include <libavutil/imgutils.h>
#include <libavutil/log.h>
#include <libavutil/mathematics.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}
#endif

namespace wir {

inline constexpr bool kHasEmbeddedLibav =
#ifdef WIR_HAS_LIBAV
    true;
#else
    false;
#endif

#ifdef WIR_HAS_LIBAV

inline std::string av_err_str(int errnum) {
    char buf[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(errnum, buf, sizeof(buf));
    return std::string(buf);
}

inline void wir_av_log_callback(void* ptr, int level, const char* fmt, va_list vl) {
    if (level > av_log_get_level()) return;
    static std::mutex log_mu;
    std::lock_guard<std::mutex> lk(log_mu);
    char line[1024]{};
    int print_prefix = 1;
    av_log_format_line2(ptr, level, fmt, vl, line, sizeof(line), &print_prefix);
    std::string msg(line);
    while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r')) msg.pop_back();
    if (msg.empty()) return;
    std::string lvl = "TRACE";
    if (level <= AV_LOG_ERROR) lvl = "ERROR";
    else if (level <= AV_LOG_WARNING) lvl = "WARNING";
    else if (level <= AV_LOG_INFO) lvl = "TRACE";
    log_hub().log(lvl, "libav", "[libav] " + msg);
}

inline void init_libav_logging() {
    static std::atomic<bool> inited{false};
    if (!inited.exchange(true)) {
        av_log_set_level(AV_LOG_WARNING);
        av_log_set_callback(&wir_av_log_callback);
    }
}

inline std::string libav_version_string() {
    unsigned vc = avcodec_version();
    unsigned vf = avformat_version();
    unsigned vu = avutil_version();
    std::ostringstream oss;
    oss << "Embedded libav* ("
        << "avcodec " << AV_VERSION_MAJOR(vc) << "." << AV_VERSION_MINOR(vc) << "." << AV_VERSION_MICRO(vc)
        << ", avformat " << AV_VERSION_MAJOR(vf) << "." << AV_VERSION_MINOR(vf) << "." << AV_VERSION_MICRO(vf)
        << ", avutil " << AV_VERSION_MAJOR(vu) << "." << AV_VERSION_MINOR(vu) << "." << AV_VERSION_MICRO(vu)
        << ")";
    return oss.str();
}

inline nlohmann::json libav_detect_gpus_and_encoders() {
    init_libav_logging();
    nlohmann::json gpus = nlohmann::json::array();
#ifdef _WIN32
    IDXGIFactory1* fac = nullptr;
    if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&fac))) && fac) {
        for (UINT i = 0;; ++i) {
            IDXGIAdapter1* ad = nullptr;
            if (fac->EnumAdapters1(i, &ad) == DXGI_ERROR_NOT_FOUND) break;
            if (ad) {
                DXGI_ADAPTER_DESC1 desc{};
                if (SUCCEEDED(ad->GetDesc1(&desc))) {
                    std::wstring wn(desc.Description);
                    std::string name;
                    for (wchar_t c : wn) name.push_back(static_cast<char>(c < 128 ? c : '?'));
                    if (!name.empty()) gpus.push_back(name);
                }
                ad->Release();
            }
        }
        fac->Release();
    }
#endif
    nlohmann::json encs = nlohmann::json::array();
    static const std::vector<std::string> known_v = {
        "h264_nvenc", "hevc_nvenc", "av1_nvenc",
        "h264_amf", "hevc_amf", "av1_amf",
        "h264_qsv", "hevc_qsv", "av1_qsv",
        "libx264", "libx265", "libsvtav1", "libvpx-vp9",
        "ffv1", "utvideo", "huffyuv", "rawvideo"
    };
    for (const auto& name : known_v) {
        if (avcodec_find_encoder_by_name(name.c_str()) != nullptr) {
            encs.push_back(name);
        }
    }
    nlohmann::json aencs = nlohmann::json::array();
    static const std::vector<std::string> known_a = {
        "aac", "libopus", "libmp3lame", "flac", "alac", "pcm_s16le", "pcm_s24le", "s302m"
    };
    for (const auto& name : known_a) {
        if (avcodec_find_encoder_by_name(name.c_str()) != nullptr) {
            aencs.push_back(name);
        }
    }
    std::string recommended = "libx264";
    for (const auto& cand : {"h264_nvenc", "h264_amf", "h264_qsv", "libx264"}) {
        if (avcodec_find_encoder_by_name(cand) != nullptr) {
            // Only recommend HW encoder if a matching GPU vendor is present
            std::string all_gpus = gpus.dump();
            for (auto& ch : all_gpus) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (std::string(cand) == "h264_nvenc" && all_gpus.find("nvidia") == std::string::npos) continue;
            if (std::string(cand) == "h264_amf" && all_gpus.find("amd") == std::string::npos && all_gpus.find("radeon") == std::string::npos) continue;
            if (std::string(cand) == "h264_qsv" && all_gpus.find("intel") == std::string::npos) continue;
            recommended = cand;
            break;
        }
    }
    return {
        {"ok", true},
        {"engine", "embedded_libav"},
        {"version", libav_version_string()},
        {"gpus", gpus},
        {"encoders", encs},
        {"audio_encoders", aencs},
        {"recommended", recommended}
    };
}

inline double libav_probe_duration_seconds(const std::filesystem::path& media_path) {
    init_libav_logging();
    AVFormatContext* fmt = nullptr;
    if (avformat_open_input(&fmt, media_path.string().c_str(), nullptr, nullptr) < 0 || !fmt) {
        return 0.0;
    }
    double dur = 0.0;
    if (avformat_find_stream_info(fmt, nullptr) >= 0) {
        if (fmt->duration != AV_NOPTS_VALUE && fmt->duration > 0) {
            dur = static_cast<double>(fmt->duration) / static_cast<double>(AV_TIME_BASE);
        } else {
            for (unsigned i = 0; i < fmt->nb_streams; ++i) {
                AVStream* st = fmt->streams[i];
                if (st->duration != AV_NOPTS_VALUE && st->duration > 0) {
                    double sd = static_cast<double>(st->duration) * av_q2d(st->time_base);
                    if (sd > dur) dur = sd;
                }
            }
        }
    }
    avformat_close_input(&fmt);
    return dur;
}

inline AVPixelFormat pick_video_pix_fmt(const AVCodec* enc, const std::string& enc_name) {
    if (enc_name == "utvideo" || enc_name == "huffyuv" || enc_name == "rawvideo") {
        return AV_PIX_FMT_YUV422P;
    }
    if (enc_name == "ffv1") {
        return AV_PIX_FMT_YUV420P;
    }
    (void)enc;
    return AV_PIX_FMT_YUV420P;
}

inline AVSampleFormat pick_audio_sample_fmt(const AVCodec* enc, const std::string& aenc_name) {
    if (aenc_name == "aac" || aenc_name == "libmp3lame") return AV_SAMPLE_FMT_FLTP;
    if (aenc_name == "libopus") return AV_SAMPLE_FMT_FLT;
    if (aenc_name == "alac") return AV_SAMPLE_FMT_S16P;
    if (aenc_name == "flac" || aenc_name == "pcm_s16le") return AV_SAMPLE_FMT_S16;
    if (aenc_name == "pcm_s24le" || aenc_name == "s302m") return AV_SAMPLE_FMT_S32;
    (void)enc;
    return AV_SAMPLE_FMT_FLTP;
}

inline std::string map_container_muxer(const std::string& fmt_name) {
    if (fmt_name == "mkv" || fmt_name == "matroska") return "matroska";
    if (fmt_name == "ts" || fmt_name == "mpegts") return "mpegts";
    if (fmt_name == "mp4") return "mp4";
    if (fmt_name == "mov") return "mov";
    if (fmt_name == "webm") return "webm";
    if (fmt_name == "flv") return "flv";
    if (fmt_name == "avi") return "avi";
    return "mpegts";
}

/**
 * In-process codec & container verification (zero ffmpeg.exe spawned).
 * Encodes 15 real synthetic video frames + audio frames into the requested container via memory AVIOContext!
 */
inline nlohmann::json libav_test_codecs_together(const std::string& v_enc_name,
                                                 const std::string& a_enc_name,
                                                 const std::string& container_fmt,
                                                 int fps = 30,
                                                 int sr = 48000,
                                                 int ch = 2,
                                                 bool lossless = false) {
    init_libav_logging();
    const AVCodec* vcodec = avcodec_find_encoder_by_name(v_enc_name.c_str());
    if (!vcodec) {
        return {{"ok", false}, {"error", "Video encoder not found in embedded libav*: " + v_enc_name}};
    }
    bool with_audio = (!a_enc_name.empty() && a_enc_name != "none" && a_enc_name != "copy");
    const AVCodec* acodec = with_audio ? avcodec_find_encoder_by_name(a_enc_name.c_str()) : nullptr;
    if (with_audio && !acodec) {
        return {{"ok", false}, {"error", "Audio encoder not found in embedded libav*: " + a_enc_name}};
    }

    std::string mux = map_container_muxer(container_fmt);
    AVFormatContext* fmt_ctx = nullptr;
    int rc = avformat_alloc_output_context2(&fmt_ctx, nullptr, mux.c_str(), nullptr);
    if (rc < 0 || !fmt_ctx) {
        return {{"ok", false}, {"error", "Muxer unavailable: " + mux + " (" + av_err_str(rc) + ")"}};
    }

    struct MemSink {
        std::vector<uint8_t> bytes;
    } sink;

    constexpr int kIoBuf = 65536;
    uint8_t* io_buf = static_cast<uint8_t*>(av_malloc(kIoBuf));
#if LIBAVFORMAT_VERSION_MAJOR >= 61
    auto write_cb = [](void* opaque, const uint8_t* buf, int sz) -> int {
#else
    auto write_cb = [](void* opaque, uint8_t* buf, int sz) -> int {
#endif
        auto* s = static_cast<MemSink*>(opaque);
        if (sz > 0) s->bytes.insert(s->bytes.end(), buf, buf + sz);
        return sz;
    };
    AVIOContext* avio = avio_alloc_context(io_buf, kIoBuf, 1, &sink, nullptr, write_cb, nullptr);
    fmt_ctx->pb = avio;
    fmt_ctx->flags |= AVFMT_FLAG_CUSTOM_IO;

    // Video stream
    AVStream* vst = avformat_new_stream(fmt_ctx, nullptr);
    AVCodecContext* vctx = avcodec_alloc_context3(vcodec);
    vctx->width = 320;
    vctx->height = 180;
    vctx->time_base = AVRational{1, std::max(1, fps)};
    vctx->framerate = AVRational{std::max(1, fps), 1};
    vctx->gop_size = std::max(1, fps);
    vctx->pix_fmt = pick_video_pix_fmt(vcodec, v_enc_name);
    vctx->bit_rate = 1000000;
    if (fmt_ctx->oformat->flags & AVFMT_GLOBALHEADER) {
        vctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }
    if (v_enc_name == "libx264" || v_enc_name == "libx265") {
        av_opt_set(vctx->priv_data, "preset", "ultrafast", 0);
        if (lossless) av_opt_set(vctx->priv_data, "crf", "0", 0);
    } else if (v_enc_name == "libsvtav1") {
        av_opt_set(vctx->priv_data, "preset", "10", 0);
    } else if (v_enc_name == "libvpx-vp9") {
        av_opt_set(vctx->priv_data, "deadline", "realtime", 0);
        av_opt_set(vctx->priv_data, "cpu-used", "8", 0);
    }
    rc = avcodec_open2(vctx, vcodec, nullptr);
    if (rc < 0) {
        avcodec_free_context(&vctx);
        avio_context_free(&avio);
        avformat_free_context(fmt_ctx);
        return {{"ok", false}, {"error", "avcodec_open2(" + v_enc_name + ") failed: " + av_err_str(rc)}};
    }
    avcodec_parameters_from_context(vst->codecpar, vctx);
    vst->time_base = vctx->time_base;

    // Audio stream
    AVStream* ast = nullptr;
    AVCodecContext* actx = nullptr;
    if (with_audio && acodec) {
        ast = avformat_new_stream(fmt_ctx, nullptr);
        actx = avcodec_alloc_context3(acodec);
        actx->sample_rate = (a_enc_name == "libopus" || a_enc_name == "s302m") ? 48000 : sr;
        av_channel_layout_default(&actx->ch_layout, ch);
        actx->sample_fmt = pick_audio_sample_fmt(acodec, a_enc_name);
        actx->bit_rate = 128000;
        if (a_enc_name == "s302m") actx->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
        if (fmt_ctx->oformat->flags & AVFMT_GLOBALHEADER) {
            actx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        }
        rc = avcodec_open2(actx, acodec, nullptr);
        if (rc < 0) {
            avcodec_free_context(&actx);
            avcodec_free_context(&vctx);
            avio_context_free(&avio);
            avformat_free_context(fmt_ctx);
            return {{"ok", false}, {"error", "avcodec_open2(" + a_enc_name + ") failed: " + av_err_str(rc)}};
        }
        avcodec_parameters_from_context(ast->codecpar, actx);
        ast->time_base = AVRational{1, actx->sample_rate};
    }

    AVDictionary* mux_opts = nullptr;
    if (mux == "mp4" || mux == "mov") {
        av_dict_set(&mux_opts, "movflags", "frag_keyframe+empty_moov", 0);
    }
    rc = avformat_write_header(fmt_ctx, &mux_opts);
    av_dict_free(&mux_opts);
    if (rc < 0) {
        if (actx) avcodec_free_context(&actx);
        avcodec_free_context(&vctx);
        avio_context_free(&avio);
        avformat_free_context(fmt_ctx);
        return {{"ok", false}, {"error", "avformat_write_header(" + mux + ") failed: " + av_err_str(rc)}};
    }

    AVPacket* pkt = av_packet_alloc();
    AVFrame* vf = av_frame_alloc();
    vf->format = vctx->pix_fmt;
    vf->width = vctx->width;
    vf->height = vctx->height;
    av_frame_get_buffer(vf, 32);

    auto drain_enc = [&](AVCodecContext* ctx, AVStream* st) {
        while (true) {
            int er = avcodec_receive_packet(ctx, pkt);
            if (er == AVERROR(EAGAIN) || er == AVERROR_EOF || er < 0) break;
            av_packet_rescale_ts(pkt, ctx->time_base, st->time_base);
            pkt->stream_index = st->index;
            av_interleaved_write_frame(fmt_ctx, pkt);
            av_packet_unref(pkt);
        }
    };

    for (int i = 0; i < 15; ++i) {
        av_frame_make_writable(vf);
        for (int y = 0; y < vf->height; ++y) {
            std::memset(vf->data[0] + y * vf->linesize[0], (i * 12 + y) & 0xFF, vf->width);
        }
        if (vf->data[1]) std::memset(vf->data[1], 128, static_cast<size_t>(vf->linesize[1]) * (vf->height / 2));
        if (vf->data[2]) std::memset(vf->data[2], 128, static_cast<size_t>(vf->linesize[2]) * (vf->height / 2));
        vf->pts = i;
        if (avcodec_send_frame(vctx, vf) >= 0) drain_enc(vctx, vst);
    }
    avcodec_send_frame(vctx, nullptr);
    drain_enc(vctx, vst);

    if (actx && ast) {
        int fsz = actx->frame_size > 0 ? actx->frame_size : 960;
        AVFrame* af = av_frame_alloc();
        af->format = actx->sample_fmt;
        av_channel_layout_copy(&af->ch_layout, &actx->ch_layout);
        af->sample_rate = actx->sample_rate;
        af->nb_samples = fsz;
        av_frame_get_buffer(af, 0);
        for (int i = 0; i < 10; ++i) {
            av_frame_make_writable(af);
            av_samples_set_silence(af->data, 0, fsz, actx->ch_layout.nb_channels, actx->sample_fmt);
            af->pts = static_cast<int64_t>(i) * fsz;
            if (avcodec_send_frame(actx, af) >= 0) drain_enc(actx, ast);
        }
        avcodec_send_frame(actx, nullptr);
        drain_enc(actx, ast);
        av_frame_free(&af);
    }

    av_write_trailer(fmt_ctx);
    av_frame_free(&vf);
    av_packet_free(&pkt);
    if (actx) avcodec_free_context(&actx);
    avcodec_free_context(&vctx);
    avio_context_free(&avio);
    avformat_free_context(fmt_ctx);

    bool ok = !sink.bytes.empty();
    return {
        {"ok", ok},
        {"bytes", sink.bytes.size()},
        {"video", v_enc_name},
        {"audio", a_enc_name},
        {"container", mux},
        {"summary", ok ? ("Embedded libav* verified " + v_enc_name + " + " + a_enc_name + " -> " + mux +
                          " (" + std::to_string(sink.bytes.size()) + " B)")
                       : "Encoder produced 0 bytes"}
    };
}

/**
 * In-process zero-reencode instant clip remux from raw ClockRing bytes -> output file.
 */
inline bool libav_audio_codec_compatible_with_ext(AVCodecID cid, const AVOutputFormat* ofmt, const std::string& ext) {
    if (cid == AV_CODEC_ID_S302M) {
        return (ext == ".ts" || ext == ".m2ts" || ext == ".mpegts" || ext == ".mkv");
    }
    if (ext == ".mp4" || ext == ".flv") {
        if (cid == AV_CODEC_ID_PCM_S16LE || cid == AV_CODEC_ID_PCM_S24LE ||
            cid == AV_CODEC_ID_PCM_S32LE || cid == AV_CODEC_ID_PCM_F32LE ||
            cid == AV_CODEC_ID_FLAC || cid == AV_CODEC_ID_ALAC) {
            return false;
        }
    }
    if (ext == ".webm") {
        return (cid == AV_CODEC_ID_OPUS || cid == AV_CODEC_ID_VORBIS);
    }
    if (ofmt) {
        int q = avformat_query_codec(ofmt, cid, FF_COMPLIANCE_NORMAL);
        if (q == 0) return false;
    }
    return true;
}

inline std::string libav_pick_fallback_audio_encoder(const std::string& ext, bool force_aac) {
    if (ext == ".webm") return "libopus";
    if (ext == ".avi") return "libmp3lame";
    if (ext == ".mkv" && !force_aac) return "flac";
    return "aac";
}

inline bool libav_remux_bytes_to_file(const std::vector<uint8_t>& raw_bytes,
                                      const std::string& input_fmt_hint,
                                      const std::filesystem::path& out_path,
                                      std::string& err_out,
                                      bool force_aac = false) {
    init_libav_logging();
    log_hub().log("TRACE", "libav", "libav_remux_bytes_to_file() entered: bytes=" + std::to_string(raw_bytes.size()) +
                  " hint=" + input_fmt_hint + " out=" + out_path.string() +
                  " force_aac=" + std::string(force_aac ? "true" : "false"));
    if (raw_bytes.empty()) {
        err_out = "Input ring snapshot is empty";
        log_hub().log("ERROR", "libav", err_out);
        return false;
    }

    struct MemReader {
        const uint8_t* data;
        size_t size;
        size_t pos;
    } rd{raw_bytes.data(), raw_bytes.size(), 0};

    constexpr int kBuf = 65536;
    uint8_t* iobuf = static_cast<uint8_t*>(av_malloc(kBuf));
    auto read_cb = [](void* opaque, uint8_t* buf, int sz) -> int {
        auto* r = static_cast<MemReader*>(opaque);
        if (r->pos >= r->size) return AVERROR_EOF;
        size_t n = std::min(static_cast<size_t>(sz), r->size - r->pos);
        std::memcpy(buf, r->data + r->pos, n);
        r->pos += n;
        return static_cast<int>(n);
    };
    auto seek_cb = [](void* opaque, int64_t off, int whence) -> int64_t {
        auto* r = static_cast<MemReader*>(opaque);
        if (whence == AVSEEK_SIZE) return static_cast<int64_t>(r->size);
        int64_t np = 0;
        if (whence == SEEK_SET) np = off;
        else if (whence == SEEK_CUR) np = static_cast<int64_t>(r->pos) + off;
        else if (whence == SEEK_END) np = static_cast<int64_t>(r->size) + off;
        else return -1;
        if (np < 0 || static_cast<size_t>(np) > r->size) return -1;
        r->pos = static_cast<size_t>(np);
        return np;
    };

    AVFormatContext* in_ctx = avformat_alloc_context();
    AVIOContext* in_io = avio_alloc_context(iobuf, kBuf, 0, &rd, read_cb, nullptr, seek_cb);
    in_ctx->pb = in_io;
    in_ctx->flags |= AVFMT_FLAG_CUSTOM_IO;

    const AVInputFormat* ifmt = input_fmt_hint.empty() ? nullptr : av_find_input_format(input_fmt_hint.c_str());
    int rc = avformat_open_input(&in_ctx, nullptr, ifmt, nullptr);
    if (rc < 0) {
        err_out = "avformat_open_input failed: " + av_err_str(rc);
        log_hub().log("ERROR", "libav", err_out);
        avio_context_free(&in_io);
        avformat_free_context(in_ctx);
        return false;
    }
    rc = avformat_find_stream_info(in_ctx, nullptr);
    if (rc < 0) {
        err_out = "avformat_find_stream_info failed: " + av_err_str(rc);
        log_hub().log("ERROR", "libav", err_out);
        avformat_close_input(&in_ctx);
        avio_context_free(&in_io);
        return false;
    }

    AVFormatContext* out_ctx = nullptr;
    rc = avformat_alloc_output_context2(&out_ctx, nullptr, nullptr, out_path.string().c_str());
    if (rc < 0 || !out_ctx) {
        err_out = "avformat_alloc_output_context2 failed: " + av_err_str(rc);
        log_hub().log("ERROR", "libav", err_out);
        avformat_close_input(&in_ctx);
        avio_context_free(&in_io);
        return false;
    }

    std::string ext = out_path.extension().string();
    for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    struct AudioTranscoder {
        int in_stream = -1;
        int out_stream = -1;
        AVCodecContext* dec = nullptr;
        AVCodecContext* enc = nullptr;
        SwrContext* swr = nullptr;
        AVAudioFifo* fifo = nullptr;
        int64_t next_pts = 0;
        uint64_t out_pkts = 0;
        void close() {
            if (fifo) { av_audio_fifo_free(fifo); fifo = nullptr; }
            if (swr) { swr_free(&swr); }
            if (enc) { avcodec_free_context(&enc); }
            if (dec) { avcodec_free_context(&dec); }
        }
    };
    std::vector<AudioTranscoder> audio_tx;

    std::vector<int> stream_map(in_ctx->nb_streams, -1);
    std::vector<int> tx_for_stream(in_ctx->nb_streams, -1);
    int out_idx = 0;

    for (unsigned i = 0; i < in_ctx->nb_streams; ++i) {
        AVStream* ist = in_ctx->streams[i];
        if (ist->codecpar->codec_type != AVMEDIA_TYPE_VIDEO && ist->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) continue;

        const char* cname = avcodec_get_name(ist->codecpar->codec_id);
        log_hub().log("TRACE", "libav", "Input stream #" + std::to_string(i) + ": type=" +
                      (ist->codecpar->codec_type == AVMEDIA_TYPE_VIDEO ? "video" : "audio") +
                      " codec=" + std::string(cname ? cname : "unknown"));

        if (ist->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
            bool compat = !force_aac && libav_audio_codec_compatible_with_ext(ist->codecpar->codec_id, out_ctx->oformat, ext);
            if (!compat) {
                std::string target_enc_name = libav_pick_fallback_audio_encoder(ext, force_aac);
                const AVCodec* dec_c = avcodec_find_decoder(ist->codecpar->codec_id);
                const AVCodec* enc_c = avcodec_find_encoder_by_name(target_enc_name.c_str());
                if (!enc_c) enc_c = avcodec_find_encoder(AV_CODEC_ID_AAC);
                if (dec_c && enc_c) {
                    AudioTranscoder tx;
                    tx.in_stream = static_cast<int>(i);
                    tx.dec = avcodec_alloc_context3(dec_c);
                    avcodec_parameters_to_context(tx.dec, ist->codecpar);
                    if (avcodec_open2(tx.dec, dec_c, nullptr) >= 0) {
                        tx.enc = avcodec_alloc_context3(enc_c);
                        int sr = tx.dec->sample_rate > 0 ? tx.dec->sample_rate : 48000;
                        tx.enc->sample_rate = sr;
                        tx.enc->time_base = AVRational{1, sr};
                        if (tx.dec->ch_layout.nb_channels > 0) {
                            av_channel_layout_copy(&tx.enc->ch_layout, &tx.dec->ch_layout);
                        } else {
                            av_channel_layout_default(&tx.enc->ch_layout, 2);
                        }
                        tx.enc->sample_fmt = pick_audio_sample_fmt(enc_c, target_enc_name);
                        tx.enc->bit_rate = 320000;
                        if (out_ctx->oformat->flags & AVFMT_GLOBALHEADER) {
                            tx.enc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
                        }
                        if (avcodec_open2(tx.enc, enc_c, nullptr) >= 0) {
                            AVChannelLayout in_ch{};
                            if (tx.dec->ch_layout.nb_channels > 0) av_channel_layout_copy(&in_ch, &tx.dec->ch_layout);
                            else av_channel_layout_default(&in_ch, 2);
                            AVSampleFormat in_fmt = (tx.dec->sample_fmt != AV_SAMPLE_FMT_NONE) ? tx.dec->sample_fmt : AV_SAMPLE_FMT_S32;
                            if (swr_alloc_set_opts2(&tx.swr, &tx.enc->ch_layout, tx.enc->sample_fmt, tx.enc->sample_rate,
                                                    &in_ch, in_fmt, sr, 0, nullptr) >= 0 && swr_init(tx.swr) >= 0) {
                                av_channel_layout_uninit(&in_ch);
                                tx.fifo = av_audio_fifo_alloc(tx.enc->sample_fmt, tx.enc->ch_layout.nb_channels, 4096);
                                AVStream* ost = avformat_new_stream(out_ctx, nullptr);
                                if (ost && tx.fifo) {
                                    avcodec_parameters_from_context(ost->codecpar, tx.enc);
                                    ost->time_base = tx.enc->time_base;
                                    tx.out_stream = out_idx;
                                    stream_map[i] = out_idx++;
                                    tx_for_stream[i] = static_cast<int>(audio_tx.size());
                                    audio_tx.push_back(tx);
                                    log_hub().log("INFO", "libav", "Audio stream #" + std::to_string(i) + " (" +
                                                  std::string(cname ? cname : "unknown") + ") incompatible with '" + ext +
                                                  "' — transcoding in-process to '" + target_enc_name +
                                                  "' (video remains lossless stream-copy)");
                                    continue;
                                }
                            } else {
                                av_channel_layout_uninit(&in_ch);
                            }
                        }
                    }
                    tx.close();
                }
                log_hub().log("WARNING", "libav", "Could not initialize in-process audio transcoder for stream #" +
                              std::to_string(i) + " — skipping incompatible audio stream so video still saves");
                continue;
            }
        }

        AVStream* ost = avformat_new_stream(out_ctx, nullptr);
        if (!ost) continue;
        avcodec_parameters_copy(ost->codecpar, ist->codecpar);
        ost->codecpar->codec_tag = 0;
        ost->time_base = ist->time_base;
        stream_map[i] = out_idx++;
    }

    auto cleanup_all = [&]() {
        for (auto& tx : audio_tx) tx.close();
        if (out_ctx) {
            if (!(out_ctx->oformat->flags & AVFMT_NOFILE) && out_ctx->pb) {
                avio_closep(&out_ctx->pb);
            }
            avformat_free_context(out_ctx);
            out_ctx = nullptr;
        }
        avformat_close_input(&in_ctx);
        avio_context_free(&in_io);
    };

    if (!(out_ctx->oformat->flags & AVFMT_NOFILE)) {
        rc = avio_open(&out_ctx->pb, out_path.string().c_str(), AVIO_FLAG_WRITE);
        if (rc < 0) {
            err_out = "avio_open(" + out_path.string() + ") failed: " + av_err_str(rc);
            log_hub().log("ERROR", "libav", err_out);
            cleanup_all();
            return false;
        }
        log_hub().log("TRACE", "io", "avio_open() opened output clip file for writing: " + out_path.string());
    }

    AVDictionary* opts = nullptr;
    if (ext == ".mp4" || ext == ".mov") {
        av_dict_set(&opts, "movflags", "+faststart", 0);
    }
    rc = avformat_write_header(out_ctx, &opts);
    av_dict_free(&opts);
    if (rc < 0) {
        err_out = "avformat_write_header failed: " + av_err_str(rc);
        log_hub().log("ERROR", "libav", err_out);
        cleanup_all();
        return false;
    }

    std::vector<int64_t> first_dts(in_ctx->nb_streams, AV_NOPTS_VALUE);
    std::vector<int64_t> last_dts(in_ctx->nb_streams, AV_NOPTS_VALUE);
    AVPacket* pkt = av_packet_alloc();
    AVPacket* enc_pkt = av_packet_alloc();
    AVFrame* dec_fr = av_frame_alloc();
    uint64_t written_pkts = 0;
    uint64_t video_pkts = 0;
    uint64_t audio_pkts = 0;

    auto drain_audio_tx = [&](AudioTranscoder& tx, bool flush_all) {
        int frame_sz = tx.enc->frame_size > 0 ? tx.enc->frame_size : 1024;
        while (av_audio_fifo_size(tx.fifo) >= frame_sz || (flush_all && av_audio_fifo_size(tx.fifo) > 0)) {
            int n = std::min(frame_sz, av_audio_fifo_size(tx.fifo));
            AVFrame* afr = av_frame_alloc();
            afr->nb_samples = n;
            afr->format = tx.enc->sample_fmt;
            afr->sample_rate = tx.enc->sample_rate;
            av_channel_layout_copy(&afr->ch_layout, &tx.enc->ch_layout);
            if (av_frame_get_buffer(afr, 0) >= 0) {
                av_audio_fifo_read(tx.fifo, reinterpret_cast<void**>(afr->data), n);
                afr->pts = tx.next_pts;
                tx.next_pts += n;
                if (avcodec_send_frame(tx.enc, afr) >= 0) {
                    while (avcodec_receive_packet(tx.enc, enc_pkt) >= 0) {
                        AVStream* ost = out_ctx->streams[tx.out_stream];
                        av_packet_rescale_ts(enc_pkt, tx.enc->time_base, ost->time_base);
                        enc_pkt->stream_index = tx.out_stream;
                        enc_pkt->pos = -1;
                        if (av_interleaved_write_frame(out_ctx, enc_pkt) >= 0) {
                            written_pkts++;
                            audio_pkts++;
                            tx.out_pkts++;
                        }
                        av_packet_unref(enc_pkt);
                    }
                }
            }
            av_frame_free(&afr);
        }
        if (flush_all) {
            avcodec_send_frame(tx.enc, nullptr);
            while (avcodec_receive_packet(tx.enc, enc_pkt) >= 0) {
                AVStream* ost = out_ctx->streams[tx.out_stream];
                av_packet_rescale_ts(enc_pkt, tx.enc->time_base, ost->time_base);
                enc_pkt->stream_index = tx.out_stream;
                enc_pkt->pos = -1;
                if (av_interleaved_write_frame(out_ctx, enc_pkt) >= 0) {
                    written_pkts++;
                    audio_pkts++;
                    tx.out_pkts++;
                }
                av_packet_unref(enc_pkt);
            }
        }
    };

    while (av_read_frame(in_ctx, pkt) >= 0) {
        int si = pkt->stream_index;
        if (si < 0 || static_cast<size_t>(si) >= stream_map.size() || stream_map[si] < 0) {
            av_packet_unref(pkt);
            continue;
        }
        if (tx_for_stream[si] >= 0) {
            auto& tx = audio_tx[tx_for_stream[si]];
            if (avcodec_send_packet(tx.dec, pkt) >= 0) {
                while (avcodec_receive_frame(tx.dec, dec_fr) >= 0) {
                    int max_out = static_cast<int>(av_rescale_rnd(
                        swr_get_delay(tx.swr, tx.dec->sample_rate) + dec_fr->nb_samples,
                        tx.enc->sample_rate, tx.dec->sample_rate, AV_ROUND_UP));
                    if (max_out > 0) {
                        uint8_t** conv = nullptr;
                        int conv_ls = 0;
                        if (av_samples_alloc_array_and_samples(&conv, &conv_ls, tx.enc->ch_layout.nb_channels,
                                                               max_out, tx.enc->sample_fmt, 0) >= 0) {
                            int got = swr_convert(tx.swr, conv, max_out,
                                                  const_cast<const uint8_t**>(dec_fr->extended_data), dec_fr->nb_samples);
                            if (got > 0) {
                                av_audio_fifo_realloc(tx.fifo, av_audio_fifo_size(tx.fifo) + got);
                                av_audio_fifo_write(tx.fifo, reinterpret_cast<void**>(conv), got);
                            }
                            av_freep(&conv[0]);
                            av_freep(&conv);
                        }
                    }
                    av_frame_unref(dec_fr);
                    drain_audio_tx(tx, false);
                }
            }
            av_packet_unref(pkt);
            continue;
        }

        AVStream* ist = in_ctx->streams[si];
        AVStream* ost = out_ctx->streams[stream_map[si]];
        if (first_dts[si] == AV_NOPTS_VALUE) {
            first_dts[si] = (pkt->dts != AV_NOPTS_VALUE) ? pkt->dts : (pkt->pts != AV_NOPTS_VALUE ? pkt->pts : 0);
        }
        if (pkt->pts != AV_NOPTS_VALUE) pkt->pts = std::max<int64_t>(0, pkt->pts - first_dts[si]);
        if (pkt->dts != AV_NOPTS_VALUE) pkt->dts = std::max<int64_t>(0, pkt->dts - first_dts[si]);
        av_packet_rescale_ts(pkt, ist->time_base, ost->time_base);
        if (pkt->dts != AV_NOPTS_VALUE) {
            if (last_dts[si] != AV_NOPTS_VALUE && pkt->dts <= last_dts[si]) {
                pkt->dts = last_dts[si] + 1;
                if (pkt->pts != AV_NOPTS_VALUE && pkt->pts < pkt->dts) pkt->pts = pkt->dts;
            }
            last_dts[si] = pkt->dts;
        }
        pkt->stream_index = stream_map[si];
        pkt->pos = -1;
        if (av_interleaved_write_frame(out_ctx, pkt) >= 0) {
            written_pkts++;
            if (ist->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) video_pkts++;
            else audio_pkts++;
        }
        av_packet_unref(pkt);
    }

    // Flush all in-process audio transcoders cleanly
    for (auto& tx : audio_tx) {
        avcodec_send_packet(tx.dec, nullptr);
        while (avcodec_receive_frame(tx.dec, dec_fr) >= 0) {
            int max_out = static_cast<int>(av_rescale_rnd(
                swr_get_delay(tx.swr, tx.dec->sample_rate) + dec_fr->nb_samples,
                tx.enc->sample_rate, tx.dec->sample_rate, AV_ROUND_UP));
            if (max_out > 0) {
                uint8_t** conv = nullptr;
                int conv_ls = 0;
                if (av_samples_alloc_array_and_samples(&conv, &conv_ls, tx.enc->ch_layout.nb_channels,
                                                       max_out, tx.enc->sample_fmt, 0) >= 0) {
                    int got = swr_convert(tx.swr, conv, max_out,
                                          const_cast<const uint8_t**>(dec_fr->extended_data), dec_fr->nb_samples);
                    if (got > 0) {
                        av_audio_fifo_realloc(tx.fifo, av_audio_fifo_size(tx.fifo) + got);
                        av_audio_fifo_write(tx.fifo, reinterpret_cast<void**>(conv), got);
                    }
                    av_freep(&conv[0]);
                    av_freep(&conv);
                }
            }
            av_frame_unref(dec_fr);
        }
        drain_audio_tx(tx, true);
    }

    av_write_trailer(out_ctx);
    av_frame_free(&dec_fr);
    av_packet_free(&enc_pkt);
    av_packet_free(&pkt);
    cleanup_all();

    if (written_pkts == 0) {
        err_out = "Remux produced 0 packets";
        log_hub().log("ERROR", "libav", err_out);
        return false;
    }
    std::error_code ec;
    uint64_t out_bytes = std::filesystem::exists(out_path, ec) ? std::filesystem::file_size(out_path, ec) : 0;
    log_hub().log("INFO", "libav", "libav_remux_bytes_to_file() OK: file=" + out_path.filename().string() +
                  " bytes=" + std::to_string(out_bytes) + " video_pkts=" + std::to_string(video_pkts) +
                  " audio_pkts=" + std::to_string(audio_pkts) + " transcoded_audio_streams=" + std::to_string(audio_tx.size()));
    return true;
}

/**
 * In-process Universal Video Player decoder for Native Dashboard (replaces ffmpeg.exe pipe).
 */
inline void libav_decode_video_loop(const std::string& path,
                                    double start_sec,
                                    int dst_w,
                                    int dst_h,
                                    int target_fps,
                                    std::atomic<bool>& stop_flag,
                                    std::atomic<bool>& playing_flag,
                                    std::function<void(std::vector<uint8_t>&&, double)> on_bgr_frame) {
    init_libav_logging();
    AVFormatContext* fmt = nullptr;
    if (avformat_open_input(&fmt, path.c_str(), nullptr, nullptr) < 0 || !fmt) return;
    if (avformat_find_stream_info(fmt, nullptr) < 0) {
        avformat_close_input(&fmt);
        return;
    }
    int vidx = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (vidx < 0) {
        avformat_close_input(&fmt);
        return;
    }
    AVStream* vst = fmt->streams[vidx];
    const AVCodec* dec = avcodec_find_decoder(vst->codecpar->codec_id);
    if (!dec) {
        avformat_close_input(&fmt);
        return;
    }
    AVCodecContext* dctx = avcodec_alloc_context3(dec);
    avcodec_parameters_to_context(dctx, vst->codecpar);
    if (avcodec_open2(dctx, dec, nullptr) < 0) {
        avcodec_free_context(&dctx);
        avformat_close_input(&fmt);
        return;
    }
    if (start_sec > 0.05) {
        int64_t ts = static_cast<int64_t>(start_sec / av_q2d(vst->time_base));
        av_seek_frame(fmt, vidx, ts, AVSEEK_FLAG_BACKWARD);
        avcodec_flush_buffers(dctx);
    }

    SwsContext* sws = nullptr;
    AVPacket* pkt = av_packet_alloc();
    AVFrame* fr = av_frame_alloc();
    const auto period = std::chrono::microseconds(1000000 / std::max(1, target_fps));
    auto next_tick = std::chrono::steady_clock::now();

    while (!stop_flag.load()) {
        if (!playing_flag.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            next_tick = std::chrono::steady_clock::now();
            continue;
        }
        if (av_read_frame(fmt, pkt) < 0) break;
        if (pkt->stream_index != vidx) {
            av_packet_unref(pkt);
            continue;
        }
        if (avcodec_send_packet(dctx, pkt) >= 0) {
            while (!stop_flag.load() && avcodec_receive_frame(dctx, fr) >= 0) {
                if (!sws) {
                    sws = sws_getContext(fr->width, fr->height, static_cast<AVPixelFormat>(fr->format),
                                         dst_w, dst_h, AV_PIX_FMT_BGR24, SWS_BILINEAR, nullptr, nullptr, nullptr);
                }
                if (sws) {
                    std::vector<uint8_t> bgr(static_cast<size_t>(dst_w) * static_cast<size_t>(dst_h) * 3);
                    uint8_t* dst_data[4] = {bgr.data(), nullptr, nullptr, nullptr};
                    int dst_lines[4] = {dst_w * 3, 0, 0, 0};
                    sws_scale(sws, fr->data, fr->linesize, 0, fr->height, dst_data, dst_lines);
                    double pts_s = (fr->pts != AV_NOPTS_VALUE) ? (static_cast<double>(fr->pts) * av_q2d(vst->time_base)) : 0.0;
                    on_bgr_frame(std::move(bgr), pts_s);
                    next_tick += period;
                    auto now = std::chrono::steady_clock::now();
                    if (next_tick > now) std::this_thread::sleep_until(next_tick);
                    else next_tick = now;
                }
            }
        }
        av_packet_unref(pkt);
    }

    if (sws) sws_freeContext(sws);
    av_frame_free(&fr);
    av_packet_free(&pkt);
    avcodec_free_context(&dctx);
    avformat_close_input(&fmt);
}

/**
 * Live In-Process Capture -> Encode -> Mux Engine (Direct to ClockRing via custom AVIOContext).
 * Preserves 100% of RAM Ring, Disk-Backed Ring, and Disk-Segment recording mechanisms!
 */
class LibavLiveSession {
public:
    struct Stats {
        uint64_t frames = 0;
        double fps = 0.0;
        double speed = 1.0;
        double bitrate_kbps = 0.0;
        uint64_t dup = 0;
        uint64_t drop = 0;
        std::string encoder_used;
        std::string capture_backend;
    };

    LibavLiveSession() = default;
    ~LibavLiveSession() { close(); }

    bool open(const nlohmann::json& cfg,
              int width,
              int height,
              int fps,
              std::function<void(const uint8_t*, size_t)> on_muxed_chunk,
              std::string& err_out,
              bool enable_audio = true) {
        close();
        init_libav_logging();

        on_chunk_ = std::move(on_muxed_chunk);
        width_ = std::max(64, width & ~1);
        height_ = std::max(64, height & ~1);
        fps_ = std::clamp(fps, 1, 240);

        std::string req_v = cfg.value("video_encoder", std::string("h264_nvenc"));
        std::string req_a = cfg.value("audio_codec", std::string("aac"));
        std::string ring_fmt = map_container_muxer(cfg.value("ring_format", std::string("mpegts")));
        bool with_audio = (enable_audio && cfg.value("audio_source", std::string("wasapi")) != "none" && req_a != "none");

        // Try requested video encoder first; if GPU encoder fails on headless VM, cleanly fall back to libx264
        const AVCodec* vcodec = avcodec_find_encoder_by_name(req_v.c_str());
        std::string actual_v = req_v;
        if (!vcodec) {
            vcodec = avcodec_find_encoder_by_name("libx264");
            actual_v = "libx264";
        }
        if (!vcodec) {
            err_out = "No usable video encoder found in embedded libav*";
            return false;
        }

        int rc = avformat_alloc_output_context2(&fmt_ctx_, nullptr, ring_fmt.c_str(), nullptr);
        if (rc < 0 || !fmt_ctx_) {
            err_out = "avformat_alloc_output_context2(" + ring_fmt + ") failed: " + av_err_str(rc);
            return false;
        }

        constexpr int kIoBuf = 188 * 16; // Exact 188-byte MPEG-TS packet alignment, low-latency flush to ClockRing
        uint8_t* io_buf = static_cast<uint8_t*>(av_malloc(kIoBuf));
#if LIBAVFORMAT_VERSION_MAJOR >= 61
        auto wcb = [](void* opaque, const uint8_t* buf, int sz) -> int {
#else
        auto wcb = [](void* opaque, uint8_t* buf, int sz) -> int {
#endif
            auto* self = static_cast<LibavLiveSession*>(opaque);
            if (sz > 0) {
                self->bytes_muxed_.fetch_add(static_cast<uint64_t>(sz));
                if (self->on_chunk_) self->on_chunk_(buf, static_cast<size_t>(sz));
            }
            return sz;
        };
        avio_ = avio_alloc_context(io_buf, kIoBuf, 1, this, nullptr, wcb, nullptr);
        fmt_ctx_->pb = avio_;
        fmt_ctx_->flags |= AVFMT_FLAG_CUSTOM_IO;

        // Open video encoder (with automatic fallback to libx264 if HW init fails)
        auto try_open_video = [&](const std::string& ename) -> bool {
            const AVCodec* vc = avcodec_find_encoder_by_name(ename.c_str());
            if (!vc) return false;
            AVCodecContext* ctx = avcodec_alloc_context3(vc);
            ctx->width = width_;
            ctx->height = height_;
            ctx->time_base = AVRational{1, fps_};
            ctx->framerate = AVRational{fps_, 1};
            int kf_s = std::clamp(cfg.value("keyframe_interval", 2), 1, 10);
            ctx->gop_size = std::max(1, fps_ * kf_s);
            ctx->max_b_frames = 0;
            ctx->pix_fmt = pick_video_pix_fmt(vc, ename);
            int br_mbps = std::clamp(cfg.value("bitrate_mbps", 20), 1, 200);
            ctx->bit_rate = static_cast<int64_t>(br_mbps) * 1000000LL;
            if (fmt_ctx_->oformat->flags & AVFMT_GLOBALHEADER) ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
            std::string rc_mode = cfg.value("rate_control", std::string("vbr"));
            if (ename == "libx264" || ename == "libx265") {
                std::string pr = cfg.value("preset", std::string("veryfast"));
                if (pr.empty() || pr[0] == 'p') pr = "veryfast";
                av_opt_set(ctx->priv_data, "preset", pr.c_str(), 0);
                av_opt_set(ctx->priv_data, "tune", "zerolatency", 0);
                if (rc_mode == "lossless") av_opt_set(ctx->priv_data, "crf", "0", 0);
            } else if (ename.find("_nvenc") != std::string::npos) {
                av_opt_set(ctx->priv_data, "preset", "p4", 0);
                av_opt_set(ctx->priv_data, "tune", "ll", 0);
                if (rc_mode == "lossless") av_opt_set(ctx->priv_data, "tune", "lossless", 0);
            }
            if (avcodec_open2(ctx, vc, nullptr) < 0) {
                avcodec_free_context(&ctx);
                return false;
            }
            vctx_ = ctx;
            encoder_used_ = ename;
            return true;
        };

        if (!try_open_video(actual_v)) {
            if (actual_v != "libx264" && try_open_video("libx264")) {
                log_hub().log("WARNING", "libav", "Requested encoder '" + actual_v + "' failed to initialize on this hardware; fell back cleanly to libx264");
            } else {
                err_out = "Failed to initialize video encoder '" + actual_v + "' and libx264 fallback";
                close();
                return false;
            }
        }

        vst_ = avformat_new_stream(fmt_ctx_, nullptr);
        avcodec_parameters_from_context(vst_->codecpar, vctx_);
        vst_->time_base = vctx_->time_base;

        // Open audio encoder if enabled
        if (with_audio) {
            std::string actual_a = req_a;
            if (ring_fmt == "mpegts" && (actual_a == "pcm_s16le" || actual_a == "pcm_s24le" || actual_a == "flac" || actual_a == "alac")) {
                actual_a = "aac";
            }
            const AVCodec* ac = avcodec_find_encoder_by_name(actual_a.c_str());
            if (!ac) { ac = avcodec_find_encoder_by_name("aac"); actual_a = "aac"; }
            if (ac) {
                actx_ = avcodec_alloc_context3(ac);
                actx_->sample_rate = cfg.value("audio_sample_rate", 48000);
                if (actual_a == "libopus" || actual_a == "s302m") actx_->sample_rate = 48000;
                int ch = std::clamp(cfg.value("audio_channels", 2), 1, 2);
                av_channel_layout_default(&actx_->ch_layout, ch);
                actx_->sample_fmt = pick_audio_sample_fmt(ac, actual_a);
                actx_->bit_rate = static_cast<int64_t>(std::clamp(cfg.value("audio_bitrate_kbps", 192), 64, 512)) * 1000LL;
                if (actual_a == "s302m") actx_->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
                if (fmt_ctx_->oformat->flags & AVFMT_GLOBALHEADER) actx_->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
                if (avcodec_open2(actx_, ac, nullptr) >= 0) {
                    ast_ = avformat_new_stream(fmt_ctx_, nullptr);
                    avcodec_parameters_from_context(ast_->codecpar, actx_);
                    ast_->time_base = AVRational{1, actx_->sample_rate};

                    AVChannelLayout in_ch{};
                    av_channel_layout_default(&in_ch, ch);
                    swr_alloc_set_opts2(&swr_, &actx_->ch_layout, actx_->sample_fmt, actx_->sample_rate,
                                        &in_ch, AV_SAMPLE_FMT_S16, 48000, 0, nullptr);
                    av_channel_layout_uninit(&in_ch);
                    if (swr_) swr_init(swr_);
                    a_frame_size_ = actx_->frame_size > 0 ? actx_->frame_size : 1024;
                    a_channels_ = ch;
                } else {
                    avcodec_free_context(&actx_);
                }
            }
        }

        AVDictionary* mopts = nullptr;
        if (ring_fmt == "mp4" || ring_fmt == "mov") {
            av_dict_set(&mopts, "movflags", "frag_keyframe+empty_moov+default_base_moof", 0);
        }
        rc = avformat_write_header(fmt_ctx_, &mopts);
        av_dict_free(&mopts);
        if (rc < 0) {
            err_out = "avformat_write_header failed: " + av_err_str(rc);
            close();
            return false;
        }
        avio_flush(fmt_ctx_->pb);
        header_written_ = true;

        vframe_ = av_frame_alloc();
        vframe_->format = vctx_->pix_fmt;
        vframe_->width = vctx_->width;
        vframe_->height = vctx_->height;
        av_frame_get_buffer(vframe_, 32);

        pkt_ = av_packet_alloc();
        start_tp_ = std::chrono::steady_clock::now();
        v_pts_ = 0;
        a_pts_ = 0;
        bytes_muxed_.store(0);
        frames_encoded_.store(0);
        log_hub().log("INFO", "libav", "In-process LibavLiveSession opened: video=" + encoder_used_ +
                      " (" + std::to_string(width_) + "x" + std::to_string(height_) + "@" + std::to_string(fps_) +
                      "fps) container=" + ring_fmt);
        return true;
    }

    bool push_bgra_frame(const uint8_t* bgra, int src_w, int src_h, int src_stride) {
        std::lock_guard<std::mutex> lk(mux_mu_);
        if (!vctx_ || !vframe_ || !fmt_ctx_) return false;
        if (!sws_ || src_w != sws_w_ || src_h != sws_h_) {
            if (sws_) sws_freeContext(sws_);
            sws_ = sws_getContext(src_w, src_h, AV_PIX_FMT_BGRA,
                                  vctx_->width, vctx_->height, vctx_->pix_fmt,
                                  SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
            sws_w_ = src_w;
            sws_h_ = src_h;
        }
        if (!sws_) return false;
        av_frame_make_writable(vframe_);
        const uint8_t* src_data[4] = {bgra, nullptr, nullptr, nullptr};
        int src_lines[4] = {src_stride, 0, 0, 0};
        sws_scale(sws_, src_data, src_lines, 0, src_h, vframe_->data, vframe_->linesize);
        vframe_->pts = v_pts_++;
        if (avcodec_send_frame(vctx_, vframe_) < 0) return false;
        drain_locked(vctx_, vst_);
        frames_encoded_.fetch_add(1);
        return true;
    }

    void push_pcm_s16(const int16_t* samples, size_t total_samples) {
        std::lock_guard<std::mutex> lk(mux_mu_);
        if (!actx_ || !ast_ || !swr_ || !fmt_ctx_ || total_samples == 0) return;
        pcm_fifo_.insert(pcm_fifo_.end(), samples, samples + total_samples);
        const size_t need = static_cast<size_t>(a_frame_size_) * static_cast<size_t>(a_channels_);
        while (pcm_fifo_.size() >= need) {
            AVFrame* af = av_frame_alloc();
            af->format = actx_->sample_fmt;
            av_channel_layout_copy(&af->ch_layout, &actx_->ch_layout);
            af->sample_rate = actx_->sample_rate;
            af->nb_samples = a_frame_size_;
            av_frame_get_buffer(af, 0);
            const uint8_t* in_ptr[1] = {reinterpret_cast<const uint8_t*>(pcm_fifo_.data())};
            int conv = swr_convert(swr_, af->data, a_frame_size_, in_ptr, a_frame_size_);
            pcm_fifo_.erase(pcm_fifo_.begin(), pcm_fifo_.begin() + static_cast<ptrdiff_t>(need));
            if (conv > 0) {
                af->nb_samples = conv;
                af->pts = a_pts_;
                a_pts_ += conv;
                if (avcodec_send_frame(actx_, af) >= 0) {
                    drain_locked(actx_, ast_);
                }
            }
            av_frame_free(&af);
        }
    }

    Stats stats() const {
        Stats s;
        s.frames = frames_encoded_.load();
        double elapsed = std::max(0.001, std::chrono::duration<double>(std::chrono::steady_clock::now() - start_tp_).count());
        s.fps = static_cast<double>(s.frames) / elapsed;
        s.speed = s.fps / static_cast<double>(std::max(1, fps_));
        s.bitrate_kbps = (static_cast<double>(bytes_muxed_.load()) * 8.0 / 1000.0) / elapsed;
        s.encoder_used = encoder_used_;
        return s;
    }

    void close() {
        std::lock_guard<std::mutex> lk(mux_mu_);
        if (vctx_ && fmt_ctx_ && header_written_) {
            avcodec_send_frame(vctx_, nullptr);
            drain_locked(vctx_, vst_);
        }
        if (actx_ && fmt_ctx_ && header_written_) {
            avcodec_send_frame(actx_, nullptr);
            drain_locked(actx_, ast_);
        }
        if (fmt_ctx_ && header_written_) {
            av_write_trailer(fmt_ctx_);
            header_written_ = false;
        }
        if (sws_) { sws_freeContext(sws_); sws_ = nullptr; }
        if (swr_) { swr_free(&swr_); swr_ = nullptr; }
        if (vframe_) { av_frame_free(&vframe_); vframe_ = nullptr; }
        if (pkt_) { av_packet_free(&pkt_); pkt_ = nullptr; }
        if (actx_) { avcodec_free_context(&actx_); actx_ = nullptr; }
        if (vctx_) { avcodec_free_context(&vctx_); vctx_ = nullptr; }
        if (avio_) { avio_context_free(&avio_); avio_ = nullptr; }
        if (fmt_ctx_) { avformat_free_context(fmt_ctx_); fmt_ctx_ = nullptr; }
        vst_ = nullptr;
        ast_ = nullptr;
        pcm_fifo_.clear();
    }

private:
    void drain_locked(AVCodecContext* ctx, AVStream* st) {
        if (!ctx || !st || !fmt_ctx_ || !pkt_) return;
        while (true) {
            int r = avcodec_receive_packet(ctx, pkt_);
            if (r == AVERROR(EAGAIN) || r == AVERROR_EOF || r < 0) break;
            av_packet_rescale_ts(pkt_, ctx->time_base, st->time_base);
            pkt_->stream_index = st->index;
            if (ast_) av_interleaved_write_frame(fmt_ctx_, pkt_); else av_write_frame(fmt_ctx_, pkt_);
            avio_flush(fmt_ctx_->pb);
            av_packet_unref(pkt_);
        }
    }

    std::mutex mux_mu_;
    std::function<void(const uint8_t*, size_t)> on_chunk_;
    AVFormatContext* fmt_ctx_ = nullptr;
    AVIOContext* avio_ = nullptr;
    AVStream* vst_ = nullptr;
    AVStream* ast_ = nullptr;
    AVCodecContext* vctx_ = nullptr;
    AVCodecContext* actx_ = nullptr;
    SwsContext* sws_ = nullptr;
    SwrContext* swr_ = nullptr;
    AVFrame* vframe_ = nullptr;
    AVPacket* pkt_ = nullptr;
    bool header_written_ = false;
    int width_ = 1280;
    int height_ = 720;
    int fps_ = 60;
    int sws_w_ = 0;
    int sws_h_ = 0;
    int a_frame_size_ = 1024;
    int a_channels_ = 2;
    int64_t v_pts_ = 0;
    int64_t a_pts_ = 0;
    std::vector<int16_t> pcm_fifo_;
    std::chrono::steady_clock::time_point start_tp_{};
    std::atomic<uint64_t> frames_encoded_{0};
    std::atomic<uint64_t> bytes_muxed_{0};
    std::string encoder_used_;
};

#endif // WIR_HAS_LIBAV

} // namespace wir
