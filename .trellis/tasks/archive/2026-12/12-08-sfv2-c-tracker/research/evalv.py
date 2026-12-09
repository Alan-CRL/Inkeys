import sys, os, subprocess
# 用法：python evalv.py <exe> [scales=1,3]   打印紧凑成绩：28 例结果、每个 v2 场景在各尺寸下的 接受/帧数、错误提交、是否暂停、先验帧中位耗时
exe = sys.argv[1]; scales = [int(x) for x in (sys.argv[2] if len(sys.argv) > 2 else '1,3').split(',')]
def run(args, env=None):
    e = dict(os.environ); e.update(env or {})
    return subprocess.run([exe] + args, env=e, capture_output=True, text=True, errors='replace').stdout
out = run([])
fails = [l.split()[1] for l in out.split('\n') if ('pass=0' in l)]
print('28:', [l for l in out.split('\n') if 'SUMMARY' in l][0].split(' ', 1)[1], fails)
rows = {}
for sc in scales:
    out = run(['v2'], {'INKEYS_TARGET_SCALE': str(sc)})
    for line in out.split('\n'):
        if line.startswith('TARGET_BENCH ') or line.startswith('TARGET_V2 '):
            kv = dict(p.split('=', 1) for p in line.split()[1:] if '=' in p); rows.setdefault(kv['name'], {}).setdefault(sc, {}).update(kv)
for n, by in rows.items():
    s = f"{n[3:]:26s}"
    for sc in scales:
        k = by.get(sc)
        if not k: continue
        s += f" | s{sc} {k['accepted']:>3}/{k['frames']:<3} w={k['wrong']:>3} {'P' if k['end_state']=='paused' else ' '} iou={float(k['support_iou_p50']):.2f} pr={float(k.get('prior_p50_ms',0)):5.1f} fb={k.get('prior_fallbacks','-'):>3}"
    print(s)
