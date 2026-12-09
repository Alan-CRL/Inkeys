import sys
def load(f):
    r={}
    for line in open(f,encoding='utf-8',errors='replace'):
        if line.startswith('TARGET_BENCH ') or line.startswith('TARGET_V2 '):
            kv=dict(p.split('=',1) for p in line.split()[1:] if '=' in p); r.setdefault(kv['name'],{}).update(kv)
    return r
a=load(sys.argv[1]); b=load(sys.argv[2]) if len(sys.argv)>2 else None
for n,k in a.items():
    s=f"{n[3:]:20s} acc={k['accepted']:>3}/{k['frames']:<3} ok={k['correct']:>3} wrong={k['wrong']:>3} end={k['end_state'][:5]} held={k['max_held']:>3} sup={float(k['support_iou_p50']):.2f} p50={float(k['process_p50_ms']):6.1f} p95={float(k['process_p95_ms']):6.1f}"
    if 'prior_frames' in k: s+=f" prior={k['prior_frames']:>3} fb={k['prior_fallbacks']:>3} prior_p50={float(k['prior_p50_ms']):5.1f} prior_p95={float(k['prior_p95_ms']):5.1f} other_p50={float(k['other_p50_ms']):6.1f}"
    if b and n in b:
        o=b[n]; s+=f" | old acc={o['accepted']:>3} ok={o['correct']:>3} wrong={o['wrong']:>3} p50={float(o['process_p50_ms']):6.1f}"
    print(s)
