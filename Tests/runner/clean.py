"""产物清理：按任务把不再使用的测试数据移到回收站，并列出清单。只移动，不永久删除。"""
import ctypes as C
import ctypes.wintypes as W
import glob
import json
import os
import re
import tempfile
import time
import winreg

from . import store, win32

KEEP_RUNS = 15
KEEP_MEGABYTES = 1500


class FileOperation(C.Structure):
    _fields_ = [("window", W.HWND), ("function", W.UINT), ("source", W.LPCWSTR), ("target", W.LPCWSTR), ("flags", W.WORD),
                ("aborted", W.BOOL), ("mappings", C.c_void_p), ("title", W.LPCWSTR)]


def size_of(path):
    """返回（字节数, 文件数）。不跟随目录联接，避免把链接指向的仓库算进来。"""
    if os.path.isfile(path):
        return os.path.getsize(path), 1
    total = count = 0
    stack = [path]
    while stack:
        try:
            entries = list(os.scandir(stack.pop()))
        except OSError:
            continue
        for entry in entries:
            if entry.is_symlink() or entry.is_junction():
                continue
            if entry.is_dir():
                stack.append(entry.path)
            else:
                try:
                    total += entry.stat().st_size
                    count += 1
                except OSError:
                    pass
    return total, count


def bin_capacity(path):
    """该卷回收站的容量（MB）；设置成直接删除时返回 0，读不到时返回 None。"""
    volume = C.create_unicode_buffer(64)
    drive = os.path.splitdrive(os.path.abspath(path))[0] + "\\"
    if not win32.k.GetVolumeNameForVolumeMountPointW(drive, volume, 64):
        return None
    identifier = volume.value[volume.value.find("{"):volume.value.find("}") + 1]
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r"Software\Microsoft\Windows\CurrentVersion\Explorer\BitBucket\Volume\%s" % identifier) as key:
            if winreg.QueryValueEx(key, "NukeOnDelete")[0]:
                return 0
            return winreg.QueryValueEx(key, "MaxCapacity")[0]
    except OSError:
        return None


def _linked(path):
    """路径自身或任何一级上级是联接、符号链接时返回那一级；清理绝不经过它们。"""
    path = os.path.abspath(path)
    while True:
        try:
            if os.lstat(path).st_file_attributes & 0x400:
                return path
        except OSError:
            pass
        parent = os.path.dirname(path)
        if parent == path:
            return ""
        path = parent


def _in_bin(path, since):
    """回收站里是否有这次放进去的记录。$I 文件记着原路径。"""
    drive = os.path.splitdrive(path)[0]
    for record in glob.glob(drive + r"\$Recycle.Bin\S-*\$I*"):
        try:
            if os.path.getmtime(record) < since - 5:
                continue
            with open(record, "rb") as stream:
                data = stream.read()
        except OSError:
            continue
        origin = (data[28:] if data[:1] == b"\x02" else data[24:]).decode("utf-16-le", "replace").split("\0")[0]
        if os.path.normcase(origin) == os.path.normcase(path):
            return True
    return False


def recycle(path):
    """移到回收站；返回空字符串表示成功，否则是没有移动的原因。任何一点无法确认都不动。"""
    path = os.path.abspath(path)
    if not os.path.exists(path):
        return "已不存在"
    link = _linked(path)
    if link:
        return "路径经过联接 %s，不处理" % link
    if win32.k.GetDriveTypeW(os.path.splitdrive(path)[0] + "\\") != 3:
        return "不在本机固定磁盘上，移动会变成永久删除"
    capacity, size = bin_capacity(path), size_of(path)[0] / 1048576
    # 放不进回收站的内容会被系统直接永久删除，这种情况只报告。
    if capacity is None:
        return "读不到该磁盘的回收站设置，无法确认能否恢复"
    if capacity == 0:
        return "该磁盘的回收站设置为直接永久删除"
    if size > capacity * 0.9:
        return "大小 %d MB 超过回收站容量 %d MB，移动会变成永久删除" % (size, capacity)
    operation = FileOperation(None, 3, path + "\0", None, 0x40 | 0x10 | 0x4 | 0x400, False, None, None)
    started = time.time()
    code = C.WinDLL("shell32").SHFileOperationW(C.byref(operation))
    if code or operation.aborted or os.path.exists(path):
        return "移动失败，代码 0x%X（可能正被占用）" % code
    if not _in_bin(path, started):
        raise RuntimeError("%s 已从原处消失，但在回收站里找不到记录。已停止清理，请先检查回收站设置。" % path)
    return ""


def runs_on_disk(root):
    base = os.path.join(root, "Build", "Tests")
    return [os.path.join(base, n) for n in sorted(os.listdir(base)) if re.fullmatch(r"\d{4}-\d{6}-[0-9a-f]{4}", n)] if os.path.isdir(base) else []


def _owners(database):
    return {row["id"]: row for row in database.rows("SELECT id, task, pid, created, ended, started FROM runs")}


def _busy(row):
    return bool(row and row["ended"] is None and win32.process_alive(row["pid"], row["created"]))


def move(items, echo, dry=False):
    """items 是 [(路径, 说明)]；逐项移动并打印清单，返回（移动的数量, MB）。"""
    moved = megabytes = 0
    for path, note in items:
        size, count = size_of(path)
        reason = "" if dry else recycle(path)
        echo("%s %8.1f MB %6d 个文件  %s%s%s" % ("将移动" if dry else "已移动" if not reason else "未移动", size / 1048576, count, path,
                                         "  " + note if note else "", "：" + reason if reason else ""))
        if not reason:
            moved += 1
            megabytes += size / 1048576
    echo("%s %d 项，共 %.1f MB%s" % ("将移到回收站" if dry else "已移到回收站", moved, megabytes, "" if dry else "；清空回收站后才会真正腾出空间"))
    return moved, megabytes


def clean_task(root, database, task, echo, dry=False):
    """清理某个任务的全部运行产物；task 为空表示不分任务。正在运行的和其他任务的不动。"""
    owners, items = _owners(database), []
    for path in runs_on_disk(root):
        row = owners.get(os.path.basename(path))
        if row is None:
            echo("没有运行记录，来历不明，不处理：" + path)
        elif _busy(row):
            echo("跳过正在运行的 " + os.path.basename(path))
        elif not task or row["task"] == task:
            items.append((path, "任务 " + row["task"] if row and row["task"] else ""))
    # 拿着工作树锁再看有没有运行中的，避免另一边正好开始构建。
    tree = win32.tree_mutex(root)
    if tree.acquire(0) and not any(_busy(row) for row in _owners(database).values()):
        # 覆盖率与内存检查各有一份独立构建，每份数 GB，用完就收走，下次需要时重新构建。
        for flavor in ("Coverage", "Asan"):
            for place in ("Build", os.path.join("Inkeys", "Cache"), os.path.join("Tests", "Cache")):
                for path in glob.glob(os.path.join(root, place, "*", "*" + flavor)):
                    items.append((path, "按需构建的中间产物"))
    try:
        if not items:
            echo("没有需要清理的运行产物。")
            return 0
        move(items, echo, dry)
        return 0
    finally:
        tree.release()


def enforce_limit(root, database, current):
    """每次运行结束后检查总量：超出保留数量或大小的旧运行移到回收站。"""
    owners = _owners(database)
    kept = megabytes = 0
    for path in reversed(runs_on_disk(root)):
        name = os.path.basename(path)
        row = owners.get(name)
        if name == current or _busy(row) or row is None:
            continue
        kept += 1
        megabytes += size_of(path)[0] / 1048576
        if kept > KEEP_RUNS or megabytes > KEEP_MEGABYTES:
            recycle(path)


def legacy(trees):
    """本平台启用以前散落的测试产物。只列清单，移动前必须由用户确认。"""
    found = []
    temporary = tempfile.gettempdir()
    for pattern in ("inkeys*", "Inkeys-*", "InkeysHost*"):
        found += [(p, "临时目录") for p in glob.glob(os.path.join(temporary, pattern))]
    for tree in trees:
        for name in ("TestResults", "ARM64", os.path.join("inkStrokeModelerTest", "ARM64"), os.path.join("InkeysHeadlessTests", "Cache"),
                     os.path.join("Build", "setting-fonts"), os.path.join("Build", "Tests", "eraser-demo-visuals"),
                     os.path.join("Build", "settingui-style-motion"), os.path.join("Build", "StartupPreviewVisualQA")):
            path = os.path.join(tree, name)
            if os.path.exists(path):
                found.append((path, "工作树 " + os.path.basename(tree)))
        for path in glob.glob(os.path.join(tree, "Build", "*", "*", "ShapeFocus-*")) + glob.glob(os.path.join(tree, "Build", "*", "*", "Build")):
            found.append((path, "测试程序旁"))
    return list({os.path.normcase(path): (path, note) for path, note in found}.values())


def show_legacy(root, echo, confirm):
    items = legacy(store.worktrees(root))
    if not items:
        echo("没有发现以往的散落产物。")
        return 0
    groups = {}
    for path, note in items:
        groups.setdefault(note, []).append((size_of(path)[0], path))
    for note, members in groups.items():
        members.sort(reverse=True)
        echo("%s：%d 项，%.1f MB" % (note, len(members), sum(s for s, _ in members) / 1048576))
        for size, path in members[:8]:
            echo("  %8.1f MB  %s  最后修改 %s" % (size / 1048576, path, time.strftime("%Y-%m-%d", time.localtime(os.path.getmtime(path)))))
        if len(members) > 8:
            echo("  另有 %d 项，较小" % (len(members) - 8))
    if not confirm:
        echo("以上只是清单，没有移动任何文件。用户确认后再加 --confirm 执行。")
        return 0
    move(items, echo)
    return 0


def record(path, value):
    with open(path, "w", encoding="utf-8") as stream:
        json.dump(value, stream, ensure_ascii=False, indent=1)
