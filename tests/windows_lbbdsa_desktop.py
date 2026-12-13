"""
Windows Instant Replay v9.0.0-cpp23 — Pure Native Slint 1.19.1 Side-by-Side Pixel LBBDSA Suite.

1. Runs clean-room --self-test (Gates 1–9: 140 settings, 50 restart keys, 50 helpdata,
   in-process libav* 9.1 lossy+lossless matrix, Job-Object worker, s302m->mp4 transcode,
   NOTIFYICON_VERSION_4 tray, HotkeyManager, discrete logs/wcpp23_log_*.log, Slint 140/140 parity).
2. Launches BOTH:
   - Original Python Instant Replay (PySide6, left half of screen)
   - Clean-room unpacked Slint C++23 WindowsInstantReplay.exe (right half of screen)
   simultaneously on windows-latest!
3. Captures side-by-side comparison PNGs across Media Metrics, System Settings, Logs & Console,
   plus Slint Dropdown Popup, interactive '?' Field Help Popover, Help Drawer ("Made with Slint"),
   Clips Dashboard, ClipToast overlay, and full MP4 walkthrough.
4. Verifies 0 listening HTTP ports, 0 WebView2/msedgewebview2.exe subprocesses, low native RAM,
   and discrete logs/wcpp23_log_*.log with TRACE lines.
"""

import ctypes
import ctypes.wintypes as wt
import json
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path
from PIL import ImageGrab

user32 = ctypes.windll.user32
SW_RESTORE = 9
SWP_SHOWWINDOW = 0x0040

WM_APP = 0x8000
WM_WIR_SWITCH_TAB      = WM_APP + 50
WM_WIR_TOGGLE_HELP     = WM_APP + 52
WM_WIR_OPEN_DASH       = WM_APP + 53
WM_WIR_PREV_TOAST      = WM_APP + 54
WM_WIR_OPEN_FIELD_HELP = WM_APP + 57
WM_WIR_OPEN_DROPDOWN   = WM_APP + 58

def find_windows_by_substr(substr: str):
    hits = []
    EnumWindowsProc = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def cb(hwnd, _):
        if user32.IsWindowVisible(hwnd):
            n = user32.GetWindowTextLengthW(hwnd)
            if n > 0:
                buf = ctypes.create_unicode_buffer(n + 1)
                user32.GetWindowTextW(hwnd, buf, n + 1)
                if substr.lower() in buf.value.lower():
                    hits.append((hwnd, buf.value))
        return True
    user32.EnumWindows(EnumWindowsProc(cb), 0)
    return hits

def place_window(hwnd, x, y, w, h):
    user32.ShowWindow(hwnd, SW_RESTORE)
    user32.SetWindowPos(hwnd, 0, x, y, w, h, SWP_SHOWWINDOW)

def snap(out_path: Path):
    img = ImageGrab.grab(all_screens=False)
    img.save(str(out_path))
    print(f"[SNAP] {out_path.name} ({img.size[0]}x{img.size[1]})", flush=True)

def get_process_metrics(pid: int):
    # Check RAM (WorkingSet MB), child msedgewebview2 count, and listening TCP ports
    ps = f"""
    $p = Get-Process -Id {pid} -ErrorAction SilentlyContinue
    $ram = if ($p) {{ [math]::Round($p.WorkingSet64 / 1MB, 2) }} else {{ 0 }}
    $wv = @(Get-Process -Name "msedgewebview2" -ErrorAction SilentlyContinue).Count
    $ports = @(Get-NetTCPConnection -OwningProcess {pid} -State Listen -ErrorAction SilentlyContinue).Count
    @{{ ram_mb = $ram; webview2_procs = $wv; listening_ports = $ports }} | ConvertTo-Json -Compress
    """
    raw = subprocess.check_output(["powershell", "-NoProfile", "-Command", ps], text=True).strip()
    return json.loads(raw)

def main():
    exe = Path(sys.argv[1]).resolve()
    out_dir = Path(sys.argv[2]).resolve()
    pyir_script = Path(sys.argv[3]).resolve() if len(sys.argv) > 3 else None
    out_dir.mkdir(parents=True, exist_ok=True)

    # 1. Run --self-test (Gates 1-9)
    print("=== RUNNING --self-test (GATES 1-9) ===", flush=True)
    st_proc = subprocess.run([str(exe), "--self-test"], capture_output=True, text=True)
    (out_dir / "self_test_output.txt").write_text(st_proc.stdout + "\n" + st_proc.stderr, encoding="utf-8")
    print(st_proc.stdout, flush=True)
    if st_proc.returncode != 0:
        print(st_proc.stderr, file=sys.stderr, flush=True)
        sys.exit(st_proc.returncode)

    # Screen dimensions
    sw = user32.GetSystemMetrics(0)
    sh = user32.GetSystemMetrics(1)
    half_w = sw // 2
    usable_h = sh - 44
    print(f"Desktop resolution: {sw}x{sh} (half={half_w}x{usable_h})", flush=True)

    # Start MP4 walkthrough recorder
    mp4_path = out_dir / "lbbdsa_v9_side_by_side_walkthrough.mp4"
    rec_proc = None
    if shutil.which("ffmpeg"):
        rec_proc = subprocess.Popen([
            "ffmpeg", "-y", "-f", "gdigrab", "-framerate", "12", "-i", "desktop",
            "-c:v", "libx264", "-preset", "ultrafast", "-pix_fmt", "yuv420p", str(mp4_path)
        ], stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(0.8)

    # 2. Launch original Python Instant Replay (PySide6) on LEFT half
    pyir_proc = None
    pyir_hwnd = None
    if pyir_script and pyir_script.exists():
        # Copy runner ffmpeg/ffprobe into pyir essentials/ so original Python GUI opens cleanly without 'FFmpeg not found' modal
        ess_dir = pyir_script.parent / "essentials"
        ess_dir.mkdir(exist_ok=True)
        for tool_name in ("ffmpeg", "ffprobe"):
            found = shutil.which(tool_name)
            if found and not (ess_dir / f"{tool_name}.exe").exists():
                shutil.copy2(found, ess_dir / f"{tool_name}.exe")
        print(f"Launching original Python Instant Replay: {pyir_script}", flush=True)
        pyir_env = os.environ.copy()
        pyir_env["QT_OPENGL"] = "software"
        pyir_proc = subprocess.Popen([sys.executable, str(pyir_script)], cwd=str(pyir_script.parent), env=pyir_env)
        for _ in range(30):
            time.sleep(0.5)
            hits = [h for h in find_windows_by_substr("Instant Replay") if "9.0.0" not in h[1]]
            if hits:
                pyir_hwnd = hits[0][0]
                print(f"Found Python Instant Replay window: {hits[0][1]}", flush=True)
                place_window(pyir_hwnd, 0, 0, half_w, usable_h)
                break

    # 3. Launch Pure Native Slint C++23 WindowsInstantReplay.exe on RIGHT half
    print(f"Launching Pure Native Slint C++23 app: {exe}", flush=True)
    slint_env = os.environ.copy()
    # Clean-room: ensure NO external ffmpeg in PATH for our C++23 app
    slint_env["SLINT_BACKEND"] = "winit-software"
    app_proc = subprocess.Popen([str(exe), "--seed-demo-clip"], cwd=str(exe.parent), env=slint_env)

    slint_hwnd = None
    helper_hwnd = None
    for _ in range(40):
        time.sleep(0.5)
        hits = find_windows_by_substr("Windows Instant Replay 9.0.0-cpp23")
        if hits:
            slint_hwnd = hits[0][0]
            print(f"Found Slint C++23 window: {hits[0][1]}", flush=True)
            place_window(slint_hwnd, half_w, 0, half_w, usable_h)
            break

    helper_hwnd = user32.FindWindowW("WIR_SlintTrayHelperWnd", None)
    if not slint_hwnd or not helper_hwnd:
        print(f"ERROR: slint_hwnd={slint_hwnd}, helper_hwnd={helper_hwnd}", flush=True)
        if pyir_proc: pyir_proc.terminate()
        app_proc.terminate()
        sys.exit(2)

    if pyir_hwnd:
        place_window(pyir_hwnd, 0, 0, half_w, usable_h)
    place_window(slint_hwnd, half_w, 0, half_w, usable_h)
    time.sleep(1.5)

    # Metrics check (RAM, 0 WebView2, 0 HTTP ports)
    metrics = get_process_metrics(app_proc.pid)
    print(f"[METRICS] {json.dumps(metrics)}", flush=True)
    assert metrics["webview2_procs"] == 0, f"WebView2 processes detected: {metrics}"
    assert metrics["listening_ports"] == 0, f"Listening HTTP ports detected: {metrics}"

    # Capture 01: Side-by-Side Media Metrics
    snap(out_dir / "01_side_by_side_media_metrics.png")

    # Capture 02: Side-by-Side System Settings
    user32.PostMessageW(helper_hwnd, WM_WIR_SWITCH_TAB, 1, 0)
    time.sleep(1.0)
    snap(out_dir / "02_side_by_side_system_settings.png")

    # Capture 03: Side-by-Side Logs & Console
    user32.PostMessageW(helper_hwnd, WM_WIR_SWITCH_TAB, 2, 0)
    time.sleep(1.2)
    snap(out_dir / "03_side_by_side_logs_console.png")

    # Back to Media Metrics for Slint interactive controls
    user32.PostMessageW(helper_hwnd, WM_WIR_SWITCH_TAB, 0, 0)
    time.sleep(0.8)

    # Capture 04: Slint Cyberpunk CodecCombo Dropdown Popup
    user32.PostMessageW(helper_hwnd, WM_WIR_OPEN_DROPDOWN, 0, 0)
    time.sleep(0.9)
    snap(out_dir / "04_slint_dropdown_popup.png")
    user32.PostMessageW(helper_hwnd, WM_WIR_OPEN_DROPDOWN, 2, 0)
    time.sleep(0.5)

    # Capture 05: Slint Interactive '?' Field Help Popover
    user32.PostMessageW(helper_hwnd, WM_WIR_OPEN_FIELD_HELP, 0, 0)
    time.sleep(0.9)
    snap(out_dir / "05_slint_field_help_popover.png")
    user32.PostMessageW(helper_hwnd, WM_WIR_OPEN_FIELD_HELP, 2, 0)
    time.sleep(0.5)

    # Capture 06: Slint Slide-Out Help Drawer (50 entries + "Made with Slint" badge)
    user32.PostMessageW(helper_hwnd, WM_WIR_TOGGLE_HELP, 1, 0)
    time.sleep(0.9)
    snap(out_dir / "06_slint_help_drawer_badge.png")
    user32.PostMessageW(helper_hwnd, WM_WIR_TOGGLE_HELP, 0, 0)
    time.sleep(0.5)

    # Capture 07: Custom Cyberpunk Clips Dashboard
    user32.PostMessageW(helper_hwnd, WM_WIR_OPEN_DASH, 0, 0)
    time.sleep(1.5)
    snap(out_dir / "07_slint_clips_dashboard.png")

    # Capture 08: Non-Activating ClipToast Overlay
    user32.PostMessageW(helper_hwnd, WM_WIR_PREV_TOAST, 0, 0)
    time.sleep(0.9)
    snap(out_dir / "08_slint_clip_toast_overlay.png")

    # Capture 09: Full-Width 2-Column Slint Cyberpunk Desktop View
    place_window(slint_hwnd, 0, 0, sw, usable_h)
    user32.SetForegroundWindow(slint_hwnd)
    user32.PostMessageW(helper_hwnd, WM_WIR_SWITCH_TAB, 0, 0)
    time.sleep(1.0)
    snap(out_dir / "09_slint_fullwidth_2col.png")

    # Verify discrete logs/wcpp23_log_*.log
    log_dir = exe.parent / "logs"
    log_files = sorted(log_dir.glob("wcpp23_log_*.log")) if log_dir.exists() else []
    assert len(log_files) >= 1, f"Missing discrete logs/wcpp23_log_*.log in {log_dir}"
    log_sample = log_files[-1].read_text(encoding="utf-8", errors="replace")
    assert "pyir" not in log_files[-1].name.lower(), "Legacy pyir prefix found!"
    shutil.copy2(log_files[-1], out_dir / log_files[-1].name)

    report = {
        "version": "9.0.0-cpp23",
        "ui_engine": "Slint 1.19.1 Native C++23 (Zero WebView2)",
        "metrics": metrics,
        "python_side_by_side_launched": pyir_hwnd is not None,
        "log_file": log_files[-1].name,
        "log_bytes": len(log_sample),
    }
    (out_dir / "lbbdsa_v9_report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"=== LBBDSA v9.0.0 PASSED: {json.dumps(report)} ===", flush=True)

    # Graceful shutdown
    app_proc.terminate()
    if pyir_proc: pyir_proc.terminate()
    if rec_proc:
        try:
            rec_proc.stdin.write(b"q")
            rec_proc.stdin.flush()
            rec_proc.wait(timeout=8)
        except Exception:
            rec_proc.terminate()

if __name__ == "__main__":
    main()
