"""调度：按资源并行运行用例。全机共用一组令牌，多个工作树、多个 agent 不会互相挤占。"""
import os
import threading
import time
import traceback

from . import execute, win32
from .store import BAD, ENVIRONMENT, FLAKY, PASSED, WAITING

DEFAULT_TIMEOUT = 180
WAITING_SLOTS = 6  # 只给几乎不用处理器、主要在等真实时间的用例
BATCH_SECONDS = 3.0


def slot_count():
    """计算槽数。留三个核心给系统与用户；内存不足时由 _wait_memory 另行限制。"""
    value = os.environ.get("INKEYS_TEST_JOBS")
    return max(1, int(value)) if value else max(2, min(12, (os.cpu_count() or 4) - 3))


class Job:
    def __init__(self, program, cases, history):
        self.program, self.cases = program, cases
        self.estimate = sum(history.get(c.id, (5.0, 0, 1))[0] for c in cases)
        self.memory = max([history.get(c.id, (0, 0, 1))[1] for c in cases] + [150])
        first = cases[0]
        self.exclusive = "timing" in first.tags or first.level == "desktop"
        self.resources = [r for r, wanted in (("gpu", first.level == "gpu"), ("desktop", first.level in ("present", "desktop"))) if wanted]
        self.retry = False
        # 大部分时间在等真实时间流逝的用例几乎不用处理器，另走等待槽，不占计算槽。
        usual = history.get(first.id)
        self.waiting = bool(len(cases) == 1 and not self.exclusive and usual and usual[0] > 3 and usual[2] < 0.3)


def plan(programs, cases, history):
    """分批：能合批的小用例凑到约三秒一批，减少进程启动；其余各占一个进程。"""
    jobs, groups = [], {}
    for case in cases:
        program = programs[case.program]
        if program.batch and case.level in ("pure", "warp", "window") and not case.tags & {"timing", "bench", "crash", "alone", "nohook"}:
            groups.setdefault((case.program, case.level), []).append(case)
        else:
            jobs.append(Job(program, [case], history))
    for (name, _), members in groups.items():
        members.sort(key=lambda c: -history.get(c.id, (1.0, 0, 1))[0])
        batch, seconds = [], 0.0
        for case in members:
            cost = history.get(case.id, (1.0, 0, 1))[0]
            if batch and seconds + cost > BATCH_SECONDS:
                jobs.append(Job(programs[name], batch, history))
                batch, seconds = [], 0.0
            batch.append(case)
            seconds += cost
        if batch:
            jobs.append(Job(programs[name], batch, history))
    # 长的先跑缩短总时长；独占的放最后，只需要清空一次并行。
    jobs.sort(key=lambda j: (j.exclusive, -j.estimate))
    return jobs


class Scheduler:
    def __init__(self, context, jobs, slots):
        self.context, self.queue, self.slots = context, jobs, slots
        self.lock = threading.Lock()
        self.running = {}
        self.resources = {name: win32.Mutex(name) for name in ("gpu", "desktop")}
        self.retries = 0
        self.limit, self.lanes = slots.count, 0
        self.first_failures = {}

    def run(self):
        # 明确要求少量并行时不再另开等待槽。
        self.lanes = self.slots.waiting if self.limit >= 4 else 0
        threads = [threading.Thread(target=self._guard, args=(waiting,), daemon=True)
                   for waiting, count in ((False, min(self.limit, max(1, len(self.queue)))), (True, self.lanes)) for _ in range(count)]
        for thread in threads:
            thread.start()
        while any(t.is_alive() for t in threads):
            self.context.tick(self)
            time.sleep(0.2)

    def _guard(self, waiting):
        try:
            self._work(waiting)
        except Exception:
            self.context.crashed(traceback.format_exc())

    def _pick(self, waiting):
        """取第一个资源可用的任务；资源互斥体由当前线程持有。"""
        for position, job in enumerate(self.queue):
            if self.lanes and job.waiting != waiting:
                continue
            # 独占用例等本轮其他用例全部结束再去占全机的槽；提前占住会让其他工作树跟着一起等。
            if job.exclusive and (self.running or any(not j.exclusive for j in self.queue)):
                continue
            held = []
            for name in job.resources:
                if not self.resources[name].acquire(0):
                    break
                held.append(name)
            else:
                return self.queue.pop(position), held
            for name in held:
                self.resources[name].release()
        return None, []

    def _work(self, waiting):
        context = self.context
        while not context.cancelled():
            with self.lock:
                if not self.queue and not self.running:
                    return
                job, resources = self._pick(waiting)
                if job:
                    index = context.next_index()
                    self.running[id(job)] = (job, None)
            if not job:
                time.sleep(0.1)
                continue
            slots = None
            try:
                slots = self.slots.acquire(job.exclusive, context.cancelled, waiting)
                if slots is None:
                    return
                self._wait_memory(job)
                self.running[id(job)] = (job, time.time())
                self._execute(job, index)
            finally:
                if slots:
                    self.slots.release(slots)
                for name in resources:
                    self.resources[name].release()
                with self.lock:
                    self.running.pop(id(job), None)

    def _wait_memory(self, job):
        """可用内存不够就等别的用例结束；没有其他用例在跑时直接运行，避免永远等下去。"""
        while not self.context.cancelled():
            available, _ = win32.memory()
            busy = any(started for other, started in list(self.running.values()) if other is not job)
            if available > job.memory + 500 or not busy:
                self.context.starved = False
                return
            self.context.starved = True
            time.sleep(0.3)

    def _execute(self, job, index):
        context = self.context
        # 可能排队很久，启动前再确认一次环境。
        missing = context.sensor.missing(job.cases[0].level)
        if missing:
            for case in job.cases:
                context.finish(execute.Result(case, ENVIRONMENT, reason=missing + "；条件恢复后补跑"))
            return
        if job.cases[0].level == "desktop" and not context.claim(job.cases[0].id):
            context.finish(execute.Result(job.cases[0], WAITING, reason="批准已被另一次运行用掉或已过期，需要重新申请"))
            return
        folder = os.path.join(context.folder, execute.folder_name(index, job.cases[0]))
        context.begin(job.cases, folder, job.program.batch)
        try:
            results = execute.run(context, job.program, job.cases, folder)
        except execute.LaunchError as error:
            results = [execute.Result(c, ENVIRONMENT, reason="无法启动测试进程：%s" % error) for c in job.cases]
        if context.cancelled():
            return
        for result in results:
            if result.state == ENVIRONMENT and result.case.level == "desktop":
                context.refund(result.case.id)
            if job.retry:
                self._finish_retry(result)
            elif result.state in BAD and self._should_retry(result):
                self.first_failures[result.case.id] = result
                context.failed_once(result)
                again = Job(job.program, [result.case], context.history)
                again.retry, again.exclusive = True, "timing" in result.case.tags
                with self.lock:
                    self.queue.insert(0, again)
            else:
                context.finish(result)
        finished = {r.case.id for r in results}
        rest = [c for c in job.cases if c.id not in finished]
        if rest:
            with self.lock:
                self.queue.insert(0, Job(job.program, rest, context.history))
        # 等待批准的画面已经随请求另存，现场不必再留一份。
        execute.tidy(folder, bool(results) and all(r.state in (PASSED, WAITING) for r in results), context.options.keep)

    def _should_retry(self, result):
        """失败后复跑一次以区分稳定失败与不稳定；失败太多时不再复跑，尽快把结果交出去。"""
        if self.context.options.no_retry or self.retries >= 10 or result.seconds > 120 or result.case.level == "desktop":
            return False
        if self.context.previous.get(result.case.id) == (result.state, result.reason):
            result.detail["retry"] = "与上一次运行的失败相同，没有再复跑"
            return False
        self.retries += 1
        return True

    def _finish_retry(self, result):
        first = self.first_failures.pop(result.case.id)
        first.attempt = 2
        if result.state == PASSED:
            first.reason = "首次%s，复跑通过，结果不稳定；首次原因：%s" % ({"timeout": "超时", "crashed": "崩溃"}.get(first.state, "失败"), first.reason)
            first.state = FLAKY
        else:
            first.detail["retry"] = "复跑仍未通过：" + (result.reason or result.state)
        self.context.finish(first)
