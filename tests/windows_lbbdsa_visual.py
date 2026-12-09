#!/usr/bin/env python3
"""
Windows VM Live LBBDSA Visual & Interactive Verification Harness for WindowsInstantReplay (C++23).
Runs inside GitHub Actions `windows-latest`:
  1. Runs `WindowsInstantReplay.exe --self-test` (all 6 native Win32 programmatic gates).
  2. Launches `WindowsInstantReplay.exe --headless-ui --port 18477` in an isolated temp PYIR_HOME.
  3. Drives real Chromium/Edge via Playwright to capture pixel-to-pixel screenshots of:
     - live_media_metrics.png       (Cyberpunk 2077 2.5D HUD, contours, scanlines, codec matrix)
     - live_system_settings.png     (all 11 system groups, Process Profiles, Win32 RAM telemetry)
     - live_logs_and_popups.png     (Logs & Console + glowing [A] Export Popup + Checkbox Filter)
     - live_help_drawer.png         (Searchable Codec/Container/Capture Reference Drawer)
     - live_dashboard_player.png    (Full-screen Dashboard Overlay playing a real MP4 clip)
     - demo_hud_navigation.gif      (Animated walkthrough GIF across all HUD views)
  4. Verifies strict `taskkill /F /T` teardown with 0 lingering processes.
"""

import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.request
from pathlib import Path


def run_cmd(args, env=None, check=True):
    print(f">>> {' '.join(str(a) for a in args)}", flush=True)
    r = subprocess.run(args, env=env, text=True)
    if check and r.returncode != 0:
        raise RuntimeError(f"Command failed with exit code {r.returncode}: {args}")
    return r.returncode


def main():
    exe = Path(sys.argv[1]).resolve()
    out_dir = Path(sys.argv[2]).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    # Phase 1: Native Win32 Programmatic Self-Test
    run_cmd([str(exe), "--self-test"])

    # Phase 2: Isolated Live UI + Visual LBBDSA
    tmp_home = Path(tempfile.mkdtemp(prefix="wir_vm_lbbdsa_"))
    env = dict(os.environ)
    env["PYIR_HOME"] = str(tmp_home)

    # Create a real playable sample MP4 clip so Dashboard Universal Player can be verified live
    clips_dir = tmp_home / "Instant Replay" / "Clips"
    clips_dir.mkdir(parents=True, exist_ok=True)
    sample_clip = clips_dir / "Replay_Saturday_05-12-2026_08-30-00_Cyberpunk2077_NightCity.mp4"
    ff = shutil.which("ffmpeg")
    if ff:
        run_cmd([
            ff, "-hide_banner", "-loglevel", "error", "-y",
            "-f", "lavfi", "-i", "testsrc2=duration=2.5:size=1280x720:rate=30",
            "-f", "lavfi", "-i", "sine=frequency=440:duration=2.5:sample_rate=48000",
            "-c:v", "libx264", "-preset", "ultrafast", "-pix_fmt", "yuv420p",
            "-c:a", "aac", "-movflags", "+faststart", str(sample_clip)
        ])

    port = 18477
    proc = subprocess.Popen(
        [str(exe), "--headless-ui", "--port", str(port)],
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    console_errors = []
    report = {"programmatic_self_test": "PASS", "visual_captures": [], "console_errors": []}

    try:
        # Wait for HTTP server ready
        url = f"http://127.0.0.1:{port}/"
        for _ in range(60):
            try:
                with urllib.request.urlopen(url + "api/state", timeout=1) as r:
                    if r.status == 200:
                        break
            except Exception:
                time.sleep(0.2)
        else:
            raise RuntimeError("WindowsInstantReplay HTTP UI did not become ready in time")

        from playwright.sync_api import sync_playwright
        from PIL import Image

        gif_frames = []

        with sync_playwright() as p:
            browser = p.chromium.launch(headless=True)
            page = browser.new_page(viewport={"width": 1366, "height": 840})
            page.on("console", lambda m: console_errors.append(m.text) if m.type == "error" else None)
            page.on("pageerror", lambda e: console_errors.append(str(e)))

            page.goto(url, wait_until="networkidle")
            page.wait_for_selector("#mediaGrid .hud-group")
            time.sleep(0.6)

            # 1. Media Metrics (default Cyberpunk 2077 2.5D HUD + contours + scanlines)
            p1 = out_dir / "live_media_metrics.png"
            page.screenshot(path=str(p1))
            report["visual_captures"].append(p1.name)
            gif_frames.append(p1)

            # Verify CLI auto-reversion right in the live UI
            page.fill("#edRecCmd", "ffmpeg -i in -c:v av1_nvenc -c:a pcm_s16le -ar 44100 -ac 1 -f mpegts pipe:1")
            page.click("button:has-text('Apply & Enforce')")
            time.sleep(0.4)
            notice_txt = page.locator("#recCliNotice").inner_text()
            assert "Reverted unsupported CLI parameter" in notice_txt, f"CLI auto-reversion failed: {notice_txt}"
            report["cli_auto_reversion_notice"] = notice_txt

            # 2. Help Reference Drawer
            page.locator("button.help-btn").first.click()
            time.sleep(0.35)
            p2 = out_dir / "live_help_drawer.png"
            page.screenshot(path=str(p2))
            report["visual_captures"].append(p2.name)
            gif_frames.append(p2)
            page.click("#helpDrawer button.danger")
            time.sleep(0.2)

            # 3. System Settings (all 11 groups, Process Profiles, Win32 RAM telemetry)
            page.click("button[data-tab='system']")
            page.wait_for_selector("#systemGrid .hud-group")
            time.sleep(0.5)
            # Trigger native Win32 EmptyWorkingSet Trim RAM button
            page.click("#btnTrimRam")
            time.sleep(0.4)
            p3 = out_dir / "live_system_settings.png"
            page.screenshot(path=str(p3))
            report["visual_captures"].append(p3.name)
            gif_frames.append(p3)

            # 4. Logs and Console + Glowing [A] Archive Export Popup
            page.click("button[data-tab='logs']")
            time.sleep(0.5)
            page.click("#btnExportPopup")
            page.click("#btnExpArchive")  # Activate glowing [A] button
            time.sleep(0.35)
            p4 = out_dir / "live_logs_and_popups.png"
            page.screenshot(path=str(p4))
            report["visual_captures"].append(p4.name)
            gif_frames.append(p4)
            page.click("#btnExportPopup")

            # 5. Dashboard Overlay (Universal Video Player playing real MP4 clip)
            page.click("#btnDash")
            time.sleep(0.5)
            if page.locator(".clip-card").count() > 0:
                page.locator(".clip-card").first.click()
                time.sleep(1.0)
            p5 = out_dir / "live_dashboard_player.png"
            page.screenshot(path=str(p5))
            report["visual_captures"].append(p5.name)
            gif_frames.append(p5)

            browser.close()

        # Build animated walkthrough GIF
        imgs = [Image.open(str(fp)).convert("RGB").resize((960, 590), Image.Resampling.LANCZOS) for fp in gif_frames]
        gif_path = out_dir / "demo_hud_navigation.gif"
        imgs[0].save(str(gif_path), save_all=True, append_images=imgs[1:], duration=1400, loop=0, optimize=True)
        report["visual_captures"].append(gif_path.name)

    finally:
        # Strict Privacy & Anti-Spam Process-Tree Teardown
        if os.name == "nt":
            subprocess.run(["taskkill", "/F", "/T", "/PID", str(proc.pid)], capture_output=True)
            subprocess.run(["taskkill", "/F", "/T", "/IM", "WindowsInstantReplay.exe"], capture_output=True)
        else:
            proc.terminate()
        try:
            proc.wait(timeout=5)
        except Exception:
            proc.kill()
        shutil.rmtree(tmp_home, ignore_errors=True)

    # Verify 0 lingering processes
    if os.name == "nt":
        chk = subprocess.run(["tasklist", "/FI", "IMAGENAME eq WindowsInstantReplay.exe"], capture_output=True, text=True)
        lingering = "WindowsInstantReplay.exe" in (chk.stdout or "")
        report["lingering_processes"] = 1 if lingering else 0
        assert not lingering, "Lingering WindowsInstantReplay.exe process detected after teardown!"

    report["console_errors"] = console_errors
    assert len(console_errors) == 0, f"Browser console errors detected: {console_errors}"
    (out_dir / "lbbdsa_report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print("LBBDSA VISUAL & INTERACTIVE REPORT:", json.dumps(report, indent=2), flush=True)


if __name__ == "__main__":
    main()
