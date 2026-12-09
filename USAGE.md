# Instant Replay 3.2 — USAGE

A background recorder in the style of ShadowPlay / ReLive: it keeps the last N minutes of your screen and the desktop sound in a rolling buffer on disk. One hotkey turns the buffer into a clip file. Windows 10 / 11, FFmpeg based.

Contents
1. How it works
2. Installing and starting (from source)
3. First start, step by step
4. The main window
5. Hotkeys
6. Recording on / off, pop-ups and the tray icon
7. Screen capture engines
8. Video, audio and segment codecs — the **?** panels and the **Test** buttons
9. Editable FFmpeg commands (the GUI always wins)
10. Saving clips: names, metadata, retention
11. The dashboard (clip browser and player)
12. Fullscreen games
13. Automatic mode
14. FFmpeg: location, download, updates
14b. Resources (CPU, RAM, threads, GPU) and start-up speed
15. Logs, integrity, diagnostics
16. Files and folders
17. Console mode (command line)
18. Building an executable (PyInstaller, Nuitka, auto-py-to-exe)
19. Troubleshooting
20. Appendix A — every setting
21. Appendix B — every command-line option
22. Appendix C — placeholders, log components, hotkey names

---

## 1. How it works

```
screen  --(ddagrab / gfxcapture / gdigrab)--+
                                              +--> FFmpeg --> encoder (h264_nvenc ...) --> ONE MPEG-TS stream (stdout)
desktop sound --(WASAPI loopback, piped)-----+                                                 |
                                                                                               v
                                        circular buffer ("ring", a file or RAM)  <-- the clock: new data in, oldest out
hotkey -> read from the last keyframe before (now - N s) straight into FFmpeg (no joining, no probing)
       -> remux with -c copy -> Replay_<time>_<program>_<window>.mp4
```

* **The circular buffer (default, `buffer_mode = ring`).** FFmpeg writes one continuous MPEG-TS stream; the program stores it in a ring of fixed size, like the hand of a clock sweeping around a dial. New data is written at the head and, as time moves on, the oldest data is released from the tail **in the same small steps (about 40 ms of video), never in 5-second jumps**. There is no moment at which a whole slice of history disappears: the ring always holds the last `buffer length` seconds plus, at most, the part of the last keyframe interval in front of them (a clip must start on a keyframe to be decodable; the default keyframe interval is 2 s, so a 300 s buffer holds 300–302 s). Because there are no segment files, the old "segment length" no longer exists — nothing grows if you change it.
  * The ring is indexed while the stream arrives: every keyframe and its time are known, so **saving needs no FFmpeg/ffprobe probing** — the start is simply the last keyframe at or before `now − seconds`.
  * While a clip is being read the region is pinned: new data is never written over it (if a clip is read for a very long time and the ring is too small, new data waits in memory and is written afterwards).
  * The ring lives in a file (`Segments\ring.ts`, size about 1.5 × the data of the buffer) or, if you choose *Ring location = memory*, in RAM (section 14b).
* **Classic segments (`buffer_mode = segments`).** The old way: 5-second files in a numbered ring that are overwritten one by one (the buffer then jumps by 5 s each time). Kept for containers other than MPEG-TS and for hand-written recording commands that do not write to `pipe:1` (the program switches to it automatically and says so).
* **Saving.** Ring mode: the bytes are streamed from the ring into FFmpeg (`-c copy`) and written to the clip — one pass, no temporary file, no `ffprobe`. If the audio is `s302m` (section 8) it is converted losslessly to PCM so it fits an mp4 / mkv. A save has timeouts: a stuck FFmpeg can never block later saves.
* **Capture recovery.** When a game changes the display mode the screen capture can die while FFmpeg keeps running. The watchdog notices (error text `DXGI_ERROR_ACCESS_LOST` or no new frame for `capture_stall_seconds`), restarts FFmpeg and **keeps the buffer**: the new stream continues the old timeline (`-output_ts_offset`).
* **Start-up failures.** If FFmpeg dies before its first picture (a rejected option, a missing device) that is *not* a capture loss: the tool removes an input option that this FFmpeg refuses (for example `-thread_queue_size` in FFmpeg 9), retries, and after three failed starts shows ERROR with FFmpeg's own message.
* **Which program was it?** The hotkey handler asks Windows which program and window have the focus **at the moment you press the key**; both go into the file name, the file's tags and the dashboard.

## 2. Installing and starting (from source)

1. Install Python 3.10 or newer (64-bit).
2. Put all `pyir_*.py` files (and `pyir_icon.ico`, `pyir_icon.png`) in one folder.
3. `pip install -r requirements.txt`  (PySide6, pyaudiowpatch, psutil).
4. Start: `pythonw pyir_gui.py` (no console) or `python pyir_gui.py` (console shows the log lines).
5. FFmpeg: on the first start the program looks for `ffmpeg.exe` and `ffprobe.exe` in the `essentials` folder next to it. If they are missing a dialog offers **Download** (newest build, section 14), **Choose a folder**, or **Look in PATH**.

Only one copy can run at a time (a lock file `pyir.lock`); starting a second one shows "already running (check the tray)".

## 3. First start, step by step

1. Let FFmpeg download if asked. The status bar then shows its version.
2. **System Settings → Audio device**: leave "Follow the Windows default output device", or press *Rescan* and pick the speakers / headset you listen on.
3. **Media Metrics → Screen capture**: keep `ddagrab`. Press **Test capture now (3 s)** with your game in front; it reports black or frozen pictures.
4. **Media Metrics → Video encoding**: for NVIDIA keep `h264_nvenc`; for AMD choose `h264_amf`, for Intel `h264_qsv`, without a GPU encoder `libx264` with preset `veryfast`. Press **Test** next to the codec.
5. Press **Test video + audio + segment codecs together**. Everything should say ✔.
6. Press **Save settings**. If the program says some changes need a restart of the recording, answer *Yes* (the buffer is cleared once).
7. Start the game, press your **save hotkey** (default `alt+f10`): a pop-up shows the clip, the dashboard hotkey (default `alt+f9`) opens the clip browser.

## 4. The main window

**Header**

* Title, **status pill**: `OFF`, `WAITING FOR PROGRAM` (automatic mode), `STARTING…`, `● RECORDING`, `RECOVERING CAPTURE`, `ERROR`.
* **Turn On / Turn Off** — same as the on/off hotkey. **Save clip** — same as the save hotkey (greyed out unless recording). **Dashboard** — opens the clip browser.
* Below: a live line — buffer filled / length, FPS, duplicated / dropped frames, encoding speed (below 1.0x means the encoder cannot keep up), the audio device in use, number of capture recoveries.
* A coloured banner appears when FFmpeg is missing (button **Fix…**) or when a game is in true exclusive fullscreen.
* On narrow windows the buttons move to a second row.

**Tabs**

* **Media Metrics** — what is recorded: capture, capture recovery, video encoding (+ segment container), audio encoding, buffer / clip output, the two editable FFmpeg commands.
* **System Settings** — how the tool behaves: start-up, hotkeys, FFmpeg location and updates, audio device, pop-ups, dashboard, fullscreen handling, automatic mode, folders, logging.
* **Logs and Console** — the live log with filter, search, auto-scroll, copy, open file / folder, integrity check and diagnostics.

**Save bar** (Media Metrics and System Settings): `● Unsaved changes`, **Revert** (back to the saved values), **Save settings**. Changes only take effect after *Save*. Settings that change the FFmpeg command need a recording restart (clears the buffer); the program asks.

**Menus**

* *File*: Import settings…, Export settings…, Reset to defaults… (loads defaults into the forms, nothing is saved until *Save*), Open tool folder, Open clips folder, Quit.
* *Tools*: Clips dashboard, Test capture now, Set up / download FFmpeg…, Check for a newer FFmpeg…, the four reference panels (video, audio, segment container, capture engine), Test video + audio + segment codecs, Verify log integrity, Copy diagnostic report, Save diagnostics zip.
* *Help*: Fullscreen games & overlays…, About.

**Status bar**: FFmpeg version (turns orange and says "newer available" when an update exists), free disk space on the buffer drive, number of clips, CPU and memory use of the tool.

**Closing the window** hides it to the tray (setting *Close button hides to tray*). Use the tray menu or *File → Quit* to exit.

## 5. Hotkeys

| Function | Setting | Default |
|---|---|---|
| Save a clip | Save-clip hotkey | `alt+f10` |
| Recording on / off | Recording on / off hotkey | `f8` |
| Open / close the dashboard | Dashboard hotkey | `alt+f9` |

Click a hotkey box and press the combination. The three must be different. Hotkeys are registered with the Windows `RegisterHotKey` function — **not** with a keyboard hook. Consequences:

* Windows itself swallows the combination once; the modifier keys are never held, re-sent or blocked, so **Alt, Shift and Esc keep working normally** after a hotkey (the earlier hook-based version could leave Alt "stuck": Esc then behaved like Alt+Esc / Alt+Tab).
* Because Windows handles the combination itself, it does not depend on which program has the focus (elevated games included) - this could not be tested here, so report it if a hotkey ever stays silent over a game.
* A combination that another program already owns is refused with a message; choose another one. Combinations reserved by Windows (e.g. Alt+Tab) cannot be used.
* While the dashboard is open over a fullscreen game, `Esc`, arrows, `Enter` and `Space` are registered the same way until it closes (so the game does not receive them).

## 6. Recording on / off, pop-ups and the tray icon

**On / off.** The on/off hotkey, the *Turn On/Off* button and the tray entry do the same thing. A pop-up confirms it (*Pop-up when recording is turned on / off*): **● Recording ON** (green), **◐ Armed** (automatic mode, waiting for a program) or **■ Recording OFF**.

**Pop-ups.** *System Settings → Pop-up control* applies to **every** pop-up (clip saved, recording on/off):

* position preset or custom X/Y, margin, screen, size %, transparency, corner radius, accent colour, how long it stays;
* **animation**: `fade`, `slide`, `roll` or `none`; fade-in / fade-out times;
* **roll** = the pop-up rolls in from outside the screen edge and rolls back out at the end. *Roll-in edge* picks the edge: `auto` (the nearest side edge), `left`, `right`, `top`, `bottom`;
* clip pop-up only: thumbnail, program name, what a click does (dashboard / folder / nothing); on/off pop-up only: its own on/off switch and duration;
* **Preview clip pop-up / Preview on-off pop-up** buttons show the current look at once.
* Over an exclusive-fullscreen game the pop-ups never take focus; *Overlays over fullscreen games* can set them to *show*, *only beep*, or *off*.

The **dashboard animation is separate**: its fade times are under *Dashboard overlay*.

**Tray icon.** Shows the logo; its dot colour follows the state (grey off, red recording, orange waiting / recovering, blue starting, dark red error). While recording it animates (*Tray icon animation*): `pulse` (the dot fades in and out), `blink` (dot and glow on / off), `pulse+blink` (dot fades while the glow blinks twice per cycle) or `off`; *Tray animation cycle* sets the speed. Tray menu: Open Instant Replay, Instant Replay on (check), Save clip now, Clips dashboard, Open clips folder, Quit. A click on the icon opens the window.

## 7. Screen capture engines

Press the **?** next to *Capture method* for the full reference. Summary:

| Engine | Use | Notes |
|---|---|---|
| `ddagrab` | default | DXGI Desktop Duplication, frames stay on the GPU, lowest CPU. One whole monitor. Works with borderless and (in your tests) exclusive fullscreen. |
| `gfxcapture` | one program only | Windows Graphics Capture, needs FFmpeg 8.1+. *Capture only program* (e.g. `cs2.exe`) records just that program. |
| `gdigrab` | fallback | GDI polling, CPU frames, supports a *Region* `x,y,WxH`. |
| `testpattern` | diagnosis | A moving test picture: separates capture problems from encoder problems. |

Other capture options: *Monitor* (0 = primary), *Capture mouse cursor*, *Frame rate*, *Resolution* (`native` or e.g. `1920x1080`; scaling uses the CPU).
**Capture recovery**: *Auto-recover lost capture*, *Give up after N restarts* (0 = never), *Frame stall limit (s)*.
**Test capture now** records 3 seconds with the current settings and reports average brightness, the Windows fullscreen state and the program in front; a black picture means the game is in a mode that cannot be duplicated.

## 8. Video, audio and segment codecs

Three choosers, all the same: an editable box (type any FFmpeg encoder / muxer, or pick from the list of what **your** FFmpeg offers), a **Test** button and a **?** button.

* **Video codec** — any encoder of your FFmpeg. Hardware encoders (`h264_nvenc`, `hevc_nvenc`, `h264_amf`, `h264_qsv`…) cost almost no FPS.
* **Audio codec** — `aac` is the safe choice. `pcm_*` is replaced for MPEG-TS segments by `s302m` (SMPTE 302M, the PCM carrier of TS) which needs `-strict -2`, 48 kHz and 2 / 4 / 6 / 8 channels; the tool sets all of that and converts to plain PCM when the clip is written (so the clip holds lossless `pcm_s16le`).
* **Segment container** (in the *Video encoding* group; used only by the classic *segments* buffer, greyed out in ring mode, where the stream is always MPEG-TS) — the muxer that writes the rolling-buffer files: `mpegts` (default, safest, byte-join, readable even half written), or any other muxer: `matroska`, `mp4`, `nut`, `flv`… These are joined with the concat demuxer and the file being written is skipped when saving.

### The ? reference panels
A panel inside the main window (dimmed backdrop, no title bar). Buttons at the top switch between **Video**, **Audio**, **Segments**, **Capture**. Left: the list of everything your FFmpeg has (★ = curated entries) with search. Right: *About* (what it is, best use, caveats), *Parameters* (the FFmpeg options and typical values), *All options (from FFmpeg)* (the live `ffmpeg -h` text), *Examples*. **Use this codec / container / engine** applies the selection. Dismiss with `Esc`, a click outside, or the **?** again.

### The Test buttons (codec / container support check)
A warning under a box ("probably not carried by an MPEG-TS buffer — press Test") is only a hint from a built-in list. **Test** proves it by really doing it, with your *current* (even unsaved) settings:

* **Video test** — encodes 1.5 s of test picture (640×360) with the chosen encoder and your encoder options into the segment container, then reads the file back with `ffprobe` (stream present, packets > 0, codec name).
* **Audio test** — encodes a 1.5 s test tone with the chosen (effective) audio codec into the segment container and reads it back.
* **Segment test** — records 1.5 s with your video **and** audio codec through the real segment muxer (1-second segments), checks that every segment holds the expected streams, joins them the way the recorder will (byte join or concat), and remuxes the result into your **clip container** (mp4 / mkv), checking that file as well.
* **Test video + audio + segment codecs together** runs all three and shows one report with details (the exact FFmpeg command and error output are in the *Show details* box and the log at TRACE level).

The result is shown under the box (✔ blue / ✖ orange) until you change the value. Typical messages: *"Only VP8 or VP9 or AV1 video … are supported for WebM"* (wrong codec for the container), *Error setting option preset* (the encoder does not accept that preset), no hardware encoder found (a hardware encoder on a PC without that GPU).

## 9. Editable FFmpeg commands

At the bottom of **Media Metrics** two boxes show the exact commands:

1. **Recording command** — runs continuously, writes the segments.
2. **Save command** — runs when you press the save hotkey.

Each shows `● automatic` (built from the GUI settings) or `● CUSTOM`. **Edit command** turns the preview into an editable *template*; **Reset** returns to automatic; **Copy** copies the text. Values that change from run to run are placeholders (appendix C), e.g. `{ffmpeg}`, `{segment_dir}`, `{ts_offset}`.

**The GUI always wins.** If you change a GUI setting while a custom command exists, the matching values inside the custom command change **immediately** (a blue note says so): change the frame rate and `-r 60` / `framerate=60` become 30; change the bitrate and `-b:v`, `-maxrate`, `-bufsize` follow; choose another preset, codec, container … and the same happens. Everything else you wrote — your own extra options like `-g 120` — stays. If you removed an option that the GUI would change, it is not put back.
Loading or importing settings does not rewrite custom commands.

Order of options matters to FFmpeg (an option applies to the *next* file). The automatic command is built in the order that works:
`inputs … -c:v … -vf … -force_key_frames … -fps_mode cfr -r N -c:a … -af … -map 0:v -map 1:a [-strict -2] -output_ts_offset T -f segment … <dir>/seg_%03d.<ext>`
Input options such as `-thread_queue_size` are added only when your FFmpeg accepts them in front of an input.

## 10. Saving clips

* **Which part:** *Seconds per clip* (0 = the whole buffer).
* **Container:** *Clip format* `mp4` (with `+faststart`; HEVC gets the `hvc1` tag) or `mkv`.
* **Speed:** in ring mode a save is one pass from the ring into FFmpeg. The time is bound by writing the clip: a full 5-minute / 12 Mbit/s buffer (about 540 MB) takes roughly 2 seconds on a fast SSD, a 60-second clip well under a second (*Seconds per clip*). *mp4 fast-start* (off by default) rewrites the whole file afterwards and adds seconds — leave it off unless the clip must be streamed from a web server. *Audio in saved clips*: `keep` (default; PCM stays lossless) or `aac` (re-encoded to AAC 320k: plays in every player and browser, a little slower). A **"Saving clip…" pop-up** appears the moment the hotkey is pressed (*Pop-up when saving starts*), the clip pop-up when the file is ready.
* **File name:** the *File name pattern* may contain `strftime` codes (`%Y-%m-%d_%H-%M-%S`), `{process}` and `{window}`. **The program name is always part of the name**: if the pattern has no `{process}` it is appended; the window title is appended too when there is one (switch off with *Add window title to clip name*). Characters Windows does not allow are removed and long titles are shortened. Example: `Replay_2026-10-24_20-02-30_cs2_Counter-Strike_2.mp4`. If nothing is known (no focused window) the program shows as `Unknown`. A name that exists gets `_1`, `_2` …
* **Metadata:** *Write program into file tags* stores title (window title), comment (`Program: … | Window: … | Saved: …`) and encoder in the file. `clips_meta.json` also remembers program, title, time and length for the dashboard.
* **Retention:** *Keep newest N clips* and *Clips folder limit (GB)* delete the oldest clips after every save (0 = off). **These delete files.**
* **Beep when a clip is saved**; the clip pop-up (section 6).
* If the buffer is empty or a save is already running, the key press is ignored and a warning is logged.

## 11. The dashboard

Open with the dashboard hotkey, the *Dashboard* button, the tray, or by clicking the clip pop-up. Full-screen grid of thumbnails with name, program, size and time.

* **Playing:** the built-in player uses Qt's media backend. If a clip cannot be opened it is retried automatically: (1) handed to the player as an open stream (avoids file-name / sharing problems), (2) a **compatible preview copy** is made (video copied, audio converted to AAC, a fraction of a second to a few seconds; cached in `thumbnails\preview_*.mp4`, the newest few are kept) and played, (3) only then the default player opens (*Default player as last resort*). Every failure is written to the log with the Qt error, the PySide6 version, the backend, and the clip's container / codec facts, so it can be diagnosed from `pyir.log`. *Dashboard player backend*: `auto` (Qt default), `ffmpeg` or `windows` (Windows Media Foundation) — needs a restart; try `windows` if clips never play in the dashboard.
* Header: search box (not over a fullscreen game), sort (newest / oldest / largest), *Open folder*, *Refresh*, *✕ Close*.
* Click a clip to play it in the built-in player (play / pause, click or drag the bar to seek, volume). *Open in default player* hands it to Windows. Right-click: Play, Open in default player, Show in folder, Copy path, Delete…
* Keys: arrows select (or seek ±5 s / volume in the player), `Enter` plays, `Space` pauses, `Esc` goes back / closes.
* Appearance: screen, transparency, background colour, thumbnail size, default sort, start volume, fade-in / fade-out times (separate from the pop-up animation).
* Over a fullscreen game the dashboard cannot take focus (otherwise Windows would minimise the game); keys come from system hotkeys (*Keyboard control over games*). Whether the mouse reaches it depends on the game (many re-centre the cursor every frame); "Fullscreen Windowed" avoids this.

## 12. Fullscreen games

* `ddagrab`, `gfxcapture` and `gdigrab` all captured your exclusive-fullscreen game in the latest test. If a game ever shows black or frozen frames, switch it to *Fullscreen Windowed* (borderless) or enable Windows' fullscreen optimizations for it. *Test capture now* tells you which case it is.
* When a game switches the display mode the capture is restarted automatically and the buffer is kept; a few seconds around the switch may be missing.
* Pop-ups and the dashboard never activate themselves, so clicking them cannot minimise the game.
* If the game runs as administrator, also run Instant Replay as administrator (an exe built with `admin` does this automatically). Hotkeys themselves work either way; capture of an elevated window needs it.

## 13. Automatic mode

*System Settings → Automatic mode*: the recorder stays **off** until one of the listed programs (`csgo.exe, cs2.exe, dota2.exe` by default; add with *Add*, or *Running…* to pick from the running programs) is running. *Start recording after (s)* waits for the game to finish its screen-mode switch; *Keep recording after exit (s)* keeps the buffer a little longer; *Check every (s)* is the poll interval. Turning recording off manually always wins. Needs `psutil`.

## 14. FFmpeg: location, download, updates

* **Location** (*FFmpeg location*): `essentials` (folder next to the program), `custom` (any folder with ffmpeg + ffprobe, also a `bin` subfolder), or `path`.
* **Download** (*Download / locate FFmpeg…* or the dialog at first start). Every download first looks up the **newest** release live:
  * *Stable* channel: newest release build — BtbN (GitHub) and gyan.dev (release `zip`, GitHub mirror and direct).
  * *Master* channel: newest git build from BtbN.
  * The sources are tested for speed and tried fastest first; the download uses **8 parallel connections**; progress shows MB/s and time left. SHA-256 is verified where a checksum is published; a bad or corrupt file falls through to the next source. If the lookup site is blocked, direct links are used.
* **Download connections** (*System Settings → FFmpeg location*, 1–32, default 8): the download is split into that many parallel pieces. *Use case:* a fast line is filled completely (4–8 for most home connections, 12–16 for very fast fibre; 1 = a single stream, the most compatible). *Warning:* above about 16 it rarely helps; servers (GitHub, gyan.dev) may throttle or briefly block clients that open many connections, and weak routers or VPNs can become unstable. If a download fails or stalls, lower it to 4 or 1.
* **FFmpeg package** (*auto, essentials, full, gpl, lgpl*):
  * `auto` — the best build for the channel (BtbN gpl, gyan.dev as a second source). Use it unless you need something specific.
  * `essentials` (gyan.dev, stable channel) — small download (about 30 MB); NVENC / AMF / QSV, x264 / x265 and the capture filters are included. *Warning:* some rarely used libraries (extra AV1 / VP9 encoders, special filters) are left out.
  * `full` (gyan.dev, stable channel) — every library, about 100 MB. Use it when you want every encoder or extra filters. *Warning:* bigger download and a bigger `ffmpeg.exe`; not needed to record with NVENC / H.264.
  * `gpl` (BtbN) — static build with all codecs including the GPL ones; the only choice besides `lgpl` on the master channel. *Warning:* GPL licence — fine for personal use, redistributing it carries obligations.
  * `lgpl` (BtbN) — no GPL-only libraries, so **no libx264 / libx265** (NVENC / AMF / QSV still work). *Warning:* if your video codec is `libx264`, recording fails with this package.
  * The *master* channel has no `essentials` / `full` builds (gyan.dev publishes git builds only as 7z); the program says so instead of downloading something else.
  * The package is remembered, so the update check compares like with like and tells you when the selected package differs from the installed one.
* **Updates:** *Check for a newer FFmpeg at start* (on by default) checks in the background; a newer build is announced in the status bar and tray — **nothing is replaced without asking**. *Tools → Check for a newer FFmpeg…* (or the button in System Settings) checks now and offers the update; recording is paused while the files are replaced, then resumes.
* *FFmpeg update channel*: `stable` or `master`.
* *FFmpeg log level* (`auto` = info while the log is at TRACE, otherwise warning), *FFmpeg report file* (writes FFmpeg's own `-report` into `ffmpeg_logs`), *Stats line every (s)*.

## 14b. Resources (CPU, RAM, threads, GPU) and start-up speed

*System Settings → Resources.* Everything is optional; the defaults leave Windows in charge. Change one thing at a time and watch the header (speed, dropped frames).

| Setting | Use case | Warning |
|---|---|---|
| CPU priority of this program / of FFmpeg | Raise FFmpeg to *above normal* if frames drop while gaming; lower this program to *below normal* if the game stutters. | *high* can starve the game when the CPU is saturated; *idle* / *below normal* for FFmpeg causes dropped frames. Normal suits most PCs. |
| Cores for this program / for FFmpeg (`0-3`, `0,2,4-5`) | Keep the recorder off the cores the game uses (game on 0–5, recorder on 6–7). Applied to a running recording at once. | Too few cores make the encoder fall below real time (speed under 1.0x). Cores that do not exist are refused. |
| Encoder threads / filter threads | Limit CPU threads of software encoders (x264 / x265) and filters. | NVENC / AMF hardly use threads. 0 (automatic) is best unless the game needs the cores. |
| Worker threads | Threads for thumbnails and file work. | Applies after a restart. |
| Low disk priority | Keeps the game's disk access first. | Can slow saving on a busy disk. |
| Ring location = memory + *RAM limit for the ring* | The circular buffer lives in RAM: no disk writes while recording and clips are read from memory. | A 5-minute buffer at 12 Mbit/s needs about 0.8 GB; higher bitrates / longer buffers need several GB. If the limit (or 70 % of the free RAM) is too small the ring stays on disk and the log says so. The header of the group shows the size needed for your current settings. |
| NVENC GPU index (`-1` = automatic) + *Detect GPUs* | Multi-GPU PC: let the card that is not rendering the game encode. | Only NVENC takes the index; a wrong index makes FFmpeg fail to start — press Test next to the video codec after changing it. |
| Release memory while in the tray | Returns this program's idle memory to Windows while the window is hidden. | The window needs a moment to re-fill when you show it again. |

**Start-up speed.** The program is built so that recording is running almost at once:

* Recording starts as soon as the window object exists, in a worker thread; everything else (encoder lists, update check) follows afterwards.
* Facts about your FFmpeg (version, encoder / muxer / filter lists, which options it accepts) are read once per FFmpeg build and kept in `pyir_ffmpeg_cache.json`; later starts never launch `ffmpeg.exe` just to ask. (A large static `ffmpeg.exe` needs about a second to start on many PCs — before, this happened several times at every start.)
* The audio-device list is only looked up when you open *System Settings* for the first time (it starts a helper process); recording itself does not need it.
* The previous log is checked cheaply at start (the tail only); the full integrity check stays one click away.
* The log shows `startup: window built … ms after launch` and `startup: recording is running … ms after launch`.

## 15. Logs, integrity, diagnostics

* **Logging level** (System Settings): TRACE (everything, incl. FFmpeg's own output and a progress line every 0.5 s), INFO, WARNING, ERROR. **Changing it discards the current log file** (a warning dialog appears first). The *Show* filter in the Logs tab only changes what is displayed.
* Rotation at a size (default 10 MB, 3 backups, optional gzip); a fresh log per start (the previous run is kept as `pyir.previous.log`).
* **Integrity checkpoints** (line count + CRC32) let *Verify log integrity* detect lost lines, NUL bytes, bad text or a half-written last line. A damaged previous log is kept as `pyir.corrupt-<time>.log`. A full disk or locked file never crashes the program; logging continues in memory and the file is retried.
* **Copy diagnostics / Save diagnostics zip**: version info, settings, Windows fullscreen state, the last 300 log lines (zip: also the config and all log files). Send the zip or `pyir.log` (at TRACE) when something misbehaves.

## 16. Files and folders

Everything lives next to the scripts, or next to the `.exe` for a built program (`PYIR_HOME` environment variable overrides this).

| Item | Purpose |
|---|---|
| `pyir_config.json` | all settings with a description of each |
| `pyir.log`, `pyir.previous.log`, `pyir.1.log` … | logs |
| `essentials\` | `ffmpeg.exe`, `ffprobe.exe`, `pyir_ffmpeg_build.json` (what was installed, for update checks) |
| `Instant Replay\Segments\` | the rolling buffer (`seg_000.ts` …, `_join_*` while saving) |
| `Instant Replay\Clips\` | saved clips |
| `Instant Replay\Segments\ring.ts` | the circular buffer (ring mode, disk); `seg_*` files in segments mode |
| `thumbnails\` | cached thumbnails and dashboard preview copies |
| `pyir_ffmpeg_cache.json` | cached facts about the installed FFmpeg (start-up speed) |
| `clips_meta.json` | program / title per clip |
| `ffmpeg_logs\` | FFmpeg's own reports (optional) |
| `pyir.lock` | single-instance lock |
| `pyir_icon.ico/.png` | program icon (regenerate with `python make_icon_files.py`) |

Folders can be changed under *System Settings → Folders*.

## 17. Console mode

`python pyir_core.py [options]` runs the recorder without the GUI (hotkey = save clip, `Ctrl+C` quits). Options override the config file for this run; `--no-save` keeps the config file untouched. Helpers: `--show-config`, `--list-audio`, `--list-encoders`, `--download-ffmpeg`, `--selftest`, `--verify-log [FILE]`, `--audio NAME`, `--no-audio`. All settings are available as options (Appendix B).

## 18. Building an executable

Files: `pyir.spec` (PyInstaller recipe), `build_pyinstaller.bat`, `build_nuitka.bat`, `pyir_icon.ico`, `make_icon_files.py`, `requirements.txt`.
Run the build in the folder that contains the `pyir_*.py` files, with the same Python that runs the program.

**What an exe does differently:** data (config, logs, clips, `essentials`) is kept **next to the exe**, not in a temporary folder; the audio-device helper runs as `InstantReplay.exe --pyir-probe …`; the icon is bundled; "Start with Windows" starts the exe.
FFmpeg is **not** bundled (licence and size): put `essentials\ffmpeg.exe` + `ffprobe.exe` next to the exe or let the program download it.

### 18.1 PyInstaller — folder build (recommended)
```
pip install pyinstaller
pyinstaller --noconfirm --clean pyir.spec
```
Result: `dist\InstantReplay\InstantReplay.exe` plus `_internal\`. Starts fastest; distribute the whole folder.

### 18.2 PyInstaller — one file
```
set PYIR_ONEFILE=1
pyinstaller --noconfirm --clean pyir.spec
```
Result: `dist\InstantReplay.exe`. Unpacks to `%TEMP%` on every start (a second or two slower; some antivirus tools flag one-file exes more often).

### 18.3 PyInstaller — variations (environment variables read by `pyir.spec`)
| Variable | Effect |
|---|---|
| `PYIR_ONEFILE=1` | single exe instead of a folder |
| `PYIR_CONSOLE=1` | keeps a console window: shows log lines and Python errors (use when an exe closes immediately) |
| `PYIR_ADMIN=1` | embeds a manifest that always asks for administrator rights (needed to capture / control an elevated game) |
| `PYIR_UPX=1` | compress with UPX (UPX must be on PATH; smaller, but more antivirus false positives; avoid for Qt DLLs if you see crashes) |

`build_pyinstaller.bat` wraps this: `build_pyinstaller.bat [folder|onefile] [console] [admin] [upx]`, e.g. `build_pyinstaller.bat onefile admin`.
Without the spec file (equivalent one-liner):
```
pyinstaller --noconfirm --windowed --name InstantReplay --icon pyir_icon.ico ^
  --add-data "pyir_icon.ico;." --add-data "pyir_icon.png;." ^
  --hidden-import pyaudiowpatch --hidden-import PySide6.QtMultimedia --hidden-import PySide6.QtMultimediaWidgets ^
  pyir_gui.py          (add --onefile, --console, --uac-admin as needed)
```
Version information: `pyi-grab_version` / `--version-file`.

### 18.4 Nuitka (compiles to C; faster start of the program code, needs a C compiler)
```
pip install nuitka ordered-set zstandard
build_nuitka.bat                 :: folder  -> build_nuitka\pyir_gui.dist\InstantReplay.exe
build_nuitka.bat onefile         :: single exe
build_nuitka.bat standalone console admin
```
It uses `--enable-plugin=pyside6`, `--windows-icon-from-ico`, data files for the icons, `--windows-console-mode=disable|force`, `--windows-uac-admin`. The first run may offer to download MinGW64 or use Visual Studio Build Tools. Add `--lto=yes` for a smaller, slower-to-build exe.

### 18.5 auto-py-to-exe (GUI front end for PyInstaller)
Script `pyir_gui.py`; *One Directory* (or *One File*); *Window Based (hide the console)*; Icon `pyir_icon.ico`; Additional Files → add `pyir_icon.ico` and `pyir_icon.png` with destination `.`; Advanced → Hidden imports `pyaudiowpatch,PySide6.QtMultimedia,PySide6.QtMultimediaWidgets`; *Run as administrator* if wanted.

### 18.6 After building
* First run: *System Settings → FFmpeg location* = `essentials` and press *Download / locate FFmpeg…*, or copy the files in.
* Antivirus: unsigned PyInstaller / Nuitka exes are sometimes flagged (false positive). Folder builds and Nuitka builds are flagged less often; code signing removes the warning.
* To change the logo edit `_paint_logo` in `pyir_widgets.py`, then run `python make_icon_files.py` and rebuild.
* Test the exe with `build_pyinstaller.bat folder console` first: errors are then visible.

## 19. Troubleshooting

| Symptom | Cause / fix |
|---|---|
| Pill stuck on STARTING / ERROR "FFmpeg cannot start: …" | FFmpeg rejected the command. The message is FFmpeg's own; look at the lines above it in the log. Run the three **Test** buttons. A custom command that is out of date: press **Reset**. |
| `Option thread_queue_size … cannot be applied to input url pipe:0` | Newer FFmpeg no longer accepts that option before an input. Fixed automatically (the option is left out); a custom command containing it is cleaned on start. |
| Stuck in RECOVERING CAPTURE | The capture really keeps dying (game in a mode that cannot be duplicated, GPU reset). Try `gfxcapture` / `gdigrab`, *Fullscreen Windowed*, increase *Frame stall limit*. The log says why (`VIDEO CAPTURE LOST: …`). |
| Clip is black / frozen | Exclusive fullscreen on a capture that cannot see it: use *Test capture now*. |
| No sound | Wrong output device (choose it under *Audio device*), `pyaudiowpatch` missing, or *Audio source = none*. Silence from the device is padded with silence so video never stalls. |
| Sound before the picture | Raise *Audio delay (ms)* a little. |
| Audio error "Too many bits" | The audio bitrate is far above what AAC stereo allows; use 128k–320k. |
| Clip saving fails with a PCM / s302m audio | Fixed: s302m is converted to PCM for the clip. Check the **Segment test**. |
| Alt key "stuck", Esc acts like Alt+Tab | Most likely caused by the old keyboard-hook hotkeys (a hook that swallowed an Alt release). Version 3.1 uses RegisterHotKey and installs no keyboard hook; make sure no old copy of the tool is running, and report it with the log if it still happens. |
| "Hotkey problem … already registered by another program" | Another program owns that combination; pick another one. |
| Encoding speed below 1.0x / dropped frames | Encoder too slow: hardware encoder, lower FPS, lower resolution, faster preset. |
| Dashboard / pop-up minimised my game | Only possible if the app was started *after* the game and the game is in an unusual mode; the overlays are created non-activating. Report with the log. |
| Clips always open in the default player instead of the dashboard | Qt's own player could not open the file. The dashboard now retries (stream, then a compatible preview copy) and logs the reason (`player error …`, `clip facts: …`). If the preview works, the audio format was the problem (PCM in mp4 at an unusual rate is a typical cause): set *Audio in saved clips = aac*. If nothing helps, set *Dashboard player backend* to `windows` and restart; send the `player error` and `clip facts` lines. |
| A save "starts but never finishes", later saves ignored | In older versions a stuck FFmpeg step held the save lock forever. Saves now have timeouts and the lock is always released; the log says `saving failed … did not finish in time`. In ring mode no temporary join file exists any more. |
| `ring … forced evictions` / "the ring is too small" | The ring size is smaller than the data of the buffer (a manual *Ring size* or a very high bitrate). Set *Ring size* to 0 (automatic) or raise it. |
| Update check says "unknown" | The installed FFmpeg was not installed by this tool (no record). Use *Download* once; later checks are exact. |
| Exe closes immediately | Build with `console`, run from a command prompt and read the error. |

## 20. Appendix A — every setting
(GUI label · key in `pyir_config.json` · default · allowed values · meaning. "needs a recording restart" = clears the buffer when changed.)

### FFmpeg and general

| GUI label | Config key | Default | Allowed | What it does |
|---|---|---|---|---|
| FFmpeg location | `ffmpeg_source` | `essentials` | essentials, custom, path | where FFmpeg is taken from: the tool's essentials folder, a folder you choose, or PATH **(needs a recording restart)** |
| FFmpeg folder | `ffmpeg_dir` | (empty) | text | folder that contains ffmpeg and ffprobe (source = custom) **(needs a recording restart)** |
| FFmpeg update channel | `ffmpeg_channel` | `stable` | stable, master | which FFmpeg to download / update to: stable = newest release, master = newest git build (newest features, less tested) |
| FFmpeg package | `ffmpeg_package` | `auto` | auto, essentials, full, gpl, lgpl | which FFmpeg package to download: auto (best for the channel), essentials (small, gyan.dev), full (everything, gyan.dev), gpl (BtbN, all codecs) or lgpl (BtbN, no GPL codecs such as x264 / x265) |
| Download connections | `ffmpeg_connections` | `8` | 1 … 32 | parallel connections used to download FFmpeg (more = faster on a fast line, but servers may throttle or refuse too many) |
| Check for a newer FFmpeg at start | `ffmpeg_check_updates` | on | on / off | check at start whether a newer FFmpeg is out (it is never replaced without asking) |
| FFmpeg log level | `loglevel` | `auto` | auto, quiet, panic, fatal, error, warning, info, verbose, debug, trace | FFmpeg's own log level (auto = info while logging at TRACE, otherwise warning). trace/debug/verbose are extremely chatty. **(needs a recording restart)** |
| FFmpeg report file | `ffmpeg_report` | off | on / off | also let FFmpeg write its own -report file into the ffmpeg_logs folder (full detail for bug reports) **(needs a recording restart)** |
| Stats line every (s, 0 = off) | `stats_interval` | `60` | 0 … 3600 | log an INFO line with encoder stats every N seconds (0 = off) |

### Folders

| GUI label | Config key | Default | Allowed | What it does |
|---|---|---|---|---|
| Working folder | `work_dir` | (empty) | text | working folder (empty = <tool directory>/Instant Replay) **(needs a recording restart)** |
| Buffer folder | `segment_dir` | (empty) | text | rolling buffer folder (empty = <work_dir>/Segments) **(needs a recording restart)** |
| Clips folder | `clip_dir` | (empty) | text | saved clips folder (empty = <work_dir>/Clips) |

### Buffer, clips and file names

| GUI label | Config key | Default | Allowed | What it does |
|---|---|---|---|---|
| Buffer length (s) | `buffer_seconds` | `300` | 10 … 7200 | rolling buffer length in seconds **(needs a recording restart)** |
| Seconds per clip (0 = all) | `save_seconds` | `0` | 0 … 7200 | seconds to save per hotkey press (0 = whole buffer) |
| Save-clip hotkey | `hotkey` | `alt+f10` | text | save-clip hotkey, e.g. alt+f10 |
| File name pattern | `filename_template` | `Replay_{process}_%Y-%m-%d_%H-%M-%S` | text | clip file name, no extension. strftime codes and {process} / {window} (the program that had the focus when you saved) are allowed |
| Clip format | `container` | `mp4` | mp4, mkv | clip container |
| Buffer type | `buffer_mode` | `ring` | ring, segments | rolling buffer: ring = one continuous circular buffer that lets the oldest data go bit by bit, never in 5-second jumps (recommended, MPEG-TS); segments = classic segment files (needed for other containers) **(needs a recording restart)** |
| Ring location | `ring_storage` | `disk` | disk, memory | ring mode: keep the ring in a file on disk, or in memory (RAM): no disk writes while recording and clips are read from memory **(needs a recording restart)** |
| Ring size (MB, 0 = auto) | `ring_size_mb` | `0` | 0 … 65536 | ring mode: size of the ring in MB (0 = automatic, about 1.5 x the data of the buffer length). Too small and the oldest data is dropped early **(needs a recording restart)** |
| mp4 fast-start (slower save) | `clip_faststart` | off | on / off | mp4 clips: move the index to the front so the clip can be streamed (rewrites the whole file: adds seconds to every save) |
| Audio in saved clips | `clip_audio` | `keep` | keep, aac | audio in saved clips: keep = as recorded (PCM stays lossless), aac = convert to AAC 320k (plays everywhere, a little slower) |
| Segment container | `segment_format` | `mpegts` | text | container (muxer) of the rolling-buffer segments: mpegts is the safe default; any other FFmpeg muxer can be typed in and is joined with the concat demuxer **(needs a recording restart)** |
| Add window title to clip name | `filename_include_window` | on | on / off | also append the focused window's title to the clip name (the program name is always appended) |
| Beep when a clip is saved | `notify_sound` | off | on / off | beep when a clip has been saved |
| Write program into file tags | `embed_metadata` | on | on / off | write the focused program and window title into the clip's metadata tags |
| Keep newest N clips (0 = all) | `clip_retention_count` | `0` | 0 … 100000 | keep only the newest N clips (0 = keep all). Older clips in the clips folder are DELETED. |
| Clips folder limit (GB, 0 = off) | `clip_retention_gb` | `0.0` | 0 … 100000 | keep the clips folder under N GB (0 = unlimited). Oldest clips are DELETED first. |
| Record cmd override | `record_cmd_override` | (empty) | text | custom recording (segment) command; empty = automatic **(needs a recording restart)** |
| Save cmd override | `save_cmd_override` | (empty) | text | custom save (concatenation) command; empty = automatic |

### Screen capture and video encoding

| GUI label | Config key | Default | Allowed | What it does |
|---|---|---|---|---|
| Capture method | `capture` | `ddagrab` | ddagrab, gdigrab, gfxcapture, testpattern | ddagrab = Desktop Duplication, gfxcapture = Windows Graphics Capture (FFmpeg 8.1+), gdigrab = GDI polling, testpattern = diagnostic picture **(needs a recording restart)** |
| Capture only program | `capture_window` | (empty) | text | gfxcapture only: capture just this program, e.g. cs2.exe (empty = the whole monitor) **(needs a recording restart)** |
| Monitor | `monitor` | `0` | 0 … 15 | monitor index for ddagrab / gfxcapture (0 = primary) **(needs a recording restart)** |
| Region (gdigrab) | `region` | (empty) | text | gdigrab only: capture area "x,y,WxH" (empty = whole virtual desktop) **(needs a recording restart)** |
| Capture mouse cursor | `draw_mouse` | on | on / off | capture the mouse cursor **(needs a recording restart)** |
| Frame rate (FPS) | `fps` | `60` | 1 … 240 | capture and encode frame rate **(needs a recording restart)** |
| Resolution | `resolution` | `native` | text | output size: "native" or WxH such as 1920x1080 (scaling runs on the CPU) **(needs a recording restart)** |
| Keyframe every (s) | `keyframe_seconds` | `2.0` | 0.5 … 10 | ring mode: seconds between keyframes. A clip always starts on a keyframe, so this is the most the ring keeps beyond the buffer length (smaller = tighter start) **(needs a recording restart)** |
| Auto-recover lost capture | `capture_retry` | on | on / off | when the screen capture is lost (fullscreen game starts, resolution change, UAC prompt ...) restart it automatically and keep the buffer **(needs a recording restart)** |
| Give up after N restarts | `capture_retry_max` | `0` | 0 … 1000 | give up after N failed restarts in a row (0 = never give up) **(needs a recording restart)** |
| Frame stall limit (s) | `capture_stall_seconds` | `4` | 2 … 60 | treat the capture as lost when no new video frame arrived for this many seconds **(needs a recording restart)** |
| Video codec | `video_encoder` | `h264_nvenc` | text | FFmpeg video encoder (any encoder of your FFmpeg build; see the ? help) **(needs a recording restart)** |
| Rate control | `rate_control` | `cbr` | cbr, vbr, cq | rate control: cbr, vbr or cq (constant quality) **(needs a recording restart)** |
| Video bitrate | `video_bitrate` | `12M` | text | video bitrate for cbr/vbr, e.g. 12M or 8000k **(needs a recording restart)** |
| Peak bitrate (VBR) | `max_bitrate` | (empty) | text | vbr peak bitrate (empty = 1.5x video_bitrate) **(needs a recording restart)** |
| Quality (CQ / CRF) | `quality` | `23` | 0 … 63 | quality value for cq mode (CQ/CRF/QP, lower = better) **(needs a recording restart)** |
| Encoder preset | `preset` | (empty) | text | encoder preset (empty = default: nvenc p4, x264/x265 veryfast) **(needs a recording restart)** |
| Tune | `tune` | `auto` | text | encoder tune: auto, none, or a value such as ll, hq, ull, zerolatency, film (nvenc default ll, amf default lowlatency) **(needs a recording restart)** |
| Profile | `profile` | (empty) | text | H.264/HEVC profile, e.g. high, main (empty = encoder default) **(needs a recording restart)** |
| Zero-copy (NVENC) | `zero_copy` | off | on / off | ddagrab/gfxcapture + NVENC only: pass GPU frames directly (fails with 'no encode device' on hybrid-GPU PCs) **(needs a recording restart)** |
| Extra video arguments | `extra_video_args` | (empty) | text | extra FFmpeg output options for the video encoder (space separated) **(needs a recording restart)** |

### Audio

| GUI label | Config key | Default | Allowed | What it does |
|---|---|---|---|---|
| Audio source | `audio_source` | `wasapi` | wasapi, dshow, none | wasapi = desktop audio loopback, dshow = a DirectShow input device, none = no audio **(needs a recording restart)** |
| Audio device | `audio_device` | (empty) | text | wasapi: part of the output device name to record (empty = Windows default output) **(needs a recording restart)** |
| Follow Windows default output | `follow_default_audio` | on | on / off | when audio_device is empty, follow changes of the Windows default output device **(needs a recording restart)** |
| Check default every (s) | `audio_follow_interval` | `5` | 2 … 300 | seconds between default-device checks **(needs a recording restart)** |
| DirectShow device | `dshow_device` | (empty) | text | dshow only: exact DirectShow audio device name **(needs a recording restart)** |
| Audio codec | `audio_codec` | `aac` | text | FFmpeg audio encoder (any encoder of your build; see the ? help) **(needs a recording restart)** |
| Audio bitrate | `audio_bitrate` | `160k` | text | audio bitrate, e.g. 160k (AAC stereo tops out near 320k) **(needs a recording restart)** |
| Sample rate (Hz) | `audio_sample_rate` | `48000` | 22050, 32000, 44100, 48000, 96000 | audio sample rate in Hz **(needs a recording restart)** |
| Channels | `audio_channels` | `2` | 1, 2, 6 | audio channels in the clip **(needs a recording restart)** |
| Volume change (dB) | `audio_gain_db` | `0.0` | -30 … 30 | volume change in dB (0 = unchanged) **(needs a recording restart)** |
| Audio delay (ms) | `audio_offset_ms` | `0` | 0 … 2000 | delay audio by N ms if the sound plays BEFORE the picture (keep small) **(needs a recording restart)** |
| Extra audio arguments | `extra_audio_args` | (empty) | text | extra FFmpeg output options for the audio encoder (space separated) **(needs a recording restart)** |

### Behaviour, hotkeys, tray

| GUI label | Config key | Default | Allowed | What it does |
|---|---|---|---|---|
| Turn Instant Replay on at launch | `record_on_launch` | on | on / off | turn Instant Replay on when the app starts |
| Close button hides to tray | `close_to_tray` | on | on / off | closing the window keeps the app running in the tray |
| Start hidden in the tray | `start_minimized` | off | on / off | start hidden in the tray |
| Start with Windows | `start_with_windows` | off | on / off | start the app when you sign in to Windows |
| Tray notifications | `tray_notifications` | on | on / off | show tray balloon messages (errors, still-running hint) |
| Recording on / off hotkey | `toggle_hotkey` | `f8` | text | hotkey that turns recording on / off |
| Tray icon animation | `tray_animation` | `pulse` | off, pulse, blink, pulse+blink | tray icon while recording: off, pulse (fade in / out), blink, or pulse+blink |
| Tray animation cycle (ms) | `tray_anim_period_ms` | `1400` | 400 … 6000 | length of one tray animation cycle in milliseconds |

### Resources

| GUI label | Config key | Default | Allowed | What it does |
|---|---|---|---|---|
| CPU priority of this program | `proc_priority` | `normal` | idle, below_normal, normal, above_normal, high | CPU priority of this program |
| CPU priority of FFmpeg | `ffmpeg_priority` | `normal` | idle, below_normal, normal, above_normal, high | CPU priority of the recording FFmpeg |
| Cores for this program | `cpu_affinity` | (empty) | text | CPU cores this program may use, e.g. 0-3 or 0,2,4-5 (empty = all) |
| Cores for FFmpeg | `ffmpeg_affinity` | (empty) | text | CPU cores the recording FFmpeg may use, e.g. 6-7 (empty = all) |
| Encoder threads (0 = auto) | `encoder_threads` | `0` | 0 … 64 | threads for the video encoder (0 = automatic) **(needs a recording restart)** |
| Filter threads (0 = auto) | `filter_threads` | `0` | 0 … 64 | threads for FFmpeg's video filters (0 = automatic) **(needs a recording restart)** |
| Worker threads | `background_threads` | `2` | 1 … 8 | worker threads for thumbnails and file work |
| Low disk priority | `low_io_priority` | off | on / off | low disk-I/O priority for this program (the game keeps first access to the disk) |
| RAM limit for the ring (MB, 0 = none) | `ram_limit_mb` | `0` | 0 … 262144 | maximum RAM the memory ring may use (0 = no limit); a larger ring falls back to disk **(needs a recording restart)** |
| NVENC GPU index (-1 = auto) | `gpu_encoder_index` | `-1` | -1 … 15 | NVENC only: which GPU encodes (-1 = automatic) **(needs a recording restart)** |
| Release memory while in the tray | `trim_memory_in_tray` | off | on / off | release this program's working memory while it is hidden in the tray |

### Logging

| GUI label | Config key | Default | Allowed | What it does |
|---|---|---|---|---|
| Logging level | `log_level` | `INFO` | TRACE, INFO, WARNING, ERROR | logging level written to the log file and shown in the app (changing it discards the current log) |
| Rotate at size (MB) | `log_max_size_mb` | `10.0` | 0.1 … 500 | rotate the log file when it reaches this size in MB |
| Rotated files to keep | `log_backups` | `3` | 0 … 20 | number of rotated log files to keep (0 = just restart the file) |
| Compress rotated files (gzip) | `log_compress` | off | on / off | gzip rotated log files |
| Fresh log on every start | `log_rotate_on_start` | on | on / off | keep the previous run's log as pyir.previous.log and start a fresh pyir.log (off = append to the existing log) |
| Integrity checkpoints | `log_integrity` | on | on / off | write integrity checkpoints (line count + CRC32) so corruption can be detected later |
| Force to disk every (s) | `log_fsync_seconds` | `5` | 1 … 60 | force the log to disk at most this many seconds after a line was written |

### Dashboard

| GUI label | Config key | Default | Allowed | What it does |
|---|---|---|---|---|
| Dashboard hotkey | `dashboard_hotkey` | `alt+f9` | text | hotkey that opens / closes the clips dashboard |
| Dashboard screen | `dashboard_monitor` | `0` | 0 … 15 | screen the dashboard covers (0 = primary) |
| Transparency (1.0 = solid) | `dashboard_opacity` | `1.0` | 0.3 … 1 | dashboard transparency: 1.0 = solid, lower = see-through |
| Background colour | `dashboard_bg_color` | `#0b0d11` | text | dashboard background colour |
| Fade-in (ms) | `dashboard_fade_in_ms` | `220` | 0 … 3000 | dashboard fade-in time (0 = instant) |
| Fade-out (ms) | `dashboard_fade_out_ms` | `220` | 0 … 3000 | dashboard fade-out time (0 = instant) |
| Thumbnail size | `dashboard_thumb_size` | `medium` | small, medium, large | thumbnail size |
| Default sort | `dashboard_sort` | `newest` | newest, oldest, largest | default sort order |
| Player volume (%) | `dashboard_volume` | `70` | 0 … 100 | initial player volume (%) |
| Dashboard player backend | `player_backend` | `auto` | auto, ffmpeg, windows | video player used inside the dashboard: auto = Qt default, ffmpeg = Qt's FFmpeg backend, windows = Windows Media Foundation (needs a restart) |
| Default player as last resort | `dashboard_external_fallback` | on | on / off | when a clip cannot be played in the dashboard even after the automatic retries, open it in the default player |
| Keyboard control over games | `dashboard_capture_keys` | on | on / off | while the dashboard is open over a fullscreen game, use Esc / arrows / Enter / Space globally (the game does not receive them) |
| Overlays over fullscreen games | `overlay_fullscreen_mode` | `show` | show, sound, off | overlays over an exclusive-fullscreen game: show them (never takes focus), only play a sound, or stay off |

### Pop-ups

| GUI label | Config key | Default | Allowed | What it does |
|---|---|---|---|---|
| Pop-up when saving starts | `save_popup_start` | on | on / off | show a 'Saving clip' pop-up the moment the save hotkey is pressed |
| Pop-up when recording is turned on / off | `toggle_popup` | on | on / off | show a pop-up when recording is turned on or off |
| On / off pop-up visible for (s) | `toggle_popup_duration` | `2.0` | 0.5 … 15 | seconds the on / off pop-up stays visible |
| Show clip-recorded overlay | `notifier_enabled` | on | on / off | show the 'clip recorded' overlay |
| Position preset | `notifier_position` | `bottom-right` | top-left, top-right, bottom-left, bottom-right, custom | overlay position preset |
| X (px) | `notifier_x` | `100` | -20000 … 20000 | overlay X in screen pixels (position = custom) |
| Y (px) | `notifier_y` | `100` | -20000 … 20000 | overlay Y in screen pixels (position = custom) |
| Edge margin (px) | `notifier_margin` | `24` | 0 … 500 | distance from the screen edge for presets (px) |
| Visible for (s) | `notifier_duration` | `5.0` | 1 … 30 | seconds the overlay stays visible |
| Screen | `notifier_monitor` | `0` | 0 … 15 | screen for the overlay presets (0 = primary) |
| Show thumbnail | `notifier_thumbnail` | on | on / off | show a thumbnail in the overlay |
| Transparency (1.0 = solid) | `notifier_opacity` | `0.95` | 0.2 … 1 | overlay transparency: 1.0 = solid, lower = see-through |
| Size (%) | `notifier_scale` | `100` | 60 … 250 | overlay size in percent |
| Animation | `notifier_animation` | `fade` | fade, slide, roll, none | appear / disappear animation |
| Roll-in edge | `notifier_roll_edge` | `auto` | auto, left, right, top, bottom | roll animation: which screen edge the pop-up rolls out of and back into (auto = nearest side edge) |
| Fade-in (ms) | `notifier_fade_in_ms` | `180` | 0 … 3000 | overlay fade-in time |
| Fade-out (ms) | `notifier_fade_out_ms` | `450` | 0 … 3000 | overlay fade-out time |
| Show program name | `notifier_show_process` | on | on / off | show the focused program's name in the overlay |
| Corner radius (px) | `notifier_corner_radius` | `12` | 0 … 40 | overlay corner radius (px) |
| Accent colour | `notifier_accent` | `#3ecf8e` | text | overlay accent colour |
| Click action | `notifier_click_action` | `dashboard` | dashboard, folder, none | what clicking the overlay does |

### Automatic mode

| GUI label | Config key | Default | Allowed | What it does |
|---|---|---|---|---|
| Enable automatic mode | `auto_mode` | off | on / off | keep Instant Replay off until one of the listed programs is running |
| Auto processes | `auto_processes` | `csgo.exe, cs2.exe, dota2.exe` | text | comma separated program names that switch recording on |
| Start recording after (s) | `auto_start_delay` | `15` | 0 … 300 | seconds to wait after the program appeared before recording starts (lets a game finish its screen-mode switch) |
| Keep recording after exit (s) | `auto_stop_delay` | `10` | 0 … 600 | seconds to keep recording after the program closed |
| Check every (s) | `auto_poll_interval` | `2` | 1 … 30 | seconds between program checks |

## 21. Appendix B — every command-line option (console mode)
Boolean options also accept `--no-<name>`.

| Option | Setting |
|---|---|
| `--ffmpeg-source` | FFmpeg location |
| `--ffmpeg-dir` | FFmpeg folder |
| `--ffmpeg-channel` | FFmpeg update channel |
| `--ffmpeg-package` | FFmpeg package |
| `--ffmpeg-connections` | Download connections |
| `--ffmpeg-check-updates` / `--no-ffmpeg-check-updates` | Check for a newer FFmpeg at start |
| `--loglevel` | FFmpeg log level |
| `--ffmpeg-report` / `--no-ffmpeg-report` | FFmpeg report file |
| `--stats-interval`, `--stats` | Stats line every (s, 0 = off) |
| `--work-dir` | Working folder |
| `--segment-dir` | Buffer folder |
| `--clip-dir` | Clips folder |
| `--buffer-seconds`, `--buffer` | Buffer length (s) |
| `--save-seconds` | Seconds per clip (0 = all) |
| `--hotkey` | Save-clip hotkey |
| `--filename-template` | File name pattern |
| `--container` | Clip format |
| `--buffer-mode` | Buffer type |
| `--ring-storage` | Ring location |
| `--ring-size-mb` | Ring size (MB, 0 = auto) |
| `--clip-faststart` / `--no-clip-faststart` | mp4 fast-start (slower save) |
| `--clip-audio` | Audio in saved clips |
| `--segment-format` | Segment container |
| `--filename-include-window` / `--no-filename-include-window` | Add window title to clip name |
| `--notify-sound` / `--no-notify-sound` | Beep when a clip is saved |
| `--embed-metadata` / `--no-embed-metadata` | Write program into file tags |
| `--clip-retention-count` | Keep newest N clips (0 = all) |
| `--clip-retention-gb` | Clips folder limit (GB, 0 = off) |
| `--record-cmd-override` | Record cmd override |
| `--save-cmd-override` | Save cmd override |
| `--capture` | Capture method |
| `--capture-window` | Capture only program |
| `--monitor` | Monitor |
| `--region` | Region (gdigrab) |
| `--draw-mouse` / `--no-draw-mouse` | Capture mouse cursor |
| `--fps` | Frame rate (FPS) |
| `--resolution` | Resolution |
| `--keyframe-seconds` | Keyframe every (s) |
| `--capture-retry` / `--no-capture-retry` | Auto-recover lost capture |
| `--capture-retry-max` | Give up after N restarts |
| `--capture-stall-seconds` | Frame stall limit (s) |
| `--video-encoder`, `--encoder` | Video codec |
| `--rate-control` | Rate control |
| `--video-bitrate`, `--bitrate` | Video bitrate |
| `--max-bitrate` | Peak bitrate (VBR) |
| `--quality` | Quality (CQ / CRF) |
| `--preset` | Encoder preset |
| `--tune` | Tune |
| `--profile` | Profile |
| `--zero-copy` / `--no-zero-copy` | Zero-copy (NVENC) |
| `--extra-video-args` | Extra video arguments |
| `--audio-source`, `--audio-backend` | Audio source |
| `--audio-device` | Audio device |
| `--follow-default-audio` / `--no-follow-default-audio` | Follow Windows default output |
| `--audio-follow-interval` | Check default every (s) |
| `--dshow-device` | DirectShow device |
| `--audio-codec` | Audio codec |
| `--audio-bitrate` | Audio bitrate |
| `--audio-sample-rate` | Sample rate (Hz) |
| `--audio-channels` | Channels |
| `--audio-gain-db` | Volume change (dB) |
| `--audio-offset-ms` | Audio delay (ms) |
| `--extra-audio-args` | Extra audio arguments |
| `--record-on-launch` / `--no-record-on-launch` | Turn Instant Replay on at launch |
| `--close-to-tray` / `--no-close-to-tray` | Close button hides to tray |
| `--start-minimized` / `--no-start-minimized` | Start hidden in the tray |
| `--start-with-windows` / `--no-start-with-windows` | Start with Windows |
| `--tray-notifications` / `--no-tray-notifications` | Tray notifications |
| `--proc-priority` | CPU priority of this program |
| `--ffmpeg-priority` | CPU priority of FFmpeg |
| `--cpu-affinity` | Cores for this program |
| `--ffmpeg-affinity` | Cores for FFmpeg |
| `--encoder-threads` | Encoder threads (0 = auto) |
| `--filter-threads` | Filter threads (0 = auto) |
| `--background-threads` | Worker threads |
| `--low-io-priority` / `--no-low-io-priority` | Low disk priority |
| `--ram-limit-mb` | RAM limit for the ring (MB, 0 = none) |
| `--gpu-encoder-index` | NVENC GPU index (-1 = auto) |
| `--trim-memory-in-tray` / `--no-trim-memory-in-tray` | Release memory while in the tray |
| `--log-level` | Logging level |
| `--log-max-size-mb` | Rotate at size (MB) |
| `--log-backups` | Rotated files to keep |
| `--log-compress` / `--no-log-compress` | Compress rotated files (gzip) |
| `--log-rotate-on-start` / `--no-log-rotate-on-start` | Fresh log on every start |
| `--log-integrity` / `--no-log-integrity` | Integrity checkpoints |
| `--log-fsync-seconds` | Force to disk every (s) |
| `--toggle-hotkey` | Recording on / off hotkey |
| `--save-popup-start` / `--no-save-popup-start` | Pop-up when saving starts |
| `--toggle-popup` / `--no-toggle-popup` | Pop-up when recording is turned on / off |
| `--toggle-popup-duration` | On / off pop-up visible for (s) |
| `--tray-animation` | Tray icon animation |
| `--tray-anim-period-ms` | Tray animation cycle (ms) |
| `--dashboard-hotkey` | Dashboard hotkey |
| `--dashboard-monitor` | Dashboard screen |
| `--dashboard-opacity` | Transparency (1.0 = solid) |
| `--dashboard-bg-color` | Background colour |
| `--dashboard-fade-in-ms` | Fade-in (ms) |
| `--dashboard-fade-out-ms` | Fade-out (ms) |
| `--dashboard-thumb-size` | Thumbnail size |
| `--dashboard-sort` | Default sort |
| `--dashboard-volume` | Player volume (%) |
| `--player-backend` | Dashboard player backend |
| `--dashboard-external-fallback` / `--no-dashboard-external-fallback` | Default player as last resort |
| `--dashboard-capture-keys` / `--no-dashboard-capture-keys` | Keyboard control over games |
| `--overlay-fullscreen-mode` | Overlays over fullscreen games |
| `--notifier-enabled` / `--no-notifier-enabled` | Show clip-recorded overlay |
| `--notifier-position` | Position preset |
| `--notifier-x` | X (px) |
| `--notifier-y` | Y (px) |
| `--notifier-margin` | Edge margin (px) |
| `--notifier-duration` | Visible for (s) |
| `--notifier-monitor` | Screen |
| `--notifier-thumbnail` / `--no-notifier-thumbnail` | Show thumbnail |
| `--notifier-opacity` | Transparency (1.0 = solid) |
| `--notifier-scale` | Size (%) |
| `--notifier-animation` | Animation |
| `--notifier-roll-edge` | Roll-in edge |
| `--notifier-fade-in-ms` | Fade-in (ms) |
| `--notifier-fade-out-ms` | Fade-out (ms) |
| `--notifier-show-process` / `--no-notifier-show-process` | Show program name |
| `--notifier-corner-radius` | Corner radius (px) |
| `--notifier-accent` | Accent colour |
| `--notifier-click-action` | Click action |
| `--auto-mode` / `--no-auto-mode` | Enable automatic mode |
| `--auto-processes` | Auto processes |
| `--auto-start-delay` | Start recording after (s) |
| `--auto-stop-delay` | Keep recording after exit (s) |
| `--auto-poll-interval` | Check every (s) |

## 22. Appendix C — placeholders, log components, hotkey names

**Recording command placeholders:** `{ffmpeg}` path of ffmpeg.exe · `{segment_dir}` buffer folder · `{segment_wrap}` number of ring files · `{segment_start}` first file number of this run · `{ts_offset}` timeline offset after a capture restart · `{pcm_rate}`, `{pcm_channels}` format of the piped desktop audio.
**Save command placeholders:** `{ffmpeg}` · `{input_opts}` (`-f concat -safe 0` for non-TS segments, otherwise nothing) · `{input}` joined buffer or list file · `{trim}` (`-t …`, drops the half-written last 0.1 s) · `{metadata}` tag options · `{output}` clip file.
**File name tokens:** `{process}`, `{window}`, and any `strftime` code.

**Log components:** `app`, `gui`, `engine`, `audio`, `ffmpeg`, `clips`, `thumbs`, `watch`, `overlay`, `log`, `qt`. Lines starting `[ffmpeg]` are FFmpeg's own output.

**Hotkey names:** modifiers `alt`, `ctrl`, `shift`, `windows`; keys `a`–`z`, `0`–`9`, `f1`–`f24`, `esc`, `enter`, `space`, `tab`, `backspace`, `delete`, `insert`, `home`, `end`, `page up`, `page down`, `left`, `up`, `right`, `down`, `print screen`, `pause`, `scroll lock`, `num 0`–`num 9`, and `- = , . / ; ' [ ] \ ``. Example: `alt+shift+r`.
