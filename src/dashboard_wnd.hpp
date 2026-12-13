#pragma once
/**
 * Glossy Cyberpunk 2077 2.5D Native Desktop Dashboard & Universal In-Process Video Player.
 *
 * - 100% custom-drawn double-buffered GDI+ Cyberpunk 2077 2.5D HUD (ZERO barebones Win32
 *   LISTBOX or BUTTON child controls — matches the main GUI's glossy obsidian/cyan/yellow aesthetic!).
 * - Supports optional WS_EX_NOACTIVATE overlay mode over fullscreen games or normal desktop mode.
 * - Decodes ANY codec/container in-process via libavcodec/libswscale -> StretchDIBits (zero Frame-1 freeze).
 * - Rich clip card browser with hover/active neon borders, mousewheel scroll, Sort pills (Newest/Oldest/Largest),
 *   glowing interactive seek bar, Play/Pause, Restart, Open External, Open Folder, Refresh, Delete, Close,
 *   keyboard controls (Esc/Space/Up/Down/Enter), and exhaustive TRACE/INFO logging.
 */

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "engine.hpp"
#include "ffmpeg.hpp"
#include "json.hpp"
#include "log.hpp"
#include "overlays.hpp"
#include "settings.hpp"
#include "win_platform.hpp"

#ifdef _WIN32
#include <dwmapi.h>
#include <objidl.h>
#include <windows.h>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>
#endif

namespace wir {

inline constexpr UINT WM_WIR_DASH_FRAME = WM_APP + 210;

class NativeDashboardWindow {
#ifdef _WIN32
    static constexpr int VID_W = 800;
    static constexpr int VID_H = 450;
    static constexpr int VID_FPS = 30;
    static constexpr size_t FRAME_BYTES = static_cast<size_t>(VID_W) * VID_H * 3;

    enum BtnId : int {
        BTN_NONE = 0,
        BTN_SORT_NEWEST,
        BTN_SORT_OLDEST,
        BTN_SORT_LARGEST,
        BTN_REFRESH,
        BTN_OPEN_DIR,
        BTN_CLOSE,
        BTN_PLAY_PAUSE,
        BTN_RESTART,
        BTN_OPEN_EXT,
        BTN_DELETE
    };

    struct HudBtn {
        BtnId id = BTN_NONE;
        RECT rc{};
        std::wstring label;
        bool accent = false;
        bool danger = false;
        bool active = false;
    };

    HWND hwnd_{nullptr};
    HICON icon_big_{nullptr};
    HICON icon_small_{nullptr};

    nlohmann::json cfg_;
    std::string ffmpeg_bin_;
    std::string ffprobe_bin_;
    std::string sort_mode_{"newest"};
    std::vector<nlohmann::json> clips_;
    int selected_idx_{-1};
    int hover_clip_idx_{-1};
    BtnId hover_btn_{BTN_NONE};
    int scroll_y_{0};
    int max_scroll_y_{0};

    // Video playback state
    std::mutex frame_mu_;
    std::vector<uint8_t> frame_bgr_;
    bool has_frame_{false};
    std::atomic<bool> playing_{false};
    std::atomic<bool> stop_dec_{false};
    std::atomic<int> decoded_frames_{0};
    double cur_sec_{0.0};
    double total_sec_{0.0};
    std::string current_clip_path_;
    std::string current_clip_name_;
    std::thread dec_th_;

    // Layout rects
    RECT list_rc_{};
    RECT video_rc_{};
    RECT seek_rc_{};
    std::vector<HudBtn> buttons_;
    std::vector<RECT> clip_card_rects_;

    static std::string fmt_time(double sec) {
        if (sec < 0.0) sec = 0.0;
        int total_ms = static_cast<int>(sec * 1000.0);
        int ms = total_ms % 1000;
        int s = (total_ms / 1000) % 60;
        int m = (total_ms / 60000) % 60;
        int h = total_ms / 3600000;
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d.%03d", h, m, s, ms);
        return std::string(buf);
    }

    static Gdiplus::Color parse_gdip_color(const std::string& hex, BYTE alpha, Gdiplus::Color fallback) {
        if (hex.size() == 7 && hex[0] == '#') {
            unsigned int r = 0, g = 0, b = 0;
            if (std::sscanf(hex.c_str() + 1, "%02x%02x%02x", &r, &g, &b) == 3) {
                return Gdiplus::Color(alpha, static_cast<BYTE>(r), static_cast<BYTE>(g), static_cast<BYTE>(b));
            }
        }
        return fallback;
    }

    static void add_round_rect(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
        float d = std::min({r * 2.0f, w, h});
        if (d <= 0.5f) {
            path.AddRectangle(Gdiplus::RectF(x, y, w, h));
            return;
        }
        path.AddArc(x, y, d, d, 180.0f, 90.0f);
        path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
        path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
        path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
        path.CloseFigure();
    }

    void stop_decoder() {
        stop_dec_.store(true);
        playing_.store(false);
        if (dec_th_.joinable()) {
            log_hub().log("TRACE", "dashboard", "Stopping in-process libavcodec dashboard decoder thread");
            dec_th_.join();
        }
    }

    void start_playback(const std::string& path, double start_sec = 0.0) {
        stop_decoder();
        if (path.empty()) return;

        current_clip_path_ = path;
        current_clip_name_ = std::filesystem::path(path).filename().string();
        log_hub().log("INFO", "dashboard", "Starting playback: clip='" + current_clip_name_ +
                      "' start_sec=" + std::to_string(start_sec));

        double d = probe_duration_seconds(ffprobe_bin_, path);
        if (d > 0.0) total_sec_ = d;
        cur_sec_ = start_sec;
        decoded_frames_.store(static_cast<int>(start_sec * VID_FPS));
        stop_dec_.store(false);
        playing_.store(true);
        if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);

        dec_th_ = std::thread([this, path, start_sec]() {
#ifdef WIR_HAS_LIBAV
            libav_decode_video_loop(path, start_sec, VID_W, VID_H, VID_FPS, stop_dec_, playing_,
                [this](std::vector<uint8_t>&& bgr, double pts_s) {
                    {
                        std::lock_guard<std::mutex> lk(frame_mu_);
                        frame_bgr_ = std::move(bgr);
                        has_frame_ = true;
                    }
                    int f = decoded_frames_.fetch_add(1) + 1;
                    cur_sec_ = (pts_s > 0.0) ? pts_s : (static_cast<double>(f) / VID_FPS);
                    if (total_sec_ < cur_sec_) total_sec_ = cur_sec_;
                    if (hwnd_ && IsWindow(hwnd_)) PostMessageW(hwnd_, WM_WIR_DASH_FRAME, 0, 0);
                });
#endif
            playing_.store(false);
            if (hwnd_ && IsWindow(hwnd_)) PostMessageW(hwnd_, WM_WIR_DASH_FRAME, 1, 0);
            log_hub().log("TRACE", "dashboard", "Playback thread finished: frames=" + std::to_string(decoded_frames_.load()));
        });
    }

    void refresh_clips(bool autoplay_first = false) {
        auto clip_dir = resolve_clip_dir(cfg_);
        log_hub().log("TRACE", "dashboard", "Refreshing clip library from " + clip_dir.string() + " (sort=" + sort_mode_ + ")");
        clips_.clear();
        auto arr = list_clips_json(clip_dir, sort_mode_);
        for (const auto& c : arr) clips_.push_back(c);
        scroll_y_ = 0;
        if (!clips_.empty()) {
            selected_idx_ = std::clamp(selected_idx_, 0, static_cast<int>(clips_.size()) - 1);
            if (autoplay_first) {
                selected_idx_ = 0;
                start_playback(clips_[0].value("path", std::string("")), 0.0);
            }
        } else {
            selected_idx_ = -1;
            current_clip_path_.clear();
            current_clip_name_.clear();
            has_frame_ = false;
        }
        log_hub().log("INFO", "dashboard", "Loaded " + std::to_string(clips_.size()) + " clip(s) into Cyberpunk Dashboard");
        if (hwnd_) {
            RECT rc{};
            GetClientRect(hwnd_, &rc);
            layout(rc.right - rc.left, rc.bottom - rc.top);
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }

    void layout(int w, int h) {
        buttons_.clear();
        const int pad = 18;
        const int hdr_h = 62;
        const int left_w = std::clamp(w / 3, 300, 380);

        // Header right-side buttons
        int bx = w - pad;
        auto push_hdr_btn = [&](BtnId id, const std::wstring& lbl, int bw, bool accent = false, bool danger = false, bool active = false) {
            bx -= bw;
            buttons_.push_back({id, {bx, 15, bx + bw, 47}, lbl, accent, danger, active});
            bx -= 8;
        };
        push_hdr_btn(BTN_CLOSE, L"✕ Close", 86, false, true, false);
        push_hdr_btn(BTN_OPEN_DIR, L"Open Folder", 104, false, false, false);
        push_hdr_btn(BTN_REFRESH, L"Refresh", 82, false, false, false);
        bx -= 10;
        push_hdr_btn(BTN_SORT_LARGEST, L"Largest", 74, false, false, sort_mode_ == "largest");
        push_hdr_btn(BTN_SORT_OLDEST, L"Oldest", 68, false, false, sort_mode_ == "oldest");
        push_hdr_btn(BTN_SORT_NEWEST, L"Newest", 74, false, false, sort_mode_ == "newest");

        // Left clip list viewport
        list_rc_ = {pad, hdr_h + 14, pad + left_w, std::max(hdr_h + 140, h - pad)};
        int total_list_h = static_cast<int>(clips_.size()) * 78 + 12;
        int view_h = list_rc_.bottom - list_rc_.top;
        max_scroll_y_ = std::max(0, total_list_h - view_h);
        scroll_y_ = std::clamp(scroll_y_, 0, max_scroll_y_);

        // Right video player stage
        int rx = list_rc_.right + 18;
        int rw = std::max(360, w - rx - pad);
        int vh = std::max(220, h - hdr_h - 134);
        video_rc_ = {rx, hdr_h + 14, rx + rw, hdr_h + 14 + vh};
        seek_rc_  = {rx, video_rc_.bottom + 16, rx + rw, video_rc_.bottom + 34};

        // Bottom transport bar buttons
        int ty = seek_rc_.bottom + 16;
        int tx = rx;
        auto push_tr_btn = [&](BtnId id, const std::wstring& lbl, int bw, bool accent = false, bool danger = false) {
            buttons_.push_back({id, {tx, ty, tx + bw, ty + 36}, lbl, accent, danger, false});
            tx += bw + 10;
        };
        push_tr_btn(BTN_PLAY_PAUSE, playing_.load() ? L"⏸ Pause" : L"▶ Play", 92, true, false);
        push_tr_btn(BTN_RESTART, L"⟲ Restart", 86, false, false);
        push_tr_btn(BTN_OPEN_EXT, L"External", 84, false, false);
        // Delete button right-aligned
        buttons_.push_back({BTN_DELETE, {video_rc_.right - 84, ty, video_rc_.right, ty + 36}, L"🗑 Delete", false, true, false});
    }

    void paint(HDC hdc, int w, int h) {
        if (w <= 0 || h <= 0) return;
        HDC mem = CreateCompatibleDC(hdc);
        HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
        HGDIOBJ old_bmp = SelectObject(mem, bmp);

        Gdiplus::Color c_accent = parse_gdip_color(cfg_.value("gui_accent_color", std::string("#fcee0a")), 255, Gdiplus::Color(255, 252, 238, 10));
        Gdiplus::Color c_cyan   = parse_gdip_color(cfg_.value("dashboard_accent_color", std::string("#00f0ff")), 255, Gdiplus::Color(255, 0, 240, 255));
        Gdiplus::Color c_bg     = parse_gdip_color(cfg_.value("dashboard_bg_color", std::string("#0a0b10")), 255, Gdiplus::Color(255, 10, 11, 16));
        Gdiplus::Color c_crim(255, 255, 0, 60);

        {
            Gdiplus::Graphics g(mem);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

            // Background with subtle cyberpunk radial gradient feel
            Gdiplus::LinearGradientBrush bg_br(
                Gdiplus::Point(0, 0), Gdiplus::Point(w, h),
                Gdiplus::Color(255, static_cast<BYTE>(std::min(255, c_bg.GetR() + 6)),
                               static_cast<BYTE>(std::min(255, c_bg.GetG() + 9)),
                               static_cast<BYTE>(std::min(255, c_bg.GetB() + 18))),
                c_bg);
            g.FillRectangle(&bg_br, 0, 0, w, h);

            // Glossy HUD Header Bar
            Gdiplus::LinearGradientBrush hdr_br(
                Gdiplus::Point(0, 0), Gdiplus::Point(0, 62),
                Gdiplus::Color(255, 22, 26, 42), Gdiplus::Color(255, 12, 14, 24));
            g.FillRectangle(&hdr_br, 0, 0, w, 62);
            Gdiplus::Pen hdr_line(Gdiplus::Color(180, c_cyan.GetR(), c_cyan.GetG(), c_cyan.GetB()), 1.5f);
            g.DrawLine(&hdr_line, 0, 62, w, 62);

            Gdiplus::FontFamily ff(L"Segoe UI");
            Gdiplus::FontFamily mono(L"Consolas");
            Gdiplus::Font f_title(&ff, 12.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
            Gdiplus::Font f_btn(&ff, 9.2f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
            Gdiplus::Font f_card(&ff, 9.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
            Gdiplus::Font f_sub(&ff, 8.5f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
            Gdiplus::Font f_mono(&mono, 9.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);

            Gdiplus::SolidBrush br_accent(c_accent);
            Gdiplus::SolidBrush br_cyan(c_cyan);
            Gdiplus::SolidBrush br_white(Gdiplus::Color(255, 242, 245, 250));
            Gdiplus::SolidBrush br_dim(Gdiplus::Color(255, 136, 153, 176));
            Gdiplus::SolidBrush br_dark(Gdiplus::Color(255, 9, 10, 15));

            g.DrawString(L"CLIPS DASHBOARD", -1, &f_title, Gdiplus::PointF(58.0f, 12.0f), &br_accent);
            std::wstring sub = std::to_wstring(clips_.size()) + L" clip(s)  •  In-Process libav* Decoder  •  Esc to close";
            g.DrawString(sub.c_str(), -1, &f_sub, Gdiplus::PointF(58.0f, 36.0f), &br_dim);

            // Left Clip Library Panel
            {
                Gdiplus::GraphicsPath lp;
                add_round_rect(lp, static_cast<float>(list_rc_.left), static_cast<float>(list_rc_.top),
                               static_cast<float>(list_rc_.right - list_rc_.left),
                               static_cast<float>(list_rc_.bottom - list_rc_.top), 8.0f);
                Gdiplus::SolidBrush pbg(Gdiplus::Color(235, 14, 17, 27));
                g.FillPath(&pbg, &lp);
                Gdiplus::Pen pbdr(Gdiplus::Color(90, c_cyan.GetR(), c_cyan.GetG(), c_cyan.GetB()), 1.0f);
                g.DrawPath(&pbdr, &lp);

                // Clip card rendering inside clipped region
                g.SetClip(Gdiplus::Rect(list_rc_.left + 2, list_rc_.top + 2,
                                        list_rc_.right - list_rc_.left - 4,
                                        list_rc_.bottom - list_rc_.top - 4));
                clip_card_rects_.resize(clips_.size());
                if (clips_.empty()) {
                    Gdiplus::StringFormat sf_c;
                    sf_c.SetAlignment(Gdiplus::StringAlignmentCenter);
                    sf_c.SetLineAlignment(Gdiplus::StringAlignmentCenter);
                    g.DrawString(L"No clips saved yet.\nPress Alt+F10 while recording\nto capture an instant replay.",
                                 -1, &f_sub,
                                 Gdiplus::RectF(static_cast<float>(list_rc_.left + 12), static_cast<float>(list_rc_.top + 12),
                                                static_cast<float>(list_rc_.right - list_rc_.left - 24),
                                                static_cast<float>(list_rc_.bottom - list_rc_.top - 24)),
                                 &sf_c, &br_dim);
                } else {
                    int cy = list_rc_.top + 8 - scroll_y_;
                    int cw = (list_rc_.right - list_rc_.left) - 18;
                    for (size_t i = 0; i < clips_.size(); ++i) {
                        RECT cr{list_rc_.left + 8, cy, list_rc_.left + 8 + cw, cy + 70};
                        clip_card_rects_[i] = cr;
                        if (cr.bottom >= list_rc_.top && cr.top <= list_rc_.bottom) {
                            bool sel = (static_cast<int>(i) == selected_idx_);
                            bool hov = (static_cast<int>(i) == hover_clip_idx_);
                            Gdiplus::GraphicsPath cp;
                            add_round_rect(cp, static_cast<float>(cr.left), static_cast<float>(cr.top),
                                           static_cast<float>(cr.right - cr.left), static_cast<float>(cr.bottom - cr.top), 6.0f);
                            Gdiplus::SolidBrush cbg(sel ? Gdiplus::Color(255, 26, 33, 52)
                                                        : (hov ? Gdiplus::Color(255, 21, 26, 42)
                                                               : Gdiplus::Color(255, 16, 20, 32)));
                            g.FillPath(&cbg, &cp);
                            Gdiplus::Pen cbdr(sel ? c_accent
                                                  : (hov ? c_cyan : Gdiplus::Color(55, 0, 240, 255)),
                                              sel ? 1.8f : 1.0f);
                            g.DrawPath(&cbdr, &cp);

                            // Left neon bar for selected clip
                            if (sel) {
                                Gdiplus::SolidBrush bar(c_cyan);
                                g.FillRectangle(&bar, cr.left + 2, cr.top + 8, 3, (cr.bottom - cr.top) - 16);
                            }

                            std::wstring cname = utf8_to_wide(clips_[i].value("name", std::string("clip")));
                            std::wstring cmeta = utf8_to_wide(clips_[i].value("size_human", std::string("")) +
                                                              "  •  " + clips_[i].value("mtime_str", std::string("")));
                            Gdiplus::StringFormat sf_el;
                            sf_el.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
                            sf_el.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
                            g.DrawString(cname.c_str(), -1, &f_card,
                                         Gdiplus::RectF(static_cast<float>(cr.left + 12), static_cast<float>(cr.top + 10),
                                                        static_cast<float>(cw - 20), 22.0f),
                                         &sf_el, sel ? &br_accent : &br_white);
                            g.DrawString(cmeta.c_str(), -1, &f_sub,
                                         Gdiplus::RectF(static_cast<float>(cr.left + 12), static_cast<float>(cr.top + 38),
                                                        static_cast<float>(cw - 20), 20.0f),
                                         &sf_el, &br_dim);
                        }
                        cy += 78;
                    }
                }
                g.ResetClip();
            }

            // Video Viewport Frame
            {
                Gdiplus::SolidBrush vbg(Gdiplus::Color(255, 5, 6, 10));
                g.FillRectangle(&vbg, static_cast<INT>(video_rc_.left), static_cast<INT>(video_rc_.top),
                                static_cast<INT>(video_rc_.right - video_rc_.left),
                                static_cast<INT>(video_rc_.bottom - video_rc_.top));
                Gdiplus::Pen vpen(c_cyan, 1.5f);
                g.DrawRectangle(&vpen, static_cast<INT>(video_rc_.left - 1), static_cast<INT>(video_rc_.top - 1),
                                static_cast<INT>(video_rc_.right - video_rc_.left + 2),
                                static_cast<INT>(video_rc_.bottom - video_rc_.top + 2));

                // Cyberpunk corner accent ticks
                Gdiplus::Pen apen(c_accent, 2.5f);
                INT vl = static_cast<INT>(video_rc_.left), vt = static_cast<INT>(video_rc_.top);
                INT vr = static_cast<INT>(video_rc_.right), vb = static_cast<INT>(video_rc_.bottom);
                g.DrawLine(&apen, vl - 2, vt - 2, vl + 22, vt - 2);
                g.DrawLine(&apen, vl - 2, vt - 2, vl - 2, vt + 22);
                g.DrawLine(&apen, vr + 2, vb + 2, vr - 22, vb + 2);
                g.DrawLine(&apen, vr + 2, vb + 2, vr + 2, vb - 22);

                if (!has_frame_) {
                    Gdiplus::StringFormat sf_c;
                    sf_c.SetAlignment(Gdiplus::StringAlignmentCenter);
                    sf_c.SetLineAlignment(Gdiplus::StringAlignmentCenter);
                    g.DrawString(L"SELECT A CLIP TO PLAY VIA UNIVERSAL IN-PROCESS LIBAV* DECODER",
                                 -1, &f_card,
                                 Gdiplus::RectF(static_cast<float>(video_rc_.left), static_cast<float>(video_rc_.top),
                                                static_cast<float>(video_rc_.right - video_rc_.left),
                                                static_cast<float>(video_rc_.bottom - video_rc_.top)),
                                 &sf_c, &br_dim);
                }
            }

            // Interactive Glowing Seek Bar
            {
                int sx = seek_rc_.left, sy = seek_rc_.top + 5;
                int sw = seek_rc_.right - seek_rc_.left;
                Gdiplus::GraphicsPath tp;
                add_round_rect(tp, static_cast<float>(sx), static_cast<float>(sy), static_cast<float>(sw), 8.0f, 4.0f);
                Gdiplus::SolidBrush tbg(Gdiplus::Color(255, 24, 30, 46));
                g.FillPath(&tbg, &tp);

                double frac = (total_sec_ > 0.01) ? std::clamp(cur_sec_ / total_sec_, 0.0, 1.0) : 0.0;
                int fw = static_cast<int>(sw * frac);
                if (fw > 2) {
                    Gdiplus::GraphicsPath fp;
                    add_round_rect(fp, static_cast<float>(sx), static_cast<float>(sy), static_cast<float>(fw), 8.0f, 4.0f);
                    Gdiplus::LinearGradientBrush fbr(Gdiplus::Point(sx, sy), Gdiplus::Point(sx + std::max(4, fw), sy), c_cyan, c_accent);
                    g.FillPath(&fbr, &fp);
                }
                g.FillEllipse(&br_accent, sx + fw - 7, sy - 3, 14, 14);
                Gdiplus::Pen thumb_pen(c_cyan, 1.5f);
                g.DrawEllipse(&thumb_pen, sx + fw - 7, sy - 3, 14, 14);
            }

            // Timecode & Frame Telemetry (bounded cleanly between External and Delete buttons)
            {
                std::string ts = fmt_time(cur_sec_) + " / " + fmt_time(total_sec_) +
                                 "  •  F" + std::to_string(decoded_frames_.load());
                float tc_x = static_cast<float>(video_rc_.left + 292);
                float tc_w = std::max(40.0f, static_cast<float>(video_rc_.right - 92) - tc_x);
                Gdiplus::StringFormat sf_tc;
                sf_tc.SetAlignment(Gdiplus::StringAlignmentCenter);
                sf_tc.SetLineAlignment(Gdiplus::StringAlignmentCenter);
                sf_tc.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
                sf_tc.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
                g.DrawString(utf8_to_wide(ts).c_str(), -1, &f_mono,
                             Gdiplus::RectF(tc_x, static_cast<float>(seek_rc_.bottom + 16), tc_w, 36.0f),
                             &sf_tc, &br_white);
            }

            // Render All Glossy Cyberpunk Buttons
            Gdiplus::StringFormat sf_btn;
            sf_btn.SetAlignment(Gdiplus::StringAlignmentCenter);
            sf_btn.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            for (const auto& b : buttons_) {
                bool hov = (b.id == hover_btn_);
                float bx = static_cast<float>(b.rc.left), by = static_cast<float>(b.rc.top);
                float bw = static_cast<float>(b.rc.right - b.rc.left), bh = static_cast<float>(b.rc.bottom - b.rc.top);
                Gdiplus::GraphicsPath bp;
                add_round_rect(bp, bx, by, bw, bh, 5.0f);

                if (b.accent || b.active) {
                    Gdiplus::LinearGradientBrush gb(Gdiplus::Point(b.rc.left, b.rc.top), Gdiplus::Point(b.rc.left, b.rc.bottom),
                                                    c_accent, Gdiplus::Color(255, 210, 194, 0));
                    g.FillPath(&gb, &bp);
                    Gdiplus::Pen pen(hov ? Gdiplus::Color(255, 255, 255, 255) : c_accent, 1.2f);
                    g.DrawPath(&pen, &bp);
                    g.DrawString(b.label.c_str(), -1, &f_btn, Gdiplus::RectF(bx, by, bw, bh), &sf_btn, &br_dark);
                } else if (b.danger) {
                    Gdiplus::LinearGradientBrush gb(Gdiplus::Point(b.rc.left, b.rc.top), Gdiplus::Point(b.rc.left, b.rc.bottom),
                                                    hov ? Gdiplus::Color(255, 255, 36, 86) : Gdiplus::Color(255, 220, 14, 62),
                                                    Gdiplus::Color(255, 160, 0, 38));
                    g.FillPath(&gb, &bp);
                    Gdiplus::Pen pen(hov ? Gdiplus::Color(255, 255, 140, 170) : c_crim, 1.2f);
                    g.DrawPath(&pen, &bp);
                    g.DrawString(b.label.c_str(), -1, &f_btn, Gdiplus::RectF(bx, by, bw, bh), &sf_btn, &br_white);
                } else {
                    Gdiplus::LinearGradientBrush gb(Gdiplus::Point(b.rc.left, b.rc.top), Gdiplus::Point(b.rc.left, b.rc.bottom),
                                                    hov ? Gdiplus::Color(255, 36, 44, 68) : Gdiplus::Color(255, 24, 30, 48),
                                                    Gdiplus::Color(255, 14, 18, 30));
                    g.FillPath(&gb, &bp);
                    Gdiplus::Pen pen(hov ? c_cyan : Gdiplus::Color(115, c_cyan.GetR(), c_cyan.GetG(), c_cyan.GetB()), 1.1f);
                    g.DrawPath(&pen, &bp);
                    g.DrawString(b.label.c_str(), -1, &f_btn, Gdiplus::RectF(bx, by, bw, bh), &sf_btn, &br_white);
                }
            }
        }

        if (icon_big_) {
            DrawIconEx(mem, 16, 15, icon_big_, 32, 32, 0, nullptr, DI_NORMAL);
        }

        // Blit decoded BGR24 frame cleanly via StretchDIBits
        {
            std::lock_guard<std::mutex> lk(frame_mu_);
            if (has_frame_ && frame_bgr_.size() == FRAME_BYTES) {
                BITMAPINFO bmi{};
                bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                bmi.bmiHeader.biWidth = VID_W;
                bmi.bmiHeader.biHeight = -VID_H;
                bmi.bmiHeader.biPlanes = 1;
                bmi.bmiHeader.biBitCount = 24;
                bmi.bmiHeader.biCompression = BI_RGB;
                SetStretchBltMode(mem, HALFTONE);
                StretchDIBits(mem,
                              video_rc_.left, video_rc_.top,
                              video_rc_.right - video_rc_.left,
                              video_rc_.bottom - video_rc_.top,
                              0, 0, VID_W, VID_H,
                              frame_bgr_.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
            }
        }

        BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old_bmp);
        DeleteObject(bmp);
        DeleteDC(mem);
    }

    void handle_button_click(BtnId id) {
        log_hub().log("TRACE", "dashboard", "Dashboard button clicked: id=" + std::to_string(static_cast<int>(id)));
        switch (id) {
            case BTN_SORT_NEWEST:  sort_mode_ = "newest";  refresh_clips(false); break;
            case BTN_SORT_OLDEST:  sort_mode_ = "oldest";  refresh_clips(false); break;
            case BTN_SORT_LARGEST: sort_mode_ = "largest"; refresh_clips(false); break;
            case BTN_REFRESH:      refresh_clips(false); break;
            case BTN_OPEN_DIR:     open_path(resolve_clip_dir(cfg_)); break;
            case BTN_CLOSE:        close_and_stop(); break;
            case BTN_PLAY_PAUSE: {
                if (!current_clip_path_.empty()) {
                    if (playing_.load()) {
                        playing_.store(false);
                        log_hub().log("INFO", "dashboard", "Paused clip playback");
                    } else if (dec_th_.joinable()) {
                        playing_.store(true);
                        log_hub().log("INFO", "dashboard", "Resumed clip playback");
                    } else {
                        start_playback(current_clip_path_, 0.0);
                    }
                    RECT rc{}; GetClientRect(hwnd_, &rc);
                    layout(rc.right - rc.left, rc.bottom - rc.top);
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
                break;
            }
            case BTN_RESTART:
                if (!current_clip_path_.empty()) start_playback(current_clip_path_, 0.0);
                break;
            case BTN_OPEN_EXT:
                if (!current_clip_path_.empty()) open_path(current_clip_path_);
                break;
            case BTN_DELETE: {
                if (selected_idx_ >= 0 && selected_idx_ < static_cast<int>(clips_.size())) {
                    std::string del_path = clips_[selected_idx_].value("path", std::string(""));
                    log_hub().log("INFO", "dashboard", "Deleting clip: " + del_path);
                    stop_decoder();
                    std::error_code ec;
                    std::filesystem::remove(del_path, ec);
                    refresh_clips(false);
                }
                break;
            }
            default: break;
        }
    }

    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        NativeDashboardWindow* self = reinterpret_cast<NativeDashboardWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            self = reinterpret_cast<NativeDashboardWindow*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            return TRUE;
        }
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

        switch (msg) {
            case WM_SIZE:
                self->layout(LOWORD(lp), HIWORD(lp));
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT: {
                PAINTSTRUCT ps{};
                HDC hdc = BeginPaint(hwnd, &ps);
                RECT rc{};
                GetClientRect(hwnd, &rc);
                self->paint(hdc, rc.right - rc.left, rc.bottom - rc.top);
                EndPaint(hwnd, &ps);
                return 0;
            }
            case WM_WIR_DASH_FRAME: {
                if (wp == 1) {
                    RECT rc{}; GetClientRect(hwnd, &rc);
                    self->layout(rc.right - rc.left, rc.bottom - rc.top);
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            case WM_MOUSEMOVE: {
                POINT pt{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
                BtnId nh = BTN_NONE;
                for (const auto& b : self->buttons_) {
                    if (PtInRect(&b.rc, pt)) { nh = b.id; break; }
                }
                int nc = -1;
                if (PtInRect(&self->list_rc_, pt)) {
                    for (size_t i = 0; i < self->clip_card_rects_.size(); ++i) {
                        if (PtInRect(&self->clip_card_rects_[i], pt)) { nc = static_cast<int>(i); break; }
                    }
                }
                if (nh != self->hover_btn_ || nc != self->hover_clip_idx_) {
                    self->hover_btn_ = nh;
                    self->hover_clip_idx_ = nc;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            case WM_MOUSEWHEEL: {
                int delta = GET_WHEEL_DELTA_WPARAM(wp);
                self->scroll_y_ = std::clamp(self->scroll_y_ - (delta / 2), 0, self->max_scroll_y_);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            case WM_LBUTTONDOWN: {
                POINT pt{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
                for (const auto& b : self->buttons_) {
                    if (PtInRect(&b.rc, pt)) {
                        self->handle_button_click(b.id);
                        return 0;
                    }
                }
                if (PtInRect(&self->seek_rc_, pt) && self->total_sec_ > 0.1 && !self->current_clip_path_.empty()) {
                    double frac = static_cast<double>(pt.x - self->seek_rc_.left) /
                                  std::max(1L, self->seek_rc_.right - self->seek_rc_.left);
                    self->start_playback(self->current_clip_path_, std::clamp(frac, 0.0, 0.98) * self->total_sec_);
                    return 0;
                }
                if (PtInRect(&self->list_rc_, pt)) {
                    for (size_t i = 0; i < self->clip_card_rects_.size(); ++i) {
                        if (PtInRect(&self->clip_card_rects_[i], pt)) {
                            self->selected_idx_ = static_cast<int>(i);
                            self->start_playback(self->clips_[i].value("path", std::string("")), 0.0);
                            return 0;
                        }
                    }
                }
                return 0;
            }
            case WM_KEYDOWN: {
                if (wp == VK_ESCAPE) { self->close_and_stop(); return 0; }
                if (wp == VK_SPACE)  { self->handle_button_click(BTN_PLAY_PAUSE); return 0; }
                if (wp == VK_UP && self->selected_idx_ > 0) {
                    self->selected_idx_--;
                    self->start_playback(self->clips_[self->selected_idx_].value("path", std::string("")), 0.0);
                    return 0;
                }
                if (wp == VK_DOWN && self->selected_idx_ + 1 < static_cast<int>(self->clips_.size())) {
                    self->selected_idx_++;
                    self->start_playback(self->clips_[self->selected_idx_].value("path", std::string("")), 0.0);
                    return 0;
                }
                break;
            }
            case WM_CLOSE:
                self->close_and_stop();
                return 0;
            case WM_DESTROY:
                self->stop_decoder();
                self->hwnd_ = nullptr;
                return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
#endif

public:
    ~NativeDashboardWindow() {
#ifdef _WIN32
        stop_decoder();
        if (hwnd_ && IsWindow(hwnd_)) DestroyWindow(hwnd_);
        if (icon_big_) DestroyIcon(icon_big_);
        if (icon_small_) DestroyIcon(icon_small_);
#endif
    }

    void open(const nlohmann::json& cfg, const ResolvedTools& tools, bool focus_safe_overlay = false) {
#ifdef _WIN32
        log_hub().log("INFO", "dashboard", "NativeDashboardWindow::open() invoked (focus_safe=" +
                      std::string(focus_safe_overlay ? "true" : "false") + ")");
        cfg_ = cfg;
        ffmpeg_bin_ = tools.ffmpeg;
        ffprobe_bin_ = tools.ffprobe;
        sort_mode_ = cfg_.value("dashboard_sort", std::string("newest"));

        if (!hwnd_ || !IsWindow(hwnd_)) {
            static std::atomic<bool> reg{false};
            const wchar_t* cls = L"WIR_NativeDashboardWnd";
            if (!reg.exchange(true)) {
                WNDCLASSEXW wc{};
                wc.cbSize = sizeof(wc);
                wc.lpfnWndProc = wnd_proc;
                wc.hInstance = GetModuleHandleW(nullptr);
                wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
                wc.lpszClassName = cls;
                RegisterClassExW(&wc);
            }
            if (!icon_big_) icon_big_ = load_app_icon(32);
            if (!icon_small_) icon_small_ = load_app_icon(16);

            DWORD ex = focus_safe_overlay ? (WS_EX_NOACTIVATE | WS_EX_TOPMOST) : 0;
            int sw = GetSystemMetrics(SM_CXSCREEN);
            int sh = GetSystemMetrics(SM_CYSCREEN);
            int w = std::min(1180, std::max(860, sw - 80));
            int h = std::min(720, std::max(580, sh - 80));
            hwnd_ = CreateWindowExW(ex, cls, L"Windows Instant Replay v9.1.0 — Clips Dashboard & Universal Player",
                                    WS_OVERLAPPEDWINDOW, (sw - w) / 2, (sh - h) / 2, w, h,
                                    nullptr, nullptr, GetModuleHandleW(nullptr), this);
            if (!hwnd_) return;

            BOOL dark = TRUE;
            DwmSetWindowAttribute(hwnd_, 20, &dark, sizeof(dark));
            SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon_big_));
            SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon_small_));
        }

        refresh_clips(true);
        ShowWindow(hwnd_, focus_safe_overlay ? SW_SHOWNOACTIVATE : SW_SHOWNORMAL);
        if (!focus_safe_overlay) SetForegroundWindow(hwnd_);
        UpdateWindow(hwnd_);
#endif
    }

    HWND hwnd() const {
#ifdef _WIN32
        return hwnd_;
#else
        return nullptr;
#endif
    }

    int decoded_frame_count() const {
#ifdef _WIN32
        return decoded_frames_.load();
#else
        return 0;
#endif
    }

    void close_and_stop() {
#ifdef _WIN32
        log_hub().log("TRACE", "dashboard", "NativeDashboardWindow::close_and_stop()");
        stop_decoder();
        if (hwnd_ && IsWindow(hwnd_)) ShowWindow(hwnd_, SW_HIDE);
#endif
    }
};

} // namespace wir
