#pragma once
/**
 * OS-Native Microsoft Edge WebView2 Desktop Host for Windows Instant Replay v8.0.0-cpp23.
 *
 * - /SUBSYSTEM:WINDOWS native Win32 host window (WIR_NativeDesktopMainWnd)
 * - ZERO listening TCP sockets (0 HTTP ports): serves EMBEDDED_UI_HTML purely in-memory
 *   via ICoreWebView2::AddWebResourceRequestedFilter("https://wir.local/*") + SHCreateMemStream
 * - Native bidirectional JSON IPC via PostWebMessageAsJson / WebMessageReceived
 * - Ultra-low memory footprint: ICoreWebView2_3::TrySuspend() + EmptyWorkingSet() in tray
 * - Dual custom icon: IDI_APPICON on Titlebar/Taskbar/Alt-Tab + Shell_NotifyIconW System Tray
 */

#ifdef _WIN32

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <dwmapi.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <windows.h>
#include <wtsapi32.h>

#if defined(WIR_HAS_WEBVIEW2) && WIR_HAS_WEBVIEW2
#include <WebView2.h>
#endif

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
#include "ui_html.hpp"
#include "win_platform.hpp"

namespace wir {

inline constexpr UINT WM_WIR_ASYNC_IPC   = WM_APP + 40;
inline constexpr UINT WM_WIR_SWITCH_TAB  = WM_APP + 50; // wParam: 0=media, 1=system, 2=logs
inline constexpr UINT WM_WIR_SCROLL_TEST = WM_APP + 51; // wParam: scrollTop px
inline constexpr UINT WM_WIR_TOGGLE_HELP = WM_APP + 52; // wParam: 1=open, 0=close
inline constexpr UINT WM_WIR_OPEN_DASH   = WM_APP + 53;
inline constexpr UINT WM_WIR_PREV_TOAST  = WM_APP + 54; // wParam: 0=clip, 1=toggle
inline constexpr UINT WM_WIR_SET_TRACE       = WM_APP + 55;
inline constexpr UINT WM_WIR_SAVE_CLIP       = WM_APP + 56;
inline constexpr UINT WM_WIR_OPEN_FIELD_HELP = WM_APP + 57;

#if defined(WIR_HAS_WEBVIEW2) && WIR_HAS_WEBVIEW2
// Lightweight zero-dependency COM callback wrapper for WebView2 handlers
template <typename Interface, typename Fn, typename... Args>
class Wv2Handler final : public Interface {
    std::atomic<ULONG> ref_{1};
    Fn fn_;
public:
    explicit Wv2Handler(Fn fn) : fn_(std::move(fn)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == __uuidof(Interface)) {
            *ppv = static_cast<Interface*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE Invoke(Args... args) override {
        return fn_(args...);
    }
};

template <typename Interface, typename... Args, typename Fn>
Interface* make_wv2_handler(Fn&& fn) {
    return new Wv2Handler<Interface, std::decay_t<Fn>, Args...>(std::forward<Fn>(fn));
}
#endif

class WebViewDesktopApp {
    nlohmann::json& cfg_;
    ReplayEngine& engine_;
    NativeClipToast& toast_;
    HotkeyManager& hotkeys_;
    ProcessWatcher& watcher_;

    HWND hwnd_ = nullptr;
    HICON icon_big_ = nullptr;
    HICON icon_sm_ = nullptr;
    SystemTrayIcon tray_;
    UINT wm_taskbar_created_ = 0;
    NativeDashboardWindow dashboard_;

#if defined(WIR_HAS_WEBVIEW2) && WIR_HAS_WEBVIEW2
    ICoreWebView2Environment* wv_env_ = nullptr;
    ICoreWebView2Controller* wv_ctrl_ = nullptr;
    ICoreWebView2* wv_ = nullptr;
    EventRegistrationToken tok_res_{};
    EventRegistrationToken tok_msg_{};
    bool wv_ready_ = false;
#endif

    void post_json_to_ui(const nlohmann::json& j) {
#if defined(WIR_HAS_WEBVIEW2) && WIR_HAS_WEBVIEW2
        if (!wv_ || !wv_ready_) return;
        std::wstring ws = utf8_to_wide(j.dump());
        wv_->PostWebMessageAsJson(ws.c_str());
#else
        (void)j;
#endif
    }

    void post_json_async(nlohmann::json j) {
        if (!hwnd_) return;
        auto* heap_j = new nlohmann::json(std::move(j));
        if (!PostMessageW(hwnd_, WM_WIR_ASYNC_IPC, 0, reinterpret_cast<LPARAM>(heap_j))) {
            delete heap_j;
        }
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
            if (SHGetPathFromIDListW(pidl, path)) {
                out = wide_to_utf8(path);
            }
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
                void* p = GlobalLock(h);
                if (p) {
                    memcpy(p, w.c_str(), bytes);
                    GlobalUnlock(h);
                    SetClipboardData(CF_UNICODETEXT, h);
                }
            }
            CloseClipboard();
        }
    }

    void apply_saved_settings(const nlohmann::json& new_cfg) {
        auto errs = validate_all(new_cfg);
        if (!errs.empty()) {
            post_json_to_ui({{"type", "saved"}, {"ok", false}, {"error", errs.front()}});
            return;
        }
        nlohmann::json old_cfg = cfg_;
        log_hub().log_settings_diff(old_cfg, new_cfg);

        // Live log_level change restarts log file from scratch (fresh timestamped log file)
        std::string old_lv = old_cfg.value("log_level", std::string("INFO"));
        std::string new_lv = new_cfg.value("log_level", std::string("INFO"));
        LogOptions lo{
            new_cfg.value("log_max_size_mb", 10.0),
            new_cfg.value("log_backups", 3),
            new_cfg.value("log_compress", false),
            new_cfg.value("log_rotate_on_start", true),
            new_cfg.value("log_integrity", true),
            static_cast<double>(new_cfg.value("log_fsync_seconds", 5)),
            60.0
        };
        log_hub().reconfigure(new_lv, lo, old_lv != new_lv);

        bool need_restart = false;
        const auto& rkeys = restart_keys_set();
        for (const auto& k : rkeys) {
            if (old_cfg.value(k, nlohmann::json()) != new_cfg.value(k, nlohmann::json())) {
                need_restart = true;
                break;
            }
        }

        cfg_ = new_cfg;
        save_config(cfg_, app_paths().config_path);
        apply_self_resources(cfg_);
        engine_.set_config(cfg_);
        watcher_.set_config(cfg_);

        // Rebind global hotkeys
        hotkeys_.set("save", cfg_.value("hotkey", std::string("alt+f10")), [this] {
            if (hwnd_) PostMessageW(hwnd_, WM_WIR_SAVE_CLIP, 0, 0);
            else engine_.save_clip_now();
        });
        hotkeys_.set("toggle", cfg_.value("toggle_hotkey", std::string("f8")), [this] {
            if (engine_.is_running()) {
                engine_.stop();
                if (cfg_.value("toggle_popup", true)) toast_.show_toggle_popup(false, cfg_);
            } else {
                engine_.start(false);
                if (cfg_.value("toggle_popup", true)) toast_.show_toggle_popup(true, cfg_);
            }
        });
        hotkeys_.set("dashboard", cfg_.value("dashboard_hotkey", std::string("alt+f9")), [this] {
            if (hwnd_) PostMessageW(hwnd_, WM_WIR_OPEN_DASH, 0, 0);
        });

        if (need_restart && engine_.is_running()) {
            log_hub().log("INFO", "engine", "restarting recording to apply updated media settings");
            engine_.start(false);
        }

        auto tools = engine_.tools();
        post_json_to_ui({
            {"type", "saved"},
            {"ok", true},
            {"cfg", cfg_},
            {"record_cmd", build_record_command(cfg_, tools.ffmpeg, true, false)},
            {"save_cmd", build_save_command(cfg_, tools.ffmpeg, "{input}", "{output}", true)},
            {"warnings", command_warnings(cfg_)},
            {"message", old_lv != new_lv
                ? ("Settings saved — log restarted at level " + new_lv)
                : (need_restart ? "Settings saved and recording restarted." : "Settings saved and applied.")}
        });
    }

    void handle_ui_message(const nlohmann::json& m) {
        std::string act = m.value("action", std::string(""));
        if (act != "poll") {
            log_hub().log("TRACE", "gui_ipc", "UI->Native IPC action='" + act + "'");
        }
        if (act == "ui_log") {
            log_hub().log("TRACE", "ui", m.value("message", std::string("")));
            return;
        }
        if (act == "init") {
            auto tools = engine_.tools();
            auto audio_devs = enumerate_wasapi_outputs();
            post_json_to_ui({
                {"type", "init"},
                {"cfg", cfg_},
                {"schema", nlohmann::json::parse(EMBEDDED_SCHEMA_JSON)},
                {"helpdata", helpdata_json()},
                {"audio_devices", audio_devs.to_json()},
                {"monitors", list_monitors_json()},
                {"paths", {
                    {"app_dir", app_paths().app_dir.string()},
                    {"config_path", app_paths().config_path.string()},
                    {"log_path", app_paths().log_path.string()}
                }},
                {"record_cmd", build_record_command(cfg_, tools.ffmpeg, true, false)},
                {"save_cmd", build_save_command(cfg_, tools.ffmpeg, "{input}", "{output}", true)},
                {"warnings", command_warnings(cfg_)},
                {"status", engine_.status_json()},
                {"telemetry", {
                    {"ram_mb", process_rss_mb(0)},
                    {"free_mb", free_ram_mb()},
                    {"active_profile", watcher_.active_profile()}
                }},
                {"log_status", log_hub().status_json()}
            });
        } else if (act == "poll") {
            uint64_t after_seq = m.value("after_seq", 0ULL);
            auto entries = log_hub().snapshot({"ERROR", "WARNING", "INFO", "TRACE"}, "", after_seq);
            nlohmann::json arr = nlohmann::json::array();
            for (const auto& e : entries) {
                std::ostringstream oss;
                oss << format_timestamp(e.ts, false) << " | " << e.level << " | " << e.component << " | " << e.message;
                arr.push_back({{"seq", e.seq}, {"level", e.level}, {"line", oss.str()}});
            }
            post_json_to_ui({
                {"type", "poll"},
                {"status", engine_.status_json()},
                {"telemetry", {
                    {"ram_mb", process_rss_mb(0)},
                    {"free_mb", free_ram_mb()},
                    {"active_profile", watcher_.active_profile()}
                }},
                {"log_status", log_hub().status_json()},
                {"logs", arr}
            });
        } else if (act == "toggle_record") {
            if (engine_.is_running()) {
                engine_.stop();
                if (cfg_.value("toggle_popup", true)) toast_.show_toggle_popup(false, cfg_);
                post_json_to_ui({{"type", "toast"}, {"message", "Recording turned OFF."}});
            } else {
                bool ok = engine_.start(false);
                if (ok && cfg_.value("toggle_popup", true)) toast_.show_toggle_popup(true, cfg_);
                post_json_to_ui({{"type", "toast"}, {"message", ok ? "Recording turned ON." : "Failed to start recording (check Logs)."}, {"error", !ok}});
            }
        } else if (act == "save_clip") {
            if (cfg_.value("save_popup_start", true)) {
                toast_.show("Instant Replay — Saving Clip…", "Writing replay buffer to disk", cfg_, 1400);
            }
            std::thread([this] {
                auto res = engine_.save_clip_now();
                post_json_async({{"type", "toast"},
                                 {"message", res.value("ok", false) ? ("Saved clip: " + res.value("name", std::string(""))) : res.value("error", std::string("Save failed"))},
                                 {"error", !res.value("ok", false)}});
            }).detach();
        } else if (act == "open_dashboard" || act == "preview_dashboard") {
            dashboard_.open(cfg_, engine_.tools());
        } else if (act == "trim_ram") {
            double before = process_rss_mb(0);
            trim_working_set();
            double after = process_rss_mb(0);
            post_json_to_ui({{"type", "toast"}, {"message", "Working set trimmed: " + std::to_string(static_cast<int>(before)) + " MB -> " + std::to_string(static_cast<int>(after)) + " MB"}});
        } else if (act == "save_settings") {
            if (m.contains("cfg") && m["cfg"].is_object()) apply_saved_settings(m["cfg"]);
        } else if (act == "reset_defaults") {
            apply_saved_settings(default_settings());
            handle_ui_message({{"action", "init"}});
        } else if (act == "validate_cmd") {
            std::string kind = m.value("kind", std::string("record"));
            std::string cmd = m.value("cmd", std::string(""));
            nlohmann::json c = m.contains("cfg") ? m["cfg"] : cfg_;
            auto res = enforce_and_parse_cmdline(cmd, c, kind);
            std::string msg = res.reversions.empty()
                ? ("Validated " + kind + " command (0 incompatibilities).")
                : ("Auto-reverted " + std::to_string(res.reversions.size()) + " incompatible parameter(s) in " + kind + " command.");
            post_json_to_ui({{"type", "cmd_validated"}, {"kind", kind}, {"ok", true}, {"sanitized_cmd", res.sanitized_cmd}, {"message", msg}});
        } else if (act == "test_capture") {
            nlohmann::json c = m.contains("cfg") ? m["cfg"] : cfg_;
            std::string ffm = engine_.tools().ffmpeg;
            std::thread([this, c, ffm] {
                auto r = test_capture_now(c, ffm);
                post_json_async({{"type", "toast"}, {"message", r.value("message", std::string("Capture test finished"))}, {"error", !r.value("ok", false)}});
            }).detach();
        } else if (act == "test_codecs") {
            nlohmann::json c = m.contains("cfg") ? m["cfg"] : cfg_;
            std::string ffm = engine_.tools().ffmpeg;
            std::thread([this, c, ffm] {
                auto r = test_codecs_together(c, ffm);
                post_json_async({{"type", "toast"}, {"message", r.value("message", std::string("Codec test finished"))}, {"error", !r.value("ok", false)}});
            }).detach();
        } else if (act == "detect_gpus") {
            std::string ffm = engine_.tools().ffmpeg;
            std::thread([this, ffm] {
                auto r = detect_gpus_and_encoders(ffm);
                std::string msg = "Detected " + std::to_string(r["gpus"].size()) + " GPU(s) & " + std::to_string(r["encoders"].size()) + " encoder(s)";
                if (!r["gpus"].empty()) msg += ": " + r["gpus"][0].get<std::string>();
                post_json_async({{"type", "toast"}, {"message", msg}});
            }).detach();
        } else if (act == "rescan_audio") {
            auto devs = enumerate_wasapi_outputs();
            post_json_to_ui({{"type", "toast"}, {"message", "Audio rescan found " + std::to_string(devs.devices.size()) + " active output(s); default: " + (devs.default_device.empty() ? "none" : devs.default_device)}});
        } else if (act == "check_ffmpeg_update") {
            std::string ffm = engine_.tools().ffmpeg;
            std::string ch = cfg_.value("ffmpeg_channel", std::string("stable"));
            std::thread([this, ffm, ch] {
                auto r = check_ffmpeg_update(ffm, ch);
                post_json_async({{"type", "toast"}, {"message", r.value("message", std::string("FFmpeg checked"))}});
            }).detach();
        } else if (act == "pick_folder") {
            std::string key = m.value("key", std::string(""));
            std::string picked = browse_for_folder(hwnd_, "Select folder for " + key);
            if (!picked.empty()) post_json_to_ui({{"type", "folder_picked"}, {"key", key}, {"path", picked}});
        } else if (act == "open_folder") {
            std::wstring p = app_paths().app_dir.wstring();
            ShellExecuteW(hwnd_, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else if (act == "open_log_file") {
            std::wstring p = log_hub().log_path().wstring();
            ShellExecuteW(hwnd_, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else if (act == "preview_clip_popup") {
            nlohmann::json c = m.contains("cfg") ? m["cfg"] : cfg_;
            toast_.show("Instant Replay — Clip Saved", "Preview_Cyberpunk2077_60s.mp4 (142.8 MB)", c, 2800);
            post_json_to_ui({{"type", "toast"}, {"message", "Displayed focus-safe Clip Saved pop-up preview."}});
        } else if (act == "preview_toggle_popup") {
            nlohmann::json c = m.contains("cfg") ? m["cfg"] : cfg_;
            toast_.show_toggle_popup(true, c, 2400);
            post_json_to_ui({{"type", "toast"}, {"message", "Displayed focus-safe Recording ON/OFF pop-up preview."}});
        } else if (act == "export_logs") {
            std::vector<std::string> lvls;
            if (m.contains("levels") && m["levels"].is_array()) {
                for (const auto& x : m["levels"]) lvls.push_back(x.get<std::string>());
            }
            auto r = log_hub().export_logs_by_levels(app_paths().app_dir, lvls, m.value("mode", std::string("Individual")), m.value("do_archive", true));
            post_json_to_ui({{"type", "toast"}, {"message", "Exported " + std::to_string(r.value("count", 0)) + " log line(s) to " + r.value("path", std::string(""))}});
        } else if (act == "verify_log_integrity") {
            log_hub().flush_and_checkpoint();
            auto rep = verify_log_file(log_hub().log_path());
            post_json_to_ui({{"type", "toast"},
                             {"message", rep.ok
                                 ? ("Log CRC32 integrity PASSED (" + std::to_string(rep.lines) + " lines, " + std::to_string(rep.checkpoints) + " checkpoints)")
                                 : ("Log integrity issues: " + (rep.problems.empty() ? "unknown" : rep.problems[0]))},
                             {"error", !rep.ok}});
        } else if (act == "copy_diagnostics") {
            copy_to_clipboard(hwnd_, log_hub().build_diagnostics_text(cfg_, engine_.status_json()));
            post_json_to_ui({{"type", "toast"}, {"message", "Copied full diagnostics report to clipboard."}});
        } else if (act == "save_diagnostics_zip") {
            auto r = log_hub().save_diagnostics_zip(app_paths().app_dir, cfg_, engine_.status_json());
            post_json_to_ui({{"type", "toast"}, {"message", "Saved diagnostics archive: " + r.value("path", std::string(""))}});
        }
    }

    void suspend_to_tray() {
        ShowWindow(hwnd_, SW_HIDE);
#if defined(WIR_HAS_WEBVIEW2) && WIR_HAS_WEBVIEW2
        if (wv_ctrl_) wv_ctrl_->put_IsVisible(FALSE);
        if (wv_) {
            ICoreWebView2_3* wv3 = nullptr;
            if (SUCCEEDED(wv_->QueryInterface(IID_PPV_ARGS(&wv3))) && wv3) {
                wv3->TrySuspend(make_wv2_handler<ICoreWebView2TrySuspendCompletedHandler, HRESULT, BOOL>(
                    [](HRESULT, BOOL) -> HRESULT { return S_OK; }));
                wv3->Release();
            }
        }
#endif
        if (cfg_.value("trim_memory_in_tray", false)) {
            trim_working_set();
        }
    }

    void restore_from_tray() {
#if defined(WIR_HAS_WEBVIEW2) && WIR_HAS_WEBVIEW2
        if (wv_) {
            ICoreWebView2_3* wv3 = nullptr;
            if (SUCCEEDED(wv_->QueryInterface(IID_PPV_ARGS(&wv3))) && wv3) {
                wv3->Resume();
                wv3->Release();
            }
        }
        if (wv_ctrl_) wv_ctrl_->put_IsVisible(TRUE);
#endif
        ShowWindow(hwnd_, SW_SHOWNORMAL);
        SetForegroundWindow(hwnd_);
    }

    void init_webview2() {
#if defined(WIR_HAS_WEBVIEW2) && WIR_HAS_WEBVIEW2
        auto udata = (app_paths().app_dir / "WebView2Cache").wstring();
        CreateCoreWebView2EnvironmentWithOptions(
            nullptr, udata.c_str(), nullptr,
            make_wv2_handler<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, HRESULT, ICoreWebView2Environment*>(
                [this](HRESULT hr, ICoreWebView2Environment* env) -> HRESULT {
                    if (FAILED(hr) || !env) {
                        log_hub().log("ERROR", "gui", "WebView2 environment creation failed (hr=" + std::to_string(hr) + ")");
                        return S_OK;
                    }
                    wv_env_ = env;
                    wv_env_->AddRef();
                    env->CreateCoreWebView2Controller(
                        hwnd_,
                        make_wv2_handler<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, HRESULT, ICoreWebView2Controller*>(
                            [this](HRESULT hr2, ICoreWebView2Controller* ctrl) -> HRESULT {
                                if (FAILED(hr2) || !ctrl) {
                                    log_hub().log("ERROR", "gui", "WebView2 controller creation failed");
                                    return S_OK;
                                }
                                wv_ctrl_ = ctrl;
                                wv_ctrl_->AddRef();
                                wv_ctrl_->get_CoreWebView2(&wv_);

                                // Set dark background color immediately so there is zero white flash
                                ICoreWebView2Controller2* ctrl2 = nullptr;
                                if (SUCCEEDED(wv_ctrl_->QueryInterface(IID_PPV_ARGS(&ctrl2))) && ctrl2) {
                                    COREWEBVIEW2_COLOR bg{255, 10, 11, 16};
                                    ctrl2->put_DefaultBackgroundColor(bg);
                                    ctrl2->Release();
                                }

                                RECT bounds{};
                                GetClientRect(hwnd_, &bounds);
                                wv_ctrl_->put_Bounds(bounds);

                                if (wv_) {
                                    ICoreWebView2Settings* st = nullptr;
                                    if (SUCCEEDED(wv_->get_Settings(&st)) && st) {
                                        st->put_IsStatusBarEnabled(FALSE);
                                        st->put_AreDefaultContextMenusEnabled(FALSE);
                                        st->put_IsZoomControlEnabled(FALSE);
                                        st->Release();
                                    }

                                    // Pure in-memory resource serving on https://wir.local/* (0 TCP sockets!)
                                    wv_->AddWebResourceRequestedFilter(L"https://wir.local/*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
                                    wv_->add_WebResourceRequested(
                                        make_wv2_handler<ICoreWebView2WebResourceRequestedEventHandler, ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs*>(
                                            [this](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
                                                IStream* stream = SHCreateMemStream(
                                                    reinterpret_cast<const BYTE*>(EMBEDDED_UI_HTML.data()),
                                                    static_cast<UINT>(EMBEDDED_UI_HTML.size()));
                                                ICoreWebView2WebResourceResponse* resp = nullptr;
                                                if (stream && wv_env_ && SUCCEEDED(wv_env_->CreateWebResourceResponse(
                                                        stream, 200, L"OK",
                                                        L"Content-Type: text/html; charset=utf-8\r\nCache-Control: no-store",
                                                        &resp))) {
                                                    args->put_Response(resp);
                                                    resp->Release();
                                                }
                                                if (stream) stream->Release();
                                                return S_OK;
                                            }),
                                        &tok_res_);

                                    wv_->add_WebMessageReceived(
                                        make_wv2_handler<ICoreWebView2WebMessageReceivedEventHandler, ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs*>(
                                            [this](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                                                LPWSTR raw = nullptr;
                                                if (SUCCEEDED(args->get_WebMessageAsJson(&raw)) && raw) {
                                                    try {
                                                        auto j = nlohmann::json::parse(wide_to_utf8(raw));
                                                        handle_ui_message(j);
                                                    } catch (...) {}
                                                    CoTaskMemFree(raw);
                                                }
                                                return S_OK;
                                            }),
                                        &tok_msg_);

                                    wv_ready_ = true;
                                    wv_->Navigate(L"https://wir.local/index.html");
                                    log_hub().log("INFO", "gui", "OS-Native WebView2 Cyberpunk 2077 2.5D HUD initialized (0 HTTP ports)");
                                }
                                return S_OK;
                            }));
                    return S_OK;
                }));
#endif
    }

    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        auto* self = reinterpret_cast<WebViewDesktopApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

        if (self->wm_taskbar_created_ != 0 && msg == self->wm_taskbar_created_) {
            self->tray_.recreate_after_explorer_restart();
            return 0;
        }

        switch (msg) {
            case WM_SIZE: {
#if defined(WIR_HAS_WEBVIEW2) && WIR_HAS_WEBVIEW2
                if (self->wv_ctrl_) {
                    RECT rc{};
                    GetClientRect(hwnd, &rc);
                    self->wv_ctrl_->put_Bounds(rc);
                }
#endif
                return 0;
            }
            case WM_WIR_ASYNC_IPC: {
                auto* j = reinterpret_cast<nlohmann::json*>(lp);
                if (j) {
                    self->post_json_to_ui(*j);
                    delete j;
                }
                return 0;
            }
            case WM_WIR_SWITCH_TAB: {
                const char* tabs[] = {"media", "system", "logs"};
                size_t idx = wp < 3 ? static_cast<size_t>(wp) : 0;
                self->post_json_to_ui({{"type", "switch_tab"}, {"tab", tabs[idx]}});
                return 0;
            }
            case WM_WIR_SCROLL_TEST: {
                self->post_json_to_ui({{"type", "scroll_test"}, {"y", static_cast<int>(wp)}});
                return 0;
            }
            case WM_WIR_TOGGLE_HELP: {
                self->post_json_to_ui({{"type", "toggle_help"}, {"open", wp != 0}});
                return 0;
            }
            case WM_WIR_OPEN_DASH: {
                self->dashboard_.open(self->cfg_, self->engine_.tools());
                return 0;
            }
            case WM_WIR_PREV_TOAST: {
                if (wp == 0) self->toast_.show("Instant Replay — Clip Saved", "Preview_Cyberpunk2077_60s.mp4 (142.8 MB)", self->cfg_, 2800);
                else self->toast_.show_toggle_popup(true, self->cfg_, 2400);
                return 0;
            }
            case WM_WIR_SET_TRACE: {
                nlohmann::json nc = self->cfg_;
                nc["log_level"] = "TRACE";
                self->apply_saved_settings(nc);
                return 0;
            }
            case WM_WIR_SAVE_CLIP: {
                log_hub().log("INFO", "hotkeys", "WM_WIR_SAVE_CLIP dispatching async clip save");
                self->handle_ui_message({{"action", "save_clip"}});
                return 0;
            }
            case WM_WIR_OPEN_FIELD_HELP: {
                self->post_json_to_ui({{"type", "open_field_help"}, {"key", "video_encoder"}});
                return 0;
            }
            case WM_WIR_TRAYICON: {
                UINT ev = SystemTrayIcon::decode_event(lp);
                log_hub().log("TRACE", "tray", "WM_WIR_TRAYICON received: raw_lp=" + std::to_string(lp) + " ev=" + std::to_string(ev));
                if (SystemTrayIcon::is_restore_event(ev)) {
                    log_hub().log("INFO", "tray", "Tray icon restore event triggered");
                    self->restore_from_tray();
                } else if (SystemTrayIcon::is_context_menu_event(ev)) {
                    UINT cmd = self->tray_.track_context_menu(hwnd, self->engine_.is_running());
                    if (cmd == TRAY_CMD_SHOW) self->restore_from_tray();
                    else if (cmd == TRAY_CMD_TOGGLE) self->handle_ui_message({{"action", "toggle_record"}});
                    else if (cmd == TRAY_CMD_SAVE_CLIP) self->handle_ui_message({{"action", "save_clip"}});
                    else if (cmd == TRAY_CMD_DASHBOARD) self->dashboard_.open(self->cfg_, self->engine_.tools());
                    else if (cmd == TRAY_CMD_TOAST_TEST) self->toast_.show("Instant Replay — Clip Saved", "Preview_Cyberpunk2077_60s.mp4 (142.8 MB)", self->cfg_, 2800);
                    else if (cmd == TRAY_CMD_OPEN_CLIPS) open_path(resolve_clip_dir(self->cfg_));
                    else if (cmd == TRAY_CMD_TRIM_RAM) self->handle_ui_message({{"action", "trim_ram"}});
                    else if (cmd == TRAY_CMD_QUIT) DestroyWindow(hwnd);
                }
                return 0;
            }
            case WM_CLOSE: {
                if (self->cfg_.value("close_to_tray", true)) {
                    self->suspend_to_tray();
                    return 0;
                }
                DestroyWindow(hwnd);
                return 0;
            }
            case WM_WTSSESSION_CHANGE: {
                if (wp == WTS_SESSION_LOCK) self->engine_.set_session_locked(true);
                else if (wp == WTS_SESSION_UNLOCK) self->engine_.set_session_locked(false);
                return 0;
            }
            case WM_DESTROY: {
                WTSUnRegisterSessionNotification(hwnd);
                self->tray_.remove();
#if defined(WIR_HAS_WEBVIEW2) && WIR_HAS_WEBVIEW2
                if (self->wv_ctrl_) { self->wv_ctrl_->Close(); self->wv_ctrl_->Release(); self->wv_ctrl_ = nullptr; }
                if (self->wv_) { self->wv_->Release(); self->wv_ = nullptr; }
                if (self->wv_env_) { self->wv_env_->Release(); self->wv_env_ = nullptr; }
#endif
                PostQuitMessage(0);
                return 0;
            }
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

public:
    WebViewDesktopApp(nlohmann::json& cfg, ReplayEngine& engine, NativeClipToast& toast,
                      HotkeyManager& hotkeys, ProcessWatcher& watcher)
        : cfg_(cfg), engine_(engine), toast_(toast), hotkeys_(hotkeys), watcher_(watcher) {}

    ~WebViewDesktopApp() {
        if (icon_big_) DestroyIcon(icon_big_);
        if (icon_sm_) DestroyIcon(icon_sm_);
    }

    int run(bool start_minimized) {
        HRESULT hr_co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        icon_big_ = load_app_icon(32);
        icon_sm_ = load_app_icon(16);

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = wnd_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hIcon = icon_big_;
        wc.hIconSm = icon_sm_;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = CreateSolidBrush(RGB(10, 11, 16));
        wc.lpszClassName = L"WIR_NativeDesktopMainWnd";
        RegisterClassExW(&wc);

        RECT wa{0, 0, 1280, 820};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        int wa_w = wa.right - wa.left;
        int wa_h = wa.bottom - wa.top;
        int win_w = std::min(1280, std::max(860, wa_w - 16));
        int win_h = std::min(820, std::max(620, wa_h - 16));
        int win_x = wa.left + std::max(0, (wa_w - win_w) / 2);
        int win_y = wa.top + std::max(0, (wa_h - win_h) / 2);
        hwnd_ = CreateWindowExW(
            0, wc.lpszClassName, L"Windows Instant Replay v8.0.0",
            WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
            win_x, win_y, win_w, win_h,
            nullptr, nullptr, wc.hInstance, this);
        if (!hwnd_) {
            if (SUCCEEDED(hr_co)) CoUninitialize();
            return 1;
        }

        // Native Windows 10/11 Dark Titlebar
        BOOL dark = TRUE;
        DwmSetWindowAttribute(hwnd_, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));

        // Dual Icon: System Tray Icon
        WTSRegisterSessionNotification(hwnd_, NOTIFY_FOR_THIS_SESSION);
        wm_taskbar_created_ = RegisterWindowMessageW(L"TaskbarCreated");
        tray_.create(hwnd_, L"Windows Instant Replay v8.0.0 — Ready");
        hotkeys_.set("save", cfg_.value("hotkey", std::string("alt+f10")), [this] {
            if (hwnd_) PostMessageW(hwnd_, WM_WIR_SAVE_CLIP, 0, 0);
            else engine_.save_clip_now();
        });

        // Register dashboard hotkey
        hotkeys_.set("dashboard", cfg_.value("dashboard_hotkey", std::string("alt+f9")), [this] {
            if (hwnd_) PostMessageW(hwnd_, WM_WIR_OPEN_DASH, 0, 0);
        });

        init_webview2();

        if (!start_minimized) {
            ShowWindow(hwnd_, SW_SHOWNORMAL);
            UpdateWindow(hwnd_);
        }

        if (cfg_.value("record_on_launch", true) && !cfg_.value("auto_mode", false)) {
            engine_.start(false);
        }

        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (SUCCEEDED(hr_co)) CoUninitialize();
        return static_cast<int>(msg.wParam);
    }
};

} // namespace wir

#endif // _WIN32
