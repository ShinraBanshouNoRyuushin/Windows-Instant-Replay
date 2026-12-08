@echo off
setlocal
set MODE=--standalone
set CONSOLE=--windows-console-mode=disable
set ADMIN=
for %%a in (%*) do (
    if /I "%%a"=="onefile" set MODE=--onefile
    if /I "%%a"=="console" set CONSOLE=--windows-console-mode=force
    if /I "%%a"=="admin" set ADMIN=--windows-uac-admin
)
python -m nuitka %MODE% %CONSOLE% %ADMIN% ^
    --enable-plugin=pyside6 ^
    --windows-icon-from-ico=pyir_icon.ico ^
    --include-data-files=pyir_icon.ico=pyir_icon.ico ^
    --include-data-files=pyir_icon.png=pyir_icon.png ^
    --output-dir=build_nuitka ^
    --output-filename=InstantReplay.exe ^
    pyir_gui.py
