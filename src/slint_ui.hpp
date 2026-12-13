#pragma once
/**
 * Pure Native Slint 1.19.1 + C++23 Desktop Host for Windows Instant Replay v9.1.0-cpp23.
 *
 * - ZERO WebView2, ZERO Chromium/Edge subprocesses, ZERO HTTP ports (0 listening sockets)
 * - 100% 1:1 Graphical, Setting (140/140), Group (17/17), Dropdown, '?' Popover, Help Drawer (50/50),
 *   and Logs Console Parity with Original Python Instant Replay (PySide6)
 * - Thread-safe background marshaling via slint::invoke_from_event_loop + ComponentWeakHandle
 * - Dedicated hidden Win32 Helper HWND (WIR_SlintTrayHelperWnd) for NOTIFYICON_VERSION_4 tray icon,
 *   TaskbarCreated recovery, WTS session lock/unlock tracking, and LBBDSA automation hooks
 * - Native GDI+ focus-safe ClipToast / TogglePopup + Custom-drawn Cyberpunk 2077 Clips Dashboard
 */

#ifdef _WIN32

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <iomanip>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <commdlg.h>
#include <dwmapi.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windows.h>
#include <wtsapi32.h>

#include "main_window.h" // Generated at compile time by slint_target_sources(ui/main_window.slint)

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

namespace wir {

inline constexpr UINT WM_WIR_SWITCH_TAB      = WM_APP + 50; // wParam: 0=media, 1=system, 2=logs
inline constexpr UINT WM_WIR_TOGGLE_HELP     = WM_APP + 52; // wParam: 1=open, 0=close
inline constexpr UINT WM_WIR_OPEN_DASH       = WM_APP + 53;
inline constexpr UINT WM_WIR_PREV_TOAST      = WM_APP + 54; // wParam: 0=clip, 1=toggle
inline constexpr UINT WM_WIR_SAVE_CLIP       = WM_APP + 56;
inline constexpr UINT WM_WIR_OPEN_FIELD_HELP = WM_APP + 57; // wParam: 0=video_encoder, 1=fps, 2=close
inline constexpr UINT WM_WIR_OPEN_DROPDOWN   = WM_APP + 58; // wParam: 0=video_encoder, 1=fps, 2=close
inline constexpr UINT WM_WIR_RESTORE_MAIN    = WM_APP + 59;
inline constexpr UINT WM_WIR_SCROLL_TAB      = WM_APP + 60; // wParam: 0=top, 1=bottom
inline constexpr UINT WM_WIR_OPEN_LOG_MENU   = WM_APP + 61; // wParam: 0=close, 1=export, 2=filter
inline constexpr UINT WM_WIR_OPEN_PROFILES   = WM_APP + 62; // wParam: 0=close, 1=open

namespace slint_detail {

inline std::string fmt_log_ts(double epoch_s) {
    std::time_t secs = static_cast<std::time_t>(epoch_s);
    int ms = static_cast<int>((epoch_s - static_cast<double>(secs)) * 1000.0);
    if (ms < 0) ms = 0;
    if (ms > 999) ms = 999;
    std::tm lt{};
    localtime_s(&lt, &secs);
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d.%03d", lt.tm_hour, lt.tm_min, lt.tm_sec, ms);
    return std::string(buf);
}

inline slint::SharedString sstr(const std::string& s) {
    return slint::SharedString(std::string_view(s));
}

inline std::string to_std(const slint::SharedString& s) {
    return std::string(s.data(), s.size());
}

inline slint::Color parse_hex_color(const std::string& hex, slint::Color fallback = slint::Color::from_rgb_uint8(0, 240, 255)) {
    if (hex.size() == 7 && hex[0] == '#') {
        auto hex2 = [](char a, char b) -> uint8_t {
            auto v = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
                if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
                return 0;
            };
            return static_cast<uint8_t>((v(a) << 4) | v(b));
        };
        return slint::Color::from_rgb_uint8(hex2(hex[1], hex[2]), hex2(hex[3], hex[4]), hex2(hex[5], hex[6]));
    }
    return fallback;
}

inline std::string json_val_to_str(const nlohmann::json& v) {
    if (v.is_string()) return v.get<std::string>();
    if (v.is_boolean()) return v.get<bool>() ? "true" : "false";
    if (v.is_number_integer()) return std::to_string(v.get<int64_t>());
    if (v.is_number_float()) {
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(2) << v.get<double>();
        std::string s = oss.str();
        while (s.size() > 1 && s.back() == '0' && s[s.size() - 2] != '.') s.pop_back();
        return s;
    }
    return v.dump();
}

struct GroupDef {
    std::string id;
    std::string title;
    std::vector<std::string> keys;
    std::string note_text;
    std::string note_kind;
    std::string action1_id;
    std::string action1_label;
    std::string action2_id;
    std::string action2_label;
};

inline const std::vector<GroupDef>& media_left_defs() {
    static const std::vector<GroupDef> defs = {
        {"g_cap", "Screen capture",
         {"capture", "capture_window", "monitor", "region", "draw_mouse", "fps", "resolution"},
         "Native DXGI Desktop Duplication runs in-process with zero external ffmpeg.exe.", "info",
         "selftest", "Test capture now (3 s)", "", ""},
        {"g_vid", "Video encoding",
         {"video_encoder", "rate_control", "video_bitrate", "max_bitrate", "quality", "preset", "tune", "profile", "zero_copy", "extra_video_args", "segment_format"},
         "", "",
         "test_all_codecs", "Test video + audio + segment codecs together", "", ""},
        {"g_out", "Buffer and clip output",
         {"buffer_seconds", "clip_seconds", "buffer_mode", "ring_format", "keyframe_seconds", "ring_storage", "ring_size_mb",
          "save_seconds", "container", "clip_video_codec", "clip_faststart", "clip_audio", "filename_template",
          "filename_include_window", "embed_metadata", "clip_retention_count", "clip_retention_gb", "notify_sound"},
         "Tokens: {process}, {window}, and strftime codes such as %Y-%m-%d_%H-%M-%S.", "info",
         "", "", "", ""},
    };
    return defs;
}

inline const std::vector<GroupDef>& media_right_defs() {
    static const std::vector<GroupDef> defs = {
        {"g_res", "Capture recovery (fullscreen games, resolution changes)",
         {"capture_retry", "capture_retry_max", "capture_stall_seconds"},
         "When a fullscreen game changes display mode, capture restarts automatically while preserving the rolling buffer.", "info",
         "", "", "", ""},
        {"g_aud", "Audio encoding",
         {"audio_codec", "audio_bitrate", "audio_sample_rate", "audio_channels", "audio_gain_db", "audio_offset_ms", "extra_audio_args"},
         "In-process libav* 9.1 automatically transcodes MPEG-TS s302m PCM to AAC when saving to .mp4.", "info",
         "", "", "", ""},
    };
    return defs;
}

inline const std::vector<GroupDef>& sys_left_defs() {
    static const std::vector<GroupDef> defs = {
        {"g1", "Behaviour & Cyberpunk 2077 2.5D HUD Graphics",
         {"record_on_launch", "close_to_tray", "start_minimized", "start_with_windows", "tray_notifications",
          "tray_animation", "tray_anim_period_ms", "gui_accent_color", "tray_icon_color", "gfx_aa_mode",
          "gfx_aniso_level", "gfx_hud_tilt", "gfx_chromatic_aberration", "gfx_scanlines"},
         "", "", "", "", "", ""},
        {"g2", "Hotkeys",
         {"hotkey", "toggle_hotkey", "dashboard_hotkey"},
         "Registered globally via Win32 RegisterHotKey with automatic WH_KEYBOARD_LL fallback on conflicts.", "info",
         "", "", "", ""},
        {"g4", "Audio device",
         {"audio_source", "audio_device", "follow_default_audio", "audio_follow_interval", "dshow_device"},
         "", "",
         "scan_devices", "Rescan Audio Devices", "", ""},
        {"g6", "Dashboard overlay (Universal Video Player)",
         {"dashboard_monitor", "dashboard_opacity", "dashboard_bg_color", "dashboard_accent_color",
          "dashboard_fade_in_ms", "dashboard_fade_out_ms", "dashboard_thumb_size", "dashboard_sort",
          "dashboard_volume", "player_backend", "dashboard_external_fallback"},
         "Custom-drawn Cyberpunk 2077 2.5D HUD Clips Dashboard with embedded in-process libav* playback.", "info",
         "preview_dash", "Preview dashboard", "", ""},
        {"g8", "Process Profiling & Per-Game Colors",
         {"auto_mode", "auto_processes", "auto_start_delay", "auto_stop_delay", "auto_poll_interval", "process_profiles"},
         "Define per-process profiles with custom Buffer Size, Clip Size, Auto-Record toggle, and per-game accent colors.", "info",
         "", "", "", ""},
        {"g10", "Logging",
         {"log_level", "log_max_size_mb", "log_backups", "log_compress", "log_rotate_on_start", "log_integrity", "log_fsync_seconds"},
         "Changing the logging level starts a fresh timestamped logs/wcpp23_log_DD-MM-YYYY_HH-MM-SS-MS.log file immediately on save.", "warn",
         "verify_logs", "Verify log integrity", "open_folder", "Open tool folder"},
    };
    return defs;
}

inline const std::vector<GroupDef>& sys_right_defs() {
    static const std::vector<GroupDef> defs = {
        {"g_res_sys", "Resources (what this program may use)",
         {"proc_priority", "ffmpeg_priority", "cpu_affinity", "ffmpeg_affinity", "encoder_threads",
          "filter_threads", "background_threads", "low_io_priority", "ram_limit_mb", "trim_memory_in_tray", "gpu_encoder_index"},
         "Keep the recorder off game cores or set ring_storage=memory for zero disk writes while gaming.", "warn",
         "detect_gpus", "Detect GPUs", "", ""},
        {"g3", "FFmpeg / libav* location",
         {"ffmpeg_source", "ffmpeg_dir", "ffmpeg_channel", "ffmpeg_package", "ffmpeg_connections",
          "ffmpeg_check_updates", "loglevel", "ffmpeg_report", "stats_interval"},
         "Embedded in-process FFmpeg libav* 9.1 SDK active (0 external ffmpeg.exe / ffprobe.exe required).", "info",
         "", "", "", ""},
        {"g5", "Pop-up control (clip saved + recording on / off)",
         {"notifier_enabled", "notifier_thumbnail", "notifier_show_process", "notifier_position", "notifier_x", "notifier_y",
          "notifier_margin", "notifier_monitor", "notifier_duration", "notifier_opacity", "notifier_scale",
          "notifier_corner_radius", "notifier_accent", "notifier_animation", "notifier_roll_edge",
          "notifier_fade_in_ms", "notifier_fade_out_ms", "notifier_click_action", "save_popup_start",
          "toggle_popup", "toggle_popup_duration"},
         "Non-activating GDI+ WS_EX_NOACTIVATE overlays never steal focus from fullscreen games.", "info",
         "preview_toast", "Preview clip pop-up", "preview_status", "Preview on / off pop-up"},
        {"g7", "Overlays over fullscreen games",
         {"overlay_fullscreen_mode", "dashboard_capture_keys"},
         "Both overlays are created with WS_EX_NOACTIVATE so clicking them can never take focus away from a game.", "info",
         "", "", "", ""},
        {"g9", "Folders",
         {"work_dir", "segment_dir", "clip_dir"},
         "", "",
         "open_folder", "Open tool folder", "", ""},
    };
    return defs;
}

inline int count_all_mapped_keys() {
    std::set<std::string> keys = {"record_cmd_override", "save_cmd_override"};
    for (const auto* list : {&media_left_defs(), &media_right_defs(), &sys_left_defs(), &sys_right_defs()}) {
        for (const auto& g : *list) {
            for (const auto& k : g.keys) keys.insert(k);
        }
    }
    return static_cast<int>(keys.size());
}

} // namespace slint_detail

class SlintDesktopApp {
    nlohmann::json& cfg_;
    nlohmann::json draft_cfg_;
    ReplayEngine& engine_;
    NativeClipToast& toast_;
    HotkeyManager& hotkeys_;
    ProcessWatcher& watcher_;

    slint::ComponentHandle<MainWindow> ui_;
    NativeDashboardWindow dashboard_;
    SystemTrayIcon tray_;
    HICON icon_big_ = nullptr;
    HICON icon_sm_ = nullptr;
    HWND helper_hwnd_ = nullptr;
    UINT wm_taskbar_created_ = 0;

    std::atomic<bool> stop_bg_{false};
    std::thread helper_thread_;
    std::thread telemetry_thread_;

    std::unordered_map<std::string, nlohmann::json> schema_map_;
    std::set<std::string> restart_keys_;
    std::vector<std::string> audio_devices_;
    bool log_cleared_ = false;
    uint64_t cleared_before_seq_ = 0;


    static std::string pick_color_win32(const std::string& cur_hex) {
        static COLORREF custom_colors[16] = {
            RGB(0,240,255), RGB(252,238,10), RGB(255,0,60), RGB(53,105,220),
            RGB(142,160,188), RGB(38,43,56), RGB(17,19,28), RGB(255,255,255)
        };
        COLORREF init_c = RGB(0, 240, 255);
        if (cur_hex.size() == 7 && cur_hex[0] == '#') {
            auto c = slint_detail::parse_hex_color(cur_hex);
            init_c = RGB(c.red(), c.green(), c.blue());
        }
        CHOOSECOLORW cc{};
        cc.lStructSize = sizeof(cc);
        cc.lpCustColors = custom_colors;
        cc.rgbResult = init_c;
        cc.Flags = CC_FULLOPEN | CC_RGBINIT;
        if (ChooseColorW(&cc)) {
            char buf[16]{};
            std::snprintf(buf, sizeof(buf), "#%02x%02x%02x",
                          GetRValue(cc.rgbResult), GetGValue(cc.rgbResult), GetBValue(cc.rgbResult));
            return std::string(buf);
        }
        return {};
    }

    void refresh_profiles_modal() {
        std::vector<ProcessProfileItem> items;
        if (draft_cfg_.contains("process_profiles") && draft_cfg_["process_profiles"].is_object()) {
            for (auto it = draft_cfg_["process_profiles"].begin(); it != draft_cfg_["process_profiles"].end(); ++it) {
                if (!it.value().is_object()) continue;
                const auto& o = it.value();
                ProcessProfileItem pi{};
                pi.exe_name = slint_detail::sstr(it.key());
                pi.buffer_s = slint_detail::sstr(std::to_string(o.value("buffer_seconds", 300)));
                pi.clip_s = slint_detail::sstr(std::to_string(o.value("clip_seconds", 60)));
                pi.auto_record = o.value("auto_record", true);
                std::string acc = o.value("accent_color", std::string("#00f0ff"));
                pi.accent_hex = slint_detail::sstr(acc);
                pi.accent_color = slint_detail::parse_hex_color(acc);
                items.push_back(std::move(pi));
            }
        }
        ui_->set_profile_items(std::make_shared<slint::VectorModel<ProcessProfileItem>>(std::move(items)));
    }

    void capture_hotkey_async(const std::string& key) {
        ui_->set_banner_kind(slint_detail::sstr("warn"));
        ui_->set_banner_text(slint_detail::sstr("Press your desired hotkey combination for '" + key + "' within 5 seconds..."));
        std::thread([this, key, weak = slint::ComponentWeakHandle<MainWindow>(ui_)] {
            auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            std::string captured;
            while (std::chrono::steady_clock::now() < deadline && !stop_bg_.load()) {
                bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
                bool alt  = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
                bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
                int found_vk = 0;
                for (int vk = VK_F1; vk <= VK_F12; ++vk) {
                    if (GetAsyncKeyState(vk) & 0x8000) { found_vk = vk; break; }
                }
                if (!found_vk) {
                    for (int vk = 'A'; vk <= 'Z'; ++vk) {
                        if ((ctrl || alt) && (GetAsyncKeyState(vk) & 0x8000)) { found_vk = vk; break; }
                    }
                }
                if (found_vk) {
                    std::string combo;
                    if (ctrl) combo += "ctrl+";
                    if (alt) combo += "alt+";
                    if (shift) combo += "shift+";
                    if (found_vk >= VK_F1 && found_vk <= VK_F12) combo += "f" + std::to_string(found_vk - VK_F1 + 1);
                    else combo += static_cast<char>(std::tolower(found_vk));
                    captured = combo;
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(25));
            }
            slint::invoke_from_event_loop([this, weak, key, captured] {
                if (auto opt = weak.lock()) {
                    auto& ui = *opt;
                    if (!captured.empty()) {
                        update_draft_value(key, captured);
                        refresh_all_forms();
                        ui->set_banner_kind(slint_detail::sstr("info"));
                        ui->set_banner_text(slint_detail::sstr("Captured hotkey '" + captured + "' for " + key + " — click Save settings to apply."));
                    } else {
                        ui->set_banner_kind(slint_detail::sstr("warn"));
                        ui->set_banner_text(slint_detail::sstr("Hotkey capture timed out (no key pressed)."));
                    }
                }
            });
        }).detach();
    }

    static std::string browse_for_folder(HWND owner, const std::string& title) {
        std::string out;
        BROWSEINFOW bi{};
        std::wstring wt = utf8_to_wide(title);
        bi.hwndOwner = owner;
        bi.lpszTitle = wt.c_str();
        bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
        if (pidl) {
            wchar_t path[MAX_PATH]{};
            if (SHGetPathFromIDListW(pidl, path)) out = wide_to_utf8(path);
            CoTaskMemFree(pidl);
        }
        return out;
    }

    static void copy_to_clipboard(HWND owner, const std::string& text) {
        std::wstring w = utf8_to_wide(text);
        if (OpenClipboard(owner)) {
            EmptyClipboard();
            size_t bytes = (w.size() + 1) * sizeof(wchar_t);
            HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes);
            if (h) {
                if (void* p = GlobalLock(h)) {
                    memcpy(p, w.c_str(), bytes);
                    GlobalUnlock(h);
                    SetClipboardData(CF_UNICODETEXT, h);
                }
            }
            CloseClipboard();
        }
    }

    void init_schema_map() {
        auto parsed = nlohmann::json::parse(EMBEDDED_SCHEMA_JSON);
        for (const auto& s : parsed["settings"]) {
            schema_map_[s["key"].get<std::string>()] = s;
        }
        restart_keys_ = restart_keys_set();
    }

    FieldItem make_field_item(const std::string& key) const {
        FieldItem item{};
        item.key = slint_detail::sstr(key);
        auto it = schema_map_.find(key);
        std::string label = key;
        std::string help;
        std::string def_s;
        std::string ftype = "str";
        bool has_choices = false;
        bool has_presets = false;
        if (it != schema_map_.end()) {
            const auto& sp = it->second;
            label = sp.value("label", key);
            help = sp.value("help", std::string(""));
            def_s = slint_detail::json_val_to_str(sp.value("default", nlohmann::json("")));
            ftype = sp.value("type", std::string("str"));
            has_choices = sp.contains("choices") && sp["choices"].is_array() && !sp["choices"].empty();
            has_presets = sp.contains("presets") && sp["presets"].is_array() && !sp["presets"].empty();
        }
        item.label = slint_detail::sstr(label);
        item.help_text = slint_detail::sstr(help);
        item.default_val = slint_detail::sstr(def_s);
        item.restart_req = restart_keys_.count(key) > 0;
        item.has_choices = has_choices || has_presets;

        nlohmann::json cur = draft_cfg_.contains(key) ? draft_cfg_[key] : nlohmann::json("");
        std::string cur_s = slint_detail::json_val_to_str(cur);
        item.value = slint_detail::sstr(cur_s);
        item.checked = cur.is_boolean() ? cur.get<bool>() : false;
        item.swatch_color = slint_detail::parse_hex_color(cur_s);

        // Determine exact 1:1 widget kind
        if (ftype == "bool") {
            item.kind = slint_detail::sstr("toggle");
        } else if (key == "video_encoder") {
            item.kind = slint_detail::sstr("codec");
            item.codec_cat = slint_detail::sstr("video");
            item.has_choices = true;
        } else if (key == "audio_codec") {
            item.kind = slint_detail::sstr("codec");
            item.codec_cat = slint_detail::sstr("audio");
            item.has_choices = true;
        } else if (key == "segment_format") {
            item.kind = slint_detail::sstr("codec");
            item.codec_cat = slint_detail::sstr("segment");
            item.has_choices = true;
        } else if (key == "ring_format") {
            item.kind = slint_detail::sstr("codec");
            item.codec_cat = slint_detail::sstr("ring");
            item.has_choices = true;
        } else if (key == "capture") {
            item.kind = slint_detail::sstr("select");
            item.codec_cat = slint_detail::sstr("capture");
            item.has_choices = true;
        } else if (key == "audio_device") {
            item.kind = slint_detail::sstr("combo");
            item.has_choices = true;
        } else if (key == "process_profiles") {
            item.kind = slint_detail::sstr("profiles");
            if (cur.is_object() && !cur.empty()) {
                item.value = slint_detail::sstr(std::to_string(cur.size()) + " profile(s) configured");
            } else {
                item.value = slint_detail::sstr("{}");
            }
        } else if (key == "hotkey" || key == "toggle_hotkey" || key == "dashboard_hotkey") {
            item.kind = slint_detail::sstr("hotkey");
        } else if (key == "work_dir" || key == "segment_dir" || key == "clip_dir" || key == "ffmpeg_dir") {
            item.kind = slint_detail::sstr("path");
        } else if (key.find("color") != std::string::npos || key == "notifier_accent") {
            item.kind = slint_detail::sstr("color");
        } else if (has_choices) {
            item.kind = slint_detail::sstr("select");
        } else if (has_presets) {
            item.kind = slint_detail::sstr("combo");
        } else {
            item.kind = slint_detail::sstr("text");
        }
        return item;
    }

    std::shared_ptr<slint::VectorModel<GroupSection>> build_group_model(const std::vector<slint_detail::GroupDef>& defs) const {
        std::vector<GroupSection> sections;
        sections.reserve(defs.size());
        for (const auto& gd : defs) {
            GroupSection gs{};
            gs.id = slint_detail::sstr(gd.id);
            gs.title = slint_detail::sstr(gd.title);
            gs.note_text = slint_detail::sstr(gd.note_text);
            gs.note_kind = slint_detail::sstr(gd.note_kind);
            gs.action1_id = slint_detail::sstr(gd.action1_id);
            gs.action1_label = slint_detail::sstr(gd.action1_label);
            gs.action2_id = slint_detail::sstr(gd.action2_id);
            gs.action2_label = slint_detail::sstr(gd.action2_label);
            std::vector<FieldItem> fields;
            fields.reserve(gd.keys.size());
            for (const auto& k : gd.keys) fields.push_back(make_field_item(k));
            gs.fields = std::make_shared<slint::VectorModel<FieldItem>>(std::move(fields));
            sections.push_back(std::move(gs));
        }
        return std::make_shared<slint::VectorModel<GroupSection>>(std::move(sections));
    }

    void refresh_all_forms() {
        ui_->set_media_left_groups(build_group_model(slint_detail::media_left_defs()));
        ui_->set_media_right_groups(build_group_model(slint_detail::media_right_defs()));
        ui_->set_sys_left_groups(build_group_model(slint_detail::sys_left_defs()));
        ui_->set_sys_right_groups(build_group_model(slint_detail::sys_right_defs()));
        auto tools = engine_.tools();
        ui_->set_record_cmd_preview(slint_detail::sstr(build_record_command(draft_cfg_, tools.ffmpeg, true, false)));
        ui_->set_save_cmd_preview(slint_detail::sstr(build_save_command(draft_cfg_, tools.ffmpeg, "{input}", "{output}", true)));
        bool dirty = (draft_cfg_ != cfg_);
        ui_->set_has_unsaved_changes(dirty);
        ui_->set_save_status_text(slint_detail::sstr(dirty ? "Unsaved changes — click Save settings to apply." : "All settings saved."));
    }

    void open_dropdown_for_key(const std::string& key) {
        std::vector<DropdownChoice> choices;
        std::string cur_s = draft_cfg_.contains(key) ? slint_detail::json_val_to_str(draft_cfg_[key]) : "";
        std::string title = key;
        if (auto it = schema_map_.find(key); it != schema_map_.end()) {
            title = it->second.value("label", key);
        }

        auto add_from_help = [&](const std::string& cat) {
            const auto& hd = helpdata_json();
            if (hd.contains(cat) && hd[cat].is_object()) {
                for (auto it = hd[cat].begin(); it != hd[cat].end(); ++it) {
                    std::string nm = it.key();
                    std::string sum;
                    if (it.value().is_array() && !it.value().empty() && it.value()[0].is_string()) {
                        sum = it.value()[0].get<std::string>();
                    }
                    DropdownChoice ch{};
                    ch.value = slint_detail::sstr(nm);
                    ch.description = slint_detail::sstr(sum);
                    ch.is_hw = nm.find("nvenc") != std::string::npos ||
                               nm.find("amf") != std::string::npos || nm.find("qsv") != std::string::npos;
                    ch.selected = (nm == cur_s);
                    choices.push_back(std::move(ch));
                }
            }
        };

        if (key == "video_encoder") add_from_help("video");
        else if (key == "audio_codec") add_from_help("audio");
        else if (key == "segment_format") add_from_help("segment");
        else if (key == "ring_format") add_from_help("ring");
        else if (key == "capture") add_from_help("capture");
        else if (key == "audio_device") {
            choices.push_back({slint_detail::sstr(""), slint_detail::sstr("Follow Windows default output device"), false, cur_s.empty()});
            for (const auto& d : audio_devices_) {
                choices.push_back({slint_detail::sstr(d), slint_detail::sstr("WASAPI audio endpoint"), false, d == cur_s});
            }
        } else if (auto it = schema_map_.find(key); it != schema_map_.end()) {
            const auto& sp = it->second;
            const nlohmann::json* arr = nullptr;
            if (sp.contains("choices") && sp["choices"].is_array() && !sp["choices"].empty()) arr = &sp["choices"];
            else if (sp.contains("presets") && sp["presets"].is_array() && !sp["presets"].empty()) arr = &sp["presets"];
            if (arr) {
                for (const auto& v : *arr) {
                    std::string vs = slint_detail::json_val_to_str(v);
                    choices.push_back({slint_detail::sstr(vs), slint_detail::sstr(""), false, vs == cur_s});
                }
            }
        }

        ui_->set_dropdown_key(slint_detail::sstr(key));
        ui_->set_dropdown_title(slint_detail::sstr("Select " + title));
        ui_->set_dropdown_choices(std::make_shared<slint::VectorModel<DropdownChoice>>(std::move(choices)));
        ui_->set_dropdown_open(true);
    }

    void open_field_help_for_key(const std::string& key) {
        auto it = schema_map_.find(key);
        if (it == schema_map_.end()) return;
        const auto& sp = it->second;
        std::string label = sp.value("label", key);
        std::string help = sp.value("help", std::string("No additional description."));
        std::string def_s = slint_detail::json_val_to_str(sp.value("default", nlohmann::json("")));
        std::string ftype = sp.value("type", std::string("str"));
        std::string meta = "Type: " + ftype + "  |  Default: " + (def_s.empty() ? "(empty)" : def_s);
        if (sp.contains("min") && !sp["min"].is_null() && sp.contains("max") && !sp["max"].is_null()) {
            meta += "  |  Range: " + slint_detail::json_val_to_str(sp["min"]) + " .. " + slint_detail::json_val_to_str(sp["max"]);
        }
        ui_->set_field_help_title(slint_detail::sstr(label));
        ui_->set_field_help_key(slint_detail::sstr(key));
        ui_->set_field_help_body(slint_detail::sstr(help));
        ui_->set_field_help_meta(slint_detail::sstr(meta));
        ui_->set_field_help_restart(restart_keys_.count(key) > 0);
        ui_->set_field_help_open(true);
    }

    void refresh_help_drawer(const std::string& category, const std::string& query) {
        std::string ql = query;
        std::transform(ql.begin(), ql.end(), ql.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        std::vector<HelpEntryItem> items;
        const auto& hd = helpdata_json();
        const std::vector<std::string> cats = (category == "all" || category.empty())
            ? std::vector<std::string>{"video", "audio", "segment", "ring", "capture"}
            : std::vector<std::string>{category};
        for (const auto& c : cats) {
            if (!hd.contains(c) || !hd[c].is_object()) continue;
            for (auto it = hd[c].begin(); it != hd[c].end(); ++it) {
                std::string nm = it.key();
                std::string sum, det;
                if (it.value().is_array()) {
                    const auto& arr = it.value();
                    if (arr.size() > 0 && arr[0].is_string()) sum = arr[0].get<std::string>();
                    if (arr.size() > 1 && arr[1].is_string()) {
                        if (!sum.empty()) sum += " — ";
                        sum += arr[1].get<std::string>();
                    }
                    if (arr.size() > 2 && arr[2].is_string()) det = "Best for: " + arr[2].get<std::string>();
                    if (arr.size() > 3 && arr[3].is_string()) {
                        if (!det.empty()) det += " | ";
                        det += arr[3].get<std::string>();
                    }
                }
                if (!ql.empty()) {
                    std::string hay = nm + " " + sum + " " + det + " " + c;
                    std::transform(hay.begin(), hay.end(), hay.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
                    if (hay.find(ql) == std::string::npos) continue;
                }
                HelpEntryItem hi{};
                hi.category = slint_detail::sstr(c);
                hi.name = slint_detail::sstr(nm);
                hi.summary = slint_detail::sstr(sum);
                hi.details = slint_detail::sstr(det);
                hi.is_hw = nm.find("nvenc") != std::string::npos ||
                           nm.find("amf") != std::string::npos || nm.find("qsv") != std::string::npos;
                items.push_back(std::move(hi));
            }
        }
        ui_->set_help_entries(std::make_shared<slint::VectorModel<HelpEntryItem>>(std::move(items)));
    }

    void update_draft_value(const std::string& key, const std::string& raw_val) {
        auto it = schema_map_.find(key);
        if (it == schema_map_.end()) {
            draft_cfg_[key] = raw_val;
        } else {
            std::string ftype = it->second.value("type", std::string("str"));
            try {
                if (ftype == "int") draft_cfg_[key] = std::stoll(raw_val);
                else if (ftype == "float") draft_cfg_[key] = std::stod(raw_val);
                else if (ftype == "bool") draft_cfg_[key] = (raw_val == "true" || raw_val == "1");
                else draft_cfg_[key] = raw_val;
            } catch (...) {
                draft_cfg_[key] = raw_val;
            }
        }
        bool dirty = (draft_cfg_ != cfg_);
        ui_->set_has_unsaved_changes(dirty);
        ui_->set_save_status_text(slint_detail::sstr(dirty ? "Unsaved changes — click Save settings to apply." : "All settings saved."));
    }

    void apply_saved_settings() {
        auto errs = validate_all(draft_cfg_);
        if (!errs.empty()) {
            ui_->set_banner_kind(slint_detail::sstr("err"));
            ui_->set_banner_text(slint_detail::sstr("Validation error: " + errs.front()));
            return;
        }
        nlohmann::json old_cfg = cfg_;
        log_hub().log_settings_diff(old_cfg, draft_cfg_);

        std::string old_lv = old_cfg.value("log_level", std::string("TRACE"));
        std::string new_lv = draft_cfg_.value("log_level", std::string("TRACE"));
        LogOptions lo{
            draft_cfg_.value("log_max_size_mb", 10.0),
            draft_cfg_.value("log_backups", 3),
            draft_cfg_.value("log_compress", false),
            draft_cfg_.value("log_rotate_on_start", true),
            draft_cfg_.value("log_integrity", true),
            static_cast<double>(draft_cfg_.value("log_fsync_seconds", 5)),
            60.0
        };
        log_hub().reconfigure(new_lv, lo, old_lv != new_lv);

        bool need_restart = false;
        for (const auto& k : restart_keys_) {
            if (old_cfg.value(k, nlohmann::json()) != draft_cfg_.value(k, nlohmann::json())) {
                need_restart = true;
                break;
            }
        }

        cfg_ = draft_cfg_;
        save_config(cfg_, app_paths().config_path);
        apply_self_resources(cfg_);
        engine_.set_config(cfg_);
        watcher_.set_config(cfg_);

        hotkeys_.set("save", cfg_.value("hotkey", std::string("alt+f10")), [this] {
            if (helper_hwnd_) PostMessageW(helper_hwnd_, WM_WIR_SAVE_CLIP, 0, 0);
            else engine_.save_clip_now();
        });
        hotkeys_.set("toggle", cfg_.value("toggle_hotkey", std::string("f8")), [this] {
            toggle_recording_impl();
        });
        hotkeys_.set("dashboard", cfg_.value("dashboard_hotkey", std::string("alt+f9")), [this] {
            if (helper_hwnd_) PostMessageW(helper_hwnd_, WM_WIR_OPEN_DASH, 0, 0);
        });

        if (need_restart && engine_.is_running()) {
            log_hub().log("INFO", "engine", "restarting recording to apply updated media settings");
            engine_.start(false);
        }

        refresh_all_forms();
        ui_->set_banner_kind(slint_detail::sstr("info"));
        ui_->set_banner_text(slint_detail::sstr(old_lv != new_lv
            ? ("Settings saved — log restarted at level " + new_lv)
            : (need_restart ? "Settings saved and recording restarted." : "Settings saved and applied.")));
    }

    void toggle_recording_impl() {
        if (engine_.is_running()) {
            engine_.stop();
            if (cfg_.value("toggle_popup", true)) toast_.show_toggle_popup(false, cfg_);
        } else {
            engine_.start(false);
            if (cfg_.value("toggle_popup", true)) toast_.show_toggle_popup(true, cfg_);
        }
    }

    void refresh_logs_ui() {
        std::set<std::string> levels;
        if (ui_->get_log_filt_err()) levels.insert("ERROR");
        if (ui_->get_log_filt_warn()) levels.insert("WARNING");
        if (ui_->get_log_filt_info()) levels.insert("INFO");
        if (ui_->get_log_filt_trace()) levels.insert("TRACE");

        auto snap = log_hub().snapshot(levels);
        std::string q = slint_detail::to_std(ui_->get_log_search_query());
        std::transform(q.begin(), q.end(), q.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

        std::vector<LogLineItem> rows;
        const size_t max_rows = 400;
        size_t start_idx = snap.size() > max_rows ? (snap.size() - max_rows) : 0;
        rows.reserve(snap.size() - start_idx);

        for (size_t i = start_idx; i < snap.size(); ++i) {
            const auto& e = snap[i];
            if (log_cleared_ && e.seq <= cleared_before_seq_) continue;
            if (!q.empty()) {
                std::string hay = e.component + " " + e.message + " " + e.level;
                std::transform(hay.begin(), hay.end(), hay.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (hay.find(q) == std::string::npos) continue;
            }
            LogLineItem li{};
            li.timestamp = slint_detail::sstr(slint_detail::fmt_log_ts(e.ts));
            li.level = slint_detail::sstr(e.level);
            li.source = slint_detail::sstr(e.component);
            li.message = slint_detail::sstr(e.message);
            if (e.level == "ERROR") li.level_color = slint::Color::from_rgb_uint8(255, 64, 96);
            else if (e.level == "WARNING") li.level_color = slint::Color::from_rgb_uint8(252, 238, 10);
            else if (e.level == "INFO") li.level_color = slint::Color::from_rgb_uint8(0, 240, 255);
            else li.level_color = slint::Color::from_rgb_uint8(142, 160, 188);
            rows.push_back(std::move(li));
        }

        ui_->set_log_lines(std::make_shared<slint::VectorModel<LogLineItem>>(std::move(rows)));
        ui_->set_log_status_text(slint_detail::sstr(std::to_string(snap.size()) + " buffered lines (showing latest " +
            std::to_string(std::min<size_t>(snap.size(), max_rows)) + ")"));
        ui_->set_log_file_path(slint_detail::sstr(log_hub().log_path().string()));
    }

    void style_slint_win32_window() {
        HWND hwnd = FindWindowW(nullptr, L"Windows Instant Replay 9.1.0-cpp23");
        if (!hwnd) return;
        if (icon_big_) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon_big_));
        if (icon_sm_) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon_sm_));
        BOOL dark = TRUE;
        DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
    }

    // Dedicated hidden Win32 helper window thread (zero WndProc contention with Slint!)
    static LRESULT CALLBACK helper_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<SlintDesktopApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            self = reinterpret_cast<SlintDesktopApp*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            return TRUE;
        }
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

        if (msg == self->wm_taskbar_created_ && self->wm_taskbar_created_ != 0) {
            self->tray_.create(hwnd, L"Windows Instant Replay v9.1.0-cpp23");
            return 0;
        }
        if (msg == WM_WTSSESSION_CHANGE) {
            if (wp == WTS_SESSION_LOCK) self->engine_.set_session_locked(true);
            else if (wp == WTS_SESSION_UNLOCK) self->engine_.set_session_locked(false);
            return 0;
        }
        if (msg == WM_WIR_TRAYICON) {
            UINT ev = SystemTrayIcon::decode_event(lp);
            if (SystemTrayIcon::is_restore_event(ev)) {
                PostMessageW(hwnd, WM_WIR_RESTORE_MAIN, 0, 0);
            } else if (SystemTrayIcon::is_context_menu_event(ev)) {
                POINT pt{};
                GetCursorPos(&pt);
                HMENU menu = CreatePopupMenu();
                AppendMenuW(menu, MF_STRING, 1001, L"Show Instant Replay");
                AppendMenuW(menu, MF_STRING, 1002, self->engine_.is_running() ? L"Turn Off Recording" : L"Turn On Recording");
                AppendMenuW(menu, MF_STRING, 1003, L"Save Clip Now");
                AppendMenuW(menu, MF_STRING, 1004, L"Open Clips Dashboard");
                AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(menu, MF_STRING, 1005, L"Quit");
                SetForegroundWindow(hwnd);
                UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
                DestroyMenu(menu);
                if (cmd == 1001) PostMessageW(hwnd, WM_WIR_RESTORE_MAIN, 0, 0);
                else if (cmd == 1002) self->toggle_recording_impl();
                else if (cmd == 1003) PostMessageW(hwnd, WM_WIR_SAVE_CLIP, 0, 0);
                else if (cmd == 1004) PostMessageW(hwnd, WM_WIR_OPEN_DASH, 0, 0);
                else if (cmd == 1005) {
                    slint::invoke_from_event_loop([] { slint::quit_event_loop(); });
                }
            }
            return 0;
        }
        if (msg == WM_WIR_RESTORE_MAIN) {
            slint::invoke_from_event_loop([weak = slint::ComponentWeakHandle<MainWindow>(self->ui_)] {
                if (auto opt = weak.lock()) (*opt)->show();
            });
            return 0;
        }
        if (msg == WM_WIR_OPEN_DASH) {
            self->dashboard_.open(self->cfg_, self->engine_.tools(), false);
            return 0;
        }
        if (msg == WM_WIR_PREV_TOAST) {
            if (wp == 1) self->toast_.show_toggle_popup(true, self->cfg_);
            else self->toast_.show("Instant Replay — Clip Saved", "Replay_Preview_1080p60.mp4 (60 s)", self->cfg_);
            return 0;
        }
        if (msg == WM_WIR_SAVE_CLIP) {
            std::thread([self] { self->engine_.save_clip_now(); }).detach();
            return 0;
        }
        if (msg == WM_WIR_SWITCH_TAB) {
            int tab = static_cast<int>(wp);
            slint::invoke_from_event_loop([self, weak = slint::ComponentWeakHandle<MainWindow>(self->ui_), tab] {
                if (auto opt = weak.lock()) {
                    auto& ui = *opt;
                    ui->set_active_tab(tab);
                    if (tab == 2) self->refresh_logs_ui();
                }
            });
            return 0;
        }
        if (msg == WM_WIR_TOGGLE_HELP) {
            bool open = (wp != 0);
            slint::invoke_from_event_loop([self, weak = slint::ComponentWeakHandle<MainWindow>(self->ui_), open] {
                if (auto opt = weak.lock()) {
                    auto& ui = *opt;
                    if (open) self->refresh_help_drawer("all", "");
                    ui->set_help_drawer_open(open);
                }
            });
            return 0;
        }
        if (msg == WM_WIR_OPEN_FIELD_HELP) {
            int which = static_cast<int>(wp);
            slint::invoke_from_event_loop([self, weak = slint::ComponentWeakHandle<MainWindow>(self->ui_), which] {
                if (auto opt = weak.lock()) {
                    auto& ui = *opt;
                    if (which == 2) ui->set_field_help_open(false);
                    else self->open_field_help_for_key(which == 0 ? "video_encoder" : "fps");
                }
            });
            return 0;
        }
        if (msg == WM_WIR_OPEN_DROPDOWN) {
            int which = static_cast<int>(wp);
            slint::invoke_from_event_loop([self, weak = slint::ComponentWeakHandle<MainWindow>(self->ui_), which] {
                if (auto opt = weak.lock()) {
                    auto& ui = *opt;
                    if (which == 2) ui->set_dropdown_open(false);
                    else self->open_dropdown_for_key(which == 0 ? "video_encoder" : "fps");
                }
            });
            return 0;
        }
        if (msg == WM_WIR_SCROLL_TAB) {
            bool bottom = (wp != 0);
            slint::invoke_from_event_loop([weak = slint::ComponentWeakHandle<MainWindow>(self->ui_), bottom] {
                if (auto opt = weak.lock()) {
                    auto& ui = *opt;
                    int tab = ui->get_active_tab();
                    if (tab == 0) ui->set_media_scroll_y(bottom ? -1200.0f : 0.0f);
                    else if (tab == 1) ui->set_sys_scroll_y(bottom ? -1600.0f : 0.0f);
                }
            });
            return 0;
        }
        if (msg == WM_WIR_OPEN_LOG_MENU) {
            int which = static_cast<int>(wp);
            slint::invoke_from_event_loop([weak = slint::ComponentWeakHandle<MainWindow>(self->ui_), which] {
                if (auto opt = weak.lock()) {
                    auto& ui = *opt;
                    ui->set_log_export_popup_open(which == 1);
                    ui->set_log_filter_popup_open(which == 2);
                }
            });
            return 0;
        }
        if (msg == WM_WIR_OPEN_PROFILES) {
            bool open = (wp != 0);
            slint::invoke_from_event_loop([self, weak = slint::ComponentWeakHandle<MainWindow>(self->ui_), open] {
                if (auto opt = weak.lock()) {
                    if (open) self->refresh_profiles_modal();
                    (*opt)->set_profiles_modal_open(open);
                }
            });
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    void start_helper_window_thread() {
        helper_thread_ = std::thread([this] {
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = &SlintDesktopApp::helper_wnd_proc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = L"WIR_SlintTrayHelperWnd";
            RegisterClassExW(&wc);

            wm_taskbar_created_ = RegisterWindowMessageW(L"TaskbarCreated");
            helper_hwnd_ = CreateWindowExW(0, L"WIR_SlintTrayHelperWnd", L"WIR_SlintTrayHelper",
                                           WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, wc.hInstance, this);
            if (helper_hwnd_) {
                WTSRegisterSessionNotification(helper_hwnd_, NOTIFY_FOR_THIS_SESSION);
                tray_.create(helper_hwnd_, L"Windows Instant Replay v9.1.0-cpp23");
            }

            MSG msg{};
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }

            if (helper_hwnd_) {
                tray_.remove();
                WTSUnRegisterSessionNotification(helper_hwnd_);
                DestroyWindow(helper_hwnd_);
                helper_hwnd_ = nullptr;
            }
            CoUninitialize();
        });
    }

    void wire_callbacks() {

        ui_->on_menu_action([this](slint::SharedString act) {
            std::string a = slint_detail::to_std(act);
            if (a == "open_tool_folder") {
                ShellExecuteW(nullptr, L"open", app_paths().app_dir.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            } else if (a == "open_clips_folder") {
                std::filesystem::path cp = cfg_.value("clip_dir", (app_paths().app_dir / "Instant Replay" / "Clips").string());
                std::error_code ec; std::filesystem::create_directories(cp, ec);
                ShellExecuteW(nullptr, L"open", cp.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            } else if (a == "quit") {
                slint::quit_event_loop();
            } else if (a == "open_dashboard") {
                if (helper_hwnd_) PostMessageW(helper_hwnd_, WM_WIR_OPEN_DASH, 0, 0);
            } else if (a == "selftest" || a == "test_all_codecs" || a == "verify_logs") {
                ui_->invoke_group_action(slint_detail::sstr(a));
            } else if (a.rfind("help_", 0) == 0) {
                std::string cat = a.substr(5);
                if (cat == "fullscreen") {
                    ui_->set_banner_kind(slint_detail::sstr("info"));
                    ui_->set_banner_text(slint_detail::sstr("Fullscreen games: Use Borderless Windowed for DXGI capture. Both overlays use WS_EX_NOACTIVATE so they never steal focus."));
                } else {
                    ui_->set_help_category(slint_detail::sstr(cat));
                    ui_->set_help_search(slint_detail::sstr(""));
                    refresh_help_drawer(cat, "");
                    ui_->set_help_drawer_open(true);
                }
            } else if (a == "copy_diagnostics") {
                ui_->invoke_log_copy_diagnostics();
            } else if (a == "save_diagnostics_zip") {
                ui_->invoke_log_save_diagnostics_zip();
            } else if (a == "about") {
                ui_->set_banner_kind(slint_detail::sstr("info"));
                ui_->set_banner_text(slint_detail::sstr("Windows Instant Replay v9.1.0-cpp23 — Pure Native Slint 1.19.1 + C++23 + Embedded libav* 9.1 (0 WebView2, 0 HTTP, 140/140 settings)."));
            }
        });

        ui_->on_pick_color([this](slint::SharedString k) {
            std::string key = slint_detail::to_std(k);
            std::string cur = draft_cfg_.contains(key) ? slint_detail::json_val_to_str(draft_cfg_[key]) : "#00f0ff";
            std::string picked = pick_color_win32(cur);
            if (!picked.empty()) {
                update_draft_value(key, picked);
                refresh_all_forms();
            }
        });

        ui_->on_capture_hotkey([this](slint::SharedString k) {
            capture_hotkey_async(slint_detail::to_std(k));
        });

        ui_->on_open_profiles_editor([this] {
            refresh_profiles_modal();
            ui_->set_profiles_modal_open(true);
        });

        ui_->on_profile_add([this](slint::SharedString exe, slint::SharedString buf, slint::SharedString clip, bool auto_rec, slint::SharedString acc) {
            std::string nm = slint_detail::to_std(exe);
            if (nm.empty()) return;
            if (!draft_cfg_.contains("process_profiles") || !draft_cfg_["process_profiles"].is_object()) {
                draft_cfg_["process_profiles"] = nlohmann::json::object();
            }
            int bs = 300, cs = 60;
            try { bs = std::stoi(slint_detail::to_std(buf)); } catch (...) {}
            try { cs = std::stoi(slint_detail::to_std(clip)); } catch (...) {}
            std::string ac = slint_detail::to_std(acc);
            if (ac.size() != 7 || ac[0] != '#') ac = "#00f0ff";
            draft_cfg_["process_profiles"][nm] = {
                {"buffer_seconds", bs},
                {"clip_seconds", cs},
                {"auto_record", auto_rec},
                {"accent_color", ac}
            };
            refresh_profiles_modal();
            refresh_all_forms();
        });

        ui_->on_profile_remove([this](slint::SharedString exe) {
            std::string nm = slint_detail::to_std(exe);
            if (draft_cfg_.contains("process_profiles") && draft_cfg_["process_profiles"].is_object()) {
                draft_cfg_["process_profiles"].erase(nm);
            }
            refresh_profiles_modal();
            refresh_all_forms();
        });

        ui_->on_toggle_recording([this] {
            std::thread([this] { toggle_recording_impl(); }).detach();
        });

        ui_->on_save_clip_now([this] {
            ui_->set_banner_kind(slint_detail::sstr("info"));
            ui_->set_banner_text(slint_detail::sstr("Saving clip from rolling buffer…"));
            std::thread([this] {
                auto r = engine_.save_clip_now();
                bool ok = r.value("ok", false);
                std::string msg = ok
                    ? ("Saved clip: " + r.value("name", std::string("clip")))
                    : ("Save failed: " + r.value("error", std::string("buffer empty")));
                slint::invoke_from_event_loop([weak = slint::ComponentWeakHandle<MainWindow>(ui_), ok, msg] {
                    if (auto opt = weak.lock()) {
                    auto& ui = *opt;
                        ui->set_banner_kind(slint_detail::sstr(ok ? "info" : "err"));
                        ui->set_banner_text(slint_detail::sstr(msg));
                    }
                });
            }).detach();
        });

        ui_->on_open_dashboard([this] {
            if (helper_hwnd_) PostMessageW(helper_hwnd_, WM_WIR_OPEN_DASH, 0, 0);
        });

        ui_->on_save_settings([this] { apply_saved_settings(); });

        ui_->on_revert_settings([this] {
            draft_cfg_ = cfg_;
            refresh_all_forms();
        });

        ui_->on_reset_defaults([this] {
            draft_cfg_ = default_settings();
            refresh_all_forms();
            ui_->set_banner_kind(slint_detail::sstr("warn"));
            ui_->set_banner_text(slint_detail::sstr("Loaded factory defaults — click Save settings to apply."));
        });

        ui_->on_field_text_edited([this](slint::SharedString k, slint::SharedString v) {
            update_draft_value(slint_detail::to_std(k), slint_detail::to_std(v));
        });

        ui_->on_field_bool_toggled([this](slint::SharedString k, bool b) {
            draft_cfg_[slint_detail::to_std(k)] = b;
            bool dirty = (draft_cfg_ != cfg_);
            ui_->set_has_unsaved_changes(dirty);
            ui_->set_save_status_text(slint_detail::sstr(dirty ? "Unsaved changes — click Save settings to apply." : "All settings saved."));
        });

        ui_->on_field_open_dropdown([this](slint::SharedString k) {
            open_dropdown_for_key(slint_detail::to_std(k));
        });

        ui_->on_dropdown_item_picked([this](slint::SharedString k, slint::SharedString v) {
            update_draft_value(slint_detail::to_std(k), slint_detail::to_std(v));
            refresh_all_forms();
        });

        ui_->on_field_open_help([this](slint::SharedString k) {
            open_field_help_for_key(slint_detail::to_std(k));
        });

        ui_->on_codec_open_help([this](slint::SharedString cat) {
            std::string c = slint_detail::to_std(cat);
            ui_->set_help_category(slint_detail::sstr(c));
            ui_->set_help_search(slint_detail::sstr(""));
            refresh_help_drawer(c, "");
            ui_->set_help_drawer_open(true);
        });

        ui_->on_codec_test([this](slint::SharedString cat) {
            std::string c = slint_detail::to_std(cat);
            nlohmann::json test_cfg = draft_cfg_;
            ui_->set_banner_kind(slint_detail::sstr("info"));
            ui_->set_banner_text(slint_detail::sstr("Testing " + c + " codec in-process via libav* 9.1…"));
            std::thread([this, test_cfg, c] {
                auto r = test_codecs_together(test_cfg, engine_.tools().ffmpeg);
                bool ok = r.value("ok", false);
                std::string msg = ok
                    ? ("Codec test (" + c + ") PASSED: " + test_cfg.value("video_encoder", std::string("")) + " + " + test_cfg.value("audio_codec", std::string("")))
                    : ("Codec test (" + c + ") FAILED: " + r.value("error", std::string("incompatible")));
                slint::invoke_from_event_loop([weak = slint::ComponentWeakHandle<MainWindow>(ui_), ok, msg] {
                    if (auto opt = weak.lock()) {
                    auto& ui = *opt;
                        ui->set_banner_kind(slint_detail::sstr(ok ? "info" : "err"));
                        ui->set_banner_text(slint_detail::sstr(msg));
                    }
                });
            }).detach();
        });

        ui_->on_browse_path([this](slint::SharedString k) {
            std::string key = slint_detail::to_std(k);
            std::string picked = browse_for_folder(nullptr, "Select folder for " + key);
            if (!picked.empty()) {
                update_draft_value(key, picked);
                refresh_all_forms();
            }
        });

        ui_->on_group_action([this](slint::SharedString act) {
            std::string a = slint_detail::to_std(act);
            if (a == "preview_toast" && helper_hwnd_) {
                PostMessageW(helper_hwnd_, WM_WIR_PREV_TOAST, 0, 0);
            } else if (a == "preview_status" && helper_hwnd_) {
                PostMessageW(helper_hwnd_, WM_WIR_PREV_TOAST, 1, 0);
            } else if (a == "preview_dash" && helper_hwnd_) {
                PostMessageW(helper_hwnd_, WM_WIR_OPEN_DASH, 0, 0);
            } else if (a == "open_folder") {
                ShellExecuteW(nullptr, L"open", app_paths().app_dir.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            } else if (a == "verify_logs") {
                auto rep = verify_log_file(log_hub().log_path());
                ui_->set_banner_kind(slint_detail::sstr(rep.ok ? "info" : "err"));
                ui_->set_banner_text(slint_detail::sstr(rep.ok
                    ? ("Log CRC32 Integrity PASSED (" + std::to_string(rep.lines) + " lines, " + std::to_string(rep.checkpoints) + " checkpoints)")
                    : ("Log Integrity FAILED (" + std::to_string(rep.checkpoint_failures) + " mismatches)")));
            } else if (a == "detect_gpus") {
                std::thread([this] {
                    auto g = detect_gpus_and_encoders(engine_.tools().ffmpeg);
                    std::string msg = "Detected " + std::to_string(g["encoders"].size()) + " libav* video encoder(s).";
                    slint::invoke_from_event_loop([weak = slint::ComponentWeakHandle<MainWindow>(ui_), msg] {
                        if (auto opt = weak.lock()) {
                    auto& ui = *opt;
                            ui->set_banner_kind(slint_detail::sstr("info"));
                            ui->set_banner_text(slint_detail::sstr(msg));
                        }
                    });
                }).detach();
            } else if (a == "scan_devices") {
                std::thread([this] {
                    auto devs = enumerate_wasapi_outputs().devices;
                    audio_devices_ = devs;
                    std::string msg = "Found " + std::to_string(devs.size()) + " WASAPI output device(s).";
                    slint::invoke_from_event_loop([weak = slint::ComponentWeakHandle<MainWindow>(ui_), msg] {
                        if (auto opt = weak.lock()) {
                    auto& ui = *opt;
                            ui->set_banner_kind(slint_detail::sstr("info"));
                            ui->set_banner_text(slint_detail::sstr(msg));
                        }
                    });
                }).detach();
            } else if (a == "test_all_codecs" || a == "selftest") {
                nlohmann::json test_cfg = draft_cfg_;
                ui_->set_banner_kind(slint_detail::sstr("info"));
                ui_->set_banner_text(slint_detail::sstr("Running in-process capture & codec test…"));
                std::thread([this, test_cfg] {
                    auto r = test_codecs_together(test_cfg, engine_.tools().ffmpeg);
                    bool ok = r.value("ok", false);
                    std::string msg = ok ? "Capture & codec self-test PASSED." : ("Self-test FAILED: " + r.value("error", std::string("")));
                    slint::invoke_from_event_loop([weak = slint::ComponentWeakHandle<MainWindow>(ui_), ok, msg] {
                        if (auto opt = weak.lock()) {
                    auto& ui = *opt;
                            ui->set_banner_kind(slint_detail::sstr(ok ? "info" : "err"));
                            ui->set_banner_text(slint_detail::sstr(msg));
                        }
                    });
                }).detach();
            }
        });

        ui_->on_apply_cmd_override([this](slint::SharedString which, slint::SharedString cmd) {
            std::string w = slint_detail::to_std(which);
            auto res = enforce_and_parse_cmdline(slint_detail::to_std(cmd), draft_cfg_, w);
            draft_cfg_[w == "save" ? "save_cmd_override" : "record_cmd_override"] = res.sanitized_cmd;
            refresh_all_forms();
            ui_->set_banner_kind(slint_detail::sstr(res.reversions.empty() ? "info" : "warn"));
            ui_->set_banner_text(slint_detail::sstr(res.reversions.empty()
                ? "Command override applied to draft settings."
                : ("Applied with " + std::to_string(res.reversions.size()) + " compatibility auto-reversion(s).")));
        });

        ui_->on_help_category_changed([this](slint::SharedString cat) {
            refresh_help_drawer(slint_detail::to_std(cat), slint_detail::to_std(ui_->get_help_search()));
        });
        ui_->on_help_search_changed([this](slint::SharedString q) {
            refresh_help_drawer(slint_detail::to_std(ui_->get_help_category()), slint_detail::to_std(q));
        });
        ui_->on_help_use_codec([this](slint::SharedString cat, slint::SharedString name) {
            std::string c = slint_detail::to_std(cat);
            std::string n = slint_detail::to_std(name);
            if (c == "video") draft_cfg_["video_encoder"] = n;
            else if (c == "audio") draft_cfg_["audio_codec"] = n;
            else if (c == "segment") draft_cfg_["segment_format"] = n;
            else if (c == "ring") draft_cfg_["ring_format"] = n;
            else if (c == "capture") draft_cfg_["capture"] = n;
            refresh_all_forms();
        });

        // Logs Tab callbacks
        ui_->on_log_filter_changed([this] { refresh_logs_ui(); });
        ui_->on_log_search_changed([this](slint::SharedString) { refresh_logs_ui(); });
        ui_->on_log_clear_view([this] {
            auto all = log_hub().snapshot({"ERROR", "WARNING", "INFO", "TRACE"});
            cleared_before_seq_ = all.empty() ? 0 : all.back().seq;
            log_cleared_ = true;
            refresh_logs_ui();
        });
        ui_->on_log_copy_visible([this] {
            auto snap = log_hub().snapshot({"ERROR", "WARNING", "INFO", "TRACE"});
            std::ostringstream oss;
            for (const auto& e : snap) oss << slint_detail::fmt_log_ts(e.ts) << " " << e.level << " [" << e.component << "] " << e.message << "\n";
            copy_to_clipboard(nullptr, oss.str());
            ui_->set_banner_kind(slint_detail::sstr("info"));
            ui_->set_banner_text(slint_detail::sstr("Copied visible log lines to clipboard."));
        });
        ui_->on_log_open_file([this] {
            ShellExecuteW(nullptr, L"open", log_hub().log_path().wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        });
        ui_->on_log_open_folder([this] {
            ShellExecuteW(nullptr, L"open", app_paths().log_dir.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        });
        ui_->on_log_verify_integrity([this] {
            auto rep = verify_log_file(log_hub().log_path());
            ui_->set_banner_kind(slint_detail::sstr(rep.ok ? "info" : "err"));
            ui_->set_banner_text(slint_detail::sstr(rep.ok
                ? ("Log CRC32 Integrity PASSED (" + std::to_string(rep.lines) + " lines, " + std::to_string(rep.checkpoints) + " checkpoints)")
                : ("Log Integrity FAILED (" + std::to_string(rep.checkpoint_failures) + " mismatches)")));
        });
        ui_->on_log_copy_diagnostics([this] {
            nlohmann::json d = {{"app", "Windows Instant Replay v9.1.0-cpp23 (Slint)"}, {"log_path", log_hub().log_path().string()}, {"ram_mb", process_rss_mb(0)}, {"free_ram_mb", free_ram_mb()}};
            copy_to_clipboard(nullptr, d.dump(2));
            ui_->set_banner_kind(slint_detail::sstr("info"));
            ui_->set_banner_text(slint_detail::sstr("Copied diagnostics summary to clipboard."));
        });
        ui_->on_log_save_diagnostics_zip([this] {
            auto r = log_hub().save_diagnostics_zip(app_paths().app_dir, cfg_, {{"state", engine_.is_running() ? "recording" : "off"}});
            ui_->set_banner_kind(slint_detail::sstr("info"));
            ui_->set_banner_text(slint_detail::sstr("Saved diagnostics ZIP: " + r.value("path", std::string(""))));
        });
        ui_->on_log_export_clicked([this] {
            std::vector<std::string> lvs;
            if (ui_->get_log_exp_err()) lvs.push_back("ERROR");
            if (ui_->get_log_exp_warn()) lvs.push_back("WARNING");
            if (ui_->get_log_exp_info()) lvs.push_back("INFO");
            if (ui_->get_log_exp_trace()) lvs.push_back("TRACE");
            std::string mode = ui_->get_log_exp_accumulated() ? "Accumulated" : "Individual";
            bool zip = ui_->get_log_exp_archive_zip();
            auto r = log_hub().export_logs_by_levels(app_paths().log_dir, lvs, mode, zip);
            ui_->set_banner_kind(slint_detail::sstr("info"));
            ui_->set_banner_text(slint_detail::sstr("Exported logs (" + mode + (zip ? ", ZIP" : "") + "): " + r.value("path", std::string(""))));
        });
    }

    void start_telemetry_thread() {
        telemetry_thread_ = std::thread([this] {
            int tick = 0;
            while (!stop_bg_.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                if (stop_bg_.load()) break;
                bool rec = engine_.is_running();
                auto sj = engine_.status_json();
                auto st = sj.value("stats", nlohmann::json::object());
                double rss = process_rss_mb(0);
                uint64_t fram = free_ram_mb();
                std::ostringstream oss;
                oss << (rec ? "RECORDING" : "Idle")
                    << " • " << std::fixed << std::setprecision(1) << st.value("fps", 0.0) << " FPS"
                    << " • Buffer " << static_cast<int>(st.value("buffer_s", 0.0)) << " s"
                    << " • " << st.value("bitrate", std::string("0kbits/s"))
                    << " • Speed " << st.value("speed", std::string("0.0x"))
                    << " • RAM " << static_cast<int>(rss) << " MB"
                    << " • Free RAM " << fram << " MB"
                    << " • 0 HTTP • " << log_hub().log_path().filename().string();
                std::string telem = oss.str();
                bool do_logs = ((tick++ % 2) == 0);
                bool do_icon = (tick == 2);
                std::string disk_txt = "Disk free: -- GB";
                std::string clips_txt = "Clips: 0";
                {
                    std::filesystem::path cdir = cfg_.value("clip_dir", (app_paths().app_dir / "Instant Replay" / "Clips").string());
                    ULARGE_INTEGER avail{}, total{}, freeb{};
                    if (GetDiskFreeSpaceExW(cdir.wstring().c_str(), &avail, &total, &freeb) ||
                        GetDiskFreeSpaceExW(app_paths().app_dir.wstring().c_str(), &avail, &total, &freeb)) {
                        double gb = static_cast<double>(avail.QuadPart) / (1024.0 * 1024.0 * 1024.0);
                        std::ostringstream dss;
                        dss << "Disk free: " << std::fixed << std::setprecision(1) << gb << " GB";
                        disk_txt = dss.str();
                    }
                    std::error_code ec;
                    int nclips = 0;
                    if (std::filesystem::exists(cdir, ec)) {
                        for (const auto& de : std::filesystem::directory_iterator(cdir, ec)) {
                            if (de.is_regular_file()) {
                                auto ext = de.path().extension().string();
                                if (ext == ".mp4" || ext == ".mkv" || ext == ".mov" || ext == ".webm" || ext == ".ts") ++nclips;
                            }
                        }
                    }
                    clips_txt = "Clips: " + std::to_string(nclips);
                }

                slint::invoke_from_event_loop([this, weak = slint::ComponentWeakHandle<MainWindow>(ui_), rec, telem, disk_txt, clips_txt, do_logs, do_icon] {
                    if (auto opt = weak.lock()) {
                        auto& ui = *opt;
                        ui->set_is_recording(rec);
                        ui->set_status_pill_text(slint_detail::sstr(rec ? "RECORDING" : "OFF"));
                        ui->set_telemetry_text(slint_detail::sstr(telem));
                        ui->set_status_disk_text(slint_detail::sstr(disk_txt));
                        ui->set_status_clips_text(slint_detail::sstr(clips_txt));
                        if (do_icon) style_slint_win32_window();
                        if (do_logs && ui->get_active_tab() == 2) refresh_logs_ui();
                    }
                });
            }
        });
    }

public:
    SlintDesktopApp(nlohmann::json& cfg, ReplayEngine& engine, NativeClipToast& toast,
                    HotkeyManager& hotkeys, ProcessWatcher& watcher)
        : cfg_(cfg), draft_cfg_(cfg), engine_(engine), toast_(toast),
          hotkeys_(hotkeys), watcher_(watcher), ui_(MainWindow::create()) {
        icon_big_ = load_app_icon(32);
        icon_sm_ = load_app_icon(16);
        init_schema_map();
        audio_devices_ = enumerate_wasapi_outputs().devices;
        refresh_all_forms();
        refresh_help_drawer("all", "");
        refresh_logs_ui();
        wire_callbacks();

        ui_->window().on_close_requested([this] {
            if (cfg_.value("close_to_tray", true)) {
                ui_->hide();
                if (cfg_.value("trim_memory_in_tray", false)) trim_working_set();
                return slint::CloseRequestResponse::HideWindow;
            }
            slint::quit_event_loop();
            return slint::CloseRequestResponse::HideWindow;
        });
    }

    ~SlintDesktopApp() {
        stop_bg_.store(true);
        if (telemetry_thread_.joinable()) telemetry_thread_.join();
        if (helper_hwnd_) PostMessageW(helper_hwnd_, WM_QUIT, 0, 0);
        if (helper_thread_.joinable()) helper_thread_.join();
        if (icon_big_) DestroyIcon(icon_big_);
        if (icon_sm_) DestroyIcon(icon_sm_);
    }

    int run(bool start_minimized) {
        log_hub().log("INFO", "gui", "Starting Pure Native Slint 1.19.1 C++23 Cyberpunk 2077 2.5D HUD (0 WebView2, 0 HTTP)");
        start_helper_window_thread();
        start_telemetry_thread();

        if (cfg_.value("record_on_launch", true) && !cfg_.value("auto_mode", false)) {
            std::thread([this] { engine_.start(false); }).detach();
        }

        if (!start_minimized) {
            ui_->show();
        }
        slint::run_event_loop(slint::EventLoopMode::RunUntilQuit);
        return 0;
    }
};

} // namespace wir

#endif // _WIN32
