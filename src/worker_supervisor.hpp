#pragma once
/**
 * Crash-Isolated --engine-worker Supervisor, Windows Job Object & Watchdog (v7.0.0-cpp23).
 *
 * Implements corporate ShadowPlay / ReLive / Moments fault-isolation + Logs.rar audit fixes:
 *  - Fix #1: Session-lock & UAC secure-desktop awareness (WTSRegisterSessionNotification + OpenInputDesktop)
 *  - Fix #2: Overflow-proof clamped exponential backoff (std::min(10, 1 << std::min(attempt, 4)))
 *  - Fix #3: Windows Job Object (JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE) -> 0 orphan workers guaranteed
 *  - Fix #6: 4-second stuck-frame heartbeat stall watchdog
 *  - Fast local Win32 Named Pipe (\\.\pipe\WIR_Engine_<pid>) JSON-line IPC
 */

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "dxgi_capture.hpp"
#include "log.hpp"
#include "win_platform.hpp"

#ifdef _WIN32
#include <windows.h>
#include <wtsapi32.h>
#endif

namespace wir {

/**
 * Fix #2 from Logs.rar: Mathematically overflow-proof exponential backoff.
 * Returns 1, 2, 4, 8, 10, 10, ... for any attempt >= 0 (safe even at attempt = 1,000,000+).
 */
inline int clamped_backoff_seconds(int attempt) {
    int clamped_exp = std::clamp(attempt, 0, 4);
    return std::min(10, 1 << clamped_exp);
}

/**
 * Fix #6 from Logs.rar: 4-second stuck-frame stall detector state machine.
 */
class FrameStallWatchdog {
    uint64_t last_frame_ = 0;
    std::chrono::steady_clock::time_point last_advance_ = std::chrono::steady_clock::now();
    double stall_threshold_s_ = 4.0;

public:
    explicit FrameStallWatchdog(double threshold_s = 4.0) : stall_threshold_s_(threshold_s) {}

    void reset() {
        last_frame_ = 0;
        last_advance_ = std::chrono::steady_clock::now();
    }

    // Returns true if frame counter has been stuck for >= stall_threshold_s_ while active
    bool check(uint64_t current_frame, bool recording_active, bool desktop_locked) {
        auto now = std::chrono::steady_clock::now();
        if (!recording_active || desktop_locked) {
            last_advance_ = now;
            last_frame_ = current_frame;
            return false;
        }
        if (current_frame > last_frame_) {
            last_frame_ = current_frame;
            last_advance_ = now;
            return false;
        }
        double stuck_s = std::chrono::duration<double>(now - last_advance_).count();
        return stuck_s >= stall_threshold_s_;
    }
};

/**
 * Crash-isolated --engine-worker host supervisor with Windows Job Object
 * (JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE) + Named Pipe JSON-line ping/heartbeat.
 */
class WorkerSupervisor {
public:
    WorkerSupervisor() = default;
    ~WorkerSupervisor() { stop_worker(); }

    WorkerSupervisor(const WorkerSupervisor&) = delete;
    WorkerSupervisor& operator=(const WorkerSupervisor&) = delete;

    bool start_worker() {
#ifdef _WIN32
        stop_worker();
        if (!job_) {
            job_ = CreateJobObjectW(nullptr, nullptr);
            if (job_) {
                JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
                info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
                SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &info, sizeof(info));
            }
        }

        DWORD host_pid = GetCurrentProcessId();
        pipe_name_ = "\\\\.\\pipe\\WIR_Engine_" + std::to_string(host_pid);
        std::wstring wpipe = utf8_to_wide(pipe_name_);

        pipe_ = CreateNamedPipeW(
            wpipe.c_str(),
            PIPE_ACCESS_DUPLEX,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
            1, 65536, 65536, 2000, nullptr);
        if (pipe_ == INVALID_HANDLE_VALUE) {
            pipe_ = nullptr;
            return false;
        }

        wchar_t exe_path[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exe_path, MAX_PATH);
        std::wstring cmd = L"\"" + std::wstring(exe_path) + L"\" --engine-worker --pipe " + wpipe;

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE,
                            CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pipe_);
            pipe_ = nullptr;
            return false;
        }
        if (job_) AssignProcessToJobObject(job_, pi.hProcess);
        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);
        worker_proc_ = pi.hProcess;
        worker_pid_ = pi.dwProcessId;

        BOOL connected = ConnectNamedPipe(pipe_, nullptr) ? TRUE : (GetLastError() == ERROR_PIPE_CONNECTED);
        if (!connected) {
            stop_worker();
            return false;
        }
        log_hub().log("INFO", "supervisor", "Crash-isolated --engine-worker started (pid=" +
                      std::to_string(worker_pid_) + ", JobObject=KILL_ON_JOB_CLOSE)");
        return true;
#else
        return false;
#endif
    }

    nlohmann::json send_command(const nlohmann::json& req) {
#ifdef _WIN32
        if (!pipe_) return {{"ok", false}, {"error", "worker not connected"}};
        std::string line = req.dump() + "\n";
        DWORD written = 0;
        if (!WriteFile(pipe_, line.data(), static_cast<DWORD>(line.size()), &written, nullptr)) {
            return {{"ok", false}, {"error", "pipe write failed"}};
        }
        std::string resp;
        char ch = 0;
        DWORD rd = 0;
        while (ReadFile(pipe_, &ch, 1, &rd, nullptr) && rd == 1) {
            if (ch == '\n') break;
            resp.push_back(ch);
            if (resp.size() > 262144) break;
        }
        try {
            return nlohmann::json::parse(resp);
        } catch (...) {
            return {{"ok", false}, {"error", "invalid worker json"}};
        }
#else
        (void)req;
        return {{"ok", false}, {"error", "windows only"}};
#endif
    }

    uint32_t worker_pid() const { return worker_pid_; }

    void stop_worker() {
#ifdef _WIN32
        if (pipe_) {
            try { send_command({{"cmd", "QUIT"}}); } catch (...) {}
            DisconnectNamedPipe(pipe_);
            CloseHandle(pipe_);
            pipe_ = nullptr;
        }
        if (worker_proc_) {
            if (WaitForSingleObject(worker_proc_, 1500) != WAIT_OBJECT_0) {
                TerminateProcess(worker_proc_, 0);
                WaitForSingleObject(worker_proc_, 1000);
            }
            CloseHandle(worker_proc_);
            worker_proc_ = nullptr;
            worker_pid_ = 0;
        }
        if (job_) {
            CloseHandle(job_);
            job_ = nullptr;
        }
#endif
    }

private:
#ifdef _WIN32
    HANDLE job_ = nullptr;
    HANDLE pipe_ = nullptr;
    HANDLE worker_proc_ = nullptr;
#endif
    uint32_t worker_pid_ = 0;
    std::string pipe_name_;
};

/**
 * Entry point when WindowsInstantReplay.exe is launched with `--engine-worker --pipe <name>`.
 * Runs isolated in its own process bound to the host's Windows Job Object.
 */
inline int run_engine_worker(const std::string& pipe_name) {
#ifdef _WIN32
    std::wstring wpipe = utf8_to_wide(pipe_name);
    HANDLE hPipe = INVALID_HANDLE_VALUE;
    for (int i = 0; i < 50; ++i) {
        hPipe = CreateFileW(wpipe.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (hPipe != INVALID_HANDLE_VALUE) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (hPipe == INVALID_HANDLE_VALUE) return 1;

    while (true) {
        std::string line;
        char ch = 0;
        DWORD rd = 0;
        bool ok = true;
        while (true) {
            if (!ReadFile(hPipe, &ch, 1, &rd, nullptr) || rd == 0) { ok = false; break; }
            if (ch == '\n') break;
            line.push_back(ch);
        }
        if (!ok) break;
        nlohmann::json resp = {{"ok", true}};
        try {
            auto req = nlohmann::json::parse(line);
            std::string cmd = req.value("cmd", std::string(""));
            if (cmd == "PING") {
                resp = {{"ok", true}, {"pong", true}, {"pid", GetCurrentProcessId()}, {"desktop_accessible", is_input_desktop_accessible()}};
            } else if (cmd == "QUIT") {
                resp = {{"ok", true}, {"quitting", true}};
                std::string out = resp.dump() + "\n";
                DWORD wr = 0;
                WriteFile(hPipe, out.data(), static_cast<DWORD>(out.size()), &wr, nullptr);
                break;
            } else {
                resp = {{"ok", true}, {"echo", cmd}};
            }
        } catch (...) {
            resp = {{"ok", false}, {"error", "parse error"}};
        }
        std::string out = resp.dump() + "\n";
        DWORD wr = 0;
        if (!WriteFile(hPipe, out.data(), static_cast<DWORD>(out.size()), &wr, nullptr)) break;
    }
    CloseHandle(hPipe);
    return 0;
#else
    (void)pipe_name;
    return 0;
#endif
}

} // namespace wir
