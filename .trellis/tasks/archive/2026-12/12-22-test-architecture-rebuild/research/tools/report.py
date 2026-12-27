import json,sys,collections,re
r=json.load(open(sys.argv[1])); root=re.compile(sys.argv[2]) ; n=int(sys.argv[3]) if len(sys.argv)>3 else 40
ss=r['samples']; dt=r['elapsed']/max(1,len(ss)); L1=collections.Counter(); L2=collections.Counter(); wait=collections.Counter(); leaf=collections.Counter()
W=re.compile(r'^(Nt|Zw)(Wait|Delay|User(MsgWait|GetMessage|WaitMessage)|RemoveIo|AlpcSend)')
for t,s in ss:
    i=next((i for i in range(len(s)-1,-1,-1) if root.search(s[i])),None)
    a=s[i-1] if i else '?' ; b=s[i-2] if i and i>1 else '-'
    if i==0: a='(self)'
    L1[a]+=1; L2[(a,b)]+=1
    if s and W.search(s[0]): wait[a]+=1
print('rc',r['rc'],'timeout',r['timeout'],'elapsed %.1f'%r['elapsed'],'samples',len(ss),'dt %.3f'%dt,'waiting %.0f%%'%(100*sum(wait.values())/max(1,len(ss))))
for a,c in L1.most_common(n):
    print('%7.1fs wait%3.0f%% %s'%(c*dt,100*wait[a]/c,a[:90]))
    for (x,b),m in L2.most_common(400):
        if x==a and m*dt>=max(1.0,.08*c*dt): print('            %7.1fs %s'%(m*dt,b[:100]))
