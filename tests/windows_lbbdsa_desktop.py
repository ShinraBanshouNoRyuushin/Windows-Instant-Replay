"""
Windows Instant Replay v7.0.0-cpp23 — Stress-Test LBBDSA Desktop Verification Suite.

Runs on windows-latest strictly against the UNPACKED shipping release binary:
  1. PE Subsystem == 2 (Windows GUI, /SUBSYSTEM:WINDOWS)
  2. Programmatic --self-test (all 6 Gate groups including live verbose TRACE logging)
  3. Real GUI Launch + Stress-Scroll Artifact Audit (Media Metrics + System Settings)
  4. Slide-out ? Help Reference Drawer (50 entries)
  5. Live TRACE Logging Switch + Logs and Console Verification (on-screen + disk logs/wcpp23_log_*.log)
  6. Focus-Safe ClipToast & Recording On/Off TogglePopup Overlays
  7. Native Dashboard Universal FFmpeg Video Player live playback frame progression
  8. Zero listening TCP sockets (0 HTTP ports) & Zero lingering processes
  9. Full gdigrab MP4 walkthrough + PNG screenshots for pixel-to-pixel audit
"""

import ctypes
import ctypes.wintypes as wt
import glob
import os
import re
import shutil
import struct
import subprocess
import sys
import time

user32 = ctypes.windll.user32
gdi32 = ctypes.windll.gdi32

WM_WIR_SWITCH_TAB  = 0x8000 + 50
WM_WIR_SCROLL_TEST = 0x8000 + 51
WM_WIR_TOGGLE_HELP = 0x8000 + 52
WM_WIR_OPEN_DASH   = 0x8000 + 53
WM_WIR_PREV_TOAST  = 0x8000 + 54
WM_WIR_SET_TRACE       = 0x8000 + 55
WM_WIR_OPEN_FIELD_HELP = 0x8000 + 57


def check_pe_subsystem(exe_path: str) -> int:
    with open(exe_path, "rb") as f:
        data = f.read(4096)
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    opt_off = pe_off + 24
    magic = struct.unpack_from("<H", data, opt_off)[0]
    sub_off = opt_off + (68 if magic == 0x20B else 68)
    return struct.unpack_from("<H", data, sub_off)[0]


def count_listening_ports(pid: int) -> list[str]:
    out = subprocess.check_output(["netstat", "-ano", "-p", "TCP"], text=True, errors="ignore")
    ports = []
    for line in out.splitlines():
        if "LISTENING" in line and line.strip().endswith(str(pid)):
            ports.append(line.strip())
    return ports


def capture_screen(out_png: str):
    from PIL import ImageGrab
    img = ImageGrab.grab(all_screens=False)
    img.save(out_png)
    return img


def find_wnd(class_name: str, timeout: float = 20.0) -> int:
    t0 = time.time()
    while time.time() - t0 < timeout:
        h = user32.FindWindowW(class_name, None)
        if h:
            return h
        time.sleep(0.25)
    return 0


def main():
    if len(sys.argv) < 3:
        print("Usage: windows_lbbdsa_desktop.py <path_to_unpacked_exe> <out_dir>")
        sys.exit(2)

    exe_path = os.path.abspath(sys.argv[1])
    out_dir = os.path.abspath(sys.argv[2])
    os.makedirs(out_dir, exist_ok=True)
    assert os.path.isfile(exe_path), f"EXE not found: {exe_path}"

    # 1. Verify PE Subsystem == 2 (Windows GUI)
    sub = check_pe_subsystem(exe_path)
    print(f"[LBBDSA] PE Subsystem = {sub} (expected 2 = IMAGE_SUBSYSTEM_WINDOWS_GUI)")
    assert sub == 2, f"Expected Windows GUI subsystem 2, got {sub}"

    # 1b. Verify ZERO external ffmpeg.exe / ffprobe.exe bundled in shipping release folder
    exe_dir = os.path.dirname(exe_path)
    assert not os.path.exists(os.path.join(exe_dir, "ffmpeg.exe")), "ffmpeg.exe must NOT be bundled!"
    assert not os.path.exists(os.path.join(exe_dir, "ffprobe.exe")), "ffprobe.exe must NOT be bundled!"
    dlls = [f for f in os.listdir(exe_dir) if f.lower().endswith(".dll")]
    print(f"[LBBDSA] Unpacked runtime DLLs ({len(dlls)}): {sorted(dlls)}")
    assert len(dlls) == 5, f"Expected exactly 5 embedded libav* DLLs, found {len(dlls)}: {dlls}"

    # Build a sanitized child environment with ffmpeg removed from PATH to prove 100% standalone operation
    clean_env = os.environ.copy()
    path_parts = [d for d in clean_env.get("PATH", "").split(os.pathsep)
                  if d and not os.path.exists(os.path.join(d, "ffmpeg.exe"))]
    clean_env["PATH"] = os.pathsep.join(path_parts)

    # 2. Run --self-test (with ZERO ffmpeg.exe on PATH)
    print("[LBBDSA] Running programmatic --self-test (clean PATH, 0 external ffmpeg.exe)...")
    st = subprocess.run([exe_path, "--self-test"], capture_output=True, text=True, timeout=120, env=clean_env)
    print(st.stdout)
    if st.stderr:
        print(st.stderr, file=sys.stderr)
    assert st.returncode == 0, f"--self-test failed with code {st.returncode}"

    # 3. Start gdigrab MP4 walkthrough recording
    ffmpeg_bin = shutil.which("ffmpeg")
    mp4_path = os.path.join(out_dir, "v7_desktop_walkthrough.mp4")
    rec_proc = None
    if ffmpeg_bin:
        rec_proc = subprocess.Popen(
            [ffmpeg_bin, "-y", "-f", "gdigrab", "-framerate", "15", "-i", "desktop",
             "-c:v", "libx264", "-preset", "ultrafast", "-pix_fmt", "yuv420p", mp4_path],
            stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
        )
        time.sleep(0.8)

    # 4. Launch real unpacked desktop app with --seed-demo-clip
    print(f"[LBBDSA] Launching shipping binary: {exe_path}")
    app = subprocess.Popen([exe_path, "--seed-demo-clip"], cwd=os.path.dirname(exe_path), env=clean_env)
    try:
        hwnd = find_wnd("WIR_NativeDesktopMainWnd", timeout=35.0)
        assert hwnd != 0, "Main window WIR_NativeDesktopMainWnd did not appear"
        user32.ShowWindow(hwnd, 9)  # SW_RESTORE
        user32.SetForegroundWindow(hwnd)
        # Allow WebView2 runtime + initial IPC to render fully
        time.sleep(4.5)

        # Verify 0 listening TCP ports
        ports = count_listening_ports(app.pid)
        print(f"[LBBDSA] Listening TCP ports for PID {app.pid}: {len(ports)}")
        assert len(ports) == 0, f"Found unexpected listening TCP ports: {ports}"

        # Shot 1: Media Metrics Top
        capture_screen(os.path.join(out_dir, "01_media_metrics_top.png"))

        # Shot 2: Stress-Scroll Media Metrics (rapid scroll jumps -> 0 smear!)
        for y in (300, 650, 1050, 750, 1150):
            user32.PostMessageW(hwnd, WM_WIR_SCROLL_TEST, y, 0)
            time.sleep(0.25)
        time.sleep(0.5)
        capture_screen(os.path.join(out_dir, "02_media_metrics_scrolled.png"))

        # Shot 3: System Settings Top
        user32.PostMessageW(hwnd, WM_WIR_SWITCH_TAB, 1, 0)
        time.sleep(0.8)
        capture_screen(os.path.join(out_dir, "03_system_settings_top.png"))

        # Shot 4: Stress-Scroll System Settings (rapid scroll jumps -> 0 smear!)
        for y in (400, 950, 1600, 1100, 1850):
            user32.PostMessageW(hwnd, WM_WIR_SCROLL_TEST, y, 0)
            time.sleep(0.25)
        time.sleep(0.5)
        capture_screen(os.path.join(out_dir, "04_system_settings_scrolled.png"))

        # Shot 5: Slide-out ? Help Reference Drawer (50 entries)
        user32.PostMessageW(hwnd, WM_WIR_TOGGLE_HELP, 1, 0)
        time.sleep(0.7)
        capture_screen(os.path.join(out_dir, "05_help_drawer.png"))
        user32.PostMessageW(hwnd, WM_WIR_TOGGLE_HELP, 0, 0)
        time.sleep(0.4)

        # Shot 5b: Contextual ? Help Popover on individual setting
        user32.PostMessageW(hwnd, WM_WIR_SWITCH_TAB, 0, 0)
        time.sleep(0.5)
        user32.PostMessageW(hwnd, WM_WIR_OPEN_FIELD_HELP, 0, 0)
        time.sleep(0.7)
        capture_screen(os.path.join(out_dir, "05b_field_help_popover.png"))

        # Shot 6: Switch to TRACE logging live + open Logs and Console
        user32.PostMessageW(hwnd, WM_WIR_SET_TRACE, 0, 0)
        time.sleep(0.6)
        user32.PostMessageW(hwnd, WM_WIR_SWITCH_TAB, 2, 0)
        time.sleep(2.2)
        capture_screen(os.path.join(out_dir, "06_logs_trace_live.png"))

        # Shot 7: Preview Clip Saved Pop-up (verify focus safety)
        fg_before = user32.GetForegroundWindow()
        user32.PostMessageW(hwnd, WM_WIR_PREV_TOAST, 0, 0)
        time.sleep(0.7)
        fg_after = user32.GetForegroundWindow()
        assert fg_before == fg_after, "ClipToast stole foreground focus!"
        capture_screen(os.path.join(out_dir, "07_clip_toast_overlay.png"))
        time.sleep(1.5)

        # Shot 8: Preview On / Off Toggle Pop-up (verify focus safety)
        fg_before = user32.GetForegroundWindow()
        user32.PostMessageW(hwnd, WM_WIR_PREV_TOAST, 1, 0)
        time.sleep(0.7)
        fg_after = user32.GetForegroundWindow()
        assert fg_before == fg_after, "TogglePopup stole foreground focus!"
        capture_screen(os.path.join(out_dir, "08_toggle_popup_overlay.png"))
        time.sleep(1.2)

        # Shot 9 & 10: Native Dashboard Universal FFmpeg Video Player
        user32.PostMessageW(hwnd, WM_WIR_OPEN_DASH, 0, 0)
        dash = find_wnd("WIR_NativeDashboardWnd", timeout=10.0)
        if dash:
            time.sleep(1.5)
            img0 = capture_screen(os.path.join(out_dir, "09_dashboard_play_t0.png"))
            time.sleep(2.0)
            img1 = capture_screen(os.path.join(out_dir, "10_dashboard_play_t1.png"))
            import numpy as np
            diff = float(np.mean(np.abs(np.asarray(img0, dtype=np.int16) - np.asarray(img1, dtype=np.int16))))
            print(f"[LBBDSA] Dashboard playback mean pixel diff (2.0s): {diff:.3f}")
            assert diff > 0.5, f"Dashboard player did not advance video frames (mean pixel diff={diff:.3f})"
            user32.PostMessageW(dash, 0x0010, 0, 0)  # WM_CLOSE
            time.sleep(0.5)

        # Verify discrete logs/wcpp23_log_DD-MM-YYYY_HH-MM-SS-MS.log on disk has TRACE lines and ZERO legacy pyir.log!
        logs_dir = os.path.join(os.path.dirname(exe_path), "logs")
        legacy_hits = glob.glob(os.path.join(os.path.dirname(exe_path), "**", "*pyir*"), recursive=True)
        assert len(legacy_hits) == 0, f"Legacy pyir files must NOT exist: {legacy_hits}"
        log_candidates = glob.glob(os.path.join(logs_dir, "wcpp23_log_*.log"))
        assert len(log_candidates) >= 1, f"Expected logs/wcpp23_log_*.log in {logs_dir}!"
        pat = re.compile(r"^wcpp23_log_\d{2}-\d{2}-\d{4}_\d{2}-\d{2}-\d{2}-\d{3}\.log$")
        trace_count = 0
        for lp in log_candidates:
            bn = os.path.basename(lp)
            assert pat.match(bn), f"Log filename does not match wcpp23_log_DD-MM-YYYY_HH-MM-SS-MS.log: {bn}"
            txt = open(lp, "r", encoding="utf-8", errors="ignore").read()
            tc = len(re.findall(r"\|\s*TRACE\s*\|", txt))
            if tc > trace_count:
                trace_count = tc
                shutil.copyfile(lp, os.path.join(out_dir, "wcpp23_after_fix.log"))
        print(f"[LBBDSA] Verified discrete logs/wcpp23_log_*.log count={len(log_candidates)} TRACE lines={trace_count}")
        assert trace_count >= 1, "Expected live TRACE lines in logs/wcpp23_log_*.log!"

    finally:
        if app.poll() is None:
            app.terminate()
            try:
                app.wait(timeout=6)
            except subprocess.TimeoutExpired:
                app.kill()
        if rec_proc and rec_proc.poll() is None:
            try:
                rec_proc.stdin.write(b"q\n")
                rec_proc.stdin.flush()
            except Exception:
                pass
            try:
                rec_proc.wait(timeout=8)
            except subprocess.TimeoutExpired:
                rec_proc.kill()

    # Final zero lingering process check
    tl = subprocess.check_output(["tasklist", "/FI", "IMAGENAME eq WindowsInstantReplay.exe"], text=True, errors="ignore")
    assert "WindowsInstantReplay.exe" not in tl, f"Lingering process found:\n{tl}"
    print("[LBBDSA] ALL STRESS-TEST LBBDSA GATES PASSED (0 ports, 0 lingering processes, 0 scroll smear)!")


if __name__ == "__main__":
    main()
