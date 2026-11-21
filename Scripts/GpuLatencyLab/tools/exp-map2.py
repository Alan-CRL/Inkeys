import subprocess, time, sys, os, datetime
import os
# 仓库根目录：脚本位于 Scripts/GpuLatencyLab/<子目录>/，可用环境变量 INKEYS_REPO 覆盖；临时工作目录放在系统 TEMP 下。
REPO = os.environ.get("INKEYS_REPO") or os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
LAB = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
WORK = os.path.join(os.environ.get("TEMP", "."), "inkeys-gpu-latency")
os.makedirs(os.path.join(WORK, "wpr"), exist_ok=True)
BUILD_GLOB = os.path.join(REPO, "Build", "*")
# WPR 映射测试：Inkeys 依次切换 6 个 D3DKMT 调度类；探针依次 SetGPUThreadPriority 相对/绝对值。
T = os.path.dirname(os.path.abspath(__file__))
PY = sys.executable
BIN = os.path.join(REPO, "Build", "ARM64", "Debug")
W = os.path.join(WORK, "wpr")
PROBE = os.path.join(LAB, "probe", "gpuprio_probe.exe")
def now(): return datetime.datetime.now().strftime("%H:%M:%S.%f")[:-3]
def run(*a): return subprocess.run([PY, "-I"] + list(a), capture_output=True, text=True).stdout.strip()
def pid():
    cmd = ("Get-CimInstance Win32_Process -Filter \"name='Inkeys.exe'\" | Where-Object { $_.ExecutablePath -like "
           "'" + BUILD_GLOB + "' -and -not $_.CommandLine.Contains('--') } | "
           "Sort-Object CreationDate -Descending | Select-Object -First 1 -ExpandProperty ProcessId")
    return subprocess.run(["powershell", "-NoProfile", "-Command", cmd], capture_output=True, text=True).stdout.strip() or None
subprocess.Popen([os.path.join(BIN, "Inkeys.exe")], cwd=BIN); time.sleep(8)
ink = pid(); print("inkeys pid", ink, flush=True)
try:
    for f in ("started.flag", "stop.flag", "done.flag", "trace.etl"):
        p = os.path.join(W, f)
        if os.path.exists(p): os.remove(p)
    subprocess.run(["powershell", "-NoProfile", "-Command",
                    f"Start-Process -FilePath '{os.path.join(LAB, 'wpr', 'record.cmd')}' -Verb RunAs -WindowStyle Hidden"])
    for _ in range(360):
        if os.path.exists(os.path.join(W, "started.flag")): break
        time.sleep(0.5)
    else:
        print("recorder not started"); raise SystemExit(1)
    time.sleep(1.5)
    print(now(), "recording", flush=True)
    print(now(), "inkeys throttle", run(os.path.join(T, "throttle.py"), ink, "off"), flush=True); time.sleep(2)
    for cls in ["ABOVE_NORMAL", "HIGH", "REALTIME", "HIGH", "NORMAL"]:
        print(now(), "inkeys", cls, run(os.path.join(T, "gpuprio.py"), ink, cls).splitlines()[-1], flush=True)
        time.sleep(1.5)
    print(now(), "probe start", flush=True)
    print(subprocess.run([PROBE, "1500", "eco"], capture_output=True, text=True).stdout, flush=True)
    time.sleep(1)
    open(os.path.join(W, "stop.flag"), "w").write("1")
    for _ in range(240):
        if os.path.exists(os.path.join(W, "done.flag")): break
        time.sleep(0.5)
    print(now(), "recorder done", open(os.path.join(W, "stop.txt"), errors="replace").read().strip()[-60:])
finally:
    if ink: subprocess.run(["taskkill", "/F", "/PID", ink], capture_output=True)
