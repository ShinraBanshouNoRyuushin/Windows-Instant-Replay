"""Static help content for the codec / parameter / container help window (no Qt, no FFmpeg calls)."""

from __future__ import annotations

# name -> (title, what it is, best use case, strengths / caveats, example options)
VIDEO_NOTES: dict[str, tuple[str, str, str, str, str]] = {
    "h264_nvenc": ("H.264 on NVIDIA GPUs (NVENC)", "Hardware H.264 encoder on the GPU's video engine.",
                   "Game recording with almost no FPS cost.",
                   "Needs a GeForce GTX 600+ / RTX card and a current driver. Quality per bit is a little "
                   "below x264 'slow', but it is real-time at 4K60. Supported in MPEG-TS, MP4, MKV, MOV, FLV, NUT, AVI.",
                   "-c:v h264_nvenc -preset p4 -tune ll -rc cbr -b:v 12M -forced-idr 1"),
    "hevc_nvenc": ("H.265 / HEVC on NVIDIA GPUs", "Hardware HEVC encoder (NVENC).",
                   "Smaller files at the same quality (about 30-40% less than H.264).",
                   "Supported in MPEG-TS, MP4, MKV, MOV, NUT. Not supported in WebM, FLV, Ogg, or AVI. "
                   "MP4 clips get the hvc1 tag automatically.",
                   "-c:v hevc_nvenc -preset p5 -rc vbr -b:v 8M -maxrate 12M"),
    "av1_nvenc": ("AV1 on NVIDIA RTX 40+", "Hardware AV1 encoder.", "Best compression on new RTX cards.",
                  "Container restriction: MPEG-TS, MOV, FLV, and AVI CANNOT carry AV1 (greyed out when MPEG-TS is selected). "
                  "Switch Ring/Segment container to 'matroska', 'nut', 'mp4', or 'webm' to use AV1.",
                  "-c:v av1_nvenc -preset p5 -cq 30"),
    "h264_amf": ("H.264 on AMD GPUs (AMF)", "Hardware H.264 encoder for Radeon GPUs.",
                 "Game recording on AMD graphics.", "Use -usage lowlatency for real-time capture. Supported in MPEG-TS, MP4, MKV, MOV, FLV, NUT.",
                 "-c:v h264_amf -usage lowlatency -rc cbr -b:v 12M"),
    "hevc_amf": ("H.265 / HEVC on AMD GPUs", "Hardware HEVC encoder (AMF).", "Smaller files on AMD GPUs.",
                 "Supported in MPEG-TS, MP4, MKV, MOV, NUT. Not supported in WebM, FLV, Ogg, or AVI.",
                 "-c:v hevc_amf -usage lowlatency -rc vbr_peak -b:v 8M"),
    "av1_amf": ("AV1 on AMD RX 7000+ (AMF)", "Hardware AV1 encoder for RDNA3+ GPUs.", "High compression on AMD GPUs.",
                "Container restriction: MPEG-TS cannot carry AV1. Use 'matroska', 'nut', 'mp4', or 'webm'.",
                "-c:v av1_amf -usage lowlatency -rc cqp -qp_i 28 -qp_p 28"),
    "h264_qsv": ("H.264 on Intel iGPU / Arc (Quick Sync)", "Hardware H.264 encoder on Intel graphics.",
                 "Recording on laptops / PCs with an Intel iGPU or Arc GPU.",
                 "Supported in MPEG-TS, MP4, MKV, MOV, FLV, NUT.",
                 "-c:v h264_qsv -preset veryfast -b:v 10M"),
    "hevc_qsv": ("H.265 / HEVC on Intel iGPU / Arc", "Hardware HEVC via Quick Sync.", "Smaller files on Intel GPUs.",
                 "Supported in MPEG-TS, MP4, MKV, MOV, NUT.", "-c:v hevc_qsv -b:v 8M"),
    "av1_qsv": ("AV1 on Intel Arc / Quick Sync", "Hardware AV1 encoder on Intel Arc.", "Small files at high quality.",
                "Container restriction: MPEG-TS cannot carry AV1. Use 'matroska', 'nut', 'mp4', or 'webm'.",
                "-c:v av1_qsv -b:v 8M"),
    "libx264": ("H.264 software encoder (x264)", "The reference CPU H.264 encoder.",
                "Best quality per bit and works everywhere; costs CPU.",
                "Use ultrafast / superfast / veryfast presets while gaming. Safe in MPEG-TS, MP4, MKV, MOV, FLV, NUT.",
                "-c:v libx264 -preset veryfast -b:v 12M -maxrate 12M -bufsize 12M"),
    "libx265": ("H.265 software encoder (x265)", "CPU HEVC encoder.", "Small files; heavy on the CPU.",
                "Too slow for real-time 1080p60 on most PCs unless the preset is ultrafast. Supported in MPEG-TS, MP4, MKV, MOV, NUT.",
                "-c:v libx265 -preset ultrafast -crf 26"),
    "libsvtav1": ("AV1 (SVT-AV1)", "Fast CPU AV1 encoder.", "Archival-quality small files.",
                  "Container restriction: MPEG-TS cannot carry AV1 (greyed out in MPEG-TS mode). Switch container to 'matroska', 'nut', 'mp4', or 'webm'.",
                  "-c:v libsvtav1 -crf 35"),
    "libvpx-vp9": ("VP9 (libvpx-vp9)", "Open royalty-free video codec.", "WebM / Matroska / MP4.",
                   "Container restriction: MPEG-TS, MOV, FLV, and AVI cannot carry VP9. Use 'matroska', 'webm', 'nut', or 'mp4'.",
                   "-c:v libvpx-vp9 -b:v 10M - speed 4"),
    "mpeg4": ("MPEG-4 Part 2", "Old DivX/Xvid-style codec built into FFmpeg.", "Very old players.",
              "Poor compression. Supported in MPEG-TS, MP4, MKV, MOV, AVI, NUT.", "-c:v mpeg4 -b:v 15M"),
    "mpeg2video": ("MPEG-2", "DVD / broadcast codec.", "Legacy broadcast gear.",
                   "Large files. Supported in MPEG-TS, MPEG, MKV, MP4, NUT.",
                   "-c:v mpeg2video -b:v 25M"),
    "prores_ks": ("Apple ProRes", "Intra-frame editing codec.", "Editing in NLEs (Premiere, DaVinci).",
                  "Container restriction: MPEG-TS and MP4 cannot carry ProRes. Use 'mov', 'matroska', or 'nut'.",
                  "-c:v prores_ks -profile:v 3"),
    "ffv1": ("FFV1 lossless", "Lossless archival codec.", "Master copies.",
             "Container restriction: MPEG-TS and MP4 cannot carry FFV1. Use 'matroska', 'nut', or 'avi'.",
             "-c:v ffv1"),
}

AUDIO_NOTES: dict[str, tuple[str, str, str, str, str]] = {
    "aac": ("AAC (FFmpeg native)", "The default, universally playable lossy codec.",
            "Everything: games, sharing, MP4, MPEG-TS, MKV.",
            "128k-192k is transparent for most content; above ~320k stereo FFmpeg clamps the value. "
            "Supports sample rates 22050, 32000, 44100, 48000, 96000 Hz and 1, 2, 6 channels.",
            "-c:a aac -b:a 160k -ar 48000 -ac 2"),
    "s302m": ("SMPTE 302M Uncompressed PCM Carrier (s302m)",
              "Broadcast uncompressed PCM audio carrier specifically designed for MPEG-TS.",
              "Uncompressed / lossless audio inside an MPEG-TS ring or segment buffer.",
              "STRICT PARAMETER RULES: MPEG-TS cannot carry raw PCM (pcm_s16le), so s302m is used instead. "
              "s302m STRICTLY requires Sample Rate = 48000 Hz (22050, 32000, 44100, and 96000 Hz are not supported and are greyed out) "
              "and even channel counts (2 or 6 channels; 1-channel mono is not supported). Needs '-strict -2'. "
              "When saving a clip to MP4/MKV, s302m is automatically converted into standard PCM/AAC.",
              "-c:a s302m -ar 48000 -ac 2 -strict -2"),
    "libfdk_aac": ("AAC (Fraunhofer FDK)", "Higher quality AAC encoder.", "Best AAC quality.",
                   "Only in FFmpeg builds that include it. Supported in MPEG-TS, MP4, MKV, MOV, FLV, NUT.",
                   "-c:a libfdk_aac -b:a 160k"),
    "libmp3lame": ("MP3 (LAME)", "Classic MP3.", "Universal compatibility.",
                   "Supported in MPEG-TS, MP4, MKV, MOV, FLV, AVI, NUT. "
                   "Parameter restriction: supports 22050, 32000, 44100, 48000 Hz (96000 Hz is not supported) and 1 or 2 channels (6 channels not supported).",
                   "-c:a libmp3lame -b:a 192k -ar 48000 -ac 2"),
    "mp3": ("MP3", "Alias for libmp3lame.", "Old players.",
            "Supports up to 48000 Hz and 1-2 channels.", "-c:a libmp3lame -b:a 192k"),
    "ac3": ("Dolby Digital (AC-3)", "Surround codec for TVs and receivers.", "Home theatre playback & 5.1 surround.",
            "Supported in MPEG-TS, MP4, MKV, MOV, AVI, NUT. "
            "Parameter restriction: supports 32000, 44100, 48000 Hz only (22050 and 96000 Hz are greyed out).",
            "-c:a ac3 -b:a 384k -ar 48000 -ac 6"),
    "eac3": ("Dolby Digital Plus (E-AC-3)", "More efficient AC-3.", "Streaming devices & surround.",
             "Supported in MPEG-TS, MP4, MKV, MOV, NUT. Supports 32000, 44100, 48000 Hz only.",
             "-c:a eac3 -b:a 256k -ar 48000 -ac 2"),
    "libopus": ("Opus (libopus)", "Best quality per bit at low bitrates.", "Voice and music at 96k-160k.",
                "Supported in MPEG-TS, MP4, MKV, WebM, Ogg, NUT (not MOV, FLV, AVI). "
                "Parameter restriction: Opus strictly requires 48000 Hz (or 24000/16000/12000/8000 Hz); "
                "44100, 32000, 22050, and 96000 Hz are greyed out.",
                "-c:a libopus -b:a 128k -ar 48000 -ac 2"),
    "libvorbis": ("Vorbis (libvorbis)", "Open lossy codec.", "WebM / Ogg / MKV.",
                  "Container restriction: NOT supported in MPEG-TS or MP4 (greyed out when MPEG-TS or MP4 is active). "
                  "Switch container to 'matroska', 'webm', 'ogg', or 'nut'.",
                  "-c:a libvorbis -b:a 160k"),
    "flac": ("FLAC lossless", "Lossless audio compression.", "Archival lossless audio.",
             "Container restriction: NOT supported in MPEG-TS, MOV, FLV, or WebM (greyed out in MPEG-TS mode). "
             "Supported in 'matroska', 'mp4', 'ogg', and 'nut'. Bitrate is ignored.",
             "-c:a flac -ar 48000 -ac 2"),
    "pcm_s16le": ("PCM 16-bit Little-Endian (pcm_s16le)", "Raw uncompressed 16-bit audio.", "Zero-compression editing in MKV / MOV / NUT / AVI.",
                  "Container restriction: MPEG-TS and standard MP4 CANNOT carry raw pcm_s16le directly (it is greyed out when MPEG-TS is selected; "
                  "use 's302m' for MPEG-TS or switch container to 'matroska', 'nut', 'mov', or 'avi'). Bitrate is ignored.",
                  "-c:a pcm_s16le -ar 48000 -ac 2"),
    "pcm_s24le": ("PCM 24-bit Little-Endian (pcm_s24le)", "Raw uncompressed 24-bit audio.", "Studio editing in MKV / MOV / NUT.",
                  "Container restriction: MPEG-TS cannot carry raw pcm_s24le (use 's302m' for MPEG-TS or switch container to 'matroska', 'nut', or 'mov').",
                  "-c:a pcm_s24le -ar 48000 -ac 2"),
    "alac": ("Apple Lossless (ALAC)", "Lossless audio for Apple/MP4/MOV.", "MP4 / MOV / MKV.",
             "Container restriction: NOT supported in MPEG-TS, WebM, or Ogg.",
             "-c:a alac"),
    "mp2": ("MP2 (MPEG-1 Audio Layer II)", "Broadcast audio.", "Legacy broadcast & MPEG-TS.",
            "Supports up to 48000 Hz (96000 Hz is not supported) and 1-2 channels.",
            "-c:a mp2 -b:a 192k -ar 48000 -ac 2"),
}

# parameter, FFmpeg option, meaning, typical values, example / use case
VIDEO_PARAMS: list[tuple[str, str, str, str, str]] = [
    ("Frame rate (FPS)", "-r  /  framerate=", "How many pictures per second.",
     "30, 60, 120, 144", "60 for fast games, 30 for desktop. Click to edit or choose from the dropdown."),
    ("Resolution", "-vf scale=W:H", "Output picture size.", "native, 1920x1080, 1280x720",
     "Scaling runs on the CPU. Keep 'native' unless files are too big."),
    ("Video bitrate", "-b:v", "Target data rate of the video.", "8M-20M for 1080p60, 25M-50M for 1440p/4K",
     "12M is a good 1080p60 default; clips are about 1.5 MB per second at 12M."),
    ("Rate control: CBR", "-rc cbr  (-b:v = -maxrate)", "Constant bitrate: predictable size, steady quality.",
     "cbr", "Best for a rolling buffer: the disk/RAM usage is predictable."),
    ("Rate control: VBR", "-rc vbr -b:v X -maxrate Y", "Variable bitrate: spends bits where the picture is busy.",
     "vbr", "Better quality per MB than CBR; size varies with the action."),
    ("Rate control: CQ / CRF", "-cq / -crf / -global_quality / -qp", "Constant quality: you choose the quality, "
     "the size follows.", "18-28 (lower = better)", "x264/x265: -crf 23. NVENC: -cq 28. File size is unpredictable."),
    ("Peak bitrate", "-maxrate / -bufsize", "Upper limit for VBR bursts.", "1.5x-2x the bitrate",
     "-b:v 8M -maxrate 12M -bufsize 16M"),
    ("Preset", "-preset", "Speed vs. compression trade-off.", "nvenc p1-p7, x264 ultrafast-veryslow",
     "NVENC p4 balances speed and quality. x264 veryfast keeps CPU use low while gaming."),
    ("Tune", "-tune", "Optimises for a use case.", "auto, none, ll, ull, hq, zerolatency, film",
     "NVENC: -tune ll. x264: -tune zerolatency lowers latency."),
    ("Profile", "-profile:v", "Feature set the decoder must support.", "baseline, main, high, main10",
     "high for H.264 on modern devices; main10 for 10-bit HEVC."),
    ("Keyframes", "-force_key_frames expr:gte(t,n_forced*K)",
     "Forces periodic IDR keyframes so the buffer can be sliced cleanly.", "0.5 - 5.0 s",
     "Controlled by Keyframe every (s) in ring mode or fixed at 5 s in segments mode."),
    ("Extra arguments", "any FFmpeg output option", "Appended to the encoder options.", "-bf 2  -g 120",
     "Example: -bf 2 sets two B-frames; -g 120 sets the keyframe distance."),
]

AUDIO_PARAMS: list[tuple[str, str, str, str, str]] = [
    ("Audio bitrate", "-b:a", "Data rate of lossy audio codecs.", "96k, 128k, 160k, 192k, 256k, 320k",
     "160k is transparent for most games. Greyed out for lossless codecs (s302m, pcm_*, flac, alac). "
     "Note: AAC stereo tops out near 320k."),
    ("Sample rate (Hz)", "-ar", "Audio samples per second.", "22050, 32000, 44100, 48000, 96000",
     "48000 Hz is the universal standard. Codec rules are enforced automatically: s302m and Opus require 48000 Hz; "
     "AC-3/E-AC-3 allow 32000/44100/48000 Hz; MP2/MP3 allow up to 48000 Hz. Unsupported rates are greyed out and reverted."),
    ("Channels", "-ac", "1 = mono, 2 = stereo, 6 = 5.1 surround.", "1, 2, 6",
     "s302m requires 2 or 6 channels (mono 1 is greyed out). MP2/MP3 allow 1 or 2 channels (6 is greyed out)."),
    ("Volume change (dB)", "-af volume=XdB", "Amplify or attenuate audio.", "-12.0 to +12.0 dB",
     "+3 dB when game audio is quiet."),
    ("Audio delay (ms)", "tool setting (offset at start)", "Fixes sound that plays before the picture.",
     "0 - 500 ms", "Keep it small; a large delay can stall the video capture."),
    ("Resampling", "-af aresample=async=1000:first_pts=0", "Keeps audio locked to the clock when the source is silent.",
     "fixed by the tool", "Needed because desktop loopback sends no packets during silence."),
]

GENERAL_NOTES = (
    "Container & Codec Compatibility Matrix (Enforced Automatically in GUI & Command Line):\n"
    "• MPEG-TS (mpegts): Carries H.264, HEVC, MPEG-2, MPEG-4 video and AAC, MP3, MP2, AC-3, E-AC-3, Opus, or s302m audio. "
    "MPEG-TS CANNOT carry raw PCM (pcm_s16le), FLAC, Vorbis, AV1, VP9, ProRes, or FFV1 — those codecs are greyed out when MPEG-TS is selected, "
    "and raw PCM is replaced by s302m (48 kHz, 2/6 ch, -strict -2).\n"
    "• Matroska (matroska / .mkv) & NUT (nut): Universal containers that carry virtually all video (H.264, HEVC, AV1, VP9, ProRes, FFV1) "
    "and audio (AAC, Opus, Vorbis, FLAC, pcm_s16le, AC-3, MP3) codecs.\n"
    "• MP4 (mp4): Carries H.264, HEVC, AV1, VP9, MPEG-4 video and AAC, MP3, AC-3, E-AC-3, Opus, FLAC, ALAC audio (no raw pcm_s16le or s302m).\n"
    "• WebM (webm): Carries only VP8, VP9, AV1 video and Opus, Vorbis audio."
)

# ---------------------------------------------------------------------------------------------
# ring buffer containers (continuous stdout stream into ClockRing)
# ---------------------------------------------------------------------------------------------
RING_NOTES: dict[str, tuple[str, str, str, str, str]] = {
    "mpegts": ("MPEG Transport Stream (mpegts — Recommended Ring Container)",
               "Self-synchronizing 188-byte packet stream with zero global header requirement.",
               "Default and fastest container for the continuous circular ring buffer.",
               "Can be sliced at any keyframe boundary without corrupting the stream. "
               "Carries H.264, HEVC, MPEG-2, MPEG-4 video and AAC, MP3, MP2, AC-3, E-AC-3, Opus, or s302m audio. "
               "Cannot carry raw PCM (pcm_s16le is greyed out; use s302m at 48 kHz instead), FLAC, Vorbis, AV1, or VP9.",
               "-f mpegts -mpegts_flags +pat_pmt_at_frames -muxdelay 0 -muxpreload 0 -flush_packets 1 pipe:1"),
    "matroska": ("Matroska Stream (matroska / .mkv)",
                 "Flexible EBML streaming container that supports nearly every codec in FFmpeg.",
                 "Using AV1 (av1_nvenc / libsvtav1), VP9, FLAC, Vorbis, or raw PCM (pcm_s16le) in the ring buffer.",
                 "Carries H.264, HEVC, AV1, VP9, ProRes, FFV1 video and AAC, Opus, Vorbis, FLAC, pcm_s16le, AC-3, MP3 audio. "
                 "The ring buffer automatically preserves the EBML header block so every saved clip starts cleanly on a cluster keyframe.",
                 "-f matroska -flush_packets 1 pipe:1"),
    "nut": ("FFmpeg NUT Stream (nut)",
            "FFmpeg's low-overhead native streaming container with syncpoints.",
            "Low-overhead universal codec support (AV1, HEVC, H.264, raw PCM, FLAC, Opus) in the ring buffer.",
            "Supports almost every video and audio codec in FFmpeg. Remuxes cleanly into MP4 or MKV when saving a clip.",
            "-f nut -flush_packets 1 pipe:1"),
    "mp4": ("Fragmented MP4 Stream (mp4)",
            "ISO Base Media stream written with empty_moov + frag_keyframe.",
            "Direct MP4 fragmented streaming in the ring buffer.",
            "Carries H.264, HEVC, AV1, VP9 video and AAC, MP3, AC-3, E-AC-3, Opus, FLAC, ALAC audio. "
            "Does not carry raw pcm_s16le or s302m.",
            "-f mp4 -movflags frag_keyframe+empty_moov+default_base_moof -flush_packets 1 pipe:1"),
}

RING_PARAMS: list[tuple[str, str, str, str, str]] = [
    ("Ring buffer container", "-f <fmt> pipe:1", "Stream muxer used for the continuous circular buffer.",
     "mpegts, matroska, nut, mp4",
     "mpegts is recommended for H.264/HEVC; choose matroska or nut if you want AV1, VP9, FLAC, or raw pcm_s16le."),
    ("Buffer length (s)", "(ring window)", "How many seconds of recent gameplay are kept in the ring.",
     "30, 60, 120, 300, 600", "300 s (5 minutes) at 12M uses ~766 MB."),
    ("Clip length (s)", "(slice window)", "How many seconds to extract when you press the save hotkey (0 = full buffer).",
     "0, 30, 60, 90, 120, 300", "Sliced instantaneously at the exact hotkey press timestamp."),
    ("Keyframe every (s)", "-force_key_frames expr:gte(t,n_forced*K)", "Interval between IDR keyframes in the ring.",
     "0.5, 1.0, 2.0, 3.0, 5.0", "2.0 s is ideal: clips always start on a keyframe with at most 2 s of lead-in."),
    ("Ring location", "disk / memory", "Where the circular buffer bytes live.", "disk, memory",
     "memory keeps the ring in RAM with zero disk wear while gaming."),
    ("Ring size (MB)", "(capacity override)", "Manual ring capacity in MB (0 = auto-calculated from bitrates).",
     "0, 512, 1024, 2048", "Leave at 0 (auto) unless using CQ rate control with unpredictable peaks."),
]

# ---------------------------------------------------------------------------------------------
# segment containers (the muxer that writes the rolling buffer files)
# ---------------------------------------------------------------------------------------------
SEGMENT_NOTES: dict[str, tuple[str, str, str, str, str]] = {
    "mpegts": ("MPEG Transport Stream (.ts)", "Broadcast container made of small self-contained packets.",
               "The default for the rolling buffer.",
               "Survives being cut at any moment (an unfinished segment is still readable), segments can be "
               "glued together byte for byte, so saving a clip is instant. Carries H.264 / HEVC / MPEG-2 / "
               "MPEG-4 video and AAC / MP3 / AC-3 / E-AC-3 / Opus / s302m audio. Plain PCM (pcm_s16le) is not allowed: "
               "s302m (48 kHz, 2/6 ch, needs -strict -2) is used instead. No AV1 / VP9 / FLAC / Vorbis.",
               "-f segment -segment_format mpegts  ->  seg_000.ts"),
    "matroska": ("Matroska (.mkv)", "Flexible open container.", "Codecs MPEG-TS cannot carry (AV1, VP9, FLAC, Vorbis, pcm_s16le).",
                 "Segments are joined with the concat demuxer (slightly slower save). The newest segment is "
                 "ignored while it is being written.", "-segment_format matroska  ->  seg_000.mkv"),
    "mp4": ("MP4 (.mp4)", "The usual video container.", "Maximum compatibility of the segments themselves.",
            "Carries H.264, HEVC, AV1, VP9 video and AAC, MP3, AC-3, E-AC-3, Opus, FLAC, ALAC audio (no raw pcm_s16le). "
            "Each segment is finalised when it closes; the one being written is unreadable, so the newest "
            "5 seconds are skipped when saving. Concat demuxer join.", "-segment_format mp4  ->  seg_000.mp4"),
    "mov": ("QuickTime MOV (.mov)", "MP4's older sibling.", "ProRes, H.264, HEVC, and raw PCM (pcm_s16le/s24le) or ALAC/AAC.",
            "Does not support AV1, VP9, Opus, Vorbis, or FLAC. Same segment behaviour as MP4.", "-segment_format mov"),
    "nut": ("NUT (.nut)", "FFmpeg's own simple container.", "Experiments, almost any video or audio codec.",
            "Few players read it directly; fine for a buffer that is remuxed on save. Concat demuxer join.",
            "-segment_format nut"),
    "mpeg": ("MPEG Program Stream (.mpg)", "DVD-style container.", "MPEG-2 / MPEG-1 / H.264 video with MP2 / MP3 / AC-3 / PCM audio.",
             "Can be joined byte for byte. Supports few modern codecs.", "-segment_format mpeg"),
    "flv": ("Flash Video (.flv)", "Streaming container (RTMP).", "Compatibility with streaming tools.",
            "H.264 + AAC / MP3 / pcm_s16le only. Concat demuxer join.", "-segment_format flv"),
    "avi": ("AVI (.avi)", "Legacy Microsoft container.", "Legacy players.", "Supports H.264, MPEG-4, MJPEG, FFV1, Huffyuv with MP3, AC-3, PCM.",
            "-segment_format avi"),
    "webm": ("WebM (.webm)", "Matroska subset for the web.", "VP8 / VP9 / AV1 video with Opus / Vorbis audio only.",
             "Does not accept H.264, HEVC, AAC, MP3, or PCM.", "-segment_format webm"),
    "ogg": ("Ogg (.ogg)", "Open Xiph container.", "Theora / VP8 / VP9 video with Opus / Vorbis / FLAC audio.",
            "Does not accept H.264, HEVC, or AAC.", "-segment_format ogg"),
    "asf": ("ASF / WMV (.wmv)", "Windows Media container.", "Legacy Windows Media.", "WMV / H.264 / MPEG-4 with WMA / MP3 / AC-3 / PCM.",
            "-segment_format asf"),
}
SEGMENT_PARAMS: list[tuple[str, str, str, str, str]] = [
    ("Segment container", "-segment_format", "File format of every buffer file.", "mpegts, matroska, mp4, nut, mov, webm",
     "Incompatible codecs and sample rates are automatically greyed out in the GUI based on your container choice."),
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
