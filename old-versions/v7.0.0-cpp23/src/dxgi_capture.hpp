#pragma once
/**
 * Native DirectX 11 DXGI Desktop Duplication & Fallback Capture (v7.0.0-cpp23).
 *
 * - Zero-copy ID3D11Texture2D capture via IDXGIOutputDuplication (ShadowPlay/ReLive path)
 * - Acquire-before-allocate probe (verifies capture BEFORE touching/resetting ring buffer)
 * - Session-lock & UAC secure-desktop detection via OpenInputDesktop() (eliminates lock-screen retry storms)
 * - Automatic graceful fallback: DXGI Desktop Duplication -> Win32 GDI BitBlt -> Synthetic test pattern
 */

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "log.hpp"

#ifdef _WIN32
#include <d3d11.h>
#include <dxgi1_2.h>
#include <windows.h>
#endif

namespace wir {

enum class CaptureStatus {
    Ok,
    TimeoutNoChange,
    AccessLost,
    DesktopLocked,
    Error
};

struct CapturedFrame {
    int width = 0;
    int height = 0;
    int stride = 0;
    std::vector<uint8_t> bgra; // CPU-accessible BGRA32 (populated for software/lossless/GDI/testsrc)
    bool is_gpu_surface = false;
#ifdef _WIN32
    ID3D11Texture2D* d3d11_tex = nullptr; // Non-owning reference valid until release_gpu_frame()
#endif
};

/**
 * Fix #1 from Logs.rar: Check whether the active input desktop is accessible
 * (returns false during Win+L lock screen, UAC Secure Desktop, Ctrl+Alt+Del, or screensaver).
 */
inline bool is_input_desktop_accessible() {
#ifdef _WIN32
    HDESK hDesk = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!hDesk) return false;
    wchar_t name[128]{};
    DWORD needed = 0;
    bool ok = false;
    if (GetUserObjectInformationW(hDesk, UOI_NAME, name, sizeof(name), &needed)) {
        // Normal interactive user desktop is "Default"; lock screen / UAC is "Winlogon"
        ok = (_wcsicmp(name, L"Default") == 0);
    }
    CloseDesktop(hDesk);
    return ok;
#else
    return true;
#endif
}

class NativeScreenCapturer {
public:
    enum class Backend {
        None,
        DxgiD3D11,
        Win32Gdi,
        Synthetic
    };

    NativeScreenCapturer() = default;
    ~NativeScreenCapturer() { shutdown(); }

    NativeScreenCapturer(const NativeScreenCapturer&) = delete;
    NativeScreenCapturer& operator=(const NativeScreenCapturer&) = delete;

    Backend backend() const { return backend_; }
    std::string backend_name() const {
        switch (backend_) {
            case Backend::DxgiD3D11: return "dxgi_d3d11";
            case Backend::Win32Gdi:  return "win32_gdi";
            case Backend::Synthetic: return "synthetic_testsrc";
            default:                 return "none";
        }
    }
    int width() const { return width_; }
    int height() const { return height_; }
#ifdef _WIN32
    ID3D11Device* d3d11_device() const { return dev_; }
    ID3D11DeviceContext* d3d11_context() const { return ctx_; }
#endif

    /**
     * Acquire-before-allocate initialization:
     * Attempts DXGI Desktop Duplication first (unless gdi/synthetic requested),
     * automatically falls back to Win32 GDI BitBlt if DXGI is unavailable (e.g., headless VM / RDP).
     */
    bool init(const std::string& preferred_mode, int monitor_idx, int synthetic_w = 1280, int synthetic_h = 720) {
        shutdown();
        preferred_mode_ = preferred_mode;
        monitor_idx_ = std::max(0, monitor_idx);

        if (preferred_mode == "testsrc" || preferred_mode == "synthetic") {
            width_ = synthetic_w;
            height_ = synthetic_h;
            backend_ = Backend::Synthetic;
            frame_seq_ = 0;
            log_hub().log("INFO", "capture", "NativeScreenCapturer initialized in synthetic_testsrc mode (" +
                          std::to_string(width_) + "x" + std::to_string(height_) + ")");
            return true;
        }

        if (!is_input_desktop_accessible()) {
            log_hub().log("INFO", "capture", "Input desktop is locked or on secure desktop (Win+L/UAC); deferring capture init");
            return false;
        }

#ifdef _WIN32
        if (preferred_mode != "gdigrab" && preferred_mode != "gdi") {
            if (init_dxgi(monitor_idx_)) {
                backend_ = Backend::DxgiD3D11;
                log_hub().log("INFO", "capture", "Native DXGI D3D11 Desktop Duplication active on monitor " +
                              std::to_string(monitor_idx_) + " (" + std::to_string(width_) + "x" + std::to_string(height_) + ")");
                return true;
            }
            log_hub().log("INFO", "capture", "DXGI Desktop Duplication unavailable on this display; falling back to Win32 GDI BitBlt");
        }

        if (init_gdi(monitor_idx_)) {
            backend_ = Backend::Win32Gdi;
            log_hub().log("INFO", "capture", "Win32 GDI BitBlt capture active (" +
                          std::to_string(width_) + "x" + std::to_string(height_) + ")");
            return true;
        }
#endif
        return false;
    }

    /**
     * Seamless DXGI re-acquire on DXGI_ERROR_ACCESS_LOST (0x887A0026) without disturbing ring buffer.
     */
    bool reacquire_dxgi() {
#ifdef _WIN32
        if (backend_ != Backend::DxgiD3D11) return true;
        if (!is_input_desktop_accessible()) return false;
        release_dupl_only();
        return init_dxgi_duplication_only(monitor_idx_);
#else
        return true;
#endif
    }

    CaptureStatus grab_frame(CapturedFrame& out, int timeout_ms = 16, bool prefer_gpu_only = false) {
        if (backend_ == Backend::Synthetic) {
            generate_synthetic_bgra(out);
            return CaptureStatus::Ok;
        }
#ifdef _WIN32
        if (!is_input_desktop_accessible()) {
            return CaptureStatus::DesktopLocked;
        }
        if (backend_ == Backend::DxgiD3D11) {
            return grab_dxgi(out, timeout_ms, prefer_gpu_only);
        }
        if (backend_ == Backend::Win32Gdi) {
            return grab_gdi(out);
        }
#endif
        return CaptureStatus::Error;
    }

    void release_gpu_frame() {
#ifdef _WIN32
        if (acquired_res_) {
            acquired_res_->Release();
            acquired_res_ = nullptr;
        }
        if (dupl_ && frame_acquired_) {
            dupl_->ReleaseFrame();
            frame_acquired_ = false;
        }
#endif
    }

    void shutdown() {
        release_gpu_frame();
#ifdef _WIN32
        if (staging_) { staging_->Release(); staging_ = nullptr; }
        release_dupl_only();
        if (ctx_) { ctx_->Release(); ctx_ = nullptr; }
        if (dev_) { dev_->Release(); dev_ = nullptr; }
        if (gdi_bmp_) { DeleteObject(gdi_bmp_); gdi_bmp_ = nullptr; }
        if (gdi_mem_dc_) { DeleteDC(gdi_mem_dc_); gdi_mem_dc_ = nullptr; }
        if (gdi_screen_dc_) { ReleaseDC(nullptr, gdi_screen_dc_); gdi_screen_dc_ = nullptr; }
        gdi_bits_ = nullptr;
#endif
        backend_ = Backend::None;
        width_ = 0;
        height_ = 0;
    }

private:
    Backend backend_ = Backend::None;
    std::string preferred_mode_;
    int monitor_idx_ = 0;
    int width_ = 0;
    int height_ = 0;
    uint64_t frame_seq_ = 0;

#ifdef _WIN32
    ID3D11Device* dev_ = nullptr;
    ID3D11DeviceContext* ctx_ = nullptr;
    IDXGIOutputDuplication* dupl_ = nullptr;
    ID3D11Texture2D* staging_ = nullptr;
    IDXGIResource* acquired_res_ = nullptr;
    bool frame_acquired_ = false;

    HDC gdi_screen_dc_ = nullptr;
    HDC gdi_mem_dc_ = nullptr;
    HBITMAP gdi_bmp_ = nullptr;
    void* gdi_bits_ = nullptr;
    int gdi_origin_x_ = 0;
    int gdi_origin_y_ = 0;

    void release_dupl_only() {
        if (acquired_res_) { acquired_res_->Release(); acquired_res_ = nullptr; }
        if (dupl_) {
            if (frame_acquired_) { dupl_->ReleaseFrame(); frame_acquired_ = false; }
            dupl_->Release();
            dupl_ = nullptr;
        }
    }

    bool init_dxgi(int monitor_idx) {
        D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
        UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
                                       nullptr, 0, D3D11_SDK_VERSION, &dev_, &fl, &ctx_);
        if (FAILED(hr) || !dev_ || !ctx_) return false;
        return init_dxgi_duplication_only(monitor_idx);
    }

    bool init_dxgi_duplication_only(int monitor_idx) {
        if (!dev_) return false;
        IDXGIDevice* dxgi_dev = nullptr;
        if (FAILED(dev_->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi_dev)))) return false;
        IDXGIAdapter* adapter = nullptr;
        HRESULT hr = dxgi_dev->GetParent(__uuidof(IDXGIAdapter), reinterpret_cast<void**>(&adapter));
        dxgi_dev->Release();
        if (FAILED(hr) || !adapter) return false;

        IDXGIOutput* out = nullptr;
        hr = adapter->EnumOutputs(static_cast<UINT>(monitor_idx), &out);
        if (FAILED(hr) || !out) {
            hr = adapter->EnumOutputs(0, &out);
        }
        adapter->Release();
        if (FAILED(hr) || !out) return false;

        IDXGIOutput1* out1 = nullptr;
        hr = out->QueryInterface(__uuidof(IDXGIOutput1), reinterpret_cast<void**>(&out1));
        out->Release();
        if (FAILED(hr) || !out1) return false;

        hr = out1->DuplicateOutput(dev_, &dupl_);
        out1->Release();
        if (FAILED(hr) || !dupl_) return false;

        DXGI_OUTDUPL_DESC desc{};
        dupl_->GetDesc(&desc);
        width_ = static_cast<int>(desc.ModeDesc.Width);
        height_ = static_cast<int>(desc.ModeDesc.Height);
        if (width_ <= 0 || height_ <= 0) return false;

        if (staging_) { staging_->Release(); staging_ = nullptr; }
        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(width_);
        td.Height = static_cast<UINT>(height_);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_STAGING;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(dev_->CreateTexture2D(&td, nullptr, &staging_))) {
            release_dupl_only();
            return false;
        }
        return true;
    }

    CaptureStatus grab_dxgi(CapturedFrame& out, int timeout_ms, bool prefer_gpu_only) {
        release_gpu_frame();
        if (!dupl_) return CaptureStatus::AccessLost;

        DXGI_OUTDUPL_FRAME_INFO fi{};
        HRESULT hr = dupl_->AcquireNextFrame(static_cast<UINT>(std::max(1, timeout_ms)), &fi, &acquired_res_);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
            return CaptureStatus::TimeoutNoChange;
        }
        if (hr == DXGI_ERROR_ACCESS_LOST || hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
            log_hub().log("WARNING", "capture", "DXGI_ERROR_ACCESS_LOST (0x887A0026) — re-acquiring duplication without resetting buffer");
            return CaptureStatus::AccessLost;
        }
        if (FAILED(hr) || !acquired_res_) {
            return CaptureStatus::Error;
        }
        frame_acquired_ = true;

        ID3D11Texture2D* tex = nullptr;
        hr = acquired_res_->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex));
        if (FAILED(hr) || !tex) {
            release_gpu_frame();
            return CaptureStatus::Error;
        }

        out.width = width_;
        out.height = height_;
        out.stride = width_ * 4;
        if (prefer_gpu_only) {
            out.is_gpu_surface = true;
            out.d3d11_tex = tex; // Caller uses then calls release_gpu_frame()
            tex->Release(); // acquired_res_ holds the ref until release_gpu_frame()
            return CaptureStatus::Ok;
        }

        // Copy GPU texture to D3D11 staging surface for CPU/software/lossless encoders
        ctx_->CopyResource(staging_, tex);
        tex->Release();

        D3D11_MAPPED_SUBRESOURCE mapped{};
        hr = ctx_->Map(staging_, 0, D3D11_MAP_READ, 0, &mapped);
        if (SUCCEEDED(hr)) {
            out.is_gpu_surface = false;
            out.d3d11_tex = nullptr;
            out.bgra.resize(static_cast<size_t>(width_) * static_cast<size_t>(height_) * 4);
            const uint8_t* src = static_cast<const uint8_t*>(mapped.pData);
            uint8_t* dst = out.bgra.data();
            const size_t row_bytes = static_cast<size_t>(width_) * 4;
            for (int y = 0; y < height_; ++y) {
                std::memcpy(dst + y * row_bytes, src + y * mapped.RowPitch, row_bytes);
            }
            ctx_->Unmap(staging_, 0);
        }
        release_gpu_frame();
        return SUCCEEDED(hr) ? CaptureStatus::Ok : CaptureStatus::Error;
    }

    bool init_gdi(int monitor_idx) {
        struct MonEnum { int target; int cur; RECT rc; bool found; } me{monitor_idx, 0, {0, 0, 0, 0}, false};
        EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR hMon, HDC, LPRECT, LPARAM lp) -> BOOL {
            auto* m = reinterpret_cast<MonEnum*>(lp);
            MONITORINFO mi{sizeof(mi)};
            if (GetMonitorInfoW(hMon, &mi)) {
                if (m->cur == m->target || m->cur == 0) {
                    m->rc = mi.rcMonitor;
                    m->found = true;
                    if (m->cur == m->target) return FALSE;
                }
                m->cur++;
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&me));

        if (me.found && (me.rc.right - me.rc.left) > 0 && (me.rc.bottom - me.rc.top) > 0) {
            gdi_origin_x_ = me.rc.left;
            gdi_origin_y_ = me.rc.top;
            width_ = me.rc.right - me.rc.left;
            height_ = me.rc.bottom - me.rc.top;
        } else {
            gdi_origin_x_ = 0;
            gdi_origin_y_ = 0;
            width_ = std::max(640, GetSystemMetrics(SM_CXSCREEN));
            height_ = std::max(480, GetSystemMetrics(SM_CYSCREEN));
        }
        // Ensure even dimensions for YUV420P encoders
        width_ &= ~1;
        height_ &= ~1;

        gdi_screen_dc_ = GetDC(nullptr);
        if (!gdi_screen_dc_) return false;
        gdi_mem_dc_ = CreateCompatibleDC(gdi_screen_dc_);
        if (!gdi_mem_dc_) return false;

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = width_;
        bmi.bmiHeader.biHeight = -height_; // top-down BGRA
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        gdi_bmp_ = CreateDIBSection(gdi_mem_dc_, &bmi, DIB_RGB_COLORS, &gdi_bits_, nullptr, 0);
        if (!gdi_bmp_ || !gdi_bits_) return false;
        SelectObject(gdi_mem_dc_, gdi_bmp_);
        return true;
    }

    CaptureStatus grab_gdi(CapturedFrame& out) {
        if (!gdi_screen_dc_ || !gdi_mem_dc_ || !gdi_bits_) return CaptureStatus::Error;
        if (!BitBlt(gdi_mem_dc_, 0, 0, width_, height_, gdi_screen_dc_, gdi_origin_x_, gdi_origin_y_, SRCCOPY | CAPTUREBLT)) {
            return CaptureStatus::Error;
        }
        out.width = width_;
        out.height = height_;
        out.stride = width_ * 4;
        out.is_gpu_surface = false;
        out.d3d11_tex = nullptr;
        size_t bytes = static_cast<size_t>(width_) * static_cast<size_t>(height_) * 4;
        out.bgra.resize(bytes);
        std::memcpy(out.bgra.data(), gdi_bits_, bytes);
        return CaptureStatus::Ok;
    }
#endif

    void generate_synthetic_bgra(CapturedFrame& out) {
        out.width = width_;
        out.height = height_;
        out.stride = width_ * 4;
        out.is_gpu_surface = false;
        size_t bytes = static_cast<size_t>(width_) * static_cast<size_t>(height_) * 4;
        out.bgra.resize(bytes);
        uint32_t t = static_cast<uint32_t>(frame_seq_++);
        // Fast moving cyberpunk color bars + animated scan bar
        int bar_x = static_cast<int>((t * 14) % static_cast<uint32_t>(std::max(1, width_)));
        for (int y = 0; y < height_; ++y) {
            uint8_t* row = out.bgra.data() + static_cast<size_t>(y) * out.stride;
            uint8_t g_base = static_cast<uint8_t>((y * 255) / std::max(1, height_));
            for (int x = 0; x < width_; ++x) {
                bool on_bar = (std::abs(x - bar_x) < 18);
                uint8_t* px = row + x * 4;
                if (on_bar) {
                    px[0] = 0x0A; px[1] = 0xEE; px[2] = 0xFC; px[3] = 0xFF; // Cyberpunk yellow #fcee0a
                } else {
                    px[0] = static_cast<uint8_t>((x + t * 3) & 0xFF);       // B
                    px[1] = static_cast<uint8_t>((g_base >> 1) + 20);       // G
                    px[2] = static_cast<uint8_t>(((x ^ y) + t) & 0x7F);     // R
                    px[3] = 0xFF;
                }
            }
        }
    }
};

} // namespace wir
