# Instant Replay 3.1 — quick install (full manual: USAGE.md)

Keep all files together in one folder: `pyir_*.py` (paths, log, settings, ffmpeg, win, hotkeys, core, helpdata,
widgets, overlays, gui), `pyir_icon.ico`, `pyir_icon.png`.

    pip install -r requirements.txt          (PySide6, pyaudiowpatch, psutil — no `keyboard` package any more)
    pythonw pyir_gui.py                      (python pyir_gui.py shows a console)

FFmpeg: first start looks in `essentials\` next to the program; if missing, a dialog offers Download
(always the newest build, 8 parallel connections) / Choose folder / PATH.

Build an .exe: `build_pyinstaller.bat` (folder), `build_pyinstaller.bat onefile`, `build_nuitka.bat` — see USAGE.md §18.

Send back `pyir.log` (TRACE) after a test if anything misbehaves.
