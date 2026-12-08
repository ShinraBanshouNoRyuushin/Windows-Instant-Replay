"""
Windows-only helpers (every function degrades to a harmless no-op elsewhere).

  foreground_info()          which program / window has the focus right now
  user_notification_state()  SHQueryUserNotificationState: tells exclusive-fullscreen D3D apps apart
  FocusTracker               remembers the last program that was NOT this app
  set_noactivate()           make a window impossible to activate (clicking it never steals focus)
  release_cursor()           let the mouse leave a game's cursor clip while the dashboard is open
  start_with_windows()       HKCU\\...\\Run entry
"""

from __future__ import annotations

import os
import re
import sys
import threading
import time
from typing import Any, Callable

IS_WIN = os.name == "nt"

if IS_WIN:
    import ctypes
    from ctypes import wintypes

    _u32 = ctypes.windll.user32
    _k32 = ctypes.windll.kernel32
    _sh = ctypes.windll.shell32
    _u32.GetForegroundWindow.restype = wintypes.HWND
    _u32.GetWindowRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
    _u32.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
    _u32.GetWindowTextLengthW.argtypes = [wintypes.HWND]
    _u32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    _u32.MonitorFromWindow.argtypes = [wintypes.HWND, wintypes.DWORD]
    _u32.MonitorFromWindow.restype = ctypes.c_void_p
    _u32.GetMonitorInfoW.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    _u32.SetWindowPos.argtypes = [wintypes.HWND, wintypes.HWND, ctypes.c_int, ctypes.c_int,
                                  ctypes.c_int, ctypes.c_int, wintypes.UINT]
    _k32.OpenProcess.restype = wintypes.HANDLE

    class _MONITORINFO(ctypes.Structure):
        _fields_ = [("cbSize", wintypes.DWORD), ("rcMonitor", wintypes.RECT),
                    ("rcWork", wintypes.RECT), ("dwFlags", wintypes.DWORD)]

# SHQueryUserNotificationState results
QUNS = {1: "not present (screen saver / locked)", 2: "busy (a fullscreen application is running)",
        3: "exclusive-fullscreen Direct3D application", 4: "presentation mode",
        5: "normal (accepts notifications)", 6: "quiet time", 7: "windowed application"}


def sanitize_name(text: str, limit: int = 40) -> str:
    """Make text safe for a file name."""
    t = re.sub(r"[^\w\-. ]+", "", text or "", flags=re.UNICODE).strip().replace(" ", "_")
    t = re.sub(r"_+", "_", t).strip("._")
    return t[:limit] or "Desktop"


def _process_name(pid: int) -> str:
    try:
        import psutil
        return psutil.Process(pid).name()
    except Exception:
        pass
    if not IS_WIN:
        return ""
    try:
        h = _k32.OpenProcess(0x1000, False, pid)        # PROCESS_QUERY_LIMITED_INFORMATION
        if not h:
            return ""
        try:
            buf = ctypes.create_unicode_buffer(1024)
            size = wintypes.DWORD(1024)
            if _k32.QueryFullProcessImageNameW(h, 0, buf, ctypes.byref(size)):
                return os.path.basename(buf.value)
        finally:
            _k32.CloseHandle(h)
    except Exception:
        pass
    return ""


def foreground_info() -> dict[str, Any]:
    """{'pid','process','title','hwnd','rect','fullscreen'} of the focused window ({} if none)."""
    if not IS_WIN:
        return {}
    try:
        hwnd = _u32.GetForegroundWindow()
        if not hwnd:
            return {}
        pid = wintypes.DWORD(0)
        _u32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
        n = _u32.GetWindowTextLengthW(hwnd)
        buf = ctypes.create_unicode_buffer(n + 1)
        _u32.GetWindowTextW(hwnd, buf, n + 1)
        rect = wintypes.RECT()
        _u32.GetWindowRect(hwnd, ctypes.byref(rect))
        mon = _u32.MonitorFromWindow(hwnd, 2)           # MONITOR_DEFAULTTONEAREST
        mi = _MONITORINFO()
        mi.cbSize = ctypes.sizeof(_MONITORINFO)
        full = False
        if mon and _u32.GetMonitorInfoW(mon, ctypes.byref(mi)):
            m = mi.rcMonitor
            full = (rect.left <= m.left and rect.top <= m.top and
                    rect.right >= m.right and rect.bottom >= m.bottom)
        return {"pid": int(pid.value), "process": _process_name(int(pid.value)),
                "title": buf.value, "hwnd": int(hwnd or 0),
                "rect": (rect.left, rect.top, rect.right, rect.bottom), "fullscreen": full}
    except Exception:
        return {}


def user_notification_state() -> int | None:
    if not IS_WIN:
        return None
    try:
        st = ctypes.c_int(0)
        if _sh.SHQueryUserNotificationState(ctypes.byref(st)) == 0:
            return int(st.value)
    except Exception:
        pass
    return None


def exclusive_fullscreen() -> bool:
    return user_notification_state() == 3


def fullscreen_app_running() -> bool:
    """True for exclusive fullscreen (3) and for other fullscreen apps (2)."""
    return user_notification_state() in (2, 3)


class FocusTracker(threading.Thread):
    """Polls the focused window; remembers the last one that was not this application."""

    def __init__(self, on_change: Callable[[dict], None] | None = None, interval: float = 0.5) -> None:
        super().__init__(name="focus-tracker", daemon=True)
        self.interval, self.on_change = interval, on_change
        self._stop_evt = threading.Event()
        self.own_pid = os.getpid()
        self.current: dict[str, Any] = {}
        self.last_external: dict[str, Any] = {}

    def stop(self) -> None:
        self._stop_evt.set()

    def run(self) -> None:
        if not IS_WIN:
            return
        prev = None
        while not self._stop_evt.wait(self.interval):
            info = foreground_info()
            self.current = info
            if info and info.get("pid") != self.own_pid:
                self.last_external = info
            key = (info.get("pid"), info.get("title")) if info else None
            if key != prev:
                prev = key
                if self.on_change and info:
                    try:
                        self.on_change(info)
                    except Exception:
                        pass

    def snapshot(self) -> dict[str, Any]:
        """The program to attribute a clip to: the focused one, or the last non-own one."""
        info = foreground_info() if IS_WIN else {}
        if info and info.get("pid") != self.own_pid:
            self.last_external = info
            return dict(info)
        return dict(self.last_external) if self.last_external else {}


# ---------------------------------------------------------------------------
# windows that must never take the focus (overlays over fullscreen games)
# ---------------------------------------------------------------------------

WS_EX_TOPMOST, WS_EX_TOOLWINDOW, WS_EX_NOACTIVATE = 0x8, 0x80, 0x08000000
GWL_EXSTYLE = -20
SWP_NOSIZE, SWP_NOMOVE, SWP_NOACTIVATE, SWP_FRAMECHANGED = 0x1, 0x2, 0x10, 0x20
HWND_TOPMOST = -1


def set_noactivate(hwnd: int, enable: bool = True) -> None:
    """WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | topmost: clicking the window can not activate it,
    so a fullscreen game keeps the focus (and does not minimise to the desktop)."""
    if not IS_WIN or not hwnd:
        return
    try:
        get = getattr(_u32, "GetWindowLongPtrW", None) or _u32.GetWindowLongW
        setl = getattr(_u32, "SetWindowLongPtrW", None) or _u32.SetWindowLongW
        get.restype = ctypes.c_ssize_t
        setl.restype = ctypes.c_ssize_t
        get.argtypes = [wintypes.HWND, ctypes.c_int]
        setl.argtypes = [wintypes.HWND, ctypes.c_int, ctypes.c_ssize_t]
        ex = get(hwnd, GWL_EXSTYLE)
        want = WS_EX_TOOLWINDOW | WS_EX_TOPMOST | (WS_EX_NOACTIVATE if enable else 0)
        ex = (ex | want) if enable else (ex & ~WS_EX_NOACTIVATE) | WS_EX_TOOLWINDOW | WS_EX_TOPMOST
        setl(hwnd, GWL_EXSTYLE, ex)
        _u32.SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                          SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED)
    except Exception:
        pass


def set_app_id(app_id: str) -> None:
    """Own taskbar identity (so the taskbar shows this program's icon, not python.exe's)."""
    if IS_WIN:
        try:
            _sh.SetCurrentProcessExplicitAppUserModelID(app_id)
        except Exception:
            pass


def keep_topmost(hwnd: int) -> None:
    """Re-assert topmost z-order without activating (games sometimes push windows back)."""
    if IS_WIN and hwnd:
        try:
            _u32.SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE)
        except Exception:
            pass


def release_cursor() -> int:
    """Free the mouse from a game's ClipCursor rectangle and make the pointer visible.
    Returns how many ShowCursor increments to undo with restore_cursor()."""
    if not IS_WIN:
        return 0
    n = 0
    try:
        _u32.ClipCursor(None)
        while _u32.ShowCursor(True) < 0 and n < 30:
            n += 1
        # ShowCursor returned >= 0 on the last call, which was itself one increment
        n += 1
    except Exception:
        pass
    return n


def restore_cursor(n: int) -> None:
    if not IS_WIN:
        return
    try:
        for _ in range(n):
            _u32.ShowCursor(False)
    except Exception:
        pass


# ---------------------------------------------------------------------------
# start with Windows
# ---------------------------------------------------------------------------

_RUN_KEY = r"Software\Microsoft\Windows\CurrentVersion\Run"


def start_with_windows(enable: bool, command: str, name: str = "InstantReplay") -> bool:
    if not IS_WIN:
        return False
    try:
        import winreg
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, _RUN_KEY, 0, winreg.KEY_SET_VALUE) as k:
            if enable:
                winreg.SetValueEx(k, name, 0, winreg.REG_SZ, command)
            else:
                try:
                    winreg.DeleteValue(k, name)
                except FileNotFoundError:
                    pass
        return True
    except Exception:
        return False


def start_with_windows_enabled(name: str = "InstantReplay") -> bool:
    if not IS_WIN:
        return False
    try:
        import winreg
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, _RUN_KEY) as k:
            winreg.QueryValueEx(k, name)
            return True
    except Exception:
        return False


def autostart_command() -> str:
    if getattr(sys, "frozen", False) or "__compiled__" in globals():     # built .exe: just start the exe
        me = os.path.abspath(sys.argv[0]) if sys.argv and os.path.exists(sys.argv[0]) else sys.executable
        return f'"{me}"'
    exe = sys.executable
    pw = os.path.join(os.path.dirname(exe), "pythonw.exe")
    if os.path.exists(pw):
        exe = pw
    script = os.path.abspath(sys.argv[0]) if sys.argv and sys.argv[0] else ""
    return f'"{exe}" "{script}"'
