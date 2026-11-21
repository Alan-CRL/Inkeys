import subprocess, time, os, datetime
import os
# 仓库根目录：脚本位于 Scripts/GpuLatencyLab/<子目录>/，可用环境变量 INKEYS_REPO 覆盖；临时工作目录放在系统 TEMP 下。
REPO = os.environ.get("INKEYS_REPO") or os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
LAB = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
WORK = os.path.join(os.environ.get("TEMP", "."), "inkeys-gpu-latency")
os.makedirs(os.path.join(WORK, "wpr"), exist_ok=True)
BUILD_GLOB = os.path.join(REPO, "Build", "*")
# WPR：依次运行各窗口状态的 qos_probe，记录 PID 以便解析 ChangePriority。
W = os.path.join(WORK, "wpr")
PROBE = os.path.join(LAB, "probe", "qos_probe.exe")
def now(): return datetime.datetime.now().strftime("%H:%M:%S.%f")[:-3]
for f in ("started.flag", "stop.flag", "done.flag", "trace.etl"):
    p = os.path.join(W, f)
    if os.path.exists(p): os.remove(p)
subprocess.run(["powershell", "-NoProfile", "-Command",
                f"Start-Process -FilePath '{os.path.join(LAB, 'wpr', 'record.cmd')}' -Verb RunAs -WindowStyle Hidden"])
for _ in range(360):
    if os.path.exists(os.path.join(W, "started.flag")): break
    time.sleep(0.5)
else:
    raise SystemExit("recorder not started")
time.sleep(1.5)
for v in ["none", "normal", "overlay", "overlayna"]:
    out = subprocess.run([PROBE, v, "20"], capture_output=True, text=True).stdout.strip()
    print(now(), out, flush=True)
    time.sleep(0.5)
open(os.path.join(W, "stop.flag"), "w").write("1")
for _ in range(240):
    if os.path.exists(os.path.join(W, "done.flag")): break
    time.sleep(0.5)
print(now(), "recorder done")
