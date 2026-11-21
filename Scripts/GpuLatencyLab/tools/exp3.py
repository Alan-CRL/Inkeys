import subprocess, time, sys, os, datetime, json, re
import os
# 仓库根目录：脚本位于 Scripts/GpuLatencyLab/<子目录>/，可用环境变量 INKEYS_REPO 覆盖；临时工作目录放在系统 TEMP 下。
REPO = os.environ.get("INKEYS_REPO") or os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
LAB = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
WORK = os.path.join(os.environ.get("TEMP", "."), "inkeys-gpu-latency")
os.makedirs(os.path.join(WORK, "wpr"), exist_ok=True)
BUILD_GLOB = os.path.join(REPO, "Build", "*")
# 三种呈现状态对照（Inkeys 都提到 REALTIME，压力 GPU level 8）：
#   rt-wait   : waitable 链 + 显式等待（配置 EnableWaitableWait=true）
#   rt-nowait : waitable 链 + 不等待（EnableWaitableWait=false）
#   rt-plain  : 普通链（先在 NORMAL 下施压画一笔触发熔断重建，再提到 REALTIME）
T = os.path.dirname(os.path.abspath(__file__))
PY = sys.executable
BIN = os.path.join(REPO, "Build", "ARM64", "Debug")
CFG = os.path.join(BIN, "Inkeys", "Config", "main.json")
STRESS = os.path.join(REPO, "Build", "Tools", "StressLoad", "arm64", "StressLoad.exe")
POS = [(600, 650, 230), (1440, 1250, 230), (2300, 650, 230)]
def now(): return datetime.datetime.now().strftime("%H:%M:%S.%f")[:-3]
def run(*a): return subprocess.run([PY, "-I"] + list(a), capture_output=True, text=True).stdout.strip()
def pid(name):
    # 只认本仓库构建目录下的 Inkeys.exe，避免取到其他工作树/会话的同名进程
    cmd = "Get-CimInstance Win32_Process -Filter \"name='%s'\" | Where-Object { $_.ExecutablePath -like '" + BUILD_GLOB + "' -and -not $_.CommandLine.Contains('--') } | Sort-Object CreationDate -Descending | Select-Object -First 1 -ExpandProperty ProcessId" % name
    out = subprocess.run(["powershell", "-NoProfile", "-Command", cmd], capture_output=True, text=True).stdout.strip()
    return out or None
def stop_inkeys():
    # 只结束本仓库实例（按 PID），不碰其他会话的进程；不带 /F 的 WM_CLOSE 会让进程滞留（另行调查）
    p = pid("Inkeys.exe")
    if p: subprocess.run(["taskkill", "/F", "/PID", p], capture_output=True); time.sleep(1.5)
def set_wait(on):
    b = open(CFG, "rb").read()
    b = re.sub(rb'("EnableWaitableWait"\s*:\s*)(true|false)', rb'\1' + (b"true" if on else b"false"), b)
    open(CFG, "wb").write(b)
def start_inkeys():
    subprocess.Popen([os.path.join(BIN, "Inkeys.exe")], cwd=BIN); time.sleep(8)
    run(os.path.join(T, "mouse.py"), "click", "1305", "1755"); time.sleep(1)
def measure(cfg, results):
    print(now(), "BEGIN", cfg, "fg=" + run(os.path.join(T, "fg.py"), "who"), flush=True)
    for (cx, cy, r) in POS:
        out = run(os.path.join(T, "lag.py"), str(cx), str(cy), str(r), cfg, T)
        d = json.loads(out.splitlines()[-1]); results.append(d)
        print(cfg, [s["lagMs"] for s in d["shots"]], flush=True); time.sleep(0.6)
    print(now(), "END", cfg, flush=True)

results = []
for cfg in sys.argv[1:] or ["rt-wait", "rt-nowait", "rt-plain"]:
    stop_inkeys(); set_wait(cfg != "rt-nowait"); start_inkeys()
    ink = pid("Inkeys.exe"); print("target pid", ink, flush=True)
    if cfg.startswith("rt") and cfg != "rt-plain": print(run(os.path.join(T, "gpuprio.py"), ink, "REALTIME").splitlines()[-1])
    if cfg == "high-wait": print(run(os.path.join(T, "gpuprio.py"), ink, "HIGH").splitlines()[-1])
    if cfg == "noeco-wait": print(run(os.path.join(T, "throttle.py"), ink, "off"))
    stress = subprocess.Popen([STRESS, "--cpu", "0", "--gpu", os.environ.get("GPU", "8")]); time.sleep(3)
    if os.environ.get("FG", "stress") == "stress": print(run(os.path.join(T, "fg.py"), "focus", "InkeysStressLoadWindow"), flush=True)
    if cfg == "rt-plain":
        run(os.path.join(T, "mouse.py"), "circle", "1440", "300", "120", "3", "125")  # 触发熔断
        time.sleep(1.5); run(os.path.join(T, "gpuprio.py"), ink, "REALTIME"); time.sleep(1.5)
    measure(cfg, results)
    stress.terminate(); stress.wait(5); time.sleep(1)
stop_inkeys()
json.dump(results, open(os.path.join(WORK, "lag-results-3.json"), "w"), indent=1)
