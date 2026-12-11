#pragma once
/**
 * Complete Embedded Cyberpunk 2077 2.5D HUD Frontend (HTML5 + CSS3 + JS).
 * 100% 1:1 parity with pyir_gui.py + pyir_widgets.py + pyir_overlays.py (Dashboard):
 *  - Exact Cyberpunk 2077 2.5D HUD palette (#0a0b10, #11131c, #00f0ff, #fcee0a, #ff003c)
 *  - Dynamic live theme/accent/contour/CRT scanlines/chromatic aberration/2.5D HUD tilt
 *  - All 16 GUI groups & all 140 settings organized into Media Metrics, System Settings,
 *    Logs and Console, and full-screen Dashboard Overlay (Universal Video Player)
 *  - Container/Codec hard compatibility greying-out + FFmpeg Command Editors with CLI auto-reversion
 *  - Searchable Help Reference Drawer (all 50 video/audio/segment/ring/capture notes)
 *  - Process Profile Manager (per-game buffer/clip/colors)
 *  - LogTab with independent Checkbox View Filter + Export Popup (Individual/Accumulated + glowing [A] Archive)
 */

#include <string_view>

namespace wir {

inline constexpr std::string_view UI_INDEX_HTML = R"WIR_HTML(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8" />
<meta name="viewport" content="width=device-width, initial-scale=1.0" />
<title>Instant Replay 4.0 — C++23 Cyberpunk 2077 2.5D HUD</title>
<style>
:root {
  --bg: #0a0b10;
  --panel: #11131c;
  --panel2: #171a26;
  --border: #00f0ff;
  --accent: #fcee0a;
  --text: #f2f5fa;
  --muted: #8899b0;
  --ok: #00f0ff;
  --warn: #fcee0a;
  --err: #ff003c;
  --dash-bg: #0a0b10;
  --dash-accent: #00f0ff;
  --hud-tilt: 0deg;
}
* { box-sizing: border-box; }
html, body {
  margin: 0; padding: 0; height: 100%; background: var(--bg); color: var(--text);
  font-family: "Segoe UI", system-ui, -apple-system, sans-serif; font-size: 13px;
  overflow: hidden;
}
body.scanlines::after {
  content: ""; pointer-events: none; position: fixed; inset: 0; z-index: 9999;
  background: repeating-linear-gradient(0deg, rgba(0,240,255,0.03) 0px, rgba(0,240,255,0.03) 1px, transparent 1px, transparent 3px);
}
body.chroma .brand-title {
  text-shadow: -1.5px 0 rgba(255,0,60,0.85), 1.5px 0 rgba(0,240,255,0.85);
}
.app-shell {
  display: flex; flex-direction: column; height: 100vh; padding: 10px 12px 8px 12px; gap: 8px;
}
.hud-header {
  background: var(--panel); border: 1px solid var(--border); border-radius: 10px;
  padding: 10px 14px; display: flex; flex-direction: column; gap: 6px;
  box-shadow: 0 0 18px rgba(0,240,255,0.12);
}
.hdr-row { display: flex; align-items: center; gap: 10px; flex-wrap: wrap; }
.brand-title { font-size: 19px; font-weight: 800; color: #fff; letter-spacing: 0.4px; }
.badge-cpp {
  font-size: 11px; font-weight: 800; padding: 2px 8px; border-radius: 999px;
  background: rgba(252,238,10,0.14); border: 1px solid var(--accent); color: var(--accent);
}
.state-pill {
  padding: 3px 11px; border-radius: 999px; font-size: 11px; font-weight: 800;
  background: #4a5062; color: #fff; letter-spacing: 0.5px;
}
.state-pill.recording { background: var(--err); box-shadow: 0 0 10px rgba(255,0,60,0.55); }
.state-pill.starting { background: #3d6fe0; }
.state-pill.waiting, .state-pill.recovering { background: #b9822d; }
.state-pill.error { background: #a83242; }
.hdr-spacer { flex: 1; }
.live-line { color: var(--muted); font-size: 12px; font-variant-numeric: tabular-nums; }

button {
  background: #262b38; color: var(--text); border: 1px solid #363c4e; border-radius: 6px;
  padding: 6px 12px; font-weight: 600; font-size: 12.5px; cursor: pointer; transition: 0.14s;
}
button:hover:not(:disabled) { background: #313850; border-color: var(--border); }
button:disabled { opacity: 0.45; cursor: not-allowed; }
button.primary { background: #3569dc; border-color: #4f82f5; color: #fff; font-weight: 700; }
button.primary:hover:not(:disabled) { background: #4478ee; }
button.accent { background: var(--accent); color: #0a0b10; border-color: var(--accent); font-weight: 800; }
button.danger { background: #9c3140; border-color: #c0475a; color: #fff; font-weight: 700; }
button.help-btn {
  width: 24px; height: 24px; padding: 0; border-radius: 12px; background: #2a3144;
  border: 1px solid #4f82f5; color: #cfe0ff; font-weight: 800; flex-shrink: 0;
}
button.help-btn:hover { background: #3569dc; color: #fff; }

.tabs-bar { display: flex; gap: 4px; align-items: center; }
.tab-btn {
  background: #1d2129; color: var(--muted); border: 1px solid transparent;
  border-bottom: none; border-radius: 8px 8px 0 0; padding: 8px 18px; font-weight: 700;
}
.tab-btn.active {
  background: #2a3144; color: #fff; border-color: var(--border);
  box-shadow: inset 0 2px 0 var(--accent);
}
.tab-pane {
  flex: 1; background: var(--panel); border: 1px solid var(--border); border-radius: 0 8px 8px 8px;
  overflow-y: auto; padding: 12px; display: none;
}
.tab-pane.active { display: block; }

.masonry-grid {
  display: grid; grid-template-columns: repeat(auto-fit, minmax(460px, 1fr));
  gap: 14px; align-items: start;
}
.hud-group {
  background: var(--panel2); border: 1px solid var(--border); border-radius: 8px;
  padding: 12px 14px; display: flex; flex-direction: column; gap: 8px;
  box-shadow: 0 2px 12px rgba(0,0,0,0.35);
  transform: perspective(1200px) rotateY(var(--hud-tilt));
  transition: transform 0.2s ease, border-color 0.2s ease;
}
.hud-group-title {
  font-size: 13px; font-weight: 800; color: var(--accent); text-transform: uppercase;
  letter-spacing: 0.7px; border-bottom: 1px solid rgba(0,240,255,0.25); padding-bottom: 5px;
  display: flex; justify-content: space-between; align-items: center;
}
.form-row {
  display: grid; grid-template-columns: 185px 1fr; gap: 10px; align-items: center;
}
.form-label { text-align: right; color: #cdd6e6; font-size: 12.5px; }
.form-ctrl { display: flex; gap: 6px; align-items: center; width: 100%; }
input[type="text"], input[type="number"], select, textarea {
  width: 100%; background: #0d0f17; color: var(--text); border: 1px solid #30374c;
  border-radius: 6px; padding: 5px 8px; font-size: 12.5px; font-family: inherit;
}
input:focus, select:focus, textarea:focus { outline: none; border-color: var(--border); }
input:disabled, select:disabled { opacity: 0.45; cursor: not-allowed; }
select option:disabled { color: #555d70; background: #141720; }
input[type="color"] { width: 34px; height: 28px; border: 1px solid var(--border); background: none; padding: 0; border-radius: 4px; cursor: pointer; }
input[type="checkbox"] { width: 16px; height: 16px; accent-color: var(--border); cursor: pointer; }
.note-box {
  border-radius: 6px; padding: 8px 10px; font-size: 12px; line-height: 1.45;
}
.note-info { background: #1c2536; border: 1px solid #2f4366; color: #9cb7e8; }
.note-warn { background: #3a2f1a; border: 1px solid #6b5527; color: var(--warn); }
.note-muted { color: var(--muted); padding: 2px 4px; }

.cmd-box {
  background: #0b0d14; border: 1px solid #2b3348; border-radius: 8px; padding: 10px;
  display: flex; flex-direction: column; gap: 6px;
}
.cmd-text {
  font-family: Consolas, "Cascadia Mono", monospace; font-size: 11.5px; min-height: 76px;
  resize: vertical; color: #b9e6ff;
}

.savebar {
  background: var(--panel); border: 1px solid var(--border); border-radius: 10px;
  padding: 8px 14px; display: flex; align-items: center; gap: 10px;
}
.save-note { flex: 1; color: var(--muted); font-size: 12px; }

/* Logs Tab */
.log-toolbar { display: flex; gap: 8px; align-items: center; flex-wrap: wrap; margin-bottom: 8px; position: relative; }
.log-console {
  background: #080a0f; border: 1px solid #2a3144; border-radius: 8px; padding: 10px;
  height: calc(100vh - 285px); overflow-y: auto; font-family: Consolas, monospace; font-size: 12px;
  line-height: 1.45; white-space: pre-wrap; word-break: break-word;
}
.lv-TRACE { color: #7d8590; }
.lv-INFO { color: #d6dae3; }
.lv-WARNING { color: var(--warn); }
.lv-ERROR { color: var(--err); font-weight: 700; }

.popup-card {
  position: absolute; top: 38px; left: 0; z-index: 500; min-width: 320px;
  background: #0d0f17; border: 2px solid var(--border); border-radius: 8px; padding: 12px;
  box-shadow: 0 12px 30px rgba(0,0,0,0.75); display: none; flex-direction: column; gap: 8px;
}
.popup-card.open { display: flex; }
.archive-a-btn {
  min-width: 38px; height: 30px; font-weight: 900; font-size: 14px;
  background: #1b1f2c; color: #f2f5fa; border: 1px solid #4f82f5; border-radius: 6px;
}
.archive-a-btn.glow, .archive-a-btn.glow:hover {
  background: #fcee0a !important; color: #0a0b10 !important; border: 2px solid #00f0ff !important;
  box-shadow: 0 0 14px rgba(252,238,10,0.85);
}

/* Help Drawer */
.help-drawer {
  position: fixed; top: 56px; right: 16px; bottom: 56px; width: 640px; max-width: 92vw;
  background: #141722; border: 2px solid var(--border); border-radius: 12px; z-index: 800;
  display: none; flex-direction: column; padding: 14px; gap: 10px;
  box-shadow: 0 18px 50px rgba(0,0,0,0.85);
}
.help-drawer.open { display: flex; }
.help-body { flex: 1; overflow-y: auto; display: flex; flex-direction: column; gap: 10px; }
.help-item {
  background: #0d1018; border: 1px solid #2b3348; border-radius: 8px; padding: 10px;
}

/* Dashboard Overlay */
.dash-overlay {
  position: fixed; inset: 0; background: var(--dash-bg); z-index: 900;
  display: none; flex-direction: column; padding: 28px 42px 20px 42px; gap: 12px;
}
.dash-overlay.open { display: flex; }
.clip-grid {
  flex: 1; overflow-y: auto; display: grid;
  grid-template-columns: repeat(auto-fill, minmax(280px, 1fr)); gap: 14px; align-content: start;
}
.clip-card {
  background: #141824; border: 1px solid #2b344d; border-radius: 10px; padding: 10px;
  cursor: pointer; display: flex; flex-direction: column; gap: 6px; transition: 0.14s;
}
.clip-card:hover { border-color: var(--dash-accent); transform: translateY(-2px); }
.clip-thumb {
  width: 100%; aspect-ratio: 16/9; background: #0b0d12; border-radius: 6px;
  display: flex; align-items: center; justify-content: center; color: #3d4766; font-size: 28px;
  overflow: hidden;
}
.clip-thumb img { width: 100%; height: 100%; object-fit: cover; }
.player-wrap {
  flex: 1; display: none; flex-direction: column; gap: 10px; min-height: 0;
}
.player-wrap.active { display: flex; }
.player-video {
  flex: 1; width: 100%; max-height: 70vh; background: #000;
  border: 1px solid var(--dash-accent); border-radius: 8px;
}

/* Profile Manager Table */
.prof-table { width: 100%; border-collapse: collapse; font-size: 12px; }
.prof-table th, .prof-table td { border-bottom: 1px solid #262c3f; padding: 5px 6px; text-align: left; }
.prof-table th { color: var(--border); }
</style>
</head>
<body class="scanlines chroma">
<div class="app-shell">
  <div class="hud-header">
    <div class="hdr-row">
      <span class="brand-title">Instant Replay</span>
      <span class="badge-cpp">C++23 NATIVE</span>
      <span id="statePill" class="state-pill">OFF</span>
      <span class="hdr-spacer"></span>
      <button id="btnToggle" class="primary" onclick="toggleRecording()">Turn On</button>
      <button id="btnSaveClip" onclick="saveClipNow()">Save clip</button>
      <button id="btnDash" onclick="openDashboard()">Dashboard</button>
      <button id="btnTrimRam" onclick="trimMemoryNow()" title="Call Win32 EmptyWorkingSet">Trim RAM</button>
    </div>
    <div id="liveStats" class="live-line">Initializing C++23 engine...</div>
  </div>

  <div class="tabs-bar">
    <button class="tab-btn active" data-tab="media" onclick="switchTab('media')">Media Metrics</button>
    <button class="tab-btn" data-tab="system" onclick="switchTab('system')">System Settings</button>
    <button class="tab-btn" data-tab="logs" onclick="switchTab('logs')">Logs and Console</button>
    <span class="hdr-spacer"></span>
    <span id="ffVerBadge" class="live-line">FFmpeg: probing...</span>
  </div>

  <div id="tab-media" class="tab-pane active">
    <div id="mediaGrid" class="masonry-grid"></div>
  </div>

  <div id="tab-system" class="tab-pane">
    <div id="systemGrid" class="masonry-grid"></div>
  </div>

  <div id="tab-logs" class="tab-pane">
    <div class="log-toolbar">
      <div style="position:relative;">
        <button id="btnExportPopup" class="primary" onclick="togglePopup('exportPopup')">📤 Export (ERROR, WARN, INFO, TRACE) ▾</button>
        <div id="exportPopup" class="popup-card">
          <div style="color:var(--accent);font-weight:800;">Select Log Levels to Export (File / Zip Only)</div>
          <label><input type="checkbox" class="exp-lv" value="ERROR" checked onchange="updateExportLabel()"> ERROR — Critical failures &amp; crashes</label>
          <label><input type="checkbox" class="exp-lv" value="WARNING" checked onchange="updateExportLabel()"> WARNING — Dropped frames &amp; alerts</label>
          <label><input type="checkbox" class="exp-lv" value="INFO" checked onchange="updateExportLabel()"> INFO — State changes &amp; clip saves</label>
          <label><input type="checkbox" class="exp-lv" value="TRACE" checked onchange="updateExportLabel()"> TRACE — Full diagnostic stream</label>
          <div style="display:flex;gap:8px;align-items:center;margin-top:4px;">
            <button id="btnExpMode" onclick="toggleExpMode()">Individual</button>
            <span style="flex:1"></span>
            <button id="btnExpArchive" class="archive-a-btn" onclick="toggleExpArchive()" title="Toggle .zip Archive Export [A]">A</button>
            <button class="primary" onclick="runLogExport()">Export</button>
          </div>
        </div>
      </div>
      <div style="position:relative;">
        <button id="btnFilterPopup" onclick="togglePopup('filterPopup')">☑ Filter (ERROR, WARN, INFO, TRACE) ▾</button>
        <div id="filterPopup" class="popup-card">
          <div style="color:var(--border);font-weight:800;">Filter GUI Console Log Levels</div>
          <label><input type="checkbox" class="flt-lv" value="ERROR" checked onchange="onFilterChanged()"> ERROR — Critical failures &amp; crashes</label>
          <label><input type="checkbox" class="flt-lv" value="WARNING" checked onchange="onFilterChanged()"> WARNING — Dropped frames &amp; alerts</label>
          <label><input type="checkbox" class="flt-lv" value="INFO" checked onchange="onFilterChanged()"> INFO — State changes &amp; clip saves</label>
          <label><input type="checkbox" class="flt-lv" value="TRACE" checked onchange="onFilterChanged()"> TRACE — Full diagnostic stream</label>
          <div style="display:flex;gap:6px;margin-top:4px;">
            <button onclick="setFilterSubset(['ERROR','WARNING','INFO','TRACE'])">All Levels</button>
            <button onclick="setFilterSubset(['ERROR','WARNING','INFO'])">No Trace</button>
            <button onclick="setFilterSubset(['ERROR'])">Errors Only</button>
          </div>
        </div>
      </div>
      <input id="logSearch" type="text" placeholder="Search logs..." style="max-width:260px;" oninput="refreshLogs()" />
      <label style="display:flex;align-items:center;gap:4px;"><input id="logAutoScroll" type="checkbox" checked> Auto-scroll</label>
      <button onclick="clearLogView()">Clear view</button>
      <button onclick="verifyLogIntegrity()">Verify integrity</button>
    </div>
    <div id="logConsole" class="log-console"></div>
    <div id="logStatus" class="live-line" style="margin-top:6px;"></div>
  </div>

  <div id="savebar" class="savebar">
    <span id="saveNote" class="save-note">Settings loaded from pyir_config.json</span>
    <button id="btnRevert" onclick="revertSettings()" disabled>Revert</button>
    <button id="btnSave" class="primary" onclick="saveSettings()" disabled>Save settings</button>
  </div>
</div>

<!-- Help Reference Drawer -->
<div id="helpDrawer" class="help-drawer">
  <div style="display:flex;align-items:center;gap:8px;">
    <strong style="font-size:15px;color:var(--accent);">Codec, Container &amp; Capture Reference</strong>
    <span style="flex:1"></span>
    <button onclick="openHelp('video')">Video</button>
    <button onclick="openHelp('audio')">Audio</button>
    <button onclick="openHelp('segment')">Segment</button>
    <button onclick="openHelp('ring')">Ring</button>
    <button onclick="openHelp('capture')">Capture</button>
    <button class="danger" onclick="closeHelp()">✕</button>
  </div>
  <input id="helpSearch" type="text" placeholder="Filter reference..." oninput="renderHelpList()" />
  <div id="helpBody" class="help-body"></div>
</div>

<!-- Dashboard Overlay (Universal Video Player) -->
<div id="dashOverlay" class="dash-overlay">
  <div style="display:flex;align-items:center;gap:12px;">
    <span style="font-size:24px;font-weight:800;color:#fff;">Clips Dashboard</span>
    <span id="dashCount" class="live-line">0 clip(s)</span>
    <span style="flex:1"></span>
    <input id="dashSearch" type="text" placeholder="Search clips or programs..." style="max-width:240px;" oninput="renderClipGrid()" />
    <select id="dashSort" style="width:150px;" onchange="loadClips()">
      <option value="newest">Newest first</option>
      <option value="oldest">Oldest first</option>
      <option value="largest">Largest first</option>
    </select>
    <button onclick="loadClips()">Refresh</button>
    <button class="danger" onclick="closeDashboard()">✕ Close</button>
  </div>
  <div id="clipGrid" class="clip-grid"></div>
  <div id="playerWrap" class="player-wrap">
    <div style="display:flex;align-items:center;gap:10px;">
      <button onclick="backToGrid()">← Back to clips</button>
      <strong id="playerTitle" style="color:#fff;"></strong>
      <span style="flex:1"></span>
      <span class="badge-cpp">UNIVERSAL FFMPEG STREAM ENGINE</span>
    </div>
    <video id="dashVideo" class="player-video" controls autoplay></video>
  </div>
</div>

<script>
let SCHEMA = null;
let CFG = {};
let ORIG_CFG = {};
let HELPDATA = {};
let ACTIVE_HELP = 'video';
let EXP_MODE = 'Individual';
let EXP_ARCHIVE = false;
let CLIPS = [];
let DIRTY = false;

const MEDIA_GROUPS = [
  { title: 'Screen capture', help: 'capture', keys: ['capture','capture_window','monitor','region','draw_mouse','fps','resolution'] },
  { title: 'Capture recovery (fullscreen games, resolution changes)', keys: ['capture_retry','capture_retry_max','capture_stall_seconds'] },
  { title: 'Video encoding', help: 'video', keys: ['video_encoder','rate_control','video_bitrate','max_bitrate','quality','preset','tune','profile','zero_copy','extra_video_args','segment_format'] },
  { title: 'Audio encoding', help: 'audio', keys: ['audio_codec','audio_bitrate','audio_sample_rate','audio_channels','audio_gain_db','audio_offset_ms','extra_audio_args'] },
  { title: 'Buffer and clip output', help: 'ring', keys: ['buffer_seconds','clip_seconds','buffer_mode','ring_format','keyframe_seconds','ring_storage','ring_size_mb','save_seconds','container','clip_video_codec','clip_faststart','clip_audio','filename_template','filename_include_window','embed_metadata','clip_retention_count','clip_retention_gb','notify_sound'] }
];

const SYSTEM_GROUPS = [
  { title: 'Behaviour & Cyberpunk 2077 2.5D HUD Graphics', keys: ['record_on_launch','close_to_tray','start_minimized','start_with_windows','tray_notifications','tray_animation','tray_anim_period_ms','gui_accent_color','tray_icon_color','gfx_aa_mode','gfx_aniso_level','gfx_hud_tilt','gfx_chromatic_aberration','gfx_scanlines'] },
  { title: 'Hotkeys', keys: ['hotkey','toggle_hotkey','dashboard_hotkey'] },
  { title: 'FFmpeg location', keys: ['ffmpeg_source','ffmpeg_dir','ffmpeg_channel','ffmpeg_package','ffmpeg_connections','ffmpeg_check_updates','loglevel','ffmpeg_report','stats_interval'] },
  { title: 'Audio device', keys: ['audio_source','audio_device','follow_default_audio','audio_follow_interval','dshow_device'] },
  { title: 'Pop-up control (clip saved + recording on / off)', keys: ['notifier_enabled','notifier_thumbnail','notifier_show_process','notifier_position','notifier_x','notifier_y','notifier_margin','notifier_monitor','notifier_duration','notifier_opacity','notifier_scale','notifier_corner_radius','notifier_accent','notifier_animation','notifier_roll_edge','notifier_fade_in_ms','notifier_fade_out_ms','notifier_click_action','save_popup_start','toggle_popup','toggle_popup_duration'] },
  { title: 'Dashboard overlay (Universal Video Player)', keys: ['dashboard_monitor','dashboard_opacity','dashboard_bg_color','dashboard_accent_color','dashboard_fade_in_ms','dashboard_fade_out_ms','dashboard_thumb_size','dashboard_sort','dashboard_volume','player_backend','dashboard_external_fallback'] },
  { title: 'Overlays over fullscreen games', keys: ['overlay_fullscreen_mode','dashboard_capture_keys'] },
  { title: 'Process Profiling & Per-Game Colors', keys: ['auto_mode','auto_processes','auto_start_delay','auto_stop_delay','auto_poll_interval','process_profiles'] },
  { title: 'Resources (what this program may use)', keys: ['proc_priority','ffmpeg_priority','cpu_affinity','ffmpeg_affinity','encoder_threads','filter_threads','background_threads','low_io_priority','ram_limit_mb','trim_memory_in_tray','gpu_encoder_index'] },
  { title: 'Folders', keys: ['work_dir','segment_dir','clip_dir'] },
  { title: 'Logging', keys: ['log_level','log_max_size_mb','log_backups','log_compress','log_rotate_on_start','log_integrity','log_fsync_seconds'] }
];

const VIDEO_CODECS = ['h264_nvenc','hevc_nvenc','av1_nvenc','h264_amf','hevc_amf','av1_amf','h264_qsv','hevc_qsv','av1_qsv','libx264','libx265','libsvtav1','libvpx-vp9','mpeg4','mpeg2video','prores_ks','ffv1'];
const AUDIO_CODECS = ['aac','s302m','libmp3lame','ac3','eac3','libopus','mp2','flac','pcm_s16le','pcm_s24le','alac','libvorbis'];
const SEG_FORMATS  = ['mpegts','matroska','mp4','nut','mov','webm','flv','avi','mpeg','ogg','asf'];

async function api(path, method='GET', body=null) {
  const opts = { method, headers: {} };
  if (body !== null) {
    opts.headers['Content-Type'] = 'application/json';
    opts.body = JSON.stringify(body);
  }
  const r = await fetch(path, opts);
  return await r.json();
}

function applyHudTheme() {
  const r = document.documentElement.style;
  r.setProperty('--accent', CFG.gui_accent_color || '#fcee0a');
  r.setProperty('--dash-bg', CFG.dashboard_bg_color || '#0a0b10');
  r.setProperty('--dash-accent', CFG.dashboard_accent_color || '#00f0ff');
  r.setProperty('--border', CFG.dashboard_accent_color || '#00f0ff');
  const tilt = Number(CFG.gfx_hud_tilt || 0);
  r.setProperty('--hud-tilt', Math.max(-4, Math.min(4, tilt * 0.18)) + 'deg');
  document.body.classList.toggle('scanlines', !!CFG.gfx_scanlines);
  document.body.classList.toggle('chroma', !!CFG.gfx_chromatic_aberration);
}

function makeControl(spec) {
  const k = spec.key;
  const val = CFG[k];
  if (spec.pattern && spec.pattern.includes('#')) {
    const wrap = document.createElement('div'); wrap.className = 'form-ctrl';
    const txt = document.createElement('input'); txt.type = 'text'; txt.value = val || '#00f0ff'; txt.dataset.key = k;
    const col = document.createElement('input'); col.type = 'color'; col.value = /^#[0-9a-fA-F]{6}$/.test(val) ? val : '#00f0ff';
    col.oninput = () => { txt.value = col.value; onFieldChange(k, col.value); };
    txt.onchange = () => { if (/^#[0-9a-fA-F]{6}$/.test(txt.value)) col.value = txt.value; onFieldChange(k, txt.value); };
    wrap.append(txt, col);
    return wrap;
  }
  if (spec.type === 'bool') {
    const cb = document.createElement('input'); cb.type = 'checkbox'; cb.checked = !!val; cb.dataset.key = k;
    cb.onchange = () => onFieldChange(k, cb.checked);
    return cb;
  }
  if (k === 'video_encoder' || k === 'audio_codec' || k === 'segment_format' || k === 'ring_format') {
    const wrap = document.createElement('div'); wrap.className = 'form-ctrl';
    const sel = document.createElement('select'); sel.dataset.key = k;
    const opts = k === 'video_encoder' ? VIDEO_CODECS : k === 'audio_codec' ? AUDIO_CODECS : k === 'ring_format' ? ['mpegts','matroska','nut','mp4'] : SEG_FORMATS;
    for (const o of opts) {
      const opt = document.createElement('option'); opt.value = o; opt.textContent = o;
      if (String(val) === o) opt.selected = true;
      sel.appendChild(opt);
    }
    sel.onchange = () => onFieldChange(k, sel.value);
    const kind = k === 'video_encoder' ? 'video' : k === 'audio_codec' ? 'audio' : k === 'ring_format' ? 'ring' : 'segment';
    const bt = document.createElement('button'); bt.textContent = 'Test'; bt.onclick = () => testCodec(kind);
    const bh = document.createElement('button'); bh.className = 'help-btn'; bh.textContent = '?'; bh.onclick = () => openHelp(kind);
    wrap.append(sel, bt, bh);
    return wrap;
  }
  if (spec.choices && spec.choices.length) {
    const sel = document.createElement('select'); sel.dataset.key = k;
    for (const c of spec.choices) {
      const opt = document.createElement('option'); opt.value = String(c); opt.textContent = String(c);
      if (String(val) === String(c)) opt.selected = true;
      sel.appendChild(opt);
    }
    sel.onchange = () => onFieldChange(k, sel.value);
    return sel;
  }
  if (spec.presets && spec.presets.length) {
    const wrap = document.createElement('div'); wrap.className = 'form-ctrl';
    const sel = document.createElement('select'); sel.dataset.key = k;
    let found = false;
    for (const c of spec.presets) {
      const opt = document.createElement('option'); opt.value = String(c); opt.textContent = String(c);
      if (String(val) === String(c)) { opt.selected = true; found = true; }
      sel.appendChild(opt);
    }
    if (!found) {
      const opt = document.createElement('option'); opt.value = String(val); opt.textContent = String(val); opt.selected = true;
      sel.appendChild(opt);
    }
    sel.onchange = () => {
      const v = spec.type === 'int' ? parseInt(sel.value, 10) : spec.type === 'float' ? parseFloat(sel.value) : sel.value;
      onFieldChange(k, v);
    };
    wrap.append(sel);
    return wrap;
  }
  if (spec.type === 'int' || spec.type === 'float') {
    const inp = document.createElement('input'); inp.type = 'number'; inp.value = val; inp.dataset.key = k;
    if (spec.min !== null) inp.min = spec.min;
    if (spec.max !== null) inp.max = spec.max;
    inp.step = spec.type === 'float' ? '0.1' : '1';
    inp.onchange = () => onFieldChange(k, spec.type === 'int' ? parseInt(inp.value, 10) : parseFloat(inp.value));
    return inp;
  }
  const inp = document.createElement('input'); inp.type = 'text'; inp.value = val ?? ''; inp.dataset.key = k;
  inp.onchange = () => onFieldChange(k, inp.value);
  return inp;
}

function renderGroups(containerId, groups, isMedia) {
  const host = document.getElementById(containerId);
  host.innerHTML = '';
  const byKey = {};
  for (const s of SCHEMA.settings) byKey[s.key] = s;

  for (const grp of groups) {
    const card = document.createElement('div'); card.className = 'hud-group';
    const hdr = document.createElement('div'); hdr.className = 'hud-group-title';
    hdr.innerHTML = `<span>${grp.title}</span>`;
    if (grp.help) {
      const hb = document.createElement('button'); hb.className = 'help-btn'; hb.textContent = '?';
      hb.onclick = () => openHelp(grp.help);
      hdr.appendChild(hb);
    }
    card.appendChild(hdr);
    for (const k of grp.keys) {
      const spec = byKey[k];
      if (!spec) continue;
      if (k === 'process_profiles') {
        const div = document.createElement('div'); div.id = 'profileMgrMount';
        card.appendChild(div);
        continue;
      }
      const row = document.createElement('div'); row.className = 'form-row';
      const lab = document.createElement('label'); lab.className = 'form-label'; lab.textContent = (spec.label || k) + ':';
      lab.title = spec.help || '';
      row.append(lab, makeControl(spec));
      card.appendChild(row);
    }
    if (grp.title.startsWith('Pop-up control')) {
      const brow = document.createElement('div'); brow.style.cssText = 'display:flex;gap:8px;margin-top:4px;';
      const b1 = document.createElement('button'); b1.textContent = 'Preview clip pop-up'; b1.onclick = () => api('/api/toast-preview', 'POST', {kind:'clip'});
      const b2 = document.createElement('button'); b2.textContent = 'Preview on / off pop-up'; b2.onclick = () => api('/api/toast-preview', 'POST', {kind:'toggle'});
      brow.append(b1, b2); card.appendChild(brow);
    }
    if (grp.title.startsWith('Resources')) {
      const resBox = document.createElement('div'); resBox.id = 'sysResBox'; resBox.className = 'note-box note-info';
      resBox.textContent = 'Loading Windows resource telemetry...';
      card.appendChild(resBox);
    }
    if (grp.title === 'Audio device') {
      const audBox = document.createElement('div'); audBox.id = 'audioDevBox'; audBox.className = 'note-box note-info';
      audBox.textContent = 'Click Rescan to probe native Windows WASAPI endpoints.';
      const bScan = document.createElement('button'); bScan.textContent = 'Rescan WASAPI devices'; bScan.onclick = scanAudioDevices;
      card.append(bScan, audBox);
    }
    host.appendChild(card);
  }

  if (isMedia) {
    const cmdCard = document.createElement('div'); cmdCard.className = 'hud-group';
    cmdCard.innerHTML = `
      <div class="hud-group-title"><span>FFmpeg Commands (Live CLI Enforcement)</span></div>
      <div class="cmd-box">
        <div style="display:flex;justify-content:space-between;align-items:center;">
          <strong>1) Recording command</strong>
          <button onclick="applyCliOverride('record')">Apply &amp; Enforce</button>
        </div>
        <textarea id="edRecCmd" class="cmd-text"></textarea>
        <div id="recCliNotice" class="note-box note-warn" style="display:none;"></div>
      </div>
      <div class="cmd-box">
        <div style="display:flex;justify-content:space-between;align-items:center;">
          <strong>2) Save command</strong>
          <button onclick="applyCliOverride('save')">Apply &amp; Enforce</button>
        </div>
        <textarea id="edSaveCmd" class="cmd-text"></textarea>
        <div id="saveCliNotice" class="note-box note-warn" style="display:none;"></div>
      </div>`;
    host.appendChild(cmdCard);
  }
}

function renderProfileManager() {
  const m = document.getElementById('profileMgrMount');
  if (!m) return;
  let arr = [];
  try { arr = typeof CFG.process_profiles === 'string' ? JSON.parse(CFG.process_profiles || '[]') : (CFG.process_profiles || []); } catch { arr = []; }
  let html = '<table class="prof-table"><thead><tr><th>Process</th><th>Buf(s)</th><th>Clip(s)</th><th>Accent</th></tr></thead><tbody>';
  for (const p of arr) {
    html += `<tr><td>${p.process||''}</td><td>${p.buffer_seconds||300}</td><td>${p.clip_seconds||60}</td><td><span style="display:inline-block;width:12px;height:12px;border-radius:3px;background:${p.gui_accent_color||'#fcee0a'};vertical-align:middle;margin-right:4px;"></span>${p.gui_accent_color||''}</td></tr>`;
  }
  html += '</tbody></table>';
  m.innerHTML = html;
}

function onFieldChange(k, v) {
  CFG[k] = v;
  DIRTY = true;
  applyHudTheme();
  enforceGuiCompatibility();
  updateSaveBar();
  refreshCommandPreviews();
}

function enforceGuiCompatibility() {
  const isRing = (CFG.buffer_mode || 'ring') === 'ring';
  const fmt = (isRing ? (CFG.ring_format || 'mpegts') : (CFG.segment_format || 'mpegts')).toLowerCase();
  const aSel = document.querySelector('select[data-key="audio_codec"]');
  if (aSel) {
    for (const opt of aSel.options) {
      const dis = (fmt === 'mpegts' && opt.value.startsWith('pcm_')) || ((fmt === 'matroska' || fmt === 'nut') && opt.value === 's302m');
      opt.disabled = dis;
    }
  }
  const vSel = document.querySelector('select[data-key="video_encoder"]');
  if (vSel) {
    for (const opt of vSel.options) {
      const dis = (fmt === 'mpegts' && (opt.value.includes('av1') || opt.value.includes('vp9') || opt.value === 'prores_ks' || opt.value === 'ffv1'));
      opt.disabled = dis;
    }
  }
}

function updateSaveBar() {
  document.getElementById('btnSave').disabled = !DIRTY;
  document.getElementById('btnRevert').disabled = !DIRTY;
  document.getElementById('saveNote').textContent = DIRTY ? '● Unsaved changes' : 'Settings synced with pyir_config.json';
}

async function saveSettings() {
  const r = await api('/api/settings', 'POST', CFG);
  if (r.ok) {
    ORIG_CFG = JSON.parse(JSON.stringify(CFG));
    DIRTY = false;
    updateSaveBar();
  } else {
    alert('Cannot save settings:\n' + (r.problems || [r.error]).join('\n'));
  }
}

function revertSettings() {
  CFG = JSON.parse(JSON.stringify(ORIG_CFG));
  DIRTY = false;
  renderGroups('mediaGrid', MEDIA_GROUPS, true);
  renderGroups('systemGrid', SYSTEM_GROUPS, false);
  renderProfileManager();
  applyHudTheme();
  enforceGuiCompatibility();
  updateSaveBar();
  refreshCommandPreviews();
}

async function refreshCommandPreviews() {
  const r = await api('/api/cli-preview', 'POST', CFG);
  const er = document.getElementById('edRecCmd');
  const es = document.getElementById('edSaveCmd');
  if (er && !CFG.record_cmd_override) er.value = r.record || '';
  if (es && !CFG.save_cmd_override) es.value = r.save || '';
}

async function applyCliOverride(kind) {
  const el = document.getElementById(kind === 'record' ? 'edRecCmd' : 'edSaveCmd');
  const notice = document.getElementById(kind === 'record' ? 'recCliNotice' : 'saveCliNotice');
  const r = await api('/api/cli-apply', 'POST', { kind, cmd: el.value, cfg: CFG });
  el.value = r.sanitized_cmd || el.value;
  if (r.updates) Object.assign(CFG, r.updates);
  if (r.reversions && r.reversions.length) {
    notice.style.display = 'block';
    notice.textContent = '⇄ Reverted unsupported CLI parameter(s): ' + r.reversions.join(' ; ');
  } else {
    notice.style.display = 'none';
  }
  DIRTY = true; updateSaveBar();
}

async function testCodec(kind) {
  const r = await api('/api/test-codec', 'POST', { kind, cfg: CFG });
  alert((r.ok ? '✔ ' : '✖ ') + r.summary + '\n' + (r.lines || []).join('\n'));
}

async function toggleRecording() {
  await api('/api/toggle', 'POST', {});
  await pollState();
}

async function saveClipNow() {
  const r = await api('/api/save-clip', 'POST', {});
  if (!r.ok) alert('Save clip: ' + (r.error || 'failed'));
  await pollState();
}

async function trimMemoryNow() {
  const r = await api('/api/resources/trim', 'POST', {});
  document.getElementById('liveStats').textContent = `Working set trimmed: ${r.before_mb.toFixed(1)} MB → ${r.after_mb.toFixed(1)} MB`;
}

async function scanAudioDevices() {
  const r = await api('/api/audio-devices');
  const box = document.getElementById('audioDevBox');
  if (box) box.textContent = `Windows default output: ${r.default || 'none'} | ${r.devices.length} active render device(s) found.`;
}

function switchTab(id) {
  document.querySelectorAll('.tab-btn').forEach(b => b.classList.toggle('active', b.dataset.tab === id));
  document.querySelectorAll('.tab-pane').forEach(p => p.classList.toggle('active', p.id === 'tab-' + id));
  document.getElementById('savebar').style.display = (id === 'logs') ? 'none' : 'flex';
  if (id === 'logs') refreshLogs();
}

function togglePopup(id) {
  const el = document.getElementById(id);
  const was = el.classList.contains('open');
  document.querySelectorAll('.popup-card').forEach(p => p.classList.remove('open'));
  if (!was) el.classList.add('open');
}

function getChecked(cls) { return Array.from(document.querySelectorAll('.' + cls + ':checked')).map(c => c.value); }
function shortLvs(lvs) { return lvs.length ? lvs.map(x => x === 'WARNING' ? 'WARN' : x).join(', ') : 'NONE'; }
function updateExportLabel() {
  document.getElementById('btnExportPopup').textContent = `📤 Export (${shortLvs(getChecked('exp-lv'))}) ▾`;
}
function toggleExpMode() {
  EXP_MODE = EXP_MODE === 'Individual' ? 'Accumulated' : 'Individual';
  document.getElementById('btnExpMode').textContent = EXP_MODE;
}
function toggleExpArchive() {
  EXP_ARCHIVE = !EXP_ARCHIVE;
  document.getElementById('btnExpArchive').classList.toggle('glow', EXP_ARCHIVE);
}
async function runLogExport() {
  togglePopup('exportPopup');
  const r = await api('/api/logs/export', 'POST', { levels: getChecked('exp-lv'), mode: EXP_MODE, do_archive: EXP_ARCHIVE });
  document.getElementById('logStatus').textContent = `Exported (${r.mode}, archive=${r.archive}) -> ${r.path}`;
}
function onFilterChanged() {
  document.getElementById('btnFilterPopup').textContent = `☑ Filter (${shortLvs(getChecked('flt-lv'))}) ▾`;
  refreshLogs();
}
function setFilterSubset(lvs) {
  const s = new Set(lvs);
  document.querySelectorAll('.flt-lv').forEach(c => c.checked = s.has(c.value));
  onFilterChanged();
}
function clearLogView() { document.getElementById('logConsole').innerHTML = ''; }
async function verifyLogIntegrity() {
  const r = await api('/api/logs/verify');
  document.getElementById('logStatus').textContent = `Log integrity: ${r.ok ? 'VERIFIED OK' : 'ISSUES FOUND'} | lines=${r.lines} | checkpoints=${r.checkpoints} | failures=${r.checkpoint_failures}`;
}
async function refreshLogs() {
  const lvs = getChecked('flt-lv').join(',');
  const q = encodeURIComponent(document.getElementById('logSearch').value || '');
  const r = await api(`/api/logs?levels=${lvs}&search=${q}`);
  const box = document.getElementById('logConsole');
  box.innerHTML = (r.entries || []).map(e =>
    `<div class="lv-${e.level}">${e.time}  ${e.level.padEnd(7)} ${e.component.padEnd(8)} ${e.message.replace(/</g,'&lt;')}</div>`
  ).join('');
  if (document.getElementById('logAutoScroll').checked) box.scrollTop = box.scrollHeight;
  const st = r.status || {};
  document.getElementById('logStatus').textContent = `Logging at ${st.level||'TRACE'} | ${(st.size||0)} bytes | warnings ${(st.counts||{}).WARNING||0} | errors ${(st.counts||{}).ERROR||0} | ${st.path||''}`;
}

function openHelp(kind) {
  ACTIVE_HELP = kind;
  document.getElementById('helpDrawer').classList.add('open');
  renderHelpList();
}
function closeHelp() { document.getElementById('helpDrawer').classList.remove('open'); }
function renderHelpList() {
  const q = (document.getElementById('helpSearch').value || '').toLowerCase();
  const data = HELPDATA[ACTIVE_HELP] || {};
  const body = document.getElementById('helpBody');
  body.innerHTML = '';
  for (const [name, info] of Object.entries(data)) {
    const joined = (name + ' ' + info.join(' ')).toLowerCase();
    if (q && !joined.includes(q)) continue;
    const d = document.createElement('div'); d.className = 'help-item';
    d.innerHTML = `<div style="color:var(--border);font-weight:800;">${name} — ${info[0]}</div>
      <div style="color:#d6dae3;margin:4px 0;">${info[1]} <em>${info[2]}</em></div>
      <div style="color:var(--muted);font-size:12px;">${info[3]}</div>
      <code style="display:block;margin-top:6px;color:var(--accent);font-size:11.5px;">${info[4]}</code>`;
    body.appendChild(d);
  }
}

async function openDashboard() {
  document.getElementById('dashOverlay').classList.add('open');
  backToGrid();
  await loadClips();
}
function closeDashboard() {
  backToGrid();
  document.getElementById('dashOverlay').classList.remove('open');
}
async function loadClips() {
  const sort = document.getElementById('dashSort').value;
  const r = await api('/api/clips?sort=' + sort);
  CLIPS = r.clips || [];
  renderClipGrid();
}
function renderClipGrid() {
  const q = (document.getElementById('dashSearch').value || '').toLowerCase();
  const grid = document.getElementById('clipGrid');
  const filtered = CLIPS.filter(c => !q || (c.name + ' ' + c.process).toLowerCase().includes(q));
  document.getElementById('dashCount').textContent = `${filtered.length} clip(s)`;
  grid.innerHTML = filtered.length ? '' : '<div class="live-line" style="padding:40px;">No clips yet. Press your save hotkey while recording to create one.</div>';
  for (const c of filtered) {
    const card = document.createElement('div'); card.className = 'clip-card';
    card.onclick = () => playClip(c);
    card.innerHTML = `<div class="clip-thumb">▶</div>
      <div style="font-weight:700;color:#fff;word-break:break-all;font-size:12px;">${c.name}</div>
      <div class="live-line">${c.process || 'Desktop'} • ${c.human_size}</div>`;
    grid.appendChild(card);
  }
}
function playClip(c) {
  document.getElementById('clipGrid').style.display = 'none';
  const pw = document.getElementById('playerWrap'); pw.classList.add('active');
  document.getElementById('playerTitle').textContent = c.name;
  const vid = document.getElementById('dashVideo');
  vid.volume = Math.max(0, Math.min(1, (CFG.dashboard_volume || 70) / 100));
  vid.src = '/api/clip/stream?name=' + encodeURIComponent(c.name);
  vid.play().catch(()=>{});
}
function backToGrid() {
  const vid = document.getElementById('dashVideo');
  vid.pause(); vid.removeAttribute('src'); vid.load();
  document.getElementById('playerWrap').classList.remove('active');
  document.getElementById('clipGrid').style.display = 'grid';
}

async function pollState() {
  try {
    const st = await api('/api/state');
    const pill = document.getElementById('statePill');
    const s = st.engine.state || 'off';
    pill.className = 'state-pill ' + s;
    pill.textContent = s === 'recording' ? '● RECORDING' : s.toUpperCase();
    document.getElementById('btnToggle').textContent = st.engine.running ? 'Turn Off' : 'Turn On';
    document.getElementById('ffVerBadge').textContent = st.engine.ffmpeg_ok ? ('✔ FFmpeg ' + (st.ffmpeg_version || 'ready')) : ('✖ ' + (st.engine.ffmpeg_error || 'not found'));
    const r = st.resources || {};
    const es = st.engine.stats || {};
    document.getElementById('liveStats').textContent =
      `State: ${s.toUpperCase()} | Buffer: ${(es.buffer_s||0).toFixed(1)}s | App RAM: ${(r.app_rss_mb||0).toFixed(1)} MB | Free RAM: ${((r.free_ram_mb||0)/1024).toFixed(1)} GB | Cores: ${r.logical_cores||0}`;
    const rb = document.getElementById('sysResBox');
    if (rb) rb.textContent = `This PC: ${r.logical_cores} logical cores, ${(r.total_ram_mb/1024).toFixed(1)} GB RAM (${(r.free_ram_mb/1024).toFixed(1)} GB free). App RSS: ${(r.app_rss_mb||0).toFixed(1)} MB. Ring estimate: ~${r.ring_est_mb} MB (${r.ring_storage}).`;
  } catch {}
}

(async function boot() {
  SCHEMA = await api('/api/schema');
  HELPDATA = await api('/api/help');
  const st = await api('/api/state');
  CFG = JSON.parse(JSON.stringify(st.settings));
  ORIG_CFG = JSON.parse(JSON.stringify(st.settings));
  renderGroups('mediaGrid', MEDIA_GROUPS, true);
  renderGroups('systemGrid', SYSTEM_GROUPS, false);
  renderProfileManager();
  applyHudTheme();
  enforceGuiCompatibility();
  updateSaveBar();
  refreshCommandPreviews();
  await pollState();
  setInterval(pollState, 1500);
})();
</script>
</body>
</html>
)WIR_HTML";

} // namespace wir
