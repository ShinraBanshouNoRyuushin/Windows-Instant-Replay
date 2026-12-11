#!/usr/bin/env python3
"""
Pure Native Windows VM LBBDSA Verification Harness for Windows Instant Replay v5.0.0.
ZERO Playwright, ZERO browser, ZERO HTTP server — drives and verifies the real native
Win32 + GDI+ desktop application directly on Windows Server 2025.
"""

import ctypes
import ctypes.wintypes as wt
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from PIL import Image, ImageChops, ImageGrab

user32 = ctypes.windll.user32
kernel32 = ctypes.windll.kernel32

# Explicit 64-bit Win32 ctypes signatures (prevent 32-bit HWND truncation)
class RECT(ctypes.Structure):
    _fields_ = [("left", wt.LONG), ("top", wt.LONG), ("right", wt.LONG), ("bottom", wt.LONG)]

user32.FindWindowW.argtypes = [wt.LPCWSTR, wt.LPCWSTR]
user32.FindWindowW.restype = wt.HWND
user32.IsWindowVisible.argtypes = [wt.HWND]
user32.IsWindowVisible.restype = wt.BOOL
user32.SetForegroundWindow.argtypes = [wt.HWND]
user32.SetForegroundWindow.restype = wt.BOOL
user32.GetForegroundWindow.argtypes = []
user32.GetForegroundWindow.restype = wt.HWND
user32.GetWindowRect.argtypes = [wt.HWND, ctypes.POINTER(RECT)]
user32.GetWindowRect.restype = wt.BOOL
user32.SendMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
user32.SendMessageW.restype = ctypes.c_ssize_t
user32.PostMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
user32.PostMessageW.restype = wt.BOOL

WM_APP = 0x8000
WM_WIR_SWITCH_TAB       = WM_APP + 301
WM_WIR_OPEN_ARCHIVE_DLG = WM_APP + 302
WM_WIR_OPEN_DASHBOARD   = WM_APP + 303
WM_WIR_PREVIEW_TOAST    = WM_APP + 304
WM_WIR_TRIM_RAM         = WM_APP + 305
WM_WIR_VERIFY_LOGS      = WM_APP + 306
WM_WIR_QUIT_APP         = WM_APP + 307


def check_pe_gui_subsystem(exe_path: Path) -> int:
    data = exe_path.read_bytes()
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    assert data[pe_off:pe_off + 4] == b"PE\x00\x00", "Invalid PE signature"
    opt_off = pe_off + 24
    return struct.unpack_from("<H", data, opt_off + 68)[0]


def wait_for_window(class_name: str, proc: subprocess.Popen, timeout_s: float = 30.0) -> int:
    t0 = time.time()
    while time.time() - t0 < timeout_s:
        if proc.poll() is not None:
            print(f"[LBBDSA] WARNING: App process exited early with code {proc.returncode}", flush=True)
            return 0
        hwnd = user32.FindWindowW(class_name, None)
        if hwnd and user32.IsWindowVisible(hwnd):
            return int(hwnd)
        time.sleep(0.15)
    return 0


def grab_window(hwnd: int, out_path: Path) -> Image.Image:
    user32.SetForegroundWindow(hwnd)
    time.sleep(0.30)
    rc = RECT()
    user32.GetWindowRect(hwnd, ctypes.byref(rc))
    bbox = (max(0, rc.left), max(0, rc.top), max(rc.left + 100, rc.right), max(rc.top + 100, rc.bottom))
    img = ImageGrab.grab(bbox=bbox, all_screens=False)
    img.save(out_path)
    return img


def grab_desktop(out_path: Path) -> Image.Image:
    img = ImageGrab.grab(all_screens=False)
    img.save(out_path)
    return img


def count_listening_sockets_for_pid(pid: int) -> int:
    res = subprocess.run(["netstat", "-ano", "-p", "TCP"], capture_output=True, text=True, timeout=10)
    hits = 0
    for line in res.stdout.splitlines():
        parts = line.split()
        if len(parts) >= 5 and parts[3].upper() == "LISTENING":
            try:
                if int(parts[4]) == pid:
                    hits += 1
            except ValueError:
                pass
    return hits


def count_running_exes(name: str) -> int:
    res = subprocess.run(["tasklist", "/FI", f"IMAGENAME eq {name}", "/NH"], capture_output=True, text=True, timeout=10)
    return sum(1 for ln in res.stdout.splitlines() if name.lower() in ln.lower())


def main() -> int:
    if len(sys.argv) < 3:
        print("Usage: windows_lbbdsa_desktop.py <exe_path> <out_dir>", flush=True)
        return 2

    exe_path = Path(sys.argv[1]).resolve()
    out_dir = Path(sys.argv[2]).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    report = {
        "version": "5.0.0-cpp23",
        "architecture": "Pure Native Win32 + GDI+ Desktop (0 HTTP / 0 Browser)",
        "gates": {},
        "screenshots": [],
        "video": None,
        "gif": None,
    }

    # Gate A: PE Subsystem == IMAGE_SUBSYSTEM_WINDOWS_GUI (2)
    subsys = check_pe_gui_subsystem(exe_path)
    print(f"[LBBDSA] PE Subsystem = {subsys} (expected 2 = IMAGE_SUBSYSTEM_WINDOWS_GUI)", flush=True)
    assert subsys == 2, f"Expected GUI subsystem 2, got {subsys}"
    report["gates"]["pe_gui_subsystem"] = "PASS (IMAGE_SUBSYSTEM_WINDOWS_GUI)"

    # Gate B: Built-in C++23 Win32 programmatic self-test
    print("[LBBDSA] Running --self-test...", flush=True)
    st_proc = subprocess.run([str(exe_path), "--self-test"], capture_output=True, text=True, timeout=120)
    print(st_proc.stdout, flush=True)
    if st_proc.stderr:
        print(st_proc.stderr, file=sys.stderr, flush=True)
    assert st_proc.returncode == 0, f"--self-test failed with code {st_proc.returncode}"
    report["gates"]["cpp23_self_test"] = "PASS"

    # Gate C: Live Native Desktop Launch + MP4 Video Recording + Pixel Captures
    tmp_home = Path(tempfile.mkdtemp(prefix="wir_desktop_lbbdsa_"))
    env = os.environ.copy()
    env["PYIR_HOME"] = str(tmp_home)

    video_path = out_dir / "lbbdsa_desktop_walkthrough.mp4"
    ffmpeg_bin = shutil.which("ffmpeg")
    rec_proc = None
    if ffmpeg_bin:
        rec_proc = subprocess.Popen(
            [
                ffmpeg_bin, "-y", "-hide_banner", "-loglevel", "error",
                "-f", "gdigrab", "-framerate", "15", "-i", "desktop",
                "-c:v", "libx264", "-preset", "ultrafast", "-pix_fmt", "yuv420p",
                str(video_path),
            ],
            stdin=subprocess.PIPE,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        time.sleep(0.5)

    app_proc = subprocess.Popen([str(exe_path), "--seed-demo-clip"], env=env)
    frames_for_gif = []
    try:
        hwnd = wait_for_window("WIR_NativeDesktopMainWnd", app_proc, timeout_s=30.0)
        if hwnd == 0:
            log_file = tmp_home / "pyir.log"
            if log_file.exists():
                print("[LBBDSA] pyir.log contents:\n" + log_file.read_text(errors="replace"), flush=True)
            else:
                print(f"[LBBDSA] No pyir.log in {tmp_home}; poll={app_proc.poll()}", flush=True)
            assert hwnd != 0, "Main native desktop window WIR_NativeDesktopMainWnd did not appear"
        print(f"[LBBDSA] Native Desktop Main Window HWND = 0x{hwnd:X}", flush=True)

        # Verify ZERO listening TCP sockets (proves zero webserve tool!)
        listening = count_listening_sockets_for_pid(app_proc.pid)
        print(f"[LBBDSA] Listening TCP sockets for PID {app_proc.pid} = {listening}", flush=True)
        assert listening == 0, f"Expected 0 listening TCP sockets, found {listening}"
        report["gates"]["zero_http_webserve"] = "PASS (0 listening TCP sockets)"

        time.sleep(0.8)
        user32.SendMessageW(hwnd, WM_WIR_TRIM_RAM, 0, 0)
        time.sleep(0.4)

        # 1. Media Metrics Tab (Tab 0)
        user32.SendMessageW(hwnd, WM_WIR_SWITCH_TAB, 0, 0)
        time.sleep(0.6)
        p1 = out_dir / "live_media_metrics.png"
        frames_for_gif.append(grab_window(hwnd, p1))
        report["screenshots"].append(p1.name)

        # 2. System Settings Tab (Tab 1)
        user32.SendMessageW(hwnd, WM_WIR_SWITCH_TAB, 1, 0)
        time.sleep(0.6)
        p2 = out_dir / "live_system_settings.png"
        frames_for_gif.append(grab_window(hwnd, p2))
        report["screenshots"].append(p2.name)

        # 3. Logs Tab + CRC32 Verify + Glowing [A] Archive Export Dialog (Tab 2)
        user32.SendMessageW(hwnd, WM_WIR_SWITCH_TAB, 2, 0)
        time.sleep(0.5)
        user32.SendMessageW(hwnd, WM_WIR_VERIFY_LOGS, 0, 0)
        time.sleep(0.4)
        user32.SendMessageW(hwnd, WM_WIR_OPEN_ARCHIVE_DLG, 1, 0)
        time.sleep(0.6)
        p3 = out_dir / "live_logs_and_popups.png"
        frames_for_gif.append(grab_window(hwnd, p3))
        report["screenshots"].append(p3.name)
        user32.SendMessageW(hwnd, WM_WIR_OPEN_ARCHIVE_DLG, 0, 0)
        time.sleep(0.3)

        # 4. Help Reference Tab (Tab 3 — 50/50 entries)
        user32.SendMessageW(hwnd, WM_WIR_SWITCH_TAB, 3, 0)
        time.sleep(0.6)
        p4 = out_dir / "live_help_drawer.png"
        frames_for_gif.append(grab_window(hwnd, p4))
        report["screenshots"].append(p4.name)

        # 5. Focus-Safe GDI+ Cyberpunk ClipToast (Desktop Capture + Zero Focus Steal Check)
        fg_before = user32.GetForegroundWindow()
        user32.SendMessageW(hwnd, WM_WIR_PREVIEW_TOAST, 0, 0)
        time.sleep(0.6)
        fg_after = user32.GetForegroundWindow()
        assert fg_before == fg_after, "ClipToast stole foreground focus!"
        report["gates"]["cliptoast_focus_safe"] = "PASS (foreground HWND preserved)"
        p5 = out_dir / "live_clip_toast.png"
        grab_desktop(p5)
        report["screenshots"].append(p5.name)

        # 6. Native Desktop Dashboard & Universal FFmpeg Video Player (Frame Progression Proof)
        user32.SendMessageW(hwnd, WM_WIR_OPEN_DASHBOARD, 0, 0)
        dash_hwnd = wait_for_window("WIR_NativeDashboardWnd", app_proc, timeout_s=10.0)
        assert dash_hwnd != 0, "Native Dashboard window did not open"
        time.sleep(0.8)
        p6a = out_dir / "live_dashboard_frame_a.png"
        img_a = grab_window(dash_hwnd, p6a)
        time.sleep(1.0)
        p6 = out_dir / "live_dashboard_player.png"
        img_b = grab_window(dash_hwnd, p6)
        diff = ImageChops.difference(img_a, img_b)
        bbox_diff = diff.getbbox()
        print(f"[LBBDSA] Dashboard video playback frame diff bbox = {bbox_diff}", flush=True)
        assert bbox_diff is not None, "Dashboard video frames did not advance (Frame-1 freeze)!"
        report["gates"]["dashboard_live_playback"] = f"PASS (active frame delta {bbox_diff})"
        p6a.unlink(missing_ok=True)
        frames_for_gif.append(img_b)
        report["screenshots"].append(p6.name)

        # Build animated GIF walkthrough from live native desktop captures
        gif_path = out_dir / "demo_hud_navigation.gif"
        resized = [im.resize((960, 615), Image.Resampling.LANCZOS).convert("P", palette=Image.Palette.ADAPTIVE) for im in frames_for_gif]
        resized[0].save(gif_path, save_all=True, append_images=resized[1:], duration=1400, loop=0, optimize=True)
        report["gif"] = gif_path.name

        # Clean quit
        user32.PostMessageW(hwnd, WM_WIR_QUIT_APP, 0, 0)
        try:
            app_proc.wait(timeout=8)
        except subprocess.TimeoutExpired:
            subprocess.run(["taskkill", "/F", "/T", "/PID", str(app_proc.pid)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    finally:
        if app_proc.poll() is None:
            subprocess.run(["taskkill", "/F", "/T", "/PID", str(app_proc.pid)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if rec_proc is not None:
            try:
                rec_proc.communicate(input=b"q", timeout=6)
            except Exception:
                rec_proc.kill()
            if video_path.exists() and video_path.stat().st_size > 1024:
                report["video"] = video_path.name
        shutil.rmtree(tmp_home, ignore_errors=True)

    time.sleep(0.5)
    lingering = count_running_exes("WindowsInstantReplay.exe")
    print(f"[LBBDSA] Lingering WindowsInstantReplay.exe processes = {lingering}", flush=True)
    assert lingering == 0, f"Found {lingering} lingering process(es)!"
    report["gates"]["zero_orphan_teardown"] = "PASS (0 lingering processes)"

    rep_path = out_dir / "lbbdsa_report.json"
    rep_path.write_text(json.dumps(report, indent=2), encoding="utf-8")
    print("[LBBDSA] ALL PURE NATIVE DESKTOP GATES PASSED!", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
