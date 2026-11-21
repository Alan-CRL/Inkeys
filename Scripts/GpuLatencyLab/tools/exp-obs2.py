import subprocess, time, sys, os, datetime, json, re
import os
# 仓库根目录：脚本位于 Scripts/GpuLatencyLab/<子目录>/，可用环境变量 INKEYS_REPO 覆盖；临时工作目录放在系统 TEMP 下。
REPO = os.environ.get("INKEYS_REPO") or os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
LAB = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
WORK = os.path.join(os.environ.get("TEMP", "."), "inkeys-gpu-latency")
os.makedirs(os.path.join(WORK, "wpr"), exist_ok=True)
BUILD_GLOB = os.path.join(REPO, "Build", "*")
# OBS 对照：每档重启 Inkeys，开始录制→测书写延迟→统计 OBS 掉帧→停止录制并删除本段录像。
# 用法：python -I exp-obs.py SCENARIO(obs|obs-stress) TIER [TIER...]   TIER: default noeco realtime
T = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, T)
from obsws import OBS
PY = sys.executable
BIN = os.path.join(REPO, "Build", "ARM64", "Debug")
CFG = os.path.join(BIN, "Inkeys", "Config", "main.json")
STRESS = os.path.join(REPO, "Build", "Tools", "StressLoad", "arm64", "StressLoad.exe")
PW = open(os.path.join(WORK, "obs-pw.txt")).read().strip()
POS = [(600, 650, 230), (1440, 1100, 230), (2300, 650, 230)]
def now(): return datetime.datetime.now().strftime("%H:%M:%S.%f")[:-3]
def run(*a): return subprocess.run([PY, "-I"] + list(a), capture_output=True, text=True).stdout.strip()
def pid():
    cmd = ("Get-CimInstance Win32_Process -Filter \"name='Inkeys.exe'\" | Where-Object { $_.ExecutablePath -like "
           "'" + BUILD_GLOB + "' -and -not $_.CommandLine.Contains('--') } | "
           "Sort-Object CreationDate -Descending | Select-Object -First 1 -ExpandProperty ProcessId")
    return subprocess.run(["powershell", "-NoProfile", "-Command", cmd], capture_output=True, text=True).stdout.strip() or None
def set_wait(on):
    b = open(CFG, "rb").read()
    open(CFG, "wb").write(re.sub(rb'("EnableWaitableWait"\s*:\s*)(true|false)', rb'\1' + (b"true" if on else b"false"), b))
scenario, tiers = sys.argv[1], sys.argv[2:]
obs = OBS(4466, PW)
orig = open(CFG, "rb").read()
results = []
try:
    set_wait(True)
    for tier in tiers:
        p = pid()
        if p: subprocess.run(["taskkill", "/F", "/PID", p], capture_output=True); time.sleep(1.5)
        subprocess.Popen([os.path.join(BIN, "Inkeys.exe")], cwd=BIN); time.sleep(9)
        ink = pid()
        import ctypes
        from ctypes import wintypes
        u32 = ctypes.WinDLL("user32"); u32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
        def canvas_ok():
            h = u32.WindowFromPoint(wintypes.POINT(1440, 600)); r = u32.GetAncestor(h, 2); q = wintypes.DWORD()
            u32.GetWindowThreadProcessId(r, ctypes.byref(q)); return str(q.value) == ink
        for _ in range(4):
            if canvas_ok(): break
            run(os.path.join(T, "mouse.py"), "click", "1304", "1748"); time.sleep(2)
        print("canvas", canvas_ok(), flush=True)
        if tier == "noeco": run(os.path.join(T, "throttle.py"), ink, "off")
        if tier == "realtime": run(os.path.join(T, "gpuprio.py"), ink, "REALTIME")
        stress = None
        if scenario == "obs-stress":
            stress = subprocess.Popen([STRESS, "--cpu", "0", "--gpu", "8"]); time.sleep(3)
            run(os.path.join(T, "fg.py"), "focus", "InkeysStressLoadWindow")
        obs.request("StartRecord"); time.sleep(2)
        s0 = obs.request("GetStats")["responseData"]
        fg = run(os.path.join(T, "fg.py"), "who")
        lags = []
        for (cx, cy, r) in POS:
            d = json.loads(run(os.path.join(T, "lag.py"), str(cx), str(cy), str(r), tier, T).splitlines()[-1])
            lags += [s["lagMs"] for s in d["shots"]]; time.sleep(0.6)
        s1 = obs.request("GetStats")["responseData"]
        stop = obs.request("StopRecord").get("responseData", {})
        if stress: stress.terminate(); stress.wait(5)
        out = stop.get("outputPath")
        time.sleep(1.5)
        if out and os.path.exists(out) and os.path.splitext(out)[1].lower() in (".mkv", ".mp4", ".mov", ".flv"):
            os.remove(out)  # 只删除本段测试录像
        rt = s1["renderTotalFrames"] - s0["renderTotalFrames"]; rs = s1["renderSkippedFrames"] - s0["renderSkippedFrames"]
        ot = s1["outputTotalFrames"] - s0["outputTotalFrames"]; os_ = s1["outputSkippedFrames"] - s0["outputSkippedFrames"]
        lags.sort()
        row = {"scenario": scenario, "tier": tier, "pid": ink, "fg": fg,
               "lagP50": lags[len(lags) // 2], "lagMax": lags[-1],
               "obsRenderSkipped": f"{rs}/{rt}", "obsEncodeSkipped": f"{os_}/{ot}",
               "obsAvgRenderMs": round(s1["averageFrameRenderTime"], 2), "deleted": bool(out) and not os.path.exists(out)}
        print(now(), json.dumps(row, ensure_ascii=False), flush=True); results.append(row)
finally:
    p = pid()
    if p: subprocess.run(["taskkill", "/F", "/PID", p], capture_output=True)
    open(CFG, "wb").write(orig)
json.dump(results, open(os.path.join(WORK, f"obs-{scenario}.json"), "w"), indent=1, ensure_ascii=False)
