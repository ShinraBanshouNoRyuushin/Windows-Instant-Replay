#pragma once
/**
 * Native Windows RegisterHotKey manager (1:1 port of pyir_hotkeys.py).
 * Zero keyboard hooks -> never leaves Alt/Ctrl stuck; works over elevated games.
 */

#include <algorithm>
#include <atomic>
#include <cctype>
#include <functional>
#include <map>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <utility>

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
        unsigned int mods = 0;
        unsigned int vk = 0;
        std::function<void()> cb;
        std::string* err_out = nullptr;
        std::atomic<bool>* done = nullptr;
    };

    std::mutex mu_;
    std::queue<Cmd> cmds_;
    std::map<std::string, int> name_to_id_;
    std::map<int, std::function<void()>> id_to_cb_;
    int next_id_ = 1;
    std::atomic<bool> running_{false};
    std::atomic<uint32_t> tid_{0};
    std::thread th_;

public:
    ~HotkeyManager() { stop(); }

    void start() {
        if (running_.exchange(true)) return;
#ifdef _WIN32
        std::atomic<bool> ready{false};
        th_ = std::thread([this, &ready] {
            MSG msg{};
            PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
            tid_.store(GetCurrentThreadId());
            ready.store(true);
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                if (msg.message == WM_HOTKEY) {
                    int hid = static_cast<int>(msg.wParam);
                    std::function<void()> cb;
                    {
                        std::lock_guard<std::mutex> lk(mu_);
                        auto it = id_to_cb_.find(hid);
                        if (it != id_to_cb_.end()) cb = it->second;
                    }
                    if (cb) cb();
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
                            id_to_cb_.erase(it->second);
                            name_to_id_.erase(it);
                        }
                        if (cmd.is_set) {
                            int id = next_id_++;
                            BOOL ok = RegisterHotKey(nullptr, id, cmd.mods | MOD_NOREPEAT, cmd.vk);
                            if (ok) {
                                name_to_id_[cmd.name] = id;
                                id_to_cb_[id] = std::move(cmd.cb);
                            } else if (cmd.err_out) {
                                DWORD le = GetLastError();
                                *cmd.err_out = (le == 1409) ? "already registered by another program"
                                                            : ("RegisterHotKey failed (code " + std::to_string(le) + ")");
                            }
                        }
                        if (cmd.done) cmd.done->store(true);
                    }
                }
            }
            for (const auto& [nm, id] : name_to_id_) UnregisterHotKey(nullptr, id);
            name_to_id_.clear();
            id_to_cb_.clear();
        });
        while (!ready.load()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
#endif
    }

    std::string set(const std::string& name, const std::string& combo, std::function<void()> cb) {
        auto parsed = parse_hotkey(combo);
        if (!parsed.ok()) return parsed.error;
#ifdef _WIN32
        if (!running_.load()) start();
        std::string err;
        std::atomic<bool> done{false};
        {
            std::lock_guard<std::mutex> lk(mu_);
            cmds_.push({true, name, parsed.mods, parsed.vk, std::move(cb), &err, &done});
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
#ifdef _WIN32
        if (!running_.load()) return;
        std::atomic<bool> done{false};
        {
            std::lock_guard<std::mutex> lk(mu_);
            cmds_.push({false, name, 0, 0, nullptr, nullptr, &done});
        }
        PostThreadMessageW(tid_.load(), WM_APP + 1, 0, 0);
        for (int i = 0; i < 200 && !done.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
#endif
    }

    void stop() {
        if (!running_.exchange(false)) return;
#ifdef _WIN32
        if (tid_.load() != 0) PostThreadMessageW(tid_.load(), WM_QUIT, 0, 0);
        if (th_.joinable()) th_.join();
#endif
    }
};

} // namespace wir
