import re, sys, collections, statistics, json
# 解析 xperf dumper 导出的 DxgKrnl 事件：按进程/阶段统计 GPU 包排队、执行、抢占与上下文优先级。
# 用法：python -I analyze.py dxg.csv INKEYS_PID STRESS_PID DWM_PID
path, INK, STR, DWM = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4])
NAMES = {INK: "Inkeys", STR: "StressLoad", DWM: "dwm"}
kv = re.compile(r'"(\w+) : ([^"]*)"')
dev2pid, ctx2dev, ctx2pid, ctxprio = {}, {}, {}, {}
queued = {}            # (ctx, seq) -> (t, ptype, bPresent)
started = {}           # (ctx, seq) -> first start t
packets = []           # (pid, ctx, qt, st, et, preempted, present)
preempt = collections.Counter()
stress_ctx_t = None
def pidOf(ctx): return ctx2pid.get(ctx) or dev2pid.get(ctx2dev.get(ctx))
with open(path, "r", encoding="utf-8", errors="replace") as f:
    for line in f:
        if not line.startswith("Microsoft-Windows-DxgKrnl/"): continue
        head = line[:80]
        cols = line.split(",", 5)
        try: t = int(cols[1])
        except ValueError: continue
        d = dict(kv.findall(line))
        m = re.search(r"\(\s*(\d+)\)", cols[2]); evpid = int(m.group(1)) if m else 0
        if "/Device/win:" in head and "hDevice" in d and "hProcessId" in d:
            dev2pid[d["hDevice"]] = int(d["hProcessId"], 16)
        elif "/Context/win:" in head and "hContext" in d:
            ctx2dev[d["hContext"]] = d.get("hDevice")
            if "win:Start" in head and evpid not in (0, 4):
                ctx2pid[d["hContext"]] = evpid
                if evpid == STR and stress_ctx_t is None: stress_ctx_t = t
        elif "/ChangePriority/" in head:
            ctxprio[d["hContext"]] = (d.get("PublicPriority"), d.get("SchedulingPriority"), d.get("KnownProcessBoostEnabled"), d.get("HighPriorityRunsToCompletion"))
        elif "/QueuePacket/win:Start" in head and "PacketType" in d:
            queued[(d["hContext"], d["SubmitSequence"])] = (t, d["PacketType"], d.get("bPresent"))
        elif "/DmaPacket/win:Start" in head:
            k = (d["hContext"], d["ulQueueSubmitSequence"])
            started.setdefault(k, t)
        elif "/QueuePacket/win:Stop" in head and "SubmitSequence" in d:
            k = (d["hContext"], d["SubmitSequence"])
            q = queued.pop(k, None); s = started.pop(k, None)
            if q: packets.append((pidOf(k[0]), k[0], q[0], s, t, d.get("bPreempted") == "true", q[2] == "true"))
        elif "/AttemptPreemption/" in head:
            preempt[(pidOf(d["hContext"]), d.get("AttemptResult"))] += 1

print("stress context start (us):", stress_ctx_t)
print("context priorities by process:")
for ctx, pr in ctxprio.items():
    p = pidOf(ctx)
    if p in NAMES: print("  ", NAMES[p], ctx, "public/sched/knownBoost/runsToCompletion =", pr)
def pct(v, q):
    v = sorted(v); return v[min(len(v) - 1, int(q * len(v)))] if v else float("nan")
phases = {"idle-draw": (stress_ctx_t - 6_600_000, stress_ctx_t - 100_000), "stress-draw": (stress_ctx_t + 3_000_000, stress_ctx_t + 12_800_000)}
out = {}
for ph, (a, b) in phases.items():
    print("==", ph, "window us", a, b)
    for pid, name in NAMES.items():
        ps = [p for p in packets if p[0] == pid and a <= p[2] < b]
        if not ps: print("  ", name, "no packets"); continue
        wait = [(p[3] - p[2]) / 1000 for p in ps if p[3]]
        exe = [(p[4] - p[3]) / 1000 for p in ps if p[3]]
        tot = [(p[4] - p[2]) / 1000 for p in ps]
        busy = sum(exe) / ((b - a) / 1000) * 100
        print(f"   {name:10s} packets={len(ps):5d} present={sum(p[6] for p in ps):4d} preemptedStops={sum(p[5] for p in ps):3d}"
              f" wait(ms) p50={pct(wait,.5):7.2f} p95={pct(wait,.95):7.2f} max={max(wait) if wait else 0:7.2f}"
              f" | exec(ms) p50={pct(exe,.5):7.2f} p95={pct(exe,.95):7.2f} max={max(exe) if exe else 0:7.2f}"
              f" | total p95={pct(tot,.95):7.2f} max={max(tot):7.2f} | gpuBusy~{busy:5.1f}%")
print("preemption attempts (pid,result):", {(NAMES.get(k[0], k[0]), k[1]): v for k, v in preempt.items() if k[0] in NAMES})
