import subprocess, time, sys, os, json, re
import os
# 仓库根目录：脚本位于 Scripts/GpuLatencyLab/<子目录>/，可用环境变量 INKEYS_REPO 覆盖；临时工作目录放在系统 TEMP 下。
REPO = os.environ.get("INKEYS_REPO") or os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
LAB = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
WORK = os.path.join(os.environ.get("TEMP", "."), "inkeys-gpu-latency")
os.makedirs(os.path.join(WORK, "wpr"), exist_ok=True)
BUILD_GLOB = os.path.join(REPO, "Build", "*")
# 快速 A/B：默认配置（Inkeys 启动时自行应用 均衡 + 关闭节流），压力工具 level 8 占前台，
#   wait  : EnableWaitableWait=true（waitable 链 + 显式等待）
#   plain : EnableWaitableWait=false（阶段 A 起为普通链）
# 每组重启 Inkeys、进入绘制模式、画 3 个圆（lag.py 红色笔迹检测）。结束后配置恢复为 false（用户原值）。
T = os.path.dirname(os.path.abspath(__file__))
PY = sys.executable
BIN = os.path.join(REPO, "Build", "ARM64", "Debug")
CFG = os.path.join(BIN, "Inkeys", "Config", "main.json")
STRESS = os.path.join(REPO, "Build", "Tools", "StressLoad", "arm64", "StressLoad.exe")
POS = [(600, 650, 230), (1440, 1100, 230), (2300, 650, 230)]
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
results = {}
for cfg in sys.argv[1:] or ["wait", "plain"]:
    stop(); set_wait(cfg == "wait")
    subprocess.Popen([os.path.join(BIN, "Inkeys.exe")], cwd=BIN); time.sleep(9)
    run(os.path.join(T, "mouse.py"), "click", "1304", "1748"); time.sleep(1.5)
    stress = subprocess.Popen([STRESS, "--cpu", "0", "--gpu", "8"]); time.sleep(3)
    print(run(os.path.join(T, "fg.py"), "focus", "InkeysStressLoadWindow"), flush=True)
    lags = []
    for (cx, cy, r) in POS:
        out = run(os.path.join(T, "lag.py"), str(cx), str(cy), str(r), cfg, T)
        try: lags += [s["lagMs"] for s in json.loads(out.splitlines()[-1])["shots"]]
        except Exception as e: print("parse fail", out[-200:])
        time.sleep(0.6)
    stress.terminate(); stress.wait(5)
    results[cfg] = lags
    print(cfg, "pid", pid(), lags, flush=True)
    time.sleep(1)
stop(); set_wait(False)
print(json.dumps(results))
