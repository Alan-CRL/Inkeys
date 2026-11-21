import subprocess, time, sys, os, re, ctypes
import os
# 仓库根目录：脚本位于 Scripts/GpuLatencyLab/<子目录>/，可用环境变量 INKEYS_REPO 覆盖；临时工作目录放在系统 TEMP 下。
REPO = os.environ.get("INKEYS_REPO") or os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
LAB = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
WORK = os.path.join(os.environ.get("TEMP", "."), "inkeys-gpu-latency")
os.makedirs(os.path.join(WORK, "wpr"), exist_ok=True)
BUILD_GLOB = os.path.join(REPO, "Build", "*")
from ctypes import wintypes
# 用法：python -I start_draw.py wait|plain —— 设置 EnableWaitableWait，启动本仓库 Inkeys 并确认进入绘制模式。
BIN = os.path.join(REPO, "Build", "ARM64", "Debug")
CFG = os.path.join(BIN, "Inkeys", "Config", "main.json")
T = os.path.dirname(os.path.abspath(__file__))
b = open(CFG, "rb").read()
open(CFG, "wb").write(re.sub(rb'("EnableWaitableWait"\s*:\s*)(true|false)', rb'\1' + (b"true" if sys.argv[1] == "wait" else b"false"), b))
subprocess.Popen([os.path.join(BIN, "Inkeys.exe")], cwd=BIN); time.sleep(9)
cmd = "Get-CimInstance Win32_Process -Filter \"name='Inkeys.exe'\" | Where-Object { $_.ExecutablePath -like '" + BUILD_GLOB + "' -and -not $_.CommandLine.Contains('--') } | Select-Object -First 1 -ExpandProperty ProcessId"
ink = subprocess.run(["powershell", "-NoProfile", "-Command", cmd], capture_output=True, text=True).stdout.strip()
u32 = ctypes.WinDLL("user32"); u32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
def ok():
    h = u32.WindowFromPoint(wintypes.POINT(1440, 600)); r = u32.GetAncestor(h, 2); p = wintypes.DWORD()
    u32.GetWindowThreadProcessId(r, ctypes.byref(p)); return str(p.value) == ink
for _ in range(4):
    if ok(): break
    subprocess.run([sys.executable, "-I", os.path.join(T, "mouse.py"), "click", "1304", "1748"], capture_output=True); time.sleep(2)
print("pid", ink, "canvas", ok())
