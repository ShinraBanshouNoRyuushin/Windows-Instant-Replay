#pragma once
/**
 * Native Windows Desktop Dashboard & Universal FFmpeg Video Player Window.
 *
 * - Real native Win32 desktop window (supports optional WS_EX_NOACTIVATE overlay mode
 *   when opened over a fullscreen game, or normal interactive desktop mode).
 * - Decodes ANY codec/container supported by FFmpeg (H.264, HEVC, AV1, VP9, ProRes,
 *   FFV1, s302m, FLAC, PCM) via piped raw BGR24 frames blitted with StretchDIBits
 *   into a double-buffered GDI+ Cyberpunk canvas (zero Frame-1 freeze).
 * - Full clip browser: list, refresh, open in Explorer, delete, Play/Pause, Restart,
 *   interactive progress/seek bar, live timestamp and decoded frame counter.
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
#include <uxtheme.h>
#include <windows.h>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>
#endif

namespace wir {

inline constexpr UINT WM_WIR_DASH_FRAME = WM_APP + 210;

class NativeDashboardWindow {
#ifdef _WIN32
    static constexpr int VID_W = 640;
    static constexpr int VID_H = 360;
    static constexpr int VID_FPS = 30;
    static constexpr size_t FRAME_BYTES = static_cast<size_t>(VID_W) * VID_H * 3;

    enum CtrlId : int {
        ID_CLIP_LIST = 5101,
        ID_BTN_REFRESH = 5102,
        ID_BTN_OPEN_DIR = 5103,
        ID_BTN_DELETE = 5104,
        ID_BTN_PLAY_PAUSE = 5105,
        ID_BTN_RESTART = 5106
    };

    HWND hwnd_{nullptr};
    HWND list_hwnd_{nullptr};
    HWND btn_refresh_{nullptr};
    HWND btn_open_{nullptr};
    HWND btn_delete_{nullptr};
    HWND btn_play_{nullptr};
    HWND btn_restart_{nullptr};

    HICON icon_big_{nullptr};
    HICON icon_small_{nullptr};
    HFONT font_ui_{nullptr};
    HFONT font_bold_{nullptr};
    HFONT font_mono_{nullptr};
    HBRUSH br_panel_{nullptr};

    nlohmann::json cfg_;
    std::string ffmpeg_bin_;
    std::string ffprobe_bin_;
    std::vector<nlohmann::json> clips_;
    int selected_idx_{-1};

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
    HANDLE dec_proc_{nullptr};
    std::mutex proc_mu_;

    RECT video_rc_{};
    RECT seek_rc_{};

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

    void stop_decoder() {
        stop_dec_.store(true);
        playing_.store(false);
        {
            std::lock_guard<std::mutex> lk(proc_mu_);
            if (dec_proc_) {
                TerminateProcess(dec_proc_, 0);
            }
        }
        if (dec_th_.joinable()) dec_th_.join();
        {
            std::lock_guard<std::mutex> lk(proc_mu_);
            if (dec_proc_) {
                CloseHandle(dec_proc_);
                dec_proc_ = nullptr;
            }
        }
    }

    void start_playback(const std::string& path, double start_sec = 0.0) {
        stop_decoder();
        if (path.empty() || ffmpeg_bin_.empty()) return;

        current_clip_path_ = path;
        current_clip_name_ = std::filesystem::path(path).filename().string();
        if (!ffprobe_bin_.empty()) {
            double d = probe_duration_seconds(ffprobe_bin_, path);
            if (d > 0.0) total_sec_ = d;
        }
        cur_sec_ = start_sec;
        decoded_frames_.store(static_cast<int>(start_sec * VID_FPS));
        stop_dec_.store(false);
        playing_.store(true);
        if (btn_play_) SetWindowTextW(btn_play_, L"Pause");

        std::string ffm = ffmpeg_bin_;
        dec_th_ = std::thread([this, ffm, path, start_sec]() {
#ifdef WIR_HAS_LIBAV
            (void)ffm;
            libav_decode_video_loop(path, start_sec, VID_W, VID_H, VID_FPS, stop_dec_, playing_,
                [this](std::vector<uint8_t>&& bgr, double pts_s) {
                    {
                        std::lock_guard<std::mutex> lk(frame_mu_);
                        frame_bgr_ = std::move(bgr);
                        has_frame_ = true;
                    }
                    int f = decoded_frames_.fetch_add(1) + 1;
                    cur_sec_ = (pts_s > 0.0) ? pts_s : (static_cast<double>(f) / VID_FPS);
                    if (hwnd_) if (IsWindow(hwnd_)) PostMessageW(hwnd_, WM_WIR_DASH_FRAME, 0, 0);
                });
            playing_.store(false);
            if (hwnd_) if (IsWindow(hwnd_)) PostMessageW(hwnd_, WM_WIR_DASH_FRAME, 1, 0);
            return;
#endif
            char ss_buf[32];
            std::snprintf(ss_buf, sizeof(ss_buf), "%.3f", std::max(0.0, start_sec));
            std::string cmd = "\"" + ffm + "\" -hide_banner -loglevel error -ss " + ss_buf +
                              " -i \"" + path + "\" -vf \"scale=" + std::to_string(VID_W) + ":" + std::to_string(VID_H) +
                              ":force_original_aspect_ratio=decrease,pad=" + std::to_string(VID_W) + ":" + std::to_string(VID_H) +
                              ":(ow-iw)/2:(oh-ih)/2:color=#0a0b10\" -r " + std::to_string(VID_FPS) +
                              " -f rawvideo -pix_fmt bgr24 pipe:1";

            SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
            HANDLE hRead = nullptr, hWrite = nullptr;
            if (!CreatePipe(&hRead, &hWrite, &sa, static_cast<DWORD>(FRAME_BYTES * 2))) return;
            SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

            STARTUPINFOW si{};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
            si.hStdOutput = hWrite;
            si.hStdError = GetStdHandle(STD_ERROR_HANDLE);

            PROCESS_INFORMATION pi{};
            std::wstring wcmd = utf8_to_wide(cmd);
            BOOL ok = CreateProcessW(nullptr, wcmd.data(), nullptr, nullptr, TRUE,
                                     CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
            CloseHandle(hWrite);
            if (!ok) {
                CloseHandle(hRead);
                return;
            }
            {
                std::lock_guard<std::mutex> lk(proc_mu_);
                dec_proc_ = pi.hProcess;
            }
            CloseHandle(pi.hThread);

            std::vector<uint8_t> buf(FRAME_BYTES);
            const auto frame_period = std::chrono::microseconds(1000000 / VID_FPS);
            auto next_tick = std::chrono::steady_clock::now();

            while (!stop_dec_.load()) {
                if (!playing_.load()) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(30));
                    next_tick = std::chrono::steady_clock::now();
                    continue;
                }
                size_t got = 0;
                while (got < FRAME_BYTES && !stop_dec_.load()) {
                    DWORD n = 0;
                    if (!ReadFile(hRead, buf.data() + got, static_cast<DWORD>(FRAME_BYTES - got), &n, nullptr) || n == 0) {
                        got = 0;
                        break;
                    }
                    got += n;
                }
                if (got < FRAME_BYTES) break;

                {
                    std::lock_guard<std::mutex> lk(frame_mu_);
                    frame_bgr_ = buf;
                    has_frame_ = true;
                }
                int f = decoded_frames_.fetch_add(1) + 1;
                cur_sec_ = static_cast<double>(f) / static_cast<double>(VID_FPS);
                if (total_sec_ < cur_sec_) total_sec_ = cur_sec_;

                if (hwnd_ && IsWindow(hwnd_)) {
                    PostMessageW(hwnd_, WM_WIR_DASH_FRAME, 0, 0);
                }

                next_tick += frame_period;
                auto now = std::chrono::steady_clock::now();
                if (next_tick > now) {
                    std::this_thread::sleep_until(next_tick);
                } else {
                    next_tick = now;
                }
            }

            CloseHandle(hRead);
            {
                std::lock_guard<std::mutex> lk(proc_mu_);
                if (dec_proc_) {
                    TerminateProcess(dec_proc_, 0);
                    WaitForSingleObject(dec_proc_, 800);
                    CloseHandle(dec_proc_);
                    dec_proc_ = nullptr;
                }
            }
            playing_.store(false);
            if (hwnd_ && IsWindow(hwnd_)) {
                PostMessageW(hwnd_, WM_WIR_DASH_FRAME, 1, 0);
            }
        });
    }

    void refresh_clips(bool autoplay_first = false) {
        if (!list_hwnd_) return;
        SendMessageW(list_hwnd_, LB_RESETCONTENT, 0, 0);
        clips_.clear();
        auto arr = list_clips_json(resolve_clip_dir(cfg_), cfg_.value("dashboard_sort", std::string("newest")));
        for (const auto& c : arr) {
            clips_.push_back(c);
            std::string label = c.value("name", std::string("clip")) + "  (" + c.value("size_human", std::string("")) + ")";
            SendMessageW(list_hwnd_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(utf8_to_wide(label).c_str()));
        }
        if (!clips_.empty()) {
            selected_idx_ = 0;
            SendMessageW(list_hwnd_, LB_SETCURSEL, 0, 0);
            if (autoplay_first) {
                start_playback(clips_[0].value("path", std::string("")), 0.0);
            }
        } else {
            selected_idx_ = -1;
        }
        if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void layout(int w, int h) {
        int left_w = 320;
        int pad = 16;
        int top_y = 64;
        if (list_hwnd_) MoveWindow(list_hwnd_, pad, top_y, left_w, std::max(100, h - top_y - 58), TRUE);
        int by = h - 46;
        if (btn_refresh_) MoveWindow(btn_refresh_, pad, by, 98, 32, TRUE);
        if (btn_open_)    MoveWindow(btn_open_, pad + 106, by, 108, 32, TRUE);
        if (btn_delete_)  MoveWindow(btn_delete_, pad + 222, by, 98, 32, TRUE);

        int rx = left_w + pad * 2;
        int rw = std::max(320, w - rx - pad);
        int vh = std::max(200, h - top_y - 104);
        video_rc_ = {rx, top_y, rx + rw, top_y + vh};
        seek_rc_  = {rx, video_rc_.bottom + 14, rx + rw, video_rc_.bottom + 28};

        int ty = seek_rc_.bottom + 14;
        if (btn_play_)    MoveWindow(btn_play_, rx, ty, 110, 34, TRUE);
        if (btn_restart_) MoveWindow(btn_restart_, rx + 120, ty, 100, 34, TRUE);
    }

    void paint(HDC hdc, int w, int h) {
        HDC mem = CreateCompatibleDC(hdc);
        HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
        HGDIOBJ old_bmp = SelectObject(mem, bmp);

        {
            Gdiplus::Graphics g(mem);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

            // Night City canvas
            Gdiplus::SolidBrush bg(Gdiplus::Color(255, 10, 11, 16));
            g.FillRectangle(&bg, 0, 0, w, h);

            // Header bar
            Gdiplus::SolidBrush hdr(Gdiplus::Color(255, 17, 19, 28));
            g.FillRectangle(&hdr, 0, 0, w, 52);
            Gdiplus::Pen cyan_pen(Gdiplus::Color(255, 0, 240, 255), 1.5f);
            g.DrawLine(&cyan_pen, 0, 52, w, 52);

            Gdiplus::FontFamily ff(L"Segoe UI");
            Gdiplus::Font f_title(&ff, 13.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
            Gdiplus::Font f_sub(&ff, 9.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
            Gdiplus::SolidBrush yellow_br(Gdiplus::Color(255, 252, 238, 10));
            Gdiplus::SolidBrush cyan_br(Gdiplus::Color(255, 0, 240, 255));
            Gdiplus::SolidBrush muted_br(Gdiplus::Color(255, 136, 153, 176));
            Gdiplus::SolidBrush white_br(Gdiplus::Color(255, 242, 245, 250));

            g.DrawString(L"DASHBOARD // UNIVERSAL PLAYER", -1, &f_title, Gdiplus::PointF(54.0f, 14.0f), &yellow_br);

            std::wstring clip_info = current_clip_name_.empty()
                ? L"Select a clip to play via Universal FFmpeg Decoder"
                : utf8_to_wide(current_clip_name_);
            Gdiplus::StringFormat sf_clip;
            sf_clip.SetAlignment(Gdiplus::StringAlignmentFar);
            sf_clip.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
            sf_clip.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
            g.DrawString(clip_info.c_str(), -1, &f_sub,
                         Gdiplus::RectF(370.0f, 18.0f, static_cast<float>(std::max(140, w - 386)), 22.0f),
                         &sf_clip, &cyan_br);

            // Video frame border
            Gdiplus::SolidBrush vbg(Gdiplus::Color(255, 6, 7, 11));
            g.FillRectangle(&vbg, static_cast<INT>(video_rc_.left), static_cast<INT>(video_rc_.top),
                            static_cast<INT>(video_rc_.right - video_rc_.left), static_cast<INT>(video_rc_.bottom - video_rc_.top));
            g.DrawRectangle(&cyan_pen, static_cast<INT>(video_rc_.left - 1), static_cast<INT>(video_rc_.top - 1),
                            static_cast<INT>((video_rc_.right - video_rc_.left) + 2), static_cast<INT>((video_rc_.bottom - video_rc_.top) + 2));

            // Seek bar
            Gdiplus::SolidBrush track_br(Gdiplus::Color(255, 28, 33, 48));
            g.FillRectangle(&track_br, static_cast<INT>(seek_rc_.left), static_cast<INT>(seek_rc_.top + 3),
                            static_cast<INT>(seek_rc_.right - seek_rc_.left), 8);
            double frac = (total_sec_ > 0.01) ? std::clamp(cur_sec_ / total_sec_, 0.0, 1.0) : 0.0;
            int fill_w = static_cast<int>((seek_rc_.right - seek_rc_.left) * frac);
            Gdiplus::SolidBrush fill_br(Gdiplus::Color(255, 252, 238, 10));
            if (fill_w > 0) g.FillRectangle(&fill_br, static_cast<INT>(seek_rc_.left), static_cast<INT>(seek_rc_.top + 3), fill_w, 8);
            g.FillEllipse(&cyan_br, static_cast<INT>(seek_rc_.left + fill_w - 6), static_cast<INT>(seek_rc_.top + 1), 12, 12);

            // Live timestamp & frame badge
            std::string ts = fmt_time(cur_sec_) + " / " + fmt_time(total_sec_) +
                             "   |   Frame " + std::to_string(decoded_frames_.load()) +
                             (playing_.load() ? "   [PLAYING]" : "   [PAUSED]");
            Gdiplus::FontFamily mono(L"Consolas");
            Gdiplus::Font f_mono(&mono, 10.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
            g.DrawString(utf8_to_wide(ts).c_str(), -1, &f_mono,
                         Gdiplus::PointF(static_cast<float>(video_rc_.left + 236), static_cast<float>(seek_rc_.bottom + 20)),
                         &white_br);

            if (!has_frame_) {
                g.DrawString(L"NO ACTIVE VIDEO FRAME — Record & Save a Clip to Preview", -1, &f_sub,
                             Gdiplus::PointF(static_cast<float>(video_rc_.left + 40),
                                             static_cast<float>((video_rc_.top + video_rc_.bottom) / 2 - 10)),
                             &muted_br);
            }
        }

        if (icon_big_) {
            DrawIconEx(mem, 14, 10, icon_big_, 32, 32, 0, nullptr, DI_NORMAL);
        }

        // Blit decoded BGR24 frame cleanly via StretchDIBits
        {
            std::lock_guard<std::mutex> lk(frame_mu_);
            if (has_frame_ && frame_bgr_.size() == FRAME_BYTES) {
                BITMAPINFO bmi{};
                bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                bmi.bmiHeader.biWidth = VID_W;
                bmi.bmiHeader.biHeight = -VID_H; // top-down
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
            case WM_WIR_DASH_FRAME:
                if (wp == 1 && self->btn_play_) {
                    SetWindowTextW(self->btn_play_, L"Play");
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            case WM_LBUTTONDOWN: {
                POINT pt{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
                if (PtInRect(&self->seek_rc_, pt) && self->total_sec_ > 0.1 && !self->current_clip_path_.empty()) {
                    double frac = static_cast<double>(pt.x - self->seek_rc_.left) /
                                  std::max(1L, self->seek_rc_.right - self->seek_rc_.left);
                    self->start_playback(self->current_clip_path_, std::clamp(frac, 0.0, 0.98) * self->total_sec_);
                }
                return 0;
            }
            case WM_CTLCOLORLISTBOX: {
                HDC hdc = reinterpret_cast<HDC>(wp);
                SetTextColor(hdc, RGB(242, 245, 250));
                SetBkColor(hdc, RGB(17, 19, 28));
                return reinterpret_cast<LRESULT>(self->br_panel_);
            }
            case WM_COMMAND: {
                int id = LOWORD(wp);
                int code = HIWORD(wp);
                if (id == ID_CLIP_LIST && code == LBN_SELCHANGE) {
                    int idx = static_cast<int>(SendMessageW(self->list_hwnd_, LB_GETCURSEL, 0, 0));
                    if (idx >= 0 && idx < static_cast<int>(self->clips_.size())) {
                        self->selected_idx_ = idx;
                        self->start_playback(self->clips_[idx].value("path", std::string("")), 0.0);
                    }
                } else if (id == ID_BTN_REFRESH) {
                    self->refresh_clips(false);
                } else if (id == ID_BTN_OPEN_DIR) {
                    open_path(resolve_clip_dir(self->cfg_));
                } else if (id == ID_BTN_DELETE) {
                    if (self->selected_idx_ >= 0 && self->selected_idx_ < static_cast<int>(self->clips_.size())) {
                        self->stop_decoder();
                        std::error_code ec;
                        std::filesystem::remove(self->clips_[self->selected_idx_].value("path", std::string("")), ec);
                        self->refresh_clips(false);
                    }
                } else if (id == ID_BTN_PLAY_PAUSE) {
                    if (!self->current_clip_path_.empty()) {
                        if (self->playing_.load()) {
                            self->playing_.store(false);
                            SetWindowTextW(self->btn_play_, L"Play");
                        } else if (self->dec_th_.joinable()) {
                            self->playing_.store(true);
                            SetWindowTextW(self->btn_play_, L"Pause");
                        } else {
                            self->start_playback(self->current_clip_path_, 0.0);
                        }
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                } else if (id == ID_BTN_RESTART) {
                    if (!self->current_clip_path_.empty()) {
                        self->start_playback(self->current_clip_path_, 0.0);
                    }
                }
                return 0;
            }
            case WM_CLOSE:
                self->stop_decoder();
                ShowWindow(hwnd, SW_HIDE);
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
        if (font_ui_) DeleteObject(font_ui_);
        if (font_bold_) DeleteObject(font_bold_);
        if (font_mono_) DeleteObject(font_mono_);
        if (br_panel_) DeleteObject(br_panel_);
#endif
    }

    void open(const nlohmann::json& cfg, const ResolvedTools& tools, bool focus_safe_overlay = false) {
#ifdef _WIN32
        cfg_ = cfg;
        ffmpeg_bin_ = tools.ffmpeg;
        ffprobe_bin_ = tools.ffprobe;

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
            if (!font_ui_) font_ui_ = CreateFontW(16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            if (!font_bold_) font_bold_ = CreateFontW(16, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            if (!br_panel_) br_panel_ = CreateSolidBrush(RGB(17, 19, 28));

            DWORD ex = focus_safe_overlay ? (WS_EX_NOACTIVATE | WS_EX_TOPMOST) : 0;
            int sw = GetSystemMetrics(SM_CXSCREEN);
            int sh = GetSystemMetrics(SM_CYSCREEN);
            int w = 1080, h = 680;
            hwnd_ = CreateWindowExW(ex, cls, L"Windows Instant Replay — Clip Dashboard & Universal Player",
                                    WS_OVERLAPPEDWINDOW, (sw - w) / 2, (sh - h) / 2, w, h,
                                    nullptr, nullptr, GetModuleHandleW(nullptr), this);
            if (!hwnd_) return;

            BOOL dark = TRUE;
            DwmSetWindowAttribute(hwnd_, 20, &dark, sizeof(dark));
            SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon_big_));
            SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon_small_));

            HINSTANCE hi = GetModuleHandleW(nullptr);
            list_hwnd_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
                                         WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
                                         0, 0, 100, 100, hwnd_, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_CLIP_LIST)), hi, nullptr);
            btn_refresh_ = CreateWindowW(L"BUTTON", L"Refresh", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                         0, 0, 80, 30, hwnd_, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_BTN_REFRESH)), hi, nullptr);
            btn_open_ = CreateWindowW(L"BUTTON", L"Open Folder", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                      0, 0, 90, 30, hwnd_, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_BTN_OPEN_DIR)), hi, nullptr);
            btn_delete_ = CreateWindowW(L"BUTTON", L"Delete", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                        0, 0, 80, 30, hwnd_, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_BTN_DELETE)), hi, nullptr);
            btn_play_ = CreateWindowW(L"BUTTON", L"Play / Pause", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                      0, 0, 100, 32, hwnd_, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_BTN_PLAY_PAUSE)), hi, nullptr);
            btn_restart_ = CreateWindowW(L"BUTTON", L"Restart", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                         0, 0, 90, 32, hwnd_, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_BTN_RESTART)), hi, nullptr);

            for (HWND c : {list_hwnd_, btn_refresh_, btn_open_, btn_delete_, btn_play_, btn_restart_}) {
                SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font_ui_), TRUE);
                SetWindowTheme(c, L"DarkMode_Explorer", nullptr);
            }

            RECT rc{};
            GetClientRect(hwnd_, &rc);
            layout(rc.right - rc.left, rc.bottom - rc.top);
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
        stop_decoder();
        if (hwnd_ && IsWindow(hwnd_)) ShowWindow(hwnd_, SW_HIDE);
#endif
    }
};

} // namespace wir
