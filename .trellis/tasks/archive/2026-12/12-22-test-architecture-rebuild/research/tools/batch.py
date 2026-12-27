# 并行跑全部产品自检（排除基准、手动、子进程入口）；每项一个隐藏桌面。
import subprocess,sys,os,queue,threading,time,json,re
W=os.path.dirname(os.path.abspath(__file__)); R=sys.argv[1]; par=int(sys.argv[2]); out=sys.argv[3]; only=sys.argv[4:]
src=open(R+'/Inkeys/IdtMain.cpp',encoding='utf-8-sig').read()
al=sorted(set(re.findall(r'L"(--[a-z0-9-]+)"',src)))
skip=re.compile(r'benchmark|child|manual|smoke|dump|^--rounds|^--output-root|rts-trace|staged-update|hardware')
al=only or [a for a in al if not skip.search(a)]
os.makedirs(out,exist_ok=True)
slow=['--ui3-shape-editor-test','--draw3-hidden-test','--ui3-geometry-attribute-test','--ui3-host-offscreen-test','--ui3-idle-capacity-test','--ui3-bottom-dock-transition-test','--draw3-layers-test','--draw3-whiteboard-window-test']
al=[a for a in slow if a in al]+[a for a in al if a not in slow]
q=queue.Queue(); [q.put(a) for a in al]; t0=time.time()
def w():
    while True:
        try:a=q.get_nowait()
        except queue.Empty:return
        r=subprocess.run([sys.executable,W+'/probe.py','hidden','0.05','900',os.path.join(out,a.strip('-')),'^wWinMain$',R+'/Build/ARM64/'+os.environ.get('CFG','Debug')+'/Inkeys.exe',a],capture_output=True,text=True,encoding='utf-8',errors='replace')
        print('[%5.0f] %s'%(time.time()-t0,(r.stdout or r.stderr[-300:]).strip()),flush=True)
ts=[threading.Thread(target=w) for _ in range(par)]; [t.start() for t in ts]; [t.join() for t in ts]
print('ALL %d tests wall %.0fs'%(len(al),time.time()-t0))
