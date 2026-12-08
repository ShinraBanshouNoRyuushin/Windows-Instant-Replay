"""Static help content for the codec / parameter help window (no Qt, no FFmpeg calls)."""

from __future__ import annotations

# name -> (title, what it is, best use case, strengths / caveats, example options)
VIDEO_NOTES: dict[str, tuple[str, str, str, str, str]] = {
    "h264_nvenc": ("H.264 on NVIDIA GPUs (NVENC)", "Hardware H.264 encoder on the GPU's video engine.",
                   "Game recording with almost no FPS cost.",
                   "Needs a GeForce GTX 600+ / RTX card and a current driver. Quality per bit is a little "
                   "below x264 'slow', but it is real-time at 4K60. Works in the rolling MPEG-TS buffer.",
                   "-c:v h264_nvenc -preset p4 -tune ll -rc cbr -b:v 12M -forced-idr 1"),
    "hevc_nvenc": ("H.265 / HEVC on NVIDIA GPUs", "Hardware HEVC encoder (NVENC).",
                   "Smaller files at the same quality (about 30-40% less than H.264).",
                   "Some browsers / editors cannot play HEVC. MP4 clips get the hvc1 tag automatically.",
                   "-c:v hevc_nvenc -preset p5 -rc vbr -b:v 8M -maxrate 12M"),
    "av1_nvenc": ("AV1 on NVIDIA RTX 40+", "Hardware AV1 encoder.", "Best compression on new RTX cards.",
                  "MPEG-TS cannot carry AV1, so it does not work with the rolling buffer.",
                  "-c:v av1_nvenc -preset p5 -cq 30"),
    "h264_amf": ("H.264 on AMD GPUs (AMF)", "Hardware H.264 encoder for Radeon GPUs.",
                 "Game recording on AMD graphics.", "Use -usage lowlatency for real-time capture.",
                 "-c:v h264_amf -usage lowlatency -rc cbr -b:v 12M"),
    "hevc_amf": ("H.265 / HEVC on AMD GPUs", "Hardware HEVC encoder (AMF).", "Smaller files on AMD GPUs.",
                 "Same notes as H.264 AMF.", "-c:v hevc_amf -usage lowlatency -rc vbr_peak -b:v 8M"),
    "h264_qsv": ("H.264 on Intel iGPU (Quick Sync)", "Hardware H.264 encoder on Intel graphics.",
                 "Recording on laptops / PCs with an Intel iGPU.", "Frames travel through system memory here.",
                 "-c:v h264_qsv -preset veryfast -b:v 10M"),
    "hevc_qsv": ("H.265 / HEVC on Intel iGPU", "Hardware HEVC via Quick Sync.", "Smaller files on Intel GPUs.",
                 "", "-c:v hevc_qsv -b:v 8M"),
    "libx264": ("H.264 software encoder (x264)", "The reference CPU H.264 encoder.",
                "Best quality per bit and works everywhere; costs CPU.",
                "Use ultrafast / superfast / veryfast presets while gaming. Safe in the rolling buffer.",
                "-c:v libx264 -preset veryfast -b:v 12M -maxrate 12M -bufsize 12M"),
    "libx265": ("H.265 software encoder (x265)", "CPU HEVC encoder.", "Small files; heavy on the CPU.",
                "Too slow for real-time 1080p60 on most PCs unless the preset is ultrafast.",
                "-c:v libx265 -preset ultrafast -crf 26"),
    "libsvtav1": ("AV1 (SVT-AV1)", "Fast CPU AV1 encoder.", "Archival-quality small files.",
                  "MPEG-TS cannot carry AV1: not usable for the rolling buffer.", "-c:v libsvtav1 -crf 35"),
    "mpeg4": ("MPEG-4 Part 2", "Old DivX/Xvid-style codec built into FFmpeg.", "Very old players.",
              "Poor compression. Works in MPEG-TS.", "-c:v mpeg4 -b:v 15M"),
    "mpeg2video": ("MPEG-2", "DVD / broadcast codec.", "Legacy broadcast gear.", "Large files.",
                   "-c:v mpeg2video -b:v 25M"),
    "prores_ks": ("Apple ProRes", "Intra-frame editing codec.", "Editing, not recording a buffer.",
                  "Huge files; not carried by MPEG-TS.", "-c:v prores_ks -profile:v 3"),
    "ffv1": ("FFV1 lossless", "Lossless archival codec.", "Master copies.", "Huge; not carried by MPEG-TS.",
             "-c:v ffv1"),
}
AUDIO_NOTES: dict[str, tuple[str, str, str, str, str]] = {
    "aac": ("AAC (FFmpeg native)", "The default, universally playable lossy codec.",
            "Everything: games, sharing, MP4.", "128k-192k is transparent for most content; above ~320k "
            "stereo FFmpeg clamps the value.", "-c:a aac -b:a 160k -ar 48000 -ac 2"),
    "libfdk_aac": ("AAC (Fraunhofer FDK)", "Higher quality AAC encoder.", "Best AAC quality.",
                   "Only in FFmpeg builds that include it (not the standard downloads).",
                   "-c:a libfdk_aac -b:a 160k"),
    "libmp3lame": ("MP3 (LAME)", "Classic MP3.", "Old players.", "Needs more bitrate than AAC for equal quality.",
                   "-c:a libmp3lame -b:a 192k"),
    "mp3": ("MP3", "Alias for libmp3lame.", "Old players.", "", "-c:a libmp3lame -b:a 192k"),
    "ac3": ("Dolby Digital (AC-3)", "Surround codec for TVs and receivers.", "Home theatre playback.",
            "Bitrate is typically 192k-640k.", "-c:a ac3 -b:a 384k"),
    "eac3": ("Dolby Digital Plus", "More efficient AC-3.", "Streaming devices.", "", "-c:a eac3 -b:a 256k"),
    "libopus": ("Opus", "Best quality per bit at low bitrates.", "Voice and music at 96k-128k.",
                "Always 48 kHz internally. Some players do not accept Opus in MP4.", "-c:a libopus -b:a 128k"),
    "libvorbis": ("Vorbis", "Open lossy codec.", "WebM / Ogg.", "Not carried by MPEG-TS.", "-c:a libvorbis -q:a 5"),
    "flac": ("FLAC lossless", "Lossless compression.", "Archival audio.", "Not carried by MPEG-TS; bitrate is ignored.",
             "-c:a flac"),
    "pcm_s16le": ("PCM 16-bit", "Uncompressed audio.", "Editing.", "Large; bitrate is ignored. Fine in MPEG-TS.",
                  "-c:a pcm_s16le"),
    "mp2": ("MP2", "Broadcast audio.", "Legacy broadcast.", "", "-c:a mp2 -b:a 192k"),
}

# parameter, FFmpeg option, kind, meaning, typical values, example / use case
VIDEO_PARAMS: list[tuple[str, str, str, str, str]] = [
    ("Frame rate (FPS)", "-r  /  framerate=", "How many pictures per second.",
     "30, 60, 120", "60 for fast games, 30 for desktop. Higher FPS needs a higher bitrate."),
    ("Resolution", "-vf scale=W:H", "Output picture size.", "native, 1920x1080, 1280x720",
     "Scaling runs on the CPU. Keep 'native' unless files are too big."),
    ("Video bitrate", "-b:v", "Target data rate of the video.", "8M-20M for 1080p60, 25M-50M for 1440p/4K",
     "12M is a good 1080p60 default; clips are about 1.5 MB per second at 12M."),
    ("Rate control: CBR", "-rc cbr  (-b:v = -maxrate)", "Constant bitrate: predictable size, steady quality.",
     "cbr", "Best for a rolling buffer: the disk usage is predictable."),
    ("Rate control: VBR", "-rc vbr -b:v X -maxrate Y", "Variable bitrate: spends bits where the picture is busy.",
     "vbr", "Better quality per MB than CBR; size varies with the action."),
    ("Rate control: CQ / CRF", "-cq / -crf / -global_quality / -qp", "Constant quality: you choose the quality, "
     "the size follows.", "18-28 (lower = better)", "x264/x265: -crf 23. NVENC: -cq 28. File size is unpredictable."),
    ("Peak bitrate", "-maxrate / -bufsize", "Upper limit for VBR bursts.", "1.5x-2x the bitrate",
     "-b:v 8M -maxrate 12M -bufsize 16M"),
    ("Preset", "-preset", "Speed vs. compression trade-off.", "nvenc p1-p7, x264 ultrafast-veryslow",
     "NVENC p4 balances speed and quality. x264 veryfast keeps CPU use low while gaming."),
    ("Tune", "-tune", "Optimises for a use case.", "ll (low latency), hq, zerolatency, film",
     "NVENC: -tune ll. x264: -tune zerolatency lowers latency but costs quality."),
    ("Profile", "-profile:v", "Feature set the decoder must support.", "baseline, main, high",
     "high for H.264 on modern devices; main10 for 10-bit HEVC."),
    ("Keyframes", "-force_key_frames expr:gte(t,n_forced*5)",
     "A full picture every 5 s so each buffer segment starts cleanly.", "fixed by the tool",
     "Do not change this when you edit the recording command."),
    ("Extra arguments", "any FFmpeg output option", "Appended to the encoder options.", "-bf 2  -g 120",
     "Example: -bf 2 sets two B-frames; -g 120 sets the keyframe distance."),
]
AUDIO_PARAMS: list[tuple[str, str, str, str, str]] = [
    ("Audio bitrate", "-b:a", "Data rate of the audio.", "96k-320k", "160k is transparent for most games."),
    ("Sample rate", "-ar", "Samples per second.", "44100, 48000", "48000 matches video and Windows' default."),
    ("Channels", "-ac", "1 = mono, 2 = stereo, 6 = 5.1.", "2", "Surround sources are down-mixed to the chosen value."),
    ("Volume change", "-af volume=XdB", "Louder or quieter.", "-6 to +6 dB", "+3 dB when game audio is quiet."),
    ("Audio delay", "tool setting (silence at the start)", "Fixes sound that plays before the picture.",
     "0-200 ms", "Keep it small; a large delay can stall the video capture."),
    ("Resampling", "-af aresample=async=1000", "Keeps audio on the clock when the source stalls.", "fixed by the tool",
     "Needed because desktop loopback sends no data during silence."),
]

GENERAL_NOTES = (
    "The rolling buffer is written as MPEG-TS segments. MPEG-TS can carry H.264, H.265/HEVC, MPEG-2, "
    "MPEG-4 video and AAC, MP3, MP2, AC-3, E-AC-3, Opus or PCM audio. Other codecs (VP9, AV1, ProRes, FFV1, "
    "FLAC, Vorbis ...) can be typed in, but will most likely fail to record."
)


# ---------------------------------------------------------------------------------------------
# segment containers (the muxer that writes the rolling buffer files)
# ---------------------------------------------------------------------------------------------
SEGMENT_NOTES: dict[str, tuple[str, str, str, str, str]] = {
    "mpegts": ("MPEG Transport Stream (.ts)", "Broadcast container made of small self-contained packets.",
               "The default for the rolling buffer.",
               "Survives being cut at any moment (an unfinished segment is still readable), segments can be "
               "glued together byte for byte, so saving a clip is instant. Carries H.264 / HEVC / MPEG-2 / "
               "MPEG-4 video and AAC / MP3 / AC-3 / Opus audio. Plain PCM is not allowed: the recorder uses "
               "s302m (48 kHz) instead. No AV1 / VP9.",
               "-f segment -segment_format mpegts  ->  seg_000.ts"),
    "matroska": ("Matroska (.mkv)", "Flexible open container.", "Codecs MPEG-TS cannot carry (AV1, VP9, FLAC, PCM).",
                 "Segments are joined with the concat demuxer (slightly slower save). The newest segment is "
                 "ignored while it is being written.", "-segment_format matroska  ->  seg_000.mkv"),
    "mp4": ("MP4 (.mp4)", "The usual video container.", "Maximum compatibility of the segments themselves.",
            "Each segment is finalised when it closes; the one being written is unreadable, so the newest "
            "5 seconds are skipped when saving. Concat demuxer join.", "-segment_format mp4  ->  seg_000.mp4"),
    "mov": ("QuickTime MOV (.mov)", "MP4's older sibling.", "ProRes and other QuickTime codecs.",
            "Same behaviour as MP4.", "-segment_format mov"),
    "nut": ("NUT (.nut)", "FFmpeg's own simple container.", "Experiments, almost any codec.",
            "Few players read it; fine for a buffer that is remuxed on save. Concat demuxer join.",
            "-segment_format nut"),
    "mpeg": ("MPEG Program Stream (.mpg)", "DVD-style container.", "MPEG-2 / MPEG-1 material.",
             "Can be joined byte for byte. Supports few modern codecs.", "-segment_format mpeg"),
    "flv": ("Flash Video (.flv)", "Streaming container (RTMP).", "Compatibility with streaming tools.",
            "H.264 + AAC only in practice. Concat demuxer join.", "-segment_format flv"),
    "avi": ("AVI (.avi)", "Very old container.", "Legacy players.", "Poor with B-frames and modern audio.",
            "-segment_format avi"),
    "webm": ("WebM (.webm)", "Matroska subset for the web.", "VP8 / VP9 / AV1 with Opus / Vorbis.",
             "Does not accept H.264 or AAC.", "-segment_format webm"),
    "ogg": ("Ogg (.ogg)", "Open audio-centric container.", "Audio only experiments.", "No H.264.",
            "-segment_format ogg"),
    "asf": ("ASF / WMV (.wmv)", "Windows Media container.", "Legacy Windows Media.", "Few codecs.",
            "-segment_format asf"),
}
SEGMENT_PARAMS: list[tuple[str, str, str, str, str]] = [
    ("Segment container", "-segment_format", "File format of every buffer file.", "mpegts, matroska, mp4",
     "Use the Test button: it records 1.5 s with your video and audio codec and reads it back with ffprobe."),
    ("Segment length", "-segment_time", "Seconds per file (fixed at 5 by the tool).", "5",
     "Keyframes are forced on the same grid so every file starts cleanly."),
    ("Ring buffer size", "-segment_wrap", "Number of files before the oldest is overwritten.",
     "buffer length / 5 + 2", "300 s buffer -> 62 files."),
    ("First file number", "-segment_start_number", "Where numbering continues after a capture restart.", "0 ...",
     "Written by the tool: a restart keeps the buffer."),
    ("Timeline offset", "-output_ts_offset", "Shifts timestamps so a restarted capture continues the old timeline.",
     "0.000 ...", "Always present; 0.000 on a fresh start."),
    ("Experimental codecs", "-strict -2", "Allows encoders FFmpeg marks experimental (s302m, native opus).", "-2",
     "Added automatically in front of the output when the audio codec needs it."),
]

# ---------------------------------------------------------------------------------------------
# capture engines
# ---------------------------------------------------------------------------------------------
CAPTURE_NOTES: dict[str, tuple[str, str, str, str, str]] = {
    "ddagrab": ("Desktop Duplication (ddagrab)", "FFmpeg source filter built on the DXGI Desktop Duplication API; "
                "frames stay on the GPU as D3D11 textures.",
                "Default choice: lowest CPU use, up to 240 fps, works with NVENC / AMF / QSV.",
                "Captures one whole monitor. Windowed, borderless and (on your tests) exclusive-fullscreen games "
                "were captured. Needs the 'hwdownload' step before CPU filters, which the tool adds. Loses the "
                "picture when the display mode changes (DXGI_ERROR_ACCESS_LOST): the recorder restarts the "
                "capture and keeps the buffer. Cannot capture protected (DRM) content, which shows black.",
                "-f lavfi -i ddagrab=output_idx=0:framerate=60:draw_mouse=1"),
    "gfxcapture": ("Windows Graphics Capture (gfxcapture)", "FFmpeg source filter for the Windows.Graphics.Capture "
                   "API (Windows 10 1903+). Needs FFmpeg 8.1 or newer.",
                   "Capturing ONE program instead of the whole screen.",
                   "capture_window=cs2.exe records just that program, even when covered by other windows. Shows a "
                   "yellow capture border on older Windows 10 builds. Slightly higher latency than ddagrab. "
                   "Whole-monitor mode works too.",
                   "-f lavfi -i gfxcapture=window_exe=cs2.exe:max_framerate=60:capture_cursor=1"),
    "gdigrab": ("GDI screen grab (gdigrab)", "Old polling capture through GDI, frames in system memory.",
                "Fallback for very old systems or odd setups; supports a custom region.",
                "Uses much more CPU, rarely reaches 60 fps at high resolutions, cannot see hardware-accelerated "
                "overlays reliably. Region syntax: x,y,WxH.",
                "-f gdigrab -framerate 60 -draw_mouse 1 -i desktop"),
    "testpattern": ("Test pattern (testsrc2)", "A synthetic moving picture, no screen is read.",
                    "Checking the encoder, audio and buffer without any capture problem.",
                    "Use it to tell capture problems from encoder problems.",
                    "-re -f lavfi -i testsrc2=size=1280x720:rate=60"),
}
CAPTURE_PARAMS: list[tuple[str, str, str, str, str]] = [
    ("Monitor", "output_idx= / monitor_idx=", "Which screen is captured.", "0 = primary", "Multi-monitor PCs: 1, 2 ..."),
    ("Frame rate", "framerate= / max_framerate=", "Capture rate.", "30, 60, 120", "Match the encoder -r value."),
    ("Mouse cursor", "draw_mouse= / capture_cursor=", "Draw the pointer into the picture.", "0 / 1", ""),
    ("Program", "window_exe=", "gfxcapture only: record one program.", "cs2.exe", "Leave empty for the monitor."),
    ("Region", "-offset_x -offset_y -video_size", "gdigrab only: capture area.", "0,0,1920x1080", ""),
    ("Capture recovery", "(tool setting)", "Restart the capture when frames stop arriving.", "on",
     "Needed when a game changes the display mode."),
]
