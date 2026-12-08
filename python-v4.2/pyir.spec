# -*- mode: python ; coding: utf-8 -*-
import os

onefile = os.environ.get("PYIR_ONEFILE", "0") == "1"
console = os.environ.get("PYIR_CONSOLE", "0") == "1"
uac_admin = os.environ.get("PYIR_ADMIN", "0") == "1"
upx = os.environ.get("PYIR_UPX", "0") == "1"

a = Analysis(
    ['pyir_gui.py'],
    pathex=[],
    binaries=[],
    datas=[('pyir_icon.ico', '.'), ('pyir_icon.png', '.')],
    hiddenimports=[
        'pyaudiowpatch',
        'psutil',
        'PySide6.QtMultimedia',
        'PySide6.QtMultimediaWidgets',
    ],
    hookspath=[],
    hooksconfig={},
    runtime_hooks=[],
    excludes=[],
    noarchive=False,
)
pyz = PYZ(a.pure)

if onefile:
    exe = EXE(
        pyz,
        a.scripts,
        a.binaries,
        a.datas,
        [],
        name='InstantReplay',
        debug=False,
        bootloader_ignore_signals=False,
        strip=False,
        upx=upx,
        upx_exclude=[],
        runtime_tmpdir=None,
        console=console,
        disable_windowed_traceback=False,
        argv_emulation=False,
        target_arch=None,
        codesign_identity=None,
        entitlements_file=None,
        uac_admin=uac_admin,
        icon=['pyir_icon.ico'],
    )
else:
    exe = EXE(
        pyz,
        a.scripts,
        [],
        exclude_binaries=True,
        name='InstantReplay',
        debug=False,
        bootloader_ignore_signals=False,
        strip=False,
        upx=upx,
        console=console,
        disable_windowed_traceback=False,
        argv_emulation=False,
        target_arch=None,
        codesign_identity=None,
        entitlements_file=None,
        uac_admin=uac_admin,
        icon=['pyir_icon.ico'],
    )
    coll = COLLECT(
        exe,
        a.binaries,
        a.datas,
        strip=False,
        upx=upx,
        upx_exclude=[],
        name='InstantReplay',
    )
