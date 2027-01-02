"""测试工程的文件列表：VS 只显示逐个列出的条目，不支持通配符。

新增、删除测试文件时不用手工改工程：运行器在新建测试和每次构建前调用 sync 对齐列表。
"""
import glob
import os
import re
import subprocess

LABEL = '<ItemGroup Label="TestFiles">'
ANCHOR = r'  <Import Project="..\Tests.targets" />'
ENTRY = re.compile(r'^[ \t]*<(ClCompile Include="[^"$]+\.test\.cpp"|ClInclude Include="[^"$]+") />\n', re.M)
HEADERS = (".h", ".hpp", ".inl")


def _entries(folder):
    found = []
    for parent, _, names in os.walk(folder):
        for name in names:
            path = os.path.relpath(os.path.join(parent, name), folder).replace("/", "\\")
            if name.endswith(".test.cpp"):
                found.append('ClCompile Include="%s"' % path)
            elif name.endswith(HEADERS):
                found.append('ClInclude Include="%s"' % path)
    return sorted(found, key=str.lower)


def _update(text, entries):
    """返回对齐后的内容；列表已经一致时原样返回，不因顺序不同改写文件。"""
    if sorted(ENTRY.findall(text), key=str.lower) == entries:
        return text
    text = re.sub(r'  <ItemGroup[^>\n]*>\n  </ItemGroup>\n', "", ENTRY.sub("", text))
    if not entries:
        return text
    if ANCHOR not in text:
        raise SystemExit("测试工程缺少 Tests.targets 的导入，无法登记测试文件。")
    return text.replace(ANCHOR, "  %s\n%s  </ItemGroup>\n%s" % (LABEL, "".join("    <%s />\n" % e for e in entries), ANCHOR), 1)


def sync(root):
    """让每个测试工程列出本目录的全部测试与头文件；返回改动过的工程。"""
    changed = []
    for path in sorted(glob.glob(os.path.join(root, "Tests", "*", "*.vcxproj"))):
        with open(path, "rb") as stream:
            raw = stream.read()
        text = raw.decode("utf-8")
        plain = text.replace("\r\n", "\n")
        updated = _update(plain, _entries(os.path.dirname(path)))
        if updated != plain:
            with open(path, "wb") as stream:
                stream.write((updated.replace("\n", "\r\n") if "\r\n" in text else updated).encode("utf-8"))
            changed.append(os.path.relpath(path, root))
    return changed


def only_lists(root, name, base):
    """这个工程相对 base 是否只增减了文件列表。列表不影响其他用例，不必因此退回全量。"""
    if not re.fullmatch(r"Tests/[^/]+/[^/]+\.vcxproj", name):
        return False
    old = subprocess.run(["git", "show", "%s:%s" % (base, name)], cwd=root, capture_output=True, encoding="utf-8", errors="replace", creationflags=0x08000000)
    try:
        with open(os.path.join(root, name), encoding="utf-8") as stream:
            new = stream.read()
    except OSError:
        return False
    return old.returncode == 0 and _update(old.stdout.replace("\r\n", "\n"), []) == _update(new, [])
