#pragma once
/**
 * Native Win32 Focus-Safe Cyberpunk 2077 ClipToast Overlay & System Tray Icon
 * (1:1 port of pyir_overlays.py ClipToast + pyir_gui.py SystemTray).
 *
 * ClipToast uses WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED
 * and answers WM_MOUSEACTIVATE with MA_NOACTIVATE so clicking it NEVER steals focus
 * from a fullscreen game.
 */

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
#include <shellapi.h>
#include <windows.h>
#endif

namespace wir {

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
#endif

class NativeClipToast {
    std::atomic<bool> active_{false};
    std::thread th_;

#ifdef _WIN32
    struct ToastParams {
        std::wstring title;
        std::wstring subtitle;
        COLORREF accent = RGB(252, 238, 10);
        COLORREF bg = RGB(17, 19, 28);
        BYTE alpha = 242;
        int corner_radius = 12;
        int x = 100;
        int y = 100;
        int w = 360;
        int h = 92;
        int duration_ms = 2500;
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
            HBRUSH br_bg = CreateSolidBrush(p->bg);
            HPEN pen_acc = CreatePen(PS_SOLID, 2, p->accent);
            HGDIOBJ old_b = SelectObject(hdc, br_bg);
            HGDIOBJ old_p = SelectObject(hdc, pen_acc);
            RoundRect(hdc, rc.left + 1, rc.top + 1, rc.right - 1, rc.bottom - 1, p->corner_radius, p->corner_radius);

            // Cyberpunk left accent bar
            RECT bar = {rc.left + 2, rc.top + 6, rc.left + 7, rc.bottom - 6};
            HBRUSH br_acc = CreateSolidBrush(p->accent);
            FillRect(hdc, &bar, br_acc);
            DeleteObject(br_acc);

            SetBkMode(hdc, TRANSPARENT);
            HFONT f_title = CreateFontW(18, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                        DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            HFONT f_sub = CreateFontW(14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                      OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                      DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            HGDIOBJ old_f = SelectObject(hdc, f_title);
            SetTextColor(hdc, p->accent);
            RECT rt = {rc.left + 18, rc.top + 14, rc.right - 14, rc.top + 42};
            DrawTextW(hdc, p->title.c_str(), -1, &rt, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);

            SelectObject(hdc, f_sub);
            SetTextColor(hdc, RGB(242, 245, 250));
            RECT rs = {rc.left + 18, rc.top + 44, rc.right - 14, rc.bottom - 12};
            DrawTextW(hdc, p->subtitle.c_str(), -1, &rs, DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS);

            SelectObject(hdc, old_f);
            SelectObject(hdc, old_b);
            SelectObject(hdc, old_p);
            DeleteObject(f_title);
            DeleteObject(f_sub);
            DeleteObject(br_bg);
            DeleteObject(pen_acc);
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
        if (th_.joinable()) th_.join();
    }

    void show(const std::string& title, const std::string& subtitle, const nlohmann::json& cfg, int override_ms = 0) {
#ifdef _WIN32
        if (th_.joinable()) th_.join();
        ToastParams tp;
        tp.title = utf8_to_wide(title);
        tp.subtitle = utf8_to_wide(subtitle);
        tp.accent = parse_hex_colorref(cfg.value("notifier_accent", std::string("#fcee0a")));
        tp.alpha = static_cast<BYTE>(std::clamp(cfg.value("notifier_opacity", 0.95), 0.2, 1.0) * 255.0);
        tp.corner_radius = std::clamp(cfg.value("notifier_corner_radius", 12), 0, 32);
        tp.duration_ms = override_ms > 0 ? override_ms : static_cast<int>(cfg.value("notifier_duration", 3.5) * 1000.0);
        int margin = cfg.value("notifier_margin", 24);
        int sw = GetSystemMetrics(SM_CXSCREEN);
        int sh = GetSystemMetrics(SM_CYSCREEN);
        std::string pos = cfg.value("notifier_position", std::string("bottom-right"));
        if (pos == "top-left") { tp.x = margin; tp.y = margin; }
        else if (pos == "top-right") { tp.x = sw - tp.w - margin; tp.y = margin; }
        else if (pos == "bottom-left") { tp.x = margin; tp.y = sh - tp.h - margin - 48; }
        else if (pos == "custom") { tp.x = cfg.value("notifier_x", 100); tp.y = cfg.value("notifier_y", 100); }
        else { tp.x = sw - tp.w - margin; tp.y = sh - tp.h - margin - 48; }

        active_.store(true);
        th_ = std::thread([this, tp]() mutable {
            static bool registered = false;
            const wchar_t* cls = L"WIR_CyberpunkToastWnd";
            if (!registered) {
                WNDCLASSEXW wc{};
                wc.cbSize = sizeof(wc);
                wc.lpfnWndProc = wnd_proc;
                wc.hInstance = GetModuleHandleW(nullptr);
                wc.lpszClassName = cls;
                RegisterClassExW(&wc);
                registered = true;
            }
            DWORD ex = WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED;
            HWND hwnd = CreateWindowExW(ex, cls, L"Instant Replay Toast", WS_POPUP,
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
            active_.store(false);
        });
#endif
    }
};

} // namespace wir
