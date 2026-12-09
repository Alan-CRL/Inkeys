import sys, os, subprocess
exe=sys.argv[1]
def run(args, env=None):
    e=dict(os.environ); e.update(env or {}); return subprocess.run([exe]+args,env=e,capture_output=True,text=True,errors='replace').stdout
out=run([]); print('28:',[l for l in out.split('\n') if 'SUMMARY' in l][0].split(' ',1)[1],[l.split()[1] for l in out.split('\n') if 'pass=0' in l])
rows={}
for sc in (1,3):
    out=run(['v2'],{'INKEYS_TARGET_SCALE':str(sc)})
    for line in out.split('\n'):
        if line.startswith('TARGET_BENCH ') or line.startswith('TARGET_V2 '):
            kv=dict(p.split('=',1) for p in line.split()[1:] if '=' in p); rows.setdefault(kv['name'],{}).setdefault(sc,{}).update(kv)
for n,by in rows.items():
    s=f"{n[3:]:26s}"
    for sc in (1,3):
        k=by.get(sc)
        if not k: continue
        s+=f" | s{sc} {k['accepted']:>3}/{k['frames']:<3} ok={k['correct']:>3} w={k['wrong']:>3} {k['end_state'][:5]:5s} lost={k.get('lost_frames','-'):>3} mark={k['mark_correct']:>3}/{k['mark_frames']:<3} first={k.get('mark_first','-'):>2} iou={float(k['support_iou_p50']):.2f} pr={float(k.get('prior_p50_ms',0)):5.1f} p95={float(k['process_p95_ms']):6.1f}"
    print(s)
