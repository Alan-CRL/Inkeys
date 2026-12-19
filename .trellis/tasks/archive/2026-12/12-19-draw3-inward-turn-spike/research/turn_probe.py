"""急弯中途短暂缺点的中心线近似计算，使用 Python 标准库。"""
import cmath
import math
import statistics
from ctypes import c_float

def simulate(radius, speed, phase_ms, missing, mode):
    frame = 1 / 120
    start = 24
    phase = phase_ms / 1000
    raw = lambda t: radius * cmath.exp(1j * speed * t / radius)
    p = anchor = raw(0)
    v = 0j
    last = tm = 0.
    intervals = []
    gate = pinned = False
    origin = None
    omitted = 0
    jump = 0.
    entries = []
    pts = [p]
    dot = lambda x,y: (x.conjugate() * y).real
    for i in range(1,49):
        empty = start <= i < start + missing
        if empty:
            age = frame*i - last
            hold = max(frame,min(.040,2.5*statistics.median(intervals[-16:])))
            if mode == 'raw' or age <= hold:
                continue
            if not gate:
                entries.append(round(age*1000,3))
                gate = True
                prev = abs(anchor-pts[-1])
                axis = (anchor-pts[-1])/prev
            q, t = anchor, frame*i
        else:
            t = frame*i-phase
            q = raw(t)
            intervals.append(t-last)
            last = t
        # 与生产相同，用 float 输入间隔确定细分数。仅模拟高于防抖速度上限的快速圆弧。
        n = math.ceil(c_float(t-tm).value*360)
        h = (t-tm)/n
        results = []
        for k in range(1,n+1):
            a = anchor+(q-anchor)*(k/n)
            v += h*((a-p)/(11/32400)-72*v)
            p += h*v
            results.append((p,v))
        tm,anchor = t,q
        if not gate or mode == 'stationary':
            pts.extend(x for x,_ in results)
        elif empty:
            if pinned:
                continue
            for x,_ in results:
                r = abs(x-q)
                if r<=.05 or dot(x-q,axis)>.05 or r+1e-6>=prev:
                    jump = abs(q-pts[-1])
                    pts.append(q)
                    pinned = True
                    break
                pts.append(x)
                prev = r
        else:
            if origin is None:
                origin = pts[-1]
            length = abs(q-origin)
            u = (q-origin)/length
            for x,w in results:
                along = dot(x-origin,u)
                safe = (0 < along <= length+.05 and abs(x-origin)<=length+.05
                        and dot(x-pts[-1],u)>1e-6 and dot(w,u)>=0)
                if safe:
                    pts.append(x)
                else:
                    omitted += 1
            if safe:
                gate = False
    angles = [abs(math.degrees(cmath.phase((c-b)/(b-a)))) for a,b,c in zip(pts,pts[1:],pts[2:])
              if abs(b-a)>.0001 and abs(c-b)>.0001]
    return entries, round(jump,2), omitted, round(max(angles[65:]),2), round(min(map(abs,pts[65:])),2)

if __name__ == '__main__':
    # raw 只用实报位置。stationary 加入同点推进。current 再启用终点和恢复过滤。
    print('radius speed phase missing mode entry_ms pin_px drops max_turn_deg min_radius_px')
    for radius,speed in [(60,1200),(40,2000),(30,2400)]:
        for phase,missing in [(4,1),(4,2),(5,2),(4,3)]:
            for mode in ['raw','stationary','current']:
                print(radius,speed,phase,missing,mode,*simulate(radius,speed,phase,missing,mode))
