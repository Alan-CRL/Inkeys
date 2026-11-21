import subprocess, time, sys, os, datetime, re
import os
# 仓库根目录：脚本位于 Scripts/GpuLatencyLab/<子目录>/，可用环境变量 INKEYS_REPO 覆盖；临时工作目录放在系统 TEMP 下。
REPO = os.environ.get("INKEYS_REPO") or os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
LAB = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
WORK = os.path.join(os.environ.get("TEMP", "."), "inkeys-gpu-latency")
os.makedirs(os.path.join(WORK, "wpr"), exist_ok=True)
BUILD_GLOB = os.path.join(REPO, "Build", "*")
# WPR 场景：Inkeys REALTIME + 开启等待；无压力画 2 圆 → GPU 压力画 3 圆。打印本地时间用于对齐轨迹。
T = os.path.dirname(os.path.abspath(__file__))
PY = sys.executable
BIN = os.path.join(REPO, "Build", "ARM64", "Debug")
CFG = os.path.join(BIN, "Inkeys", "Config", "main.json")
STRESS = os.path.join(REPO, "Build", "Tools", "StressLoad", "arm64", "StressLoad.exe")
W = os.path.join(WORK, "wpr")
def now(): return datetime.datetime.now().strftime("%H:%M:%S.%f")[:-3]
def run(*a): return subprocess.run([PY, "-I"] + list(a), capture_output=True, text=True).stdout.strip()
def pid(name):
    out = subprocess.run(["tasklist", "/FI", f"IMAGENAME eq {name}", "/FO", "CSV", "/NH"], capture_output=True, text=True).stdout
    for line in out.splitlines():
        parts = line.strip('"').split('","')
        if len(parts) > 1 and parts[0].lower() == name.lower(): return parts[1]
    return None
b = open(CFG, "rb").read(); orig = b
open(CFG, "wb").write(re.sub(rb'("EnableWaitableWait"\s*:\s*)(true|false)', rb'\1true', b))
try:
    subprocess.Popen([os.path.join(BIN, "Inkeys.exe")], cwd=BIN); time.sleep(8)
    run(os.path.join(T, "mouse.py"), "click", "1305", "1755"); time.sleep(1)
    ink = pid("Inkeys.exe"); print("inkeys", ink); run(os.path.join(T, "gpuprio.py"), ink, "REALTIME")
    for f in ("started.flag", "stop.flag", "done.flag"):
        p = os.path.join(W, f)
        if os.path.exists(p): os.remove(p)
    subprocess.run(["powershell", "-NoProfile", "-Command",
                    f"Start-Process -FilePath '{os.path.join(LAB, 'wpr', 'record.cmd')}' -Verb RunAs -WindowStyle Hidden"])
    for _ in range(360):
        if os.path.exists(os.path.join(W, "started.flag")): break
        time.sleep(0.5)
    else:
        print("recorder not started"); raise SystemExit(1)
    print(now(), "recording; start rc", open(os.path.join(W, "started.flag")).read().strip(), flush=True)
    time.sleep(1)
    print(now(), "BEGIN idle-draw", flush=True)
    for (cx, cy) in [(600, 650), (2300, 650)]:
        print(run(os.path.join(T, "lag.py"), str(cx), str(cy), "230", "nostress", T)[-200:]); time.sleep(0.6)
    print(now(), "END idle-draw", flush=True)
    stress = subprocess.Popen([STRESS, "--cpu", "0", "--gpu", "8"]); time.sleep(3)
    print(now(), "BEGIN stress-draw", flush=True)
    for (cx, cy) in [(600, 1350), (1440, 1250), (2300, 1350)]:
        print(run(os.path.join(T, "lag.py"), str(cx), str(cy), "230", "stress", T)[-200:]); time.sleep(0.6)
    print(now(), "END stress-draw", flush=True)
    stress.terminate(); stress.wait(5); time.sleep(1)
    open(os.path.join(W, "stop.flag"), "w").write("1")
    for _ in range(240):
        if os.path.exists(os.path.join(W, "done.flag")): break
        time.sleep(0.5)
    print(now(), "recorder done", open(os.path.join(W, "done.flag")).read().strip() if os.path.exists(os.path.join(W, "done.flag")) else "timeout")
finally:
    subprocess.run(["taskkill", "/F", "/IM", "Inkeys.exe"], capture_output=True)
    open(CFG, "wb").write(orig)
