@echo off
rem Instant Replay - build an .exe with PyInstaller.   Usage:  build_pyinstaller.bat [folder|onefile] [console] [admin] [upx]
rem   build_pyinstaller.bat                 folder build, no console window        -> dist\InstantReplay\InstantReplay.exe
rem   build_pyinstaller.bat onefile         one single exe                          -> dist\InstantReplay.exe
rem   build_pyinstaller.bat folder console  with a console window (diagnosing)
rem   build_pyinstaller.bat onefile admin   exe that always runs as administrator
setlocal
set PYIR_ONEFILE=
set PYIR_CONSOLE=
set PYIR_ADMIN=
set PYIR_UPX=
:args
if "%~1"=="" goto run
if /i "%~1"=="onefile" set PYIR_ONEFILE=1
if /i "%~1"=="console" set PYIR_CONSOLE=1
if /i "%~1"=="admin"   set PYIR_ADMIN=1
if /i "%~1"=="upx"     set PYIR_UPX=1
shift
goto args
:run
python -m pip install --upgrade pyinstaller PySide6 pyaudiowpatch psutil || goto fail
if not exist pyir_icon.ico python make_icon_files.py
python -m PyInstaller --noconfirm --clean pyir.spec || goto fail
echo.
echo Build finished. Copy the "essentials" folder (ffmpeg.exe + ffprobe.exe) next to InstantReplay.exe,
echo or let the program download it on first start.
goto :eof
:fail
echo BUILD FAILED
exit /b 1
