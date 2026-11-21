import ctypes, sys, time
from ctypes import wintypes
# 用法：python -I fg.py focus CLASSNAME   点击该类窗口的标题栏使其成为前台
#       python -I fg.py who                打印当前前台窗口所属进程
user32 = ctypes.WinDLL("user32"); k32 = ctypes.WinDLL("kernel32"); psapi = ctypes.WinDLL("psapi")
user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
user32.FindWindowW.restype = wintypes.HWND
user32.GetForegroundWindow.restype = wintypes.HWND
k32.OpenProcess.restype = wintypes.HANDLE
def who():
    h = user32.GetForegroundWindow(); pid = wintypes.DWORD()
    user32.GetWindowThreadProcessId(h, ctypes.byref(pid))
    ph = k32.OpenProcess(0x1000, False, pid.value); buf = ctypes.create_unicode_buffer(260); n = wintypes.DWORD(260)
    if ph: k32.QueryFullProcessImageNameW(ph, 0, buf, ctypes.byref(n))
    return "%s(%d)" % (buf.value.split("\\")[-1], pid.value)
if sys.argv[1] == "who":
    print(who())
else:
    h = user32.FindWindowW(sys.argv[2], None)
    if not h: print("window not found"); sys.exit(1)
    # 注入一次 Alt 按下/抬起以解除前台锁，再 SetForegroundWindow（绘制模式下画布接管点击，不能靠点标题栏）
    VK_MENU = 0x12
    user32.keybd_event(VK_MENU, 0, 0, 0); user32.keybd_event(VK_MENU, 0, 2, 0)
    user32.ShowWindow(h, 9); user32.SetForegroundWindow(h)
    time.sleep(0.3)
    print("foreground:", who())
