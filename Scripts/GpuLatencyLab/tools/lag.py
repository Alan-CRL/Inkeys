import ctypes, sys, time, math, zlib, struct, json
from ctypes import wintypes

# 可见延迟测量：按住左键以 REV 圈/秒沿圆周注入，首圈内多次截屏（DWM 合成后的屏幕），
# 比较墨迹尖端角度与截屏时刻的注入角度，换算可见延迟。
# 用法：python -I lag.py CX CY R TAG OUTDIR
user32 = ctypes.WinDLL("user32"); gdi32 = ctypes.WinDLL("gdi32")
user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
for f, r, a in [(user32.GetDC, wintypes.HDC, [wintypes.HWND]), (gdi32.CreateCompatibleDC, wintypes.HDC, [wintypes.HDC]),
                (gdi32.CreateCompatibleBitmap, wintypes.HBITMAP, [wintypes.HDC, ctypes.c_int, ctypes.c_int]),
                (gdi32.SelectObject, wintypes.HGDIOBJ, [wintypes.HDC, wintypes.HGDIOBJ]),
                (gdi32.BitBlt, wintypes.BOOL, [wintypes.HDC] + [ctypes.c_int] * 4 + [wintypes.HDC, ctypes.c_int, ctypes.c_int, wintypes.DWORD]),
                (gdi32.GetDIBits, ctypes.c_int, [wintypes.HDC, wintypes.HBITMAP, wintypes.UINT, wintypes.UINT, ctypes.c_void_p, ctypes.c_void_p, wintypes.UINT])]:
    f.restype = r; f.argtypes = a

cx, cy, R = map(float, sys.argv[1:4]); tag = sys.argv[4]; outdir = sys.argv[5]
REV = 0.5; HZ = 125.0; SHOTS = [0.6, 0.9, 1.2, 1.5, 1.8]
W = user32.GetSystemMetrics(0); H = user32.GetSystemMetrics(1)
# 只截圆周外接方框，减小截屏开销
bx, by = int(cx - R - 30), int(cy - R - 30); bw = bh = int(2 * R + 60)
sdc = user32.GetDC(None); mdc = gdi32.CreateCompatibleDC(sdc)
bmp = gdi32.CreateCompatibleBitmap(sdc, bw, bh); gdi32.SelectObject(mdc, bmp)
class BIH(ctypes.Structure):
    _fields_ = [("biSize", wintypes.DWORD), ("biWidth", wintypes.LONG), ("biHeight", wintypes.LONG),
                ("biPlanes", wintypes.WORD), ("biBitCount", wintypes.WORD), ("biCompression", wintypes.DWORD),
                ("biSizeImage", wintypes.DWORD), ("a", wintypes.LONG), ("b", wintypes.LONG), ("c", wintypes.DWORD), ("d", wintypes.DWORD)]
bi = BIH(); bi.biSize = ctypes.sizeof(BIH); bi.biWidth = bw; bi.biHeight = -bh; bi.biPlanes = 1; bi.biBitCount = 32
def grab():
    gdi32.BitBlt(mdc, 0, 0, bw, bh, sdc, bx, by, 0x00CC0020)
    buf = ctypes.create_string_buffer(bw * bh * 4)
    gdi32.GetDIBits(mdc, bmp, 0, bh, buf, ctypes.byref(bi), 0)
    return buf.raw

class MOUSEINPUT(ctypes.Structure):
    _fields_ = [("dx", wintypes.LONG), ("dy", wintypes.LONG), ("mouseData", wintypes.DWORD),
                ("dwFlags", wintypes.DWORD), ("time", wintypes.DWORD), ("dwExtraInfo", ctypes.c_size_t)]
class INPUT(ctypes.Structure):
    class _U(ctypes.Union): _fields_ = [("mi", MOUSEINPUT), ("pad", ctypes.c_byte * 32)]
    _anonymous_ = ("u",); _fields_ = [("type", wintypes.DWORD), ("u", _U)]
def send(x, y, flags):
    i = INPUT(); i.type = 0
    i.mi.dx = int(round(x * 65535 / (W - 1))); i.mi.dy = int(round(y * 65535 / (H - 1)))
    i.mi.dwFlags = flags | 0x8000 | 0x0001
    user32.SendInput(1, ctypes.byref(i), ctypes.sizeof(INPUT))

def ang(t): return t * 2 * math.pi * REV
send(cx + R, cy, 0); time.sleep(0.1)
ref = grab()
send(cx + R, cy, 0x0002)
t0 = time.perf_counter(); n = 0; shots = []; si = 0
while True:
    t = time.perf_counter() - t0
    if t >= 2.1: break
    a = ang(t); send(cx + R * math.cos(a), cy + R * math.sin(a), 0)
    if si < len(SHOTS) and t >= SHOTS[si]:
        ta = time.perf_counter() - t0; img = grab(); tb = time.perf_counter() - t0
        shots.append(((ta + tb) / 2, img)); si += 1
    n += 1
    nxt = t0 + n / HZ
    while time.perf_counter() < nxt: pass
send(cx + R, cy, 0x0004)

# 分析：环带 R±12 内与参考帧差异明显的像素视为墨迹，取首圈内的最大角度为尖端。
res = []
for (ts, img) in shots:
    angles = []
    for k in range(0, 3600):
        th = k / 3600 * 2 * math.pi
        hit = 0
        for dr in range(-10, 11, 2):
            px = int(round(cx + (R + dr) * math.cos(th))) - bx; py = int(round(cy + (R + dr) * math.sin(th))) - by
            o = (py * bw + px) * 4
            # 红色墨迹：R 高、G/B 低，且相对参考帧有变化
            if img[o + 2] > 150 and img[o + 1] < 90 and img[o] < 90 and abs(img[o + 2] - ref[o + 2]) + abs(img[o + 1] - ref[o + 1]) > 60: hit += 1
        if hit >= 1: angles.append(th)
    expect = ang(ts)
    # 墨迹从 0 角起连续增长；取不超过期望角的最大命中角，容忍少量缺口
    tip = 0.0; last = 0.0
    for th in angles:
        if th - last > 0.35: break
        tip = last = th
    lag = (expect - tip) / (2 * math.pi * REV) * 1000.0
    res.append({"t": round(ts, 3), "expectDeg": round(math.degrees(expect), 1), "tipDeg": round(math.degrees(tip), 1), "lagMs": round(lag, 1), "hits": len(angles)})
print(json.dumps({"tag": tag, "moves": n, "shots": res}))
