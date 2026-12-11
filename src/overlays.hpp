#pragma once
/**
 * Native Win32 Focus-Safe Cyberpunk 2077 ClipToast Overlay (GDI+ Anti-Aliased Edition).
 *
 * Uses WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED
 * and answers WM_MOUSEACTIVATE with MA_NOACTIVATE so clicking it NEVER steals focus
 * from a fullscreen game.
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
        COLORREF accent = RGB(252, 238, 10);
        COLORREF contour = RGB(0, 240, 255);
        COLORREF bg = RGB(14, 16, 24);
        BYTE alpha = 245;
        int corner_radius = 10;
        int x = 100;
        int y = 100;
        int w = 400;
        int h = 98;
        int duration_ms = 2800;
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

                // Background clear
                Gdiplus::SolidBrush clear_br(Gdiplus::Color(255, 10, 11, 16));
                g.FillRectangle(&clear_br, 0, 0, w, h);

                // Cyberpunk chamfered polygon path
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
                    Gdiplus::Color(255, 17, 20, 32),
                    Gdiplus::Color(255, 10, 12, 20));
                g.FillPolygon(&panel_br, pts, 6);

                // Outer neon contour + inner accent glow
                Gdiplus::Pen contour_pen(colorref_to_gdip(p->contour, 235), 2.0f);
                g.DrawPolygon(&contour_pen, pts, 6);

                // Left Cyber Yellow vertical energy bar
                Gdiplus::SolidBrush accent_br(colorref_to_gdip(p->accent, 255));
                g.FillRectangle(&accent_br, 4, 8, 5, h - 22);

                // Top-right HUD tag
                Gdiplus::FontFamily ff(L"Segoe UI");
                Gdiplus::Font f_tag(&ff, 8.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
                Gdiplus::SolidBrush cyan_br(colorref_to_gdip(p->contour, 210));
                g.DrawString(L"HUD // SAVED", -1, &f_tag, Gdiplus::PointF(static_cast<float>(w) - 104.0f, 10.0f), &cyan_br);

                // Title & subtitle
                Gdiplus::Font f_title(&ff, 11.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
                Gdiplus::Font f_sub(&ff, 9.5f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
                Gdiplus::SolidBrush title_br(colorref_to_gdip(p->accent, 255));
                Gdiplus::SolidBrush sub_br(Gdiplus::Color(255, 240, 244, 252));

                Gdiplus::RectF rt(62.0f, 16.0f, static_cast<float>(w) - 170.0f, 26.0f);
                Gdiplus::StringFormat sf;
                sf.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
                sf.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
                g.DrawString(p->title.c_str(), -1, &f_title, rt, &sf, &title_br);

                Gdiplus::RectF rs(62.0f, 44.0f, static_cast<float>(w) - 76.0f, static_cast<float>(h) - 54.0f);
                Gdiplus::StringFormat sf2;
                sf2.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
                g.DrawString(p->subtitle.c_str(), -1, &f_sub, rs, &sf2, &sub_br);
            }

            // Draw crisp app icon on left
            if (p->icon) {
                DrawIconEx(mem, 18, (h - 34) / 2, p->icon, 34, 34, 0, nullptr, DI_NORMAL);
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

        ToastParams tp;
        tp.title = utf8_to_wide(title);
        tp.subtitle = utf8_to_wide(subtitle);
        tp.accent = parse_hex_colorref(cfg.value("notifier_accent", std::string("#fcee0a")), RGB(252, 238, 10));
        tp.contour = RGB(0, 240, 255);
        tp.alpha = static_cast<BYTE>(std::clamp(cfg.value("notifier_opacity", 0.96), 0.2, 1.0) * 255.0);
        tp.corner_radius = std::clamp(cfg.value("notifier_corner_radius", 10), 0, 32);
        tp.duration_ms = override_ms > 0 ? override_ms : static_cast<int>(cfg.value("notifier_duration", 3.5) * 1000.0);
        int margin = cfg.value("notifier_margin", 24);
        int sw = GetSystemMetrics(SM_CXSCREEN);
        int sh = GetSystemMetrics(SM_CYSCREEN);
        std::string pos = cfg.value("notifier_position", std::string("bottom-right"));
        if (pos == "top-left") { tp.x = margin; tp.y = margin; }
        else if (pos == "top-right") { tp.x = sw - tp.w - margin; tp.y = margin; }
        else if (pos == "bottom-left") { tp.x = margin; tp.y = sh - tp.h - margin - 52; }
        else if (pos == "custom") { tp.x = cfg.value("notifier_x", 100); tp.y = cfg.value("notifier_y", 100); }
        else { tp.x = sw - tp.w - margin; tp.y = sh - tp.h - margin - 52; }

        active_.store(true);
        th_ = std::thread([this, tp]() mutable {
            tp.icon = load_app_icon(34);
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
#endif
    }
};

} // namespace wir
