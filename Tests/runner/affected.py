"""受影响分析：用编译器输出的依赖数据和 git 改动，找出需要重跑的用例。

依赖图的边：
  源文件 → 它包含的头文件
  源文件 → 它导入的模块的接口文件
  模块接口 → 同名模块的实现文件（测试链接到的就是这些实现）
  头文件 → 同目录同名的 .cpp（传统的头文件加实现）
无法判断的改动一律退回全量，宁可多跑，不漏跑。
"""
import json
import os
import re
import subprocess

from . import build, coverage, projects

FULL = (".vcxproj", ".props", ".targets", ".sln", "vcpkg.json")
DOCUMENTS = (".md", ".txt", ".yml", ".yaml", ".filters", ".gitignore", ".gitattributes", ".html", ".py", ".ps1", ".jsonl")
RESOURCES = (".rc", ".hlsl", ".hlsli", ".jsonc", ".ttf", ".png", ".svg", ".ico", ".cur", ".cso", ".dll", ".manifest")
SCENARIOS = tuple(os.path.join("tests", name) + os.sep for name in ("app", "launch"))  # 链接应用层的场景测试
IMPLEMENTATION = re.compile(r"^\s*module\s+([\w.]+)(?::[\w.]+)?\s*;", re.M)
MODULE = re.compile(r"^\s*export\s+module\s+([\w.:]+)\s*;", re.M)
IMPORT = re.compile(r"^\s*(?:export\s+)?import\s+([\w.:]+)\s*;", re.M)
INCLUDE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.M)


def git(root, *arguments):
    result = subprocess.run(["git", *arguments], cwd=root, capture_output=True, encoding="utf-8", errors="replace", creationflags=0x08000000)
    return [line for line in result.stdout.split("\0") if line] if result.returncode == 0 else []


def changed_files(root, since=None):
    """返回（改动的文件，说明）。默认取未提交的改动；工作区干净时取最近一次提交。"""
    untracked = git(root, "ls-files", "--others", "--exclude-standard", "-z")
    if since:
        return _relevant(root, set(git(root, "diff", "--name-only", "-z", since) + untracked), since), "相对 %s 的改动" % since
    changed = set(git(root, "diff", "--name-only", "-z", "HEAD") + untracked)
    if any(not name.startswith(".trellis/") for name in changed):
        return _relevant(root, changed, "HEAD"), "未提交的改动"
    return _relevant(root, set(git(root, "diff", "--name-only", "-z", "HEAD~1")), "HEAD~1"), "最近一次提交"


def _relevant(root, changed, base):
    """去掉只增减了测试文件列表的工程：增减的文件本身也在改动里，会单独分析。"""
    return sorted(name for name in changed if not projects.only_lists(root, name, base))


class Graph:
    """以源码文本为主建图，再并入编译器输出的包含关系；从未编译过的新文件也能分析。"""

    ROOTS = ("Inkeys", "Tests", os.path.join("inkStrokeModelerTest", "draw3"), "inkStrokeModelerTestTests")
    SKIPPED = {"cache", "build", "additional", "bin", "obj", "src", "catch2", "visual", "runner", ".vs", "vcpkg"}
    INCLUDE_ROOTS = ("", "inkeys", os.path.join("inkeys", "additional"), os.path.join("inkeys", "additional", "imgui"), "tests")

    def __init__(self, root, caches=()):
        self.root = os.path.normcase(os.path.abspath(root))
        self.edges, self.interfaces, self.implementations = {}, {}, {}
        # 每个文件的解析结果按大小和修改时间缓存，日常分析不必重读全部源码。
        store = os.path.join(root, "Build", "Tests", "graph.json")
        try:
            with open(store, encoding="utf-8") as stream:
                cached = json.load(stream)
        except (OSError, ValueError):
            cached = {}
        parsed, fresh = {}, False
        for base in self.ROOTS:
            for folder, folders, names in os.walk(os.path.join(root, base)):
                folders[:] = [f for f in folders if f.lower() not in self.SKIPPED]
                for name in names:
                    if name.lower().endswith((".cpp", ".cppm", ".h", ".hpp", ".inl", ".c", ".def")):
                        path = os.path.join(folder, name)
                        source, status = self.key(os.path.abspath(path)), os.stat(path)
                        stamp = [status.st_size, status.st_mtime_ns]
                        entry = cached.get(source)
                        if not entry or entry["stamp"] != stamp:
                            entry, fresh = dict(self._parse(path), stamp=stamp), True
                        parsed[source] = entry
        if fresh or len(parsed) != len(cached):
            os.makedirs(os.path.dirname(store), exist_ok=True)
            build.write_stamp(store, parsed, None)
        texts = parsed
        for source, entry in parsed.items():
            if entry["exports"]:
                self.interfaces[entry["exports"]] = source
            elif entry["implements"] and source.endswith(".cpp"):
                self.implementations.setdefault(entry["implements"], set()).add(source)
        for source, entry in parsed.items():
            links = self.edges[source] = set()
            for name in entry["includes"]:
                for base in (os.path.dirname(source), *self.INCLUDE_ROOTS):
                    candidate = self.key(os.path.join(base, name))
                    if candidate in texts:
                        links.add(candidate)
                        break
            exported = entry["exports"]
            owner = (exported or entry["implements"]).split(":")[0]
            for module in entry["imports"]:
                target = self.interfaces.get(owner + module if module.startswith(":") else module)
                if target:
                    links.add(target)
            if not exported and owner in self.interfaces:
                links.add(self.interfaces[owner])
        for module, source in self.interfaces.items():
            self.edges[source] |= self.implementations.get(module, set())
        # 传统的头文件加实现：用到头文件的测试会链接到同名 .cpp。
        for source in texts:
            stem, extension = os.path.splitext(source)
            if extension == ".cpp":
                for header in (stem + ".h", stem + ".hpp"):
                    if header in self.edges:
                        self.edges[header].add(source)
        for folder in caches:
            self._merge(folder)

    @staticmethod
    def _parse(path):
        with open(path, encoding="utf-8-sig", errors="replace") as stream:
            text = stream.read()
        exported, owner = MODULE.search(text), IMPLEMENTATION.search(text)
        return {"exports": exported.group(1) if exported else "", "implements": owner.group(1) if owner and not exported else "",
                "imports": sorted(set(IMPORT.findall(text))), "includes": sorted(set(INCLUDE.findall(text)))}

    def compiled_by(self, project):
        """某个工程编译的源文件；基础层测试不链接应用层，分析时要把应用层排除。"""
        base = os.path.dirname(project)
        try:
            with open(os.path.join(self.root, project), encoding="utf-8-sig") as stream:
                names = re.findall(r'<ClCompile Include="([^"]+)"', stream.read())
        except OSError:
            return set()
        return {self.key(os.path.join(base, name)) for name in names} - {None}

    def key(self, path):
        """统一成仓库内的小写相对路径；仓库外的文件返回 None。"""
        path = os.path.normcase(os.path.normpath(os.path.join(self.root, path)))
        return path[len(self.root) + 1:] if path.startswith(self.root + os.sep) else None

    def _merge(self, folder):
        try:
            names = [n for n in os.listdir(folder) if n.endswith((".cpp.json", ".cppm.json"))]
        except OSError:
            return
        for name in names:
            try:
                with open(os.path.join(folder, name), encoding="utf-8-sig") as stream:
                    data = json.load(stream)["Data"]
            except (OSError, ValueError, KeyError):
                continue
            source = self.key(data["Source"])
            if source in self.edges:
                self.edges[source] |= {self.key(path) for path in data.get("Includes", [])} - {None}

    def closure(self, source, excluded=frozenset()):
        seen, stack = set(), [source]
        while stack:
            current = stack.pop()
            if current not in seen and current not in excluded:
                seen.add(current)
                stack.extend(self.edges.get(current, ()))
        return seen


def classify(root, graph, changed):
    """把改动分成源码与资源；返回（源码, 资源, 必须退回全量的原因）。"""
    sources, resources, reasons = set(), set(), []
    for name in changed:
        lower = name.lower()
        if lower.startswith("tests/visual/"):
            resources.add("*visual")
            continue
        # 测试目录里的数据文件（例如轨迹基准 .txt）是断言的依据，不能按说明文档跳过。
        if lower.startswith(("tests/", "inkstrokemodelertesttests/", "pptcom.tests/")) and not lower.startswith(("tests/runner/", "tests/run.py", "tests/coverage-map.json")) \
                and not lower.endswith((".md", ".filters", ".cs", ".csproj")) and graph.key(name) not in graph.edges:
            reasons.append("测试数据 %s 有改动" % name)
            continue
        if lower.startswith((".trellis/", ".github/", "scripts/", "githubres/", "tests/runner/", "tests/run.py")) or lower.endswith(DOCUMENTS):
            continue
        if lower.startswith("pptcom") and lower.endswith((".cs", ".csproj", ".config", ".resx")):
            continue  # 由 affected_tests 按目录处理
        if lower.endswith(FULL):
            reasons.append("工程文件 %s 有改动" % name)
        elif lower.startswith(("tests/support/", "tests/catch2/", "inkeys/additional/")):
            reasons.append("%s 有改动，几乎所有用例都依赖它" % name)
        elif not os.path.exists(os.path.join(root, name)):
            reasons.append("%s 已删除或移动" % name)
        elif lower.endswith(RESOURCES):
            resources.add(graph.key(name))
        elif graph.key(name) in graph.edges:
            sources.add(graph.key(name))
        elif lower.startswith(("inkeys/", "tests/", "pptcom", "inkstrokemodeler")):
            reasons.append("无法判断 %s 影响哪些用例" % name)
    return sources, resources, reasons


# 命名空间一级、对外可见、带初值的变量。const、constexpr 与 static 默认只在本文件可见，不算。
GLOBAL = re.compile(r"^\s*(?!.*\b(?:const|constexpr|static|using|namespace|enum|struct|class|union|template|typedef|return|friend|public|private|protected)\b)"
                    r"[\w:<>,*&\s]*[\w>*&]\s+[\w:]+(?:\[[^\]]*\])*\s*(?:=|\{|;)")


def _head(rows, line):
    """这一行所属声明的第一行。"""
    at = line - 1
    while at > 0:
        above = rows[at - 1].strip()
        if not above or above.endswith((";", "}")) or re.match(r"(?:export\s+|inline\s+)*namespace\b", above) \
                or above == "{" and at > 1 and re.match(r"(?:export\s+|inline\s+)*namespace\b", rows[at - 2].strip()):
            break
        at -= 1
    return rows[at]


def _declared_elsewhere(root, head):
    """头文件或接口里用 extern 声明过的常量，定义处可以不写 extern，但别处同样看得到。"""
    constant = re.match(r"\s*(?:inline\s+)?(?:constexpr|const)\b[^=({;]*?([A-Za-z_]\w*)\s*(?:\[[^\]]*\]\s*)*(?:=|\{|\(|;|$)", head)
    return bool(constant) and subprocess.run(["git", "grep", "-qE", r"extern[^;(]*[^A-Za-z0-9_]%s[^A-Za-z0-9_]" % constant[1], "--", "*.h", "*.hpp", "*.cppm", "*.cpp", "*.inl"],
                                             cwd=root, capture_output=True, creationflags=0x08000000).returncode == 0


def structure(text):
    """返回（落在普通函数体内的行号, 去掉注释与字符串后的各行, 预处理指令所在的行号）。
    constexpr 函数可能在编译期就算完，不计入；拿不准的也不计入。"""
    # 先把注释、字符串抹成空格，只留结构；换行保留，行号不变。
    blank = lambda m: re.sub(r"[^\n]", " ", m.group(0))
    text = re.sub(r'R"([^(\s]*)\(.*?\)\1"|//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])+\'', blank, text, flags=re.S)
    directives = {text.count("\n", 0, m.start()) + 1 + i for m in re.finditer(r"^[ \t]*#(?:[^\n]*\\\n)*[^\n]*", text, re.M) for i in range(m.group(0).count("\n") + 1)}
    text = re.sub(r"^[ \t]*#(?:[^\n]*\\\n)*[^\n]*", blank, text, flags=re.M)
    lines, outside, stack, header, line, inside = set(), set(), [], "", 1, 0
    for character in text:
        if character == "{":
            plain = header.split("(")[0]
            function = not inside and ")" in header and header.count("(") == header.count(")") and "=" not in plain and not re.search(r"\b(constexpr|consteval|namespace|class|struct|enum|union|concept|requires)\b", plain)
            stack.append(function)
            inside += function
            header = ""
        elif character == "}":
            if stack:
                inside -= stack.pop()
            header = ""
        elif character == ";" and not inside:
            header = ""
        else:
            header += character
        if character == "\n":
            line += 1
        elif not character.isspace():
            (lines if inside else outside).add(line)
    return lines - outside, text.splitlines(), directives


class Narrowing:
    """用覆盖率对照表进一步收窄：依赖关系选中的用例里，只留下真正执行过改动代码的。

    产品场景测试在依赖关系上几乎触及全部源码，不收窄就等于每次都跑全量。只有能确定影响限于“执行到这些代码的用例”时才收窄：
    判断规则见 _local。常量、类型、声明、对外可见的全局变量改动会影响没有执行该文件的代码，不收窄。
    对照表里没有的用例和源文件也不收窄。
    """

    def __init__(self, root, closures, sources, names, since):
        self.root, self.closures, self.table = root, closures, coverage.load(root)
        coded = set(self.table["files"]) if self.table else set()
        self.precise = {s for s in sources & coded if self._local(root, names[s], since or "HEAD", s.endswith(".cpp"))}
        self.vague = sources - self.precise
        # 依赖关系上有用例能到达，但实测没有任何用例执行过其中的代码。
        # 采集时没有通过的用例没有记录，它们所在程序能到达的文件不下这个结论。
        unknown = {os.path.join("tests", case.split("/", 1)[0], "") for case in self.table["incomplete"]} if self.table else set()
        reachable = set().union(*(c for s, c in closures.items() if s.startswith(tuple(unknown)))) if unknown else set()
        self.unexecuted = {s for s in (sources & coded) - reachable if not any(s in used for used in self.table["cases"].values())}

    @staticmethod
    def _local(root, name, since, implementation):
        """改动是否只影响执行到这个文件的用例。接口与头文件要求每一处都在函数体内；实现文件里函数体外的内容别处看不到，
        只有对外可见的全局变量除外。"""
        diff = subprocess.run(["git", "diff", "-U0", since, "--", name], cwd=root, capture_output=True, encoding="utf-8", errors="replace", creationflags=0x08000000).stdout
        old = subprocess.run(["git", "show", "%s:%s" % (since, name)], cwd=root, capture_output=True, encoding="utf-8", errors="replace", creationflags=0x08000000).stdout
        hunks = re.findall(r"^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@", diff, re.M)
        if not hunks:
            return False
        with open(os.path.join(root, name), encoding="utf-8-sig", errors="replace") as stream:
            new = stream.read()
        for text, start, count in ((old, 0, 1), (new, 2, 3)):
            body, rows, directives = structure(text)
            includes = {i + 1 for i, row in enumerate(text.splitlines()) if INCLUDE.match(row) or re.match(r"\s*#\s*include\s*<", row)}
            for hunk in hunks:
                first = int(hunk[start])
                for line in range(first, first + int(hunk[count] or 1)):
                    # 宏会改变别处代码的含义；只有实现文件自己增减 #include 才算局部改动。
                    if line in directives and not (implementation and line in includes):
                        return False
                    content = rows[line - 1] if 0 < line <= len(rows) else ""
                    if content.strip() and line not in body:
                        # 多行初始化表里只改了中间一行时，要看整条声明的开头才知道别处能不能看到它。
                        if not implementation or any(re.match(r"\s*extern\b", h) or GLOBAL.match(h) or _declared_elsewhere(root, h) for h in {content, _head(rows, line)}):
                            return False
        return True

    def keeps(self, case, source):
        executed = self.table and self.table["cases"].get(case)
        if executed is None:
            return True
        return bool(executed & self.precise or self.closures.get(source, frozenset()) & self.vague)

    def _complete(self, sources):
        """对照表生成之后，这些测试文件有没有增删改过。改过就可能有表里没有的用例，不能整个程序都不看。"""
        recorded = self.table["tests"]
        prefix = {os.path.dirname(s) + os.sep for s in sources}
        return bool(recorded) and all(recorded.get(s) == coverage.content(os.path.join(self.root, s)) for s in sources) \
            and all(s in sources for s in recorded if os.path.dirname(s) + os.sep in prefix)

    def programs(self, wanted):
        """去掉整个程序都不必构建和运行的。只有对照表覆盖了该程序现有的全部测试文件时才能这样做。"""
        if not self.table:
            return wanted
        sources = {}
        for source in self.closures:
            sources.setdefault(source.split(os.sep)[1] if source.startswith("tests" + os.sep) else "", []).append(source)
        kept = set()
        for name in wanted:
            cases = [case for case in self.table["cases"] if case.startswith(name + "/")]
            if not cases or not self._complete(sources.get(name, ())) or any(self.closures[s] & self.vague for s in sources.get(name, ())) or any(self.table["cases"][case] & self.precise for case in cases):
                kept.add(name)
        return kept


def affected_tests(root, caches, changed, since=None):
    """返回（受影响的测试源文件或 None 表示全量, 原因, 没有任何用例触及或执行过的源文件, 收窄规则）。"""
    graph = Graph(root, caches)
    sources, resources, reasons = classify(root, graph, changed)
    if reasons:
        return None, reasons, [], None
    modeler = os.path.join("inkstrokemodelertesttests", "")
    tests = [name for name in graph.edges if name.endswith(".test.cpp") or name.startswith(modeler) and name.endswith("_tests.cpp")]
    upper = graph.compiled_by(os.path.join("Inkeys", "InkeysApp.vcxproj"))
    closures = {name: graph.closure(name, frozenset() if name.startswith(SCENARIOS) else upper) for name in tests}
    selected = {name for name, closure in closures.items() if closure & sources}
    # 笔迹模型测试是一个程序，任何一个文件受影响都整体运行；C# 源码不在依赖图里，按目录判断。
    if any(name.startswith(modeler) for name in selected):
        selected.add(os.path.join(modeler, "contact_input_tests.cpp"))
    if any(name.lower().startswith("pptcom") and name.lower().endswith((".cs", ".csproj")) for name in changed):
        selected.add(os.path.join("pptcom.tests", "program.cs"))
    if resources - {"*visual"}:
        # 资源编进程序本身，看不出哪个用例会读到，由调用方改为运行带资源的几个程序的全部用例。
        selected.add("*resource")
    if "*visual" in resources:
        selected.add("*visual")
    known = set().union(*closures.values()) if closures else set()
    narrowing = Narrowing(root, closures, sources, {graph.key(name): name for name in changed}, since)
    return selected, [], sorted((sources - known) | narrowing.unexecuted), narrowing
