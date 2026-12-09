import re
import sys

from PIL import Image, ImageDraw

# 把日志里若干次抬笔的原始笔迹画成一张拼图，用来人工确认画的是什么。
log_path, out_path = sys.argv[1], sys.argv[2]
want = sys.argv[3:]
points = {pid: {} for pid in want}
head = re.compile(r'record=stroke_points .*?pen_up_id=(\d+) stroke_id=(\S+) offset=(\d+)')
tup = re.compile(r'\(([-\d.]+):([-\d.]+):[-\d.]+\)')
for line in open(log_path, encoding='utf-8', errors='replace'):
    if 'record=stroke_points' not in line:
        continue
    m = head.search(line)
    if not m or m.group(1) not in points:
        continue
    points[m.group(1)].setdefault(m.group(2), []).extend((float(x), float(y)) for x, y in tup.findall(line))

cell, pad, cols = 260, 24, 4
rows = (len(want) + cols - 1) // cols
image = Image.new('RGB', (cols * cell, rows * cell), 'white')
draw = ImageDraw.Draw(image)
palette = ['#d62728', '#1f77b4', '#2ca02c', '#9467bd', '#ff7f0e', '#8c564b', '#17becf']
for index, pid in enumerate(want):
    strokes = list(points[pid].values())
    ox, oy = (index % cols) * cell, (index // cols) * cell
    draw.rectangle([ox, oy, ox + cell - 1, oy + cell - 1], outline='#cccccc')
    draw.text((ox + 6, oy + 4), f'#{pid} n={len(strokes)}', fill='black')
    flat = [p for s in strokes for p in s]
    if not flat:
        continue
    xs, ys = [p[0] for p in flat], [p[1] for p in flat]
    span = max(max(xs) - min(xs), max(ys) - min(ys), 1.0)
    scale = (cell - 2 * pad) / span
    for k, stroke in enumerate(strokes):
        mapped = [(ox + pad + (x - min(xs)) * scale, oy + pad + (y - min(ys)) * scale) for x, y in stroke]
        if len(mapped) >= 2:
            draw.line(mapped, fill=palette[k % len(palette)], width=2)
        x0, y0 = mapped[0]
        draw.ellipse([x0 - 3, y0 - 3, x0 + 3, y0 + 3], outline=palette[k % len(palette)])
    draw.text((ox + 6, oy + cell - 16), f'{span:.0f} dip', fill='#666666')
image.save(out_path)
print('saved', out_path)
