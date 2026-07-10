# tools/screen_peek.py
# Supervisor-side capture of the REAL Minecraft window (GUI/HUD included) via Win32
# PrintWindow. Exists because frame.v1 is a PRE-GUI capture: neither the brain nor the
# supervising LLMs can see open screens (a stuck crafting-table GUI was invisible to
# every telemetry channel on 2026-07-10). Supervisor-only observability — the agent's
# gated perception channel is NOT widened by this tool.
#
# Usage:
#   python tools/screen_peek.py                    -> telemetry/frames/peek_<ts>.png
#   python tools/screen_peek.py --out shot.png --title Minecraft
import argparse
import ctypes
import ctypes.wintypes as wt
import datetime
import pathlib
import sys

from PIL import Image

user32 = ctypes.windll.user32
gdi32 = ctypes.windll.gdi32


def find_window(title_sub: str):
    """First visible top-level window whose title contains title_sub (case-insensitive)."""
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


def capture(hwnd) -> Image.Image:
    """PrintWindow capture (works for background windows; PW_RENDERFULLCONTENT=2 for GL)."""
    rect = wt.RECT()
    user32.GetWindowRect(hwnd, ctypes.byref(rect))
    w, h = rect.right - rect.left, rect.bottom - rect.top
    if w <= 0 or h <= 0:
        raise RuntimeError(f"ventana con tamano invalido {w}x{h}")

    hdc_win = user32.GetWindowDC(hwnd)
    hdc_mem = gdi32.CreateCompatibleDC(hdc_win)
    hbmp = gdi32.CreateCompatibleBitmap(hdc_win, w, h)
    gdi32.SelectObject(hdc_mem, hbmp)
    ok = user32.PrintWindow(hwnd, hdc_mem, 2)  # 2 = PW_RENDERFULLCONTENT

    class BITMAPINFOHEADER(ctypes.Structure):
        _fields_ = [("biSize", wt.DWORD), ("biWidth", wt.LONG), ("biHeight", wt.LONG),
                    ("biPlanes", wt.WORD), ("biBitCount", wt.WORD), ("biCompression", wt.DWORD),
                    ("biSizeImage", wt.DWORD), ("biXPelsPerMeter", wt.LONG),
                    ("biYPelsPerMeter", wt.LONG), ("biClrUsed", wt.DWORD),
                    ("biClrImportant", wt.DWORD)]

    bmi = BITMAPINFOHEADER()
    bmi.biSize = ctypes.sizeof(BITMAPINFOHEADER)
    bmi.biWidth, bmi.biHeight = w, -h  # top-down
    bmi.biPlanes, bmi.biBitCount = 1, 32

    buf = ctypes.create_string_buffer(w * h * 4)
    gdi32.GetDIBits(hdc_mem, hbmp, 0, h, buf, ctypes.byref(bmi), 0)

    gdi32.DeleteObject(hbmp)
    gdi32.DeleteDC(hdc_mem)
    user32.ReleaseDC(hwnd, hdc_win)

    img = Image.frombuffer("RGBA", (w, h), buf.raw, "raw", "BGRA", 0, 1).convert("RGB")
    if not ok:
        print("[peek] AVISO: PrintWindow devolvio 0 - la captura puede estar en negro", file=sys.stderr)
    return img


def main():
    ap = argparse.ArgumentParser(description="captura la ventana real de Minecraft (GUI incluida)")
    ap.add_argument("--title", default="Minecraft", help="substring del titulo de la ventana")
    ap.add_argument("--out", default=None, help="ruta del PNG de salida")
    args = ap.parse_args()

    matches = find_window(args.title)
    if not matches:
        print(f"[peek] ninguna ventana visible contiene '{args.title}'", file=sys.stderr)
        return 1
    hwnd, title = matches[0]
    if len(matches) > 1:
        print(f"[peek] {len(matches)} coincidencias; uso la primera: '{title}'", file=sys.stderr)

    out = args.out
    if out is None:
        stamp = datetime.datetime.now().strftime("%Y%m%d_%H%M%S")
        d = pathlib.Path(__file__).resolve().parent.parent / "telemetry" / "frames"
        d.mkdir(parents=True, exist_ok=True)
        out = str(d / f"peek_{stamp}.png")

    img = capture(hwnd)
    img.save(out)
    print(f"[peek] '{title}' {img.width}x{img.height} -> {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
# Made with my soul - Swately <3
