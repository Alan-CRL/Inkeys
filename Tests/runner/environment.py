"""运行环境：锁屏、熄屏、显示器变化。每个失败都附快照，环境不满足的用例不启动。"""
import threading
import time

from . import win32

NAMES = {"locked": "锁屏状态", "display": "显示器亮灭", "monitors": "显示器配置"}


class Sensor(threading.Thread):
    def __init__(self):
        super().__init__(daemon=True)
        win32.watch_display()
        self.changes = []
        self.running = lambda: []
        self._stop = threading.Event()
        self._cpu = win32.cpu_times()
        self._load = 0.0
        for _ in range(20):  # 显示器状态由系统回调给出，稍等第一次通知
            if win32.display_on() is not None:
                break
            time.sleep(0.02)
        self.state = self._read()

    def _read(self):
        return {"locked": win32.session_locked(), "display": win32.display_on(), "monitors": win32.monitors()}

    def run(self):
        while not self._stop.wait(0.5):
            state = self._read()
            for name in state:
                if state[name] != self.state[name] and state[name] is not None:
                    self.changes.append((time.time(), name))
            self.state = state
            idle, total = win32.cpu_times()
            if total > self._cpu[1]:
                self._load = 100 * (1 - (idle - self._cpu[0]) / (total - self._cpu[1]))
            self._cpu = idle, total

    def stop(self):
        self._stop.set()

    def changed_between(self, start, end):
        return [NAMES[name] for at, name in self.changes if start - 0.5 <= at <= end + 0.5]

    def snapshot(self, quick=False):
        value = dict(self.state)
        if not quick:
            available, total = win32.memory()
            value.update(foreground=win32.foreground(), remote=bool(win32.u.GetSystemMetrics(0x1000)), graphics=win32.graphics(),
                         power=win32.power(), memory="%d/%d MB 可用" % (available, total), cpu="%d%%" % self._load, parallel=self.running())
        return value

    def missing(self, level):
        """该层级现在缺什么条件；空字符串表示可以运行。"""
        if level == "desktop":
            if self.state["locked"]:
                return "会话处于锁屏，前台与真实输入不可用"
            if self.state["display"] is False:
                return "显示器已关闭"
        return ""


def describe(snapshot):
    """一行环境说明，用于失败摘要。"""
    if not snapshot:
        return ""
    words = [{True: "锁屏", False: "已解锁", None: "锁屏状态未知"}[snapshot.get("locked")],
             {True: "显示器亮", False: "显示器熄", None: "显示器状态未知"}[snapshot.get("display")]]
    if snapshot.get("remote"):
        words.append("远程会话")
    for key, label in (("monitors", "显示器"), ("graphics", "显卡"), ("power", "供电"), ("cpu", "处理器"), ("memory", "内存"), ("foreground", "前台")):
        value = snapshot.get(key)
        if value:
            words.append("%s %s" % (label, "、".join(value) if isinstance(value, list) else value))
    if snapshot.get("parallel"):
        words.append("同时运行 %d 项" % len(snapshot["parallel"]))
    return "；".join(words)
