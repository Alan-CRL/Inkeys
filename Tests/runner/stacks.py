"""从外部读取测试进程的调用栈并符号化；用于崩溃、超时，以及绕过进程内处理的快速失败。"""
import ctypes as C
import ctypes.wintypes as W
import os
import platform
import threading
import time

from . import win32

k = win32.k
ARM64 = platform.machine().upper() == "ARM64"
MACHINE = 0xAA64 if ARM64 else 0x8664
# 各架构 CONTEXT 的大小与字段偏移。
CONTEXT_SIZE, FLAGS_AT, FLAGS = (0x390, 0, 0x400007) if ARM64 else (0x4D0, 0x30, 0x10000B)
PC, SP, FP = (0x108, 0x100, 0xF0) if ARM64 else (0xF8, 0x98, 0xA0)
LR, USER = 0xF8, 0x7FFFFFFFFFFF  # 用户态地址只有低 47 位，高位是指针签名

_dbghelp = None
_lock = threading.Lock()  # dbghelp 不能多线程调用


class Address(C.Structure):
    _fields_ = [("offset", C.c_ulonglong), ("segment", W.WORD), ("mode", C.c_int)]


class StackFrame(C.Structure):
    _fields_ = [("pc", Address), ("ret", Address), ("frame", Address), ("stack", Address), ("bstore", Address),
                ("table", C.c_void_p), ("params", C.c_ulonglong * 4), ("far", W.BOOL), ("virtual", W.BOOL),
                ("reserved", C.c_ulonglong * 3), ("help", C.c_ubyte * 256)]


class SymbolInfo(C.Structure):
    _fields_ = [("size", W.ULONG), ("type", W.ULONG), ("r", C.c_ulonglong * 2), ("index", W.ULONG), ("sz", W.ULONG),
                ("base", C.c_ulonglong), ("flags", W.ULONG), ("value", C.c_ulonglong), ("address", C.c_ulonglong),
                ("register", W.ULONG), ("scope", W.ULONG), ("tag", W.ULONG), ("nameLength", W.ULONG),
                ("maxName", W.ULONG), ("name", C.c_char * 2000)]


class Line(C.Structure):
    _fields_ = [("size", W.DWORD), ("key", C.c_void_p), ("number", W.DWORD), ("file", W.LPWSTR), ("address", C.c_ulonglong)]


class ThreadEntry(C.Structure):
    _fields_ = [("n", W.DWORD), ("usage", W.DWORD), ("tid", W.DWORD), ("pid", W.DWORD), ("a", W.LONG), ("b", W.LONG), ("c", W.DWORD)]


class DumpException(C.Structure):
    _pack_ = 4
    _layout_ = "ms"
    _fields_ = [("tid", W.DWORD), ("pointers", C.c_void_p), ("client", W.BOOL)]


def _library():
    global _dbghelp
    if _dbghelp is None:
        d = C.WinDLL("dbghelp", use_last_error=True)
        sig = win32._signature
        sig(d.SymInitializeW, W.BOOL, W.HANDLE, W.LPCWSTR, W.BOOL)
        sig(d.SymCleanup, W.BOOL, W.HANDLE)
        sig(d.SymFunctionTableAccess64, C.c_void_p, W.HANDLE, C.c_ulonglong)
        sig(d.SymGetModuleBase64, C.c_ulonglong, W.HANDLE, C.c_ulonglong)
        sig(d.SymFromAddr, W.BOOL, W.HANDLE, C.c_ulonglong, C.c_void_p, C.c_void_p)
        sig(d.SymGetLineFromAddrW64, W.BOOL, W.HANDLE, C.c_ulonglong, C.c_void_p, C.c_void_p)
        sig(d.StackWalk64, W.BOOL, W.DWORD, W.HANDLE, W.HANDLE, C.c_void_p, C.c_void_p, C.c_void_p, C.c_void_p, C.c_void_p, C.c_void_p)
        sig(d.MiniDumpWriteDump, W.BOOL, W.HANDLE, W.DWORD, W.HANDLE, C.c_int, C.c_void_p, C.c_void_p, C.c_void_p)
        d.SymSetOptions(0x2 | 0x4 | 0x10 | 0x200)  # 还原名称、延迟加载、行号、失败不弹窗
        for name in ("SuspendThread", "ResumeThread"):
            sig(getattr(k, name), W.DWORD, W.HANDLE)
        sig(k.GetThreadContext, W.BOOL, W.HANDLE, C.c_void_p)
        sig(k.OpenThread, W.HANDLE, W.DWORD, W.BOOL, W.DWORD)
        sig(k.ReadProcessMemory, W.BOOL, W.HANDLE, C.c_void_p, C.c_void_p, C.c_size_t, C.c_void_p)
        sig(k.CreateToolhelp32Snapshot, W.HANDLE, W.DWORD, W.DWORD)
        _dbghelp = d
    return _dbghelp


def _threads(pid):
    snapshot = k.CreateToolhelp32Snapshot(4, 0)
    entry = ThreadEntry()
    entry.n = C.sizeof(entry)
    found = []
    more = k.Thread32First(W.HANDLE(snapshot), C.byref(entry))
    while more:
        if entry.pid == pid:
            found.append(entry.tid)
        more = k.Thread32Next(W.HANDLE(snapshot), C.byref(entry))
    k.CloseHandle(snapshot)
    return found


def _aligned():
    raw = C.create_string_buffer(CONTEXT_SIZE + 16)
    return raw, (C.addressof(raw) + 15) & ~15


def _describe(d, process, address):
    symbol, line = SymbolInfo(), Line()
    symbol.size, symbol.maxName, line.size = 88, 1999, C.sizeof(Line)
    shift64, shift = C.c_ulonglong(), W.DWORD()
    # 返回地址指向调用的下一条指令，减一才落在调用所在行。
    if not d.SymFromAddr(process, address, C.byref(shift64), C.byref(symbol)):
        return hex(address), None
    name = symbol.name.decode("utf-8", "replace")
    if d.SymGetLineFromAddrW64(process, address, C.byref(shift), C.byref(line)):
        return name, "%s:%d" % (os.path.basename(line.file), line.number)
    return name, None


def _addresses(process, context):
    """ARM64：沿帧指针链取返回地址。系统的 StackWalk64 不去除返回地址里的签名位，走一两层就会断。"""
    get = lambda at: C.c_ulonglong.from_address(context + at).value
    result, frame, pair = [get(PC), get(LR) & USER], get(FP), (C.c_ulonglong * 2)()
    for _ in range(64):
        if not frame or frame & 7 or not k.ReadProcessMemory(process, frame, pair, 16, None):
            break
        result.append(pair[1] & USER)
        if pair[0] <= frame:
            break
        frame = pair[0]
    return [address for address in result if address]


def _walk(d, process, thread, context):
    if ARM64:
        frames = []
        for index, address in enumerate(_addresses(process, context)):
            name, line = _describe(d, process, address - (1 if index else 0))
            # 非叶函数里 LR 可能是上一次调用留下的旧值，与当前函数相同就不重复列。
            if index == 1 and frames and frames[0].split(" (")[0] == name:
                continue
            frames.append(name + (" (%s)" % line if line else ""))
        return frames
    get = lambda at: C.c_ulonglong.from_address(context + at).value
    frame = StackFrame()
    for field, at in (("pc", PC), ("stack", SP), ("frame", FP)):
        getattr(frame, field).offset, getattr(frame, field).mode = get(at), 3
    frames = []
    for index in range(64):
        if not d.StackWalk64(MACHINE, process, thread, C.byref(frame), context, None,
                             C.cast(d.SymFunctionTableAccess64, C.c_void_p), C.cast(d.SymGetModuleBase64, C.c_void_p), None):
            break
        if not frame.pc.offset:
            break
        name, line = _describe(d, process, frame.pc.offset - (1 if index else 0))
        frames.append(name + (" (%s)" % line if line else ""))
    return frames


def capture(handle, pid, search, exception=None):
    """返回 [{tid, crashed, frames}]。exception 为（线程号，异常指针地址）时，该线程从异常现场开始取栈。"""
    result = []
    with _lock:
        d = _library()
        if not d.SymInitializeW(handle, search, True):
            return [{"tid": 0, "crashed": False, "frames": ["无法加载符号：错误 %d" % C.get_last_error()]}]
        try:
            for tid in _threads(pid):
                thread = k.OpenThread(0x5A, False, tid)
                if not thread:
                    continue
                k.SuspendThread(thread)
                try:
                    raw, context = _aligned()
                    crashed = bool(exception and exception[0] == tid)
                    ready = False
                    if crashed:
                        pointers, count = (C.c_ulonglong * 2)(), C.c_size_t()
                        ready = bool(k.ReadProcessMemory(handle, exception[1], pointers, 16, C.byref(count)) and
                                     k.ReadProcessMemory(handle, pointers[1], context, CONTEXT_SIZE, C.byref(count)))
                    if not ready:
                        C.c_uint32.from_address(context + FLAGS_AT).value = FLAGS
                        ready = bool(k.GetThreadContext(thread, context))
                    frames = _walk(d, handle, thread, context) if ready else ["无法读取线程现场"]
                    times = [C.c_ulonglong() for _ in range(4)]
                    k.GetThreadTimes(thread, *[C.byref(t) for t in times])
                    result.append({"tid": tid, "crashed": crashed, "frames": frames, "created": times[0].value})
                finally:
                    k.ResumeThread(thread)
                    k.CloseHandle(thread)
        finally:
            d.SymCleanup(handle)
    if result:
        min(result, key=lambda t: t["created"])["main"] = True
    # 崩溃线程、主线程、正在做事的线程排在前面；空闲的线程池线程排最后。
    result.sort(key=lambda t: (not t["crashed"], not t.get("main"), idle(t["frames"]), t["created"]))
    return result


def idle(frames):
    return any(f.split("+")[0].split(" (")[0] in ("ZwWaitForWorkViaWorkerFactory", "NtWaitForWorkViaWorkerFactory") for f in frames[:2])


def write_dump(handle, pid, path, exception=None):
    with _lock:
        d = _library()
        file = k.CreateFileW(path, 0x40000000, 0, None, 2, 0x80, None)
        if not file or file == W.HANDLE(-1).value:
            return False
        try:
            info = DumpException(exception[0], exception[1], True) if exception else None
            # 普通转储加线程信息与被引用的内存；完整内存太大，不保留。
            return bool(d.MiniDumpWriteDump(handle, pid, file, 0x1 | 0x40 | 0x1000,
                                            C.byref(info) if info else None, None, None))
        finally:
            k.CloseHandle(file)


# ---- 调试方式复跑：只用于进程内处理拿不到现场的快速失败 ----------------------

class DebugEvent(C.Structure):
    _fields_ = [("code", W.DWORD), ("pid", W.DWORD), ("tid", W.DWORD), ("_pad", W.DWORD), ("data", C.c_ubyte * 176)]


def debug_rerun(command, cwd, environment, search, limit, cancelled=lambda: False):
    """在调试循环里重跑一次，返回（异常码，栈）；没有复现时返回 None。与正式运行一样放在隐藏桌面，不影响用户。"""
    info, startup = win32.ProcessInfo(), win32.StartupInfo()
    startup.cb = C.sizeof(startup)
    startup.flags, startup.show = 1, 0
    name = "InkeysTestDebug_%d_%d" % (os.getpid(), threading.get_ident())
    desktop = win32.u.CreateDesktopW(name, None, None, 0, 0x10000000, None)
    if not desktop:
        return None
    startup.desktop = "winsta0\\" + name
    environment = dict(environment, _NO_DEBUG_HEAP="1")
    block = "".join("%s=%s\0" % item for item in sorted(environment.items(), key=lambda i: i[0].upper())) + "\0"
    if not k.CreateProcessW(command[0], C.create_unicode_buffer(win32.quote(command)), None, None, False,
                            0x2 | 0x400 | 0x08000000, C.create_unicode_buffer(block, len(block)), cwd,
                            C.byref(startup), C.byref(info)):
        win32.u.CloseDesktop(desktop)
        return None
    found, deadline, first_break = None, time.time() + limit, True
    event = DebugEvent()
    try:
        while time.time() < deadline and not cancelled():
            if not k.WaitForDebugEvent(C.byref(event), 200):
                continue
            status = 0x10002
            if event.code == 5:  # 进程退出
                k.ContinueDebugEvent(event.pid, event.tid, status)
                break
            if event.code in (3, 6):  # 创建进程、加载模块都会附带文件句柄，需关闭
                file = C.c_void_p.from_buffer(event.data).value
                if file:
                    k.CloseHandle(W.HANDLE(file))
            if event.code == 1:
                code = C.c_uint32.from_buffer(event.data).value
                first = C.c_uint32.from_buffer(event.data, 152).value
                if code == 0x80000003 and first_break:
                    first_break = False
                elif first and code not in (0xC0000409, 0xC0000374):
                    status = 0x80010001
                else:
                    threads = capture(info.process, info.pid, search)
                    threads.sort(key=lambda t: t["tid"] != event.tid)
                    threads[0]["crashed"] = True
                    found = code, threads
                    k.TerminateProcess(info.process, code)
                    status = 0x80010001
            k.ContinueDebugEvent(event.pid, event.tid, status)
    finally:
        k.TerminateProcess(info.process, 1)
        k.CloseHandle(info.process)
        k.CloseHandle(info.thread)
        win32.u.CloseDesktop(desktop)
    return found


EXCEPTIONS = {
    0xC0000005: "访问冲突", 0xC0000409: "快速失败（栈保护或 abort）", 0xC0000374: "堆损坏", 0xC00000FD: "栈溢出",
    0xC0000094: "整数除零", 0xC000001D: "非法指令", 0xE06D7363: "未捕获的 C++ 异常", 0x80000003: "断点",
    0xC0000135: "缺少 DLL", 0xC0000139: "DLL 入口点不存在", 0xC0000142: "DLL 初始化失败", 0xC0000420: "断言失败",
}


def crash_name(code):
    return "0x%08X %s" % (code, EXCEPTIONS.get(code, "异常退出"))


def looks_crashed(code):
    return code >= 0x80000000 and code != 0xFFFFFFFF
