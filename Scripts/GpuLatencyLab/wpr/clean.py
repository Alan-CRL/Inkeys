import csv, sys, statistics
# 对 LatencyDiag results.csv 做“截屏卡顿”剔除：
# 每环 9 次截屏按 D*(0.25+0.075*i) 计划；BitBlt 中点比计划晚很多 = 截屏本身被卡住，此时延迟值无效。
# 另外笔尖已到终点（注入已结束）后的截屏，延迟会随时间线性增长，也无效。
def pct(v, q):
    v = sorted(v)
    return v[min(len(v) - 1, int(q * len(v)))] if v else float("nan")
for path in sys.argv[1:]:
    rows = list(csv.DictReader(open(path, encoding="utf-8-sig")))
    shot0 = [float(r["elapsedMs"]) for r in rows if r["shot"] and int(r["shot"]) % 9 == 0]
    D = statistics.median(shot0) / 0.25
    print("=====", path.split("/")[-3][12:], f"D~{D:.0f}ms")
    cells = {}
    for r in rows:
        cells.setdefault((r["load"], r["tier"], r["throttle"]), []).append(r)
    for (load, tier, thr), rs in cells.items():
        raw, clean, stalls, ended = [], [], [], 0
        for r in rs:
            if r["noInk"] == "1" or r["captureFailed"] == "1":
                continue
            i = int(r["shot"]) % 9
            el, lat, deg = float(r["elapsedMs"]), float(r["latencyMs"]), float(r["tipDeg"])
            raw.append(lat)
            stall = el - D * (0.25 + 0.075 * i)
            stalls.append(stall)
            if stall > 60:
                continue
            if deg >= 323.0:
                ended += 1
                continue
            clean.append(lat)
        noink = sum(r["noInk"] == "1" for r in rs)
        print(f"{load:6s} {tier:11s} thr={thr} raw p50={pct(raw,.5):7.1f} max={max(raw) if raw else float('nan'):7.1f} | "
              f"stalled={sum(s > 60 for s in stalls):2d} maxStall={max(stalls) if stalls else 0:6.0f} ended={ended:2d} noInk={noink:2d} | "
              f"clean n={len(clean):2d} p50={pct(clean,.5):6.1f} p90={pct(clean,.9):6.1f} max={max(clean) if clean else float('nan'):6.1f}")
