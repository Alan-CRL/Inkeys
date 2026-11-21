import re, sys, collections
# 解析 xperf dumper 导出的 DxgKrnl 事件（诊断包轨迹）：按进程名自动识别 PID，
# 以 StressLoad 首个 GPU 上下文创建时刻为 0 点，按 0.5 s 分桶统计 Inkeys / StressLoad / dwm 的 GPU 包排队与执行。
# 用法：python -I an2.py dxg.csv
path = sys.argv[1]
kv = re.compile(r'"(\w+) : ([^"]*)"')
pidname = {}
dev2pid, ctx2dev, ctx2pid, ctxprio = {}, {}, {}, {}
queued, started, packets = {}, {}, []
preempt = collections.Counter()
stress_t = None
def pidOf(ctx): return ctx2pid.get(ctx) or dev2pid.get(ctx2dev.get(ctx))
with open(path, "r", encoding="utf-8", errors="replace") as f:
    for line in f:
        if not line.startswith("Microsoft-Windows-DxgKrnl/"): continue
        head = line[:80]
        cols = line.split(",", 5)
        try: t = int(cols[1])
        except ValueError: continue
        m = re.search(r"([^\s,]+)\s*\(\s*(\d+)\)", cols[2])
        evpid = int(m.group(2)) if m else 0
        if m: pidname.setdefault(evpid, m.group(1))
        d = dict(kv.findall(line))
        if "/Device/win:" in head and "hDevice" in d and "hProcessId" in d:
            dev2pid[d["hDevice"]] = int(d["hProcessId"], 16)
        elif "/Context/win:" in head and "hContext" in d:
            ctx2dev[d["hContext"]] = d.get("hDevice")
            if "win:Start" in head and evpid not in (0, 4):
                ctx2pid[d["hContext"]] = evpid
                if pidname.get(evpid, "").lower().startswith("stressload") and stress_t is None: stress_t = t
        elif "/ChangePriority/" in head and "hContext" in d:
            ctxprio[d["hContext"]] = (t, d.get("PublicPriority"), d.get("SchedulingPriority"))
        elif "/QueuePacket/win:Start" in head and "PacketType" in d:
            queued[(d["hContext"], d["SubmitSequence"])] = (t, d.get("bPresent"))
        elif "/DmaPacket/win:Start" in head:
            started.setdefault((d["hContext"], d["ulQueueSubmitSequence"]), t)
        elif "/QueuePacket/win:Stop" in head and "SubmitSequence" in d:
            k = (d["hContext"], d["SubmitSequence"])
            q = queued.pop(k, None); s = started.pop(k, None)
            if q: packets.append((pidOf(k[0]), q[0], s, t, d.get("bPreempted") == "true", q[1] == "true"))
        elif "/AttemptPreemption/" in head and "hContext" in d:
            preempt[(pidOf(d["hContext"]), d.get("AttemptResult"))] += 1

def find(prefix):
    return [p for p, n in pidname.items() if n.lower().startswith(prefix)]
groups = {"Inkeys": set(find("inkeys")), "StressLoad": set(find("stressload")), "dwm": set(find("dwm"))}
print("pids:", {k: sorted(v) for k, v in groups.items()}, "stress ctx start us:", stress_t)
print("priority changes:")
for ctx, (t, pub, sch) in ctxprio.items():
    p = pidOf(ctx)
    for g, s in groups.items():
        if p in s: print(f"  {g:10s} ctx={ctx} t={(t - stress_t) / 1e6 if stress_t else t:+.2f}s public={pub} sched={sch}")
def pct(v, q):
    v = sorted(v); return v[min(len(v) - 1, int(q * len(v)))] if v else float("nan")
def stats(ps, a, b):
    wait = [(p[2] - p[1]) / 1000 for p in ps if p[2]]
    exe = [(p[3] - p[2]) / 1000 for p in ps if p[2]]
    busy = sum(exe) / ((b - a) / 1000) * 100
    return (f"n={len(ps):4d} wait p50={pct(wait,.5):6.1f} p95={pct(wait,.95):6.1f} max={max(wait) if wait else 0:6.1f}"
            f" exec p50={pct(exe,.5):6.1f} p95={pct(exe,.95):6.1f} max={max(exe) if exe else 0:6.1f} busy={busy:5.1f}%")
t0 = stress_t or min(p[1] for p in packets)
lo = min(p[1] for p in packets); hi = max(p[1] for p in packets)
print("trace span s:", (lo - t0) / 1e6, (hi - t0) / 1e6)
step = 500_000
a = t0 - 10_000_000
while a < hi and a < t0 + 14_000_000:
    b = a + step
    row = []
    for g in ("Inkeys", "StressLoad"):
        ps = [p for p in packets if p[0] in groups[g] and a <= p[1] < b]
        if ps: row.append(f"{g[:3]} {stats(ps, a, b)}")
    if row: print(f"[{(a - t0) / 1e6:+6.1f}s] " + " | ".join(row))
    a = b
print("preemption:", {(k[0], k[1]): v for k, v in preempt.items() if any(k[0] in s for s in groups.values())})
