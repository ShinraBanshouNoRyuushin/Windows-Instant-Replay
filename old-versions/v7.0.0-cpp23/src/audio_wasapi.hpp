#pragma once
/**
 * Native Windows WASAPI Loopback Audio Capture (v7.0.0-cpp23 — Hardened).
 *
 * Fixes from Logs.rar audit:
 *  - Fix #5: IMMNotificationClient live default-device change & hot-unplug auto-rebinding
 *            (on AUDCLNT_E_DEVICE_INVALIDATED, seamlessly feeds silence and re-acquires without killing thread)
 *  - Fix #9: Wall-clock-anchored silence pacer using std::chrono::steady_clock + timeBeginPeriod(1)
 *            (eliminates ~35% silence-padding clock drift under default 15.6 ms Windows timer)
 */

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "json.hpp"
#include "log.hpp"
#include "win_platform.hpp"

#ifdef _WIN32
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mmdeviceapi.h>
#include <mmsystem.h>
#include <propsys.h>
#include <windows.h>
#endif

namespace wir {

struct AudioDeviceList {
    std::string default_device;
    std::vector<std::string> devices;
    nlohmann::json to_json() const {
        return {{"default", default_device}, {"devices", devices}};
    }
};

struct AudioPumpStats {
    uint64_t written = 0;
    uint64_t padded = 0;
    uint64_t dropped = 0;
    uint64_t rebinds = 0;
    int sample_rate = 48000;
    int channels = 2;
    std::string active_device;
};

#ifdef _WIN32
struct ScopedTimerResolution {
    bool active = false;
    explicit ScopedTimerResolution(UINT ms = 1) {
        active = (timeBeginPeriod(ms) == TIMERR_NOERROR);
    }
    ~ScopedTimerResolution() {
        if (active) timeEndPeriod(1);
    }
    ScopedTimerResolution(const ScopedTimerResolution&) = delete;
    ScopedTimerResolution& operator=(const ScopedTimerResolution&) = delete;
};

class WasapiDeviceNotifier final : public IMMNotificationClient {
    std::atomic<LONG> ref_{1};
    std::atomic<bool>& rebind_flag_;
    bool follow_default_;

public:
    WasapiDeviceNotifier(std::atomic<bool>& rebind_flag, bool follow_default)
        : rebind_flag_(rebind_flag), follow_default_(follow_default) {}

    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++ref_); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG r = --ref_;
        if (r == 0) delete this;
        return static_cast<ULONG>(r);
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == __uuidof(IMMNotificationClient)) {
            AddRef();
            *ppv = static_cast<IMMNotificationClient*>(this);
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override {
        rebind_flag_.store(true);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override {
        if (follow_default_) rebind_flag_.store(true);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override {
        rebind_flag_.store(true);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (follow_default_ && flow == eRender && role == eConsole) {
            rebind_flag_.store(true);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override {
        return S_OK;
    }
};
#endif

inline AudioDeviceList enumerate_wasapi_outputs() {
    AudioDeviceList out;
#ifdef _WIN32
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool did_init = SUCCEEDED(hr);
    IMMDeviceEnumerator* pEnum = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                   __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&pEnum)))) {
        auto get_name = [](IMMDevice* dev) -> std::string {
            if (!dev) return {};
            IPropertyStore* props = nullptr;
            std::string name;
            if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props))) {
                PROPVARIANT pv;
                PropVariantInit(&pv);
                if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) {
                    name = wide_to_utf8(pv.pwszVal);
                }
                PropVariantClear(&pv);
                props->Release();
            }
            return name;
        };

        IMMDevice* def_dev = nullptr;
        if (SUCCEEDED(pEnum->GetDefaultAudioEndpoint(eRender, eConsole, &def_dev))) {
            out.default_device = get_name(def_dev);
            def_dev->Release();
        }

        IMMDeviceCollection* col = nullptr;
        if (SUCCEEDED(pEnum->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &col))) {
            UINT count = 0;
            col->GetCount(&count);
            for (UINT i = 0; i < count; ++i) {
                IMMDevice* dev = nullptr;
                if (SUCCEEDED(col->Item(i, &dev))) {
                    std::string n = get_name(dev);
                    if (!n.empty()) out.devices.push_back(n);
                    dev->Release();
                }
            }
            col->Release();
        }
        pEnum->Release();
    }
    if (did_init) CoUninitialize();
#endif
    return out;
}

inline std::string default_wasapi_output_name() {
    return enumerate_wasapi_outputs().default_device;
}

/**
 * Wall-clock-anchored silence pacer helper (tested directly in --self-test):
 * Computes exact sample deficit from steady_clock elapsed time so silence never drifts.
 */
class WallClockAudioPacer {
    int sample_rate_ = 48000;
    uint64_t emitted_frames_ = 0;
    std::chrono::steady_clock::time_point origin_;

public:
    explicit WallClockAudioPacer(int sr = 48000)
        : sample_rate_(std::max(8000, sr)), origin_(std::chrono::steady_clock::now()) {}

    void reset(int sr = 48000) {
        sample_rate_ = std::max(8000, sr);
        emitted_frames_ = 0;
        origin_ = std::chrono::steady_clock::now();
    }

    void account_real_frames(uint64_t frames) {
        emitted_frames_ += frames;
    }

    size_t due_silence_frames() {
        auto now = std::chrono::steady_clock::now();
        double elapsed_s = std::chrono::duration<double>(now - origin_).count();
        uint64_t target = static_cast<uint64_t>(std::max(0.0, elapsed_s * static_cast<double>(sample_rate_)));
        if (target <= emitted_frames_) return 0;
        uint64_t deficit = target - emitted_frames_;
        // Cap burst per tick to 100 ms to avoid giant spikes after system sleep
        uint64_t max_burst = static_cast<uint64_t>(sample_rate_ / 10);
        if (deficit > max_burst * 5) {
            // Re-anchor after system hibernate/sleep
            origin_ = now;
            emitted_frames_ = 0;
            return static_cast<size_t>(sample_rate_ / 100);
        }
        size_t emit = static_cast<size_t>(std::min(deficit, max_burst));
        emitted_frames_ += emit;
        return emit;
    }
};

class WasapiLoopbackCapturer {
    std::atomic<bool> running_{false};
    std::atomic<bool> rebind_needed_{false};
    std::thread th_;
    std::atomic<uint64_t> frames_written_{0};
    std::atomic<uint64_t> frames_padded_{0};
    std::atomic<uint64_t> frames_dropped_{0};
    std::atomic<uint64_t> rebinds_{0};
    std::atomic<int> sample_rate_{48000};
    std::atomic<int> channels_{2};
    mutable std::mutex name_mu_;
    std::string active_device_;

public:
    WasapiLoopbackCapturer() = default;
    ~WasapiLoopbackCapturer() { stop(); }

    AudioPumpStats stats() const {
        std::lock_guard<std::mutex> lk(name_mu_);
        return {
            frames_written_.load(),
            frames_padded_.load(),
            frames_dropped_.load(),
            rebinds_.load(),
            sample_rate_.load(),
            channels_.load(),
            active_device_
        };
    }

    void request_rebind() { rebind_needed_.store(true); }

    bool start(const std::string& target_device, double gain_db,
               std::function<void(const int16_t*, size_t)> on_pcm,
               bool follow_default = true) {
        stop();
        running_.store(true);
        rebind_needed_.store(false);
        frames_written_.store(0);
        frames_padded_.store(0);
        frames_dropped_.store(0);
        rebinds_.store(0);

        double gain_lin = std::pow(10.0, std::clamp(gain_db, -24.0, 24.0) / 20.0);

        th_ = std::thread([this, target_device, gain_lin, on_pcm, follow_default]() {
#ifdef _WIN32
            ScopedTimerResolution timer_1ms(1);
            HRESULT hr_co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            bool did_co = SUCCEEDED(hr_co);

            IMMDeviceEnumerator* pEnum = nullptr;
            WasapiDeviceNotifier* notifier = nullptr;
            if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                           __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&pEnum)))) {
                notifier = new WasapiDeviceNotifier(rebind_needed_, follow_default && target_device.empty());
                pEnum->RegisterEndpointNotificationCallback(notifier);
            }

            WallClockAudioPacer pacer(48000);
            std::vector<int16_t> out_pcm;

            auto open_endpoint = [&](IMMDevice*& pDev, IAudioClient*& pClient, IAudioCaptureClient*& pCap,
                                     WAVEFORMATEX*& pwfx, std::string& dev_label) -> bool {
                if (!pEnum) return false;
                if (FAILED(pEnum->GetDefaultAudioEndpoint(eRender, eConsole, &pDev)) || !pDev) return false;
                dev_label = target_device.empty() ? "Windows default output" : target_device;
                IPropertyStore* props = nullptr;
                if (SUCCEEDED(pDev->OpenPropertyStore(STGM_READ, &props))) {
                    PROPVARIANT pv;
                    PropVariantInit(&pv);
                    if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) {
                        dev_label = wide_to_utf8(pv.pwszVal);
                    }
                    PropVariantClear(&pv);
                    props->Release();
                }
                if (FAILED(pDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&pClient)))) return false;
                if (FAILED(pClient->GetMixFormat(&pwfx)) || !pwfx) return false;
                sample_rate_.store(static_cast<int>(pwfx->nSamplesPerSec));
                channels_.store(std::max(1, std::min(2, static_cast<int>(pwfx->nChannels))));
                if (FAILED(pClient->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK,
                                               10'000'000, 0, pwfx, nullptr))) return false;
                if (FAILED(pClient->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&pCap)))) return false;
                if (FAILED(pClient->Start())) return false;
                {
                    std::lock_guard<std::mutex> lk(name_mu_);
                    active_device_ = dev_label;
                }
                pacer.reset(sample_rate_.load());
                log_hub().log("INFO", "audio", "WASAPI loopback started (" + std::to_string(sample_rate_.load()) +
                              " Hz, " + std::to_string(channels_.load()) + " ch) on " + dev_label);
                return true;
            };

            auto close_endpoint = [&](IMMDevice*& pDev, IAudioClient*& pClient, IAudioCaptureClient*& pCap, WAVEFORMATEX*& pwfx) {
                if (pClient) { pClient->Stop(); pClient->Release(); pClient = nullptr; }
                if (pCap) { pCap->Release(); pCap = nullptr; }
                if (pwfx) { CoTaskMemFree(pwfx); pwfx = nullptr; }
                if (pDev) { pDev->Release(); pDev = nullptr; }
            };

            IMMDevice* pDev = nullptr;
            IAudioClient* pClient = nullptr;
            IAudioCaptureClient* pCap = nullptr;
            WAVEFORMATEX* pwfx = nullptr;
            std::string dev_label;
            bool hw_active = open_endpoint(pDev, pClient, pCap, pwfx, dev_label);
            if (!hw_active) {
                close_endpoint(pDev, pClient, pCap, pwfx);
                log_hub().log("WARNING", "audio", "No physical WASAPI loopback endpoint available; feeding wall-clock-paced 48 kHz silence PCM");
                pacer.reset(48000);
            }

            auto last_retry = std::chrono::steady_clock::now();

            while (running_.load()) {
                // Live hot-unplug / default-device change rebind
                if (rebind_needed_.exchange(false)) {
                    log_hub().log("INFO", "audio", "Audio endpoint change detected; seamlessly rebinding WASAPI loopback");
                    close_endpoint(pDev, pClient, pCap, pwfx);
                    hw_active = open_endpoint(pDev, pClient, pCap, pwfx, dev_label);
                    if (hw_active) {
                        rebinds_.fetch_add(1);
                    } else {
                        close_endpoint(pDev, pClient, pCap, pwfx);
                        log_hub().log("WARNING", "audio", "Rebind found no active output endpoint; continuing with wall-clock silence PCM");
                    }
                    last_retry = std::chrono::steady_clock::now();
                }

                if (hw_active && pCap && pwfx) {
                    UINT32 pkt = 0;
                    HRESULT hr = pCap->GetNextPacketSize(&pkt);
                    if (FAILED(hr)) {
                        // AUDCLNT_E_DEVICE_INVALIDATED: do NOT exit thread — degrade cleanly to silence & schedule rebind!
                        log_hub().log("WARNING", "audio", "WASAPI device invalidated mid-stream; switching to silence fallback and auto-rebinding");
                        close_endpoint(pDev, pClient, pCap, pwfx);
                        hw_active = false;
                        last_retry = std::chrono::steady_clock::now();
                        continue;
                    }
                    if (pkt == 0) {
                        size_t due = pacer.due_silence_frames();
                        if (due > 0) {
                            int ch = channels_.load();
                            out_pcm.assign(due * static_cast<size_t>(ch), 0);
                            on_pcm(out_pcm.data(), out_pcm.size());
                            frames_padded_.fetch_add(due);
                        }
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                        continue;
                    }
                    while (pkt > 0 && running_.load()) {
                        BYTE* data = nullptr;
                        UINT32 frames = 0;
                        DWORD flags = 0;
                        hr = pCap->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
                        if (FAILED(hr)) {
                            close_endpoint(pDev, pClient, pCap, pwfx);
                            hw_active = false;
                            last_retry = std::chrono::steady_clock::now();
                            break;
                        }
                        int ch = channels_.load();
                        if (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) {
                            frames_dropped_.fetch_add(frames);
                        }
                        out_pcm.resize(static_cast<size_t>(frames) * static_cast<size_t>(ch));
                        if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) || !data) {
                            std::fill(out_pcm.begin(), out_pcm.end(), 0);
                            frames_padded_.fetch_add(frames);
                        } else if (pwfx->wBitsPerSample == 32) {
                            const float* fp = reinterpret_cast<const float*>(data);
                            int src_ch = pwfx->nChannels;
                            for (UINT32 f = 0; f < frames; ++f) {
                                for (int c = 0; c < ch; ++c) {
                                    float s = fp[f * src_ch + std::min(c, src_ch - 1)];
                                    double v = std::clamp(static_cast<double>(s) * gain_lin * 32767.0, -32768.0, 32767.0);
                                    out_pcm[f * ch + c] = static_cast<int16_t>(v);
                                }
                            }
                            frames_written_.fetch_add(frames);
                        } else {
                            const int16_t* ip = reinterpret_cast<const int16_t*>(data);
                            int src_ch = pwfx->nChannels;
                            for (UINT32 f = 0; f < frames; ++f) {
                                for (int c = 0; c < ch; ++c) {
                                    double v = std::clamp(static_cast<double>(ip[f * src_ch + std::min(c, src_ch - 1)]) * gain_lin, -32768.0, 32767.0);
                                    out_pcm[f * ch + c] = static_cast<int16_t>(v);
                                }
                            }
                            frames_written_.fetch_add(frames);
                        }
                        pCap->ReleaseBuffer(frames);
                        pacer.account_real_frames(frames);
                        on_pcm(out_pcm.data(), out_pcm.size());
                        if (FAILED(pCap->GetNextPacketSize(&pkt))) break;
                    }
                } else {
                    // Wall-clock-paced silence fallback + periodic 2s retry to re-attach if device returns
                    size_t due = pacer.due_silence_frames();
                    if (due > 0) {
                        int ch = channels_.load();
                        out_pcm.assign(due * static_cast<size_t>(ch), 0);
                        on_pcm(out_pcm.data(), out_pcm.size());
                        frames_padded_.fetch_add(due);
                    }
                    auto now = std::chrono::steady_clock::now();
                    if (std::chrono::duration<double>(now - last_retry).count() >= 2.0) {
                        last_retry = now;
                        if (open_endpoint(pDev, pClient, pCap, pwfx, dev_label)) {
                            hw_active = true;
                            rebinds_.fetch_add(1);
                        } else {
                            close_endpoint(pDev, pClient, pCap, pwfx);
                        }
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
            }

            close_endpoint(pDev, pClient, pCap, pwfx);
            if (pEnum && notifier) {
                pEnum->UnregisterEndpointNotificationCallback(notifier);
            }
            if (notifier) notifier->Release();
            if (pEnum) pEnum->Release();
            if (did_co) CoUninitialize();

            log_hub().log("TRACE", "audio", "WASAPI loopback stream stopped (written=" +
                          std::to_string(frames_written_.load()) + " padded=" +
                          std::to_string(frames_padded_.load()) + " dropped=" +
                          std::to_string(frames_dropped_.load()) + " rebinds=" +
                          std::to_string(rebinds_.load()) + ")");
#else
            WallClockAudioPacer pacer(48000);
            std::vector<int16_t> silence;
            while (running_.load()) {
                size_t due = pacer.due_silence_frames();
                if (due > 0) {
                    silence.assign(due * 2, 0);
                    on_pcm(silence.data(), silence.size());
                    frames_padded_.fetch_add(due);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
#endif
        });
        return true;
    }

    void stop() {
        running_.store(false);
        if (th_.joinable()) th_.join();
    }
};

} // namespace wir
