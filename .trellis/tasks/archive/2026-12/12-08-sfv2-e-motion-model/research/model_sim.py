import math
class M:
    MaximumLead=0.070; CorrectionTime=0.060; VelocityBlend=0.6; StopSpeed=1.0; StepDistance=24.0
    def __init__(s): s.valid=False; s.time=0; s.offsetTime=0; s.stability=0; s.p=0; s.v=0; s.off=0; s.still=0
    def ev(s,now):
        if not s.valid: return s.p
        lead=min(max(0,now-s.time), s.MaximumLead*s.stability)
        return s.p+s.v*lead+s.off*math.exp(-max(0,now-s.offsetTime)/s.CorrectionTime)
    def measure(s,at,y,now):
        if not s.valid: s.__init__(); s.valid=True; s.time=at; s.p=y; return
        if at<=s.time: return
        shown=s.ev(now); dt=at-s.time; sample=(y-s.p)/dt; moved=abs(y-s.p); before=abs(s.v); after=abs(sample)
        s.still = s.still+1 if moved<.01 else 0
        step = before<s.StopSpeed and moved>=s.StepDistance
        if step or s.still>=2: s.v=0; s.stability=0
        else:
            change=abs(sample-s.v)
            s.stability = 0 if before<s.StopSpeed else min(1,max(0,1-2*change/max(before,after)))
            s.v = sample if before<s.StopSpeed else s.v+s.VelocityBlend*(sample-s.v)
        s.p=y; s.time=at; s.off=0; s.offsetTime=now
        if not step: s.off=shown-s.ev(now)
def sim(truth,dur,silent=1e9):
    m=M(); nm=0; held=0; worst=hold=beyond=0; last=0; end=truth(dur); now=0; tw=0
    while now<=dur+1e-9:
        while nm+.040<=now+1e-9 and nm<=silent:
            m.measure(nm,truth(nm),nm+.040); held=truth(nm); nm+=1/30
        if m.valid:
            last=m.ev(now)
            if now>=.25:
                d=abs(last-truth(now))
                if d>worst: worst=d; tw=now
                hold=max(hold,abs(held-truth(now)))
            beyond=max(beyond,last-end)
        now+=1/60
    return dict(worst=round(worst,2),at=round(tw,3),hold=round(hold,2),beyond=round(beyond,2),last=round(last,2),end=round(end,2))
print('steady',sim(lambda t:600*t,1.0))
print('glide ',sim(lambda t:270*(1-math.exp(-t/.3)),2.0))
print('halt  ',sim(lambda t:600*min(t,.5),1.0))
print('jump  ',sim(lambda t:0.0 if t<.5 else 120.0,1.0))
print('turn  ',sim(lambda t:600*t if t<.5 else 300-600*(t-.5),1.0))
m=M(); at=0
while at<=.5: m.measure(at,600*at,at+.040); at+=1/30
print('lost  ',m.ev(.8),m.ev(2.0),m.p,m.v,m.stability)
print('--- trace steady')
m=M(); nm=0; now=0
while now<=0.45:
    while nm+.040<=now+1e-9:
        m.measure(nm,600*nm,nm+.040); print(f"   measure at={nm:.4f} arrive={nm+.04:.4f} v={m.v:.1f} stab={m.stability:.3f} off={m.off:.2f}"); nm+=1/30
    if m.valid: print(f" now={now:.4f} value={m.ev(now):.2f} truth={600*now:.2f} err={m.ev(now)-600*now:.2f} age={now-m.time:.4f}")
    now+=1/60
