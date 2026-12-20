import json, zlib, struct, sys
D = json.load(open(sys.argv[1])); ids = sys.argv[3].split(','); P = 440; span = float(sys.argv[4]) if len(sys.argv) > 4 else 50
cols = 3; rows = (len(ids) + 2) // 3; W, H = cols * P, rows * P; img = bytearray(b'\xff' * (W * H * 3))
def px(x, y, c):
    x = int(x); y = int(y)
    if 0 <= x < W and 0 <= y < H:
        o = (y * W + x) * 3; img[o:o + 3] = bytes(c)
def line(a, b, c, w=1):
    n = int(max(abs(b[0] - a[0]), abs(b[1] - a[1]))) + 1
    for i in range(n + 1):
        x = a[0] + (b[0] - a[0]) * i / n; y = a[1] + (b[1] - a[1]) * i / n
        for dx in range(w):
            for dy in range(w): px(x + dx, y + dy, c)
def dot(p, c, s=3):
    for dx in range(-s, s + 1):
        for dy in range(-s, s + 1): px(p[0] + dx, p[1] + dy, c)
names = sys.argv[5].split(',') if len(sys.argv) > 5 else ['K1', 'P']
colors = [(0, 160, 0), (230, 0, 0), (200, 0, 200)]
for k, i in enumerate(ids):
    r = D[i]; U = r['U']; X0, Y0 = (k % cols) * P, (k // cols) * P; s = (P - 40) / span
    tr = lambda p: (X0 + P / 2 + (p[0] - U[0]) * s, Y0 + P / 2 + (p[1] - U[1]) * s)
    ins = lambda q: X0 <= q[0] < X0 + P - 1 and Y0 <= q[1] < Y0 + P - 1
    def poly(L, c, w):
        for a, b in zip(L, L[1:]):
            A, B = tr(a), tr(b)
            if ins(A) and ins(B): line(A, B, c, w)
    for x in range(P): px(X0 + x, Y0, (200, 200, 200)); px(X0, Y0 + x, (200, 200, 200))
    poly(r['raw'], (150, 185, 255), 1)
    for p in r['raw']:
        q = tr(p)
        if ins(q): dot(q, (0, 90, 255), 3)
    pre = r['pre']; poly(pre, (0, 0, 0), 3)
    for n, c in zip(names, colors):
        if r.get(n): poly(pre[-1:] + r[n], c, 2)
    line((X0 + 10, Y0 + P - 12), (X0 + 10 + 10 * s, Y0 + P - 12), (0, 0, 0), 3)
raw = b''.join(b'\x00' + bytes(img[y * W * 3:(y + 1) * W * 3]) for y in range(H))
ch = lambda t, d: struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
open(sys.argv[2], 'wb').write(b'\x89PNG\r\n\x1a\n' + ch(b'IHDR', struct.pack('>IIBBBBB', W, H, 8, 2, 0, 0, 0)) + ch(b'IDAT', zlib.compress(raw, 6)) + ch(b'IEND', b''))
print('ok')
