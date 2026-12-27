"""TouchContactProbe 日志分析：轮换配对 + 候选换算 + 档位核对。

用法：python -I analyze_probe_log.py <log> [--min-raw N]

支持 v3.x（schema 3）与旧 v2（schema 2）日志。输出：
  1. 设备与活动 touch context 摘要（S、C、spanToAxis、位置与宽高量程）。
  2. 档位核对：RTS 原值 × Cx / × Cy 是否落在 Pointer 记录的 HID 原值档位上。
  3. 逐轮配对（同一 round 内的 pointer 段与 rts 段，各取稳定帧中位数）：
     Pointer 绿框、按 HID 推算的 E/A'，以及 RTS 的 A、B、E、A'，并给出面积比。

候选公式（raw 为 RTS 包内宽高，S/C 来自 GetPacketDescriptionData，均逐轴）：
  A  = raw_w × spanW × |Sx|，          raw_h × spanH × |Sy|
  B  = raw_w × |Sx/Cx|，                raw_h × |Sy/Cy|
  E  = raw_w × |Sx| × Xmax/Wmax，       raw_h × |Sy × Cx/Cy| × Ymax/Hmax
  A' = raw_w × spanW × |Sx|，          raw_h × spanH × |Sy × Cx/Cy|
已证实：HID 原值 = RTS 原值 × Cx（两轴都乘 Cx）。E 与 A' 仅在宽高量程/分辨率与位置轴不同的设备上不同。
注意：竖屏（pointer_device rotation=2/4）时 RTS 宽高保持设备原生方向，逐轴比值会错配，只看面积比。
"""
import collections
import statistics as st
import sys


def parse(line):
    return dict(t.split('=', 1) for t in line.split() if '=' in t)


def counts_per_cm(p):
    # HID 单位：17 = 厘米（SI Linear），19 = 英寸（English Linear）；指数是 4 位有符号数
    if p['unit'] not in ('17', '19') or float(p['physicalMax']) == 0:
        return 0.0
    e = int(p['exponent'])
    e = e - 16 if e >= 8 else e
    cm = float(p['physicalMax']) * 10 ** e * (2.54 if p['unit'] == '19' else 1)
    return float(p['logicalMax']) / cm


def main():
    path = sys.argv[1]
    min_raw = int(sys.argv[sys.argv.index('--min-raw') + 1]) if '--min-raw' in sys.argv else 1
    epoch = None
    modes = {}                       # epoch -> (mode, round)
    ctx = {}                         # (epoch, tcid) -> context kv
    props = collections.defaultdict(dict)   # (epoch, tcid) -> {prop: max}
    hid_props = collections.defaultdict(dict)  # device -> {(page, usage): kv}
    mapping = {}                     # device -> (w_px, h_px)
    rotations = set()
    data = collections.defaultdict(lambda: collections.defaultdict(list))
    rts_levels = collections.defaultdict(collections.Counter)   # (tcid,'w'/'h') -> raw counts
    hid_levels = {'w': collections.Counter(), 'h': collections.Counter()}
    rts_ctx_used = collections.Counter()
    header = ''

    for line in open(path, encoding='utf-8', errors='replace'):
        kv = parse(line)
        ev = kv.get('event')
        if ev == 'session_begin':
            header = line.split('event=', 1)[1].strip()
        elif ev == 'mode_begin':
            epoch = int(kv['epoch'])
            modes[epoch] = (kv['mode'], int(kv.get('round', 0) or 0))
        elif ev == 'mode_end':
            epoch = None
        elif ev in ('rts_context', 'rts_transform') and kv.get('kind') == 'touch':
            ctx[(epoch, kv['tcid'])] = kv
        elif ev == 'rts_property':
            props[(epoch, kv['tcid'])][kv['prop']] = float(kv['max'])
        elif ev == 'pointer_property':
            hid_props[kv['device']][(kv['page'], kv['usage'])] = kv
        elif ev == 'pointer_mapping':
            r = [int(v) for v in kv['displayRectPx'].split(',')]
            mapping[kv['device']] = (r[2] - r[0], r[3] - r[1])
        elif ev == 'pointer_device':
            rotations.add(kv.get('rotation'))
        elif ev == 'sample' and epoch is not None and kv.get('valid') == 'true' and kv.get('phase') not in ('up', 'cancel'):
            d = data[epoch]
            if kv['backend'] == 'pointer':
                d['P'].append((float(kv['w_px']), float(kv['h_px'])))
                hw, hh = kv.get('hid_w', kv.get('hidWidth')), kv.get('hid_h', kv.get('hidHeight'))
                if hw is not None and int(hw) >= min_raw:
                    hw, hh = int(hw), int(hh)
                    hid_levels['w'][hw] += 1
                    hid_levels['h'][hh] += 1
                    hp = hid_props.get(kv['device'], {})
                    disp = mapping.get(kv['device'])
                    x, y = hp.get(('1', '48')), hp.get(('1', '49'))
                    w, h = hp.get(('13', '72')), hp.get(('13', '73'))
                    if disp and x and y and w and h:
                        d['E_hid'].append((hw * disp[0] / float(w['logicalMax']), hh * disp[1] / float(h['logicalMax'])))
                        sw = counts_per_cm(x) / counts_per_cm(w) if counts_per_cm(w) else 0
                        sh = counts_per_cm(y) / counts_per_cm(h) if counts_per_cm(h) else 0
                        d['Ap_hid'].append((hw * sw * disp[0] / float(x['logicalMax']), hh * sh * disp[1] / float(y['logicalMax'])))
            elif kv['backend'] == 'rts':
                c = ctx.get((epoch, kv['device']))
                p = props.get((epoch, kv['device']), {})
                rw, rh = int(kv['raw_w']), int(kv['raw_h'])
                if not c or rw < min_raw:
                    continue
                rts_ctx_used[kv['device']] += 1
                rts_levels[(kv['device'], 'w')][rw] += 1
                rts_levels[(kv['device'], 'h')][rh] += 1
                sx, sy, cx, cy = (abs(float(c[k])) for k in ('Sx', 'Sy', 'Cx', 'Cy'))
                spw = float(c.get('span_to_axis_w', c.get('width_to_axis', 0)))
                sph = float(c.get('span_to_axis_h', c.get('height_to_axis', 0)))
                d['A'].append((rw * spw * sx, rh * sph * sy))
                d['B'].append((rw * sx / cx, rh * sy / cy))
                d['Ap'].append((rw * spw * sx, rh * sph * sy * cx / cy))
                if p.get('width') and p.get('height') and p.get('x') and p.get('y'):
                    d['E'].append((rw * sx * p['x'] / p['width'], rh * sy * cx / cy * p['y'] / p['height']))
                d['Cx'].append((cx, cy))

    print('session', header)
    print('pointer rotation values', sorted(r for r in rotations if r), '(2/4 = portrait: only area ratios are meaningful)')
    for dev, hp in hid_props.items():
        x, w = hp.get(('1', '48')), hp.get(('13', '72'))
        y, h = hp.get(('1', '49')), hp.get(('13', '73'))
        print(f'HID device {dev}: X 0-{x and x["logicalMax"]} Y 0-{y and y["logicalMax"]} '
              f'W 0-{w and w["logicalMax"]} H 0-{h and h["logicalMax"]} display {mapping.get(dev)}'
              + ('' if w and h else '  <- no contact width/height usages (0x48/0x49)'))
    for (ep, tcid), c in sorted(ctx.items(), key=lambda i: (i[0][0] or 0)):
        if rts_ctx_used.get(tcid):
            p = props.get((ep, tcid), {})
            print(f'RTS touch tcid {tcid}: Sx={c["Sx"]} Cx={c["Cx"]} Cy={c["Cy"]} '
                  f'spanW={c.get("span_to_axis_w", c.get("width_to_axis"))} spanH={c.get("span_to_axis_h", c.get("height_to_axis"))} '
                  f'X/Y/W/H max={p.get("x")}/{p.get("y")}/{p.get("width")}/{p.get("height")}')
            break

    # 档位核对：RTS 原值 × C 是否落在 HID 档位上（容差 0.6）
    if rts_ctx_used and hid_levels['w']:
        tcid = rts_ctx_used.most_common(1)[0][0]
        cx, cy = next(v for (e, t), v in ((k, (abs(float(c['Cx'])), abs(float(c['Cy'])))) for k, c in ctx.items()) if t == tcid)
        for axis in ('w', 'h'):
            hid = set(hid_levels[axis])
            lv = rts_levels[(tcid, axis)]
            total = sum(lv.values())
            for name, f in (('Cx', cx), ('Cy', cy)):
                hit = sum(n for r, n in lv.items() if any(abs(r * f - x) <= 0.6 for x in hid))
                print(f'levels {axis}: RTS raw x {name} on HID levels = {hit}/{total} frames ({hit / total:.0%})')
            top = ', '.join(f'{r}->{r * cx:.1f}' for r, _ in lv.most_common(6))
            print(f'  top RTS {axis} x Cx: {top}; top HID {axis}: {[r for r, _ in hid_levels[axis].most_common(6)]}')

    # 逐轮配对
    med = lambda pts: (st.median(p[0] for p in pts), st.median(p[1] for p in pts)) if pts else None
    rounds = collections.defaultdict(dict)
    for ep, (mode, rnd) in modes.items():
        if rnd and data[ep]:
            rounds[rnd][mode] = data[ep]
    ratios = collections.defaultdict(list)
    fmt = lambda v: f'{v[0]:6.1f}x{v[1]:<6.1f}' if v else '     -       '
    print('\nround | P(green)      E_hid         A\'_hid       | RTS A         B             E             A\'           | E/E_hid A\'/A\'_hid A/P  B/P (area)')
    for rnd in sorted(rounds):
        pl, rl = rounds[rnd].get('pointer'), rounds[rnd].get('rts')
        if not pl or not rl:
            continue
        P, Eh, Aph = med(pl['P']), med(pl['E_hid']), med(pl['Ap_hid'])
        A, B, E, Ap = med(rl['A']), med(rl['B']), med(rl['E']), med(rl['Ap'])
        area = lambda a, b: a[0] * a[1] / (b[0] * b[1]) if a and b and b[0] * b[1] else float('nan')
        r = dict(E=area(E, Eh), Ap=area(Ap, Aph), A=area(A, P), B=area(B, P))
        for k, v in r.items():
            if v == v:
                ratios[k].append(v)
        print(f'{rnd:5} | {fmt(P)} {fmt(Eh)} {fmt(Aph)} | {fmt(A)} {fmt(B)} {fmt(E)} {fmt(Ap)} | '
              f'{r["E"]:6.2f} {r["Ap"]:8.2f} {r["A"]:6.2f} {r["B"]:5.2f}')
    for k, v in ratios.items():
        print(f'area ratio {k}: n={len(v)} median={st.median(v):.3f} min={min(v):.3f} max={max(v):.3f}')


if __name__ == '__main__':
    main()
