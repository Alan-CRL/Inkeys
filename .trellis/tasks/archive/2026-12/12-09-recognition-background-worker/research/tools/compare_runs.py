import re
import sys
from collections import Counter

# 对照两份识别数据集（实测日志与回放输出）：逐次抬笔比较结果，列出变化的条目。
kv = re.compile(r'(\w+)=(\[[^\]]*\]|\([^)]*\)|\S+)')

def load(path):
    pens, order = {}, []
    for line in open(path, encoding='utf-8', errors='replace'):
        if '[ShapeRecognitionDataset]' not in line:
            continue
        d = dict(kv.findall(line.split('[ShapeRecognitionDataset]', 1)[1]))
        pid = d.get('pen_up_id')
        if pid is None:
            continue
        p = pens.setdefault(pid, {'models': []})
        rec = d.get('record')
        if rec == 'pen_up_begin':
            order.append(pid)
        if rec == 'pen_up_end':
            p['end'] = d
        elif rec == 'lookback':
            p['lookback'] = d
        elif rec == 'model':
            p['models'].append(d)
    return pens, order

def result(p):
    e = p.get('end', {})
    return (e.get('accepted', '-'), e.get('accepted_type', '-'), e.get('accepted_strokes', '-'), e.get('selection_reason', '-'))

def polygon_sides(p):
    # 接受的是正多边形时带上边数
    e = p.get('end', {})
    if e.get('accepted_type') != 'regular_polygon':
        return ''
    best = [m for m in p['models'] if m.get('model') == 'regular_polygon' and m.get('can_correct') == 'true']
    return best[-1].get('sides', '') if best else ''

a, order_a = load(sys.argv[1])
b, order_b = load(sys.argv[2])
verbose = len(sys.argv) > 3
print('pen_ups', len(order_a), len(order_b))
changed = 0
for ia, ib in zip(order_a, order_b):
    ra, rb = result(a[ia]), result(b[ib])
    sa, sb = polygon_sides(a[ia]), polygon_sides(b[ib])
    if ra[:3] != rb[:3] or sa != sb or (verbose and ra != rb):
        changed += 1
        print(f"#{ia:>3}: {ra[1]}{sa}/{ra[2]} ({ra[3]})  ->  {rb[1]}{sb}/{rb[2]} ({rb[3]})")
print('changed', changed)
for name, pens, order in (('before', a, order_a), ('after', b, order_b)):
    c = Counter(result(pens[i])[1] + polygon_sides(pens[i]) for i in order)
    print(name, dict(sorted(c.items())))
