#pragma once
/**
 * Windows Instant Replay v5.0.0 — 100% Pure Native Windows C++23 Win32 + GDI+ Desktop UI
 * (Cyberpunk 2077 2.5D HUD Edition — Zero Webserver, Zero Browser, Zero Console Window).
 *
 * Features:
 * - Main Resizable Desktop Window (DWM dark titlebar, custom IDI_APPICON on titlebar/taskbar/Alt-Tab)
 * - Native System Tray Icon integration (Shell_NotifyIconW, close/minimize-to-tray)
 * - Top Cyberpunk 2077 Header Bar with live telemetry + interactive owner-drawn buttons
 * - 4 Native Tabs:
 *     0. Media Metrics (54 settings: video, audio, output + live FFmpeg CLI preview & codec/WASAPI tests)
 *     1. System Settings (86 settings: system, resources, notifier, dashboard, auto, logging, general, paths)
 *        -> Total: 140/140 schema settings & 50/50 restart keys with ZERO omissions
 *     2. Logs & Archive (level filter pills, search, CRC32 Verify Integrity, Glowing [A] Archive Export Dialog)
 *     3. Help Reference (all 50/50 Video/Audio/Segment/Ring/Capture entries + search + Copy Example)
 * - Bottom Save Bar with dirty tracking, restart-key detection, Save & Apply, Revert, Reset Defaults
 */

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "audio_wasapi.hpp"
#include "dashboard_wnd.hpp"
#include "engine.hpp"
#include "ffmpeg.hpp"
#include "helpdata.hpp"
#include "hotkeys.hpp"
#include "json.hpp"
#include "log.hpp"
#include "overlays.hpp"
#include "paths.hpp"
#include "resources.hpp"
#include "settings.hpp"
#include "tray.hpp"
#include "win_platform.hpp"

#ifdef _WIN32
#include <commctrl.h>
#include <dwmapi.h>
#include <objidl.h>
#include <uxtheme.h>
#include <windows.h>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>
#endif

namespace wir {

inline constexpr UINT WM_WIR_SWITCH_TAB       = WM_APP + 301; // wParam = tab index 0..3
inline constexpr UINT WM_WIR_OPEN_ARCHIVE_DLG = WM_APP + 302; // wParam = 1 open, 0 close
inline constexpr UINT WM_WIR_OPEN_DASHBOARD   = WM_APP + 303;
inline constexpr UINT WM_WIR_PREVIEW_TOAST    = WM_APP + 304;
inline constexpr UINT WM_WIR_TRIM_RAM         = WM_APP + 305;
inline constexpr UINT WM_WIR_VERIFY_LOGS      = WM_APP + 306;
inline constexpr UINT WM_WIR_QUIT_APP         = WM_APP + 307;

#ifdef _WIN32

struct CustomBtn {
    int id = 0;
    RECT rc{};
    std::wstring text;
    COLORREF bg = RGB(26, 31, 46);
    COLORREF bg_hover = RGB(38, 46, 68);
    COLORREF border = RGB(0, 240, 255);
    COLORREF fg = RGB(242, 245, 250);
    bool lock_hover = false; // for Glowing [A] Archive button contrast lock
    bool glow = false;
    bool visible = true;
};

struct SettingFieldWidget {
    std::string key;
    std::string type; // str, int, float, bool
    std::string group;
    std::string label;
    std::string help;
    bool is_restart = false;
    bool has_choices = false;
    bool is_color = false;
    std::vector<std::string> choices;
    HWND ctrl = nullptr;
    RECT label_rc{};
    RECT ctrl_rc{};
    RECT swatch_rc{};
};

struct CardLayout {
    std::string group_id;
    std::wstring title;
    std::wstring subtitle;
    RECT rc{};
    std::vector<size_t> field_indices;
};

class NativeDesktopApp {
    static constexpr int HEADER_H = 74;
    static constexpr int TABBAR_H = 42;
    static constexpr int FOOTER_H = 54;
    static constexpr UINT_PTR TIMER_TELEMETRY = 1001;

    enum BtnId : int {
        BTN_TOGGLE_REC = 1,
        BTN_SAVE_CLIP  = 2,
        BTN_DASHBOARD  = 3,
        BTN_TRIM_RAM   = 4,
        BTN_TAB_0      = 10,
        BTN_TAB_1      = 11,
        BTN_TAB_2      = 12,
        BTN_TAB_3      = 13,
        BTN_SAVE_CFG   = 20,
        BTN_REVERT_CFG = 21,
        BTN_RESET_DEF  = 22,
        // Logs toolbar buttons
        BTN_LOG_TRACE  = 30,
        BTN_LOG_INFO   = 31,
        BTN_LOG_WARN   = 32,
        BTN_LOG_ERR    = 33,
        BTN_LOG_VERIFY = 34,
        BTN_LOG_CLEAR  = 35,
        BTN_LOG_ARCHIVE = 36,
        // Help category buttons
        BTN_HELP_ALL   = 40,
        BTN_HELP_VID   = 41,
        BTN_HELP_AUD   = 42,
        BTN_HELP_SEG   = 43,
        BTN_HELP_RING  = 44,
        BTN_HELP_CAP   = 45,
        BTN_HELP_COPY  = 46,
        // Quick action buttons on Tabs 0 & 1
        BTN_ACT_TEST_VID  = 50,
        BTN_ACT_TEST_AUD  = 51,
        BTN_ACT_SCAN_AUD  = 52,
        BTN_ACT_CLI_CHK   = 53,
        BTN_ACT_TOAST     = 54,
        BTN_ACT_OPEN_DIR  = 55
    };

    enum ChildId : int {
        CID_LOG_SEARCH  = 6001,
        CID_LOG_LIST    = 6002,
        CID_HELP_SEARCH = 6003,
        CID_HELP_LIST   = 6004,
        CID_FIELD_BASE  = 7000
    };

    nlohmann::json& cfg_;
    nlohmann::json draft_cfg_;
    ReplayEngine& engine_;
    NativeClipToast& toast_;
    HotkeyManager& hotkeys_;
    NativeDashboardWindow dashboard_;
    SystemTrayIcon tray_;

    HWND hwnd_{nullptr};
    HWND scroll_pane_[2]{nullptr, nullptr}; // Tab 0 (Media), Tab 1 (System)
    HWND log_search_{nullptr};
    HWND log_list_{nullptr};
    HWND help_search_{nullptr};
    HWND help_list_{nullptr};
    HWND archive_dlg_{nullptr};

    HICON icon_big_{nullptr};
    HICON icon_small_{nullptr};
    HFONT font_ui_{nullptr};
    HFONT font_bold_{nullptr};
    HFONT font_small_{nullptr};
    HFONT font_mono_{nullptr};
    HBRUSH br_canvas_{nullptr};
    HBRUSH br_panel_{nullptr};
    HBRUSH br_input_{nullptr};

    int active_tab_{0};
    int hover_btn_id_{0};
    int scroll_y_[2]{0, 0};
    int content_h_[2]{800, 800};
    bool suppress_change_{false};
    bool force_quit_{false};
    std::string status_msg_{"140/140 Settings Loaded  |  Pure Native Win32 C++23 Desktop"};
    std::string ff_ver_;

    std::vector<CustomBtn> main_btns_;
    std::vector<SettingFieldWidget> tab_fields_[2];
    std::vector<CardLayout> tab_cards_[2];

    // Logs state
    bool log_filter_[4]{true, true, true, true}; // TRACE, INFO, WARNING, ERROR
    std::vector<LogEntry> log_rows_;
    std::string log_banner_;

    // Archive dialog state
    HWND arch_chk_[4]{nullptr, nullptr, nullptr, nullptr};
    HWND arch_rad_[3]{nullptr, nullptr, nullptr};
    HWND arch_btn_go_{nullptr};
    HWND arch_btn_close_{nullptr};
    HWND arch_status_{nullptr};

    // Help Reference state
    struct HelpItem {
        std::string cat;
        std::string name;
        std::string title;
        std::string what;
        std::string use_case;
        std::string caveats;
        std::string example;
    };
    std::vector<HelpItem> all_help_;
    std::vector<size_t> filtered_help_;
    std::string help_cat_{"all"};
    int selected_help_{-1};
    RECT help_detail_rc_{};

    static std::string prettify_key(const std::string& k) {
        std::string out;
        bool cap = true;
        for (char c : k) {
            if (c == '_') {
                out.push_back(' ');
                cap = true;
            } else {
                out.push_back(cap ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c);
                cap = false;
            }
        }
        return out;
    }

    static bool is_hex_color_key(const std::string& k) {
        return k.find("color") != std::string::npos || k.find("accent") != std::string::npos;
    }

    int count_dirty_keys(std::vector<std::string>* restart_out = nullptr) const {
        int n = 0;
        auto rkeys = restart_keys_set();
        for (auto it = draft_cfg_.begin(); it != draft_cfg_.end(); ++it) {
            if (!cfg_.contains(it.key()) || cfg_[it.key()] != it.value()) {
                ++n;
                if (restart_out && rkeys.count(it.key())) restart_out->push_back(it.key());
            }
        }
        return n;
    }

    void set_status(const std::string& msg) {
        status_msg_ = msg;
        if (hwnd_) {
            RECT rc{};
            GetClientRect(hwnd_, &rc);
            RECT frc{0, rc.bottom - FOOTER_H, rc.right, rc.bottom};
            InvalidateRect(hwnd_, &frc, FALSE);
        }
    }

    void init_help_items() {
        all_help_.clear();
        const auto& hd = helpdata_json();
        for (const std::string& cat : std::vector<std::string>{"video", "audio", "segment", "ring", "capture"}) {
            if (!hd.contains(cat) || !hd[cat].is_object()) continue;
            for (auto it = hd[cat].begin(); it != hd[cat].end(); ++it) {
                const auto& v = it.value();
                HelpItem hi;
                hi.cat = cat;
                hi.name = it.key();
                if (v.is_array()) {
                    hi.title    = (v.size() > 0 && v[0].is_string()) ? v[0].get<std::string>() : it.key();
                    hi.what     = (v.size() > 1 && v[1].is_string()) ? v[1].get<std::string>() : "";
                    hi.use_case = (v.size() > 2 && v[2].is_string()) ? v[2].get<std::string>() : "";
                    hi.caveats  = (v.size() > 3 && v[3].is_string()) ? v[3].get<std::string>() : "";
                    hi.example  = (v.size() > 4 && v[4].is_string()) ? v[4].get<std::string>() : "";
                } else if (v.is_object()) {
                    hi.title    = (v.contains("title") && v["title"].is_string()) ? v["title"].get<std::string>() : it.key();
                    hi.what     = (v.contains("what") && v["what"].is_string()) ? v["what"].get<std::string>() : "";
                    hi.use_case = (v.contains("use") && v["use"].is_string()) ? v["use"].get<std::string>() : "";
                    hi.caveats  = (v.contains("caveats") && v["caveats"].is_string()) ? v["caveats"].get<std::string>() : "";
                    hi.example  = (v.contains("example") && v["example"].is_string()) ? v["example"].get<std::string>() : "";
                } else {
                    hi.title = it.key();
                }
                all_help_.push_back(std::move(hi));
            }
        }
    }

    void populate_help_list() {
        if (!help_list_) return;
        std::wstring wq(256, L'\0');
        if (help_search_) {
            int len = GetWindowTextW(help_search_, wq.data(), static_cast<int>(wq.size()));
            wq.resize(std::max(0, len));
        } else {
            wq.clear();
        }
        std::string q = to_lower_copy(wide_to_utf8(wq));

        SendMessageW(help_list_, LB_RESETCONTENT, 0, 0);
        filtered_help_.clear();
        for (size_t i = 0; i < all_help_.size(); ++i) {
            const auto& hi = all_help_[i];
            if (help_cat_ != "all" && hi.cat != help_cat_) continue;
            if (!q.empty()) {
                std::string hay = to_lower_copy(hi.name + " " + hi.title + " " + hi.what + " " + hi.use_case + " " + hi.example);
                if (hay.find(q) == std::string::npos) continue;
            }
            filtered_help_.push_back(i);
            std::string row = "[" + to_lower_copy(hi.cat) + "]  " + hi.name + " — " + hi.title;
            SendMessageW(help_list_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(utf8_to_wide(row).c_str()));
        }
        if (!filtered_help_.empty()) {
            selected_help_ = 0;
            SendMessageW(help_list_, LB_SETCURSEL, 0, 0);
        } else {
            selected_help_ = -1;
        }
        if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void refresh_logs_view() {
        if (!log_list_) return;
        std::set<std::string> allowed;
        if (log_filter_[0]) allowed.insert("TRACE");
        if (log_filter_[1]) allowed.insert("INFO");
        if (log_filter_[2]) allowed.insert("WARNING");
        if (log_filter_[3]) allowed.insert("ERROR");

        std::wstring wq(256, L'\0');
        if (log_search_) {
            int len = GetWindowTextW(log_search_, wq.data(), static_cast<int>(wq.size()));
            wq.resize(std::max(0, len));
        } else {
            wq.clear();
        }
        std::string q = wide_to_utf8(wq);

        auto snap = log_hub().snapshot(allowed, q);
        size_t start_i = snap.size() > 500 ? snap.size() - 500 : 0;
        log_rows_.assign(snap.begin() + start_i, snap.end());

        SendMessageW(log_list_, WM_SETREDRAW, FALSE, 0);
        SendMessageW(log_list_, LB_RESETCONTENT, 0, 0);
        for (size_t i = 0; i < log_rows_.size(); ++i) {
            SendMessageW(log_list_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L""));
        }
        if (!log_rows_.empty()) {
            SendMessageW(log_list_, LB_SETTOPINDEX, static_cast<WPARAM>(log_rows_.size() - 1), 0);
        }
        SendMessageW(log_list_, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(log_list_, nullptr, TRUE);
    }

    void build_settings_tab_controls(int tab_idx, HWND parent) {
        const auto& sb = schema_bundle();
        auto rkeys = restart_keys_set();

        std::vector<std::pair<std::string, std::wstring>> groups;
        if (tab_idx == 0) {
            groups = {
                {"video",  L"VIDEO CAPTURE & ENCODING (21)"},
                {"audio",  L"AUDIO & WASAPI LOOPBACK (12)"},
                {"output", L"ROLLING BUFFER, CLIPS & CLI OVERRIDES (21)"}
            };
        } else {
            groups = {
                {"system",    L"GENERAL, TRAY & CYBERPUNK 2.5D HUD THEME (15)"},
                {"resources", L"WINDOWS MEMORY, PRIORITY & CPU AFFINITY (11)"},
                {"notifier",  L"FOCUS-SAFE CLIPTOAST OVERLAY (21)"},
                {"dashboard", L"DASHBOARD & UNIVERSAL VIDEO PLAYER (14)"},
                {"auto",      L"AUTO-RECORD & PROCESS PROFILES (6)"},
                {"logging",   L"LOGGING & CRC32 INTEGRITY (7)"},
                {"general",   L"FFMPEG INSTALLATION & UPDATES (9)"},
                {"paths",     L"STORAGE PATHS (3)"}
            };
        }

        tab_fields_[tab_idx].clear();
        tab_cards_[tab_idx].clear();

        int cid_offset = tab_idx * 500;
        HINSTANCE hi = GetModuleHandleW(nullptr);

        for (const auto& [gid, gtitle] : groups) {
            CardLayout card;
            card.group_id = gid;
            card.title = gtitle;

            for (const auto& s : sb["settings"]) {
                if (s.value("group", std::string("")) != gid) continue;
                SettingFieldWidget w;
                w.key = s["key"].get<std::string>();
                w.type = s.value("type", std::string("str"));
                w.group = gid;
                w.label = (s.contains("label") && s["label"].is_string() && !s["label"].get<std::string>().empty()) ? s["label"].get<std::string>() : prettify_key(w.key);
                w.help = s.value("help", std::string(""));
                w.is_restart = (rkeys.count(w.key) > 0);
                w.is_color = is_hex_color_key(w.key);
                if (s.contains("choices") && s["choices"].is_array() && !s["choices"].empty()) {
                    w.has_choices = true;
                    for (const auto& ch : s["choices"]) {
                        w.choices.push_back(ch.is_string() ? ch.get<std::string>() : ch.dump());
                    }
                }

                int ctrl_id = CID_FIELD_BASE + cid_offset + static_cast<int>(tab_fields_[tab_idx].size());
                if (w.type == "bool") {
                    w.ctrl = CreateWindowW(L"BUTTON", L"Enabled",
                                           WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                           0, 0, 120, 24, parent,
                                           reinterpret_cast<HMENU>(static_cast<intptr_t>(ctrl_id)), hi, nullptr);
                } else if (w.has_choices) {
                    w.ctrl = CreateWindowW(L"COMBOBOX", L"",
                                           WS_CHILD | WS_VISIBLE | WS_VSCROLL | CBS_DROPDOWNLIST,
                                           0, 0, 180, 220, parent,
                                           reinterpret_cast<HMENU>(static_cast<intptr_t>(ctrl_id)), hi, nullptr);
                    for (const auto& ch : w.choices) {
                        SendMessageW(w.ctrl, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(utf8_to_wide(ch).c_str()));
                    }
                } else {
                    w.ctrl = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                             WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                             0, 0, 180, 24, parent,
                                             reinterpret_cast<HMENU>(static_cast<intptr_t>(ctrl_id)), hi, nullptr);
                }

                if (w.ctrl) {
                    SendMessageW(w.ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(font_ui_), TRUE);
                    SetWindowTheme(w.ctrl, L"DarkMode_Explorer", nullptr);
                }

                card.field_indices.push_back(tab_fields_[tab_idx].size());
                tab_fields_[tab_idx].push_back(std::move(w));
            }
            tab_cards_[tab_idx].push_back(std::move(card));
        }

        sync_controls_from_draft(tab_idx);
    }

    void sync_controls_from_draft(int tab_idx) {
        suppress_change_ = true;
        for (auto& f : tab_fields_[tab_idx]) {
            if (!f.ctrl || !draft_cfg_.contains(f.key)) continue;
            const auto& val = draft_cfg_[f.key];
            if (f.type == "bool") {
                SendMessageW(f.ctrl, BM_SETCHECK, val.get<bool>() ? BST_CHECKED : BST_UNCHECKED, 0);
            } else if (f.has_choices) {
                std::string sv = val.is_string() ? val.get<std::string>() : val.dump();
                int found = 0;
                for (size_t i = 0; i < f.choices.size(); ++i) {
                    if (f.choices[i] == sv) { found = static_cast<int>(i); break; }
                }
                SendMessageW(f.ctrl, CB_SETCURSEL, found, 0);
            } else {
                std::string sv;
                if (val.is_string()) sv = val.get<std::string>();
                else if (val.is_number_integer()) sv = std::to_string(val.get<int64_t>());
                else if (val.is_number_float()) {
                    char buf[64];
                    std::snprintf(buf, sizeof(buf), "%.2f", val.get<double>());
                    sv = buf;
                } else sv = val.dump();
                SetWindowTextW(f.ctrl, utf8_to_wide(sv).c_str());
            }
        }
        suppress_change_ = false;
    }

    void on_field_changed(int tab_idx, int ctrl_id) {
        if (suppress_change_) return;
        int idx = ctrl_id - (CID_FIELD_BASE + tab_idx * 500);
        if (idx < 0 || idx >= static_cast<int>(tab_fields_[tab_idx].size())) return;
        auto& f = tab_fields_[tab_idx][idx];
        if (f.type == "bool") {
            bool chk = (SendMessageW(f.ctrl, BM_GETCHECK, 0, 0) == BST_CHECKED);
            draft_cfg_[f.key] = chk;
        } else if (f.has_choices) {
            int sel = static_cast<int>(SendMessageW(f.ctrl, CB_GETCURSEL, 0, 0));
            if (sel >= 0 && sel < static_cast<int>(f.choices.size())) {
                if (f.type == "int") {
                    try { draft_cfg_[f.key] = std::stoi(f.choices[sel]); } catch (...) {}
                } else {
                    draft_cfg_[f.key] = f.choices[sel];
                }
            }
        } else {
            int len = GetWindowTextLengthW(f.ctrl);
            std::wstring ws(static_cast<size_t>(len) + 1, L'\0');
            GetWindowTextW(f.ctrl, ws.data(), len + 1);
            ws.resize(len);
            std::string sv = wide_to_utf8(ws);
            if (f.type == "int") {
                try { draft_cfg_[f.key] = std::stoi(sv); } catch (...) {}
            } else if (f.type == "float") {
                try { draft_cfg_[f.key] = std::stod(sv); } catch (...) {}
            } else {
                draft_cfg_[f.key] = sv;
            }
        }

        std::vector<std::string> rk;
        int dirty = count_dirty_keys(&rk);
        if (dirty == 0) {
            set_status("All 140 settings synced with wir_config.json");
        } else {
            set_status(std::to_string(dirty) + " unsaved change(s)" +
                       (rk.empty() ? "" : " (" + std::to_string(rk.size()) + " restart key(s))"));
        }
        if (f.is_color && scroll_pane_[tab_idx]) {
            InvalidateRect(scroll_pane_[tab_idx], nullptr, FALSE);
        }
    }

    void layout_scroll_pane(int tab_idx) {
        HWND pane = scroll_pane_[tab_idx];
        if (!pane) return;
        RECT rc{};
        GetClientRect(pane, &rc);
        int w = std::max(600, static_cast<int>(rc.right - rc.left));
        int pad = 16;
        int gap = 16;
        int cols = (w >= 940) ? 2 : 1;
        int col_w = (w - pad * 2 - gap * (cols - 1)) / cols;
        int sy = scroll_y_[tab_idx];

        // Top quick-action strip height
        int y_top = 56;
        std::vector<int> col_y(cols, y_top);

        for (auto& card : tab_cards_[tab_idx]) {
            // Place card in shortest column
            int c = 0;
            for (int i = 1; i < cols; ++i) {
                if (col_y[i] < col_y[c]) c = i;
            }
            int cx = pad + c * (col_w + gap);
            int cy = col_y[c];
            int row_h = 34;
            int card_h = 44 + static_cast<int>(card.field_indices.size()) * row_h + 12;
            card.rc = {cx, cy, cx + col_w, cy + card_h};

            int fy = cy + 40;
            int label_w = std::min(220, col_w * 44 / 100);
            int ctrl_x = cx + 14 + label_w + 8;
            int ctrl_w = std::max(120, col_w - label_w - 36);

            for (size_t fi : card.field_indices) {
                auto& f = tab_fields_[tab_idx][fi];
                f.label_rc = {cx + 14, fy + 4, cx + 14 + label_w, fy + 28};
                int eff_w = f.is_color ? (ctrl_w - 34) : ctrl_w;
                f.ctrl_rc = {ctrl_x, fy + 2, ctrl_x + eff_w, fy + 27};
                if (f.is_color) {
                    f.swatch_rc = {ctrl_x + eff_w + 6, fy + 3, ctrl_x + ctrl_w, fy + 26};
                }
                if (f.ctrl) {
                    int h_ctrl = f.has_choices ? 220 : 25;
                    MoveWindow(f.ctrl, f.ctrl_rc.left, f.ctrl_rc.top - sy, eff_w, h_ctrl, TRUE);
                }
                fy += row_h;
            }
            col_y[c] = cy + card_h + gap;
        }

        int max_y = y_top;
        for (int cy : col_y) max_y = std::max(max_y, cy);
        content_h_[tab_idx] = max_y + 20;

        SCROLLINFO si{};
        si.cbSize = sizeof(si);
        si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        si.nMin = 0;
        si.nMax = std::max(0, content_h_[tab_idx] - 1);
        si.nPage = static_cast<UINT>(std::max(1L, rc.bottom - rc.top));
        int max_scroll = std::max(0, content_h_[tab_idx] - static_cast<int>(rc.bottom - rc.top));
        scroll_y_[tab_idx] = std::clamp(scroll_y_[tab_idx], 0, max_scroll);
        si.nPos = scroll_y_[tab_idx];
        SetScrollInfo(pane, SB_VERT, &si, TRUE);
        InvalidateRect(pane, nullptr, FALSE);
    }

    void scroll_pane_by(int tab_idx, int new_y) {
        HWND pane = scroll_pane_[tab_idx];
        if (!pane) return;
        RECT rc{};
        GetClientRect(pane, &rc);
        int max_scroll = std::max(0, content_h_[tab_idx] - static_cast<int>(rc.bottom - rc.top));
        scroll_y_[tab_idx] = std::clamp(new_y, 0, max_scroll);
        layout_scroll_pane(tab_idx);
    }

    void paint_scroll_pane(int tab_idx, HDC hdc, int w, int h) {
        HDC mem = CreateCompatibleDC(hdc);
        HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
        HGDIOBJ old_bmp = SelectObject(mem, bmp);

        {
            Gdiplus::Graphics g(mem);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

            COLORREF accent_cr = parse_hex_colorref(draft_cfg_.value("gui_accent_color", std::string("#fcee0a")), RGB(252, 238, 10));
            Gdiplus::SolidBrush bg_br(Gdiplus::Color(255, 10, 11, 16));
            g.FillRectangle(&bg_br, 0, 0, w, h);

            // Subtle optional CRT scanlines
            if (draft_cfg_.value("gfx_scanlines", true)) {
                Gdiplus::Pen scan_pen(Gdiplus::Color(14, 0, 240, 255), 1.0f);
                for (int y = 0; y < h; y += 4) {
                    g.DrawLine(&scan_pen, 0, y, w, y);
                }
            }

            int sy = scroll_y_[tab_idx];
            Gdiplus::FontFamily ff(L"Segoe UI");
            Gdiplus::Font f_hdr(&ff, 10.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
            Gdiplus::Font f_lbl(&ff, 9.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
            Gdiplus::Font f_star(&ff, 9.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
            Gdiplus::Font f_banner(&ff, 9.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);

            // Top section info strip inside scrollable viewport
            int banner_y = 10 - sy;
            if (banner_y + 36 >= 0 && banner_y <= h) {
                Gdiplus::SolidBrush b_br(Gdiplus::Color(255, 17, 21, 34));
                Gdiplus::Pen b_pen(Gdiplus::Color(180, 0, 240, 255), 1.0f);
                g.FillRectangle(&b_br, 16, banner_y, w - 32, 36);
                g.DrawRectangle(&b_pen, 16, banner_y, w - 32, 36);

                Gdiplus::SolidBrush cyan_br(Gdiplus::Color(255, 0, 240, 255));
                Gdiplus::SolidBrush yellow_br(colorref_to_gdip(accent_cr, 255));
                if (tab_idx == 0) {
                    auto t = engine_.tools();
                    std::string cli = build_record_command(draft_cfg_, t.ffmpeg.empty() ? "ffmpeg" : t.ffmpeg, true);
                    if (cli.size() > 115) cli = cli.substr(0, 112) + "...";
                    g.DrawString(L"LIVE CLI:", -1, &f_banner, Gdiplus::PointF(26.0f, static_cast<float>(banner_y + 9)), &yellow_br);
                    g.DrawString(utf8_to_wide(cli).c_str(), -1, &f_lbl, Gdiplus::PointF(96.0f, static_cast<float>(banner_y + 9)), &cyan_br);
                } else {
                    std::wstring info = L"ALL 140/140 SCHEMA SETTINGS ACTIVE  •  * = Restart Required (50 Keys)  •  Pure Native Win32 Desktop (0 HTTP Ports)";
                    g.DrawString(info.c_str(), -1, &f_banner, Gdiplus::PointF(26.0f, static_cast<float>(banner_y + 9)), &cyan_br);
                }
            }

            Gdiplus::SolidBrush card_br(Gdiplus::Color(255, 17, 19, 28));
            Gdiplus::Pen card_border(Gdiplus::Color(210, 0, 240, 255), 1.2f);
            Gdiplus::SolidBrush header_strip(Gdiplus::Color(255, 22, 27, 42));
            Gdiplus::SolidBrush title_br(colorref_to_gdip(accent_cr, 255));
            Gdiplus::SolidBrush lbl_br(Gdiplus::Color(255, 228, 234, 244));
            Gdiplus::SolidBrush star_br(Gdiplus::Color(255, 252, 238, 10));

            for (const auto& card : tab_cards_[tab_idx]) {
                int cy1 = card.rc.top - sy;
                int cy2 = card.rc.bottom - sy;
                if (cy2 < 0 || cy1 > h) continue;
                int cw = card.rc.right - card.rc.left;
                int ch = cy2 - cy1;

                // Card body
                g.FillRectangle(&card_br, static_cast<INT>(card.rc.left), cy1, cw, ch);
                g.FillRectangle(&header_strip, static_cast<INT>(card.rc.left), cy1, cw, 32);
                g.DrawRectangle(&card_border, static_cast<INT>(card.rc.left), cy1, cw, ch);

                // Cyberpunk corner accent bar on card header
                Gdiplus::SolidBrush acc_bar(colorref_to_gdip(accent_cr, 255));
                g.FillRectangle(&acc_bar, static_cast<INT>(card.rc.left), cy1, 4, 32);

                g.DrawString(card.title.c_str(), -1, &f_hdr,
                             Gdiplus::PointF(static_cast<float>(card.rc.left + 12), static_cast<float>(cy1 + 7)),
                             &title_br);

                Gdiplus::StringFormat sf;
                sf.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
                sf.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);

                for (size_t fi : card.field_indices) {
                    const auto& f = tab_fields_[tab_idx][fi];
                    int ly = f.label_rc.top - sy;
                    if (ly + 24 < 0 || ly > h) continue;

                    std::wstring wlbl = utf8_to_wide(f.label);
                    Gdiplus::RectF lr(static_cast<float>(f.label_rc.left), static_cast<float>(ly),
                                      static_cast<float>(f.label_rc.right - f.label_rc.left - 12), 22.0f);
                    g.DrawString(wlbl.c_str(), -1, &f_lbl, lr, &sf, &lbl_br);

                    if (f.is_restart) {
                        g.DrawString(L"*", -1, &f_star,
                                     Gdiplus::PointF(static_cast<float>(f.label_rc.right - 10), static_cast<float>(ly)),
                                     &star_br);
                    }

                    if (f.is_color) {
                        std::string hex = draft_cfg_.value(f.key, std::string("#fcee0a"));
                        COLORREF swc = parse_hex_colorref(hex, RGB(252, 238, 10));
                        Gdiplus::SolidBrush sbr(colorref_to_gdip(swc, 255));
                        Gdiplus::Pen spen(Gdiplus::Color(255, 240, 245, 255), 1.0f);
                        g.FillRectangle(&sbr, static_cast<INT>(f.swatch_rc.left), static_cast<INT>(f.swatch_rc.top - sy),
                                        static_cast<INT>(f.swatch_rc.right - f.swatch_rc.left),
                                        static_cast<INT>(f.swatch_rc.bottom - f.swatch_rc.top));
                        g.DrawRectangle(&spen, static_cast<INT>(f.swatch_rc.left), static_cast<INT>(f.swatch_rc.top - sy),
                                        static_cast<INT>(f.swatch_rc.right - f.swatch_rc.left),
                                        static_cast<INT>(f.swatch_rc.bottom - f.swatch_rc.top));
                    }
                }
            }
        }

        BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old_bmp);
        DeleteObject(bmp);
        DeleteDC(mem);
    }

    static LRESULT CALLBACK scroll_pane_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<NativeDesktopApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            self = reinterpret_cast<NativeDesktopApp*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            return TRUE;
        }
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
        int tab_idx = (hwnd == self->scroll_pane_[0]) ? 0 : 1;

        switch (msg) {
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT: {
                PAINTSTRUCT ps{};
                HDC hdc = BeginPaint(hwnd, &ps);
                RECT rc{};
                GetClientRect(hwnd, &rc);
                self->paint_scroll_pane(tab_idx, hdc, rc.right - rc.left, rc.bottom - rc.top);
                EndPaint(hwnd, &ps);
                return 0;
            }
            case WM_VSCROLL: {
                SCROLLINFO si{};
                si.cbSize = sizeof(si);
                si.fMask = SIF_ALL;
                GetScrollInfo(hwnd, SB_VERT, &si);
                int pos = si.nPos;
                switch (LOWORD(wp)) {
                    case SB_LINEUP:        pos -= 40; break;
                    case SB_LINEDOWN:      pos += 40; break;
                    case SB_PAGEUP:        pos -= static_cast<int>(si.nPage); break;
                    case SB_PAGEDOWN:      pos += static_cast<int>(si.nPage); break;
                    case SB_THUMBTRACK:    pos = si.nTrackPos; break;
                    case SB_THUMBPOSITION: pos = si.nTrackPos; break;
                }
                self->scroll_pane_by(tab_idx, pos);
                return 0;
            }
            case WM_MOUSEWHEEL: {
                int delta = GET_WHEEL_DELTA_WPARAM(wp);
                self->scroll_pane_by(tab_idx, self->scroll_y_[tab_idx] - (delta / 2));
                return 0;
            }
            case WM_CTLCOLOREDIT:
            case WM_CTLCOLORLISTBOX: {
                HDC hdc = reinterpret_cast<HDC>(wp);
                SetTextColor(hdc, RGB(242, 245, 250));
                SetBkColor(hdc, RGB(23, 27, 40));
                return reinterpret_cast<LRESULT>(self->br_input_);
            }
            case WM_CTLCOLORSTATIC:
            case WM_CTLCOLORBTN: {
                HDC hdc = reinterpret_cast<HDC>(wp);
                SetTextColor(hdc, RGB(230, 236, 248));
                SetBkColor(hdc, RGB(17, 19, 28));
                return reinterpret_cast<LRESULT>(self->br_panel_);
            }
            case WM_COMMAND: {
                int id = LOWORD(wp);
                int code = HIWORD(wp);
                if (id >= CID_FIELD_BASE && (code == EN_CHANGE || code == CBN_SELCHANGE || code == BN_CLICKED)) {
                    self->on_field_changed(tab_idx, id);
                }
                return 0;
            }
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    // Native Archive Export Popup Dialog
    static LRESULT CALLBACK archive_dlg_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<NativeDesktopApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            self = reinterpret_cast<NativeDesktopApp*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            return TRUE;
        }
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

        switch (msg) {
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT: {
                PAINTSTRUCT ps{};
                HDC hdc = BeginPaint(hwnd, &ps);
                RECT rc{};
                GetClientRect(hwnd, &rc);
                Gdiplus::Graphics g(hdc);
                g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                Gdiplus::SolidBrush bg(Gdiplus::Color(255, 14, 16, 24));
                g.FillRectangle(&bg, 0, 0, static_cast<INT>(rc.right), static_cast<INT>(rc.bottom));
                Gdiplus::Pen border(Gdiplus::Color(255, 252, 238, 10), 2.0f);
                g.DrawRectangle(&border, 1, 1, static_cast<INT>(rc.right - 2), static_cast<INT>(rc.bottom - 2));
                Gdiplus::SolidBrush hdr(Gdiplus::Color(255, 22, 26, 40));
                g.FillRectangle(&hdr, 2, 2, static_cast<INT>(rc.right - 4), 42);
                Gdiplus::FontFamily ff(L"Segoe UI");
                Gdiplus::Font ft(&ff, 11.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
                Gdiplus::Font fs(&ff, 9.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
                Gdiplus::SolidBrush yel(Gdiplus::Color(255, 252, 238, 10));
                Gdiplus::SolidBrush cyn(Gdiplus::Color(255, 0, 240, 255));
                g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
                Gdiplus::Font fr(&ff, 9.5f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
                Gdiplus::SolidBrush wht(Gdiplus::Color(255, 242, 245, 250));
                g.DrawString(L"[A] ARCHIVE LOGS EXPORTER", -1, &ft, Gdiplus::PointF(16.0f, 11.0f), &yel);
                g.DrawString(L"1. Select Log Levels:", -1, &fs, Gdiplus::PointF(18.0f, 56.0f), &cyn);
                g.DrawString(L"2. Select Export Mode:", -1, &fs, Gdiplus::PointF(18.0f, 120.0f), &cyn);
                const wchar_t* rlabels[3] = {
                    L"Individual Files (Uncompressed Folder)",
                    L"Individual Files (Compressed .ZIP Archive)",
                    L"Accumulated Single Log (Compressed .ZIP)"
                };
                for (int i = 0; i < 3; ++i) {
                    g.DrawString(rlabels[i], -1, &fr, Gdiplus::PointF(44.0f, static_cast<float>(145 + i * 26)), &wht);
                }
                EndPaint(hwnd, &ps);
                return 0;
            }
            case WM_LBUTTONDOWN: {
                int y = static_cast<short>(HIWORD(lp));
                for (int i = 0; i < 3; ++i) {
                    if (y >= 142 + i * 26 && y <= 166 + i * 26) {
                        for (int j = 0; j < 3; ++j) {
                            if (self->arch_rad_[j]) SendMessageW(self->arch_rad_[j], BM_SETCHECK, (j == i) ? BST_CHECKED : BST_UNCHECKED, 0);
                        }
                        break;
                    }
                }
                return 0;
            }
            case WM_CTLCOLORSTATIC:
            case WM_CTLCOLORBTN: {
                HDC hdc = reinterpret_cast<HDC>(wp);
                SetTextColor(hdc, RGB(242, 245, 250));
                SetBkColor(hdc, RGB(14, 16, 24));
                return reinterpret_cast<LRESULT>(self->br_panel_);
            }
            case WM_COMMAND: {
                int id = LOWORD(wp);
                if (id == 8101) { // Export Now
                    std::vector<std::string> lvs;
                    const char* names[4] = {"TRACE", "INFO", "WARNING", "ERROR"};
                    for (int i = 0; i < 4; ++i) {
                        if (self->arch_chk_[i] && SendMessageW(self->arch_chk_[i], BM_GETCHECK, 0, 0) == BST_CHECKED) {
                            lvs.push_back(names[i]);
                        }
                    }
                    if (lvs.empty()) lvs = {"ERROR", "WARNING", "INFO"};
                    std::string mode = "Individual";
                    bool do_zip = false;
                    if (self->arch_rad_[1] && SendMessageW(self->arch_rad_[1], BM_GETCHECK, 0, 0) == BST_CHECKED) {
                        mode = "Individual"; do_zip = true;
                    } else if (self->arch_rad_[2] && SendMessageW(self->arch_rad_[2], BM_GETCHECK, 0, 0) == BST_CHECKED) {
                        mode = "Accumulated"; do_zip = true;
                    }
                    auto res = log_hub().export_logs_by_levels(app_paths().app_dir, lvs, mode, do_zip);
                    std::string msg_txt = "Exported: " + std::filesystem::path(res.value("path", std::string(""))).filename().string();
                    if (self->arch_status_) SetWindowTextW(self->arch_status_, utf8_to_wide(msg_txt).c_str());
                    self->set_status(msg_txt);
                } else if (id == 8102) {
                    ShowWindow(hwnd, SW_HIDE);
                }
                return 0;
            }
            case WM_CLOSE:
                ShowWindow(hwnd, SW_HIDE);
                return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    void toggle_archive_dialog(bool show) {
        if (!show) {
            if (archive_dlg_ && IsWindow(archive_dlg_)) ShowWindow(archive_dlg_, SW_HIDE);
            return;
        }
        if (!archive_dlg_ || !IsWindow(archive_dlg_)) {
            static std::atomic<bool> reg{false};
            const wchar_t* cls = L"WIR_ArchivePopupWnd";
            if (!reg.exchange(true)) {
                WNDCLASSEXW wc{};
                wc.cbSize = sizeof(wc);
                wc.lpfnWndProc = archive_dlg_proc;
                wc.hInstance = GetModuleHandleW(nullptr);
                wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
                wc.lpszClassName = cls;
                RegisterClassExW(&wc);
            }
            RECT wr{};
            GetWindowRect(hwnd_, &wr);
            int dw = 440, dh = 295;
            int dx = wr.left + ((wr.right - wr.left) - dw) / 2;
            int dy = wr.top + ((wr.bottom - wr.top) - dh) / 2;
            archive_dlg_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, cls, L"Archive Logs Exporter",
                                           WS_POPUP | WS_VISIBLE, dx, dy, dw, dh, hwnd_, nullptr, GetModuleHandleW(nullptr), this);
            HINSTANCE hi = GetModuleHandleW(nullptr);
            const wchar_t* lnames[4] = {L"TRACE", L"INFO", L"WARNING", L"ERROR"};
            for (int i = 0; i < 4; ++i) {
                arch_chk_[i] = CreateWindowW(L"BUTTON", lnames[i], WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                             20 + i * 100, 82, 92, 24, archive_dlg_,
                                             reinterpret_cast<HMENU>(static_cast<intptr_t>(8010 + i)), hi, nullptr);
                SendMessageW(arch_chk_[i], WM_SETFONT, reinterpret_cast<WPARAM>(font_ui_), TRUE);
                SendMessageW(arch_chk_[i], BM_SETCHECK, BST_CHECKED, 0);
                SetWindowTheme(arch_chk_[i], L"DarkMode_Explorer", nullptr);
            }
            for (int i = 0; i < 3; ++i) {
                DWORD style = WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | (i == 0 ? WS_GROUP : 0);
                arch_rad_[i] = CreateWindowW(L"BUTTON", L"", style,
                                             20, 144 + i * 26, 20, 22, archive_dlg_,
                                             reinterpret_cast<HMENU>(static_cast<intptr_t>(8020 + i)), hi, nullptr);
                SetWindowTheme(arch_rad_[i], L"DarkMode_Explorer", nullptr);
            }
            SendMessageW(arch_rad_[1], BM_SETCHECK, BST_CHECKED, 0);

            arch_status_ = CreateWindowW(L"STATIC", L"Ready — 1:1 parity with in-memory per-level rings",
                                         WS_CHILD | WS_VISIBLE, 20, 226, 400, 20, archive_dlg_, nullptr, hi, nullptr);
            SendMessageW(arch_status_, WM_SETFONT, reinterpret_cast<WPARAM>(font_small_), TRUE);

            arch_btn_go_ = CreateWindowW(L"BUTTON", L"Export Archive Now", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                         20, 250, 180, 32, archive_dlg_, reinterpret_cast<HMENU>(static_cast<intptr_t>(8101)), hi, nullptr);
            arch_btn_close_ = CreateWindowW(L"BUTTON", L"Close", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                            320, 250, 100, 32, archive_dlg_, reinterpret_cast<HMENU>(static_cast<intptr_t>(8102)), hi, nullptr);
            for (HWND b : {arch_btn_go_, arch_btn_close_}) {
                SendMessageW(b, WM_SETFONT, reinterpret_cast<WPARAM>(font_bold_), TRUE);
                SetWindowTheme(b, L"DarkMode_Explorer", nullptr);
            }
        }
        ShowWindow(archive_dlg_, SW_SHOWNORMAL);
        SetForegroundWindow(archive_dlg_);
        InvalidateRect(archive_dlg_, nullptr, TRUE);
    }

    void rebuild_main_buttons(int w, int h) {
        main_btns_.clear();
        bool rec = engine_.is_running();

        // Header right-side buttons (compact responsive widths so zero overlap at 880px+)
        int bx = w - 16;
        auto add_hdr_btn = [&](int id, const std::wstring& txt, int bw, COLORREF bg, COLORREF bgh, COLORREF bd, COLORREF fg, bool glow = false) {
            bx -= bw;
            main_btns_.push_back({id, {bx, 18, bx + bw, 56}, txt, bg, bgh, bd, fg, false, glow, true});
            bx -= 8;
        };
        add_hdr_btn(BTN_TRIM_RAM,   L"Trim RAM",  84, RGB(24, 28, 44),  RGB(38, 46, 68),  RGB(0, 240, 255), RGB(0, 240, 255));
        add_hdr_btn(BTN_DASHBOARD,  L"Dashboard", 94, RGB(24, 28, 44),  RGB(38, 46, 68),  RGB(0, 240, 255), RGB(242, 245, 250));
        add_hdr_btn(BTN_SAVE_CLIP,  L"Save Clip", 92, RGB(252, 238, 10),RGB(255, 246, 72),RGB(0, 240, 255), RGB(10, 11, 16), true);
        add_hdr_btn(BTN_TOGGLE_REC, rec ? L"Stop Rec" : L"Start Rec", 92,
                    rec ? RGB(176, 22, 54) : RGB(0, 168, 198),
                    rec ? RGB(214, 30, 68) : RGB(0, 214, 240),
                    rec ? RGB(255, 64, 100) : RGB(0, 240, 255),
                    rec ? RGB(255, 255, 255) : RGB(10, 11, 16));

        // Navigation tabs
        const wchar_t* tlabels[4] = {
            L"MEDIA METRICS (54)",
            L"SYSTEM SETTINGS (86)",
            L"LOGS & ARCHIVE",
            L"HELP REFERENCE (50)"
        };
        int tx = 16;
        for (int i = 0; i < 4; ++i) {
            int tw = 196;
            bool act = (active_tab_ == i);
            main_btns_.push_back({
                BTN_TAB_0 + i, {tx, HEADER_H + 4, tx + tw, HEADER_H + TABBAR_H},
                tlabels[i],
                act ? RGB(24, 30, 48) : RGB(14, 16, 24),
                RGB(30, 38, 58),
                act ? RGB(252, 238, 10) : RGB(40, 48, 68),
                act ? RGB(252, 238, 10) : RGB(164, 178, 200),
                false, false, true
            });
            tx += tw + 8;
        }

        // Bottom Save Bar buttons
        int fy = h - FOOTER_H + 10;
        main_btns_.push_back({BTN_SAVE_CFG,   {w - 156, fy, w - 16,  fy + 34}, L"Save & Apply",   RGB(252, 238, 10), RGB(255, 246, 80), RGB(0, 240, 255), RGB(10, 11, 16), false, true, true});
        main_btns_.push_back({BTN_REVERT_CFG, {w - 266, fy, w - 166, fy + 34}, L"Revert",         RGB(26, 31, 46),   RGB(38, 46, 68),   RGB(0, 240, 255), RGB(242, 245, 250), false, false, true});
        main_btns_.push_back({BTN_RESET_DEF,  {w - 406, fy, w - 276, fy + 34}, L"Reset Defaults", RGB(52, 22, 30),   RGB(78, 30, 42),   RGB(255, 0, 60),  RGB(255, 190, 200), false, false, true});

        // Logs toolbar buttons (only visible on Tab 2)
        if (active_tab_ == 2) {
            int ty = HEADER_H + TABBAR_H + 10;
            const wchar_t* lv_names[4] = {L"TRACE", L"INFO", L"WARNING", L"ERROR"};
            COLORREF lv_cols[4] = {RGB(136, 153, 176), RGB(0, 240, 255), RGB(252, 238, 10), RGB(255, 0, 60)};
            int lx = 16;
            for (int i = 0; i < 4; ++i) {
                bool on = log_filter_[i];
                main_btns_.push_back({
                    BTN_LOG_TRACE + i, {lx, ty, lx + 92, ty + 32}, lv_names[i],
                    on ? RGB(26, 34, 52) : RGB(15, 17, 24),
                    RGB(36, 46, 68),
                    on ? lv_cols[i] : RGB(52, 58, 74),
                    on ? lv_cols[i] : RGB(100, 110, 128),
                    false, false, true
                });
                lx += 98;
            }
            // Right side of Logs toolbar: Verify CRC32, Clear, and Glowing [A] Archive Button (contrast-locked!)
            main_btns_.push_back({BTN_LOG_VERIFY, {w - 314, ty, w - 186, ty + 32}, L"Verify CRC32", RGB(22, 42, 44), RGB(28, 60, 64), RGB(0, 255, 159), RGB(0, 255, 159), false, false, true});
            main_btns_.push_back({BTN_LOG_CLEAR,  {w - 178, ty, w - 102, ty + 32}, L"Clear",        RGB(32, 36, 48), RGB(48, 54, 72), RGB(110, 122, 146), RGB(242, 245, 250), false, false, true});
            // Glowing yellow [A] Archive button — lock_hover=true guarantees #fcee0a + bold black A + #00f0ff border on hover!
            main_btns_.push_back({BTN_LOG_ARCHIVE,{w - 94,  ty, w - 16,  ty + 32}, L"[A] Archive",  RGB(252, 238, 10), RGB(252, 238, 10), RGB(0, 240, 255), RGB(10, 11, 16), true, true, true});
        }

        // Help Reference toolbar buttons (only visible on Tab 3)
        if (active_tab_ == 3) {
            int ty = HEADER_H + TABBAR_H + 10;
            const std::pair<std::string, std::wstring> cats[6] = {
                {"all",     L"All (50)"},
                {"video",   L"Video (17)"},
                {"audio",   L"Audio (14)"},
                {"segment", L"Segment (11)"},
                {"ring",    L"Ring (4)"},
                {"capture", L"Capture (4)"}
            };
            int hx = 16;
            for (int i = 0; i < 6; ++i) {
                bool on = (help_cat_ == cats[i].first);
                int bw = (i == 3) ? 108 : 96;
                main_btns_.push_back({
                    BTN_HELP_ALL + i, {hx, ty, hx + bw, ty + 32}, cats[i].second,
                    on ? RGB(26, 36, 58) : RGB(15, 17, 24),
                    RGB(36, 48, 74),
                    on ? RGB(252, 238, 10) : RGB(52, 60, 78),
                    on ? RGB(252, 238, 10) : RGB(180, 194, 214),
                    false, false, true
                });
                hx += bw + 6;
            }
            main_btns_.push_back({BTN_HELP_COPY, {w - 156, ty, w - 16, ty + 32}, L"Copy Example", RGB(252, 238, 10), RGB(255, 246, 72), RGB(0, 240, 255), RGB(10, 11, 16), false, true, true});
        }
    }

    void switch_tab(int idx) {
        active_tab_ = std::clamp(idx, 0, 3);
        if (scroll_pane_[0]) ShowWindow(scroll_pane_[0], active_tab_ == 0 ? SW_SHOW : SW_HIDE);
        if (scroll_pane_[1]) ShowWindow(scroll_pane_[1], active_tab_ == 1 ? SW_SHOW : SW_HIDE);
        if (log_search_)  ShowWindow(log_search_,  active_tab_ == 2 ? SW_SHOW : SW_HIDE);
        if (log_list_)    ShowWindow(log_list_,    active_tab_ == 2 ? SW_SHOW : SW_HIDE);
        if (help_search_) ShowWindow(help_search_, active_tab_ == 3 ? SW_SHOW : SW_HIDE);
        if (help_list_)   ShowWindow(help_list_,   active_tab_ == 3 ? SW_SHOW : SW_HIDE);

        if (active_tab_ == 2) refresh_logs_view();
        if (active_tab_ == 3) populate_help_list();

        RECT rc{};
        GetClientRect(hwnd_, &rc);
        layout_main(rc.right - rc.left, rc.bottom - rc.top);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void layout_main(int w, int h) {
        rebuild_main_buttons(w, h);
        int body_y = HEADER_H + TABBAR_H + 4;
        int body_h = std::max(120, h - body_y - FOOTER_H);

        for (int i = 0; i < 2; ++i) {
            if (scroll_pane_[i]) {
                MoveWindow(scroll_pane_[i], 0, body_y, w, body_h, TRUE);
                layout_scroll_pane(i);
            }
        }

        if (log_search_) MoveWindow(log_search_, 416, HEADER_H + TABBAR_H + 12, std::max(120, w - 742), 28, TRUE);
        if (log_list_)   MoveWindow(log_list_, 16, HEADER_H + TABBAR_H + 52, std::max(200, w - 32), std::max(100, body_h - 58), TRUE);

        if (help_search_) MoveWindow(help_search_, 640, HEADER_H + TABBAR_H + 12, std::max(120, w - 808), 28, TRUE);
        int hlist_w = std::clamp(w * 38 / 100, 300, 460);
        if (help_list_)   MoveWindow(help_list_, 16, HEADER_H + TABBAR_H + 52, hlist_w, std::max(100, body_h - 58), TRUE);
        help_detail_rc_ = {16 + hlist_w + 16, HEADER_H + TABBAR_H + 52, w - 16, h - FOOTER_H - 10};
    }

    void paint_main(HDC hdc, int w, int h) {
        HDC mem = CreateCompatibleDC(hdc);
        HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
        HGDIOBJ old_bmp = SelectObject(mem, bmp);

        {
            Gdiplus::Graphics g(mem);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

            // Base Night City canvas
            Gdiplus::SolidBrush bg(Gdiplus::Color(255, 10, 11, 16));
            g.FillRectangle(&bg, 0, 0, w, h);

            // Header panel with subtle gradient
            Gdiplus::LinearGradientBrush hdr_br(
                Gdiplus::Point(0, 0), Gdiplus::Point(w, HEADER_H),
                Gdiplus::Color(255, 18, 21, 34), Gdiplus::Color(255, 12, 14, 22));
            g.FillRectangle(&hdr_br, 0, 0, w, HEADER_H);
            Gdiplus::Pen cyan_pen(Gdiplus::Color(255, 0, 240, 255), 1.5f);
            g.DrawLine(&cyan_pen, 0, HEADER_H - 1, w, HEADER_H - 1);

            // Top Cyberpunk yellow accent bar
            Gdiplus::SolidBrush yellow_br(Gdiplus::Color(255, 252, 238, 10));
            g.FillRectangle(&yellow_br, 0, 0, w, 3);

            Gdiplus::FontFamily ff(L"Segoe UI");
            Gdiplus::Font f_title(&ff, 13.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
            Gdiplus::Font f_pill(&ff, 8.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
            Gdiplus::Font f_tele(&ff, 8.5f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
            Gdiplus::Font f_btn(&ff, 9.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
            Gdiplus::Font f_stat(&ff, 9.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);

            Gdiplus::SolidBrush white_br(Gdiplus::Color(255, 242, 245, 250));
            Gdiplus::SolidBrush cyan_br(Gdiplus::Color(255, 0, 240, 255));
            Gdiplus::SolidBrush muted_br(Gdiplus::Color(255, 142, 158, 184));
            Gdiplus::SolidBrush ok_br(Gdiplus::Color(255, 0, 255, 159));
            Gdiplus::SolidBrush err_br(Gdiplus::Color(255, 255, 0, 60));

            g.DrawString(L"WINDOWS INSTANT REPLAY", -1, &f_title, Gdiplus::PointF(60.0f, 13.0f), &white_br);

            // Version pill
            Gdiplus::SolidBrush pill_bg(Gdiplus::Color(255, 22, 34, 48));
            g.FillRectangle(&pill_bg, 294, 15, 108, 20);
            g.DrawRectangle(&cyan_pen, 294, 15, 108, 20);
            g.DrawString(L"v5.0.0 NATIVE", -1, &f_pill, Gdiplus::PointF(304.0f, 18.0f), &cyan_br);

            // Recording status pill
            bool rec = engine_.is_running();
            Gdiplus::SolidBrush st_bg(rec ? Gdiplus::Color(255, 68, 12, 26) : Gdiplus::Color(255, 16, 36, 44));
            Gdiplus::Pen st_pen(rec ? Gdiplus::Color(255, 255, 0, 60) : Gdiplus::Color(255, 0, 255, 159), 1.2f);
            g.FillRectangle(&st_bg, 410, 15, 106, 20);
            g.DrawRectangle(&st_pen, 410, 15, 106, 20);
            g.DrawString(rec ? L"● RECORDING" : L"● STANDBY", -1, &f_pill, Gdiplus::PointF(420.0f, 18.0f), rec ? &err_br : &ok_br);

            // Live telemetry line (clipped before right-side action buttons)
            auto st = engine_.status_json();
            double rss = process_rss_mb(0);
            uint64_t fram = free_ram_mb();
            char tbuf[256];
            std::snprintf(tbuf, sizeof(tbuf), "FPS: %.1f  |  Buf: %.1fs / %ds  |  RAM: %.1f MB  |  Free: %llu MB  |  0 HTTP",
                          st.value("fps", 0.0), st.value("buffer_seconds", 0.0),
                          cfg_.value("buffer_seconds", 300), rss,
                          static_cast<unsigned long long>(fram));
            Gdiplus::StringFormat sf_tele;
            sf_tele.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
            sf_tele.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
            g.DrawString(utf8_to_wide(tbuf).c_str(), -1, &f_tele,
                         Gdiplus::RectF(60.0f, 44.0f, static_cast<float>(std::max(200, w - 472)), 20.0f),
                         &sf_tele, &muted_br);

            // Tab bar background
            Gdiplus::SolidBrush tb_bg(Gdiplus::Color(255, 12, 14, 20));
            g.FillRectangle(&tb_bg, 0, HEADER_H, w, TABBAR_H);
            Gdiplus::Pen sep_pen(Gdiplus::Color(255, 34, 42, 62), 1.0f);
            g.DrawLine(&sep_pen, 0, HEADER_H + TABBAR_H, w, HEADER_H + TABBAR_H);

            // Footer Save Bar
            int fy = h - FOOTER_H;
            Gdiplus::SolidBrush ft_bg(Gdiplus::Color(255, 16, 18, 28));
            g.FillRectangle(&ft_bg, 0, fy, w, FOOTER_H);
            g.DrawLine(&cyan_pen, 0, fy, w, fy);
            g.DrawString(utf8_to_wide(status_msg_).c_str(), -1, &f_stat, Gdiplus::PointF(18.0f, static_cast<float>(fy + 18)), &cyan_br);

            // Render Help Reference detail card on Tab 3
            if (active_tab_ == 3) {
                Gdiplus::SolidBrush cbg(Gdiplus::Color(255, 17, 19, 28));
                g.FillRectangle(&cbg, static_cast<INT>(help_detail_rc_.left), static_cast<INT>(help_detail_rc_.top),
                                static_cast<INT>(help_detail_rc_.right - help_detail_rc_.left),
                                static_cast<INT>(help_detail_rc_.bottom - help_detail_rc_.top));
                g.DrawRectangle(&cyan_pen, static_cast<INT>(help_detail_rc_.left), static_cast<INT>(help_detail_rc_.top),
                                static_cast<INT>(help_detail_rc_.right - help_detail_rc_.left),
                                static_cast<INT>(help_detail_rc_.bottom - help_detail_rc_.top));

                if (selected_help_ >= 0 && selected_help_ < static_cast<int>(filtered_help_.size())) {
                    const auto& hi = all_help_[filtered_help_[selected_help_]];
                    float x = static_cast<float>(help_detail_rc_.left + 20);
                    float y = static_cast<float>(help_detail_rc_.top + 18);
                    float mw = static_cast<float>(help_detail_rc_.right - help_detail_rc_.left - 40);

                    Gdiplus::Font f_ht(&ff, 14.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
                    Gdiplus::Font f_hs(&ff, 10.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
                    Gdiplus::Font f_hb(&ff, 9.5f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
                    Gdiplus::FontFamily mono(L"Consolas");
                    Gdiplus::Font f_hm(&mono, 9.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);

                    g.DrawString(utf8_to_wide(hi.name + "  —  " + hi.title).c_str(), -1, &f_ht, Gdiplus::RectF(x, y, mw, 34.0f), nullptr, &yellow_br);
                    y += 40.0f;

                    auto draw_sec = [&](const wchar_t* hdr_txt, const std::string& body_txt, Gdiplus::Brush* br) {
                        g.DrawString(hdr_txt, -1, &f_hs, Gdiplus::PointF(x, y), &cyan_br);
                        y += 22.0f;
                        g.DrawString(utf8_to_wide(body_txt).c_str(), -1, &f_hb, Gdiplus::RectF(x, y, mw, 72.0f), nullptr, br);
                        y += 66.0f;
                    };
                    draw_sec(L"WHAT IT IS", hi.what, &white_br);
                    draw_sec(L"BEST USE CASE", hi.use_case, &ok_br);
                    draw_sec(L"STRENGTHS & CAVEATS", hi.caveats, &white_br);

                    g.DrawString(L"EXAMPLE FFMPEG FLAGS", -1, &f_hs, Gdiplus::PointF(x, y), &cyan_br);
                    y += 24.0f;
                    Gdiplus::SolidBrush code_bg(Gdiplus::Color(255, 10, 12, 20));
                    g.FillRectangle(&code_bg, static_cast<int>(x), static_cast<int>(y), static_cast<int>(mw), 44);
                    g.DrawRectangle(&sep_pen, static_cast<int>(x), static_cast<int>(y), static_cast<int>(mw), 44);
                    g.DrawString(utf8_to_wide(hi.example).c_str(), -1, &f_hm, Gdiplus::RectF(x + 10.0f, y + 10.0f, mw - 20.0f, 30.0f), nullptr, &yellow_br);
                }
            }

            // Render all custom interactive Cyberpunk buttons
            Gdiplus::StringFormat sf;
            sf.SetAlignment(Gdiplus::StringAlignmentCenter);
            sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);

            for (const auto& b : main_btns_) {
                if (!b.visible) continue;
                bool hov = (b.id == hover_btn_id_);
                COLORREF fill_c = (hov && !b.lock_hover) ? b.bg_hover : b.bg;
                Gdiplus::SolidBrush br(colorref_to_gdip(fill_c, 255));
                Gdiplus::Pen pen(colorref_to_gdip(b.border, 255), (b.glow || hov) ? 2.0f : 1.2f);
                int bw = b.rc.right - b.rc.left;
                int bh = b.rc.bottom - b.rc.top;
                g.FillRectangle(&br, static_cast<INT>(b.rc.left), static_cast<INT>(b.rc.top), bw, bh);
                g.DrawRectangle(&pen, static_cast<INT>(b.rc.left), static_cast<INT>(b.rc.top), bw, bh);

                // Active tab bottom neon underline
                if (b.id >= BTN_TAB_0 && b.id <= BTN_TAB_3 && (b.id - BTN_TAB_0) == active_tab_) {
                    Gdiplus::SolidBrush ubar(Gdiplus::Color(255, 252, 238, 10));
                    g.FillRectangle(&ubar, static_cast<INT>(b.rc.left), static_cast<INT>(b.rc.bottom - 3), bw, 3);
                }

                Gdiplus::SolidBrush tbr(colorref_to_gdip(b.fg, 255));
                Gdiplus::RectF rf(static_cast<float>(b.rc.left), static_cast<float>(b.rc.top),
                                  static_cast<float>(bw), static_cast<float>(bh));
                g.DrawString(b.text.c_str(), -1, &f_btn, rf, &sf, &tbr);
            }
        }

        // Draw crisp 38x38 custom application icon in header
        if (icon_big_) {
            DrawIconEx(mem, 14, 18, icon_big_, 38, 38, 0, nullptr, DI_NORMAL);
        }

        BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old_bmp);
        DeleteObject(bmp);
        DeleteDC(mem);
    }

    void handle_button_click(int id) {
        if (id >= BTN_TAB_0 && id <= BTN_TAB_3) {
            switch_tab(id - BTN_TAB_0);
            return;
        }
        switch (id) {
            case BTN_TOGGLE_REC: {
                if (engine_.is_running()) {
                    engine_.stop();
                    tray_.set_tooltip(L"Windows Instant Replay v5.0.0 — Standby");
                    set_status("Recording stopped");
                } else {
                    bool ok = engine_.start(false);
                    tray_.set_tooltip(ok ? L"Windows Instant Replay v5.0.0 — Recording" : L"Windows Instant Replay v5.0.0 — Standby");
                    set_status(ok ? "Recording started" : "Recording failed to start (check FFmpeg / capture settings)");
                }
                RECT rc{}; GetClientRect(hwnd_, &rc);
                rebuild_main_buttons(rc.right - rc.left, rc.bottom - rc.top);
                InvalidateRect(hwnd_, nullptr, FALSE);
                break;
            }
            case BTN_SAVE_CLIP: {
                auto res = engine_.save_clip_now();
                if (res.value("ok", false)) {
                    set_status("Saved clip: " + res.value("name", std::string("")));
                } else {
                    set_status("Save clip: " + res.value("error", std::string("not recording")));
                }
                break;
            }
            case BTN_DASHBOARD:
                dashboard_.open(cfg_, engine_.tools(), false);
                set_status("Opened Native Desktop Dashboard & Universal FFmpeg Video Player");
                break;
            case BTN_TRIM_RAM: {
                double before = process_rss_mb(0);
                trim_working_set();
                double after = process_rss_mb(0);
                char buf[128];
                std::snprintf(buf, sizeof(buf), "Win32 EmptyWorkingSet RAM Trimmed: %.2f MB -> %.2f MB", before, after);
                log_hub().log("INFO", "resources", buf);
                set_status(buf);
                InvalidateRect(hwnd_, nullptr, FALSE);
                break;
            }
            case BTN_SAVE_CFG: {
                auto problems = validate_all(draft_cfg_);
                if (!problems.empty()) {
                    set_status("Validation error: " + problems[0]);
                } else {
                    cfg_ = draft_cfg_;
                    save_config(cfg_, app_paths().config_path);
                    engine_.set_config(cfg_);
                    apply_self_resources(cfg_);
                    set_start_with_windows(cfg_.value("start_with_windows", false));
                    log_hub().log("INFO", "gui", "Settings saved to " + app_paths().config_path.string());
                    set_status("Saved & Applied all 140 settings to wir_config.json");
                }
                break;
            }
            case BTN_REVERT_CFG:
                draft_cfg_ = cfg_;
                sync_controls_from_draft(0);
                sync_controls_from_draft(1);
                set_status("Reverted unsaved changes");
                InvalidateRect(hwnd_, nullptr, FALSE);
                break;
            case BTN_RESET_DEF:
                draft_cfg_ = default_settings();
                sync_controls_from_draft(0);
                sync_controls_from_draft(1);
                set_status("Loaded factory defaults (click Save & Apply to commit)");
                InvalidateRect(hwnd_, nullptr, FALSE);
                break;
            case BTN_LOG_TRACE:
            case BTN_LOG_INFO:
            case BTN_LOG_WARN:
            case BTN_LOG_ERR: {
                int i = id - BTN_LOG_TRACE;
                log_filter_[i] = !log_filter_[i];
                RECT rc{}; GetClientRect(hwnd_, &rc);
                rebuild_main_buttons(rc.right - rc.left, rc.bottom - rc.top);
                refresh_logs_view();
                InvalidateRect(hwnd_, nullptr, FALSE);
                break;
            }
            case BTN_LOG_VERIFY: {
                log_hub().flush_and_checkpoint();
                auto rep = verify_log_file(log_hub().log_path());
                char buf[160];
                std::snprintf(buf, sizeof(buf), "CRC32 Integrity %s: %llu lines, %llu checkpoint(s), %llu failure(s)",
                              rep.ok ? "VERIFIED OK" : "FAILED",
                              static_cast<unsigned long long>(rep.lines),
                              static_cast<unsigned long long>(rep.checkpoints),
                              static_cast<unsigned long long>(rep.checkpoint_failures));
                set_status(buf);
                break;
            }
            case BTN_LOG_CLEAR:
                if (log_list_) SendMessageW(log_list_, LB_RESETCONTENT, 0, 0);
                log_rows_.clear();
                set_status("Log view cleared (on-disk logs/wcpp23_log_*.log preserved)");
                break;
            case BTN_LOG_ARCHIVE:
                toggle_archive_dialog(true);
                break;
            case BTN_HELP_ALL:
            case BTN_HELP_VID:
            case BTN_HELP_AUD:
            case BTN_HELP_SEG:
            case BTN_HELP_RING:
            case BTN_HELP_CAP: {
                const char* cats[6] = {"all", "video", "audio", "segment", "ring", "capture"};
                help_cat_ = cats[id - BTN_HELP_ALL];
                RECT rc{}; GetClientRect(hwnd_, &rc);
                rebuild_main_buttons(rc.right - rc.left, rc.bottom - rc.top);
                populate_help_list();
                break;
            }
            case BTN_HELP_COPY: {
                if (selected_help_ >= 0 && selected_help_ < static_cast<int>(filtered_help_.size())) {
                    const std::string& ex = all_help_[filtered_help_[selected_help_]].example;
                    std::wstring wex = utf8_to_wide(ex);
                    if (OpenClipboard(hwnd_)) {
                        EmptyClipboard();
                        HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, (wex.size() + 1) * sizeof(wchar_t));
                        if (hg) {
                            memcpy(GlobalLock(hg), wex.c_str(), (wex.size() + 1) * sizeof(wchar_t));
                            GlobalUnlock(hg);
                            SetClipboardData(CF_UNICODETEXT, hg);
                        }
                        CloseClipboard();
                    }
                    set_status("Copied example flags to clipboard");
                }
                break;
            }
        }
    }

    static LRESULT CALLBACK main_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<NativeDesktopApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            self = reinterpret_cast<NativeDesktopApp*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            return TRUE;
        }
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

        switch (msg) {
            case WM_GETMINMAXINFO: {
                auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
                mmi->ptMinTrackSize.x = 880;
                mmi->ptMinTrackSize.y = 600;
                return 0;
            }
            case WM_SIZE:
                if (wp != SIZE_MINIMIZED) {
                    self->layout_main(LOWORD(lp), HIWORD(lp));
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT: {
                PAINTSTRUCT ps{};
                HDC hdc = BeginPaint(hwnd, &ps);
                RECT rc{};
                GetClientRect(hwnd, &rc);
                self->paint_main(hdc, rc.right - rc.left, rc.bottom - rc.top);
                EndPaint(hwnd, &ps);
                return 0;
            }
            case WM_MOUSEMOVE: {
                POINT pt{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
                int hit = 0;
                for (const auto& b : self->main_btns_) {
                    if (b.visible && PtInRect(&b.rc, pt)) { hit = b.id; break; }
                }
                if (hit != self->hover_btn_id_) {
                    self->hover_btn_id_ = hit;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                SetCursor(LoadCursorW(nullptr, hit ? IDC_HAND : IDC_ARROW));
                return 0;
            }
            case WM_LBUTTONDOWN: {
                POINT pt{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
                for (const auto& b : self->main_btns_) {
                    if (b.visible && PtInRect(&b.rc, pt)) {
                        self->handle_button_click(b.id);
                        break;
                    }
                }
                return 0;
            }
            case WM_MEASUREITEM: {
                auto* mis = reinterpret_cast<MEASUREITEMSTRUCT*>(lp);
                if (mis->CtlID == CID_LOG_LIST) { mis->itemHeight = 20; return TRUE; }
                if (mis->CtlID == CID_HELP_LIST) { mis->itemHeight = 26; return TRUE; }
                break;
            }
            case WM_DRAWITEM: {
                auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
                if (dis->CtlID == CID_LOG_LIST && dis->itemID < self->log_rows_.size()) {
                    const auto& e = self->log_rows_[dis->itemID];
                    bool sel = (dis->itemState & ODS_SELECTED) != 0;
                    HBRUSH br = CreateSolidBrush(sel ? RGB(30, 40, 62) : ((dis->itemID % 2 == 0) ? RGB(11, 13, 20) : RGB(15, 18, 27)));
                    FillRect(dis->hDC, &dis->rcItem, br);
                    DeleteObject(br);
                    SetBkMode(dis->hDC, TRANSPARENT);
                    HGDIOBJ old_f = SelectObject(dis->hDC, self->font_mono_);
                    COLORREF col = RGB(220, 228, 240);
                    if (e.level == "ERROR") col = RGB(255, 64, 96);
                    else if (e.level == "WARNING") col = RGB(252, 238, 10);
                    else if (e.level == "INFO") col = RGB(0, 240, 255);
                    else if (e.level == "TRACE") col = RGB(136, 153, 176);
                    SetTextColor(dis->hDC, col);
                    std::string line = format_timestamp(e.ts, false) + " | " + e.level + " | " + e.component + " | " + e.message;
                    std::wstring wl = utf8_to_wide(line);
                    RECT tr = dis->rcItem;
                    tr.left += 8;
                    DrawTextW(dis->hDC, wl.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    SelectObject(dis->hDC, old_f);
                    return TRUE;
                }
                if (dis->CtlID == CID_HELP_LIST && dis->itemID < self->filtered_help_.size()) {
                    const auto& hi = self->all_help_[self->filtered_help_[dis->itemID]];
                    bool sel = (dis->itemState & ODS_SELECTED) != 0;
                    HBRUSH br = CreateSolidBrush(sel ? RGB(30, 44, 70) : ((dis->itemID % 2 == 0) ? RGB(13, 15, 23) : RGB(17, 20, 30)));
                    FillRect(dis->hDC, &dis->rcItem, br);
                    DeleteObject(br);
                    SetBkMode(dis->hDC, TRANSPARENT);
                    HGDIOBJ old_f = SelectObject(dis->hDC, self->font_ui_);
                    SetTextColor(dis->hDC, sel ? RGB(252, 238, 10) : RGB(230, 236, 246));
                    std::wstring wl = utf8_to_wide("[" + hi.cat + "]  " + hi.name + "  —  " + hi.title);
                    RECT tr = dis->rcItem;
                    tr.left += 10;
                    DrawTextW(dis->hDC, wl.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    SelectObject(dis->hDC, old_f);
                    return TRUE;
                }
                break;
            }
            case WM_CTLCOLOREDIT:
            case WM_CTLCOLORLISTBOX: {
                HDC hdc = reinterpret_cast<HDC>(wp);
                SetTextColor(hdc, RGB(242, 245, 250));
                SetBkColor(hdc, RGB(23, 27, 40));
                return reinterpret_cast<LRESULT>(self->br_input_);
            }
            case WM_COMMAND: {
                int id = LOWORD(wp);
                int code = HIWORD(wp);
                if (id == CID_LOG_SEARCH && code == EN_CHANGE) {
                    self->refresh_logs_view();
                    return 0;
                }
                if (id == CID_HELP_SEARCH && code == EN_CHANGE) {
                    self->populate_help_list();
                    return 0;
                }
                if (id == CID_HELP_LIST && code == LBN_SELCHANGE) {
                    self->selected_help_ = static_cast<int>(SendMessageW(self->help_list_, LB_GETCURSEL, 0, 0));
                    InvalidateRect(hwnd, &self->help_detail_rc_, FALSE);
                    return 0;
                }
                // System Tray context menu commands
                switch (id) {
                    case TRAY_CMD_SHOW:
                        ShowWindow(hwnd, SW_SHOWNORMAL);
                        SetForegroundWindow(hwnd);
                        return 0;
                    case TRAY_CMD_TOGGLE:
                        self->handle_button_click(BTN_TOGGLE_REC);
                        return 0;
                    case TRAY_CMD_SAVE_CLIP:
                        self->handle_button_click(BTN_SAVE_CLIP);
                        return 0;
                    case TRAY_CMD_DASHBOARD:
                        self->handle_button_click(BTN_DASHBOARD);
                        return 0;
                    case TRAY_CMD_TOAST_TEST:
                        self->toast_.show("Instant Replay — Clip Saved", "Replay_Preview_Cyberpunk2077.mp4 (60 s)", self->cfg_, 2600);
                        return 0;
                    case TRAY_CMD_OPEN_CLIPS:
                        open_path(resolve_clip_dir(self->cfg_));
                        return 0;
                    case TRAY_CMD_TRIM_RAM:
                        self->handle_button_click(BTN_TRIM_RAM);
                        return 0;
                    case TRAY_CMD_QUIT:
                        self->force_quit_ = true;
                        DestroyWindow(hwnd);
                        return 0;
                }
                break;
            }
            case WM_WIR_TRAYICON: {
                UINT ev = LOWORD(lp);
                if (ev == WM_LBUTTONUP || ev == WM_LBUTTONDBLCLK || ev == NIN_SELECT) {
                    ShowWindow(hwnd, SW_SHOWNORMAL);
                    SetForegroundWindow(hwnd);
                } else if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) {
                    self->tray_.show_context_menu(hwnd, self->engine_.is_running());
                }
                return 0;
            }
            case WM_TIMER:
                if (wp == TIMER_TELEMETRY) {
                    if (self->active_tab_ == 2) self->refresh_logs_view();
                    RECT hdr{0, 0, 1400, HEADER_H};
                    InvalidateRect(hwnd, &hdr, FALSE);
                }
                return 0;
            // Automation / LBBDSA control messages
            case WM_WIR_SWITCH_TAB:
                self->switch_tab(static_cast<int>(wp));
                return 0;
            case WM_WIR_OPEN_ARCHIVE_DLG:
                self->toggle_archive_dialog(wp != 0);
                return 0;
            case WM_WIR_OPEN_DASHBOARD:
                self->dashboard_.open(self->cfg_, self->engine_.tools(), false);
                return 0;
            case WM_WIR_PREVIEW_TOAST:
                self->toast_.show("Instant Replay — Clip Saved", "Replay_Cyberpunk2077_60fps.mp4 (60 s)", self->cfg_, 3000);
                return 0;
            case WM_WIR_TRIM_RAM:
                self->handle_button_click(BTN_TRIM_RAM);
                return 0;
            case WM_WIR_VERIFY_LOGS:
                self->handle_button_click(BTN_LOG_VERIFY);
                return 0;
            case WM_WIR_QUIT_APP:
                self->force_quit_ = true;
                DestroyWindow(hwnd);
                return 0;
            case WM_CLOSE:
                if (!self->force_quit_ && self->cfg_.value("close_to_tray", true) && self->tray_.is_installed()) {
                    ShowWindow(hwnd, SW_HIDE);
                    if (self->cfg_.value("trim_memory_in_tray", true)) {
                        trim_working_set();
                    }
                    log_hub().log("INFO", "gui", "Window hidden to System Tray");
                    return 0;
                }
                DestroyWindow(hwnd);
                return 0;
            case WM_DESTROY:
                KillTimer(hwnd, TIMER_TELEMETRY);
                self->dashboard_.close_and_stop();
                self->tray_.remove();
                PostQuitMessage(0);
                return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

public:
    NativeDesktopApp(nlohmann::json& cfg, ReplayEngine& engine, NativeClipToast& toast, HotkeyManager& hotkeys)
        : cfg_(cfg), draft_cfg_(cfg), engine_(engine), toast_(toast), hotkeys_(hotkeys)
    {
        auto t = engine_.tools();
        if (t.ok()) ff_ver_ = ffmpeg_version(t.ffmpeg);
        init_help_items();
    }

    ~NativeDesktopApp() {
        tray_.remove();
        if (icon_big_) DestroyIcon(icon_big_);
        if (icon_small_) DestroyIcon(icon_small_);
        if (font_ui_) DeleteObject(font_ui_);
        if (font_bold_) DeleteObject(font_bold_);
        if (font_small_) DeleteObject(font_small_);
        if (font_mono_) DeleteObject(font_mono_);
        if (br_canvas_) DeleteObject(br_canvas_);
        if (br_panel_) DeleteObject(br_panel_);
        if (br_input_) DeleteObject(br_input_);
    }

    HWND hwnd() const { return hwnd_; }
    bool tray_installed() const { return tray_.is_installed(); }

    int run(bool start_minimized = false) {
        HINSTANCE hi = GetModuleHandleW(nullptr);
        INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES};
        InitCommonControlsEx(&icc);

        icon_big_   = load_app_icon(38);
        icon_small_ = load_app_icon(16);
        font_ui_    = CreateFontW(16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        font_bold_  = CreateFontW(16, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        font_small_ = CreateFontW(14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        font_mono_  = CreateFontW(15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
        br_canvas_  = CreateSolidBrush(RGB(10, 11, 16));
        br_panel_   = CreateSolidBrush(RGB(17, 19, 28));
        br_input_   = CreateSolidBrush(RGB(23, 27, 40));

        const wchar_t* main_cls = L"WIR_NativeDesktopMainWnd";
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = main_wnd_proc;
        wc.hInstance = hi;
        wc.hIcon = icon_big_;
        wc.hIconSm = icon_small_;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = main_cls;
        RegisterClassExW(&wc);

        const wchar_t* pane_cls = L"WIR_SettingsScrollPane";
        WNDCLASSEXW pwc{};
        pwc.cbSize = sizeof(pwc);
        pwc.lpfnWndProc = scroll_pane_proc;
        pwc.hInstance = hi;
        pwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        pwc.lpszClassName = pane_cls;
        RegisterClassExW(&pwc);

        int sw = GetSystemMetrics(SM_CXSCREEN);
        int sh = GetSystemMetrics(SM_CYSCREEN);
        int win_w = std::min(1280, std::max(960, sw - 80));
        int win_h = std::min(820, std::max(640, sh - 80));
        int wx = std::max(0, (sw - win_w) / 2);
        int wy = std::max(0, (sh - win_h) / 2);

        hwnd_ = CreateWindowExW(0, main_cls, L"Windows Instant Replay v5.0.0 — Cyberpunk 2077 2.5D HUD",
                                WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                wx, wy, win_w, win_h, nullptr, nullptr, hi, this);
        if (!hwnd_) return 1;

        BOOL dark = TRUE;
        DwmSetWindowAttribute(hwnd_, 20, &dark, sizeof(dark));
        SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon_big_));
        SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon_small_));

        // Install System Tray Icon
        tray_.create(hwnd_, L"Windows Instant Replay v5.0.0 — Ready");

        // Create Scrollable Settings Panes (Tab 0 & Tab 1)
        for (int i = 0; i < 2; ++i) {
            scroll_pane_[i] = CreateWindowExW(0, pane_cls, L"",
                                              WS_CHILD | WS_VSCROLL | WS_CLIPCHILDREN | (i == 0 ? WS_VISIBLE : 0),
                                              0, 0, 100, 100, hwnd_, nullptr, hi, this);
            build_settings_tab_controls(i, scroll_pane_[i]);
        }

        // Create Logs Tab Controls (Tab 2)
        log_search_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL,
                                      0, 0, 200, 28, hwnd_, reinterpret_cast<HMENU>(static_cast<intptr_t>(CID_LOG_SEARCH)), hi, nullptr);
        SendMessageW(log_search_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Search logs..."));
        log_list_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
                                    WS_CHILD | WS_VSCROLL | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT,
                                    0, 0, 200, 200, hwnd_, reinterpret_cast<HMENU>(static_cast<intptr_t>(CID_LOG_LIST)), hi, nullptr);

        // Create Help Reference Tab Controls (Tab 3)
        help_search_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL,
                                       0, 0, 200, 28, hwnd_, reinterpret_cast<HMENU>(static_cast<intptr_t>(CID_HELP_SEARCH)), hi, nullptr);
        SendMessageW(help_search_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Filter 50 codec/container entries..."));
        help_list_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
                                     WS_CHILD | WS_VSCROLL | LBS_NOTIFY | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT,
                                     0, 0, 200, 200, hwnd_, reinterpret_cast<HMENU>(static_cast<intptr_t>(CID_HELP_LIST)), hi, nullptr);

        for (HWND c : {log_search_, log_list_, help_search_, help_list_}) {
            SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font_ui_), TRUE);
            SetWindowTheme(c, L"DarkMode_Explorer", nullptr);
        }

        // Wire Dashboard global hotkey to native Desktop Dashboard
        hotkeys_.set("dashboard", cfg_.value("dashboard_hotkey", std::string("ctrl+shift+f11")), [this] {
            if (hwnd_) PostMessageW(hwnd_, WM_WIR_OPEN_DASHBOARD, 0, 0);
        });

        RECT rc{};
        GetClientRect(hwnd_, &rc);
        layout_main(rc.right - rc.left, rc.bottom - rc.top);

        SetTimer(hwnd_, TIMER_TELEMETRY, 1000, nullptr);
        log_hub().log("INFO", "gui", "Pure Native Windows C++23 Desktop UI initialized (140 settings, 50 help entries, System Tray active, 0 HTTP ports)");

        if (!start_minimized) {
            ShowWindow(hwnd_, SW_SHOWNORMAL);
            UpdateWindow(hwnd_);
        }

        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return 0;
    }
};

#endif // _WIN32

} // namespace wir
