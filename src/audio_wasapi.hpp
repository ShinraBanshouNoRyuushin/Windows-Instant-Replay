#pragma once
/**
 * Native Windows WASAPI Loopback Audio Capture (C++23).
 * 1:1 parity with pyir_core.py WASAPI audio pump:
 *  - Direct COM IMMDeviceEnumerator + IAudioClient (AUDCLNT_STREAMFLAGS_LOOPBACK) + IAudioCaptureClient
 *  - Atomic counters (frames_written, frames_padded, frames_dropped) for 5s monitor TRACE telemetry
 *  - Default output probe for audio-watch TRACE logging
 *  - Clean 48 kHz silence feeder fallback on headless/VM systems without physical speakers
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
#include <windows.h>
#endif

namespace wir {

struct AudioDeviceList {
    std::vector<std::string> devices;
    std::string default_device;

    nlohmann::json to_json() const {
        return {{"devices", devices}, {"default", default_device}};
    }
};

struct AudioPumpStats {
    uint64_t written = 0;
    uint64_t padded = 0;
    uint64_t dropped = 0;
};

inline AudioDeviceList enumerate_wasapi_outputs() {
    AudioDeviceList res;
#ifdef _WIN32
    HRESULT hr_co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* pEnum = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                   __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&pEnum)))) {
        auto get_name = [](IMMDevice* dev) -> std::string {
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
            res.default_device = get_name(def_dev);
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
                    if (!n.empty()) res.devices.push_back(n);
                    dev->Release();
                }
            }
            col->Release();
        }
        pEnum->Release();
    }
    if (SUCCEEDED(hr_co)) CoUninitialize();
#endif
    return res;
}

inline std::string default_wasapi_output_name() {
    return enumerate_wasapi_outputs().default_device;
}

class WasapiLoopbackCapturer {
    std::atomic<bool> running_{false};
    std::thread th_;
    int sample_rate_ = 48000;
    int channels_ = 2;
    std::atomic<uint64_t> frames_written_{0};
    std::atomic<uint64_t> frames_padded_{0};
    std::atomic<uint64_t> frames_dropped_{0};
    std::string active_device_;

public:
    ~WasapiLoopbackCapturer() { stop(); }

    int sample_rate() const { return sample_rate_; }
    int channels() const { return channels_; }

    AudioPumpStats stats() const {
        return {frames_written_.load(), frames_padded_.load(), frames_dropped_.load()};
    }

    bool start(const std::string& target_device, double gain_db,
               std::function<void(const int16_t*, size_t)> on_pcm)
    {
        stop();
        frames_written_.store(0);
        frames_padded_.store(0);
        frames_dropped_.store(0);
        running_.store(true);
        double gain_lin = std::pow(10.0, gain_db / 20.0);

        th_ = std::thread([this, target_device, gain_lin, on_pcm = std::move(on_pcm)] {
#ifdef _WIN32
            HRESULT hr_co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            IMMDeviceEnumerator* pEnum = nullptr;
            IMMDevice* pDev = nullptr;
            IAudioClient* pClient = nullptr;
            IAudioCaptureClient* pCap = nullptr;
            WAVEFORMATEX* pwfx = nullptr;

            std::string dev_label = target_device.empty() ? "(Windows default output)" : target_device;
            log_hub().log("TRACE", "audio", "WASAPI loopback opening stream: target=" + dev_label);

            bool started_hw = false;
            if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                           __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&pEnum)))) {
                if (SUCCEEDED(pEnum->GetDefaultAudioEndpoint(eRender, eConsole, &pDev))) {
                    IPropertyStore* props = nullptr;
                    if (SUCCEEDED(pDev->OpenPropertyStore(STGM_READ, &props))) {
                        PROPVARIANT pv;
                        PropVariantInit(&pv);
                        if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) {
                            active_device_ = wide_to_utf8(pv.pwszVal);
                            dev_label = active_device_;
                        }
                        PropVariantClear(&pv);
                        props->Release();
                    }
                    if (SUCCEEDED(pDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&pClient)))) {
                        if (SUCCEEDED(pClient->GetMixFormat(&pwfx)) && pwfx) {
                            sample_rate_ = static_cast<int>(pwfx->nSamplesPerSec);
                            channels_ = std::max(1, std::min(2, static_cast<int>(pwfx->nChannels)));
                            if (SUCCEEDED(pClient->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK,
                                                              10'000'000, 0, pwfx, nullptr))) {
                                if (SUCCEEDED(pClient->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&pCap)))) {
                                    if (SUCCEEDED(pClient->Start())) {
                                        started_hw = true;
                                        log_hub().log("INFO", "audio", "WASAPI loopback started (" + std::to_string(sample_rate_) + " Hz, " + std::to_string(channels_) + " ch) on " + dev_label);
                                        log_hub().log("TRACE", "audio", "WASAPI audio pump running: device=" + dev_label + " rate=" + std::to_string(sample_rate_) + " ch=" + std::to_string(channels_));
                                    }
                                }
                            }
                        }
                    }
                }
            }

            if (started_hw && pCap && pwfx) {
                std::vector<int16_t> out_pcm;
                while (running_.load()) {
                    UINT32 pkt = 0;
                    if (FAILED(pCap->GetNextPacketSize(&pkt))) break;
                    if (pkt == 0) {
                        size_t n_frames = static_cast<size_t>(sample_rate_ / 100);
                        out_pcm.assign(n_frames * static_cast<size_t>(channels_), 0);
                        on_pcm(out_pcm.data(), out_pcm.size());
                        frames_padded_.fetch_add(n_frames);
                        std::this_thread::sleep_for(std::chrono::milliseconds(10));
                        continue;
                    }
                    while (pkt > 0 && running_.load()) {
                        BYTE* data = nullptr;
                        UINT32 frames = 0;
                        DWORD flags = 0;
                        if (FAILED(pCap->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) break;
                        if (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) {
                            frames_dropped_.fetch_add(frames);
                        }
                        out_pcm.resize(static_cast<size_t>(frames) * static_cast<size_t>(channels_));
                        if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) || !data) {
                            std::fill(out_pcm.begin(), out_pcm.end(), 0);
                            frames_padded_.fetch_add(frames);
                        } else if (pwfx->wBitsPerSample == 32) {
                            const float* fp = reinterpret_cast<const float*>(data);
                            int src_ch = pwfx->nChannels;
                            for (UINT32 f = 0; f < frames; ++f) {
                                for (int c = 0; c < channels_; ++c) {
                                    float s = fp[f * src_ch + std::min(c, src_ch - 1)];
                                    double v = std::clamp(static_cast<double>(s) * gain_lin * 32767.0, -32768.0, 32767.0);
                                    out_pcm[f * channels_ + c] = static_cast<int16_t>(v);
                                }
                            }
                            frames_written_.fetch_add(frames);
                        } else {
                            const int16_t* ip = reinterpret_cast<const int16_t*>(data);
                            int src_ch = pwfx->nChannels;
                            for (UINT32 f = 0; f < frames; ++f) {
                                for (int c = 0; c < channels_; ++c) {
                                    double v = std::clamp(static_cast<double>(ip[f * src_ch + std::min(c, src_ch - 1)]) * gain_lin, -32768.0, 32767.0);
                                    out_pcm[f * channels_ + c] = static_cast<int16_t>(v);
                                }
                            }
                            frames_written_.fetch_add(frames);
                        }
                        pCap->ReleaseBuffer(frames);
                        on_pcm(out_pcm.data(), out_pcm.size());
                        if (FAILED(pCap->GetNextPacketSize(&pkt))) break;
                    }
                }
                pClient->Stop();
            } else {
                log_hub().log("WARNING", "audio", "No physical WASAPI loopback endpoint available; feeding clean 48 kHz silence PCM");
                log_hub().log("TRACE", "audio", "WASAPI fallback silence pump started (48000 Hz, 2 ch)");
                std::vector<int16_t> silence(480 * 2, 0);
                while (running_.load()) {
                    on_pcm(silence.data(), silence.size());
                    frames_padded_.fetch_add(480);
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
            }

            log_hub().log("TRACE", "audio", "WASAPI loopback stream stopped (written=" +
                          std::to_string(frames_written_.load()) + " padded=" +
                          std::to_string(frames_padded_.load()) + " dropped=" +
                          std::to_string(frames_dropped_.load()) + ")");

            if (pwfx) CoTaskMemFree(pwfx);
            if (pCap) pCap->Release();
            if (pClient) pClient->Release();
            if (pDev) pDev->Release();
            if (pEnum) pEnum->Release();
            if (SUCCEEDED(hr_co)) CoUninitialize();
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
