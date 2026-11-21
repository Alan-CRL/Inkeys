import ctypes, sys, time, math
from ctypes import wintypes

# 用法：
#   python -I mouse.py click X Y            左键单击（物理像素）
#   python -I mouse.py circle CX CY R SEC HZ 按住左键画圆 SEC 秒，HZ 为注入频率
user32 = ctypes.WinDLL("user32", use_last_error=True)
user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))  # PER_MONITOR_AWARE_V2

INPUT_MOUSE = 0
MOUSEEVENTF_MOVE = 0x0001
MOUSEEVENTF_LEFTDOWN = 0x0002
MOUSEEVENTF_LEFTUP = 0x0004
MOUSEEVENTF_ABSOLUTE = 0x8000
MOUSEEVENTF_VIRTUALDESK = 0x4000

class MOUSEINPUT(ctypes.Structure):
    _fields_ = [("dx", wintypes.LONG), ("dy", wintypes.LONG), ("mouseData", wintypes.DWORD),
                ("dwFlags", wintypes.DWORD), ("time", wintypes.DWORD), ("dwExtraInfo", ctypes.c_size_t)]
class INPUT(ctypes.Structure):
    class _U(ctypes.Union):
        _fields_ = [("mi", MOUSEINPUT), ("pad", ctypes.c_byte * 32)]
    _anonymous_ = ("u",)
    _fields_ = [("type", wintypes.DWORD), ("u", _U)]

W = user32.GetSystemMetrics(0)
H = user32.GetSystemMetrics(1)

def send(x, y, flags):
    i = INPUT()
    i.type = INPUT_MOUSE
    i.mi.dx = int(round(x * 65535 / (W - 1)))
    i.mi.dy = int(round(y * 65535 / (H - 1)))
    i.mi.dwFlags = flags | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_MOVE
    user32.SendInput(1, ctypes.byref(i), ctypes.sizeof(INPUT))

cmd = sys.argv[1]
if cmd == "click":
    x, y = float(sys.argv[2]), float(sys.argv[3])
    send(x, y, 0); time.sleep(0.05)
    send(x, y, MOUSEEVENTF_LEFTDOWN); time.sleep(0.05)
    send(x, y, MOUSEEVENTF_LEFTUP)
elif cmd == "circle":
    cx, cy, r, sec, hz = map(float, sys.argv[2:7])
    period = 1.0 / hz
    send(cx + r, cy, 0); time.sleep(0.05)
    send(cx + r, cy, MOUSEEVENTF_LEFTDOWN)
    t0 = time.perf_counter(); n = 0
    while True:
        t = time.perf_counter() - t0
        if t >= sec: break
        a = t * 2 * math.pi * 0.8  # 每秒 0.8 圈
        send(cx + r * math.cos(a), cy + r * math.sin(a), 0)
        n += 1
        nxt = t0 + n * period
        while time.perf_counter() < nxt: pass
    send(cx + r, cy, MOUSEEVENTF_LEFTUP)
    print("moves", n)
print("screen", W, H)
