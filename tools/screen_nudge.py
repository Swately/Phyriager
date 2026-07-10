# tools/screen_nudge.py
# Supervisor-side single-keystroke nudge to the REAL Minecraft window (default: ESC to
# close a stuck GUI screen). Build-phase intervention tool (same class as game_command
# /tp or time-set-day): the 2026-07-10 stuck crafting-table GUI swallowed ALL player
# movement input and no brain-side channel can close a client screen. NOT part of the
# agent's action channel; supervisor use only, coordinated via the session bus.
#
# Usage:
#   python tools/screen_nudge.py --esc            (default)
#   python tools/screen_nudge.py --title Minecraft --esc
import argparse
import ctypes
import ctypes.wintypes as wt
import sys
import time

user32 = ctypes.windll.user32

VK_ESCAPE = 0x1B
KEYEVENTF_KEYUP = 0x0002
INPUT_KEYBOARD = 1


class KEYBDINPUT(ctypes.Structure):
    _fields_ = [("wVk", wt.WORD), ("wScan", wt.WORD), ("dwFlags", wt.DWORD),
                ("time", wt.DWORD), ("dwExtraInfo", ctypes.POINTER(wt.ULONG))]


class _INPUTunion(ctypes.Union):
    _fields_ = [("ki", KEYBDINPUT)]


class INPUT(ctypes.Structure):
    _fields_ = [("type", wt.DWORD), ("u", _INPUTunion)]


def find_window(title_sub: str):
    matches = []

    @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def enum_cb(hwnd, _lparam):
        if not user32.IsWindowVisible(hwnd):
            return True
        n = user32.GetWindowTextLengthW(hwnd)
        if n == 0:
            return True
        buf = ctypes.create_unicode_buffer(n + 1)
        user32.GetWindowTextW(hwnd, buf, n + 1)
        if title_sub.lower() in buf.value.lower():
            matches.append((hwnd, buf.value))
        return True

    user32.EnumWindows(enum_cb, 0)
    return matches


def send_key(vk: int):
    """SendInput press+release of vk to the FOREGROUND window."""
    down = INPUT(type=INPUT_KEYBOARD, u=_INPUTunion(ki=KEYBDINPUT(wVk=vk)))
    up = INPUT(type=INPUT_KEYBOARD,
               u=_INPUTunion(ki=KEYBDINPUT(wVk=vk, dwFlags=KEYEVENTF_KEYUP)))
    user32.SendInput(1, ctypes.byref(down), ctypes.sizeof(INPUT))
    time.sleep(0.05)
    user32.SendInput(1, ctypes.byref(up), ctypes.sizeof(INPUT))


def main():
    ap = argparse.ArgumentParser(description="envia UNA tecla a la ventana de Minecraft (supervisor)")
    ap.add_argument("--title", default="Minecraft")
    ap.add_argument("--esc", action="store_true", default=True, help="enviar ESC (default)")
    args = ap.parse_args()

    matches = find_window(args.title)
    if not matches:
        print(f"[nudge] ninguna ventana visible contiene '{args.title}'", file=sys.stderr)
        return 1
    hwnd, title = matches[0]

    prev_fg = user32.GetForegroundWindow()
    user32.SetForegroundWindow(hwnd)
    time.sleep(0.15)  # settle: GLFW toma el foco antes de aceptar input
    send_key(VK_ESCAPE)
    time.sleep(0.10)
    if prev_fg and prev_fg != hwnd:
        user32.SetForegroundWindow(prev_fg)
    print(f"[nudge] ESC -> '{title}' (foco restaurado)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
# Made with my soul - Swately <3
