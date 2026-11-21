import pickle, sys
d = pickle.load(open(sys.argv[1], "rb")); th = float(sys.argv[2]) * 1000; who = sys.argv[3].lower()
names, ctxpid, t0 = d["names"], d["ctxpid"], d["first_t"]
pids = {p for p, n in names.items() if n.lower().startswith(who)}
last = {}
for t, ctx, pub, sch, qos, trig in d["prio"]:
    if ctxpid.get(ctx) in pids and last.get(ctx) != (pub, sch):
        last[ctx] = (pub, sch); print(f"prio {(t-t0)/1e6:8.3f}s ctx={ctx[-6:]} public={pub} sched={sch} trigger={names.get(trig, trig)}")
rows = sorted((qt, st, et, ctx) for ctx, qt, st, et, pre, present, ptype in d["packets"] if ctxpid.get(ctx) in pids)
print("packets", len(rows))
for qt, st, et, ctx in rows:
    if et - qt > th: print(f"  {(qt-t0)/1e6:8.3f}s ctx={ctx[-6:]} wait={((st or qt)-qt)/1000:7.1f} exec={(et-(st or qt))/1000:6.1f}")
