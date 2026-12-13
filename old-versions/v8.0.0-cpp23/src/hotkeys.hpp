#pragma once
/**
 * Native Windows Global Hotkey Manager (RegisterHotKey + non-blocking WH_KEYBOARD_LL fallback).
 *  - Primary: RegisterHotKey(MOD_NOREPEAT) on a dedicated message-loop thread.
 *  - Automatic Conflict Fallback: If another application (e.g. NVIDIA Overlay / GeForce Experience
 *    holding Alt+F10) causes RegisterHotKey to fail with ERROR_HOTKEY_ALREADY_REGISTERED (1409),
 *    automatically activates a non-blocking WH_KEYBOARD_LL observer that ALWAYS passes every key
 *    through via CallNextHookEx (zero stuck keys) while reliably firing the hotkey callback!
 *  - Exhaustive TRACE/INFO/WARNING logging for every registration, fallback, and trigger.
 */

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <functional>
#include <map>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "log.hpp"

#ifdef _WIN32
#include <windows.h>
#endif

namespace wir {

struct ParsedHotkey {
    unsigned int mods = 0;
    unsigned int vk = 0;
    std::string error;
    bool ok() const { return error.empty() && vk != 0; }
};

inline ParsedHotkey parse_hotkey(const std::string& text) {
    ParsedHotkey res;
    std::vector<std::string> parts;
    std::string cur;
    for (char c : text) {
        if (c == '+') {
            cur.erase(0, cur.find_first_not_of(" \t"));
            if (!cur.empty()) cur.erase(cur.find_last_not_of(" \t") + 1);
            std::transform(cur.begin(), cur.end(), cur.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            if (!cur.empty()) parts.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    cur.erase(0, cur.find_first_not_of(" \t"));
    if (!cur.empty()) cur.erase(cur.find_last_not_of(" \t") + 1);
    std::transform(cur.begin(), cur.end(), cur.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (!cur.empty()) parts.push_back(cur);

    if (parts.empty()) { res.error = "empty hotkey"; return res; }

    static const std::map<std::string, unsigned int> MODS = {
        {"alt", 0x1}, {"ctrl", 0x2}, {"control", 0x2}, {"shift", 0x4}, {"windows", 0x8}, {"win", 0x8}, {"meta", 0x8}
    };
    static const std::map<std::string, unsigned int> KEYS = {
        {"esc", 0x1B}, {"escape", 0x1B}, {"enter", 0x0D}, {"return", 0x0D}, {"space", 0x20}, {"tab", 0x09},
        {"backspace", 0x08}, {"delete", 0x2E}, {"del", 0x2E}, {"insert", 0x2D}, {"ins", 0x2D}, {"home", 0x24},
        {"end", 0x23}, {"page up", 0x21}, {"pageup", 0x21}, {"pgup", 0x21}, {"page down", 0x22},
        {"pagedown", 0x22}, {"pgdown", 0x22}, {"left", 0x25}, {"up", 0x26}, {"right", 0x27}, {"down", 0x28},
        {"print screen", 0x2C}, {"pause", 0x13}, {"scroll lock", 0x91}
    };
    static const std::map<char, unsigned int> PUNCT = {
        {'-', 0xBD}, {'=', 0xBB}, {',', 0xBC}, {'.', 0xBE}, {'/', 0xBF}, {';', 0xBA},
        {'\'', 0xDE}, {'[', 0xDB}, {']', 0xDD}, {'\\', 0xDC}, {'`', 0xC0}
    };

    for (size_t i = 0; i < parts.size(); ++i) {
        const auto& p = parts[i];
        auto mit = MODS.find(p);
        if (mit != MODS.end() && i + 1 < parts.size()) {
            res.mods |= mit->second;
            continue;
        }
        if (res.vk != 0) { res.error = "more than one non-modifier key"; return res; }
        auto kit = KEYS.find(p);
        if (kit != KEYS.end()) {
            res.vk = kit->second;
        } else if (p.size() == 1 && std::isalnum(static_cast<unsigned char>(p[0]))) {
            res.vk = static_cast<unsigned int>(std::toupper(static_cast<unsigned char>(p[0])));
        } else if (p.size() == 1 && PUNCT.count(p[0])) {
            res.vk = PUNCT.at(p[0]);
        } else if (p.size() >= 2 && p[0] == 'f' && std::all_of(p.begin() + 1, p.end(), ::isdigit)) {
            int fn = std::stoi(p.substr(1));
            if (fn >= 1 && fn <= 24) res.vk = 0x70 + static_cast<unsigned int>(fn - 1);
            else { res.error = "invalid function key " + p; return res; }
        } else if (p.rfind("num ", 0) == 0 && p.size() == 5 && std::isdigit(static_cast<unsigned char>(p[4]))) {
            res.vk = 0x60 + static_cast<unsigned int>(p[4] - '0');
        } else {
            res.error = "unknown key '" + p + "'";
            return res;
        }
    }
    if (res.vk == 0) res.error = "no key specified";
    return res;
}

class HotkeyManager {
    struct Cmd {
        bool is_set = true;
        std::string name;
        std::string combo;
        unsigned int mods = 0;
        unsigned int vk = 0;
        std::function<void()> cb;
        std::string* err_out = nullptr;
        std::atomic<bool>* done = nullptr;
    };

    struct FallbackBinding {
        std::string name;
        std::string combo;
        unsigned int mods = 0;
        unsigned int vk = 0;
        std::function<void()> cb;
        std::chrono::steady_clock::time_point last_fire{};
    };

    std::mutex mu_;
    std::queue<Cmd> cmds_;
    std::map<std::string, int> name_to_id_;
    std::map<int, std::string> id_to_name_;
    std::map<int, std::function<void()>> id_to_cb_;
    std::map<std::string, FallbackBinding> fallback_bindings_;
    int next_id_ = 1;
    std::atomic<bool> running_{false};
    std::atomic<uint32_t> tid_{0};
    std::thread th_;

#ifdef _WIN32
    HHOOK ll_hook_ = nullptr;
    static inline HotkeyManager* s_active_mgr_ = nullptr;

    static unsigned int current_mods_mask() {
        unsigned int m = 0;
        if ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0) m |= 0x1;
        if ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0) m |= 0x2;
        if ((GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0) m |= 0x4;
        if ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0 || (GetAsyncKeyState(VK_RWIN) & 0x8000) != 0) m |= 0x8;
        return m;
    }

    static LRESULT CALLBACK ll_keyboard_proc(int code, WPARAM wp, LPARAM lp) {
        if (code == HC_ACTION && (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN)) {
            auto* mgr = s_active_mgr_;
            if (mgr) {
                auto* kb = reinterpret_cast<KBDLLHOOKSTRUCT*>(lp);
                unsigned int vk = kb->vkCode;
                unsigned int mods = current_mods_mask();
                std::function<void()> fire_cb;
                std::string fire_name;
                std::string fire_combo;
                {
                    std::lock_guard<std::mutex> lk(mgr->mu_);
                    auto now = std::chrono::steady_clock::now();
                    for (auto& [nm, b] : mgr->fallback_bindings_) {
                        if (b.vk == vk && b.mods == mods) {
                            auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - b.last_fire).count();
                            if (elapsed_ms >= 350) {
                                b.last_fire = now;
                                fire_cb = b.cb;
                                fire_name = b.name;
                                fire_combo = b.combo;
                            }
                            break;
                        }
                    }
                }
                if (fire_cb) {
                    log_hub().log("INFO", "hotkeys", "WH_KEYBOARD_LL fallback triggered hotkey '" + fire_name + "' (" + fire_combo + ")");
                    std::thread(std::move(fire_cb)).detach();
                }
            }
        }
        return CallNextHookEx(nullptr, code, wp, lp);
    }

    void ensure_ll_hook_on_thread() {
        if (!ll_hook_ && !fallback_bindings_.empty()) {
            s_active_mgr_ = this;
            ll_hook_ = SetWindowsHookExW(WH_KEYBOARD_LL, ll_keyboard_proc, GetModuleHandleW(nullptr), 0);
            log_hub().log(ll_hook_ ? "INFO" : "ERROR", "hotkeys",
                          ll_hook_ ? "Non-blocking WH_KEYBOARD_LL fallback hook installed cleanly"
                                   : ("SetWindowsHookExW(WH_KEYBOARD_LL) failed: code=" + std::to_string(GetLastError())));
        } else if (ll_hook_ && fallback_bindings_.empty()) {
            UnhookWindowsHookEx(ll_hook_);
            ll_hook_ = nullptr;
            log_hub().log("TRACE", "hotkeys", "WH_KEYBOARD_LL fallback hook removed (no conflicts active)");
        }
    }
#endif

public:
    ~HotkeyManager() { stop(); }

    void start() {
        if (running_.exchange(true)) return;
        log_hub().log("TRACE", "hotkeys", "HotkeyManager::start() launching dedicated Win32 hotkey message-loop thread");
#ifdef _WIN32
        std::atomic<bool> ready{false};
        th_ = std::thread([this, &ready] {
            MSG msg{};
            PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
            tid_.store(GetCurrentThreadId());
            ready.store(true);
            log_hub().log("TRACE", "hotkeys", "Hotkey thread ready (tid=" + std::to_string(tid_.load()) + ")");
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                if (msg.message == WM_HOTKEY) {
                    int hid = static_cast<int>(msg.wParam);
                    std::function<void()> cb;
                    std::string hname;
                    {
                        std::lock_guard<std::mutex> lk(mu_);
                        auto it = id_to_cb_.find(hid);
                        if (it != id_to_cb_.end()) cb = it->second;
                        auto nit = id_to_name_.find(hid);
                        if (nit != id_to_name_.end()) hname = nit->second;
                    }
                    log_hub().log("INFO", "hotkeys", "WM_HOTKEY received: id=" + std::to_string(hid) + " name='" + hname + "'");
                    if (cb) {
                        std::thread(std::move(cb)).detach();
                    }
                } else if (msg.message == WM_APP + 1) {
                    while (true) {
                        Cmd cmd;
                        {
                            std::lock_guard<std::mutex> lk(mu_);
                            if (cmds_.empty()) break;
                            cmd = std::move(cmds_.front());
                            cmds_.pop();
                        }
                        if (auto it = name_to_id_.find(cmd.name); it != name_to_id_.end()) {
                            UnregisterHotKey(nullptr, it->second);
                            log_hub().log("TRACE", "hotkeys", "Unregistered previous hotkey '" + cmd.name + "' (id=" + std::to_string(it->second) + ")");
                            id_to_cb_.erase(it->second);
                            id_to_name_.erase(it->second);
                            name_to_id_.erase(it);
                        }
                        {
                            std::lock_guard<std::mutex> lk(mu_);
                            fallback_bindings_.erase(cmd.name);
                        }
                        if (cmd.is_set) {
                            int id = next_id_++;
                            BOOL ok = RegisterHotKey(nullptr, id, cmd.mods | MOD_NOREPEAT, cmd.vk);
                            if (ok) {
                                {
                                    std::lock_guard<std::mutex> lk(mu_);
                                    name_to_id_[cmd.name] = id;
                                    id_to_name_[id] = cmd.name;
                                    id_to_cb_[id] = std::move(cmd.cb);
                                }
                                log_hub().log("INFO", "hotkeys", "RegisterHotKey OK: name='" + cmd.name + "' combo='" + cmd.combo +
                                              "' mods=" + std::to_string(cmd.mods) + " vk=" + std::to_string(cmd.vk) + " id=" + std::to_string(id));
                            } else {
                                DWORD le = GetLastError();
                                std::string reason = (le == 1409)
                                    ? "already registered by another program (e.g. NVIDIA Overlay)"
                                    : ("RegisterHotKey failed (code " + std::to_string(le) + ")");
                                log_hub().log("WARNING", "hotkeys", "RegisterHotKey conflict for '" + cmd.name + "' (" + cmd.combo + "): " +
                                              reason + " — activating non-blocking WH_KEYBOARD_LL fallback!");
                                {
                                    std::lock_guard<std::mutex> lk(mu_);
                                    fallback_bindings_[cmd.name] = FallbackBinding{
                                        cmd.name, cmd.combo, cmd.mods, cmd.vk, std::move(cmd.cb), {}
                                    };
                                }
                                if (cmd.err_out) {
                                    *cmd.err_out = "fallback_active: " + reason;
                                }
                            }
                        }
                        ensure_ll_hook_on_thread();
                        if (cmd.done) cmd.done->store(true);
                    }
                }
            }
            if (ll_hook_) {
                UnhookWindowsHookEx(ll_hook_);
                ll_hook_ = nullptr;
            }
            if (s_active_mgr_ == this) s_active_mgr_ = nullptr;
            for (const auto& [nm, id] : name_to_id_) UnregisterHotKey(nullptr, id);
            name_to_id_.clear();
            id_to_name_.clear();
            id_to_cb_.clear();
            fallback_bindings_.clear();
            log_hub().log("TRACE", "hotkeys", "Hotkey thread exited cleanly");
        });
        while (!ready.load()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
#endif
    }

    std::string set(const std::string& name, const std::string& combo, std::function<void()> cb) {
        log_hub().log("TRACE", "hotkeys", "HotkeyManager::set(name='" + name + "', combo='" + combo + "')");
        auto parsed = parse_hotkey(combo);
        if (!parsed.ok()) {
            log_hub().log("ERROR", "hotkeys", "parse_hotkey('" + combo + "') failed: " + parsed.error);
            return parsed.error;
        }
#ifdef _WIN32
        if (!running_.load()) start();
        std::string err;
        std::atomic<bool> done{false};
        {
            std::lock_guard<std::mutex> lk(mu_);
            cmds_.push({true, name, combo, parsed.mods, parsed.vk, std::move(cb), &err, &done});
        }
        PostThreadMessageW(tid_.load(), WM_APP + 1, 0, 0);
        for (int i = 0; i < 400 && !done.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return err;
#else
        return {};
#endif
    }

    void remove(const std::string& name) {
        log_hub().log("TRACE", "hotkeys", "HotkeyManager::remove(name='" + name + "')");
#ifdef _WIN32
        if (!running_.load()) return;
        std::atomic<bool> done{false};
        {
            std::lock_guard<std::mutex> lk(mu_);
            cmds_.push({false, name, "", 0, 0, nullptr, nullptr, &done});
        }
        PostThreadMessageW(tid_.load(), WM_APP + 1, 0, 0);
        for (int i = 0; i < 200 && !done.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
#endif
    }

    // Programmatic trigger helper for LBBDSA & UI testing
    bool trigger_by_name(const std::string& name) {
        std::function<void()> cb;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (auto it = name_to_id_.find(name); it != name_to_id_.end()) {
                if (auto cit = id_to_cb_.find(it->second); cit != id_to_cb_.end()) cb = cit->second;
            } else if (auto fit = fallback_bindings_.find(name); fit != fallback_bindings_.end()) {
                cb = fit->second.cb;
            }
        }
        if (!cb) return false;
        log_hub().log("INFO", "hotkeys", "Programmatic hotkey trigger executed for '" + name + "'");
        cb();
        return true;
    }

    void stop() {
        if (!running_.exchange(false)) return;
        log_hub().log("TRACE", "hotkeys", "HotkeyManager::stop() shutting down hotkey thread");
#ifdef _WIN32
        if (tid_.load() != 0) PostThreadMessageW(tid_.load(), WM_QUIT, 0, 0);
        if (th_.joinable()) th_.join();
#endif
    }
};

} // namespace wir
