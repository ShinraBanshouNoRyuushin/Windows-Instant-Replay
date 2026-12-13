#pragma once
/**
 * Native Windows System Tray Icon Controller (Shell_NotifyIconW).
 * Renders the custom application icon (IDI_APPICON) in the Windows Notification Area
 * with dynamic status tooltips, NOTIFYICON_VERSION_4 lParam decoding, TaskbarCreated
 * recovery, left-click restore, right-click context menu, and full TRACE logging.
 */

#include <functional>
#include <string>

#include "log.hpp"
#include "overlays.hpp"
#include "win_platform.hpp"

#ifdef _WIN32
#include <shellapi.h>
#include <windows.h>
#endif

namespace wir {

inline constexpr UINT WM_WIR_TRAYICON = WM_APP + 101;

enum TrayCmdId : UINT {
    TRAY_CMD_SHOW       = 41001,
    TRAY_CMD_TOGGLE     = 41002,
    TRAY_CMD_SAVE_CLIP  = 41003,
    TRAY_CMD_DASHBOARD  = 41004,
    TRAY_CMD_TOAST_TEST = 41005,
    TRAY_CMD_OPEN_CLIPS = 41006,
    TRAY_CMD_TRIM_RAM   = 41007,
    TRAY_CMD_QUIT       = 41008
};

class SystemTrayIcon {
#ifdef _WIN32
    NOTIFYICONDATAW nid_{};
    HICON icon_{nullptr};
    HWND owner_{nullptr};
    std::wstring last_tooltip_{L"Windows Instant Replay v9.0.0 — Ready"};
    bool added_{false};
#endif

public:
    ~SystemTrayIcon() { remove(); }

    /**
     * Decode notification event from lParam.
     * Under NOTIFYICON_VERSION_4, LOWORD(lp) is the notification message (WM_LBUTTONUP,
     * WM_RBUTTONUP, WM_CONTEXTMENU, NIN_SELECT, etc.) and HIWORD(lp) is the icon ID!
     */
    static UINT decode_event(LPARAM lp) {
        return static_cast<UINT>(LOWORD(lp));
    }

    static bool is_restore_event(UINT ev) {
#ifdef _WIN32
        return ev == WM_LBUTTONUP || ev == WM_LBUTTONDBLCLK || ev == NIN_SELECT || ev == NIN_KEYSELECT;
#else
        (void)ev;
        return false;
#endif
    }

    static bool is_context_menu_event(UINT ev) {
#ifdef _WIN32
        return ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU;
#else
        (void)ev;
        return false;
#endif
    }

    bool create(HWND owner_hwnd, const std::wstring& tooltip = L"Windows Instant Replay v9.0.0 — Ready") {
#ifdef _WIN32
        log_hub().log("TRACE", "tray", "SystemTrayIcon::create() entered (owner=" +
                      std::to_string(reinterpret_cast<uintptr_t>(owner_hwnd)) + ")");
        owner_ = owner_hwnd;
        last_tooltip_ = tooltip;
        if (added_) return true;
        icon_ = load_app_icon(GetSystemMetrics(SM_CXSMICON));
        ZeroMemory(&nid_, sizeof(nid_));
        nid_.cbSize = sizeof(nid_);
        nid_.hWnd = owner_hwnd;
        nid_.uID = 1;
        nid_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        nid_.uCallbackMessage = WM_WIR_TRAYICON;
        nid_.hIcon = icon_;
        wcsncpy_s(nid_.szTip, tooltip.c_str(), _TRUNCATE);
        added_ = (Shell_NotifyIconW(NIM_ADD, &nid_) == TRUE);
        if (added_) {
            nid_.uVersion = NOTIFYICON_VERSION_4;
            BOOL v_ok = Shell_NotifyIconW(NIM_SETVERSION, &nid_);
            log_hub().log("INFO", "tray", "SystemTrayIcon created (NOTIFYICON_VERSION_4 set=" +
                          std::string(v_ok ? "ok" : "fallback") + ", callback=WM_WIR_TRAYICON)");
        } else {
            log_hub().log("ERROR", "tray", "Shell_NotifyIconW(NIM_ADD) failed: GetLastError=" +
                          std::to_string(GetLastError()));
        }
        return added_;
#else
        (void)owner_hwnd; (void)tooltip;
        return false;
#endif
    }

    bool recreate_after_explorer_restart() {
#ifdef _WIN32
        log_hub().log("INFO", "tray", "TaskbarCreated received — recreating system tray icon");
        added_ = false;
        if (icon_) { DestroyIcon(icon_); icon_ = nullptr; }
        return owner_ ? create(owner_, last_tooltip_) : false;
#else
        return false;
#endif
    }

    void set_tooltip(const std::wstring& tooltip) {
#ifdef _WIN32
        last_tooltip_ = tooltip;
        if (!added_) return;
        nid_.uFlags = NIF_TIP;
        wcsncpy_s(nid_.szTip, tooltip.c_str(), _TRUNCATE);
        BOOL ok = Shell_NotifyIconW(NIM_MODIFY, &nid_);
        log_hub().log("TRACE", "tray", "SystemTrayIcon::set_tooltip() -> " + std::string(ok ? "ok" : "failed"));
#else
        (void)tooltip;
#endif
    }

    void show_balloon(const std::wstring& title, const std::wstring& body, DWORD info_flags = NIIF_INFO) {
#ifdef _WIN32
        if (!added_) return;
        NOTIFYICONDATAW b = nid_;
        b.uFlags = NIF_INFO;
        b.dwInfoFlags = info_flags;
        wcsncpy_s(b.szInfoTitle, title.c_str(), _TRUNCATE);
        wcsncpy_s(b.szInfo, body.c_str(), _TRUNCATE);
        Shell_NotifyIconW(NIM_MODIFY, &b);
        log_hub().log("TRACE", "tray", "SystemTrayIcon::show_balloon(): " + wide_to_utf8(title) + " — " + wide_to_utf8(body));
#else
        (void)title; (void)body; (void)info_flags;
#endif
    }

    bool is_installed() const {
#ifdef _WIN32
        return added_;
#else
        return false;
#endif
    }

    UINT track_context_menu(HWND owner_hwnd, bool is_recording) {
#ifdef _WIN32
        log_hub().log("TRACE", "tray", "Opening system tray context menu (is_recording=" +
                      std::string(is_recording ? "true" : "false") + ")");
        HMENU menu = CreatePopupMenu();
        if (!menu) return 0;
        AppendMenuW(menu, MF_STRING, TRAY_CMD_SHOW, L"Open Windows Instant Replay");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, TRAY_CMD_TOGGLE, is_recording ? L"Turn Off Recording" : L"Turn On Recording");
        AppendMenuW(menu, MF_STRING, TRAY_CMD_SAVE_CLIP, L"Save Instant Clip Now");
        AppendMenuW(menu, MF_STRING, TRAY_CMD_DASHBOARD, L"Open Clips Dashboard");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, TRAY_CMD_TOAST_TEST, L"Preview Cyberpunk ClipToast");
        AppendMenuW(menu, MF_STRING, TRAY_CMD_OPEN_CLIPS, L"Open Clips Folder");
        AppendMenuW(menu, MF_STRING, TRAY_CMD_TRIM_RAM, L"Trim Working Set RAM Now");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, TRAY_CMD_QUIT, L"Quit Windows Instant Replay");

        SetMenuDefaultItem(menu, TRAY_CMD_SHOW, FALSE);
        POINT pt{};
        GetCursorPos(&pt);
        SetForegroundWindow(owner_hwnd);
        UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pt.x, pt.y, 0, owner_hwnd, nullptr);
        PostMessageW(owner_hwnd, WM_NULL, 0, 0);
        DestroyMenu(menu);
        log_hub().log("INFO", "tray", "Tray context menu dismissed: selected cmd=" + std::to_string(cmd));
        return cmd;
#else
        (void)owner_hwnd; (void)is_recording;
        return 0;
#endif
    }

    void remove() {
#ifdef _WIN32
        if (added_) {
            Shell_NotifyIconW(NIM_DELETE, &nid_);
            added_ = false;
            log_hub().log("TRACE", "tray", "SystemTrayIcon removed via NIM_DELETE");
        }
        if (icon_) {
            DestroyIcon(icon_);
            icon_ = nullptr;
        }
#endif
    }
};

} // namespace wir
