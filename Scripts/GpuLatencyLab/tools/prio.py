import re, sys
# 列出指定进程各 GPU 上下文的 ChangePriority 序列（含 rundown），用于建立“调度类/设备优先级 → 实际调度优先级”对照。
path = sys.argv[1]; pids = {int(p) for p in sys.argv[2:]}
kv = re.compile(r'"(\w+) : ([^"]*)"')
dev2pid, ctx2dev, ctx2pid = {}, {}, {}
events = []
with open(path, "r", encoding="utf-8", errors="replace") as f:
    for line in f:
        if not line.startswith("Microsoft-Windows-DxgKrnl/"): continue
        head = line[:80]
        if not ("/Device/win:" in head or "/Context/win:" in head or "/ChangePriority/" in head): continue
        cols = line.split(",", 5)
        try: t = int(cols[1])
        except ValueError: continue
        d = dict(kv.findall(line))
        m = re.search(r"\(\s*(\d+)\)", cols[2]); evpid = int(m.group(1)) if m else 0
        if "/Device/win:" in head and "hDevice" in d and "hProcessId" in d:
            dev2pid[d["hDevice"]] = int(d["hProcessId"], 16)
        elif "/Context/win:" in head and "hContext" in d:
            ctx2dev[d["hContext"]] = d.get("hDevice")
            if "win:Start" in head and evpid not in (0, 4): ctx2pid[d["hContext"]] = evpid
        elif "/ChangePriority/" in head and "hContext" in d:
            events.append((t, evpid, d, ctx2pid.get(d["hContext"]) or dev2pid.get(ctx2dev.get(d["hContext"]))))
def pidOf(ctx): return ctx2pid.get(ctx) or dev2pid.get(ctx2dev.get(ctx))
last = {}
for t, evpid, d, p in events:
    if p not in pids: continue
    key = d["hContext"]
    val = (d.get("PublicPriority"), d.get("SchedulingPriority"))
    if last.get(key) == val: continue
    last[key] = val
    print(f"{t/1e6:9.3f}s pid={p} trigger={evpid:6d} ctx={key[-6:]} public={val[0]:>3} sched={val[1]:>3} "
          f"knownBoost={d.get('KnownProcessBoostEnabled')} runsToCompletion={d.get('HighPriorityRunsToCompletion')} qos={d.get('Qos')}")
