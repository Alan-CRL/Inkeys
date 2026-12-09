import re
import sys

from PIL import Image, ImageDraw

# 把若干次抬笔的原始笔迹与回放得到的规整顶点叠在一起画出来。
log_path, replay_path, out_path = sys.argv[1], sys.argv[2], sys.argv[3]
want = sys.argv[4:]
points = {pid: {} for pid in want}
head = re.compile(r'record=stroke_points .*?pen_up_id=(\d+) stroke_id=(\S+) offset=(\d+)')
tup = re.compile(r'\(([-\d.]+):([-\d.]+):[-\d.]+\)')
for line in open(log_path, encoding='utf-8', errors='replace'):
    if 'record=stroke_points' not in line:
        continue
    m = head.search(line)
    if m and m.group(1) in points:
        points[m.group(1)].setdefault(m.group(2), []).extend((float(x), float(y)) for x, y in tup.findall(line))

outline = {}
pair = re.compile(r'\(([-\d.]+):([-\d.]+)\)')
for line in open(replay_path, encoding='utf-8', errors='replace'):
    if 'record=model' not in line or 'can_correct=true' not in line:
        continue
    pid = re.search(r'pen_up_id=(\d+)', line).group(1)
    if pid not in points:
        continue
    variant = re.search(r'variant=(\S+)', line).group(1)
    output = re.search(r' output=(\S+)', line).group(1)
    quality = float(re.search(r' quality=([\d.]+)', line).group(1))
    vertices = re.search(r'geometry_vertices_px=\[([^\]]*)\]', line).group(1)
    dip = float(re.search(r'tolerance_dip=([\d.]+)', line).group(1))
    if vertices and (pid not in outline or quality > outline[pid][3]):
        outline[pid] = ([(float(x) * 0.5, float(y) * 0.5) for x, y in pair.findall(vertices)], output, variant, quality)

cell, pad, cols = 280, 28, 4
rows = (len(want) + cols - 1) // cols
image = Image.new('RGB', (cols * cell, rows * cell), 'white')
draw = ImageDraw.Draw(image)
for index, pid in enumerate(want):
    strokes = list(points[pid].values())
    ox, oy = (index % cols) * cell, (index // cols) * cell
    draw.rectangle([ox, oy, ox + cell - 1, oy + cell - 1], outline='#cccccc')
    shape = outline.get(pid)
    label = f'#{pid} n={len(strokes)}' + (f' {shape[1]}/{shape[2]}' if shape else ' (no vertices)')
    draw.text((ox + 6, oy + 4), label, fill='black')
    flat = [p for s in strokes for p in s] + (shape[0] if shape else [])
    if not flat:
        continue
    xs, ys = [p[0] for p in flat], [p[1] for p in flat]
    span = max(max(xs) - min(xs), max(ys) - min(ys), 1.0)
    scale = (cell - 2 * pad) / span
    to = lambda p: (ox + pad + (p[0] - min(xs)) * scale, oy + pad + (p[1] - min(ys)) * scale)
    for stroke in strokes:
        mapped = [to(p) for p in stroke]
        if len(mapped) >= 2:
            draw.line(mapped, fill='#9aa0a6', width=2)
    if shape:
        mapped = [to(p) for p in shape[0]]
        draw.line(mapped + [mapped[0]], fill='#d62728', width=2)
        draw.ellipse([mapped[0][0] - 4, mapped[0][1] - 4, mapped[0][0] + 4, mapped[0][1] + 4], outline='#d62728')
image.save(out_path)
print('saved', out_path)
