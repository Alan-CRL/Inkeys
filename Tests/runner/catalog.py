"""用例清单：每个测试程序如何列出用例、如何运行其中一部分。"""
import json
import os
import re
import subprocess
from dataclasses import dataclass, field

LEVELS = ("pure", "warp", "gpu", "window", "present", "desktop")


@dataclass
class Case:
    id: str
    program: str
    name: str
    tags: frozenset
    title: str = ""
    timeout: float = 0
    source: str = ""
    level: str = field(init=False)

    def __post_init__(self):
        levels = [t for t in self.tags if t in LEVELS]
        if len(levels) != 1:
            raise SystemExit("用例 %s 必须且只能有一个层级标签 %s，现在是 %s" % (self.id, "/".join(LEVELS), sorted(self.tags)))
        self.level = levels[0]
        self.title = self.title or self.name


# ---- 不用 Catch2 的两套测试：各自已有命令行开关，这里只登记。 ----
# 每行：名字、参数、标签、说明。
MODELER = """
contact | | gpu draw3 | 触点输入、橡皮、尾段与渲染全套
local-tail | --local-tail-integration-only | pure draw3 | 局部尾段收尾
save-lifetime | --save-snapshot-lifetime-only | pure uink | 保存快照的内存生命周期
desktop-snapshots | --desktop-ink-snapshots-only | pure uink | 桌面墨迹快照
uink-file | --uink-file-only | pure uink | UInk 文件编解码与存储
paged-store | --paged-ink-store-only | pure uink ppt | 分页墨迹存储
presentation-pages | --presentation-pages-only | pure uink ppt | 放映页序
shape-core | --shape-core-only | pure shape | 形状核心
laser-incremental | --laser-incremental-only | gpu draw3 | 激光增量覆盖
thin-stroke | --thin-gpu-tests-only | gpu draw3 | 细笔迹渲染
drawing-perf | --drawing-perf | gpu bench draw3 | 绘制性能
"""
PPTCOM = """
contract | | pure ppt | 描述符所有权与会话合同（C#）
"""


class Program:
    """一个测试程序。子类决定怎样列出用例、怎样组成命令行。"""

    batch = False  # 是否能在一个进程里跑多个用例，并逐个报告进度

    def __init__(self, name, executable, build):
        self.name, self.executable, self.build = name, executable, build

    def cases(self):
        raise NotImplementedError

    def command(self, cases, folder):
        raise NotImplementedError

    def reproduce(self, case):
        return "python Tests/run.py %s" % case.id


class SwitchProgram(Program):
    """用命令行开关区分用例的旧程序；每个用例单独占一个进程。"""

    def __init__(self, name, executable, build, table, source):
        super().__init__(name, executable, build)
        self.table, self.source = table, source

    def cases(self):
        result = []
        for line in self.table.strip().splitlines():
            name, argument, tags, title = [part.strip() for part in line.split("|")]
            result.append(Case(self.name + "/" + name, self.name, argument, frozenset(tags.split()), title, source=self.source))
        return result

    def command(self, cases, folder):
        return [self.executable] + cases[0].name.split()


class CatchProgram(Program):
    """Tests/<领域>/ 编出的程序：--list-cases 输出逐行 JSON，--cases 按文件运行一批，并逐个报告进度。"""

    batch = True

    def cases(self):
        output = subprocess.run([self.executable, "--list-cases"], capture_output=True, encoding="utf-8", errors="replace",
                                timeout=60, creationflags=0x08000000)
        if output.returncode:
            raise SystemExit("无法列出 %s 的用例：\n%s" % (self.name, (output.stdout + output.stderr)[-2000:]))
        result = []
        for item in map(json.loads, filter(None, output.stdout.splitlines())):
            tags = item["tags"].split()
            limit = next((float(t[8:]) for t in tags if t.startswith("timeout:")), 0)
            result.append(Case(self.name + "/" + item["name"], self.name, item["name"], frozenset(tags), timeout=limit, source=item["file"]))
        return result

    def command(self, cases, folder):
        path = os.path.join(folder, "cases.txt")
        with open(path, "w", encoding="utf-8", newline="\n") as stream:
            stream.write("".join(case.name + "\n" for case in cases))
        return [self.executable, "--cases", path]

    def reproduce(self, case):
        return 'python Tests/run.py "%s"' % case.id


ASAN_ARM64 = ("draw3", "ppt", "setting", "ui3")


def programs(root, platform, config, flavor=""):
    """每个含同名工程的 Tests 子目录就是一个测试程序，新增领域不用改这里。"""
    result = []
    for name in sorted(os.listdir(os.path.join(root, "Tests"))):
        if os.path.exists(os.path.join(root, "Tests", name, name + ".vcxproj")):
            result.append(CatchProgram(name, os.path.join(root, "Build", platform, config + flavor, "Tests", name + ".exe"), name))
    if flavor == "Asan" and platform == "ARM64":
        # ARM64 的内存检查只能用更新的工具集，应用层与配置模块的写法还不能在它上面编译。
        result = [p for p in result if p.name in ASAN_ARM64]
    if flavor:
        return result  # 两个独立工程不参与这两种构建
    binaries = os.path.join(root, "Build", platform, config, "Tests")
    result.append(SwitchProgram("modeler", os.path.join(binaries, "modeler", "inkStrokeModelerTestTests.exe"), "modeler", MODELER,
                                "inkStrokeModelerTestTests/contact_input_tests.cpp"))
    result.append(SwitchProgram("pptcom", os.path.join(root, "PptCOM.Tests", "bin", "Release", "PptCOM.Tests.exe"), "pptcom", PPTCOM, "PptCOM.Tests/Program.cs"))
    return result


def select(cases, words):
    """按名字或标签筛选：每个词都要匹配编号、标题或标签；逗号表示任选其一；完整编号优先；开头加 ~ 表示排除。"""
    if not words:
        return list(cases)
    exact = [c for c in cases if c.id in words]
    if exact and len(exact) == len(words):
        return exact

    def hit(case, word):
        text = (case.id + " " + case.title).lower()
        tag = word.strip("[]")
        return tag in case.tags if word.startswith("[") else (word in case.tags or word in text)

    result = []
    for case in cases:
        if all(any(hit(case, part) for part in word.lower().split(",") if part) if not word.startswith("~")
               else not hit(case, word[1:].lower()) for word in words):
            result.append(case)
    return result
