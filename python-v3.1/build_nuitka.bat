@echo off
rem Instant Replay - build an .exe with Nuitka (compiles the Python code to C; needs a C compiler:
rem Visual Studio Build Tools, or let Nuitka download MinGW64 when asked).
rem Usage:  build_nuitka.bat [standalone|onefile] [console] [admin]
rem   build_nuitka.bat                 folder build  -> build_nuitka\pyir_gui.dist\InstantReplay.exe
rem   build_nuitka.bat onefile         single exe    -> build_nuitka\InstantReplay.exe
setlocal
set MODE=--standalone
set CONSOLE=--windows-console-mode=disable
set ADMIN=
:args
if "%~1"=="" goto run
if /i "%~1"=="onefile"    set MODE=--onefile
if /i "%~1"=="standalone" set MODE=--standalone
if /i "%~1"=="console"    set CONSOLE=--windows-console-mode=force
if /i "%~1"=="admin"      set ADMIN=--windows-uac-admin
shift
goto args
:run
python -m pip install --upgrade nuitka ordered-set zstandard PySide6 pyaudiowpatch psutil || goto fail
if not exist pyir_icon.ico python make_icon_files.py
python -m nuitka %MODE% --enable-plugin=pyside6 %CONSOLE% %ADMIN% ^
  --windows-icon-from-ico=pyir_icon.ico ^
  --include-data-files=pyir_icon.ico=pyir_icon.ico --include-data-files=pyir_icon.png=pyir_icon.png ^
  --include-module=pyaudiowpatch --include-module=psutil ^
  --output-filename=InstantReplay.exe --output-dir=build_nuitka --assume-yes-for-downloads ^
  --company-name="Instant Replay" --product-name="Instant Replay" --file-version=3.1.0.0 --product-version=3.1.0.0 ^
  pyir_gui.py || goto fail
echo.
echo Build finished (see build_nuitka). Put the "essentials" folder next to InstantReplay.exe or let the program download it.
goto :eof
:fail
echo BUILD FAILED
exit /b 1
