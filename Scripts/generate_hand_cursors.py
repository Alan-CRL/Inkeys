# -*- coding: utf-8 -*-
"""生成白板移动模式的抓手光标（张开手 / 握拳手），输出多分辨率 .cur。

用法：python generate_hand_cursors.py <输出目录> [--preview <预览 PNG 路径>]

设计网格为 32×32 单位，热点在掌心 (16, 18)；张开与握拳共用同一热点，按下时不跳动。
每个尺寸以 8 倍超采样绘制后面积平均缩小；图像为 32 位 BGRA DIB（Win7 可用）。
"""
import struct
import sys
from pathlib import Path

from PIL import Image, ImageDraw

GRID = 32.0
HOTSPOT = (16.0, 18.0)
SIZES = (32, 40, 48, 64, 96, 128)
SUPERSAMPLE = 8
OUTLINE = 1.15  # 描边宽度（设计单位）

# 形状：("capsule", x0, y0, x1, y1, r) 或 ("rrect", x0, y0, x1, y1, r)
OPEN_HAND = [
    ("capsule", 12.2, 18.6, 10.9, 9.0, 1.55),   # 食指
    ("capsule", 15.6, 18.0, 15.3, 6.9, 1.60),   # 中指
    ("capsule", 19.0, 18.2, 19.7, 7.9, 1.55),   # 无名指
    ("capsule", 22.05, 21.0, 23.5, 11.1, 1.45),  # 小指
    ("capsule", 12.4, 24.2, 7.2, 17.4, 1.80),   # 拇指
    ("capsule", 11.6, 21.4, 9.6, 19.6, 1.80),   # 虎口过渡
    ("rrect", 10.5, 16.4, 23.5, 27.6, 4.3),     # 手掌
]
GRAB_HAND = [
    ("capsule", 12.2, 16.4, 12.1, 13.9, 1.50),  # 四个屈指关节
    ("capsule", 15.6, 16.0, 15.6, 12.9, 1.55),
    ("capsule", 19.0, 16.0, 19.0, 13.2, 1.50),
    ("capsule", 22.0, 17.6, 22.1, 14.6, 1.40),
    ("capsule", 11.8, 22.4, 9.3, 18.6, 1.75),   # 收拢的拇指
    ("rrect", 10.6, 15.2, 23.5, 26.2, 4.1),     # 拳心
]


def _draw_shapes(draw, shapes, scale, grow):
    for shape in shapes:
        kind, x0, y0, x1, y1, r = shape
        r = (r + grow) * scale
        x0, y0, x1, y1 = x0 * scale, y0 * scale, x1 * scale, y1 * scale
        if kind == "capsule":
            draw.line([(x0, y0), (x1, y1)], fill=255, width=max(1, int(round(r * 2))))
            for cx, cy in ((x0, y0), (x1, y1)):
                draw.ellipse([cx - r, cy - r, cx + r, cy + r], fill=255)
        else:
            g = grow * scale
            draw.rounded_rectangle([x0 - g, y0 - g, x1 + g, y1 + g], radius=r, fill=255)


def render(shapes, size):
    scale = size / GRID * SUPERSAMPLE
    big = size * SUPERSAMPLE
    outer = Image.new("L", (big, big), 0)
    inner = Image.new("L", (big, big), 0)
    _draw_shapes(ImageDraw.Draw(outer), shapes, scale, OUTLINE)
    _draw_shapes(ImageDraw.Draw(inner), shapes, scale, 0.0)
    # 外扩轮廓为黑、本体为白；相邻手指之间不足一个描边宽度的缝隙自然成为分隔线。
    image = Image.new("RGBA", (big, big), (0, 0, 0, 0))
    image.paste((0, 0, 0, 255), mask=outer)
    image.paste((255, 255, 255, 255), mask=inner)
    # 预乘后做面积平均，避免透明像素的颜色渗入边缘。
    return image.convert("RGBa").resize((size, size), Image.BOX).convert("RGBA")


def _dib(image):
    width, height = image.size
    header = struct.pack("<IiiHHIIiiII", 40, width, height * 2, 1, 32, 0, 0, 0, 0, 0, 0)
    pixels = image.tobytes("raw", "BGRA")
    stride = width * 4
    rows = [pixels[y * stride:(y + 1) * stride] for y in range(height - 1, -1, -1)]
    mask_stride = ((width + 31) // 32) * 4
    alpha = image.getchannel("A").load()
    mask_rows = []
    for y in range(height - 1, -1, -1):
        row = bytearray(mask_stride)
        for x in range(width):
            if alpha[x, y] == 0:
                row[x >> 3] |= 0x80 >> (x & 7)
        mask_rows.append(bytes(row))
    return header + b"".join(rows) + b"".join(mask_rows)


def write_cur(path, shapes):
    entries = []
    for size in SIZES:
        data = _dib(render(shapes, size))
        hot_x = int(round(HOTSPOT[0] * size / GRID))
        hot_y = int(round(HOTSPOT[1] * size / GRID))
        entries.append((size, hot_x, hot_y, data))
    offset = 6 + 16 * len(entries)
    blob = struct.pack("<HHH", 0, 2, len(entries))
    for size, hot_x, hot_y, data in entries:
        blob += struct.pack("<BBBBHHII", size if size < 256 else 0, size if size < 256 else 0,
                            0, 0, hot_x, hot_y, len(data), offset)
        offset += len(data)
    for _, _, _, data in entries:
        blob += data
    Path(path).write_bytes(blob)


def write_preview(path):
    # 深浅两种底色各一行，依次为 32/48/64/128 的张开与握拳，放大到统一高度便于比对。
    tiles = []
    for background in ((250, 250, 250, 255), (32, 34, 37, 255)):
        row = []
        for shapes in (OPEN_HAND, GRAB_HAND):
            for size in (32, 48, 64, 128):
                tile = Image.new("RGBA", (size, size), background)
                tile.alpha_composite(render(shapes, size))
                row.append(tile.resize((256, 256), Image.NEAREST))
        tiles.append(row)
    sheet = Image.new("RGBA", (256 * 8, 256 * 2), (128, 128, 128, 255))
    for y, row in enumerate(tiles):
        for x, tile in enumerate(row):
            sheet.paste(tile, (x * 256, y * 256))
    sheet.save(path)


def main(argv):
    out = Path(argv[1])
    out.mkdir(parents=True, exist_ok=True)
    write_cur(out / "handOpen.cur", OPEN_HAND)
    write_cur(out / "handGrab.cur", GRAB_HAND)
    if "--preview" in argv:
        write_preview(argv[argv.index("--preview") + 1])


if __name__ == "__main__":
    main(sys.argv)
