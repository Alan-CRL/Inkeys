import ctypes, sys
from ctypes import wintypes

# 用法：python -I gpuprio.py <pid|self> [get|IDLE|BELOW_NORMAL|NORMAL|ABOVE_NORMAL|HIGH|REALTIME]
gdi32 = ctypes.WinDLL("gdi32")
k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = wintypes.HANDLE
NAMES = ["IDLE", "BELOW_NORMAL", "NORMAL", "ABOVE_NORMAL", "HIGH", "REALTIME"]
PROCESS_SET_INFORMATION = 0x0200
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
PROCESS_QUERY_INFORMATION = 0x0400

target = sys.argv[1]
action = sys.argv[2] if len(sys.argv) > 2 else "get"
if target == "self":
    h = k32.GetCurrentProcess()
else:
    h = k32.OpenProcess(PROCESS_SET_INFORMATION | PROCESS_QUERY_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION, False, int(target))
    if not h:
        print("OpenProcess failed", ctypes.get_last_error()); sys.exit(1)

get = gdi32.D3DKMTGetProcessSchedulingPriorityClass
get.argtypes = [wintypes.HANDLE, ctypes.POINTER(ctypes.c_int)]
setf = gdi32.D3DKMTSetProcessSchedulingPriorityClass
setf.argtypes = [wintypes.HANDLE, ctypes.c_int]
v = ctypes.c_int(-1)
st = get(h, ctypes.byref(v)) & 0xFFFFFFFF
print("before status=0x%08X class=%s" % (st, NAMES[v.value] if 0 <= v.value < 6 else v.value))
if action != "get":
    st = setf(h, NAMES.index(action)) & 0xFFFFFFFF
    print("set %s status=0x%08X" % (action, st))
    st = get(h, ctypes.byref(v)) & 0xFFFFFFFF
    print("after status=0x%08X class=%s" % (st, NAMES[v.value] if 0 <= v.value < 6 else v.value))
