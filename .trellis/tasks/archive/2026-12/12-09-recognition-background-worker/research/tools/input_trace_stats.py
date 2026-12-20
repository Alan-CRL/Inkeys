import re
import sys

# 按接触代次统计输入跟踪：报点数量、设备时间跨度、相邻报点的最大时间间隔与最大位移，
# 以及第一条记录写日志的时刻相对它的设备时间晚了多少（绘制线程消费得多晚）。
path = sys.argv[1]
since = sys.argv[2] if len(sys.argv) > 2 else '00:00:00'
r = re.compile(r'^\[\S+ (\d\d:\d\d:\d\d\.\d{3})\].*generation=(\d+) phase=(\d+) synthetic=(\d) seq=(\d+) x=([\d.-]+) y=([\d.-]+).*qpc=(\d+)')
g = {}
for line in open(path, encoding='utf-8', errors='replace'):
    if '[InputTrace] point' not in line:
        continue
    m = r.match(line)
    if not m:
        continue
    t, gen, ph, syn, seq, x, y, q = m.groups()
    g.setdefault(int(gen), []).append((t, int(ph), int(syn), int(seq), float(x), float(y), int(q)))

def ms(t):
    h, m, s = t.split(':')
    return (int(h) * 3600 + int(m) * 60 + float(s)) * 1000

# 用全部记录里“日志时刻 - 设备时刻”的最小值作为两种时钟的基准差
offsets = [ms(p[0]) - p[6] / 10000 for pts in g.values() for p in pts]
base = min(offsets)
print('gen first_log    n ph seq_first-last dev_span log_span max_gap_ms max_jump_px lag_first_ms lag_max_ms synthetic')
for gen in sorted(g):
    p = g[gen]
    if p[0][0] < since:
        continue
    qs = [x[6] for x in p]
    gaps = [(qs[i] - qs[i - 1]) / 10000 for i in range(1, len(p))]
    jumps = [((p[i][4] - p[i - 1][4]) ** 2 + (p[i][5] - p[i - 1][5]) ** 2) ** 0.5 for i in range(1, len(p))]
    lags = [ms(x[0]) - x[6] / 10000 - base for x in p]
    phases = ''.join(sorted(set(str(x[1]) for x in p)))
    print(f"{gen:>3} {p[0][0]} {len(p):>4} {phases:>3} {p[0][3]:>4}-{p[-1][3]:<5} {(qs[-1] - qs[0]) / 10000:>7.0f} "
          f"{ms(p[-1][0]) - ms(p[0][0]):>7.0f} {max(gaps) if gaps else 0:>9.0f} {max(jumps) if jumps else 0:>10.0f} "
          f"{lags[0]:>11.0f} {max(lags):>9.0f} {sum(x[2] for x in p):>4}")
