"""Windows 接口：启动进程、隐藏桌面、作业对象、全机令牌、环境检测。"""
import ctypes as C
import ctypes.wintypes as W
import hashlib
import os
import threading
import time

k = C.WinDLL("kernel32", use_last_error=True)
u = C.WinDLL("user32", use_last_error=True)
wts = C.WinDLL("wtsapi32", use_last_error=True)
powr = C.WinDLL("powrprof", use_last_error=True)

WAIT_TIMEOUT = 0x102
STILL_ACTIVE = 259


class SecurityAttributes(C.Structure):
    _fields_ = [("n", W.DWORD), ("sd", C.c_void_p), ("inherit", W.BOOL)]


class StartupInfo(C.Structure):
    _fields_ = [("cb", W.DWORD), ("r", W.LPWSTR), ("desktop", W.LPWSTR), ("title", W.LPWSTR)] + [
        (n, W.DWORD) for n in "x y xs ys xc yc fa flags".split()] + [
        ("show", W.WORD), ("cb2", W.WORD), ("r2", C.c_void_p),
        ("stdin", W.HANDLE), ("stdout", W.HANDLE), ("stderr", W.HANDLE)]


class StartupInfoEx(C.Structure):
    _fields_ = [("base", StartupInfo), ("attributes", C.c_void_p)]


class ProcessInfo(C.Structure):
    _fields_ = [("process", W.HANDLE), ("thread", W.HANDLE), ("pid", W.DWORD), ("tid", W.DWORD)]


class IoCounters(C.Structure):
    _fields_ = [(n, C.c_ulonglong) for n in "a b c d e f".split()]


class JobBasicLimit(C.Structure):
    _fields_ = [("processTime", C.c_longlong), ("jobTime", C.c_longlong), ("flags", W.DWORD),
                ("minSet", C.c_size_t), ("maxSet", C.c_size_t), ("active", W.DWORD),
                ("affinity", C.c_size_t), ("priority", W.DWORD), ("scheduling", W.DWORD)]


class JobExtendedLimit(C.Structure):
    _fields_ = [("basic", JobBasicLimit), ("io", IoCounters), ("processMemory", C.c_size_t),
                ("jobMemory", C.c_size_t), ("peakProcess", C.c_size_t), ("peakJob", C.c_size_t)]


class JobAccounting(C.Structure):
    _fields_ = [("user", C.c_longlong), ("kernel", C.c_longlong), ("periodUser", C.c_longlong),
                ("periodKernel", C.c_longlong), ("faults", W.DWORD), ("total", W.DWORD),
                ("active", W.DWORD), ("terminated", W.DWORD)]


class MemoryStatus(C.Structure):
    _fields_ = [("n", W.DWORD), ("load", W.DWORD)] + [(n, C.c_ulonglong) for n in
                "total avail totalPage availPage totalVirtual availVirtual ext".split()]


def _signature(function, result, *arguments):
    function.restype = result
    function.argtypes = arguments


_signature(k.CreateFileW, W.HANDLE, W.LPCWSTR, W.DWORD, W.DWORD, C.c_void_p, W.DWORD, W.DWORD, W.HANDLE)
_signature(k.CloseHandle, W.BOOL, W.HANDLE)
_signature(k.CreateJobObjectW, W.HANDLE, C.c_void_p, W.LPCWSTR)
_signature(k.SetInformationJobObject, W.BOOL, W.HANDLE, C.c_int, C.c_void_p, W.DWORD)
_signature(k.QueryInformationJobObject, W.BOOL, W.HANDLE, C.c_int, C.c_void_p, W.DWORD, C.c_void_p)
_signature(k.AssignProcessToJobObject, W.BOOL, W.HANDLE, W.HANDLE)
_signature(k.TerminateJobObject, W.BOOL, W.HANDLE, W.UINT)
_signature(k.TerminateProcess, W.BOOL, W.HANDLE, W.UINT)
_signature(k.ResumeThread, W.DWORD, W.HANDLE)
_signature(k.SetProcessInformation, W.BOOL, W.HANDLE, C.c_int, C.c_void_p, W.DWORD)
_signature(k.WaitForSingleObject, W.DWORD, W.HANDLE, W.DWORD)
_signature(k.WaitForMultipleObjects, W.DWORD, W.DWORD, C.c_void_p, W.BOOL, W.DWORD)
_signature(k.GetExitCodeProcess, W.BOOL, W.HANDLE, C.c_void_p)
_signature(k.CreateMutexW, W.HANDLE, C.c_void_p, W.BOOL, W.LPCWSTR)
_signature(k.ReleaseMutex, W.BOOL, W.HANDLE)
_signature(k.OpenProcess, W.HANDLE, W.DWORD, W.BOOL, W.DWORD)
_signature(k.GetProcessTimes, W.BOOL, W.HANDLE, C.c_void_p, C.c_void_p, C.c_void_p, C.c_void_p)
_signature(k.QueryFullProcessImageNameW, W.BOOL, W.HANDLE, W.DWORD, W.LPWSTR, C.c_void_p)
_signature(k.InitializeProcThreadAttributeList, W.BOOL, C.c_void_p, W.DWORD, W.DWORD, C.c_void_p)
_signature(k.UpdateProcThreadAttribute, W.BOOL, C.c_void_p, W.DWORD, C.c_size_t, C.c_void_p, C.c_size_t, C.c_void_p, C.c_void_p)
_signature(k.DeleteProcThreadAttributeList, None, C.c_void_p)
_signature(u.CreateDesktopW, W.HANDLE, W.LPCWSTR, C.c_void_p, C.c_void_p, W.DWORD, W.DWORD, C.c_void_p)
_signature(u.CloseDesktop, W.BOOL, W.HANDLE)
_signature(u.GetForegroundWindow, W.HWND)
_signature(u.GetWindowThreadProcessId, W.DWORD, W.HWND, C.c_void_p)
_signature(u.GetWindowTextW, C.c_int, W.HWND, W.LPWSTR, C.c_int)
_signature(u.GetWindowRect, W.BOOL, W.HWND, C.c_void_p)
_signature(u.IsWindowVisible, W.BOOL, W.HWND)
_signature(wts.WTSQuerySessionInformationW, W.BOOL, W.HANDLE, W.DWORD, C.c_int, C.c_void_p, C.c_void_p)
_signature(wts.WTSFreeMemory, None, C.c_void_p)

# 子进程继承这个设置：崩溃时不弹系统错误框，直接返回。
k.SetErrorMode(0x1 | 0x2 | 0x8000)
try:
    # 运行器自身按每显示器 DPI 感知，环境快照里才是真实分辨率；子进程不继承。
    u.SetProcessDpiAwarenessContext(C.c_void_p(-4))
except (AttributeError, OSError):
    pass


class Process:
    """一个被隔离的测试进程：独立作业对象，结束时连同子进程一起清掉。"""

    def __init__(self, command, cwd, environment, log_path, hidden_desktop=False, desktop_name=""):
        self.desktop = None
        self.handle = self.thread = self.job = None
        self.started = time.time()
        security = SecurityAttributes(C.sizeof(SecurityAttributes), None, True)
        log = k.CreateFileW(log_path, 0x40000000, 7, C.byref(security), 2, 0x80, None)
        if not log or log == W.HANDLE(-1).value:
            raise OSError(C.get_last_error(), "无法创建日志 " + log_path)
        nul = k.CreateFileW("NUL", 0x80000000, 7, C.byref(security), 3, 0, None)
        attributes = None
        try:
            startup = StartupInfoEx()
            startup.base.cb = C.sizeof(StartupInfoEx)
            startup.base.flags = 0x100
            startup.base.stdin, startup.base.stdout, startup.base.stderr = nul, log, log
            if hidden_desktop:
                # 每个进程一个桌面：窗口互不争抢前台，也不出现在用户眼前。
                self.desktop = u.CreateDesktopW(desktop_name, None, None, 0, 0x10000000, None)
                if not self.desktop:
                    raise OSError(C.get_last_error(), "无法创建隐藏桌面")
                startup.base.desktop = "winsta0\\" + desktop_name
            # 只继承这两个句柄，避免并行进程互相持有对方的日志。
            size = C.c_size_t()
            k.InitializeProcThreadAttributeList(None, 1, 0, C.byref(size))
            attributes = C.create_string_buffer(size.value)
            handles = (W.HANDLE * 2)(log, nul)
            if not k.InitializeProcThreadAttributeList(attributes, 1, 0, C.byref(size)) or \
                    not k.UpdateProcThreadAttribute(attributes, 0, 0x00020002, handles, C.sizeof(handles), None, None):
                raise OSError(C.get_last_error(), "无法设置句柄继承")
            startup.attributes = C.cast(attributes, C.c_void_p)
            block = "".join("%s=%s\0" % item for item in sorted(environment.items(), key=lambda i: i[0].upper())) + "\0"
            info = ProcessInfo()
            flags = 0x4 | 0x400 | 0x80000 | 0x08000000  # SUSPENDED | UNICODE_ENV | EXTENDED | NO_WINDOW
            ok = k.CreateProcessW(command[0], C.create_unicode_buffer(quote(command)), None, None, True, flags,
                                  C.create_unicode_buffer(block, len(block)), cwd, C.byref(startup), C.byref(info))
            if not ok:
                raise OSError(C.get_last_error(), "无法启动 " + command[0])
            self.handle, self.thread, self.pid, self.tid = info.process, info.thread, info.pid, info.tid
            self.job = k.CreateJobObjectW(None, None)
            limit = JobExtendedLimit()
            limit.basic.flags = 0x2000  # KILL_ON_JOB_CLOSE
            k.SetInformationJobObject(self.job, 9, C.byref(limit), C.sizeof(limit))
            k.AssignProcessToJobObject(self.job, self.handle)
            # 窗口不可见时，Windows 11 会给进程降速并忽略它申请的计时精度；真实产品的窗口可见，不受影响。
            # 显式关闭这两项（版本 1，掩码：执行速度 1、忽略计时精度 4），旧系统不支持时调用失败，不影响运行。
            power = (W.DWORD * 3)(1, 5, 0)
            k.SetProcessInformation(self.handle, 4, power, C.sizeof(power))
            self.started = time.time()
            k.ResumeThread(self.thread)
        except Exception:
            self.close()
            raise
        finally:
            if attributes is not None:
                k.DeleteProcThreadAttributeList(attributes)
            k.CloseHandle(log)
            k.CloseHandle(nul)

    def wait(self, seconds):
        """返回退出码；还在运行时返回 None。"""
        if k.WaitForSingleObject(self.handle, int(seconds * 1000)) == WAIT_TIMEOUT:
            return None
        code = W.DWORD()
        k.GetExitCodeProcess(self.handle, C.byref(code))
        return code.value

    def kill(self, code=0xDEAD):
        k.TerminateJobObject(self.job, code)
        k.WaitForSingleObject(self.handle, 5000)

    def usage(self):
        """返回（处理器秒数，峰值内存 MB），含子进程。"""
        accounting, limit = JobAccounting(), JobExtendedLimit()
        k.QueryInformationJobObject(self.job, 1, C.byref(accounting), C.sizeof(accounting), None)
        k.QueryInformationJobObject(self.job, 9, C.byref(limit), C.sizeof(limit), None)
        return (accounting.user + accounting.kernel) / 1e7, limit.peakJob / 1048576

    def pids(self):
        buffer = (C.c_size_t * 66)()
        k.QueryInformationJobObject(self.job, 3, buffer, C.sizeof(buffer), None)
        count = min((buffer[0] >> 32) & 0xFFFFFFFF, 64) if C.sizeof(C.c_size_t) == 8 else 0
        return {int(buffer[1 + i]) for i in range(count)}

    def close(self):
        for name in ("thread", "handle", "job"):
            value = getattr(self, name, None)
            if value:
                k.CloseHandle(value)
                setattr(self, name, None)
        if self.desktop:
            u.CloseDesktop(self.desktop)
            self.desktop = None


def quote(command):
    import subprocess
    return subprocess.list2cmdline(command)


def process_alive(pid, created=None):
    """进程是否仍在；同时核对创建时间，避免进程号被重用。"""
    handle = k.OpenProcess(0x1000, False, pid)
    if not handle:
        return False
    try:
        code = W.DWORD()
        k.GetExitCodeProcess(handle, C.byref(code))
        return code.value == STILL_ACTIVE and (created is None or abs(process_created(handle) - created) < 0.5)
    finally:
        k.CloseHandle(handle)


def process_created(handle=None):
    times = [C.c_ulonglong() for _ in range(4)]
    k.GetProcessTimes(handle or W.HANDLE(-1), *[C.byref(t) for t in times])
    return times[0].value / 1e7 - 11644473600


# ---- 全机令牌 -------------------------------------------------------------

class Mutex:
    """命名互斥体。持有者崩溃时系统自动释放，所以不会留下永远占用的令牌。"""

    def __init__(self, name):
        self.handle = k.CreateMutexW(None, False, "Local\\InkeysTest." + name)

    def acquire(self, timeout=None):
        result = k.WaitForSingleObject(self.handle, 0xFFFFFFFF if timeout is None else int(timeout * 1000))
        return result in (0, 0x80)

    def release(self):
        k.ReleaseMutex(self.handle)

    def __enter__(self):
        self.acquire()
        return self

    def __exit__(self, *_):
        self.release()


def tree_mutex(root):
    """同一工作树的构建、运行准备与清理互斥。"""
    return Mutex("tree." + hashlib.sha1(root.lower().encode()).hexdigest()[:12])


class Slots:
    """全机并发槽。普通用例占一个计算槽，主要在等待的用例占一个等待槽；独占用例占满全部，期间其他工作树也不会启动新用例。"""

    def __init__(self, count, waiting):
        self.count, self.waiting = count, waiting
        self.slots = [Mutex("slot.%d" % i) for i in range(count)] + [Mutex("wait.%d" % i) for i in range(waiting)]
        self.gate = Mutex("gate")

    def acquire(self, exclusive, cancelled, waiting=False):
        """在调用线程里取令牌（互斥体归线程所有）；取消时返回 None。"""
        pool = self.slots[self.count:] if waiting else self.slots[:self.count]
        array = (W.HANDLE * len(pool))(*[s.handle for s in pool])
        while not self.gate.acquire(0.2):
            if cancelled():
                return None
        held = []
        try:
            for index in (range(len(self.slots)) if exclusive else (None,)):
                while True:
                    if index is None:
                        result = k.WaitForMultipleObjects(len(pool), array, False, 200)
                        if result < len(pool) or 0x80 <= result < 0x80 + len(pool):
                            held.append(pool[result & 0x7F])
                            break
                    elif self.slots[index].acquire(0.2):
                        held.append(self.slots[index])
                        break
                    if cancelled():
                        for slot in held:
                            slot.release()
                        return None
            return held
        finally:
            self.gate.release()

    @staticmethod
    def release(held):
        for slot in held:
            slot.release()


# ---- 环境检测 -------------------------------------------------------------

def session_locked():
    """锁屏判断。OpenInputDesktop 在锁屏时仍返回 Default，不能用；这里读会话标志。"""
    data, size = C.c_void_p(), W.DWORD()
    if not wts.WTSQuerySessionInformationW(None, 0xFFFFFFFF, 25, C.byref(data), C.byref(size)):
        return None
    try:
        # WTSINFOEXW：Level(4)、对齐(4)、SessionId(4)、SessionState(4)、SessionFlags(4)。
        flags = C.c_int32.from_address(data.value + 16).value
        return {0: True, 1: False}.get(flags)
    finally:
        wts.WTSFreeMemory(data)


class _PowerSetting(C.Structure):
    _fields_ = [("guid", C.c_byte * 16), ("length", W.DWORD), ("data", W.DWORD)]


class _PowerSubscribe(C.Structure):
    _fields_ = [("callback", C.c_void_p), ("context", C.c_void_p)]


_display = {"state": None}


@C.WINFUNCTYPE(W.ULONG, C.c_void_p, W.ULONG, C.c_void_p)
def _display_changed(_context, kind, setting):
    if kind == 0x8013 and setting:
        _display["state"] = C.cast(setting, C.POINTER(_PowerSetting)).contents.data
    return 0


_display_params = _PowerSubscribe(C.cast(_display_changed, C.c_void_p), None)
_display_handle = C.c_void_p()


def watch_display():
    """订阅显示器状态；注册后系统会立刻回调一次当前值。"""
    if _display_handle.value:
        return
    import uuid
    guid = (C.c_byte * 16).from_buffer_copy(uuid.UUID("6fe69556-704a-47a0-8f24-c28d936fda47").bytes_le)
    powr.PowerSettingRegisterNotification.argtypes = [C.c_void_p, W.DWORD, C.c_void_p, C.c_void_p]
    powr.PowerSettingRegisterNotification(guid, 2, C.byref(_display_params), C.byref(_display_handle))


def display_on():
    """True 亮、False 灭、None 未知；变暗也算亮。"""
    return None if _display["state"] is None else _display["state"] != 0


def memory():
    """返回（可用 MB，总 MB）。"""
    status = MemoryStatus()
    status.n = C.sizeof(status)
    k.GlobalMemoryStatusEx(C.byref(status))
    return status.avail / 1048576, status.total / 1048576


def cpu_times():
    idle, kernel, user = C.c_ulonglong(), C.c_ulonglong(), C.c_ulonglong()
    k.GetSystemTimes(C.byref(idle), C.byref(kernel), C.byref(user))
    return idle.value, kernel.value + user.value


def process_name(pid):
    handle = k.OpenProcess(0x1000, False, pid)
    if not handle:
        return "?"
    try:
        size = W.DWORD(1024)
        buffer = C.create_unicode_buffer(1024)
        return os.path.basename(buffer.value) if k.QueryFullProcessImageNameW(handle, 0, buffer, C.byref(size)) else "?"
    finally:
        k.CloseHandle(handle)


def window_text(window):
    """描述一个窗口：进程名与标题。"""
    if not window:
        return "无"
    pid = W.DWORD()
    u.GetWindowThreadProcessId(window, C.byref(pid))
    title = C.create_unicode_buffer(128)
    # 跨进程取标题只读缓存文本，不会等待对方响应。
    u.GetWindowTextW(window, title, 128)
    return "%s「%s」" % (process_name(pid.value), title.value[:60])


def foreground():
    return window_text(u.GetForegroundWindow())


_ENUM_WINDOWS = C.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)


def occluders(pids):
    """找出压在测试窗口上方且有重叠的其他进程窗口；枚举顺序就是从上到下的层级。"""
    windows = []

    @_ENUM_WINDOWS
    def visit(window, _):
        if u.IsWindowVisible(window) and not u.IsIconic(window):
            pid, rect = W.DWORD(), W.RECT()
            u.GetWindowThreadProcessId(window, C.byref(pid))
            u.GetWindowRect(window, C.byref(rect))
            if rect.right > rect.left and rect.bottom > rect.top:
                windows.append((window, pid.value, rect))
        return True

    u.EnumWindows(visit, 0)
    above, found = [], []
    for window, pid, rect in windows:
        if pid in pids:
            for other, other_rect in above:
                if rect.left < other_rect.right and other_rect.left < rect.right and \
                        rect.top < other_rect.bottom and other_rect.top < rect.bottom:
                    found.append(other)
        else:
            above.append((window, rect))
    return [window_text(w) for w in dict.fromkeys(found)][:5]


def monitors():
    result = []

    @C.WINFUNCTYPE(W.BOOL, W.HANDLE, W.HDC, C.POINTER(W.RECT), W.LPARAM)
    def visit(monitor, _dc, rect, _):
        dpi = [W.UINT(), W.UINT()]
        try:
            C.WinDLL("shcore").GetDpiForMonitor(W.HANDLE(monitor), 0, C.byref(dpi[0]), C.byref(dpi[1]))
        except OSError:
            pass
        r = rect.contents
        result.append("%dx%d@%d%%" % (r.right - r.left, r.bottom - r.top, round((dpi[0].value or 96) / 0.96)))
        return True

    u.EnumDisplayMonitors(None, None, visit, 0)
    return result


class DisplayDevice(C.Structure):
    _fields_ = [("cb", W.DWORD), ("name", W.WCHAR * 32), ("text", W.WCHAR * 128), ("flags", W.DWORD),
                ("id", W.WCHAR * 128), ("key", W.WCHAR * 128)]


def graphics():
    found, index = [], 0
    while True:
        device = DisplayDevice()
        device.cb = C.sizeof(device)
        if not u.EnumDisplayDevicesW(None, index, C.byref(device), 0):
            return list(dict.fromkeys(found))
        if device.flags & 1:
            found.append(device.text)
        index += 1


class PowerStatus(C.Structure):
    _fields_ = [("ac", C.c_ubyte), ("battery", C.c_ubyte), ("percent", C.c_ubyte), ("saver", C.c_ubyte),
                ("life", W.DWORD), ("full", W.DWORD)]


def power():
    status = PowerStatus()
    k.GetSystemPowerStatus(C.byref(status))
    return ("接电源" if status.ac == 1 else "用电池") + ("，省电模式" if status.saver else "")


class ForegroundWatch(threading.Thread):
    """记录测试进程抢走前台的次数；用户自己切换窗口不计。"""

    def __init__(self):
        super().__init__(daemon=True)
        self.events = []
        self.owners = {}
        self.ready = threading.Event()
        self.thread_id = 0

    def run(self):
        self.thread_id = k.GetCurrentThreadId()

        @C.WINFUNCTYPE(None, W.HANDLE, W.DWORD, W.HWND, W.LONG, W.LONG, W.DWORD, W.DWORD)
        def changed(_hook, _event, window, _object, _child, _thread, _time):
            pid = W.DWORD()
            u.GetWindowThreadProcessId(window, C.byref(pid))
            for case, process in list(self.owners.items()):
                if pid.value == process.pid or pid.value in process.pids():
                    self.events.append((time.time(), case, window_text(window)))

        hook = u.SetWinEventHook(3, 3, None, changed, 0, 0, 0)
        self.ready.set()
        message = W.MSG()
        while u.GetMessageW(C.byref(message), None, 0, 0) > 0:
            pass
        u.UnhookWinEvent(hook)

    def stop(self):
        u.PostThreadMessageW(self.thread_id, 0x12, 0, 0)
        self.join(2)
