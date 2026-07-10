# tools/screen_drive.py
# Supervisor-side desktop hand for the Minecraft window: window-relative mouse clicks,
# key taps, and chat-safe text typing via Win32 SendInput. Completes the supervisor
# loop begun by screen_peek (eyes) + screen_nudge (ESC): with these three the
# supervisor can restart the game and navigate menus (world join, /phyriager start)
# without a human. Build-phase intervention class; NOT the agent's action channel.
#
# Usage:
#   python tools/screen_drive.py --click 0.5 0.42          (fractions of client area)
#   python tools/screen_drive.py --click-px 240 300        (client-area pixels)
#   python tools/screen_drive.py --key enter|esc|t|e|slash
#   python tools/screen_drive.py --type "/phyriager start" (chat-safe unicode typing)
#   python tools/screen_drive.py --title Minecraft --peek-after out.png
import argparse
import ctypes
import ctypes.wintypes as wt
import sys
import time

user32 = ctypes.windll.user32

INPUT_MOUSE = 0
INPUT_KEYBOARD = 1
KEYEVENTF_KEYUP = 0x0002
KEYEVENTF_UNICODE = 0x0004
MOUSEEVENTF_MOVE = 0x0001
MOUSEEVENTF_ABSOLUTE = 0x8000
MOUSEEVENTF_LEFTDOWN = 0x0002
MOUSEEVENTF_LEFTUP = 0x0004
SM_CXSCREEN, SM_CYSCREEN = 0, 1

VK = {"enter": 0x0D, "esc": 0x1B, "tab": 0x09, "space": 0x20, "up": 0x26, "down": 0x28,
      "t": 0x54, "e": 0x45, "slash": 0xBF}


class KEYBDINPUT(ctypes.Structure):
    _fields_ = [("wVk", wt.WORD), ("wScan", wt.WORD), ("dwFlags", wt.DWORD),
                ("time", wt.DWORD), ("dwExtraInfo", ctypes.POINTER(wt.ULONG))]


class MOUSEINPUT(ctypes.Structure):
    _fields_ = [("dx", wt.LONG), ("dy", wt.LONG), ("mouseData", wt.DWORD),
                ("dwFlags", wt.DWORD), ("time", wt.DWORD),
                ("dwExtraInfo", ctypes.POINTER(wt.ULONG))]


class _U(ctypes.Union):
    _fields_ = [("ki", KEYBDINPUT), ("mi", MOUSEINPUT)]


class INPUT(ctypes.Structure):
    _fields_ = [("type", wt.DWORD), ("u", _U)]


def send(inputs):
    arr = (INPUT * len(inputs))(*inputs)
    user32.SendInput(len(inputs), arr, ctypes.sizeof(INPUT))


def find_window(title_sub: str):
    matches = []

    @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def cb(hwnd, _l):
        if not user32.IsWindowVisible(hwnd):
            return True
        n = user32.GetWindowTextLengthW(hwnd)
        if n == 0:
            return True
        b = ctypes.create_unicode_buffer(n + 1)
        user32.GetWindowTextW(hwnd, b, n + 1)
        if title_sub.lower() in b.value.lower():
            matches.append((hwnd, b.value))
        return True

    user32.EnumWindows(cb, 0)
    return matches


def focus(hwnd):
    user32.SetForegroundWindow(hwnd)
    time.sleep(0.20)


def client_rect_screen(hwnd):
    """Client-area rect in screen coords (excludes title bar/borders)."""
    r = wt.RECT()
    user32.GetClientRect(hwnd, ctypes.byref(r))
    pt = wt.POINT(0, 0)
    user32.ClientToScreen(hwnd, ctypes.byref(pt))
    return pt.x, pt.y, r.right, r.bottom  # origin_x, origin_y, width, height


def click_at(sx, sy):
    W = user32.GetSystemMetrics(SM_CXSCREEN)
    H = user32.GetSystemMetrics(SM_CYSCREEN)
    ax = int(sx * 65535 / (W - 1))
    ay = int(sy * 65535 / (H - 1))
    mv = INPUT(type=INPUT_MOUSE, u=_U(mi=MOUSEINPUT(dx=ax, dy=ay,
               dwFlags=MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE)))
    dn = INPUT(type=INPUT_MOUSE, u=_U(mi=MOUSEINPUT(dwFlags=MOUSEEVENTF_LEFTDOWN)))
    up = INPUT(type=INPUT_MOUSE, u=_U(mi=MOUSEINPUT(dwFlags=MOUSEEVENTF_LEFTUP)))
    send([mv]); time.sleep(0.08)
    send([dn]); time.sleep(0.06)
    send([up])


def tap(vk):
    dn = INPUT(type=INPUT_KEYBOARD, u=_U(ki=KEYBDINPUT(wVk=vk)))
    up = INPUT(type=INPUT_KEYBOARD, u=_U(ki=KEYBDINPUT(wVk=vk, dwFlags=KEYEVENTF_KEYUP)))
    send([dn]); time.sleep(0.05); send([up])


def type_text(text):
    """KEYEVENTF_UNICODE typing - layout-independent, chat-safe."""
    for ch in text:
        code = ord(ch)
        dn = INPUT(type=INPUT_KEYBOARD, u=_U(ki=KEYBDINPUT(wScan=code, dwFlags=KEYEVENTF_UNICODE)))
        up = INPUT(type=INPUT_KEYBOARD, u=_U(ki=KEYBDINPUT(wScan=code,
                   dwFlags=KEYEVENTF_UNICODE | KEYEVENTF_KEYUP)))
        send([dn]); time.sleep(0.015); send([up]); time.sleep(0.015)


def main():
    ap = argparse.ArgumentParser(description="mano de supervisor sobre la ventana de MC")
    ap.add_argument("--title", default="Minecraft")
    ap.add_argument("--click", nargs=2, type=float, metavar=("FX", "FY"),
                    help="click en fracciones del area cliente (0..1)")
    ap.add_argument("--click-px", nargs=2, type=int, metavar=("PX", "PY"),
                    help="click en pixeles del area cliente")
    ap.add_argument("--key", choices=sorted(VK.keys()))
    ap.add_argument("--type", dest="text", help="teclear texto (unicode)")
    ap.add_argument("--enter", action="store_true", help="Enter al final del texto")
    ap.add_argument("--no-focus", action="store_true")
    args = ap.parse_args()

    m = find_window(args.title)
    if not m:
        print(f"[drive] sin ventana '{args.title}'", file=sys.stderr)
        return 1
    hwnd, title = m[0]
    if not args.no_focus:
        focus(hwnd)

    ox, oy, w, h = client_rect_screen(hwnd)
    did = []
    if args.click:
        click_at(ox + int(args.click[0] * w), oy + int(args.click[1] * h))
        did.append(f"click({args.click[0]:.2f},{args.click[1]:.2f})")
    if args.click_px:
        click_at(ox + args.click_px[0], oy + args.click_px[1])
        did.append(f"click_px{tuple(args.click_px)}")
    if args.key:
        tap(VK[args.key])
        did.append(f"key({args.key})")
    if args.text is not None:
        type_text(args.text)
        did.append(f"type({len(args.text)}ch)")
        if args.enter:
            time.sleep(0.10)
            tap(VK["enter"])
            did.append("enter")
    print(f"[drive] '{title}' {w}x{h} @({ox},{oy}) -> {' + '.join(did) if did else 'nada'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
# Made with my soul - Swately <3
