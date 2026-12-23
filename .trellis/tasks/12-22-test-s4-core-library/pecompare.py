"""比较两个 PE 文件的导入表、延迟加载表、内嵌资源与关键头字段。用法：pecompare.py <旧> <新>"""
import hashlib, struct, sys


class Pe:
    def __init__(self, path):
        d = self.d = open(path, "rb").read(); o = struct.unpack_from("<I", d, 60)[0]
        self.machine, n = struct.unpack_from("<HH", d, o + 4); size = struct.unpack_from("<H", d, o + 20)[0]; opt = o + 24
        self.plus = struct.unpack_from("<H", d, opt)[0] == 0x20B; self.dirs = opt + (112 if self.plus else 96)
        self.subsystem = struct.unpack_from("<HHHHHH", d, opt + 40)[4:6] + struct.unpack_from("<HH", d, opt + 48); self.characteristics = struct.unpack_from("<H", d, opt + 70)[0]
        self.sections = [(d[p:p + 8].rstrip(b"\0").decode(),) + struct.unpack_from("<IIII", d, p + 8) for p in range(opt + size, opt + size + 40 * n, 40)]
    def at(self, rva):
        for _, vs, va, rs, ra in self.sections:
            if va <= rva < va + max(vs, rs): return ra + rva - va
    def dir(self, i): return struct.unpack_from("<II", self.d, self.dirs + 8 * i)
    def text(self, rva):
        p = self.at(rva); return self.d[p:self.d.index(b"\0", p)].decode()
    def thunks(self, rva):
        p, out, w = self.at(rva), [], 8 if self.plus else 4
        while True:
            v = struct.unpack_from("<Q" if self.plus else "<I", self.d, p)[0]; p += w
            if not v: return out
            out.append("#%d" % (v & 0xFFFF) if v >> (w * 8 - 1) else self.text((v & 0x7FFFFFFF) + 2))
    def imports(self):
        p, r = self.at(self.dir(1)[0]), {}
        while True:
            a, _, _, n, f = struct.unpack_from("<5I", self.d, p); p += 20
            if not n: return r
            r.setdefault(self.text(n).lower(), set()).update(self.thunks(a or f))
    def delay(self):
        if not self.dir(13)[0]: return {}
        p, r = self.at(self.dir(13)[0]), {}
        while True:
            v = struct.unpack_from("<8I", self.d, p); p += 32
            if not v[1]: return r
            r.setdefault(self.text(v[1]).lower(), set()).update(self.thunks(v[4]))
    def resources(self):
        base, r = self.at(self.dir(2)[0]), {}
        def walk(off, path):
            a, b = struct.unpack_from("<HH", self.d, base + off + 12)
            for i in range(a + b):
                n, t = struct.unpack_from("<II", self.d, base + off + 16 + 8 * i)
                if n >> 31: q = base + (n & 0x7FFFFFFF); k = struct.unpack_from("<H", self.d, q)[0]; n = self.d[q + 2:q + 2 + 2 * k].decode("utf-16le")
                if t >> 31: walk(t & 0x7FFFFFFF, path + (str(n),))
                else:
                    va, s = struct.unpack_from("<II", self.d, base + t); q = self.at(va); r["/".join(path + (str(n),))] = (s, hashlib.sha1(self.d[q:q + s]).hexdigest()[:12])
        walk(0, ()); return r


a, b = Pe(sys.argv[1]), Pe(sys.argv[2]); bad = 0
for name in ("imports", "delay"):
    x, y = getattr(a, name)(), getattr(b, name)()
    diff = [(m, sorted(x.get(m, set()) - y.get(m, set())), sorted(y.get(m, set()) - x.get(m, set()))) for m in sorted(set(x) | set(y)) if x.get(m) != y.get(m)]
    print(name, "%d DLL %d 函数 → %d DLL %d 函数" % (len(x), sum(map(len, x.values())), len(y), sum(map(len, y.values()))), "一致" if not diff else "不同")
    for m, gone, new in diff: print("  ", m, "少了", gone, "多了", new); bad += 1
x, y = a.resources(), b.resources(); diff = [k for k in sorted(set(x) | set(y)) if x.get(k) != y.get(k)]
print("resources %d → %d" % (len(x), len(y)), "一致" if not diff else "不同")
for k in diff: print("  ", k, x.get(k), y.get(k)); bad += 1
for name in ("machine", "subsystem", "characteristics"): v, w = getattr(a, name), getattr(b, name); print(name, v, "一致" if v == w else "→ %s 不同" % (w,)); bad += v != w
print("大小 %d → %d（%+.1f%%）" % (len(a.d), len(b.d), 100 * (len(b.d) / len(a.d) - 1))); sys.exit(bool(bad))
