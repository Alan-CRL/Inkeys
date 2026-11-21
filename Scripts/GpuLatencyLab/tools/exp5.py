import subprocess, time, sys, os, json, re
import os
# 仓库根目录：脚本位于 Scripts/GpuLatencyLab/<子目录>/，可用环境变量 INKEYS_REPO 覆盖；临时工作目录放在系统 TEMP 下。
REPO = os.environ.get("INKEYS_REPO") or os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
LAB = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
WORK = os.path.join(os.environ.get("TEMP", "."), "inkeys-gpu-latency")
os.makedirs(os.path.join(WORK, "wpr"), exist_ok=True)
BUILD_GLOB = os.path.join(REPO, "Build", "*")
# 验证“饥饿后队列残留”：waitable 链（EnableWaitableWait=true），压力占前台：
#   1) 默认配置（均衡 + 关闭节流）先测 1 圈作基线；
#   2) 外部切到 NORMAL + 节流交还系统默认，画一笔持续约 3 秒制造饥饿；
#   3) 切回 HIGH + 关闭节流，等 2 秒后测 2 圈。若仍高延迟，说明饥饿期间堆积的帧留在队列里。
T = os.path.dirname(os.path.abspath(__file__))
PY = sys.executable
BIN = os.path.join(REPO, "Build", "ARM64", "Debug")
CFG = os.path.join(BIN, "Inkeys", "Config", "main.json")
STRESS = os.path.join(REPO, "Build", "Tools", "StressLoad", "arm64", "StressLoad.exe")
def run(*a): return subprocess.run([PY, "-I"] + list(a), capture_output=True, text=True).stdout.strip()
def pid():
    cmd = "Get-CimInstance Win32_Process -Filter \"name='Inkeys.exe'\" | Where-Object { $_.ExecutablePath -like '" + BUILD_GLOB + "' -and -not $_.CommandLine.Contains('--') } | Select-Object -First 1 -ExpandProperty ProcessId"
    return subprocess.run(["powershell", "-NoProfile", "-Command", cmd], capture_output=True, text=True).stdout.strip() or None
def stop():
    p = pid()
    if p: subprocess.run(["taskkill", "/F", "/PID", p], capture_output=True); time.sleep(1.5)
def set_wait(on):
    b = open(CFG, "rb").read()
    open(CFG, "wb").write(re.sub(rb'("EnableWaitableWait"\s*:\s*)(true|false)', rb'\1' + (b"true" if on else b"false"), b))
def lag(cx, cy, tag):
    out = run(os.path.join(T, "lag.py"), str(cx), str(cy), "200", tag, T)
    try: return [s["lagMs"] for s in json.loads(out.splitlines()[-1])["shots"]]
    except Exception: return ["fail"]
stop(); set_wait(True)
subprocess.Popen([os.path.join(BIN, "Inkeys.exe")], cwd=BIN); time.sleep(9)
ink = pid()
import ctypes
from ctypes import wintypes
u32 = ctypes.WinDLL("user32"); u32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
def canvas_ok():
    h = u32.WindowFromPoint(wintypes.POINT(1440, 600)); r = u32.GetAncestor(h, 2); p = wintypes.DWORD()
    u32.GetWindowThreadProcessId(r, ctypes.byref(p)); return str(p.value) == ink
for attempt in range(4):
    if canvas_ok(): break
    run(os.path.join(T, "mouse.py"), "click", "1304", "1748"); time.sleep(2)
print("canvas", canvas_ok(), flush=True)
stress = subprocess.Popen([STRESS, "--cpu", "0", "--gpu", "8"]); time.sleep(3)
print(run(os.path.join(T, "fg.py"), "focus", "InkeysStressLoadWindow"), flush=True)
print("baseline", lag(500, 500, "base"), flush=True)
run(os.path.join(T, "gpuprio.py"), ink, "NORMAL"); print(run(os.path.join(T, "throttle.py"), ink, "default")); time.sleep(2)
run(os.path.join(T, "mouse.py"), "circle", "1440", "500", "150", "3", "125")  # 约 3 秒饥饿书写
run(os.path.join(T, "gpuprio.py"), ink, "HIGH"); print(run(os.path.join(T, "throttle.py"), ink, "off")); time.sleep(2)
print("after", lag(2300, 500, "after1") + lag(1440, 1200, "after2"), flush=True)
stress.terminate(); stress.wait(5)
stop(); set_wait(False)
