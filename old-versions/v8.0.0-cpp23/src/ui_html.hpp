#pragma once
/**
 * Glossy Cyberpunk 2077 2.5D HUD Frontend for Windows Instant Replay v8.0.0-cpp23.
 *
 * Served purely in-memory via OS-Native Microsoft Edge WebView2 WebResourceRequested
 * (https://wir.local/index.html) with ZERO listening TCP sockets and native PostWebMessageAsJson IPC.
 *
 * 100% 1:1 Graphical & Functional Parity with Python Instant Replay (original desktop design).
 */
#include <string_view>

namespace wir {

inline constexpr std::string_view EMBEDDED_UI_HTML = R"WIR_HTML(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>Windows Instant Replay v8.0.0</title>
<style>
:root {
  --bg-void: #0a0b10;
  --bg-panel: rgba(17, 19, 28, 0.88);
  --bg-card: linear-gradient(155deg, rgba(22, 26, 40, 0.92) 0%, rgba(13, 15, 24, 0.96) 100%);
  --bg-input: rgba(10, 12, 20, 0.92);
  --accent: #fcee0a;
  --cyan: #00f0ff;
  --crimson: #ff003c;
  --emerald: #3ecf8e;
  --text: #f2f5fa;
  --text-dim: #8899b0;
  --border: rgba(0, 240, 255, 0.22);
  --border-strong: rgba(0, 240, 255, 0.55);
  --hud-tilt: 2.5deg;
  --shadow-glow: 0 8px 32px rgba(0, 0, 0, 0.55), 0 0 18px rgba(0, 240, 255, 0.08);
}

* { box-sizing: border-box; margin: 0; padding: 0; }
html, body {
  width: 100%; height: 100%; overflow: hidden;
  background: radial-gradient(circle at 12% 0%, rgba(0, 240, 255, 0.09), transparent 42%),
              radial-gradient(circle at 88% 100%, rgba(252, 238, 10, 0.06), transparent 45%),
              var(--bg-void);
  color: var(--text);
  font-family: "Segoe UI", system-ui, -apple-system, sans-serif;
  font-size: 13px;
  user-select: none;
  -webkit-font-smoothing: antialiased;
}

/* Optional CRT Scanlines Overlay */
body.scanlines::after {
  content: "";
  position: fixed; inset: 0; pointer-events: none; z-index: 9999;
  background: repeating-linear-gradient(
    0deg,
    rgba(0, 240, 255, 0.025) 0px,
    rgba(0, 240, 255, 0.025) 1px,
    transparent 1px,
    transparent 4px
  );
}

/* Optional Chromatic Aberration */
body.chroma .brand-title {
  text-shadow: -1.2px 0 rgba(255, 0, 60, 0.72), 1.2px 0 rgba(0, 240, 255, 0.78), 0 0 14px rgba(252, 238, 10, 0.28);
}

/* Custom GPU-composited sleek scrollbar (ZERO Win32 smearing!) */
::-webkit-scrollbar { width: 9px; height: 9px; }
::-webkit-scrollbar-track { background: rgba(10, 11, 16, 0.7); }
::-webkit-scrollbar-thumb {
  background: linear-gradient(180deg, rgba(0, 240, 255, 0.45), rgba(252, 238, 10, 0.35));
  border-radius: 5px; border: 2px solid transparent; background-clip: padding-box;
}
::-webkit-scrollbar-thumb:hover { background: var(--cyan); }

.app-shell {
  display: flex; flex-direction: column; height: 100vh; width: 100vw; overflow: hidden;
}

/* Header HUD */
.hud-header {
  display: flex; align-items: center; justify-content: space-between; gap: 14px;
  padding: 12px 18px;
  background: linear-gradient(180deg, rgba(20, 24, 38, 0.96) 0%, rgba(12, 14, 22, 0.94) 100%);
  border-bottom: 1px solid var(--border-strong);
  box-shadow: 0 4px 24px rgba(0, 0, 0, 0.55);
  position: relative; z-index: 20;
}
.hud-header::after {
  content: ""; position: absolute; left: 0; right: 0; bottom: -1px; height: 1px;
  background: linear-gradient(90deg, transparent, var(--cyan), var(--accent), var(--cyan), transparent);
  opacity: 0.7;
}
.brand-block { display: flex; align-items: center; gap: 12px; min-width: 0; }
.brand-icon {
  width: 36px; height: 36px; flex-shrink: 0; border-radius: 8px;
  background: radial-gradient(circle at 30% 30%, rgba(0,240,255,0.22), rgba(10,11,16,0.9));
  border: 1px solid rgba(0, 240, 255, 0.45);
  display: grid; place-items: center;
  box-shadow: 0 0 14px rgba(0, 240, 255, 0.2);
}
.brand-meta { display: flex; flex-direction: column; gap: 3px; min-width: 0; }
.brand-row { display: flex; align-items: center; gap: 9px; flex-wrap: wrap; }
.brand-title {
  font-size: 16px; font-weight: 800; letter-spacing: 0.8px; color: #fff;
  text-transform: uppercase;
}
.ver-pill {
  font-size: 10.5px; font-weight: 700; padding: 2px 7px; border-radius: 4px;
  background: rgba(0, 240, 255, 0.14); color: var(--cyan);
  border: 1px solid rgba(0, 240, 255, 0.4); letter-spacing: 0.5px;
}
.state-pill {
  display: inline-flex; align-items: center; gap: 6px;
  font-size: 11px; font-weight: 800; padding: 2px 9px; border-radius: 4px;
  letter-spacing: 0.6px; text-transform: uppercase;
  border: 1px solid rgba(136, 153, 176, 0.4); color: var(--text-dim); background: rgba(136, 153, 176, 0.1);
}
.state-pill .dot { width: 7px; height: 7px; border-radius: 50%; background: currentColor; }
.state-pill.recording {
  color: var(--crimson); border-color: rgba(255, 0, 60, 0.65); background: rgba(255, 0, 60, 0.14);
  box-shadow: 0 0 12px rgba(255, 0, 60, 0.25);
}
.state-pill.recording .dot { animation: pulse-dot 1.2s infinite; }
.state-pill.starting { color: var(--accent); border-color: rgba(252, 238, 10, 0.55); background: rgba(252, 238, 10, 0.12); }
.state-pill.waiting { color: var(--cyan); border-color: rgba(0, 240, 255, 0.55); background: rgba(0, 240, 255, 0.12); }
@keyframes pulse-dot { 0%, 100% { opacity: 1; transform: scale(1); } 50% { opacity: 0.35; transform: scale(0.75); } }

.telemetry-strip {
  display: flex; align-items: center; gap: 12px; flex-wrap: wrap;
  font-size: 11.5px; color: var(--text-dim); font-family: "Cascadia Code", Consolas, monospace;
}
.telemetry-strip span b { color: var(--text); font-weight: 600; }

.header-actions { display: flex; align-items: center; gap: 8px; flex-shrink: 0; }

/* Glossy Cyberpunk Buttons */
.btn {
  display: inline-flex; align-items: center; justify-content: center; gap: 6px;
  padding: 7px 13px; border-radius: 5px; font-size: 12.5px; font-weight: 700;
  cursor: pointer; border: 1px solid var(--border-strong);
  background: linear-gradient(180deg, rgba(28, 34, 52, 0.95), rgba(16, 20, 32, 0.96));
  color: var(--text); letter-spacing: 0.3px;
  transition: transform 0.12s ease, box-shadow 0.15s ease, border-color 0.15s ease, background 0.15s ease;
  white-space: nowrap;
}
.btn:hover {
  border-color: var(--cyan); box-shadow: 0 0 12px rgba(0, 240, 255, 0.28);
  transform: translateY(-1px);
}
.btn:active { transform: translateY(0); }
.btn-accent {
  background: linear-gradient(180deg, var(--accent), #d8c800);
  color: #090a0f; border-color: var(--accent);
  box-shadow: 0 0 14px rgba(252, 238, 10, 0.28);
}
.btn-accent:hover { filter: brightness(1.08); box-shadow: 0 0 20px rgba(252, 238, 10, 0.5); border-color: #fff; }
.btn-danger {
  background: linear-gradient(180deg, #ff174e, #c4002e);
  color: #fff; border-color: #ff2a5d;
  box-shadow: 0 0 12px rgba(255, 0, 60, 0.25);
}
.btn-danger:hover { box-shadow: 0 0 18px rgba(255, 0, 60, 0.52); border-color: #ff7a99; }
.btn-emerald {
  background: linear-gradient(180deg, #3ecf8e, #249e67);
  color: #06130d; border-color: #5ee3a6;
}
.btn-sm { padding: 5px 10px; font-size: 11.5px; }
.btn-ghost { background: rgba(14, 17, 28, 0.65); border-color: rgba(136, 153, 176, 0.35); color: var(--text-dim); }
.btn-ghost:hover { color: #fff; border-color: var(--cyan); }
.btn-archive-glow {
  width: 30px; height: 30px; padding: 0; font-weight: 900; font-size: 13px;
  color: var(--accent); border-color: var(--accent);
  background: radial-gradient(circle, rgba(252,238,10,0.2), rgba(16,18,28,0.95));
  box-shadow: 0 0 12px rgba(252, 238, 10, 0.42);
}

/* Tab Bar */
.tab-bar {
  display: flex; align-items: center; gap: 6px; padding: 8px 18px 0;
  background: rgba(11, 13, 20, 0.92);
  border-bottom: 1px solid var(--border);
}
.tab-btn {
  padding: 9px 18px; font-size: 13px; font-weight: 700; letter-spacing: 0.4px;
  color: var(--text-dim); background: transparent; border: none;
  border-top: 2px solid transparent; border-left: 1px solid transparent; border-right: 1px solid transparent;
  border-radius: 6px 6px 0 0; cursor: pointer; position: relative; top: 1px;
  transition: color 0.15s, background 0.15s, border-color 0.15s;
}
.tab-btn:hover { color: #fff; background: rgba(0, 240, 255, 0.06); }
.tab-btn.active {
  color: var(--accent);
  background: linear-gradient(180deg, rgba(24, 29, 44, 0.96), rgba(14, 17, 28, 0.96));
  border-top-color: var(--accent);
  border-left-color: var(--border-strong);
  border-right-color: var(--border-strong);
  box-shadow: 0 -4px 16px rgba(252, 238, 10, 0.12);
}
.tab-badge {
  font-size: 10.5px; margin-left: 6px; padding: 1px 6px; border-radius: 9px;
  background: rgba(0, 240, 255, 0.14); color: var(--cyan);
}

/* Main Scrollable Content (GPU composited, 100% artifact-free) */
.tab-content-wrap {
  flex: 1; min-height: 0; position: relative; overflow: hidden;
  display: flex;
}
.tab-pane {
  display: none; flex: 1; min-height: 0; overflow-y: auto; overflow-x: hidden;
  padding: 16px 18px 24px;
  transform: translateZ(0);
  will-change: scroll-position;
}
.tab-pane.active { display: block; }
.tab-pane.logs-pane.active { display: flex; flex-direction: column; overflow: hidden; padding-bottom: 12px; }

/* 2-column glossy Cyberpunk grid */
.card-grid {
  display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 15px;
  align-items: start;
}
@media (max-width: 980px) { .card-grid { grid-template-columns: 1fr; } }
.card-full { grid-column: 1 / -1; }

.hud-card {
  background: var(--bg-card);
  border: 1px solid var(--border);
  border-radius: 8px;
  box-shadow: var(--shadow-glow);
  overflow: hidden;
  position: relative;
  transition: border-color 0.2s, box-shadow 0.2s, transform 0.2s;
}
.hud-card::before {
  content: ""; position: absolute; top: 0; left: 0; right: 0; height: 2px;
  background: linear-gradient(90deg, var(--accent), var(--cyan), transparent);
  opacity: 0.85;
}
.hud-card:hover {
  border-color: var(--border-strong);
  box-shadow: 0 10px 34px rgba(0,0,0,0.6), 0 0 22px rgba(0,240,255,0.12);
}
.card-head {
  display: flex; align-items: center; justify-content: space-between; gap: 10px;
  padding: 11px 14px;
  background: rgba(0, 240, 255, 0.04);
  border-bottom: 1px solid rgba(0, 240, 255, 0.14);
}
.card-title {
  font-size: 12.5px; font-weight: 800; letter-spacing: 0.7px;
  text-transform: uppercase; color: var(--accent);
}
.card-actions { display: flex; align-items: center; gap: 6px; flex-wrap: wrap; }
.card-body { padding: 12px 14px; display: flex; flex-direction: column; gap: 9px; }

/* Form Rows */
.form-row {
  display: grid; grid-template-columns: minmax(175px, 44%) minmax(0, 1fr);
  align-items: center; gap: 10px;
}
.form-label {
  color: #d6e0f0; font-size: 12.5px; font-weight: 500;
  display: flex; align-items: center; gap: 5px;
}
.help-dot {
  display: inline-grid; place-items: center; width: 17px; height: 17px;
  border-radius: 50%; font-size: 10.5px; font-weight: 800;
  background: rgba(0, 240, 255, 0.16); color: var(--cyan);
  border: 1px solid rgba(0, 240, 255, 0.45);
  cursor: pointer; flex-shrink: 0; transition: all 0.15s ease;
}
.help-dot:hover, .help-dot.active {
  background: var(--accent); color: #090a0f; border-color: var(--accent);
  box-shadow: 0 0 10px rgba(252, 238, 10, 0.55); transform: scale(1.08);
}

/* Floating Contextual ? Help Popover (1:1 with original clickable ? help card) */
.help-popover {
  display: none; position: fixed; z-index: 250; width: 340px; max-width: 90vw;
  padding: 13px 15px; border-radius: 8px;
  background: linear-gradient(160deg, rgba(20, 25, 42, 0.99), rgba(10, 12, 20, 0.99));
  border: 1px solid var(--accent);
  box-shadow: 0 16px 44px rgba(0, 0, 0, 0.85), 0 0 22px rgba(252, 238, 10, 0.22);
}
.help-popover.open { display: block; }
.help-pop-head { display: flex; align-items: center; justify-content: space-between; gap: 8px; margin-bottom: 6px; }
.help-pop-title { font-size: 13px; font-weight: 800; color: var(--accent); }
.help-pop-key { font-family: "Cascadia Code", Consolas, monospace; font-size: 10.5px; color: var(--cyan); background: rgba(0,240,255,0.12); padding: 1px 6px; border-radius: 4px; }
.help-pop-body { font-size: 12.2px; line-height: 1.48; color: #e1e9f8; margin-bottom: 8px; }
.help-pop-meta { display: flex; flex-wrap: wrap; gap: 6px; font-size: 10.8px; color: var(--text-dim); font-family: "Cascadia Code", Consolas, monospace; }
.help-pop-meta span { padding: 2px 6px; border-radius: 4px; background: rgba(255,255,255,0.06); }
.help-pop-restart { color: #ff8aa4 !important; background: rgba(255, 0, 60, 0.14) !important; }

/* Custom Cyberpunk EditableParamCombo & CodecCombo (replaces bare WebView boxes!) */
.combo-wrap { position: relative; display: flex; align-items: stretch; flex: 1; min-width: 0; }
.combo-wrap input { border-radius: 5px 0 0 5px; border-right: none; }
.combo-arrow {
  width: 28px; flex-shrink: 0; display: grid; place-items: center; cursor: pointer;
  background: linear-gradient(180deg, rgba(28, 34, 54, 0.96), rgba(14, 18, 30, 0.96));
  border: 1px solid rgba(0, 240, 255, 0.34); border-radius: 0 5px 5px 0;
  color: var(--cyan); font-size: 11px; font-weight: 900; transition: all 0.14s;
}
.combo-arrow:hover { background: rgba(0, 240, 255, 0.18); color: var(--accent); border-color: var(--cyan); }
.combo-popup {
  display: none; position: fixed; z-index: 220; max-height: 220px; overflow-y: auto;
  background: #101422; border: 1px solid var(--cyan); border-radius: 6px;
  box-shadow: 0 12px 32px rgba(0,0,0,0.85), 0 0 16px rgba(0,240,255,0.2);
  padding: 4px;
}
.combo-popup.open { display: block; }
.combo-opt {
  padding: 6px 9px; font-size: 12px; border-radius: 4px; cursor: pointer;
  color: #dbe5f5; display: flex; align-items: center; justify-content: space-between;
}
.combo-opt:hover { background: rgba(0, 240, 255, 0.16); color: #fff; }
.combo-opt.selected { background: rgba(252, 238, 10, 0.18); color: var(--accent); font-weight: 700; }

/* Custom Cyberpunk styled <select> */
select {
  appearance: none; -webkit-appearance: none; cursor: pointer; padding-right: 28px !important;
  background-image: linear-gradient(45deg, transparent 50%, #00f0ff 50%), linear-gradient(135deg, #00f0ff 50%, transparent 50%);
  background-position: calc(100% - 14px) 50%, calc(100% - 9px) 50%;
  background-size: 5px 5px, 5px 5px;
  background-repeat: no-repeat;
}

input[type="text"], input[type="number"], select, textarea {
  width: 100%; background: var(--bg-input); color: var(--text);
  border: 1px solid rgba(0, 240, 255, 0.26); border-radius: 5px;
  padding: 6px 9px; font-size: 12.5px; font-family: inherit;
  outline: none; transition: border-color 0.15s, box-shadow 0.15s;
}
input:focus, select:focus, textarea:focus {
  border-color: var(--cyan); box-shadow: 0 0 0 2px rgba(0, 240, 255, 0.18);
}
input.invalid, select.invalid { border-color: var(--crimson); box-shadow: 0 0 0 2px rgba(255, 0, 60, 0.22); }
select option { background: #10131e; color: #f2f5fa; }

/* Glossy Toggle Switch */
.toggle-wrap { display: inline-flex; align-items: center; gap: 8px; cursor: pointer; }
.toggle-switch {
  appearance: none; -webkit-appearance: none; width: 38px; height: 20px; border-radius: 10px;
  background: rgba(136, 153, 176, 0.25); border: 1px solid rgba(136, 153, 176, 0.45);
  position: relative; cursor: pointer; transition: background 0.18s, border-color 0.18s;
}
.toggle-switch::after {
  content: ""; position: absolute; top: 2px; left: 2px; width: 14px; height: 14px;
  border-radius: 50%; background: #c5d1e2; transition: transform 0.18s, background 0.18s;
}
.toggle-switch:checked {
  background: rgba(0, 240, 255, 0.28); border-color: var(--cyan);
  box-shadow: 0 0 10px rgba(0, 240, 255, 0.28);
}
.toggle-switch:checked::after { transform: translateX(18px); background: var(--accent); }
.toggle-text { font-size: 12px; color: var(--text-dim); }

/* Composite Widgets: ColorEdit, PathEdit, HotkeyEdit */
.input-group { display: flex; align-items: center; gap: 6px; width: 100%; }
.color-swatch {
  width: 30px; height: 30px; padding: 0; border-radius: 5px;
  border: 1px solid var(--border-strong); background: none; cursor: pointer; flex-shrink: 0;
}
.hk-input { font-family: "Cascadia Code", Consolas, monospace; font-weight: 700; color: var(--cyan); text-align: center; }
.hk-input.recording { border-color: var(--accent); color: var(--accent); background: rgba(252, 238, 10, 0.1); }

/* CommandEditor */
.cmd-block { display: flex; flex-direction: column; gap: 7px; margin-bottom: 10px; }
.cmd-head { display: flex; align-items: center; justify-content: space-between; gap: 8px; }
.cmd-title { font-size: 12px; font-weight: 700; color: var(--cyan); }
.cmd-area {
  font-family: "Cascadia Code", Consolas, monospace; font-size: 11.5px; line-height: 1.45;
  min-height: 64px; resize: vertical; color: #dbe7ff;
}
.warn-banner {
  padding: 7px 10px; border-radius: 5px; font-size: 12px;
  background: rgba(255, 0, 60, 0.12); border: 1px solid rgba(255, 0, 60, 0.45); color: #ff8aa4;
}
.info-banner {
  padding: 7px 10px; border-radius: 5px; font-size: 12px;
  background: rgba(0, 240, 255, 0.09); border: 1px solid rgba(0, 240, 255, 0.35); color: #b7f5ff;
}

/* Profile Manager Table */
.prof-table { width: 100%; border-collapse: collapse; font-size: 12px; margin-top: 6px; }
.prof-table th {
  text-align: left; padding: 7px 6px; color: var(--cyan); font-weight: 700;
  border-bottom: 1px solid var(--border-strong); background: rgba(0, 240, 255, 0.05);
}
.prof-table td { padding: 6px; border-bottom: 1px solid rgba(0, 240, 255, 0.1); }
.prof-table input[type="text"], .prof-table input[type="number"] { padding: 4px 6px; font-size: 11.5px; }

/* Logs and Console */
.logs-toolbar {
  display: flex; align-items: center; gap: 7px; flex-wrap: wrap;
  padding: 10px 12px; margin-bottom: 10px;
  background: var(--bg-card); border: 1px solid var(--border); border-radius: 7px;
}
.dropdown-wrap { position: relative; }
.dropdown-menu {
  display: none; position: absolute; top: calc(100% + 5px); left: 0; z-index: 60;
  min-width: 195px; padding: 8px; border-radius: 6px;
  background: #121521; border: 1px solid var(--border-strong);
  box-shadow: 0 12px 32px rgba(0, 0, 0, 0.72);
}
.dropdown-menu.open { display: flex; flex-direction: column; gap: 6px; }
.chk-row { display: flex; align-items: center; gap: 8px; font-size: 12px; cursor: pointer; padding: 3px 4px; border-radius: 4px; }
.chk-row:hover { background: rgba(0, 240, 255, 0.08); }

.log-console {
  flex: 1; min-height: 0; overflow-y: auto; padding: 10px 12px;
  background: #07080d; border: 1px solid var(--border); border-radius: 7px;
  font-family: "Cascadia Code", Consolas, monospace; font-size: 11.8px; line-height: 1.48;
  user-select: text; white-space: pre-wrap; word-break: break-word;
}
.log-line { padding: 1px 0; }
.log-line.lvl-TRACE { color: #7d8590; }
.log-line.lvl-INFO { color: #d6dae3; }
.log-line.lvl-WARNING { color: #fcee0a; }
.log-line.lvl-ERROR { color: #ff003c; font-weight: 600; }
.log-status-bar {
  display: flex; align-items: center; justify-content: space-between; gap: 12px;
  padding-top: 7px; font-size: 11.5px; color: var(--text-dim);
  font-family: "Cascadia Code", Consolas, monospace;
}

/* Slide-out ? Help Drawer */
.help-drawer {
  position: fixed; top: 61px; right: -460px; bottom: 52px; width: 440px; z-index: 80;
  background: linear-gradient(180deg, rgba(16, 19, 30, 0.98), rgba(10, 11, 16, 0.99));
  border-left: 1px solid var(--border-strong);
  box-shadow: -10px 0 36px rgba(0, 0, 0, 0.72);
  display: flex; flex-direction: column;
  transition: right 0.22s cubic-bezier(0.22, 1, 0.36, 1);
}
.help-drawer.open { right: 0; }
.help-head {
  display: flex; align-items: center; justify-content: space-between; padding: 12px 14px;
  border-bottom: 1px solid var(--border);
}
.help-cats { display: flex; gap: 5px; padding: 8px 14px; flex-wrap: wrap; border-bottom: 1px solid rgba(0,240,255,0.12); }
.help-list { flex: 1; overflow-y: auto; padding: 10px 14px; display: flex; flex-direction: column; gap: 8px; }
.help-item {
  padding: 9px 11px; border-radius: 6px; background: rgba(18, 22, 36, 0.85);
  border: 1px solid rgba(0, 240, 255, 0.16);
}
.help-item-head { display: flex; align-items: center; justify-content: space-between; margin-bottom: 4px; }
.help-code { font-family: "Cascadia Code", Consolas, monospace; font-weight: 700; color: var(--accent); font-size: 12.5px; }
.help-badge { font-size: 10px; padding: 1px 6px; border-radius: 4px; background: rgba(0,240,255,0.14); color: var(--cyan); }
.help-desc { font-size: 12px; color: #c9d5e8; line-height: 1.4; }

/* Bottom Sticky Save Bar */
.save-bar {
  display: flex; align-items: center; justify-content: space-between; gap: 12px;
  padding: 10px 18px;
  background: linear-gradient(180deg, rgba(14, 17, 26, 0.96), rgba(9, 10, 15, 0.99));
  border-top: 1px solid var(--border-strong);
  z-index: 30;
}
.status-msg { font-size: 12px; color: var(--cyan); overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.save-actions { display: flex; align-items: center; gap: 8px; }

/* Archive Modal */
.modal-backdrop {
  display: none; position: fixed; inset: 0; z-index: 120;
  background: rgba(4, 6, 12, 0.72); backdrop-filter: blur(4px);
  place-items: center;
}
.modal-backdrop.open { display: grid; }
.modal-box {
  width: 440px; max-width: 92vw; padding: 18px; border-radius: 9px;
  background: linear-gradient(160deg, #161a29, #0c0e17);
  border: 1px solid var(--accent);
  box-shadow: 0 18px 50px rgba(0,0,0,0.8), 0 0 24px rgba(252,238,10,0.18);
  display: flex; flex-direction: column; gap: 12px;
}
.radio-card {
  display: flex; align-items: flex-start; gap: 10px; padding: 10px; border-radius: 6px;
  border: 1px solid var(--border); background: rgba(10,12,20,0.8); cursor: pointer;
}
.radio-card:hover { border-color: var(--cyan); }
</style>
</head>
<body class="scanlines chroma">
<div class="app-shell">
  <!-- TOP HUD HEADER -->
  <header class="hud-header">
    <div class="brand-block">
      <div class="brand-icon">
        <svg width="24" height="24" viewBox="0 0 24 24" fill="none">
          <path d="M12 3a9 9 0 1 1-8.485 6" stroke="#00f0ff" stroke-width="2.2" stroke-linecap="round"/>
          <path d="M3.5 4v5h5" stroke="#fcee0a" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"/>
          <circle cx="12" cy="12" r="3.2" fill="#ff003c"/>
        </svg>
      </div>
      <div class="brand-meta">
        <div class="brand-row">
          <span class="brand-title">Windows Instant Replay</span>
          <span class="ver-pill">v8.0.0 C++23 • LIBAV*</span>
          <span id="statePill" class="state-pill"><span class="dot"></span><span id="stateText">STOPPED</span></span>
          <span id="profilePill" class="ver-pill" style="display:none;color:#fcee0a;border-color:#fcee0a;"></span>
        </div>
        <div class="telemetry-strip">
          <span>FPS: <b id="telFps">0.0</b></span>
          <span>Buffer: <b id="telBuf">0.0s / 300s</b></span>
          <span>Bitrate: <b id="telBr">0kbits/s</b></span>
          <span>Speed: <b id="telSpd">0.0x</b></span>
          <span>RAM: <b id="telRam">-- MB</b></span>
          <span>Free: <b id="telFree">-- MB</b></span>
          <span>Ports: <b style="color:#3ecf8e">0 HTTP</b></span>
        </div>
      </div>
    </div>
    <div class="header-actions">
      <button id="btnToggleRec" class="btn btn-emerald" onclick="sendAction('toggle_record')">Turn On</button>
      <button id="btnSaveClip" class="btn btn-accent" onclick="sendAction('save_clip')">Save clip</button>
      <button id="btnDashboard" class="btn" onclick="sendAction('open_dashboard')">Dashboard</button>
      <button id="btnHelp" class="btn btn-ghost" onclick="toggleHelp()">? Help</button>
    </div>
  </header>

  <!-- 3 TABS (1:1 PYTHON INSTANT REPLAY) -->
  <nav class="tab-bar">
    <button class="tab-btn active" data-tab="media" onclick="switchTab('media')">Media Metrics <span class="tab-badge">6 groups</span></button>
    <button class="tab-btn" data-tab="system" onclick="switchTab('system')">System Settings <span class="tab-badge">11 groups</span></button>
    <button class="tab-btn" data-tab="logs" onclick="switchTab('logs')">Logs and Console <span id="logCountBadge" class="tab-badge">0</span></button>
  </nav>

  <!-- TAB CONTENT -->
  <div class="tab-content-wrap">
    <!-- TAB 1: MEDIA METRICS -->
    <section id="tab-media" class="tab-pane active">
      <div id="mediaGrid" class="card-grid"></div>
    </section>

    <!-- TAB 2: SYSTEM SETTINGS -->
    <section id="tab-system" class="tab-pane">
      <div id="systemGrid" class="card-grid"></div>
    </section>

    <!-- TAB 3: LOGS AND CONSOLE -->
    <section id="tab-logs" class="tab-pane logs-pane">
      <div class="logs-toolbar">
        <!-- Independent Export Dropdown -->
        <div class="dropdown-wrap">
          <button class="btn btn-sm" onclick="toggleMenu('exportMenu')">Export (<span id="exportLabel">ERROR, WARN, INFO, TRACE</span>) ▾</button>
          <div id="exportMenu" class="dropdown-menu">
            <label class="chk-row"><input type="checkbox" class="exp-lvl" value="ERROR" checked onchange="updateExpLabel()"> <span style="color:#ff003c">ERROR</span></label>
            <label class="chk-row"><input type="checkbox" class="exp-lvl" value="WARNING" checked onchange="updateExpLabel()"> <span style="color:#fcee0a">WARNING</span></label>
            <label class="chk-row"><input type="checkbox" class="exp-lvl" value="INFO" checked onchange="updateExpLabel()"> <span style="color:#d6dae3">INFO</span></label>
            <label class="chk-row"><input type="checkbox" class="exp-lvl" value="TRACE" checked onchange="updateExpLabel()"> <span style="color:#7d8590">TRACE</span></label>
            <button class="btn btn-accent btn-sm" style="margin-top:4px" onclick="doExportLogs()">Export Selected Now</button>
          </div>
        </div>
        <!-- Glowing [A] Archive Button -->
        <button class="btn btn-archive-glow" title="Archive Export Mode (Individual Folder / Individual .ZIP / Accumulated .ZIP)" onclick="openArchiveModal()">A</button>

        <!-- Independent Filter Dropdown -->
        <div class="dropdown-wrap">
          <button class="btn btn-sm" onclick="toggleMenu('filterMenu')">Filter (<span id="filterLabel">ERROR, WARN, INFO, TRACE</span>) ▾</button>
          <div id="filterMenu" class="dropdown-menu">
            <label class="chk-row"><input type="checkbox" class="flt-lvl" value="ERROR" checked onchange="applyLogFilter()"> <span style="color:#ff003c">ERROR</span></label>
            <label class="chk-row"><input type="checkbox" class="flt-lvl" value="WARNING" checked onchange="applyLogFilter()"> <span style="color:#fcee0a">WARNING</span></label>
            <label class="chk-row"><input type="checkbox" class="flt-lvl" value="INFO" checked onchange="applyLogFilter()"> <span style="color:#d6dae3">INFO</span></label>
            <label class="chk-row"><input type="checkbox" class="flt-lvl" value="TRACE" checked onchange="applyLogFilter()"> <span style="color:#7d8590">TRACE</span></label>
          </div>
        </div>

        <input id="logSearch" type="text" placeholder="Search logs…" style="width:190px;padding:5px 8px;" oninput="applyLogFilter()">
        <label class="chk-row" style="margin:0 4px;"><input id="logAutoScroll" type="checkbox" checked> Auto-scroll</label>
        <button class="btn btn-sm btn-ghost" onclick="clearLogView()">Clear view</button>
        <button class="btn btn-sm btn-ghost" onclick="copyVisibleLogs()">Copy visible</button>
        <button class="btn btn-sm btn-ghost" onclick="sendAction('open_log_file')">Open log file</button>
        <button class="btn btn-sm btn-ghost" onclick="sendAction('open_folder', {which:'app'})">Open folder</button>
        <button class="btn btn-sm btn-ghost" onclick="sendAction('verify_log_integrity')">Verify integrity</button>
        <button class="btn btn-sm btn-ghost" onclick="sendAction('copy_diagnostics')">Copy diagnostics</button>
        <button class="btn btn-sm btn-ghost" onclick="sendAction('save_diagnostics_zip')">Save diagnostics zip</button>
      </div>
      <div id="logConsole" class="log-console"></div>
      <div class="log-status-bar">
        <span id="logLevelCounts">TRACE: 0 | INFO: 0 | WARNING: 0 | ERROR: 0</span>
        <span id="logFileMeta">logs/wcpp23_log_*.log</span>
      </div>
    </section>
  </div>

  <!-- SLIDE-OUT ? HELP DRAWER (50 ENTRIES) -->
  <aside id="helpDrawer" class="help-drawer">
    <div class="help-head">
      <span class="card-title">? Codec &amp; Capture Reference (50)</span>
      <button class="btn btn-sm btn-ghost" onclick="toggleHelp(false)">✕</button>
    </div>
    <div style="padding:8px 14px 4px;">
      <input id="helpSearch" type="text" placeholder="Filter encoders, muxers, capture…" oninput="renderHelpList()">
    </div>
    <div class="help-cats" id="helpCats"></div>
    <div class="help-list" id="helpList"></div>
  </aside>

  <!-- CONTEXTUAL ? HELP POPOVER -->
  <div id="helpPopover" class="help-popover" role="dialog" aria-label="Setting help">
    <div class="help-pop-head">
      <span id="helpPopTitle" class="help-pop-title"></span>
      <button class="btn btn-sm btn-ghost" style="padding:2px 7px" onclick="closeFieldHelp()">✕</button>
    </div>
    <div id="helpPopBody" class="help-pop-body"></div>
    <div id="helpPopMeta" class="help-pop-meta"></div>
    <div id="helpPopActions" style="margin-top:9px;display:none;justify-content:flex-end;"></div>
  </div>

  <!-- ARCHIVE MODE MODAL [A] -->
  <div id="archiveModal" class="modal-backdrop" onclick="if(event.target===this)closeArchiveModal()">
    <div class="modal-box">
      <div class="card-title">Log Export &amp; Archive Mode [A]</div>
      <label class="radio-card"><input type="radio" name="archMode" value="ind_dir"><div><b>Individual Folder</b><div style="font-size:11.5px;color:#8899b0">One .log file per selected level inside Logs for %Day%-%Date%-%Time%/</div></div></label>
      <label class="radio-card"><input type="radio" name="archMode" value="ind_zip" checked><div><b>Individual .ZIP</b><div style="font-size:11.5px;color:#8899b0">Separate level .log files packed into a single CRC32 .zip archive</div></div></label>
      <label class="radio-card"><input type="radio" name="archMode" value="acc_zip"><div><b>Accumulated .ZIP</b><div style="font-size:11.5px;color:#8899b0">All selected levels merged chronologically into accumulated_logs.log inside .zip</div></div></label>
      <div style="display:flex;justify-content:flex-end;gap:8px;margin-top:4px;">
        <button class="btn btn-ghost btn-sm" onclick="closeArchiveModal()">Close</button>
        <button class="btn btn-accent btn-sm" onclick="doExportLogs();closeArchiveModal()">Export Now</button>
      </div>
    </div>
  </div>

  <!-- BOTTOM STICKY SAVE BAR -->
  <footer class="save-bar">
    <div id="statusMsg" class="status-msg">Ready — Native OS WebView2 Cyberpunk 2077 2.5D HUD (0 HTTP ports)</div>
    <div class="save-actions">
      <button id="btnFix" class="btn btn-danger btn-sm" style="display:none" onclick="scrollToInvalid()">Fix…</button>
      <button class="btn btn-ghost" onclick="revertSettings()">Revert</button>
      <button class="btn btn-ghost" onclick="sendAction('reset_defaults')">Reset defaults</button>
      <button id="btnSaveSettings" class="btn btn-accent" onclick="saveSettings()">Save settings</button>
    </div>
  </footer>
</div>

<script>
// Native WebView2 IPC Bridge (0 HTTP ports)
const hasWV = !!(window.chrome && window.chrome.webview);
function sendAction(action, payload = {}) {
  if (hasWV) window.chrome.webview.postMessage({ action, ...payload });
}

let state = {
  cfg: {},
  savedCfg: {},
  schemaMap: {},
  helpdata: { video: [], audio: [], segment: [], ring: [], capture: [] },
  helpCat: 'video',
  logs: [],
  lastSeq: 0,
  logGen: -1,
  dirty: false,
  audioDevices: [],
  paths: {},
  recordCmd: '',
  saveCmd: '',
  warnings: []
};

// Exact 1:1 Python Instant Replay Group Definitions
const MEDIA_GROUPS = [
  { id: 'capture', title: 'Screen capture', actions: [
      { label: '? Help', fn: () => toggleHelp(true, 'capture') },
      { label: 'Test capture now (3 s)', fn: () => { setStatus('Running 3 s capture test…'); sendAction('test_capture', { cfg: state.cfg }); } }
    ], keys: ['capture','capture_window','monitor','region','draw_mouse','fps','resolution','keyframe_seconds'] },
  { id: 'recovery', title: 'Capture recovery (fullscreen games, resolution changes)', actions: [],
    keys: ['capture_retry','capture_retry_max','capture_stall_seconds'] },
  { id: 'video', title: 'Video encoding', actions: [
      { label: '? Video codecs', fn: () => toggleHelp(true, 'video') },
      { label: 'Test video + audio + segment codecs together', fn: () => { setStatus('Testing codecs together…'); sendAction('test_codecs', { cfg: state.cfg }); } }
    ], keys: ['video_encoder','rate_control','video_bitrate','max_bitrate','quality','preset','tune','profile','zero_copy','extra_video_args','segment_format'] },
  { id: 'audio', title: 'Audio encoding', actions: [
      { label: '? Audio codecs', fn: () => toggleHelp(true, 'audio') }
    ], keys: ['audio_codec','audio_bitrate','audio_sample_rate','audio_channels','audio_gain_db','audio_offset_ms','extra_audio_args'] },
  { id: 'output', title: 'Buffer and clip output', actions: [
      { label: '? Ring formats', fn: () => toggleHelp(true, 'ring') }
    ], keys: ['buffer_mode','ring_storage','ring_format','ring_size_mb','buffer_seconds','clip_seconds','save_seconds','container','clip_video_codec','clip_audio','clip_faststart','filename_template','filename_include_window','embed_metadata','notify_sound','clip_retention_count','clip_retention_gb'] }
];

const SYSTEM_GROUPS = [
  { id: 'behaviour', title: 'Behaviour & Cyberpunk 2077 2.5D HUD Graphics', actions: [],
    keys: ['record_on_launch','close_to_tray','start_minimized','start_with_windows','tray_notifications','tray_animation','tray_anim_period_ms','gui_accent_color','tray_icon_color','gfx_aa_mode','gfx_aniso_level','gfx_hud_tilt','gfx_chromatic_aberration','gfx_scanlines'] },
  { id: 'resources', title: 'Resources (what this program may use)', actions: [
      { label: 'Detect GPUs', fn: () => { setStatus('Detecting GPUs & encoders…'); sendAction('detect_gpus'); } },
      { label: 'Trim RAM', fn: () => sendAction('trim_ram') }
    ], keys: ['proc_priority','ffmpeg_priority','cpu_affinity','ffmpeg_affinity','encoder_threads','filter_threads','background_threads','low_io_priority','ram_limit_mb','gpu_encoder_index','trim_memory_in_tray'] },
  { id: 'hotkeys', title: 'Hotkeys', actions: [],
    keys: ['hotkey','toggle_hotkey','dashboard_hotkey'] },
  { id: 'ffmpeg', title: 'FFmpeg location', actions: [
      { label: 'Check for a newer FFmpeg…', fn: () => { setStatus('Checking FFmpeg version…'); sendAction('check_ffmpeg_update'); } }
    ], keys: ['ffmpeg_source','ffmpeg_dir','ffmpeg_channel','ffmpeg_package','ffmpeg_connections','ffmpeg_check_updates','loglevel','ffmpeg_report','stats_interval'] },
  { id: 'audiodev', title: 'Audio device', actions: [
      { label: 'Rescan', fn: () => { setStatus('Rescanning audio devices…'); sendAction('rescan_audio'); } }
    ], keys: ['audio_source','audio_device','follow_default_audio','audio_follow_interval','dshow_device'] },
  { id: 'popups', title: 'Pop-up control (clip saved + recording on / off)', actions: [
      { label: 'Preview clip pop-up', fn: () => sendAction('preview_clip_popup', { cfg: state.cfg }) },
      { label: 'Preview on / off pop-up', fn: () => sendAction('preview_toggle_popup', { cfg: state.cfg }) }
    ], keys: ['save_popup_start','toggle_popup','toggle_popup_duration','notifier_enabled','notifier_position','notifier_x','notifier_y','notifier_margin','notifier_duration','notifier_monitor','notifier_thumbnail','notifier_opacity','notifier_scale','notifier_animation','notifier_roll_edge','notifier_fade_in_ms','notifier_fade_out_ms','notifier_show_process','notifier_corner_radius','notifier_accent','notifier_click_action'] },
  { id: 'dashboard', title: 'Dashboard overlay (Universal Video Player)', actions: [
      { label: 'Preview dashboard', fn: () => sendAction('preview_dashboard') }
    ], keys: ['dashboard_monitor','dashboard_opacity','dashboard_bg_color','dashboard_accent_color','dashboard_fade_in_ms','dashboard_fade_out_ms','dashboard_thumb_size','dashboard_sort','dashboard_volume','player_backend','dashboard_external_fallback','dashboard_capture_keys'] },
  { id: 'fullscreen', title: 'Overlays over fullscreen games', actions: [],
    keys: ['overlay_fullscreen_mode'] },
  { id: 'folders', title: 'Folders', actions: [
      { label: 'Open tool folder', fn: () => sendAction('open_folder', { which: 'app' }) }
    ], keys: ['work_dir','segment_dir','clip_dir'] },
  { id: 'logging', title: 'Logging', actions: [
      { label: 'Verify log integrity', fn: () => sendAction('verify_log_integrity') }
    ], keys: ['log_level','log_max_size_mb','log_backups','log_compress','log_rotate_on_start','log_integrity','log_fsync_seconds'] }
];

const HOTKEY_KEYS = new Set(['hotkey', 'toggle_hotkey', 'dashboard_hotkey']);
const PATH_KEYS = new Set(['ffmpeg_dir', 'work_dir', 'segment_dir', 'clip_dir']);
const COLOR_KEYS = new Set(['gui_accent_color', 'tray_icon_color', 'dashboard_bg_color', 'dashboard_accent_color', 'notifier_accent']);
const CODEC_COMBO_CAT = {
  video_encoder: 'video',
  audio_codec: 'audio',
  segment_format: 'segment',
  ring_format: 'ring'
};
const CODEC_PRESETS = {
  video_encoder: ['h264_nvenc','hevc_nvenc','av1_nvenc','h264_amf','hevc_amf','av1_amf','h264_qsv','hevc_qsv','av1_qsv','libx264','libx265','libsvtav1','libvpx-vp9','ffv1','utvideo','huffyuv'],
  audio_codec: ['aac','libopus','flac','alac','pcm_s16le','pcm_s24le','s302m','ac3','eac3','libmp3lame'],
  segment_format: ['mpegts','matroska','mp4','nut','mov','flv','avi'],
  ring_format: ['mpegts','matroska','nut','mp4']
};
let activeHelpKey = null;
let activeComboEl = null;

function logUi(msg) {
  sendAction('ui_log', { message: msg });
}

function closeComboPopup() {
  document.querySelectorAll('.combo-popup.open').forEach(p => p.remove());
  activeComboEl = null;
}

function openComboPopup(anchorWrap, items, currentVal, onPick) {
  closeComboPopup();
  const rect = anchorWrap.getBoundingClientRect();
  const pop = document.createElement('div');
  pop.className = 'combo-popup open';
  pop.style.left = Math.max(8, Math.min(rect.left, window.innerWidth - rect.width - 12)) + 'px';
  pop.style.width = Math.max(160, rect.width) + 'px';
  const spaceBelow = window.innerHeight - rect.bottom - 12;
  if (spaceBelow < 180 && rect.top > 200) {
    pop.style.bottom = (window.innerHeight - rect.top + 4) + 'px';
  } else {
    pop.style.top = (rect.bottom + 4) + 'px';
  }
  items.forEach(item => {
    const opt = document.createElement('div');
    const sVal = String(item);
    opt.className = 'combo-opt' + (sVal === String(currentVal) ? ' selected' : '');
    opt.textContent = sVal === '' ? '(default / auto)' : sVal;
    opt.onmousedown = (e) => {
      e.preventDefault();
      onPick(item);
      closeComboPopup();
    };
    pop.appendChild(opt);
  });
  document.body.appendChild(pop);
  activeComboEl = anchorWrap;
}

function closeFieldHelp() {
  const pop = document.getElementById('helpPopover');
  if (pop) pop.classList.remove('open');
  document.querySelectorAll('.help-dot.active').forEach(d => d.classList.remove('active'));
  activeHelpKey = null;
}

function toggleFieldHelp(key, ev) {
  if (ev) ev.stopPropagation();
  const pop = document.getElementById('helpPopover');
  if (activeHelpKey === key && pop.classList.contains('open')) {
    closeFieldHelp();
    return;
  }
  closeFieldHelp();
  const meta = state.schemaMap[key] || { key, label: key, type: 'str', help: 'No description available.' };
  activeHelpKey = key;
  const dot = ev && ev.currentTarget ? ev.currentTarget : document.querySelector(`.form-row[data-key="${key}"] .help-dot`);
  if (dot) dot.classList.add('active');

  document.getElementById('helpPopTitle').textContent = meta.label || key;
  document.getElementById('helpPopBody').textContent = meta.help || 'No description available.';
  const metaBits = [
    `<span class="help-pop-key">${esc(key)}</span>`,
    `<span>type: ${esc(meta.type || 'str')}</span>`,
    `<span>default: ${esc(meta.default === '' ? '(auto)' : String(meta.default))}</span>`
  ];
  if (meta.min !== null && meta.min !== undefined) metaBits.push(`<span>min: ${esc(meta.min)}</span>`);
  if (meta.max !== null && meta.max !== undefined) metaBits.push(`<span>max: ${esc(meta.max)}</span>`);
  if (state.restartKeys && state.restartKeys.has(key)) {
    metaBits.push(`<span class="help-pop-restart">⟳ restarts recording</span>`);
  }
  document.getElementById('helpPopMeta').innerHTML = metaBits.join('');

  const act = document.getElementById('helpPopActions');
  const cat = CODEC_COMBO_CAT[key] || (key === 'capture' ? 'capture' : null);
  if (cat) {
    act.style.display = 'flex';
    act.innerHTML = `<button class="btn btn-sm btn-accent" onclick="closeFieldHelp();toggleHelp(true,'${cat}')">Open ${cat.toUpperCase()} Reference Drawer →</button>`;
  } else {
    act.style.display = 'none';
    act.innerHTML = '';
  }

  pop.classList.add('open');
  const pr = pop.getBoundingClientRect();
  let x = 80, y = 90;
  if (dot) {
    const dr = dot.getBoundingClientRect();
    x = dr.right + 10;
    y = dr.top - 10;
    if (x + pr.width > window.innerWidth - 14) x = Math.max(14, dr.left - pr.width - 10);
    if (y + pr.height > window.innerHeight - 60) y = Math.max(66, window.innerHeight - pr.height - 60);
  }
  pop.style.left = x + 'px';
  pop.style.top = y + 'px';
  logUi(`opened ? help popover for setting '${key}'`);
}

function esc(s) {
  return String(s ?? '').replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;').replace(/"/g,'&quot;');
}

function setStatus(msg, isErr = false) {
  const el = document.getElementById('statusMsg');
  el.textContent = msg;
  el.style.color = isErr ? '#ff003c' : '#00f0ff';
}

function applyTheme() {
  const accent = state.cfg.gui_accent_color || '#fcee0a';
  const cyan = state.cfg.dashboard_accent_color || '#00f0ff';
  document.documentElement.style.setProperty('--accent', accent);
  document.documentElement.style.setProperty('--cyan', cyan);
  document.body.classList.toggle('scanlines', state.cfg.gfx_scanlines !== false);
  document.body.classList.toggle('chroma', state.cfg.gfx_chromatic_aberration !== false);
}

function markDirty() {
  state.dirty = JSON.stringify(state.cfg) !== JSON.stringify(state.savedCfg);
  const btn = document.getElementById('btnSaveSettings');
  btn.textContent = state.dirty ? 'Save settings *' : 'Save settings';
  applyTheme();
}

function setVal(key, val) {
  state.cfg[key] = val;
  markDirty();
}

function buildFieldRow(key) {
  const meta = state.schemaMap[key] || { key, label: key, type: 'str', help: '' };
  const val = state.cfg[key] !== undefined ? state.cfg[key] : meta.default;
  const row = document.createElement('div');
  row.className = 'form-row';
  row.dataset.key = key;

  const lbl = document.createElement('label');
  lbl.className = 'form-label';
  const lblText = document.createElement('span');
  lblText.textContent = meta.label || key;
  const dot = document.createElement('button');
  dot.type = 'button';
  dot.className = 'help-dot';
  dot.textContent = '?';
  dot.title = 'Click for detailed help on ' + (meta.label || key);
  dot.onclick = (e) => toggleFieldHelp(key, e);
  lbl.appendChild(lblText);
  lbl.appendChild(dot);
  row.appendChild(lbl);

  const ctrl = document.createElement('div');
  const codecCat = CODEC_COMBO_CAT[key] || null;
  const presets = CODEC_PRESETS[key] || meta.presets || (key === 'audio_device' ? ['', ...state.audioDevices] : null);

  if (meta.type === 'bool') {
    ctrl.innerHTML = `<label class="toggle-wrap"><input type="checkbox" class="toggle-switch" ${val ? 'checked' : ''}><span class="toggle-text">${val ? 'Enabled' : 'Disabled'}</span></label>`;
    const inp = ctrl.querySelector('input');
    const txt = ctrl.querySelector('.toggle-text');
    inp.onchange = () => {
      txt.textContent = inp.checked ? 'Enabled' : 'Disabled';
      setVal(key, inp.checked);
      logUi(`toggled ${key}=${inp.checked}`);
    };
  } else if (COLOR_KEYS.has(key)) {
    const hex = typeof val === 'string' && /^#[0-9a-fA-F]{6}$/.test(val) ? val : '#fcee0a';
    ctrl.innerHTML = `<div class="input-group"><input type="color" class="color-swatch" value="${hex}"><input type="text" value="${esc(hex)}" maxlength="7"></div>`;
    const sw = ctrl.querySelector('input[type="color"]');
    const tx = ctrl.querySelector('input[type="text"]');
    sw.oninput = () => { tx.value = sw.value; setVal(key, sw.value); };
    tx.oninput = () => { if (/^#[0-9a-fA-F]{6}$/.test(tx.value)) { sw.value = tx.value; setVal(key, tx.value); } };
  } else if (HOTKEY_KEYS.has(key)) {
    ctrl.innerHTML = `<div class="input-group"><input type="text" class="hk-input" value="${esc(val)}" readonly><button type="button" class="btn btn-sm btn-ghost">Record</button></div>`;
    const inp = ctrl.querySelector('input');
    const btn = ctrl.querySelector('button');
    let listening = false;
    btn.onclick = () => {
      listening = !listening;
      inp.classList.toggle('recording', listening);
      btn.textContent = listening ? 'Press keys…' : 'Record';
      if (listening) inp.focus();
    };
    inp.onkeydown = (e) => {
      if (!listening) return;
      e.preventDefault();
      if (['Control','Shift','Alt','Meta'].includes(e.key)) return;
      const parts = [];
      if (e.ctrlKey) parts.push('ctrl');
      if (e.shiftKey) parts.push('shift');
      if (e.altKey) parts.push('alt');
      parts.push(e.key.toLowerCase());
      const combo = parts.join('+');
      inp.value = combo;
      setVal(key, combo);
      logUi(`recorded hotkey ${key}=${combo}`);
      listening = false;
      inp.classList.remove('recording');
      btn.textContent = 'Record';
    };
  } else if (PATH_KEYS.has(key)) {
    ctrl.innerHTML = `<div class="input-group"><input type="text" value="${esc(val)}" placeholder="Automatic default"><button type="button" class="btn btn-sm btn-ghost">Browse…</button></div>`;
    const inp = ctrl.querySelector('input');
    inp.onchange = () => setVal(key, inp.value);
    ctrl.querySelector('button').onclick = () => sendAction('pick_folder', { key, current: inp.value });
  } else if (codecCat || (presets && presets.length > 0 && (!meta.choices || meta.choices.length === 0))) {
    // True Cyberpunk EditableParamCombo / CodecCombo (simultaneous text edit + visible dropdown menu!)
    const grp = document.createElement('div');
    grp.className = 'input-group';
    const wrap = document.createElement('div');
    wrap.className = 'combo-wrap';
    const inp = document.createElement('input');
    inp.type = 'text';
    inp.value = val !== undefined && val !== null ? String(val) : '';
    const arrow = document.createElement('button');
    arrow.type = 'button';
    arrow.className = 'combo-arrow';
    arrow.textContent = '▾';
    arrow.title = 'Show presets dropdown';

    const commit = (raw) => {
      let v = raw;
      if (meta.type === 'int') { const n = parseInt(v, 10); if (!isNaN(n)) v = n; }
      else if (meta.type === 'float') { const n = parseFloat(v); if (!isNaN(n)) v = n; }
      setVal(key, v);
      logUi(`changed ${key}=${v}`);
    };
    inp.onchange = () => commit(inp.value);
    const listItems = presets && presets.length ? presets : (meta.choices || []);
    arrow.onclick = (e) => {
      e.stopPropagation();
      if (activeComboEl === wrap) { closeComboPopup(); return; }
      openComboPopup(wrap, listItems, inp.value, (picked) => {
        inp.value = String(picked);
        commit(picked);
      });
    };
    wrap.appendChild(inp);
    wrap.appendChild(arrow);
    grp.appendChild(wrap);

    if (codecCat) {
      const btnTest = document.createElement('button');
      btnTest.type = 'button';
      btnTest.className = 'btn btn-sm';
      btnTest.textContent = 'Test';
      btnTest.title = `Test ${codecCat} codec/container in-process`;
      btnTest.onclick = () => {
        setStatus(`Testing ${codecCat} (${inp.value}) in-process…`);
        sendAction('test_codecs', { cfg: state.cfg });
      };
      const btnHelp = document.createElement('button');
      btnHelp.type = 'button';
      btnHelp.className = 'btn btn-sm btn-ghost';
      btnHelp.textContent = '?';
      btnHelp.title = `Open ${codecCat} reference drawer`;
      btnHelp.onclick = () => toggleHelp(true, codecCat);
      grp.appendChild(btnTest);
      grp.appendChild(btnHelp);
    }
    ctrl.appendChild(grp);
  } else if (meta.choices && Array.isArray(meta.choices) && meta.choices.length > 0) {
    const sel = document.createElement('select');
    meta.choices.forEach(c => {
      const opt = document.createElement('option');
      opt.value = String(c); opt.textContent = String(c);
      if (String(c) === String(val)) opt.selected = true;
      sel.appendChild(opt);
    });
    sel.onchange = () => {
      const v = meta.type === 'int' ? parseInt(sel.value, 10) : (meta.type === 'float' ? parseFloat(sel.value) : sel.value);
      setVal(key, v);
      logUi(`selected ${key}=${v}`);
    };
    ctrl.appendChild(sel);
  } else {
    const itype = (meta.type === 'int' || meta.type === 'float') ? 'number' : 'text';
    const step = meta.type === 'float' ? '0.1' : '1';
    ctrl.innerHTML = `<input type="${itype}" ${itype==='number'?`step="${step}"`:''} value="${esc(val)}">`;
    const inp = ctrl.querySelector('input');
    inp.onchange = () => {
      let v = inp.value;
      if (meta.type === 'int') { const n = parseInt(v, 10); if (!isNaN(n)) v = n; }
      else if (meta.type === 'float') { const n = parseFloat(v); if (!isNaN(n)) v = n; }
      setVal(key, v);
      logUi(`edited ${key}=${v}`);
    };
  }
  row.appendChild(ctrl);
  return row;
}

function renderCard(group) {
  const card = document.createElement('div');
  card.className = 'hud-card';
  const head = document.createElement('div');
  head.className = 'card-head';
  head.innerHTML = `<span class="card-title">${esc(group.title)}</span>`;
  const actWrap = document.createElement('div');
  actWrap.className = 'card-actions';
  (group.actions || []).forEach(a => {
    const b = document.createElement('button');
    b.className = 'btn btn-sm'; b.textContent = a.label; b.onclick = a.fn;
    actWrap.appendChild(b);
  });
  head.appendChild(actWrap);
  card.appendChild(head);

  const body = document.createElement('div');
  body.className = 'card-body';
  group.keys.forEach(k => body.appendChild(buildFieldRow(k)));
  card.appendChild(body);
  return card;
}

function renderCommandsCard() {
  const card = document.createElement('div');
  card.className = 'hud-card card-full';
  card.innerHTML = `
    <div class="card-head">
      <span class="card-title">FFmpeg commands</span>
      <div class="card-actions">
        <button class="btn btn-sm" onclick="validateCmd('record')">Validate &amp; Apply Record</button>
        <button class="btn btn-sm btn-ghost" onclick="resetCmd('record')">Reset Record</button>
        <button class="btn btn-sm" onclick="validateCmd('save')">Validate &amp; Apply Save</button>
        <button class="btn btn-sm btn-ghost" onclick="resetCmd('save')">Reset Save</button>
      </div>
    </div>
    <div class="card-body">
      <div id="cmdWarnBox" class="warn-banner" style="display:none"></div>
      <div class="cmd-block">
        <div class="cmd-head"><span class="cmd-title">1. Recording command (live rolling buffer)</span></div>
        <textarea id="recCmdArea" class="cmd-area" spellcheck="false"></textarea>
      </div>
      <div class="cmd-block" style="margin-bottom:0">
        <div class="cmd-head"><span class="cmd-title">2. Save command (clip export)</span></div>
        <textarea id="saveCmdArea" class="cmd-area" spellcheck="false"></textarea>
      </div>
    </div>`;
  return card;
}

function renderProfilesCard() {
  const card = document.createElement('div');
  card.className = 'hud-card card-full';
  const head = document.createElement('div');
  head.className = 'card-head';
  head.innerHTML = `<span class="card-title">Process Profiling &amp; Per-Game Colors</span>
    <div class="card-actions"><button class="btn btn-sm btn-accent" onclick="addProfileRow()">+ Add Profile</button></div>`;
  card.appendChild(head);

  const body = document.createElement('div');
  body.className = 'card-body';
  ['auto_mode','auto_processes','auto_start_delay','auto_stop_delay','auto_poll_interval'].forEach(k => body.appendChild(buildFieldRow(k)));
  const tblWrap = document.createElement('div');
  tblWrap.id = 'profilesTableWrap';
  tblWrap.style.overflowX = 'auto';
  body.appendChild(tblWrap);
  card.appendChild(body);
  return card;
}

function renderProfilesTable() {
  const wrap = document.getElementById('profilesTableWrap');
  if (!wrap) return;
  let profs = [];
  try { profs = JSON.parse(state.cfg.process_profiles || '[]'); } catch { profs = []; }
  if (!Array.isArray(profs)) profs = [];

  let html = `<table class="prof-table"><thead><tr>
    <th>Process (.exe)</th><th>Auto-Rec</th><th>Buf (s)</th><th>Clip (s)</th>
    <th>GUI Accent</th><th>Dash BG</th><th>Dash Accent</th><th>Toast</th><th>Tray</th><th></th>
  </tr></thead><tbody>`;
  profs.forEach((p, i) => {
    html += `<tr>
      <td><input type="text" value="${esc(p.process||'')}" onchange="updProf(${i},'process',this.value)"></td>
      <td style="text-align:center"><input type="checkbox" ${p.auto_record!==false?'checked':''} onchange="updProf(${i},'auto_record',this.checked)"></td>
      <td><input type="number" style="width:68px" value="${p.buffer_seconds||300}" onchange="updProf(${i},'buffer_seconds',+this.value)"></td>
      <td><input type="number" style="width:62px" value="${p.clip_seconds||60}" onchange="updProf(${i},'clip_seconds',+this.value)"></td>
      <td><input type="color" class="color-swatch" value="${p.gui_accent_color||'#fcee0a'}" onchange="updProf(${i},'gui_accent_color',this.value)"></td>
      <td><input type="color" class="color-swatch" value="${p.dashboard_bg_color||'#0a0b10'}" onchange="updProf(${i},'dashboard_bg_color',this.value)"></td>
      <td><input type="color" class="color-swatch" value="${p.dashboard_accent_color||'#00f0ff'}" onchange="updProf(${i},'dashboard_accent_color',this.value)"></td>
      <td><input type="color" class="color-swatch" value="${p.notifier_accent||'#fcee0a'}" onchange="updProf(${i},'notifier_accent',this.value)"></td>
      <td><input type="color" class="color-swatch" value="${p.tray_icon_color||'#ff003c'}" onchange="updProf(${i},'tray_icon_color',this.value)"></td>
      <td><button class="btn btn-sm btn-danger" onclick="delProf(${i})">✕</button></td>
    </tr>`;
  });
  html += '</tbody></table>';
  wrap.innerHTML = html;
}

function updProf(idx, field, val) {
  let profs = [];
  try { profs = JSON.parse(state.cfg.process_profiles || '[]'); } catch { profs = []; }
  if (profs[idx]) { profs[idx][field] = val; setVal('process_profiles', JSON.stringify(profs)); }
}
function addProfileRow() {
  let profs = [];
  try { profs = JSON.parse(state.cfg.process_profiles || '[]'); } catch { profs = []; }
  profs.push({ process: 'game.exe', auto_record: true, buffer_seconds: 300, clip_seconds: 60,
    gui_accent_color: '#fcee0a', dashboard_bg_color: '#0a0b10', dashboard_accent_color: '#00f0ff',
    notifier_accent: '#fcee0a', tray_icon_color: '#ff003c' });
  setVal('process_profiles', JSON.stringify(profs));
  renderProfilesTable();
}
function delProf(idx) {
  let profs = [];
  try { profs = JSON.parse(state.cfg.process_profiles || '[]'); } catch { profs = []; }
  profs.splice(idx, 1);
  setVal('process_profiles', JSON.stringify(profs));
  renderProfilesTable();
}

function renderAllForms() {
  const mg = document.getElementById('mediaGrid');
  mg.innerHTML = '';
  MEDIA_GROUPS.forEach(g => mg.appendChild(renderCard(g)));
  mg.appendChild(renderCommandsCard());
  document.getElementById('recCmdArea').value = state.cfg.record_cmd_override || state.recordCmd || '';
  document.getElementById('saveCmdArea').value = state.cfg.save_cmd_override || state.saveCmd || '';
  updateWarningsBox(state.warnings);

  const sg = document.getElementById('systemGrid');
  sg.innerHTML = '';
  SYSTEM_GROUPS.slice(0, 8).forEach(g => sg.appendChild(renderCard(g)));
  sg.appendChild(renderProfilesCard());
  SYSTEM_GROUPS.slice(8).forEach(g => sg.appendChild(renderCard(g)));
  renderProfilesTable();
}

function updateWarningsBox(warns) {
  const box = document.getElementById('cmdWarnBox');
  if (!box) return;
  if (warns && warns.length) {
    box.style.display = 'block';
    box.textContent = '⚠ Compatibility notice: ' + warns.join(' • ');
  } else {
    box.style.display = 'none';
  }
}

function validateCmd(kind) {
  const area = document.getElementById(kind === 'record' ? 'recCmdArea' : 'saveCmdArea');
  sendAction('validate_cmd', { kind, cmd: area.value, cfg: state.cfg });
}
function resetCmd(kind) {
  setVal(kind === 'record' ? 'record_cmd_override' : 'save_cmd_override', '');
  document.getElementById(kind === 'record' ? 'recCmdArea' : 'saveCmdArea').value = kind === 'record' ? state.recordCmd : state.saveCmd;
  setStatus(`Reset ${kind} command override to automatic.`);
}

// Tabs & Help Drawer
function switchTab(id) {
  document.querySelectorAll('.tab-btn').forEach(b => b.classList.toggle('active', b.dataset.tab === id));
  document.querySelectorAll('.tab-pane').forEach(p => p.classList.toggle('active', p.id === 'tab-' + id));
  if (id === 'logs') applyLogFilter();
}

function toggleHelp(force, cat) {
  const d = document.getElementById('helpDrawer');
  const open = force !== undefined ? force : !d.classList.contains('open');
  d.classList.toggle('open', open);
  if (cat) state.helpCat = cat;
  if (open) renderHelpList();
}

function renderHelpList() {
  const cats = [
    ['video', 'Video (17)'], ['audio', 'Audio (14)'],
    ['segment', 'Segment (11)'], ['ring', 'Ring (4)'], ['capture', 'Capture (4)']
  ];
  const cw = document.getElementById('helpCats');
  cw.innerHTML = cats.map(([k, lbl]) =>
    `<button class="btn btn-sm ${state.helpCat===k?'btn-accent':'btn-ghost'}" onclick="state.helpCat='${k}';renderHelpList()">${lbl}</button>`
  ).join('');
  const q = (document.getElementById('helpSearch').value || '').toLowerCase();
  const raw = state.helpdata[state.helpCat] || {};
  const entries = Array.isArray(raw) ? raw.map((v, i) => [v.name || String(i), v]) : Object.entries(raw);
  const list = document.getElementById('helpList');
  list.innerHTML = entries.filter(([k, v]) => !q || (k + ' ' + JSON.stringify(v)).toLowerCase().includes(q)).map(([k, v]) => {
    const arr = Array.isArray(v) ? v : [v.title||'', v.summary||v.desc||'', '', '', ''];
    return `<div class="help-item">
      <div class="help-item-head">
        <span class="help-code">${esc(k)}</span>
        <span class="help-badge">${esc(arr[0] || state.helpCat)}</span>
      </div>
      <div class="help-desc"><b>${esc(arr[1] || '')}</b>${arr[2] ? ' — <i>Best for:</i> ' + esc(arr[2]) : ''}</div>
      ${arr[3] ? `<div class="help-desc" style="margin-top:4px;color:#8899b0;font-size:11.2px">${esc(arr[3])}</div>` : ''}
      ${arr[4] ? `<div style="margin-top:5px;padding:4px 6px;border-radius:4px;background:#07080d;font-family:Consolas,monospace;font-size:10.8px;color:#00f0ff;word-break:break-all">${esc(arr[4])}</div>` : ''}
    </div>`;
  }).join('');
}

// Logs & Console
function toggleMenu(id) {
  document.querySelectorAll('.dropdown-menu').forEach(m => { if (m.id !== id) m.classList.remove('open'); });
  document.getElementById(id).classList.toggle('open');
}
document.addEventListener('click', (e) => {
  if (!e.target.closest('.dropdown-wrap')) {
    document.querySelectorAll('.dropdown-menu').forEach(m => m.classList.remove('open'));
  }
  if (!e.target.closest('.help-popover') && !e.target.closest('.help-dot')) {
    closeFieldHelp();
  }
  if (!e.target.closest('.combo-wrap') && !e.target.closest('.combo-popup')) {
    closeComboPopup();
  }
});

function getChecked(cls) {
  return [...document.querySelectorAll('.' + cls + ':checked')].map(c => c.value);
}
function updateExpLabel() {
  const lvls = getChecked('exp-lvl').map(l => l === 'WARNING' ? 'WARN' : l);
  document.getElementById('exportLabel').textContent = lvls.length ? lvls.join(', ') : 'None';
}
function openArchiveModal() { document.getElementById('archiveModal').classList.add('open'); }
function closeArchiveModal() { document.getElementById('archiveModal').classList.remove('open'); }

function doExportLogs() {
  const levels = getChecked('exp-lvl');
  const m = (document.querySelector('input[name="archMode"]:checked') || {}).value || 'ind_zip';
  const mode = m === 'acc_zip' ? 'Accumulated' : 'Individual';
  const do_archive = m !== 'ind_dir';
  sendAction('export_logs', { levels, mode, do_archive });
}

function applyLogFilter() {
  const allowed = new Set(getChecked('flt-lvl'));
  const fl = [...allowed].map(l => l === 'WARNING' ? 'WARN' : l);
  document.getElementById('filterLabel').textContent = fl.length ? fl.join(', ') : 'None';
  const q = (document.getElementById('logSearch').value || '').toLowerCase();
  const box = document.getElementById('logConsole');
  const frag = document.createDocumentFragment();
  let shown = 0;
  for (const e of state.logs) {
    if (!allowed.has(e.level)) continue;
    if (q && !(e.line || '').toLowerCase().includes(q)) continue;
    const div = document.createElement('div');
    div.className = 'log-line lvl-' + e.level;
    div.textContent = e.line;
    frag.appendChild(div);
    shown++;
  }
  box.innerHTML = '';
  box.appendChild(frag);
  document.getElementById('logCountBadge').textContent = String(state.logs.length);
  if (document.getElementById('logAutoScroll').checked) box.scrollTop = box.scrollHeight;
}

function clearLogView() {
  state.logs = [];
  applyLogFilter();
  setStatus('Cleared console view (disk log file untouched).');
}
function copyVisibleLogs() {
  const text = document.getElementById('logConsole').innerText;
  if (navigator.clipboard) navigator.clipboard.writeText(text);
  setStatus('Copied visible log lines to clipboard.');
}

function saveSettings() {
  sendAction('save_settings', { cfg: state.cfg });
}
function revertSettings() {
  state.cfg = JSON.parse(JSON.stringify(state.savedCfg));
  markDirty();
  renderAllForms();
  setStatus('Reverted unsaved changes.');
}
function scrollToInvalid() {
  const el = document.querySelector('.invalid');
  if (el) el.scrollIntoView({ behavior: 'smooth', block: 'center' });
}

// Handle Native C++ IPC Messages
function handleHostMessage(msg) {
  if (!msg || !msg.type) return;
  if (msg.type === 'init') {
    state.cfg = msg.cfg || {};
    state.savedCfg = JSON.parse(JSON.stringify(state.cfg));
    state.schemaMap = {};
    ((msg.schema && msg.schema.settings) || []).forEach(s => { state.schemaMap[s.key] = s; });
    state.restartKeys = new Set((msg.schema && msg.schema.restart_keys) || []);
    state.helpdata = msg.helpdata || state.helpdata;
    state.audioDevices = (msg.audio_devices && msg.audio_devices.devices) || [];
    state.paths = msg.paths || {};
    state.recordCmd = msg.record_cmd || '';
    state.saveCmd = msg.save_cmd || '';
    state.warnings = msg.warnings || [];
    applyTheme();
    renderAllForms();
    updateTelemetry(msg.status, msg.telemetry, msg.log_status);
  } else if (msg.type === 'poll') {
    updateTelemetry(msg.status, msg.telemetry, msg.log_status);
    if (msg.log_status && msg.log_status.generation !== state.logGen) {
      state.logGen = msg.log_status.generation;
      state.logs = [];
      state.seenSeqs = new Set();
      state.lastSeq = 0;
    }
    if (!state.seenSeqs) state.seenSeqs = new Set();
    if (msg.logs && msg.logs.length) {
      for (const e of msg.logs) {
        if (state.seenSeqs.has(e.seq)) continue;
        state.seenSeqs.add(e.seq);
        state.logs.push(e);
        if (e.seq > state.lastSeq) state.lastSeq = e.seq;
      }
      if (state.logs.length > 8000) state.logs.splice(0, state.logs.length - 8000);
      applyLogFilter();
    }
  } else if (msg.type === 'saved') {
    if (msg.ok) {
      state.cfg = msg.cfg;
      state.savedCfg = JSON.parse(JSON.stringify(msg.cfg));
      state.recordCmd = msg.record_cmd || state.recordCmd;
      state.saveCmd = msg.save_cmd || state.saveCmd;
      state.warnings = msg.warnings || [];
      markDirty();
      if (document.getElementById('recCmdArea')) document.getElementById('recCmdArea').value = state.cfg.record_cmd_override || state.recordCmd;
      if (document.getElementById('saveCmdArea')) document.getElementById('saveCmdArea').value = state.cfg.save_cmd_override || state.saveCmd;
      updateWarningsBox(state.warnings);
      document.getElementById('btnFix').style.display = 'none';
      setStatus(msg.message || 'Settings saved and applied.');
    } else {
      document.getElementById('btnFix').style.display = 'inline-flex';
      setStatus('Validation error: ' + (msg.error || 'Check highlighted fields'), true);
    }
  } else if (msg.type === 'folder_picked' && msg.key && msg.path) {
    setVal(msg.key, msg.path);
    const row = document.querySelector(`.form-row[data-key="${msg.key}"] input`);
    if (row) row.value = msg.path;
  } else if (msg.type === 'cmd_validated') {
    const area = document.getElementById(msg.kind === 'record' ? 'recCmdArea' : 'saveCmdArea');
    if (area && msg.sanitized_cmd) area.value = msg.sanitized_cmd;
    setVal(msg.kind === 'record' ? 'record_cmd_override' : 'save_cmd_override', msg.sanitized_cmd || '');
    setStatus(msg.message || 'Command validated.', !msg.ok);
  } else if (msg.type === 'toast') {
    setStatus(msg.message || '', !!msg.error);
  } else if (msg.type === 'switch_tab') {
    switchTab(msg.tab);
  } else if (msg.type === 'toggle_help') {
    toggleHelp(msg.open, msg.cat);
  } else if (msg.type === 'scroll_test') {
    const pane = document.querySelector('.tab-pane.active');
    if (pane) pane.scrollTop = msg.y || 0;
  } else if (msg.type === 'open_field_help' && msg.key) {
    toggleFieldHelp(msg.key, null);
  }
}

function updateTelemetry(st, tel, lst) {
  if (st) {
    const s = st.state || 'off';
    const pill = document.getElementById('statePill');
    pill.className = 'state-pill ' + (s === 'recording' ? 'recording' : (s === 'starting' ? 'starting' : (s === 'waiting' ? 'waiting' : '')));
    document.getElementById('stateText').textContent = s === 'off' ? 'STOPPED' : s.toUpperCase();
    const btn = document.getElementById('btnToggleRec');
    btn.textContent = st.running ? 'Turn Off' : 'Turn On';
    btn.className = 'btn ' + (st.running ? 'btn-danger' : 'btn-emerald');
    const ss = st.stats || {};
    document.getElementById('telFps').textContent = Number(ss.fps || 0).toFixed(1);
    document.getElementById('telBuf').textContent = `${Number(ss.buffer_s || 0).toFixed(1)}s / ${state.cfg.buffer_seconds || 300}s`;
    document.getElementById('telBr').textContent = ss.bitrate || '0kbits/s';
    document.getElementById('telSpd').textContent = ss.speed || '0.0x';
  }
  if (tel) {
    document.getElementById('telRam').textContent = `${Number(tel.ram_mb || 0).toFixed(1)} MB`;
    document.getElementById('telFree').textContent = `${tel.free_mb || 0} MB`;
    const pp = document.getElementById('profilePill');
    if (tel.active_profile) { pp.style.display = 'inline-block'; pp.textContent = 'PROFILE: ' + tel.active_profile; }
    else { pp.style.display = 'none'; }
  }
  if (lst && lst.counts) {
    const c = lst.counts;
    document.getElementById('logLevelCounts').textContent =
      `Level: ${lst.level || 'INFO'} | TRACE: ${c.TRACE||0} | INFO: ${c.INFO||0} | WARNING: ${c.WARNING||0} | ERROR: ${c.ERROR||0}`;
    document.getElementById('logFileMeta').textContent = lst.path || 'logs/wcpp23_log_*.log';
  }
}

if (hasWV) {
  window.chrome.webview.addEventListener('message', (e) => handleHostMessage(e.data));
}

// Keyboard shortcuts
document.addEventListener('keydown', (e) => {
  if (e.ctrlKey && e.key === '1') { e.preventDefault(); switchTab('media'); }
  else if (e.ctrlKey && e.key === '2') { e.preventDefault(); switchTab('system'); }
  else if (e.ctrlKey && e.key === '3') { e.preventDefault(); switchTab('logs'); }
  else if (e.ctrlKey && e.key.toLowerCase() === 's') { e.preventDefault(); saveSettings(); }
  else if (e.key === 'F1') { e.preventDefault(); toggleHelp(); }
  else if (e.key === 'Escape') { closeFieldHelp(); closeComboPopup(); }
});

// Boot
window.addEventListener('DOMContentLoaded', () => {
  sendAction('init');
  setInterval(() => sendAction('poll', { after_seq: state.lastSeq }), 450);
});
</script>
</body>
</html>
)WIR_HTML";

} // namespace wir
