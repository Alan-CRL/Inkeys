"""覆盖率：测试程序自己导出每个用例执行过的位置，这里换算成函数与源文件，并生成“用例 → 源文件”对照表。

对照表 Tests/coverage-map.json 随仓库提交，受影响分析用它收窄范围（见 affected.py）。全量覆盖率运行时整体更新，
部分运行只更新跑过的用例。
"""
import array
import bisect
import glob
import hashlib
import json
import os
import subprocess
import time

from .store import PASSED, WAITING

MAP = os.path.join("Tests", "coverage-map.json")


def _functions(executable, folder, root):
    """返回按起点排序的（起点, 终点, 源文件, 行号）；只含仓库内的产品源码。"""
    path = os.path.join(folder, "functions.bin")
    code = subprocess.run([executable, "--coverage-table", path], creationflags=0x08000000).returncode
    if code or not os.path.exists(path):
        raise RuntimeError("%s 导出函数表失败（%d）" % (os.path.basename(executable), code))
    with open(path, "rb") as stream:
        data = stream.read()
    os.remove(path)
    count = int.from_bytes(data[:4], "little")
    values = array.array("i", data[4:4 + count * 16])
    base = os.path.normcase(os.path.abspath(root)) + os.sep
    names = []
    for name in data[4 + count * 16:].decode("utf-8").splitlines():
        name = os.path.normcase(os.path.normpath(name))
        name = name[len(base):] if name.startswith(base) else ""
        names.append("" if "additional" + os.sep in name or os.sep + "cache" + os.sep in name or name.startswith(("tests" + os.sep, "vcpkg", "inkstrokemodelertesttests")) else name)
    return sorted({(values[i], values[i] + values[i + 1], names[values[i + 2]], values[i + 3]) for i in range(0, count * 4, 4) if names[values[i + 2]]})


def _executed(folder, functions):
    """用例名 → 执行过的函数序号集合；子进程的结果并入所属用例。"""
    starts, known, result = [f[0] for f in functions], {}, {}
    for name in os.listdir(folder):
        if not name.endswith(".hits"):
            continue
        used = result.setdefault(bytes.fromhex(name.split(".")[0]).decode("utf-8"), set())
        with open(os.path.join(folder, name), "rb") as stream:
            for place in array.array("I", stream.read()):
                index = known.get(place)
                if index is None:
                    index = bisect.bisect_right(starts, place) - 1
                    if index < 0 or place > functions[index][1]:
                        index = -1
                    known[place] = index
                if index >= 0:
                    used.add(index)
    return result


def content(path):
    """文件内容的摘要，不受换行符影响。"""
    try:
        with open(path, "rb") as stream:
            return hashlib.sha1(stream.read().replace(b"\r\n", b"\n")).hexdigest()[:12]
    except OSError:
        return ""


def _tests(root):
    """当前全部测试文件及其摘要，随对照表保存，用来判断表里有没有缺用例。"""
    found = {}
    for path in glob.glob(os.path.join(root, "Tests", "*", "**", "*.test.cpp"), recursive=True):
        found[os.path.normcase(os.path.relpath(path, root))] = content(path)
    return found


def load(root):
    try:
        with open(os.path.join(root, MAP), encoding="utf-8") as stream:
            data = json.load(stream)
        return {"revision": data["revision"], "time": data["time"], "files": data["files"], "tests": data["tests"], "incomplete": data["incomplete"],
                "cases": {case: {data["files"][i] for i in range(len(data["files"])) if int(mask, 16) >> i & 1} for case, mask in data["cases"].items()}}
    except (OSError, ValueError, KeyError, IndexError):
        return None


def _save(root, revision, files, cases, tests, incomplete):
    names = sorted(files)
    index = {name: i for i, name in enumerate(names)}
    lines = ['  "%s": "%x"' % (case.replace("\\", "\\\\").replace('"', '\\"'), sum(1 << index[name] for name in used)) for case, used in sorted(cases.items())]
    # 每个文件、每个用例各占一行，更新时差异清楚。
    text = '{\n"revision": %s,\n"time": %s,\n"incomplete": %s,\n"tests": {\n%s\n},\n"files": [\n%s\n],\n"cases": {\n%s\n}\n}\n' % (
        json.dumps(revision), json.dumps(time.strftime("%Y-%m-%d")), json.dumps(sorted(incomplete), ensure_ascii=False), ",\n".join("  %s: %s" % (json.dumps(k), json.dumps(v)) for k, v in sorted(tests.items())),
        ",\n".join("  " + json.dumps(n) for n in names), ",\n".join(lines))
    with open(os.path.join(root, MAP), "w", encoding="utf-8", newline="\n") as stream:
        stream.write(text)


def summarise(root, context, echo, everything, revision, known):
    """汇总覆盖率并更新对照表。known 是当前存在的全部用例。"""
    folder = os.path.join(context.folder, "coverage")
    # 没通过的用例可能中途停下，记录不完整，不能用来收窄；它们不进对照表，受影响分析会照常全选。
    finished = {r.case.id for r in context.results if r.state in (PASSED, WAITING)}
    functions, cases = {}, {}
    for name in sorted(os.listdir(folder)):
        place = os.path.join(folder, name)
        if not os.path.isdir(place) or name not in context.programs:
            continue
        table = _functions(context.programs[name].executable, place, root)
        for _, _, file, line in table:
            functions.setdefault(file, {}).setdefault(line, False)
        for case, used in _executed(place, table).items():
            for index in used:
                functions[table[index][2]][table[index][3]] = True
            if name + "/" + case in finished:
                cases[name + "/" + case] = {table[index][2] for index in used}
        for item in os.listdir(place):
            os.remove(os.path.join(place, item))
        os.rmdir(place)
    if not cases:
        echo("没有收集到覆盖率。")
        return
    files = set(functions)
    # 留在产品模块里的自检代码也要进对照表，但不计入覆盖率，否则百分比虚高。
    product = {n: l for n, l in functions.items() if "test" not in os.path.basename(n)}
    rows = sorted((sum(l.values()) / len(l), len(l), n) for n, l in product.items() if len(l) >= 10)
    covered, total = sum(sum(l.values()) for l in product.values()), sum(len(l) for l in product.values())
    echo("函数覆盖率 %.1f%%（%d / %d 个，%d 个产品源文件）" % (100 * covered / max(total, 1), covered, total, len(product)))
    echo("覆盖最低的文件：")
    for share, count, name in rows[:15]:
        echo("  %5.1f%%  %5d 个函数  %s" % (share * 100, count, name))
    detail = os.path.join(context.folder, "coverage.json")
    with open(detail, "w", encoding="utf-8") as stream:
        json.dump({n: {"covered": sum(l.values()), "functions": len(l), "missed": sorted(k for k, v in l.items() if not v)} for n, l in sorted(functions.items())}, stream, ensure_ascii=False)
    echo("明细（missed 为没有执行到的函数所在行）：" + os.path.relpath(detail, root).replace("\\", "/"))
    old = None if everything else load(root)
    if old:
        files |= set(old["files"])
        ran = {r.case.id for r in context.results}  # 这次没通过的，旧记录也一并去掉
        cases = {**{c: u for c, u in old["cases"].items() if c in known and c not in ran}, **cases}
    elif not everything:
        echo("还没有对照表。运行 --all --coverage 生成。")
        return
    # 只跑了一部分时，其余测试文件里的新用例仍不在表里，摘要保持原样，受影响分析才知道表不完整。
    ran = {r.case.id for r in context.results}
    incomplete = (ran - finished) | {c for c in (old["incomplete"] if old else ()) if c in known and c not in ran}
    _save(root, revision, files, cases, _tests(root) if everything else old["tests"], incomplete)
    echo("对照表已更新：%s（%d 个用例，%d 个源文件），请随改动一起提交。" % (MAP.replace("\\", "/"), len(cases), len(files)))
