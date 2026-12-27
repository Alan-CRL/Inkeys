# C2.4 第三轮：对比续写方式。K0=当前实现（最后两点估速）；K1=稳健估速（回看至少 12 ms）；
# P=直接用抬笔点 Move 之后的 Predict() 结果，在抬笔点处截断；PK=有预测用 P，预测到不了终点线时再用 K1 补。
import real, re, io, math, sys, json, statistics as st
LOG = sys.argv[1]
F = 1 / 120
strokes = {}
for l in io.open(LOG, encoding='utf-8', errors='replace'):
    m = re.search(r'point device=(\w+) .*?generation=(\d+) phase=(\d) .*? x=(\S+) y=(\S+) .*?qpc=(\d+)', l)
    if m: strokes.setdefault((m.group(1), int(m.group(2))), []).append((int(m.group(3)), float(m.group(4)), float(m.group(5)), int(m.group(6)) / 1e7))

def feed(pts):
    m = real.Model(); t0 = pts[0][3]; out = []; last = None; lt = -1
    for ph, x, y, t in pts:
        if ph == 2: break
        tt = max(t - t0, lt + 1e-6)
        out += m.update(0 if ph == 0 else 1, x, y, tt); lt = tt
    return m, out, t0, lt

def motion(samples, robust):
    # samples: (x,y,t) 末尾为抬笔点；同位置连续点取最早时间
    D = []
    for x, y, t in reversed(samples):
        if D and math.hypot(x - D[-1][0], y - D[-1][1]) <= 0.5:
            D[-1] = (D[-1][0], D[-1][1], t); continue
        D.append((x, y, t))
        if len(D) >= 6: break
    if len(D) < 2: return None
    c, b = D[0], D[1]
    th = math.atan2(c[1] - b[1], c[0] - b[0])
    if robust:
        path = 0; k = 1
        while True:
            path += math.hypot(D[k - 1][0] - D[k][0], D[k - 1][1] - D[k][1])
            if c[2] - D[k][2] >= 0.012 or k + 1 >= len(D): break
            k += 1
        span = c[2] - D[k][2]
        sp = path / span if span > 1e-4 else 0
    else:
        sp = math.hypot(c[0] - b[0], c[1] - b[1]) / max(c[2] - b[2], 1e-6)
    w = 0
    if len(D) >= 3:
        a = D[2]
        v1 = (b[0] - a[0], b[1] - a[1]); v2 = (c[0] - b[0], c[1] - b[1])
        dth = math.atan2(v1[0] * v2[1] - v1[1] * v2[0], v1[0] * v2[0] + v1[1] * v2[1])
        dt = (c[2] - a[2]) / 2
        if robust: dt = max(dt, 0.006)
        w = dth / dt if dt > 1e-5 else 0
        lim = sp / 16.0
        w = max(-lim, min(lim, w))
    return sp, th, w

def cut(P, prev, U, tan):
    out = []; s0 = (prev[0] - U[0]) * tan[0] + (prev[1] - U[1]) * tan[1]
    if s0 >= 0: return out, True
    for q in P:
        s = (q[0] - U[0]) * tan[0] + (q[1] - U[1]) * tan[1]
        if s >= 0:
            u = -s0 / (s - s0) if s > s0 else 0
            out.append((prev[0] + (q[0] - prev[0]) * u, prev[1] + (q[1] - prev[1]) * u)); return out, True
        out.append((q[0], q[1])); prev = q; s0 = s
    return out, False

def variants(pts):
    up = [p for p in pts if p[0] == 2][0]; U = (up[1], up[2]); mv = [p for p in pts if p[0] != 2]
    res = {'U': U, 'raw': [(p[1], p[2]) for p in mv] + [U]}
    samples = [(p[1], p[2], p[3]) for p in mv] + [(U[0], U[1], max(up[3], mv[-1][3]))]
    for name in ('K0', 'K1', 'P', 'H', 'H2'):
        m, out, t0, lt = feed(pts); tU = max(up[3] - t0, lt + 1e-6)
        try: mo = m.update(1, U[0], U[1], tU)
        except RuntimeError: mo = []
        pre = [(q[0], q[1]) for q in out + mo]
        res['pre'] = pre
        est = motion(samples, name != 'K0')
        if not est or not pre: res[name] = []; continue
        sp, th, w = est; tan = (math.cos(th), math.sin(th))
        P = []
        if name in ('P', 'PK'):
            pr = m.predict()
            P, reached = cut([(q[0], q[1]) for q in pr], pre[-1], U, tan)
            if name == 'P' or reached: res[name] = P; continue
        if name in ('H', 'H2'):
            # 三次 Hermite：起点=模型笔尖及其速度方向，终点=抬笔点及抬笔运动方向
            q = (out + mo)[-1]; p0 = (q[0], q[1]); v = math.hypot(q[2], q[3])
            d0 = (q[2] / v, q[3] / v) if v > 1e-3 else tan
            L = math.dist(p0, U)
            if (p0[0] - U[0]) * tan[0] + (p0[1] - U[1]) * tan[1] >= 0 or L < 0.05: res[name] = []; continue
            k = 1.0 if name == 'H' else 0.6
            m0 = (d0[0] * L * k, d0[1] * L * k); m1 = (tan[0] * L * k, tan[1] * L * k)
            n = max(4, int(L / 2)); C = []
            for i in range(1, n + 1):
                t = i / n; h00 = 2*t**3 - 3*t**2 + 1; h10 = t**3 - 2*t**2 + t; h01 = -2*t**3 + 3*t**2; h11 = t**3 - t**2
                C.append((h00*p0[0] + h10*m0[0] + h01*U[0] + h11*m1[0], h00*p0[1] + h10*m0[1] + h01*U[1] + h11*m1[1]))
            res[name] = C; continue
        if name in ('PD', 'PD2'):
            pr = m.predict()
            if pr:
                ex, ey = pr[-1][0] - U[0], pr[-1][1] - U[1]; el = math.hypot(ex, ey)
                if el > 1.0:
                    th = math.atan2(ey, ex); tan = (math.cos(th), math.sin(th)); w = 0
                    if name == 'PD2': sp = el / (pr[-1][4] - tU) if pr[-1][4] - tU > 1e-4 else sp
        P = []; x, y, ang = U[0], U[1], th; prev = pre[-1]; done = False
        m.save()
        for k in range(1, 13):
            ang += w * F; x += math.cos(ang) * sp * F; y += math.sin(ang) * sp * F
            r = m.update(1, x, y, tU + k * F)
            seg, done = cut([(q[0], q[1]) for q in r], prev, U, tan)
            P += seg
            if seg: prev = seg[-1]
            if done: break
        m.restore()
        res[name] = P
    res['speed0'] = motion(samples, False)[0] if motion(samples, False) else 0
    res['speed1'] = motion(samples, True)[0] if motion(samples, True) else 0
    return res

def maxturn(L):
    w = 0
    for i in range(2, len(L)):
        a = (L[i - 1][0] - L[i - 2][0], L[i - 1][1] - L[i - 2][1]); b = (L[i][0] - L[i - 1][0], L[i][1] - L[i - 1][1])
        if math.hypot(*a) > 0.3 and math.hypot(*b) > 0.3:
            w = max(w, abs(math.atan2(a[0] * b[1] - a[1] * b[0], a[0] * b[0] + a[1] * b[1])))
    return w

if __name__ == '__main__':
    dev = sys.argv[2] if len(sys.argv) > 2 else 'Pen'
    rows = []; allres = {}
    for (d, g), pts in sorted(strokes.items(), key=lambda x: x[0][1]):
        if d != dev or not any(p[0] == 2 for p in pts) or len(pts) < 6: continue
        r = variants(pts); allres[g] = r; U = r['U']; pre = r['pre']
        row = [g, r.get('speed0', 0), r.get('speed1', 0)]
        for n in ('K0', 'K1', 'P', 'H', 'H2'):
            L = r.get(n) or []
            end = L[-1] if L else pre[-1]
            row += [math.dist(end, U), maxturn(pre[-3:] + L)]
        rows.append(row)
    print('gen speed0 speed1 | K0 gap turn | K1 gap turn | P gap turn | PK gap turn')
    for x in rows:
        pass
    for j, n in enumerate(('K0', 'K1', 'P', 'H', 'H2')):
        g = [x[3 + 2 * j] for x in rows]; t = [x[4 + 2 * j] for x in rows]
        print('%s: n=%d gap median %.2f p90 %.2f max %.1f | turn median %.3f max %.2f, >0.5rad: %d' % (n, len(g), st.median(g), sorted(g)[int(len(g) * .9)], max(g), st.median(t), max(t), sum(v > 0.5 for v in t)))
    json.dump({str(k): v for k, v in allres.items()}, open('c24_r3_%s.json' % dev, 'w'))
