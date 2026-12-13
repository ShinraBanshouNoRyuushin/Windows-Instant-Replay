#pragma once
/**
 * Native Windows platform helpers (1:1 port of legacy win32).
 *  - foreground_info(): focused PID, process name, window title, HWND, rect, fullscreen flag
 *  - user_notification_state(): SHQueryUserNotificationState (QUNS_RUNNING_D3D_FULL_SCREEN = 3)
 *  - FocusTracker: background thread tracking last non-self foreground window
 *  - set_noactivate(): WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST
 *  - set_app_id(): SetCurrentProcessExplicitAppUserModelID
 *  - release_cursor() / restore_cursor()
 *  - start_with_windows(): HKCU\Software\Microsoft\Windows\CurrentVersion\Run
 *  - open_path() / show_in_folder() / sanitize_name() / running_process_names()
 */

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "json.hpp"

#ifdef _WIN32
#include <shellapi.h>
#include <shobjidl.h>
#include <tlhelp32.h>
#include <windows.h>
#endif

namespace wir {

inline std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
#ifdef _WIN32
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
#else
    return std::string(w.begin(), w.end());
#endif
}

inline std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
#ifdef _WIN32
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
#else
    return std::wstring(s.begin(), s.end());
#endif
}

inline std::string sanitize_name(const std::string& text, size_t limit = 40) {
    std::string out;
    out.reserve(text.size());
    bool last_under = false;
    for (unsigned char c : text) {
        if (std::isalnum(c) || c == '-' || c == '.') {
            out.push_back(static_cast<char>(c));
            last_under = false;
        } else if (c == ' ' || c == '_') {
            if (!last_under && !out.empty()) {
                out.push_back('_');
                last_under = true;
            }
        }
    }
    while (!out.empty() && (out.back() == '_' || out.back() == '.')) out.pop_back();
    while (!out.empty() && (out.front() == '_' || out.front() == '.')) out.erase(out.begin());
    if (out.size() > limit) out.resize(limit);
    return out.empty() ? "Desktop" : out;
}

struct ForegroundInfo {
    uint32_t pid = 0;
    std::string process;
    std::string title;
    uintptr_t hwnd = 0;
    bool fullscreen = false;

    nlohmann::json to_json() const {
        return {{"pid", pid}, {"process", process}, {"title", title}, {"hwnd", hwnd}, {"fullscreen", fullscreen}};
    }
};

inline std::string process_name_for_pid(uint32_t pid) {
#ifdef _WIN32
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return {};
    wchar_t buf[MAX_PATH * 4]{};
    DWORD sz = static_cast<DWORD>(std::size(buf));
    std::string out;
    if (QueryFullProcessImageNameW(h, 0, buf, &sz)) {
        out = std::filesystem::path(buf).filename().string();
    }
    CloseHandle(h);
    return out;
#else
    return {};
#endif
}

inline ForegroundInfo foreground_info() {
    ForegroundInfo info;
#ifdef _WIN32
    HWND hwnd = GetForegroundWindow();
    if (!hwnd) return info;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    info.pid = static_cast<uint32_t>(pid);
    info.hwnd = reinterpret_cast<uintptr_t>(hwnd);
    info.process = process_name_for_pid(info.pid);
    int len = GetWindowTextLengthW(hwnd);
    if (len > 0) {
        std::wstring wbuf(static_cast<size_t>(len) + 1, L'\0');
        GetWindowTextW(hwnd, wbuf.data(), len + 1);
        wbuf.resize(static_cast<size_t>(len));
        info.title = wide_to_utf8(wbuf);
    }
    RECT rc{};
    GetWindowRect(hwnd, &rc);
    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        const RECT& m = mi.rcMonitor;
        info.fullscreen = (rc.left <= m.left && rc.top <= m.top && rc.right >= m.right && rc.bottom >= m.bottom);
    }
#endif
    return info;
}

inline int user_notification_state() {
#ifdef _WIN32
    QUERY_USER_NOTIFICATION_STATE st = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&st))) {
        return static_cast<int>(st);
    }
#endif
    return 5;
}

inline bool exclusive_fullscreen() { return user_notification_state() == 3; }
inline bool fullscreen_app_running() { int s = user_notification_state(); return s == 2 || s == 3; }

inline void set_noactivate(uintptr_t hwnd_val, bool enable) {
#ifdef _WIN32
    HWND hwnd = reinterpret_cast<HWND>(hwnd_val);
    if (!hwnd) return;
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (enable) ex |= (WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST);
    else ex &= ~WS_EX_NOACTIVATE;
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex);
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
#endif
}

inline void set_app_id(const std::string& app_id) {
#ifdef _WIN32
    SetCurrentProcessExplicitAppUserModelID(utf8_to_wide(app_id).c_str());
#endif
}

inline int release_cursor() {
#ifdef _WIN32
    ClipCursor(nullptr);
    int n = 0;
    while (ShowCursor(TRUE) < 0 && n < 16) ++n;
    return n;
#else
    return 0;
#endif
}

inline void restore_cursor(int count) {
#ifdef _WIN32
    for (int i = 0; i < count; ++i) ShowCursor(FALSE);
#endif
}

inline bool set_start_with_windows(bool enable) {
#ifdef _WIN32
    HKEY hkey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &hkey) != ERROR_SUCCESS) {
        return false;
    }
    bool ok = false;
    if (enable) {
        wchar_t exe[MAX_PATH * 4]{};
        GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
        std::wstring cmd = L"\"" + std::wstring(exe) + L"\"";
        ok = (RegSetValueExW(hkey, L"WindowsInstantReplay", 0, REG_SZ,
                             reinterpret_cast<const BYTE*>(cmd.c_str()),
                             static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS);
    } else {
        LSTATUS r = RegDeleteValueW(hkey, L"WindowsInstantReplay");
        ok = (r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND);
    }
    RegCloseKey(hkey);
    return ok;
#else
    return false;
#endif
}

inline void open_path(const std::filesystem::path& p) {
#ifdef _WIN32
    ShellExecuteW(nullptr, L"open", p.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#endif
}

inline void show_in_folder(const std::filesystem::path& p) {
#ifdef _WIN32
    std::wstring arg = L"/select,\"" + p.wstring() + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
#endif
}

inline std::vector<std::string> running_process_names() {
    std::set<std::string> names;
#ifdef _WIN32
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe)) {
            do {
                std::string n = wide_to_utf8(pe.szExeFile);
                if (!n.empty()) names.insert(n);
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
    }
#endif
    return std::vector<std::string>(names.begin(), names.end());
}

inline nlohmann::json list_monitors_json() {
    nlohmann::json arr = nlohmann::json::array();
#ifdef _WIN32
    struct Ctx { nlohmann::json* arr; int idx; };
    Ctx ctx{&arr, 0};
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR hmon, HDC, LPRECT, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lp);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(hmon, &mi)) {
            const RECT& r = mi.rcMonitor;
            c->arr->push_back({
                {"index", c->idx++},
                {"x", r.left}, {"y", r.top},
                {"width", r.right - r.left}, {"height", r.bottom - r.top},
                {"primary", (mi.dwFlags & MONITORINFOF_PRIMARY) != 0}
            });
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
#endif
    return arr;
}

class FocusTracker {
    mutable std::mutex mu_;
    ForegroundInfo last_;
    std::atomic<bool> running_{false};
    std::thread th_;
    uint32_t self_pid_ = 0;

public:
    ~FocusTracker() { stop(); }

    void start() {
        if (running_.exchange(true)) return;
#ifdef _WIN32
        self_pid_ = GetCurrentProcessId();
#endif
        th_ = std::thread([this] {
            while (running_.load()) {
                auto fi = foreground_info();
                if (fi.pid != 0 && fi.pid != self_pid_ && !fi.process.empty()) {
                    std::lock_guard<std::mutex> lk(mu_);
                    last_ = fi;
                }
                for (int i = 0; i < 5 && running_.load(); ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
            }
        });
    }

    void stop() {
        if (running_.exchange(false) && th_.joinable()) th_.join();
    }

    ForegroundInfo snapshot() const {
        std::lock_guard<std::mutex> lk(mu_);
        return last_;
    }
};

} // namespace wir
