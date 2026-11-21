import ctypes, sys, zlib, struct
from ctypes import wintypes

# 用法：python -I shot.py OUT.png [SCALE_DIV]  截主屏并按整数倍缩小，写 PNG（纯标准库）。
user32 = ctypes.WinDLL("user32"); gdi32 = ctypes.WinDLL("gdi32")
user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
out = sys.argv[1]; div = int(sys.argv[2]) if len(sys.argv) > 2 else 3
W = user32.GetSystemMetrics(0); H = user32.GetSystemMetrics(1)
user32.GetDC.restype = wintypes.HDC
gdi32.CreateCompatibleDC.restype = wintypes.HDC
gdi32.CreateCompatibleBitmap.restype = wintypes.HBITMAP
user32.GetDC.argtypes=[wintypes.HWND]
gdi32.CreateCompatibleDC.argtypes=[wintypes.HDC]
gdi32.CreateCompatibleBitmap.argtypes=[wintypes.HDC,ctypes.c_int,ctypes.c_int]
gdi32.SelectObject.argtypes=[wintypes.HDC,wintypes.HGDIOBJ]
gdi32.BitBlt.argtypes=[wintypes.HDC,ctypes.c_int,ctypes.c_int,ctypes.c_int,ctypes.c_int,wintypes.HDC,ctypes.c_int,ctypes.c_int,wintypes.DWORD]
gdi32.GetDIBits.argtypes=[wintypes.HDC,wintypes.HBITMAP,wintypes.UINT,wintypes.UINT,ctypes.c_void_p,ctypes.c_void_p,wintypes.UINT]
sdc = user32.GetDC(None); mdc = gdi32.CreateCompatibleDC(sdc)
bmp = gdi32.CreateCompatibleBitmap(sdc, W, H); gdi32.SelectObject(mdc, bmp)
gdi32.BitBlt(mdc, 0, 0, W, H, sdc, 0, 0, 0x00CC0020 | 0x40000000)

class BIH(ctypes.Structure):
    _fields_ = [("biSize", wintypes.DWORD), ("biWidth", wintypes.LONG), ("biHeight", wintypes.LONG),
                ("biPlanes", wintypes.WORD), ("biBitCount", wintypes.WORD), ("biCompression", wintypes.DWORD),
                ("biSizeImage", wintypes.DWORD), ("a", wintypes.LONG), ("b", wintypes.LONG),
                ("c", wintypes.DWORD), ("d", wintypes.DWORD)]
bi = BIH(); bi.biSize = ctypes.sizeof(BIH); bi.biWidth = W; bi.biHeight = -H; bi.biPlanes = 1; bi.biBitCount = 32
buf = ctypes.create_string_buffer(W * H * 4)
gdi32.GetDIBits(mdc, bmp, 0, H, buf, ctypes.byref(bi), 0)
raw = buf.raw
w2, h2 = W // div, H // div
rows = []
for y in range(h2):
    row = bytearray(b"\x00")
    base = (y * div) * W * 4
    for x in range(w2):
        i = base + x * div * 4
        row += bytes((raw[i + 2], raw[i + 1], raw[i]))
    rows.append(bytes(row))
def chunk(t, d): return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w2, h2, 8, 2, 0, 0, 0)) + \
      chunk(b"IDAT", zlib.compress(b"".join(rows), 6)) + chunk(b"IEND", b"")
open(out, "wb").write(png)
print("screen %dx%d -> %s (%dx%d)" % (W, H, out, w2, h2))
