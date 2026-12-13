#pragma once
/**
 * Native Win32 Focus-Safe Cyberpunk 2077 Overlays (GDI+ Anti-Aliased Edition).
 *
 * 1:1 Parity with pyir_overlays.py:
 *  - NativeClipToast: Clip Saved / Saving Clip pop-up with chamfered Cyberpunk 2077 2.5D HUD,
 *    live accent color, process badge, and icon.
 *  - show_toggle_popup(): Recording ON / OFF pop-up with toggle_popup_duration.
 *  - Uses WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED
 *    and answers WM_MOUSEACTIVATE with MA_NOACTIVATE so clicking it NEVER steals focus
 *    from a fullscreen game.
 *  - Full TRACE logging ("overlay shown: ...") matching pyir_overlays.py.
 */

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include "json.hpp"
#include "log.hpp"
#include "win_platform.hpp"

#ifdef _WIN32
#include <objidl.h>
#include <shellapi.h>
#include <windows.h>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>
#endif

namespace wir {

inline constexpr int WIR_IDI_APPICON = 101;

#ifdef _WIN32
inline COLORREF parse_hex_colorref(const std::string& hex, COLORREF fallback = RGB(252, 238, 10)) {
    if (hex.size() == 7 && hex[0] == '#') {
        try {
            unsigned int v = std::stoul(hex.substr(1), nullptr, 16);
            return RGB((v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF);
        } catch (...) {}
    }
    return fallback;
}

inline Gdiplus::Color colorref_to_gdip(COLORREF c, BYTE a = 255) {
    return Gdiplus::Color(a, GetRValue(c), GetGValue(c), GetBValue(c));
}

inline HICON load_app_icon(int size_px) {
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    HICON h = reinterpret_cast<HICON>(LoadImageW(
        hInst, MAKEINTRESOURCEW(WIR_IDI_APPICON), IMAGE_ICON, size_px, size_px, LR_DEFAULTCOLOR));
    if (!h) {
        h = LoadIconW(hInst, MAKEINTRESOURCEW(WIR_IDI_APPICON));
    }
    return h;
}
#endif

class NativeClipToast {
    std::atomic<bool> active_{false};
    std::mutex th_mu_;
    std::thread th_;

#ifdef _WIN32
    struct ToastParams {
        std::wstring title;
        std::wstring subtitle;
        std::wstring hud_tag = L"HUD // SAVED";
        COLORREF accent = RGB(252, 238, 10);
        COLORREF contour = RGB(0, 240, 255);
        COLORREF bg = RGB(14, 16, 24);
        BYTE alpha = 245;
        int corner_radius = 12;
        int x = 100;
        int y = 100;
        int w = 420;
        int h = 102;
        int duration_ms = 3500;
        bool scanlines = true;
        HICON icon = nullptr;
    };

    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_MOUSEACTIVATE) {
            return MA_NOACTIVATE;
        }
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        auto* p = reinterpret_cast<ToastParams*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_PAINT && p) {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            int w = rc.right - rc.left;
            int h = rc.bottom - rc.top;

            HDC mem = CreateCompatibleDC(hdc);
            HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
            HGDIOBJ old_bmp = SelectObject(mem, bmp);

            {
                Gdiplus::Graphics g(mem);
                g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

                Gdiplus::SolidBrush clear_br(Gdiplus::Color(255, 8, 10, 16));
                g.FillRectangle(&clear_br, 0, 0, w, h);

                const float cut = 14.0f;
                Gdiplus::PointF pts[6] = {
                    {2.0f, 2.0f},
                    {static_cast<float>(w) - cut - 2.0f, 2.0f},
                    {static_cast<float>(w) - 2.0f, cut + 2.0f},
                    {static_cast<float>(w) - 2.0f, static_cast<float>(h) - 2.0f},
                    {cut + 2.0f, static_cast<float>(h) - 2.0f},
                    {2.0f, static_cast<float>(h) - cut - 2.0f}
                };

                Gdiplus::LinearGradientBrush panel_br(
                    Gdiplus::Point(0, 0), Gdiplus::Point(w, h),
                    Gdiplus::Color(255, 19, 22, 36),
                    Gdiplus::Color(255, 10, 12, 20));
                g.FillPolygon(&panel_br, pts, 6);

                if (p->scanlines) {
                    Gdiplus::Pen scan_pen(Gdiplus::Color(18, 0, 240, 255), 1.0f);
                    for (int sy = 4; sy < h - 4; sy += 4) {
                        g.DrawLine(&scan_pen, 6, sy, w - 6, sy);
                    }
                }

                // Neon outer contour + glossy top highlight
                Gdiplus::Pen contour_pen(colorref_to_gdip(p->contour, 240), 2.0f);
                g.DrawPolygon(&contour_pen, pts, 6);
                Gdiplus::Pen top_gloss(Gdiplus::Color(55, 255, 255, 255), 1.0f);
                g.DrawLine(&top_gloss, 10.0f, 4.0f, static_cast<float>(w) - cut - 8.0f, 4.0f);

                // Left vertical accent energy bar
                Gdiplus::SolidBrush accent_br(colorref_to_gdip(p->accent, 255));
                g.FillRectangle(&accent_br, 5, 10, 5, h - 24);

                // Top-right HUD tag
                Gdiplus::FontFamily ff(L"Segoe UI");
                Gdiplus::Font f_tag(&ff, 8.2f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
                Gdiplus::SolidBrush cyan_br(colorref_to_gdip(p->contour, 225));
                Gdiplus::RectF rtag(static_cast<float>(w) - 148.0f, 10.0f, 132.0f, 18.0f);
                Gdiplus::StringFormat sfr;
                sfr.SetAlignment(Gdiplus::StringAlignmentFar);
                g.DrawString(p->hud_tag.c_str(), -1, &f_tag, rtag, &sfr, &cyan_br);

                // Title & subtitle
                Gdiplus::Font f_title(&ff, 10.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
                Gdiplus::Font f_sub(&ff, 9.2f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
                Gdiplus::SolidBrush title_br(colorref_to_gdip(p->accent, 255));
                Gdiplus::SolidBrush sub_br(Gdiplus::Color(255, 238, 242, 252));

                Gdiplus::RectF rt(64.0f, 16.0f, static_cast<float>(w) - 162.0f, 26.0f);
                Gdiplus::StringFormat sf;
                sf.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
                sf.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
                g.DrawString(p->title.c_str(), -1, &f_title, rt, &sf, &title_br);

                Gdiplus::RectF rs(64.0f, 46.0f, static_cast<float>(w) - 80.0f, static_cast<float>(h) - 54.0f);
                Gdiplus::StringFormat sf2;
                sf2.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
                g.DrawString(p->subtitle.c_str(), -1, &f_sub, rs, &sf2, &sub_br);
            }

            if (p->icon) {
                DrawIconEx(mem, 20, (h - 36) / 2, p->icon, 36, 36, 0, nullptr, DI_NORMAL);
            }

            BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old_bmp);
            DeleteObject(bmp);
            DeleteDC(mem);
            EndPaint(hwnd, &ps);
            return 0;
        }
        if (msg == WM_TIMER && wp == 1) {
            DestroyWindow(hwnd);
            return 0;
        }
        if (msg == WM_DESTROY) {
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    void launch_toast(ToastParams tp, const std::string& log_desc) {
        log_hub().log("TRACE", "overlay", "overlay shown: " + log_desc +
                      " pos=(" + std::to_string(tp.x) + "," + std::to_string(tp.y) +
                      ") dur=" + std::to_string(tp.duration_ms) + "ms");
        active_.store(true);
        th_ = std::thread([this, tp]() mutable {
            tp.icon = load_app_icon(36);
            static std::atomic<bool> registered{false};
            const wchar_t* cls = L"WIR_CyberpunkToastWnd";
            if (!registered.exchange(true)) {
                WNDCLASSEXW wc{};
                wc.cbSize = sizeof(wc);
                wc.lpfnWndProc = wnd_proc;
                wc.hInstance = GetModuleHandleW(nullptr);
                wc.lpszClassName = cls;
                RegisterClassExW(&wc);
            }
            DWORD ex = WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED;
            HWND hwnd = CreateWindowExW(ex, cls, L"Windows Instant Replay Toast", WS_POPUP,
                                        tp.x, tp.y, tp.w, tp.h, nullptr, nullptr, GetModuleHandleW(nullptr), &tp);
            if (hwnd) {
                SetLayeredWindowAttributes(hwnd, 0, tp.alpha, LWA_ALPHA);
                ShowWindow(hwnd, SW_SHOWNOACTIVATE);
                UpdateWindow(hwnd);
                SetTimer(hwnd, 1, static_cast<UINT>(std::max(300, tp.duration_ms)), nullptr);
                MSG msg{};
                while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
            }
            if (tp.icon) DestroyIcon(tp.icon);
            active_.store(false);
        });
    }
#endif

public:
    ~NativeClipToast() {
        std::lock_guard<std::mutex> lk(th_mu_);
        if (th_.joinable()) th_.join();
    }

    void show(const std::string& title, const std::string& subtitle, const nlohmann::json& cfg, int override_ms = 0) {
#ifdef _WIN32
        std::lock_guard<std::mutex> lk(th_mu_);
        if (th_.joinable()) th_.join();

        double scale = std::clamp(cfg.value("notifier_scale", 100), 60, 250) / 100.0;
        ToastParams tp;
        tp.title = utf8_to_wide(title);
        tp.subtitle = utf8_to_wide(subtitle);
        tp.hud_tag = L"HUD // SAVED";
        tp.accent = parse_hex_colorref(cfg.value("notifier_accent", std::string("#fcee0a")), RGB(252, 238, 10));
        tp.contour = parse_hex_colorref(cfg.value("dashboard_accent_color", std::string("#00f0ff")), RGB(0, 240, 255));
        tp.alpha = static_cast<BYTE>(std::clamp(cfg.value("notifier_opacity", 0.95), 0.2, 1.0) * 255.0);
        tp.corner_radius = std::clamp(cfg.value("notifier_corner_radius", 12), 0, 40);
        tp.scanlines = cfg.value("gfx_scanlines", true);
        tp.w = static_cast<int>(420 * scale);
        tp.h = static_cast<int>(102 * scale);
        tp.duration_ms = override_ms > 0 ? override_ms : static_cast<int>(cfg.value("notifier_duration", 5.0) * 1000.0);
        int margin = cfg.value("notifier_margin", 24);
        int sw = GetSystemMetrics(SM_CXSCREEN);
        int sh = GetSystemMetrics(SM_CYSCREEN);
        std::string pos = cfg.value("notifier_position", std::string("bottom-right"));
        if (pos == "top-left") { tp.x = margin; tp.y = margin; }
        else if (pos == "top-right") { tp.x = sw - tp.w - margin; tp.y = margin; }
        else if (pos == "bottom-left") { tp.x = margin; tp.y = sh - tp.h - margin - 52; }
        else if (pos == "custom") { tp.x = cfg.value("notifier_x", 100); tp.y = cfg.value("notifier_y", 100); }
        else { tp.x = sw - tp.w - margin; tp.y = sh - tp.h - margin - 52; }

        launch_toast(std::move(tp), "clip_toast (" + title + ")");
#endif
    }

    void show_toggle_popup(bool turning_on, const nlohmann::json& cfg, int override_ms = 0) {
#ifdef _WIN32
        std::lock_guard<std::mutex> lk(th_mu_);
        if (th_.joinable()) th_.join();

        ToastParams tp;
        tp.title = turning_on ? L"Instant Replay — Recording ON" : L"Instant Replay — Recording OFF";
        tp.subtitle = turning_on
            ? L"Rolling replay buffer is active and capturing"
            : L"Rolling replay buffer paused (zero capture overhead)";
        tp.hud_tag = turning_on ? L"HUD // ACTIVE" : L"HUD // STANDBY";
        tp.accent = turning_on ? RGB(62, 207, 142) : RGB(255, 0, 60);
        tp.contour = turning_on ? RGB(0, 240, 255) : RGB(255, 0, 60);
        tp.alpha = static_cast<BYTE>(std::clamp(cfg.value("notifier_opacity", 0.95), 0.2, 1.0) * 255.0);
        tp.scanlines = cfg.value("gfx_scanlines", true);
        tp.w = 430;
        tp.h = 92;
        tp.duration_ms = override_ms > 0 ? override_ms : static_cast<int>(cfg.value("toggle_popup_duration", 2.0) * 1000.0);
        int margin = cfg.value("notifier_margin", 24);
        int sw = GetSystemMetrics(SM_CXSCREEN);
        tp.x = sw - tp.w - margin;
        tp.y = margin + 12;

        launch_toast(std::move(tp), std::string("toggle_popup (") + (turning_on ? "ON" : "OFF") + ")");
#endif
    }
};

} // namespace wir
