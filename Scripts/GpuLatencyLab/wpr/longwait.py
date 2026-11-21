import pickle, sys, collections
# 列出整份轨迹中排队+执行总时长 > 阈值的包（按进程），用于找截屏/合成长卡顿
d = pickle.load(open(sys.argv[1], "rb")); th = float(sys.argv[2]) * 1000
names, ctxpid, t0 = d["names"], d["ctxpid"], d["first_t"]
cnt = collections.Counter(); worst = {}
for ctx, qt, st, et, pre, present, ptype in d["packets"]:
    tot = et - qt
    p = ctxpid.get(ctx); n = names.get(p, str(p))
    if tot > th:
        cnt[n] += 1
        if tot > worst.get(n, (0,))[0]: worst[n] = (tot, (qt - t0) / 1e6, ((st or qt) - qt) / 1000)
for n, c in cnt.most_common(): print(f"{n:24s} >{th/1000:.0f}ms packets={c:4d} worst={worst[n][0]/1000:7.1f}ms at {worst[n][1]:.3f}s wait={worst[n][2]:.1f}ms")
