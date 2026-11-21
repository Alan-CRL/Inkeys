import re, sys
# 汇总 Inkeys 日志中的 [Draw3Diag][latency] 统计行（每行约 1 秒），按时间输出紧凑表
kv = re.compile(r'(\w+)=([-\d.]+)')
for path in sys.argv[1:]:
    print("=====", path.split("\\")[-1].split("/")[-1])
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            if "[Draw3Diag][latency]" not in line or "acquired=" not in line:
                continue
            t = line[12:24]
            d = dict(kv.findall(line))
            g = lambda k: d.get(k, "?")
            flag = "" if (g("timeouts") == "0" and g("debt") == "0" and g("repaid") == "0") else " *"
            print(f"{t} acq={g('acquired'):>4} to={g('timeouts'):>3} busyTo={g('gpuBusyTimeouts'):>3} repaid={g('repaid'):>3} repTo={g('repayTimeouts'):>3} debt={g('debt'):>3} ovf={g('debtOverflowTotal'):>3} waitAvg={float(g('waitAvgMs')):7.2f} waitMax={float(g('waitMaxMs')):7.2f} sig={float(g('signalIntervalMs')):7.2f}{flag}")
