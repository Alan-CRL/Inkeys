import re, sys, collections, pickle
# 单遍解析 xperf dumper 导出的 DxgKrnl CSV，存成精简 pickle：进程名、上下文归属、ChangePriority、包（排队/开始/结束）、抢占尝试。
# 用法：python -I wprparse.py dxg.csv out.pkl
path, out = sys.argv[1], sys.argv[2]
kv = re.compile(r'"(\w+) : ([^"]*)"')
procre = re.compile(r'^\s*(.*?)\s*\(\s*(\d+)\)')
names = {}
dev2pid, ctx2dev, ctx2pid = {}, {}, {}
prio = []          # (t, ctx, public, sched, qos, trigger)
queued, started = {}, {}
packets = []       # (ctx, qt, st, et, preempted, present, ptype)
preempt = []       # (t, ctx, result)
first_t = None
with open(path, "r", encoding="utf-8", errors="replace") as f:
    for line in f:
        if not line.startswith("Microsoft-Windows-DxgKrnl/"):
            continue
        cols = line.split(",", 5)
        try:
            t = int(cols[1])
        except (ValueError, IndexError):
            continue
        if first_t is None:
            first_t = t
        m = procre.match(cols[2])
        evpid = 0
        if m:
            evpid = int(m.group(2))
            names.setdefault(evpid, m.group(1))
        head = line[:90]
        if "/QueuePacket/win:Start" in head:
            d = dict(kv.findall(line))
            if "SubmitSequence" in d:
                queued[(d["hContext"], d["SubmitSequence"])] = (t, d.get("bPresent") == "true", d.get("PacketType"))
        elif "/DmaPacket/win:Start" in head:
            d = dict(kv.findall(line))
            if "ulQueueSubmitSequence" in d:
                started.setdefault((d["hContext"], d["ulQueueSubmitSequence"]), t)
        elif "/QueuePacket/win:Stop" in head:
            d = dict(kv.findall(line))
            if "SubmitSequence" in d:
                k = (d["hContext"], d["SubmitSequence"])
                q = queued.pop(k, None)
                s = started.pop(k, None)
                if q:
                    packets.append((k[0], q[0], s, t, d.get("bPreempted") == "true", q[1], q[2]))
        elif "/ChangePriority/" in head:
            d = dict(kv.findall(line))
            if "hContext" in d:
                prio.append((t, d["hContext"], d.get("PublicPriority"), d.get("SchedulingPriority"), d.get("Qos"), evpid))
        elif "/AttemptPreemption/" in head:
            d = dict(kv.findall(line))
            if "hContext" in d:
                preempt.append((t, d["hContext"], d.get("AttemptResult")))
        elif "/Device/win:" in head:
            d = dict(kv.findall(line))
            if "hDevice" in d and "hProcessId" in d:
                dev2pid[d["hDevice"]] = int(d["hProcessId"], 16)
        elif "/Context/win:" in head:
            d = dict(kv.findall(line))
            if "hContext" in d:
                ctx2dev[d["hContext"]] = d.get("hDevice")
                if "win:Start" in head and evpid not in (0, 4):
                    ctx2pid[d["hContext"]] = evpid
ctxpid = {}
for c in set(ctx2dev) | set(ctx2pid):
    ctxpid[c] = ctx2pid.get(c) or dev2pid.get(ctx2dev.get(c))
pickle.dump(dict(names=names, ctxpid=ctxpid, prio=prio, packets=packets, preempt=preempt, first_t=first_t), open(out, "wb"))
print("packets", len(packets), "prio", len(prio), "preempt", len(preempt), "first_t", first_t)
