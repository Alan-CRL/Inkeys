import subprocess, time, sys, os, datetime
import os
# 仓库根目录：脚本位于 Scripts/GpuLatencyLab/<子目录>/，可用环境变量 INKEYS_REPO 覆盖；临时工作目录放在系统 TEMP 下。
REPO = os.environ.get("INKEYS_REPO") or os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
LAB = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
WORK = os.path.join(os.environ.get("TEMP", "."), "inkeys-gpu-latency")
os.makedirs(os.path.join(WORK, "wpr"), exist_ok=True)
BUILD_GLOB = os.path.join(REPO, "Build", "*")
# 实验编排：每个阶段画圆 SEC 秒，打印本地时间供日志对照。
T = os.path.dirname(os.path.abspath(__file__))
PY = sys.executable
STRESS = os.path.join(REPO, "Build", "Tools", "StressLoad", "arm64", "StressLoad.exe")
SEC = float(os.environ.get("SEC", "6"))

def now(): return datetime.datetime.now().strftime("%H:%M:%S.%f")[:-3]
def run(*a): return subprocess.run([PY, "-I"] + list(a), capture_output=True, text=True).stdout.strip()
def pid(name):
    out = subprocess.run(["tasklist", "/FI", f"IMAGENAME eq {name}", "/FO", "CSV", "/NH"], capture_output=True, text=True).stdout
    for line in out.splitlines():
        parts = line.strip('"').split('","')
        if len(parts) > 1 and parts[0].lower() == name.lower(): return parts[1]
    return None
def draw(tag):
    print(now(), "BEGIN", tag, flush=True)
    run(os.path.join(T, "mouse.py"), "circle", "1440", "900", "350", str(SEC), "125")
    print(now(), "END", tag, flush=True)
    time.sleep(1.2)

ink = pid("Inkeys.exe"); print("inkeys pid", ink)
phases = sys.argv[1:] or ["base", "stress", "stress-high", "stress-realtime", "stress-normal"]
stress = None
for ph in phases:
    if ph.startswith("stress") and stress is None:
        stress = subprocess.Popen([STRESS, "--cpu", "0", "--gpu", os.environ.get("GPU", "8")])
        time.sleep(2.5)
        print(now(), "stress pid", stress.pid, flush=True)
    if ph == "stress-high": print(run(os.path.join(T, "gpuprio.py"), ink, "HIGH"))
    if ph == "stress-realtime": print(run(os.path.join(T, "gpuprio.py"), ink, "REALTIME"))
    if ph == "stress-normal": print(run(os.path.join(T, "gpuprio.py"), ink, "NORMAL"))
    if ph == "stress-lowstress":
        print(run(os.path.join(T, "gpuprio.py"), ink, "NORMAL"))
        print(run(os.path.join(T, "gpuprio.py"), str(stress.pid), "IDLE"))
    draw(ph)
if stress:
    stress.terminate(); stress.wait(5); print(now(), "stress stopped")
print(run(os.path.join(T, "gpuprio.py"), ink, "NORMAL"))
