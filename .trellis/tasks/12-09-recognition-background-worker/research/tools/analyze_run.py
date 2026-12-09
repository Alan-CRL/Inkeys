import re
import sys
from collections import defaultdict

# 汇总一次实测日志：每次抬笔的耗时、结果，以及每个候选里各模型的质量与否决原因。
path = sys.argv[1]
mode = sys.argv[2] if len(sys.argv) > 2 else 'summary'
kv = re.compile(r'(\w+)=(\[[^\]]*\]|\([^)]*\)|\S+)')

pens = defaultdict(lambda: {'models': [], 'attempts': [], 'outcomes': []})
order = []
for line in open(path, encoding='utf-8', errors='replace'):
    if '[ShapeRecognitionDataset]' not in line:
        continue
    ts = line[1:24]
    d = dict(kv.findall(line.split('[ShapeRecognitionDataset]', 1)[1]))
    rec = d.get('record')
    pid = d.get('pen_up_id')
    if pid is None:
        continue
    p = pens[pid]
    if rec == 'pen_up_begin':
        order.append(pid)
        p['begin'] = d
        p['ts'] = ts
    elif rec == 'pen_up_end':
        p['end'] = d
        p['ts_end'] = ts
    elif rec == 'lookback':
        p['lookback'] = d
    elif rec == 'model':
        p['models'].append(d)
    elif rec == 'attempt':
        p['attempts'].append(d)
    elif rec == 'outcome':
        p['outcomes'].append(d)
    elif rec == 'thresholds':
        p['thresholds'] = d

def f(d, k, default='-'):
    return d.get(k, default)

if mode == 'summary':
    for pid in order:
        p = pens[pid]
        b, e, lb = p.get('begin', {}), p.get('end', {}), p.get('lookback', {})
        print(f"#{pid:>3} {p.get('ts', '')[11:]} strokes={f(b, 'collected_strokes')} pts={f(b, 'collected_points')} "
              f"stop={f(b, 'collection_stop')} closed={f(lb, 'suffix_closed')} eval={f(lb, 'evaluated')} "
              f"acc={f(e, 'accepted')} type={f(e, 'accepted_type')} n={f(e, 'accepted_strokes')} "
              f"why={f(e, 'selection_reason')} us={f(e, 'elapsed_us')}")
elif mode == 'models':
    want = set(sys.argv[3:])
    for pid in order:
        if want and pid not in want:
            continue
        p = pens[pid]
        e = p.get('end', {})
        print(f"== #{pid} {p.get('ts', '')[11:]} acc={f(e, 'accepted')} type={f(e, 'accepted_type')} us={f(e, 'elapsed_us')}")
        for m in p['models']:
            print(f"   c{f(m, 'candidate_id')} {f(m, 'model'):<16} s={f(m, 'sides')} Q={f(m, 'quality')} base={f(m, 'base_quality')} "
                  f"res={f(m, 'residual')} cov={f(m, 'coverage')} inl={f(m, 'inlier_ratio')} curvE={f(m, 'curvature_evidence')} "
                  f"pen={f(m, 'curvature_penalty')} tol={f(m, 'tolerance_dip')} per={f(m, 'perimeter_dip')} "
                  f"gap={f(m, 'largest_gap_dip')}/{f(m, 'gap_limit_dip')} tail={f(m, 'longest_tail_dip')}/{f(m, 'tail_limit_dip')} "
                  f"minOn={f(m, 'min_stroke_on_edge')} det={f(m, 'longest_detour_dip')}/{f(m, 'detour_limit_dip')} "
                  f"defo={f(m, 'deformation_dip')}/{f(m, 'deformation_limit_dip')} size={f(m, 'geometry_size_px')} r={f(m, 'geometry_radius_px')} "
                  f"elig={f(m, 'eligible')} out={f(m, 'output')} fail={f(m, 'failed_conditions')}")
elif mode == 'gaps':
    # 相邻两次抬笔记录之间的时间与耗时，找卡顿
    prev = None
    for pid in order:
        p = pens[pid]
        e = p.get('end', {})
        us = int(e.get('elapsed_us', '0'))
        if us >= 20000:
            print(pid, p.get('ts'), p.get('ts_end'), 'us=', us, 'strokes=', f(p.get('begin', {}), 'collected_strokes'),
                  'pts=', f(p.get('begin', {}), 'collected_points'), 'evals=', f(e, 'full_evaluations'))
