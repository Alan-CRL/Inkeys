import ctypes, sys
from ctypes import wintypes
# 用法：python -I throttle.py PID off|on|default
# off：显式关闭执行速度节流（不进入 EcoQoS）；on：显式开启；default：交还系统自动决定。
k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = wintypes.HANDLE
class STATE(ctypes.Structure):
    _fields_ = [("Version", wintypes.ULONG), ("ControlMask", wintypes.ULONG), ("StateMask", wintypes.ULONG)]
ProcessPowerThrottling = 4
EXECUTION_SPEED = 0x1
pid, mode = int(sys.argv[1]), sys.argv[2]
h = k32.OpenProcess(0x0200 | 0x1000, False, pid)  # PROCESS_SET_INFORMATION | QUERY_LIMITED
if not h: print("OpenProcess failed", ctypes.get_last_error()); sys.exit(1)
s = STATE(1, 0 if mode == "default" else EXECUTION_SPEED, EXECUTION_SPEED if mode == "on" else 0)
ok = k32.SetProcessInformation(h, ProcessPowerThrottling, ctypes.byref(s), ctypes.sizeof(s))
print("SetProcessInformation(PowerThrottling,%s) ok=%d err=%d" % (mode, ok, ctypes.get_last_error()))
