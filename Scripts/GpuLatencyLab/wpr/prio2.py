import re, sys
# 列出指定进程名的 GPU 上下文 ChangePriority 时间线（相对 StressLoad 首个上下文创建时刻）。
path = sys.argv[1]
kv = re.compile(r'"(\w+) : ([^"]*)"')
pidname, dev2pid, ctx2dev, ctx2pid, events = {}, {}, {}, {}, []
stress_t = None
with open(path, "r", encoding="utf-8", errors="replace") as f:
    for line in f:
        if not line.startswith("Microsoft-Windows-DxgKrnl/"): continue
        head = line[:80]; cols = line.split(",", 5)
        try: t = int(cols[1])
        except ValueError: continue
        m = re.search(r"([^\s,]+)\s*\(\s*(\d+)\)", cols[2]); evpid = int(m.group(2)) if m else 0
        if m: pidname.setdefault(evpid, m.group(1))
        if "/ChangePriority/" not in head and "/Context/" not in head and "/Device/" not in head: continue
        d = dict(kv.findall(line))
        if "/Device/win:" in head and "hDevice" in d and "hProcessId" in d: dev2pid[d["hDevice"]] = int(d["hProcessId"], 16)
        elif "/Context/win:" in head and "hContext" in d:
            ctx2dev[d["hContext"]] = d.get("hDevice")
            if "win:Start" in head and evpid not in (0, 4):
                ctx2pid[d["hContext"]] = evpid
                if pidname.get(evpid, "").lower().startswith("stressload") and stress_t is None: stress_t = t
        elif "/ChangePriority/" in head: events.append((t, m.group(1) if m else "?", d))
for t, who, d in events:
    c = d.get("hContext"); p = ctx2pid.get(c) or dev2pid.get(ctx2dev.get(c))
    n = pidname.get(p, str(p))
    if n.lower().split(".")[0] in ("inkeys", "stressload"):
        print(f"{(t - (stress_t or 0)) / 1e6:+8.3f}s by={who:16s} {n:14s} ctx={c} public={d.get('PublicPriority')} sched={d.get('SchedulingPriority')}")
