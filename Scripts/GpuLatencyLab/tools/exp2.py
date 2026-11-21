import subprocess, time, sys, os, datetime, json
import os
# 仓库根目录：脚本位于 Scripts/GpuLatencyLab/<子目录>/，可用环境变量 INKEYS_REPO 覆盖；临时工作目录放在系统 TEMP 下。
REPO = os.environ.get("INKEYS_REPO") or os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
LAB = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
WORK = os.path.join(os.environ.get("TEMP", "."), "inkeys-gpu-latency")
os.makedirs(os.path.join(WORK, "wpr"), exist_ok=True)
BUILD_GLOB = os.path.join(REPO, "Build", "*")
T = os.path.dirname(os.path.abspath(__file__))
PY = sys.executable
BIN = os.path.join(REPO, "Build", "ARM64", "Debug")
STRESS = os.path.join(REPO, "Build", "Tools", "StressLoad", "arm64", "StressLoad.exe")
DRAW_BTN = os.environ.get("DRAW_BTN", "1305,1755").split(",")
POS = [(600, 650, 230), (1440, 1250, 230), (2300, 650, 230)]

def now(): return datetime.datetime.now().strftime("%H:%M:%S.%f")[:-3]
def run(*a): return subprocess.run([PY, "-I"] + list(a), capture_output=True, text=True).stdout.strip()
def pid(name):
    out = subprocess.run(["tasklist", "/FI", f"IMAGENAME eq {name}", "/FO", "CSV", "/NH"], capture_output=True, text=True).stdout
    for line in out.splitlines():
        parts = line.strip('"').split('","')
        if len(parts) > 1 and parts[0].lower() == name.lower(): return parts[1]
    return None
def stop_inkeys():
    if not pid("Inkeys.exe"): return
    subprocess.run(["taskkill", "/IM", "Inkeys.exe"], capture_output=True)
    for _ in range(50):
        if not pid("Inkeys.exe"): return
        time.sleep(0.1)
    subprocess.run(["taskkill", "/F", "/IM", "Inkeys.exe"], capture_output=True); time.sleep(1)
def start_inkeys():
    subprocess.Popen([os.path.join(BIN, "Inkeys.exe")], cwd=BIN)
    time.sleep(8)
    run(os.path.join(T, "mouse.py"), "click", DRAW_BTN[0], DRAW_BTN[1]); time.sleep(1)

configs = sys.argv[1:] or ["base", "normal", "high", "realtime", "lowstress"]
results = []
for cfg in configs:
    stop_inkeys(); start_inkeys()
    ink = pid("Inkeys.exe")
    prio = {"high": "HIGH", "realtime": "REALTIME"}.get(cfg)
    if prio: print(run(os.path.join(T, "gpuprio.py"), ink, prio).splitlines()[-1])
    stress = None
    if cfg != "base":
        stress = subprocess.Popen([STRESS, "--cpu", "0", "--gpu", os.environ.get("GPU", "8")])
        time.sleep(3)
        if cfg == "lowstress": print(run(os.path.join(T, "gpuprio.py"), str(stress.pid), "IDLE").splitlines()[-1])
    print(now(), "BEGIN", cfg, flush=True)
    for (cx, cy, r) in POS:
        out = run(os.path.join(T, "lag.py"), str(cx), str(cy), str(r), cfg, T)
        try:
            d = json.loads(out.splitlines()[-1]); results.append(d)
            print(cfg, [s["lagMs"] for s in d["shots"]], flush=True)
        except Exception as e:
            print(cfg, "parse failed", out[-300:], flush=True)
        time.sleep(0.6)
    print(now(), "END", cfg, flush=True)
    if stress: stress.terminate(); stress.wait(5)
    time.sleep(1)
json.dump(results, open(os.path.join(WORK, "lag-results.json"), "w"), indent=1)
