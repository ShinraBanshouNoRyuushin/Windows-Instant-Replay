# Instant Replay 3.2 — quick install (full manual: USAGE.md)

Keep ALL of these files together in one folder:

    pyir_gui.py  pyir_core.py  pyir_ring.py  pyir_ffmpeg.py  pyir_settings.py  pyir_log.py  pyir_paths.py
    pyir_win.py  pyir_hotkeys.py  pyir_resources.py  pyir_widgets.py  pyir_overlays.py  pyir_helpdata.py
    pyir_icon.ico  pyir_icon.png  requirements.txt
    (to build an .exe also: pyir.spec  build_pyinstaller.bat  build_nuitka.bat  make_icon_files.py)

    pip install -r requirements.txt          (PySide6, pyaudiowpatch, psutil)
    pythonw pyir_gui.py                      (python pyir_gui.py shows a console)

FFmpeg: first start looks in `essentials\` next to the program; if missing, a dialog offers Download
(always the newest build; package and number of connections selectable) / Choose folder / PATH.

Build an .exe: `build_pyinstaller.bat` (folder), `build_pyinstaller.bat onefile`, `build_nuitka.bat` — see USAGE.md §18.

Send back `pyir.log` (TRACE) after a test if anything misbehaves.
