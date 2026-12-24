"""失败诊断：从输出里找出具体检查项，定位源码行，摘录明细。"""
import json
import os
import re

FAIL = re.compile(r"(?:^|[\s\]])FAIL(?:ED|URE)?(?=[\s:=\]]|$)")
SUMMARY = re.compile(r"FAILED count=|fail(?:ures|ed)?=0\b|\bFAIL=0\b|\bPASS\b", re.I)
PREFIX = re.compile(r"^.*?(?:\[[^\]]+\]\s*)*FAIL(?:ED|URE)?\s*[:=]?\s*")
PLACE = re.compile(r"([\w.\-\\/:]+\.(?:cpp|cppm|inl|h))[:(](\d+)\)?")
SOURCES = (".cpp", ".cppm", ".inl", ".h")


class Locator:
    """旧用例只打印一句描述，没有行号；用描述反查源码中的断言所在行。"""

    def __init__(self, root):
        self.root = root
        self.files = None

    def _load(self):
        self.files = []
        for base in ("InkeysHeadlessTests", "Tests", "Inkeys"):
            for folder, folders, names in os.walk(os.path.join(self.root, base)):
                folders[:] = [f for f in folders if f.lower() not in ("cache", "build", "additional", "bin", "obj", "src")]
                for name in names:
                    if name.endswith(SOURCES):
                        path = os.path.join(folder, name)
                        # 产品目录只收含自检的文件，减少误配。
                        if base != "Inkeys" or re.search(r"test|probe|IdtMain|IdtState|DrawingController|Host|SingleInstance|CommandPipe", name, re.I):
                            try:
                                with open(path, encoding="utf-8-sig", errors="replace") as stream:
                                    self.files.append((os.path.relpath(path, self.root), stream.read()))
                            except OSError:
                                pass

    def find(self, message):
        text = PREFIX.sub("", message).strip()
        # 描述后面常附带数值，逐步去掉尾部再找。
        candidates = [text, re.split(r"\s+(?:\w+=|\()", text)[0], re.split(r"[:;]", text)[0]]
        if self.files is None:
            self._load()
        for candidate in dict.fromkeys(c.strip() for c in candidates):
            if len(candidate) < 8:
                continue
            hits = []
            for path, source in self.files:
                at = source.find(candidate)
                if at >= 0:
                    hits.append("%s:%d" % (path.replace("\\", "/"), source.count("\n", 0, at) + 1))
            if hits:
                return hits[0] + ("（另有 %d 处同名）" % (len(hits) - 1) if len(hits) > 1 else "")
        return ""


DETAIL = re.compile(r"\b(?i:fail(?:ed|ure)?)\b|\b[A-Z]+(?:-[A-Z]+)*-(?:DIFF|MISMATCH|MISSED|UNCOVERED|UNSETTLED|COMPACT)\b")


def failures(text, locator, limit=20):
    """返回 [{message, place}]，同一句只留一次并记次数。"""
    found = {}
    for line in text.splitlines():
        line = line.strip()
        if FAIL.search(line) and not SUMMARY.search(line):
            found[line] = found.get(line, 0) + 1
    result = []
    for line, count in list(found.items())[:limit]:
        place = PLACE.search(line)
        result.append({"message": line[:500] + (" ×%d" % count if count > 1 else ""),
                       "place": "%s:%s" % place.groups() if place else locator.find(line)})
    if len(found) > limit:
        result.append({"message": "…另有 %d 条，见完整输出" % (len(found) - limit), "place": ""})
    return result


def artifact_failures(folder, limit=12):
    """有的用例把明细写在自己的日志里；把其中的失败行摘出来，不让它只留在文件里。"""
    found = []
    for base, _, names in os.walk(folder):
        for name in names:
            if name.lower().endswith((".log", ".txt")):
                path = os.path.join(base, name)
                try:
                    with open(path, encoding="utf-8", errors="replace") as stream:
                        lines = [l.strip()[:300] for l in stream if DETAIL.search(l) and not SUMMARY.search(l)]
                except OSError:
                    continue
                if lines:
                    found.append((path, lines[:limit], len(lines)))
    return found


def tail(text, count=50):
    lines = [l for l in text.splitlines() if l.strip()]
    return lines[-count:]


def read_events(path):
    """Catch2 监听器写出的逐行 JSON；进程崩溃时最后一行可能不完整。"""
    events = []
    try:
        with open(path, encoding="utf-8", errors="replace") as stream:
            for line in stream:
                try:
                    events.append(json.loads(line))
                except ValueError:
                    pass
    except OSError:
        pass
    return events


def interesting(frames, limit=14):
    """去掉系统等待与异常分发的外层，把用户代码放在最前。"""
    noise = re.compile(r"^(Nt|Zw|Rtl|Ki|_C_specific|__C_specific|RaiseException|UnhandledException|_CxxThrow|__cxxframe|Basep?|"
                       r"WaitFor|Sleep|std::this_thread|_Thrd|InkeysTestCrash|raise|abort|__acrt|_invoke_watson|terminate|__std_terminate)")
    start = next((i for i, f in enumerate(frames) if not noise.search(f) and not f.startswith("0x")), 0)
    return frames[start:start + limit]
