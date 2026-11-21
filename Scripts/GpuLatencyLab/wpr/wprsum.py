import pickle, sys, collections
# 读取 wprparse.py 生成的 pickle：输出关注进程的调度优先级变化、Inkeys 书写段（按包活动聚类）及各段各进程的 GPU 包排队/执行统计。
d = pickle.load(open(sys.argv[1], "rb"))
names, ctxpid = d["names"], d["ctxpid"]
want = {}
for pid, n in names.items():
    ln = n.lower()
    for key in ("inkeys.exe", "stressload.exe", "dwm.exe", "latencydiag.exe", "obs64.exe"):
        if ln.startswith(key):
            want[pid] = key.split(".")[0]
print("processes:", {p: n for p, n in want.items()})
def pct(v, q):
    v = sorted(v)
    return v[min(len(v) - 1, int(q * len(v)))] if v else float("nan")
t0 = d["first_t"]
print("== ChangePriority (focus processes, deduplicated per context)")
last = {}
for t, ctx, pub, sch, qos, trig in d["prio"]:
    p = ctxpid.get(ctx)
    if p not in want:
        continue
    v = (pub, sch, qos)
    if last.get(ctx) == v:
        continue
    last[ctx] = v
    print(f"  {(t - t0) / 1e6:8.3f}s {want[p]:12s} ctx={ctx[-6:]} public={pub} sched={sch} qos={qos} trigger={names.get(trig, trig)}")
pk = collections.defaultdict(list)
for ctx, qt, st, et, pre, present, ptype in d["packets"]:
    p = ctxpid.get(ctx)
    if p in want:
        pk[want[p]].append((qt, st, et, pre, present, ctx))
ink = sorted(pk.get("inkeys", []))
# Inkeys 书写段：包间隔 > 1.2 s 视为新段，且段内包数 >= 40
bursts, cur = [], []
for x in ink:
    if cur and x[0] - cur[-1][0] > 1_200_000:
        bursts.append(cur); cur = []
    cur.append(x)
if cur: bursts.append(cur)
bursts = [b for b in bursts if len(b) >= 40]
pre = collections.Counter()
for t, ctx, res in d["preempt"]:
    pre[(ctxpid.get(ctx), res)] += 0
print("== Inkeys bursts:", len(bursts))
for i, b in enumerate(bursts):
    a, z = b[0][0], b[-1][0]
    print(f"-- burst {i}: {(a - t0) / 1e6:.3f}s .. {(z - t0) / 1e6:.3f}s ({(z - a) / 1e3:.0f} ms)")
    for name, ps in pk.items():
        sel = [x for x in ps if a <= x[0] <= z]
        if not sel:
            continue
        wait = [(x[1] - x[0]) / 1000 for x in sel if x[1]]
        exe = [(x[2] - x[1]) / 1000 for x in sel if x[1]]
        tot = [(x[2] - x[0]) / 1000 for x in sel]
        busy = sum(exe) / max(1, (z - a) / 1000) * 100
        ctxs = len({x[5] for x in sel})
        print(f"   {name:12s} n={len(sel):5d} ctx={ctxs} present={sum(x[4] for x in sel):4d} preemptedStops={sum(x[3] for x in sel):4d}"
              f" wait p50={pct(wait,.5):7.2f} p95={pct(wait,.95):7.2f} max={max(wait) if wait else 0:7.2f}"
              f" | exec p50={pct(exe,.5):6.2f} p95={pct(exe,.95):6.2f} max={max(exe) if exe else 0:6.2f}"
              f" | total p95={pct(tot,.95):7.2f} max={max(tot):7.2f} | busy~{busy:5.1f}%")
    pc = collections.Counter()
    for t, ctx, res in d["preempt"]:
        if a <= t <= z:
            pc[(want.get(ctxpid.get(ctx), "other"), res)] += 1
    if pc:
        print("   preemptAttempts:", dict(pc))
