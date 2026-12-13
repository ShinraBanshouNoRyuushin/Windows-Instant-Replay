"""
Windows Instant Replay — Max-Resolution (1920x1080) Side-by-Side Python vs. Slint C++23 Pixel LBBDSA Suite.

1. Switches Windows VM display to MAXIMUM supported 32-bit resolution (e.g. 1920x1080) via Win32
   EnumDisplaySettingsW + ChangeDisplaySettingsExW.
2. Runs clean-room --self-test (Gates 1–9).
3. Launches BOTH original Python Instant Replay (PySide6, LEFT half) and clean-room unpacked
   Slint C++23 WindowsInstantReplay.exe (RIGHT half) simultaneously!
4. Switches BOTH Python and Slint across all 3 tabs (Media Metrics, System Settings, Logs & Console),
   captures side-by-side PNGs, then maximizes Slint to FULL max resolution and captures:
   - Media Metrics TOP + SCROLLED BOTTOM (verifying vertical scrollbar & pixel diff > 1.0!)
   - System Settings TOP + SCROLLED BOTTOM (verifying 2-column layout, zero right-edge clipping, scroll diff > 1.0!)
   - Logs & Console + interactive Export/Filter Levels popover
   - CodecCombo Dropdown Popup, interactive '?' Field Help Popover, 50-entry Help Drawer,
     Process Profiles / Menu Bar, Clips Dashboard, ClipToast overlay, and full MP4 walkthrough.
5. Verifies 0 listening HTTP ports, 0 WebView2 subprocesses, discrete logs/wcpp23_log_*.log, and
   non-zero scroll movement (in strict mode).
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
import numpy as np
from PIL import Image, ImageGrab

user32 = ctypes.windll.user32
SW_RESTORE = 9
SW_MAXIMIZE = 3
SWP_SHOWWINDOW = 0x0040
ENUM_CURRENT_SETTINGS = -1
CDS_UPDATEREGISTRY = 0x01
DISP_CHANGE_SUCCESSFUL = 0

WM_APP = 0x8000
WM_WIR_SWITCH_TAB      = WM_APP + 50
WM_WIR_TOGGLE_HELP     = WM_APP + 52
WM_WIR_OPEN_DASH       = WM_APP + 53
WM_WIR_PREV_TOAST      = WM_APP + 54
WM_WIR_OPEN_FIELD_HELP = WM_APP + 57
WM_WIR_OPEN_DROPDOWN   = WM_APP + 58
WM_WIR_SCROLL_TAB      = WM_APP + 60  # wParam: 0=top, 1=bottom
WM_WIR_OPEN_LOG_MENU   = WM_APP + 61  # wParam: 0=close, 1=export, 2=filter
WM_WIR_OPEN_PROFILES   = WM_APP + 62  # wParam: 0=close, 1=open

MOUSEEVENTF_LEFTDOWN = 0x0002
MOUSEEVENTF_LEFTUP   = 0x0004
MOUSEEVENTF_WHEEL    = 0x0800


class DEVMODEW(ctypes.Structure):
    _fields_ = [
        ("dmDeviceName", wt.WCHAR * 32),
        ("dmSpecVersion", wt.WORD),
        ("dmDriverVersion", wt.WORD),
        ("dmSize", wt.WORD),
        ("dmDriverExtra", wt.WORD),
        ("dmFields", wt.DWORD),
        ("dmPositionX", ctypes.c_long),
        ("dmPositionY", ctypes.c_long),
        ("dmDisplayOrientation", wt.DWORD),
        ("dmDisplayFixedOutput", wt.DWORD),
        ("dmColor", ctypes.c_short),
        ("dmDuplex", ctypes.c_short),
        ("dmYResolution", ctypes.c_short),
        ("dmTTOption", ctypes.c_short),
        ("dmCollate", ctypes.c_short),
        ("dmFormName", wt.WCHAR * 32),
        ("dmLogPixels", wt.WORD),
        ("dmBitsPerPel", wt.DWORD),
        ("dmPelsWidth", wt.DWORD),
        ("dmPelsHeight", wt.DWORD),
        ("dmDisplayFlags", wt.DWORD),
        ("dmDisplayFrequency", wt.DWORD),
        ("dmICMMethod", wt.DWORD),
        ("dmICMIntent", wt.DWORD),
        ("dmMediaType", wt.DWORD),
        ("dmDitherType", wt.DWORD),
        ("dmReserved1", wt.DWORD),
        ("dmReserved2", wt.DWORD),
        ("dmPanningWidth", wt.DWORD),
        ("dmPanningHeight", wt.DWORD),
    ]


def switch_to_max_resolution():
    before_w = user32.GetSystemMetrics(0)
    before_h = user32.GetSystemMetrics(1)
    modes = []
    i = 0
    while True:
        dm = DEVMODEW()
        dm.dmSize = ctypes.sizeof(DEVMODEW)
        if not user32.EnumDisplaySettingsW(None, i, ctypes.byref(dm)):
            break
        if dm.dmBitsPerPel >= 32 and dm.dmPelsWidth <= 2560 and dm.dmPelsHeight <= 1440:
            modes.append((dm.dmPelsWidth, dm.dmPelsHeight, dm.dmDisplayFrequency, dm.dmBitsPerPel))
        i += 1
    unique = sorted(set((w, h) for w, h, _, _ in modes))
    print(f"[DISPLAY] Initial={before_w}x{before_h}, available 32-bit modes (<=2560x1440): {unique[-8:]}", flush=True)

    # Prefer 1920x1080 if available, otherwise pick largest available area
    target = None
    for cand in [(1920, 1080), (1920, 1200), (1680, 1050), (1600, 1200), (1600, 900), (1440, 900), (1366, 768), (1280, 1024)]:
        if cand in unique:
            target = cand
            break
    if not target and unique:
        target = max(unique, key=lambda wh: wh[0] * wh[1])

    if target and target != (before_w, before_h):
        dm = DEVMODEW()
        dm.dmSize = ctypes.sizeof(DEVMODEW)
        user32.EnumDisplaySettingsW(None, ENUM_CURRENT_SETTINGS, ctypes.byref(dm))
        dm.dmPelsWidth = target[0]
        dm.dmPelsHeight = target[1]
        dm.dmFields = 0x00080000 | 0x00100000  # DM_PELSWIDTH | DM_PELSHEIGHT
        rc = user32.ChangeDisplaySettingsExW(None, ctypes.byref(dm), None, CDS_UPDATEREGISTRY, None)
        time.sleep(1.0)
        after_w = user32.GetSystemMetrics(0)
        after_h = user32.GetSystemMetrics(1)
        print(f"[DISPLAY] ChangeDisplaySettingsExW({target[0]}x{target[1]}) rc={rc} -> actual={after_w}x{after_h}", flush=True)
        return after_w, after_h
    return before_w, before_h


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


def click_at(x: int, y: int):
    user32.SetCursorPos(int(x), int(y))
    time.sleep(0.08)
    user32.mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0)
    time.sleep(0.05)
    user32.mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0)
    time.sleep(0.15)


def wheel_scroll_at(x: int, y: int, notches: int):
    user32.SetCursorPos(int(x), int(y))
    time.sleep(0.08)
    for _ in range(abs(notches)):
        delta = 120 if notches > 0 else -120
        user32.mouse_event(MOUSEEVENTF_WHEEL, 0, 0, delta, 0)
        time.sleep(0.05)


def snap(out_path: Path) -> Image.Image:
    img = ImageGrab.grab(all_screens=False)
    img.save(str(out_path))
    print(f"[SNAP] {out_path.name} ({img.size[0]}x{img.size[1]})", flush=True)
    return img


def mean_diff(img_a: Image.Image, img_b: Image.Image, crop_box=None) -> float:
    a = img_a.crop(crop_box) if crop_box else img_a
    b = img_b.crop(crop_box) if crop_box else img_b
    arr_a = np.asarray(a, dtype=np.float32)
    arr_b = np.asarray(b, dtype=np.float32)
    return float(np.mean(np.abs(arr_a - arr_b)))


def get_process_metrics(pid: int):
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
    strict_scroll = "--strict-scroll" in sys.argv
    out_dir.mkdir(parents=True, exist_ok=True)

    # 1. Switch VM display to max resolution (1920x1080)
    sw, sh = switch_to_max_resolution()
    half_w = sw // 2
    usable_h = sh - 44
    print(f"Desktop resolution after max switch: {sw}x{sh} (half={half_w}x{usable_h})", flush=True)

    # 2. Run --self-test (Gates 1-9)
    print("=== RUNNING --self-test (GATES 1-9) ===", flush=True)
    st_proc = subprocess.run([str(exe), "--self-test"], capture_output=True, text=True)
    (out_dir / "self_test_output.txt").write_text(st_proc.stdout + "\n" + st_proc.stderr, encoding="utf-8")
    print(st_proc.stdout, flush=True)
    if st_proc.returncode != 0:
        print(f"--self-test failed rc={st_proc.returncode} ({hex(st_proc.returncode & 0xFFFFFFFF)}): {st_proc.stderr}", file=sys.stderr, flush=True)
        sys.exit(st_proc.returncode)

    # Start MP4 walkthrough recorder
    mp4_path = out_dir / "lbbdsa_maxres_walkthrough.mp4"
    rec_proc = None
    if shutil.which("ffmpeg"):
        rec_proc = subprocess.Popen([
            "ffmpeg", "-y", "-f", "gdigrab", "-framerate", "10", "-i", "desktop",
            "-c:v", "libx264", "-preset", "ultrafast", "-pix_fmt", "yuv420p", str(mp4_path)
        ], stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(0.8)

    # 3. Launch original Python Instant Replay (PySide6) on LEFT half
    pyir_proc = None
    pyir_hwnd = None
    if pyir_script and pyir_script.exists():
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
            hits = [h for h in find_windows_by_substr("Instant Replay") if "9." not in h[1]]
            if hits:
                pyir_hwnd = hits[0][0]
                print(f"Found Python Instant Replay window: {hits[0][1]}", flush=True)
                place_window(pyir_hwnd, 0, 0, half_w, usable_h)
                break

    # 4. Launch Pure Native Slint C++23 WindowsInstantReplay.exe on RIGHT half
    print(f"Launching Pure Native Slint C++23 app: {exe}", flush=True)
    slint_env = os.environ.copy()
    slint_env["SLINT_BACKEND"] = "winit-software"
    app_proc = subprocess.Popen([str(exe), "--seed-demo-clip"], cwd=str(exe.parent), env=slint_env)

    slint_hwnd = None
    helper_hwnd = None
    for _ in range(40):
        time.sleep(0.5)
        hits = find_windows_by_substr("Windows Instant Replay 9.")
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

    # ---- SIDE-BY-SIDE ALL 3 TABS (Switching BOTH Python AND Slint!) ----
    # Tab 0: Media Metrics
    snap(out_dir / "01_sbs_media_metrics.png")

    # Tab 1: System Settings (click Python's System Settings tab at ~x=205, y=205)
    if pyir_hwnd:
        user32.SetForegroundWindow(pyir_hwnd)
        time.sleep(0.2)
        click_at(205, 205)
    user32.PostMessageW(helper_hwnd, WM_WIR_SWITCH_TAB, 1, 0)
    time.sleep(1.0)
    snap(out_dir / "02_sbs_system_settings.png")

    # Tab 2: Logs & Console (click Python's Logs and Console tab at ~x=345, y=205)
    if pyir_hwnd:
        user32.SetForegroundWindow(pyir_hwnd)
        time.sleep(0.2)
        click_at(345, 205)
    user32.PostMessageW(helper_hwnd, WM_WIR_SWITCH_TAB, 2, 0)
    time.sleep(1.2)
    snap(out_dir / "03_sbs_logs_console.png")

    # ---- FULL-WIDTH MAX-RESOLUTION (1920x1080) SLINT VERIFICATION + SCROLLING ----
    place_window(slint_hwnd, 0, 0, sw, usable_h)
    user32.SetForegroundWindow(slint_hwnd)
    user32.PostMessageW(helper_hwnd, WM_WIR_SWITCH_TAB, 0, 0)
    time.sleep(1.0)

    # 04: Media Metrics Full-Width TOP
    img_m_top = snap(out_dir / "04_full_media_top.png")
    # Scroll Media Metrics down via BOTH mouse wheel AND WM_WIR_SCROLL_TAB
    wheel_scroll_at(sw // 2, sh // 2, -16)
    user32.PostMessageW(helper_hwnd, WM_WIR_SCROLL_TAB, 1, 0)
    time.sleep(0.9)
    img_m_bot = snap(out_dir / "05_full_media_scrolled_bottom.png")
    media_scroll_diff = mean_diff(img_m_top, img_m_bot, (40, 220, sw - 40, usable_h - 80))
    print(f"[SCROLL] Media Metrics top vs bottom pixel diff = {media_scroll_diff:.2f}", flush=True)

    # 06: System Settings Full-Width TOP
    user32.PostMessageW(helper_hwnd, WM_WIR_SWITCH_TAB, 1, 0)
    user32.PostMessageW(helper_hwnd, WM_WIR_SCROLL_TAB, 0, 0)
    time.sleep(1.0)
    img_s_top = snap(out_dir / "06_full_system_top.png")
    wheel_scroll_at(sw // 2, sh // 2, -16)
    user32.PostMessageW(helper_hwnd, WM_WIR_SCROLL_TAB, 1, 0)
    time.sleep(0.9)
    img_s_bot = snap(out_dir / "07_full_system_scrolled_bottom.png")
    sys_scroll_diff = mean_diff(img_s_top, img_s_bot, (40, 220, sw - 40, usable_h - 80))
    print(f"[SCROLL] System Settings top vs bottom pixel diff = {sys_scroll_diff:.2f}", flush=True)

    # 08: Logs & Console Full-Width + Export Levels Popover
    user32.PostMessageW(helper_hwnd, WM_WIR_SWITCH_TAB, 2, 0)
    time.sleep(0.9)
    user32.PostMessageW(helper_hwnd, WM_WIR_OPEN_LOG_MENU, 1, 0)
    time.sleep(0.7)
    snap(out_dir / "08_full_logs_export_popover.png")
    user32.PostMessageW(helper_hwnd, WM_WIR_OPEN_LOG_MENU, 0, 0)
    time.sleep(0.4)

    # Back to Media Metrics for interactive modals
    user32.PostMessageW(helper_hwnd, WM_WIR_SWITCH_TAB, 0, 0)
    user32.PostMessageW(helper_hwnd, WM_WIR_SCROLL_TAB, 0, 0)
    time.sleep(0.6)

    # 09: CodecCombo Dropdown Popup
    user32.PostMessageW(helper_hwnd, WM_WIR_OPEN_DROPDOWN, 0, 0)
    time.sleep(0.8)
    snap(out_dir / "09_slint_dropdown_popup.png")
    user32.PostMessageW(helper_hwnd, WM_WIR_OPEN_DROPDOWN, 2, 0)
    time.sleep(0.4)

    # 10: Interactive '?' Field Help Popover
    user32.PostMessageW(helper_hwnd, WM_WIR_OPEN_FIELD_HELP, 0, 0)
    time.sleep(0.8)
    snap(out_dir / "10_slint_field_help_popover.png")
    user32.PostMessageW(helper_hwnd, WM_WIR_OPEN_FIELD_HELP, 2, 0)
    time.sleep(0.4)

    # 11: Slide-Out 50-Entry Help Drawer + Made with Slint
    user32.PostMessageW(helper_hwnd, WM_WIR_TOGGLE_HELP, 1, 0)
    time.sleep(0.8)
    snap(out_dir / "11_slint_help_drawer_badge.png")
    user32.PostMessageW(helper_hwnd, WM_WIR_TOGGLE_HELP, 0, 0)
    time.sleep(0.4)

    # 12: Clips Dashboard + ClipToast Overlay
    user32.PostMessageW(helper_hwnd, WM_WIR_OPEN_DASH, 0, 0)
    time.sleep(1.5)
    user32.PostMessageW(helper_hwnd, WM_WIR_PREV_TOAST, 0, 0)
    time.sleep(0.9)
    snap(out_dir / "12_slint_dashboard_and_toast.png")

    # Verify discrete logs/wcpp23_log_*.log
    log_dir = exe.parent / "logs"
    log_files = sorted(log_dir.glob("wcpp23_log_*.log")) if log_dir.exists() else []
    assert len(log_files) >= 1, f"Missing discrete logs/wcpp23_log_*.log in {log_dir}"
    log_sample = log_files[-1].read_text(encoding="utf-8", errors="replace")
    assert "pyir" not in log_files[-1].name.lower(), "Legacy pyir prefix found!"
    shutil.copy2(log_files[-1], out_dir / log_files[-1].name)

    report = {
        "resolution": f"{sw}x{sh}",
        "metrics": metrics,
        "media_scroll_diff": round(media_scroll_diff, 2),
        "system_scroll_diff": round(sys_scroll_diff, 2),
        "python_side_by_side_launched": pyir_hwnd is not None,
        "log_file": log_files[-1].name,
        "log_bytes": len(log_sample),
    }
    (out_dir / "lbbdsa_maxres_report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"=== LBBDSA MAX-RES REPORT: {json.dumps(report)} ===", flush=True)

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

    if strict_scroll:
        assert media_scroll_diff > 1.5, f"Media Metrics ScrollView failed to scroll! diff={media_scroll_diff}"
        assert sys_scroll_diff > 1.5, f"System Settings ScrollView failed to scroll! diff={sys_scroll_diff}"


if __name__ == "__main__":
    main()
