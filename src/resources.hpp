#pragma once
/**
 * Windows-exclusive Resource & Memory Control (1:1 port of pyir_resources.py).
 *  - set_priority(): SetPriorityClass (idle, below_normal, normal, above_normal, high)
 *  - set_affinity(): SetProcessAffinityMask (e.g. "0-3,6")
 *  - set_io_priority(): NtSetInformationProcess(ProcessIoPriority) low vs normal
 *  - trim_working_set(): EmptyWorkingSet(GetCurrentProcess())
 *  - total_ram_mb() / free_ram_mb(): GlobalMemoryStatusEx
 *  - process_rss_mb(): GetProcessMemoryInfo
 *  - list_gpus(): nvidia-smi query
 */

#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "json.hpp"
#include "log.hpp"
#include "settings.hpp"

#ifdef _WIN32
#include <psapi.h>
#include <windows.h>
#endif

namespace wir {

inline uint32_t priority_class_from_name(const std::string& name) {
#ifdef _WIN32
    if (name == "idle") return IDLE_PRIORITY_CLASS;
    if (name == "below_normal") return BELOW_NORMAL_PRIORITY_CLASS;
    if (name == "above_normal") return ABOVE_NORMAL_PRIORITY_CLASS;
    if (name == "high") return HIGH_PRIORITY_CLASS;
    return NORMAL_PRIORITY_CLASS;
#else
    return 0x20;
#endif
}

inline bool set_process_priority(uint32_t pid, const std::string& name) {
#ifdef _WIN32
    HANDLE h = OpenProcess(PROCESS_SET_INFORMATION, FALSE, pid);
    if (!h) return false;
    BOOL ok = SetPriorityClass(h, priority_class_from_name(name));
    CloseHandle(h);
    return ok != FALSE;
#else
    return false;
#endif
}

inline uint32_t get_process_priority(uint32_t pid) {
#ifdef _WIN32
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return 0;
    DWORD p = GetPriorityClass(h);
    CloseHandle(h);
    return static_cast<uint32_t>(p);
#else
    return 0;
#endif
}

inline bool set_process_affinity(uint32_t pid, const std::vector<int>& cores) {
#ifdef _WIN32
    HANDLE h = OpenProcess(PROCESS_SET_INFORMATION | PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!h) return false;
    DWORD_PTR proc_mask = 0, sys_mask = 0;
    BOOL ok = FALSE;
    if (GetProcessAffinityMask(h, &proc_mask, &sys_mask)) {
        DWORD_PTR mask = 0;
        if (cores.empty()) {
            mask = sys_mask;
        } else {
            for (int c : cores) {
                if (c >= 0 && c < 64) mask |= (static_cast<DWORD_PTR>(1) << c);
            }
            mask &= sys_mask;
            if (mask == 0) mask = sys_mask;
        }
        ok = SetProcessAffinityMask(h, mask);
    }
    CloseHandle(h);
    return ok != FALSE;
#else
    return false;
#endif
}

inline uint64_t get_process_affinity(uint32_t pid) {
#ifdef _WIN32
    HANDLE h = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!h) return 0;
    DWORD_PTR pm = 0, sm = 0;
    GetProcessAffinityMask(h, &pm, &sm);
    CloseHandle(h);
    return static_cast<uint64_t>(pm);
#else
    return 0;
#endif
}

inline bool set_process_io_priority(uint32_t pid, bool low) {
#ifdef _WIN32
    using NtSetInfoProcFn = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) return false;
    auto fn = reinterpret_cast<NtSetInfoProcFn>(GetProcAddress(ntdll, "NtSetInformationProcess"));
    if (!fn) return false;
    HANDLE h = OpenProcess(PROCESS_SET_INFORMATION, FALSE, pid);
    if (!h) return false;
    ULONG io_prio = low ? 1UL : 2UL; // IoPriorityLow = 1, IoPriorityNormal = 2
    LONG status = fn(h, 33UL /* ProcessIoPriority */, &io_prio, sizeof(io_prio));
    CloseHandle(h);
    return status == 0;
#else
    return false;
#endif
}

inline bool trim_working_set() {
#ifdef _WIN32
    return EmptyWorkingSet(GetCurrentProcess()) != FALSE;
#else
    return false;
#endif
}

inline double process_rss_mb(uint32_t pid = 0) {
#ifdef _WIN32
    HANDLE h = (pid == 0) ? GetCurrentProcess() : OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!h) return 0.0;
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    double mb = 0.0;
    if (GetProcessMemoryInfo(h, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
        mb = static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
    }
    if (pid != 0) CloseHandle(h);
    return mb;
#else
    return 0.0;
#endif
}

inline uint64_t total_ram_mb() {
#ifdef _WIN32
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) return ms.ullTotalPhys / (1024ULL * 1024ULL);
#endif
    return 0;
}

inline uint64_t free_ram_mb() {
#ifdef _WIN32
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) return ms.ullAvailPhys / (1024ULL * 1024ULL);
#endif
    return 0;
}

inline std::vector<std::string> apply_self_resources(const nlohmann::json& cfg) {
    std::vector<std::string> notes;
#ifdef _WIN32
    uint32_t pid = GetCurrentProcessId();
    std::string prio = cfg.value("proc_priority", std::string("normal"));
    if (set_process_priority(pid, prio)) {
        notes.push_back("program priority " + prio + ": ok");
    }
    std::string aff = cfg.value("cpu_affinity", std::string(""));
    auto cores = parse_cpu_list(aff, static_cast<int>(std::thread::hardware_concurrency()));
    if (set_process_affinity(pid, cores)) {
        notes.push_back("program cores " + (aff.empty() ? std::string("all") : aff) + ": ok");
    }
    bool low_io = cfg.value("low_io_priority", false);
    if (set_process_io_priority(pid, low_io)) {
        notes.push_back(std::string("low disk priority ") + (low_io ? "on: ok" : "off: ok"));
    }
    for (const auto& n : notes) log_hub().log("INFO", "resources", n);
#endif
    return notes;
}

inline void apply_ffmpeg_resources(uint32_t pid, const nlohmann::json& cfg) {
#ifdef _WIN32
    std::string prio = cfg.value("ffmpeg_priority", std::string("normal"));
    if (prio != "normal") {
        bool ok = set_process_priority(pid, prio);
        log_hub().log("INFO", "resources", "FFmpeg priority " + prio + ": " + (ok ? "ok" : "not applied"));
    }
    std::string aff = cfg.value("ffmpeg_affinity", std::string(""));
    auto cores = parse_cpu_list(aff, static_cast<int>(std::thread::hardware_concurrency()));
    if (!cores.empty()) {
        bool ok = set_process_affinity(pid, cores);
        log_hub().log("INFO", "resources", "FFmpeg cores " + aff + ": " + (ok ? "ok" : "not applied"));
    }
#endif
}

inline std::vector<std::string> list_nvidia_gpus() {
    std::vector<std::string> out;
#ifdef _WIN32
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return out;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"nvidia-smi --query-gpu=index,name,memory.total --format=csv,noheader";
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(wr);
        wr = nullptr;
        WaitForSingleObject(pi.hProcess, 4000);
        char buf[1024];
        DWORD got = 0;
        std::string raw;
        while (ReadFile(rd, buf, sizeof(buf), &got, nullptr) && got > 0) raw.append(buf, got);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        std::istringstream iss(raw);
        std::string line;
        while (std::getline(iss, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (!line.empty() && line.find("not recognized") == std::string::npos) {
                out.push_back("GPU " + line);
            }
        }
    }
    if (wr) CloseHandle(wr);
    CloseHandle(rd);
#endif
    return out;
}

inline nlohmann::json system_resources_json(const nlohmann::json& cfg) {
    uint64_t cap_mb = ring_capacity_bytes(cfg) / (1024ULL * 1024ULL);
    return {
        {"logical_cores", std::thread::hardware_concurrency()},
        {"total_ram_mb", total_ram_mb()},
        {"free_ram_mb", free_ram_mb()},
        {"app_rss_mb", process_rss_mb(0)},
        {"ring_est_mb", cap_mb},
        {"ring_storage", cfg.value("ring_storage", std::string("disk"))}
    };
}

} // namespace wir
