"""构建与新旧核对：运行前确认测试程序由当前源码生成，避免用旧程序得出结论。"""
import contextlib
import hashlib
import json
import os
import shutil
import subprocess
import threading
import time

from . import win32

SOURCES = (".cpp", ".cppm", ".h", ".hpp", ".inl", ".c", ".rc", ".hlsl", ".hlsli", ".vcxproj", ".props", ".targets",
           ".jsonc", ".json", ".cs", ".csproj", ".manifest", ".ttf", ".png", ".svg", ".ico", ".sln", ".dll", ".tlb",
           ".def", ".inc", ".cc", ".cur", ".lib", ".exe", ".proj")
SKIPPED = {"cache", "build", "bin", "obj", ".vs", "vcpkg", "visual", "runner"}
BUNDLED = os.path.join("src", "plugin", "builtin") + os.sep  # 内置插件的 bin 是随仓库提供、嵌入资源的成品，不是构建输出


def _files(root, names):
    """列出参与构建的文件；仓库自带的第三方源码（additional）同样编进程序，一并核对。"""
    for name in names:
        base = os.path.join(root, name)
        if os.path.isfile(base):
            yield base
            continue
        stack = [base]
        while stack:
            folder = stack.pop()
            try:
                entries = list(os.scandir(folder))
            except OSError:
                continue
            for entry in entries:
                if entry.is_dir(follow_symlinks=False):
                    if entry.name.lower() not in SKIPPED or BUNDLED in entry.path:
                        stack.append(entry.path)
                elif entry.name.lower().endswith(SOURCES):
                    yield entry.path


def fingerprint(root, names):
    digest = hashlib.sha1()
    for path in sorted(_files(root, names)):
        status = os.stat(path)
        digest.update(("%s|%d|%d\n" % (os.path.relpath(path, root), status.st_size, status.st_mtime_ns)).encode("utf-8"))
    return digest.hexdigest()


def msbuild_path():
    where = os.path.join(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"), "Microsoft Visual Studio", "Installer", "vswhere.exe")
    root = subprocess.run([where, "-latest", "-prerelease", "-property", "installationPath"], capture_output=True, text=True).stdout.strip()
    import platform
    order = ("arm64", "amd64", "") if platform.machine().upper() == "ARM64" else ("amd64", "")
    for folder in order:
        path = os.path.join(root, "MSBuild", "Current", "Bin", folder, "MSBuild.exe")
        if os.path.exists(path):
            return path
    raise SystemExit("找不到 MSBuild。需要安装 Visual Studio 与 C++ 桌面开发工作负载。")


def _environment():
    """合并 Path 与 PATH：两者并存时 MSBuild 的部分任务会报重复键。"""
    environment = {}
    for key, value in os.environ.items():
        environment["Path" if key.upper() == "PATH" else key] = value
    environment["MSBUILDDISABLENODEREUSE"] = "1"
    return environment


def compile_jobs():
    """编译进程数按可用内存估算，每个约 700 MB，避免把机器拖死。"""
    available, _ = win32.memory()
    return max(2, min(os.cpu_count() or 4, 8, int(available / 700)))


def first_errors(log, limit=8):
    found = []
    with open(log, encoding="utf-8", errors="replace") as stream:
        for line in stream:
            if ": error " in line or ": fatal error " in line or " error MSB" in line:
                text = line.strip()
                if text not in found:
                    found.append(text)
                if len(found) >= limit:
                    break
    return found


def run(root, programs, platform, config, log, echo, product=False, flavor=""):
    """构建若干测试程序（以及可选的主程序）；返回（成功与否，秒数）。"""
    started = time.time()
    names = list(programs) + (["Inkeys.exe"] if product else [])
    echo("构建 %s（%s|%s）…" % ("、".join(names), config, platform))
    command = [msbuild_path(), os.path.join(root, "Tests", "All.proj"), "/p:Programs=" + "+".join(programs), "/p:WithProduct=" + str(product).lower(),
               "/p:InkeysAsan=" + str(flavor == "Asan").lower(), "/p:InkeysCoverage=" + str(flavor == "Coverage").lower(),
               *(["/p:VCToolsVersion=" + toolset_version(platform.lower()), "/p:CheckMSVCComponents=false"] if flavor == "Asan" else []),
               "/p:Configuration=" + config, "/p:Platform=" + platform, "/m:4", "/p:UseMultiToolTask=true",
               "/p:EnforceProcessCountAcrossBuilds=true", "/p:MultiProcMaxCount=%d" % compile_jobs(), "/nologo", "/v:minimal", "/clp:Summary"]
    with open(log, "w", encoding="utf-8", buffering=1) as stream:
        process = subprocess.Popen(command, cwd=root, env=_environment(), stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                   text=True, encoding="utf-8", errors="replace", creationflags=0x08000000)
        for line in process.stdout:
            stream.write(line)
        return process.wait() == 0, time.time() - started


def toolset_bin(root_name="arm64"):
    """带 AddressSanitizer 运行库的工具集 bin 目录。优先项目使用的 v143（14.3x、14.4x），它没有时才用更新的。"""
    base = os.path.join(msbuild_path().split("\\MSBuild\\")[0], "VC", "Tools", "MSVC")
    host = "Hostarm64" if root_name == "arm64" else "Hostx64"
    for version in sorted(os.listdir(base), key=lambda v: (v.startswith(("14.3", "14.4")), v), reverse=True):
        folder = os.path.join(base, version, "bin", host, root_name)
        if os.path.isdir(folder) and any(n.startswith("clang_rt.asan_dynamic") and n.endswith(".dll") for n in os.listdir(folder)):
            return folder
    return ""


def toolset_version(platform):
    """项目固定的 v143 工具集在 ARM64 上不认识 /fsanitize=address，只给一条警告就忽略；内存检查改用带运行库的那一版工具。
    x64 上 v143 自带支持，不需要更换。"""
    folder = toolset_bin(platform)
    if not folder:
        raise SystemExit("没有安装支持 %s 内存检查的 MSVC 工具集，无法使用 --asan。" % platform)
    return folder.split(os.sep + "bin" + os.sep)[0].rsplit(os.sep, 1)[1]


def place_runtime(platform, folder):
    """把内存检查的运行库放到程序旁边；列用例、子进程和正式运行都用得到。"""
    source = toolset_bin(platform)
    for name in os.listdir(source):
        if name.startswith("clang_rt.asan_dynamic") and name.endswith(".dll"):
            target = os.path.join(folder, name)
            if not os.path.exists(target) or os.path.getmtime(target) != os.path.getmtime(os.path.join(source, name)):
                shutil.copy2(os.path.join(source, name), target)


def checks_memory(executable):
    """程序是否真的带上了内存检查；没有的话，运行结果不能说明任何内存问题。"""
    try:
        with open(executable, "rb") as stream:
            return b"clang_rt.asan" in stream.read()
    except OSError:
        return False


def read_stamp(path):
    try:
        with open(path, encoding="utf-8") as stream:
            return json.load(stream)
    except (OSError, ValueError):
        return {}


def write_stamp(path, data, indent=1):
    """整体替换。几次运行可能同时写同一个文件：临时文件各用各的，目标正被别人读写时稍等再换。"""
    own = "%s.%d-%d" % (path, os.getpid(), threading.get_ident())
    try:
        with open(own, "w", encoding="utf-8") as stream:
            json.dump(data, stream, ensure_ascii=False, indent=indent)
        for left in range(100, -1, -1):
            try:
                return os.replace(own, path)
            except PermissionError:
                if not left:
                    raise
                time.sleep(0.02)
    finally:
        with contextlib.suppress(OSError):  # 换成功后已不存在；失败时不留下半成品
            os.remove(own)
