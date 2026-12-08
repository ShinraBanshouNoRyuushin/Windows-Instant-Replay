"""
Global hotkeys through the Windows RegisterHotKey API (no keyboard hook).

Why not the `keyboard` package: it installs a low-level keyboard hook and re-injects / swallows key events.
After an Alt+<key> hotkey that left Windows believing Alt was still held down (menus opening, Esc behaving
like Alt+Esc / Alt+Tab). RegisterHotKey is handled by Windows itself: the keys are consumed exactly once,
modifier state is never touched, and it also works while an elevated (admin) game has the focus.

    mgr = HotkeyManager(); mgr.start()
    err = mgr.set("save", "alt+shift+c", callback)      # "" = ok, otherwise a readable reason
    mgr.remove("save"); mgr.stop()

Callbacks run on the manager's own thread: keep them short (emit a Qt signal).
"""

from __future__ import annotations

import os
import queue
import threading
from typing import Any, Callable

IS_WIN = os.name == "nt"

WM_HOTKEY, WM_APP, WM_QUIT = 0x0312, 0x8000, 0x0012
MOD_ALT, MOD_CONTROL, MOD_SHIFT, MOD_WIN, MOD_NOREPEAT = 0x1, 0x2, 0x4, 0x8, 0x4000

MODS = {"alt": MOD_ALT, "ctrl": MOD_CONTROL, "control": MOD_CONTROL, "shift": MOD_SHIFT,
        "windows": MOD_WIN, "win": MOD_WIN, "meta": MOD_WIN}
KEYS = {"esc": 0x1B, "escape": 0x1B, "enter": 0x0D, "return": 0x0D, "space": 0x20, "tab": 0x09,
        "backspace": 0x08, "delete": 0x2E, "del": 0x2E, "insert": 0x2D, "ins": 0x2D, "home": 0x24,
        "end": 0x23, "page up": 0x21, "pageup": 0x21, "pgup": 0x21, "page down": 0x22,
        "pagedown": 0x22, "pgdown": 0x22, "left": 0x25, "up": 0x26, "right": 0x27, "down": 0x28,
        "print screen": 0x2C, "pause": 0x13, "scroll lock": 0x91}
PUNCT = {"-": 0xBD, "=": 0xBB, ",": 0xBC, ".": 0xBE, "/": 0xBF, ";": 0xBA, "'": 0xDE, "[": 0xDB,
         "]": 0xDD, "\\": 0xDC, "`": 0xC0}


class HotkeyError(ValueError):
    pass


def parse_hotkey(text: str) -> tuple[int, int]:
    """'alt+shift+c' -> (modifier flags, virtual-key code). Raises HotkeyError."""
    parts = [p.strip().lower() for p in (text or "").split("+") if p.strip()]
    if not parts:
        raise HotkeyError("empty hotkey")
    mods, vk = 0, 0
    for i, p in enumerate(parts):
        if p in MODS and i < len(parts) - 1:
            mods |= MODS[p]
            continue
        if vk:
            raise HotkeyError(f"'{text}' has more than one non-modifier key")
        if p in KEYS:
            vk = KEYS[p]
        elif len(p) == 1 and p.isalnum() and p.isascii():
            vk = ord(p.upper())
        elif len(p) == 1 and p in PUNCT:
            vk = PUNCT[p]
        elif p.startswith("f") and p[1:].isdigit() and 1 <= int(p[1:]) <= 24:
            vk = 0x70 + int(p[1:]) - 1
        elif p.startswith("num ") and p[4:].isdigit() and len(p[4:]) == 1:
            vk = 0x60 + int(p[4:])
        else:
            raise HotkeyError(f"unknown key '{p}' in '{text}'")
    if not vk:
        raise HotkeyError(f"'{text}' has no key, only modifiers")
    return mods, vk


# --------------------------------------------------------------------------- Windows API wrapper
class _WinApi:
    def __init__(self) -> None:
        import ctypes
        from ctypes import wintypes
        self.ct, self.wt = ctypes, wintypes
        self.u = ctypes.WinDLL("user32", use_last_error=True)
        self.k = ctypes.WinDLL("kernel32", use_last_error=True)
        self.u.RegisterHotKey.argtypes = [wintypes.HWND, ctypes.c_int, wintypes.UINT, wintypes.UINT]
        self.u.UnregisterHotKey.argtypes = [wintypes.HWND, ctypes.c_int]
        self.u.GetMessageW.argtypes = [ctypes.POINTER(wintypes.MSG), wintypes.HWND, wintypes.UINT, wintypes.UINT]
        self.u.PeekMessageW.argtypes = [ctypes.POINTER(wintypes.MSG), wintypes.HWND, wintypes.UINT,
                                        wintypes.UINT, wintypes.UINT]
        self.u.PostThreadMessageW.argtypes = [wintypes.DWORD, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]

    def thread_id(self) -> int:
        return int(self.k.GetCurrentThreadId())

    def prepare_queue(self) -> None:                       # makes sure this thread has a message queue
        self.u.PeekMessageW(self.ct.byref(self.wt.MSG()), None, 0, 0, 0)

    def register(self, hid: int, mods: int, vk: int) -> tuple[bool, int]:
        ok = bool(self.u.RegisterHotKey(None, hid, mods | MOD_NOREPEAT, vk))
        return ok, 0 if ok else int(self.ct.get_last_error())

    def unregister(self, hid: int) -> None:
        self.u.UnregisterHotKey(None, hid)

    def get_message(self) -> tuple[int, int]:              # (message, wParam); WM_QUIT on quit / error
        msg = self.wt.MSG()
        r = self.u.GetMessageW(self.ct.byref(msg), None, 0, 0)
        return (WM_QUIT, 0) if r <= 0 else (int(msg.message), int(msg.wParam))

    def post(self, tid: int, message: int) -> None:
        self.u.PostThreadMessageW(tid, message, 0, 0)


_ERRORS = {1409: "it is already registered by another program", 87: "invalid key combination"}


class HotkeyManager:
    def __init__(self, api: Any | None = None) -> None:
        self.api = api
        self._cmds: queue.Queue = queue.Queue()
        self._thread: threading.Thread | None = None
        self._tid = 0
        self._ready = threading.Event()
        self._next_id = 1
        self._by_id: dict[int, tuple[str, Callable[[], None]]] = {}
        self._by_name: dict[str, int] = {}

    # ---- lifecycle ---------------------------------------------------------------------------------
    def start(self) -> bool:
        if self.api is None:
            if not IS_WIN:
                return False
            self.api = _WinApi()
        if self._thread and self._thread.is_alive():
            return True
        self._ready.clear()
        self._thread = threading.Thread(target=self._run, name="hotkeys", daemon=True)
        self._thread.start()
        return self._ready.wait(5)

    def stop(self) -> None:
        if self._thread and self._thread.is_alive():
            self._cmds.put(("quit", None, None))
            self.api.post(self._tid, WM_APP)
            self._thread.join(timeout=3)
        self._thread = None

    # ---- public (thread-safe) ---------------------------------------------------------------------
    def set(self, name: str, combo: str, callback: Callable[[], None]) -> str:
        """Register / replace hotkey `name`. Returns '' on success, else a readable reason."""
        try:
            mods, vk = parse_hotkey(combo)
        except HotkeyError as e:
            return str(e)
        return self._call("set", (name, mods, vk, callback))

    def remove(self, name: str) -> None:
        self._call("remove", name)

    def names(self) -> list[str]:
        return sorted(self._by_name)

    def _call(self, op: str, arg: Any) -> str:
        if not (self._thread and self._thread.is_alive()):
            return "hotkeys are not running"
        done, box = threading.Event(), []
        self._cmds.put((op, arg, (done, box)))
        self.api.post(self._tid, WM_APP)
        if not done.wait(5):
            return "the hotkey thread did not answer"
        return box[0] if box else ""

    # ---- thread ----------------------------------------------------------------------------------------
    def _run(self) -> None:
        self.api.prepare_queue()
        self._tid = self.api.thread_id()
        self._ready.set()
        while True:
            msg, wparam = self.api.get_message()
            if msg == WM_QUIT:
                break
            if msg == WM_HOTKEY:
                ent = self._by_id.get(int(wparam))
                if ent:
                    try:
                        ent[1]()
                    except Exception:
                        pass
            if not self._drain():
                break
        for hid in list(self._by_id):
            self.api.unregister(hid)
        self._by_id.clear()
        self._by_name.clear()

    def _drain(self) -> bool:
        while True:
            try:
                op, arg, reply = self._cmds.get_nowait()
            except queue.Empty:
                return True
            res = ""
            if op == "quit":
                return False
            if op == "remove":
                hid = self._by_name.pop(arg, None)
                if hid is not None:
                    self.api.unregister(hid)
                    self._by_id.pop(hid, None)
            elif op == "set":
                name, mods, vk, cb = arg
                old = self._by_name.pop(name, None)
                if old is not None:
                    self.api.unregister(old)
                    self._by_id.pop(old, None)
                hid, self._next_id = self._next_id, self._next_id + 1
                ok, err = self.api.register(hid, mods, vk)
                if ok:
                    self._by_id[hid] = (name, cb)
                    self._by_name[name] = hid
                else:
                    res = _ERRORS.get(err, f"Windows refused it (error {err})")
            if reply:
                reply[1].append(res)
                reply[0].set()
