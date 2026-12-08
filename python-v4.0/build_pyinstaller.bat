@echo off
setlocal
set PYIR_ONEFILE=0
set PYIR_CONSOLE=0
set PYIR_ADMIN=0
set PYIR_UPX=0
for %%a in (%*) do (
    if /I "%%a"=="onefile" set PYIR_ONEFILE=1
    if /I "%%a"=="console" set PYIR_CONSOLE=1
    if /I "%%a"=="admin" set PYIR_ADMIN=1
    if /I "%%a"=="upx" set PYIR_UPX=1
)
pyinstaller --noconfirm --clean pyir.spec
