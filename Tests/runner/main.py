"""一次运行的主流程：确认程序新旧 → 列用例 → 筛选 → 调度 → 报告。"""
import collections
import hashlib
import json
import os
import platform as host
import re
import subprocess
import sys
import threading
import time

from . import affected, baseline, build, catalog, diagnose, execute, projects, report, schedule, store, win32
from .environment import Sensor
from .store import BAD, ENVIRONMENT, LABELS, PASSED, WAITING

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
INPUTS = ("Inkeys", "inkStrokeModelerTest/draw3", "inkStrokeModelerTestTests", "PptCOM", "PptCOM.Tests", "Tests", "Directory.Build.props", "Directory.Build.targets", "vcpkg.json")
DEFAULT_CONFIG = "Test"


def git(*arguments):
    try:
        return subprocess.run(["git", *arguments], cwd=ROOT, capture_output=True, text=True, encoding="utf-8", timeout=30,
                              creationflags=0x08000000).stdout.strip()
    except (OSError, subprocess.TimeoutExpired):
        return ""


def initiator():
    if os.environ.get("CLAUDECODE") or os.environ.get("CLAUDE_CODE_ENTRYPOINT"):
        return "Claude"
    if any(name.startswith("CODEX_") for name in os.environ):
        return "Codex"
    return "用户"


def current_task():
    """当前 Trellis 任务，用来给产物归属；取不到就留空。"""
    script = os.path.join(ROOT, ".trellis", "scripts", "task.py")
    if not os.path.exists(script):
        return ""
    try:
        text = subprocess.run([sys.executable, script, "current"], cwd=ROOT, capture_output=True, text=True, encoding="utf-8",
                              errors="replace", timeout=10, creationflags=0x08000000).stdout
        return next((os.path.basename(word.rstrip("/")) for word in text.split() if ".trellis/tasks/" in word), "")
    except (OSError, subprocess.TimeoutExpired):
        return ""


class Context:
    """一次运行共享的状态。"""

    def __init__(self, options, database):
        self.options, self.store = options, database
        stamp = time.strftime("%m%d-%H%M%S")
        self.id = "%s-%s" % (stamp, hashlib.sha1(("%s%d" % (ROOT, os.getpid())).encode()).hexdigest()[:4])
        self.folder = os.path.join(ROOT, "Build", "Tests", self.id)
        os.makedirs(self.folder)
        self.sensor, self.foreground = Sensor(), win32.ForegroundWatch()
        self.locator = diagnose.Locator(ROOT)
        self.history = database.history(options.config + options.flavor)
        self.previous = database.previous(options.config + options.flavor)
        self.starved = False
        self.results, self.errors, self.total = [], [], 0
        self._cancel = threading.Event()
        self._polled = self._printed = 0.0
        self.lock = threading.Lock()
        self.index, self.caught_up = 0, set()
        self.active, self.uncovered, self.programs, self.settled, self.narrowing = {}, [], {}, set(), None
        self.turn, self.rounds = 1, {}  # 当前轮次；rounds[用例编号][轮次] = Result
        self.sensor.running = lambda: sorted(self.active)

    # -- 调度器回调 --
    def next_index(self):
        """产物目录的序号。多轮、复跑、补跑共用一个计数，绝不重用旧目录，否则会读到上一次留下的崩溃记录。调用方已持有调度锁。"""
        self.index += 1
        return self.index

    def claim(self, case):
        """即将启动前台用例时领取批准。一次性批准只够启动一次；对 all 的一次性批准，够本次运行的每个前台用例各一次。
        放在启动前而不是选择时：环境不满足而没有启动的，不消耗批准；两个运行也不会用到同一份。"""
        for row in self.store.rows("SELECT * FROM requests WHERE kind='desktop' AND state IN ('approved', 'used') AND case_id IN (?, 'all') ORDER BY id DESC", case):
            data = json.loads(row["payload"] or "{}")
            cases = data.get("cases", [])
            if row["state"] == "used":
                if row["case_id"] == "all" and data.get("run") == self.id and case not in cases and self._change(row, "used", dict(data, cases=[*cases, case])):
                    return True
            elif expiry(row) <= time.time():
                continue
            elif data.get("until"):
                return True
            elif self._change(row, "used", dict(data, run=self.id, cases=[case])):
                return True
        return False

    def refund(self, case):
        """用例因环境变化作废：退回这次用掉的批准，让补跑能用。只退一次，免得环境反复变化时没完没了地抢前台。
        看板的补跑是另一次运行，所以退回后谁先补跑都可以；有效的执行仍然只有一次。"""
        for row in self.store.rows("SELECT * FROM requests WHERE kind='desktop' AND state='used' AND case_id IN (?, 'all') ORDER BY id DESC", case):
            data = json.loads(row["payload"] or "{}")
            cases, refunded = data.get("cases", []), data.get("refunded", [])
            if data.get("run") == self.id and case in cases and case not in refunded:
                data.update(cases=[c for c in cases if c != case], refunded=[*refunded, case])
                self._change(row, "used" if row["case_id"] == "all" else "approved", data)
                return

    def _change(self, row, state, data):
        """只在记录仍是读到的样子时才改，避免盖掉同时写入的拒绝或别人的领取。"""
        return self.store.execute("UPDATE requests SET state=?, payload=? WHERE id=? AND state=? AND payload IS ?",
                                  state, json.dumps(data), row["id"], row["state"], row["payload"]).rowcount

    def cancelled(self):
        return self._cancel.is_set()

    def cancel(self):
        self._cancel.set()

    def crashed(self, text):
        self.errors.append(text)
        self.cancel()

    def timeout_of(self, case):
        if self.options.timeout:
            return self.options.timeout
        usual = self.history.get(case.id, (0, 0))[0]
        slow = "bench" in case.tags or self.options.config == "Debug" or self.options.asan or self.options.coverage
        return max(case.timeout or schedule.DEFAULT_TIMEOUT, usual * 5) * (6 if slow else 1)

    def _failed_before(self, case):
        """前面几轮已经失败过。这时记录一直保持失败，不再被后面几轮的进行状态覆盖，中途被终止也不会丢。"""
        return any(r.state in BAD for r in self.rounds.get(case.id, {}).values())

    def queue(self, case):
        if not self._failed_before(case):
            self.store.save("results", {"run": self.id, "case_id": case.id, "title": case.title, "tags": sorted(case.tags), "state": "queued"})

    def begin(self, cases, folder, batch=False):
        """一批用例开始。能逐个报告进度的程序由 live() 标记谁真正在跑。"""
        for case in cases:
            if not self._failed_before(case):
                self.store.save("results", {"run": self.id, "case_id": case.id, "title": case.title, "tags": sorted(case.tags),
                                            "state": "queued" if batch else "running", "started": time.time(), "dir": folder})
            if not batch:
                with self.lock:
                    self.active[case.id] = time.time()

    def live(self, case, state, seconds):
        """运行途中的单个用例状态；最终结果仍以整批结束后的判定为准。"""
        with self.lock:
            if state is None:
                self.active[case.id] = time.time()
            else:
                self.active.pop(case.id, None)
                self.settled.add(case.id)
        if not self._failed_before(case):
            self.store.update("results", "run=? AND case_id=?", (self.id, case.id), **(
                {"state": "running", "started": time.time()} if state is None else {"state": state, "seconds": seconds}))

    def finish(self, result):
        with self.lock:
            self.active.pop(result.case.id, None)
            self.results.append(result)
            self.rounds.setdefault(result.case.id, {})[self.turn] = result
            merged = execute.merge(self.rounds[result.case.id])
        # 与基准不同时用例是失败，同样要登记，用户才能在看板上比较并批准。崩溃或中途退出的没有完整清单，
        # 不能据此认为旧差异已经消失；复跑又通过的画面本身不稳定，也不登记。
        if "visual" in result.case.tags and result.detail.get("complete") and result.state in (PASSED, store.WAITING, store.FAILED):
            baseline.register(ROOT, self.store, self.id, result.case.id, initiator(), result.detail.get("visuals") or [])
        row = report.as_dict(merged)
        self.store.save("results", {
            "run": self.id, "case_id": merged.case.id, "title": merged.case.title, "tags": sorted(merged.case.tags), "state": merged.state,
            "started": merged.started, "seconds": round(merged.seconds, 3), "attempt": merged.attempt, "step": merged.step, "reason": merged.reason,
            "detail": row if merged.state != PASSED or "rounds" in row else None, "dir": merged.detail.get("folder", ""), "memory": round(merged.memory),
            "cpu": round(merged.cpu, 2), "environment": merged.detail.get("environment") or self.sensor.snapshot(quick=True), "checks": merged.checks})
        if result.state in BAD:
            # 首次失败时已经输出过完整摘要，复跑后只补结论。
            if result.attempt > 1:
                print("%s %s：%s" % (report.MARKS[result.state], result.case.id, "复跑通过，记为不稳定" if result.state == store.FLAKY else "复跑仍未通过，确认是稳定失败"))
            else:
                print("\n" + self.block(result) + "\n")

    def failed_once(self, result):
        """失败立即告知，不等复跑；复跑只用来区分稳定失败与不稳定。"""
        with self.lock:
            self.active.pop(result.case.id, None)
        if not self._failed_before(result.case):
            self.store.update("results", "run=? AND case_id=?", (self.id, result.case.id), state="queued", reason="首次未通过，等待复跑：" + result.reason)
        print("\n" + self.block(result) + "\n")

    def block(self, result):
        return report.failure_block(result, self.programs[result.case.program].reproduce(result.case), ROOT)

    def tick(self, scheduler):
        """主线程每 0.2 秒一次：处理看板上的取消，并隔一段时间报一次进度。"""
        now = time.time()
        if now - self._polled > 1:
            self._polled = now
            row = self.store.rows("SELECT cancel FROM runs WHERE id=?", self.id)
            if row and row[0]["cancel"]:
                print("已从看板取消")
                self.cancel()
        if now - self._printed > 15:
            if self._printed:
                longest = sorted(((now - at, case) for case, at in list(self.active.items())), reverse=True)[:3]
                print("[%d/%d] 正在运行 %d 项%s" % (len(self.settled | {r.case.id for r in self.results}), self.total, len(self.active),
                      "，最久：" + "、".join("%s %d 秒" % (c, s) for s, c in longest) if longest else "") + ("；可用内存不足，暂缓启动新用例" if self.starved else ""))
            self._printed = now


def live_runs(database, phase=None):
    """仍在运行的记录；进程已不在的顺手标为中断。"""
    alive = []
    for row in database.rows("SELECT id, pid, created, state FROM runs WHERE ended IS NULL"):
        if win32.process_alive(row["pid"], row["created"]):
            if phase is None or row["state"] == phase:
                alive.append(row["id"])
        else:
            database.update("runs", "id=?", (row["id"],), state="interrupted", ended=time.time())
            database.execute("UPDATE results SET state='cancelled' WHERE run=? AND state='running'", row["id"])
    return alive


def product_path(options):
    return os.path.join(ROOT, "Build", options.platform, options.config, "Inkeys.exe")


def prepare(context, names):
    """核对新旧并在需要时构建。同一工作树的构建与运行互斥，否则链接器无法覆盖正在运行的程序。"""
    options = context.options
    product = options.product
    tree = win32.tree_mutex(ROOT)
    if not tree.acquire(0):
        print("同一工作树有另一次运行正在构建，等待…")
        tree.acquire()
    try:
        stamp_path = os.path.join(ROOT, "Build", "Tests", "stamp-%s-%s%s.json" % (options.platform, options.config, options.flavor))
        if not options.no_build:
            for name in projects.sync(ROOT):
                print("已对齐测试文件列表：" + name)
            fresh = build.fingerprint(ROOT, INPUTS)
            stamp = build.read_stamp(stamp_path)
            stale = [n for n in names if stamp.get(n) != fresh or not os.path.exists(context.programs[n].executable)]
            if stale or (product and (stamp.get("Inkeys.exe") != fresh or not os.path.exists(product_path(options)))):
                waited = False
                while [r for r in live_runs(context.store, "running") if r != context.id]:
                    if not waited:
                        print("等待同一工作树的另一次运行结束后再构建…")
                        waited = True
                    time.sleep(1)
                context.store.update("runs", "id=?", (context.id,), state="building")
                log = os.path.join(context.folder, "build.log")
                with win32.Mutex("build"):
                    ok, took = build.run(ROOT, stale, options.platform, options.config, log, print, product, options.flavor)
                if not ok:
                    print("构建失败（%s），日志 %s" % (report.seconds(took), report.relative(log, ROOT)))
                    for line in build.first_errors(log):
                        print("  " + line)
                    return False
                print("构建完成，用时 " + report.seconds(took))
                stamp.update({n: fresh for n in stale + (["Inkeys.exe"] if product else [])}, revision=git("rev-parse", "HEAD"), built=time.time())
                build.write_stamp(stamp_path, stamp)
        plain = [n for n in names if options.asan and not build.checks_memory(context.programs[n].executable)]
        if plain:
            print("构建没有真正带上内存检查：%s。结果不可信，不运行。" % "、".join(plain))
            return False
        if options.asan and names:
            build.place_runtime(options.platform.lower(), os.path.dirname(context.programs[names[0]].executable))
        context.store.update("runs", "id=?", (context.id,), state="running")
        return True
    finally:
        tree.release()


def configurations(root, project):
    """工程文件里声明的「配置|平台」。"""
    with open(os.path.join(root, project), encoding="utf-8-sig") as stream:
        return {name.lower() for name in re.findall(r'<ProjectConfiguration Include="([^"]+)"', stream.read())}


def product_only(options, root):
    """返回（是否只构建主程序, 不能执行的原因）。测试程序没有 Release 配置，混在一起编译要等很久才失败，所以先核对。"""
    wanted = "%s|%s" % (options.config, options.platform)
    if wanted.lower() not in configurations(root, os.path.join("Inkeys", "Inkeys.vcxproj")):
        return False, "工程没有 %s 这个配置。" % wanted
    if wanted.lower() in configurations(root, os.path.join("Tests", "support", "TestSupport.vcxproj")):
        return False, ""
    if options.product and options.build_only and not (options.words or options.all or options.failed or options.since or options.flavor):
        return True, ""
    return False, "测试程序没有 %s 这个配置，不能构建或运行测试。只要主程序时用：--product --build-only --config %s --platform %s" % (wanted, options.config, options.platform)


RESOURCE_PROGRAMS = {"app", "setting", "platform"}  # 编入产品资源的测试程序


def scope(options, context, programs):
    """决定构建哪些程序。返回（程序名, 受影响的测试源文件或 None）。"""
    names = sorted(programs)
    if options.all or options.list or options.words:
        # 点名的词以程序名开头时只构建那一个；否则无法预知，全部构建。
        heads = {word.split("/", 1)[0] for word in options.words if "/" in word}
        return (sorted(heads) if heads and heads <= set(names) and all("/" in w for w in options.words) else names), None
    if options.since and not git("rev-parse", "--verify", "--quiet", options.since + "^{tree}"):
        raise SystemExit("--since 指定的「%s」不存在，无法比较。" % options.since)
    changed, described = affected.changed_files(ROOT, options.since)
    caches = [folder for folder, _, files in os.walk(os.path.join(ROOT, "Inkeys", "Cache", options.platform, options.config))] + [
        folder for folder, _, files in os.walk(os.path.join(ROOT, "Tests", "Cache", options.platform, options.config))]
    selected, reasons, uncovered, context.narrowing = affected.affected_tests(ROOT, [c for c in caches if not c.endswith(".tlog")], changed, options.since)
    if selected is None:
        print("%s：退回全量。原因：%s" % (described, "；".join(reasons[:5]) + ("；等 %d 项" % len(reasons) if len(reasons) > 5 else "")))
        return names, None
    print("%s涉及 %d 个文件，影响 %d 个测试文件" % (described, len([c for c in changed if not c.startswith(".trellis/")]), len([s for s in selected if not s.startswith("*")])))
    for name in uncovered:
        print("没有任何用例触及：%s" % name)
    context.uncovered = uncovered
    owners = {"inkstrokemodelertesttests": "modeler", "pptcom.tests": "pptcom"}
    wanted = {owners.get(name.split(os.sep)[0]) or name.split(os.sep)[1] for name in selected if not name.startswith("*")}
    required = set()
    if "*resource" in selected:
        required |= RESOURCE_PROGRAMS
    if "*visual" in selected:
        required |= {"app", "setting"}
    wanted = required | context.narrowing.programs(wanted)
    return sorted(wanted & set(names)), selected


# ---- 前台用例的申请与批准 --------------------------------------------------

def approval(database, case):
    """返回可用的批准记录：一次性的，或仍在有效期内的。"""
    for row in database.rows("SELECT * FROM requests WHERE kind='desktop' AND state='approved' AND case_id IN (?, 'all') ORDER BY id DESC", case):
        until = expiry(row)
        if until > time.time():
            return dict(row, until=until)
    return None


def expiry(row):
    """同意的失效时间。一次性的同意一天内没用掉也作废，免得很久以后的某次全量突然抢走前台。"""
    return json.loads(row["payload"] or "{}").get("until") or (row["decided"] or time.time()) + 86400


def decide(database, options, cases):
    wanted = options.request or options.approve or options.deny
    names = {c.id for c in cases if c.level == "desktop"}
    if wanted != "all" and wanted not in names:
        print("没有需要抢前台的用例「%s」。可选：%s" % (wanted, "、".join(sorted(names)) or "无"))
        return 2
    if options.request:
        database.save("requests", {"kind": "desktop", "case_id": wanted, "reason": options.note, "requested": time.time(), "requester": initiator()})
        print("已申请运行 %s。用户可在看板批准，或在对话中同意后由 agent 执行 --approve。" % wanted)
        return 0
    if options.approve and not options.note.strip():
        print("记录同意时必须用 --note 写明用户的原话或来源。")
        return 2
    payload = {"until": time.time() + options.hours * 3600} if options.hours else {}
    state = "approved" if options.approve else "denied"
    changed = database.execute("UPDATE requests SET state=?, decided=?, decider=?, note=?, payload=? WHERE kind='desktop' AND case_id=? AND state='pending'",
                               state, time.time(), "用户（经 %s 转达）" % initiator(), options.note, json.dumps(payload), wanted).rowcount
    if not changed:
        database.save("requests", {"kind": "desktop", "case_id": wanted, "requested": time.time(), "requester": initiator(), "state": state,
                                   "decided": time.time(), "decider": "用户（经 %s 转达）" % initiator(), "note": options.note, "payload": payload})
    print("已记录%s：%s%s" % ("同意" if options.approve else "拒绝", wanted, "，%g 小时内有效" % options.hours if options.hours else ""))
    return 0


# ---- 主流程 ----------------------------------------------------------------

def choose(options, cases, database, selected, narrowing):
    """返回（要运行的，因未获批准而不运行的，是否点名选择）。"""
    named = bool(options.words)
    if selected is None:
        chosen = catalog.select(cases, options.words)
    else:
        def source(case):
            return os.path.normcase(os.path.normpath(case.source.rsplit(":", 1)[0]))
        related = [c for c in cases if source(c) in selected]
        executed = {c.id for c in related if narrowing.keeps(c.id, source(c))}
        chosen = [c for c in cases if c.id in executed or ("*resource" in selected and c.program in RESOURCE_PROGRAMS)
                  or ("*visual" in selected and "visual" in c.tags)]
        if len(executed) < len(related):
            age = (time.time() - time.mktime(time.strptime(narrowing.table["time"], "%Y-%m-%d"))) / 86400
            print("依赖关系涉及 %d 项，按覆盖率对照表（%s）只有 %d 项真正执行过改动的代码%s" % (len(related), narrowing.table["time"], len(executed),
                  "。对照表已有 %d 天，建议找空闲时间用 --all --coverage 更新" % age if age > 21 else ""))
    explicit = {c.id for c in chosen if c.id in options.words}
    if not options.bench:
        chosen = [c for c in chosen if "bench" not in c.tags or c.id in explicit]
    blocked = [c for c in chosen if c.level == "desktop" and not approval(database, c.id)]
    return [c for c in chosen if c not in blocked], blocked, named


def show_list(cases, history):
    for case in cases:
        usual = history.get(case.id)
        print("%-46s %-34s %8s  %s" % (case.id, " ".join("[%s]" % t for t in sorted(case.tags, key=lambda t: (t not in catalog.LEVELS, t))),
                                       "%.1f 秒" % usual[0] if usual else "", case.title))
    counts = collections.Counter(c.level for c in cases)
    print("共 %d 项：%s" % (len(cases), "，".join("%s %d" % (level, counts[level]) for level in catalog.LEVELS if counts[level])))


def run(options):
    if options.self_test:
        from . import selftest
        return selftest.run()
    if options.board:
        from . import dashboard
        address = dashboard.ensure(ROOT)
        print("看板 " + address if address else "看板启动失败，不影响运行测试")
        if address:
            print("请现在就把上面的地址发到聊天里给用户，再开始测试；子 agent 在最终结果里附上。")
        return 0 if address else 2
    if options.serve:
        from . import dashboard
        return dashboard.serve(ROOT)
    options.config = options.config or DEFAULT_CONFIG
    options.platform = options.platform or ("ARM64" if host.machine().upper() == "ARM64" else "x64")
    options.flavor = "Asan" if options.asan else "Coverage" if options.coverage else ""
    database = store.Store(store.path_of(ROOT))
    programs = {p.name: p for p in catalog.programs(ROOT, options.platform, options.config, options.flavor)}
    if options.asan and options.platform == "ARM64":
        print("ARM64 上的内存检查只覆盖 %s；其余程序需要在 x64 机器上检查。" % "、".join(catalog.ASAN_ARM64))
    if options.clean is not None:
        from . import clean
        live_runs(database)
        task = "" if options.clean == "all" else options.clean or current_task()
        if options.clean != "all" and not task:
            print("取不到当前任务，请写明任务名，或用 --clean all。")
            return 2
        return clean.clean_task(ROOT, database, task, print, options.dry_run)
    if options.clean_legacy:
        from . import clean
        return clean.show_legacy(ROOT, print, options.confirm)
    if options.baselines:
        return baseline.show(ROOT, database, print)
    if options.ask_baseline:
        return baseline.ask(database, options.ask_baseline, options.note, print)
    if options.accept_baseline:
        return baseline.accept(ROOT, database, options.accept_baseline, options.note, initiator() + "（命令行）", print)
    if options.new:
        from . import scaffold
        return scaffold.create(ROOT, options.new, sorted(programs))
    if options.request or options.approve or options.deny:
        return decide(database, options, [c for p in programs.values() if os.path.exists(p.executable) for c in p.cases()])
    options.product_only, problem = product_only(options, ROOT)
    if problem:
        print(problem)
        return 2
    context = Context(options, database)
    started = time.time()
    database.save("runs", {"id": context.id, "started": started, "state": "preparing", "tree": ROOT, "branch": git("rev-parse", "--abbrev-ref", "HEAD"),
                           "revision": git("rev-parse", "--short", "HEAD"), "dirty": int(bool(git("status", "--porcelain", "-uno"))), "config": options.config + options.flavor,
                           "initiator": options.initiator or initiator(), "selection": "仅主程序" if options.product_only else " ".join(options.words) or ("全量" if options.all else "受影响"), "pid": os.getpid(),
                           "created": win32.process_created(), "dir": context.folder})
    state, code = "error", 2  # 运行器自身异常退出时保持这个状态，不与用例失败混淆
    try:
        if options.coverage:
            os.makedirs(os.path.join(context.folder, "coverage"), exist_ok=True)
        context.sensor.start()
        context.foreground.start()
        if not os.environ.get("INKEYS_TEST_NO_DASHBOARD"):
            from . import dashboard
            address = dashboard.ensure(ROOT)
            if address:
                print("看板 " + address)
        code = _run(options, database, context, programs, started)
        state = {0: "passed", 1: "failed", 2: "error", 3: "incomplete"}[code]
        if context.cancelled():
            state = "cancelled"
    except KeyboardInterrupt:
        context.cancel()
        state, code = "cancelled", 2
        print("已中断")
    finally:
        database.update("runs", "id=?", (context.id,), state=state, ended=time.time())
        database.execute("UPDATE results SET state='cancelled' WHERE run=? AND state IN ('running','queued')", context.id)
        context.sensor.stop()
        if context.foreground.is_alive():
            context.foreground.stop()
        try:
            os.rmdir(context.folder)  # 没有任何产物时不留空目录
        except OSError:
            pass
        if not options.list:
            from . import clean
            clean.enforce_limit(ROOT, database, context.id)
    return code


CATALOG = os.path.join(ROOT, "Build", "Tests", "catalog.json")  # 最近一次看到的全部用例


def _unfinished(database, programs):
    """最近一次运行时没有通过的用例。已经改名或删除的不算。"""
    existing = build.read_stamp(CATALOG).get("cases")
    rows = database.rows("SELECT case_id, state, max(started) FROM results WHERE state NOT IN ('queued', 'running', 'cancelled') AND started IS NOT NULL GROUP BY case_id")
    return sorted(r["case_id"] for r in rows if r["state"] in BAD and r["case_id"].split("/", 1)[0] in programs and (existing is None or r["case_id"] in existing))


def _run(options, database, context, programs, started):
    live_runs(database)
    context.programs = programs
    if options.failed:
        options.words = _unfinished(database, programs)
        if not options.words:
            print("没有上次未通过的用例。")
            return 0
    names, selected = ([], None) if options.product_only else scope(options, context, programs)
    if selected is not None:
        left = _unfinished(database, programs)
        if left:
            print("提醒：以前有 %d 项没有通过，与本次改动无关的不会重跑：%s。用 --failed 单独重跑" % (len(left), "、".join(left[:6]) + ("…" if len(left) > 6 else "")))
    if not names and not options.product:
        print("没有受影响的用例。需要时用 --all 运行全量，或用 --since <提交> 换一个比较基准。")
        return 0
    if not prepare(context, names):
        return 2
    if options.product:
        print("主程序：" + report.relative(product_path(options), ROOT))
    if options.build_only:
        return 0
    cases = [case for name in names for case in programs[name].cases()]
    duplicates = [i for i, n in collections.Counter(c.id for c in cases).items() if n > 1]
    if duplicates:
        print("用例编号重复：" + "、".join(duplicates))
        return 2
    context.known = {c.id for c in cases}
    chosen, blocked, named = choose(options, cases, database, selected, context.narrowing)
    if options.list:
        show_list(chosen + blocked, context.history)
        return 0
    if set(names) == set(programs):
        baseline.retire(ROOT, database, context.known)
        build.write_stamp(CATALOG, {"cases": sorted(context.known)})
    if not chosen and not blocked:
        print("没有匹配的用例。用 --list 查看全部。")
        return 2
    database.update("runs", "id=?", (context.id,), task=current_task(), environment=context.sensor.snapshot())
    return _rounds(options, database, context, programs, chosen, blocked, named)


def _rounds(options, database, context, programs, chosen, blocked, named):
    """运行 --repeat 指定的轮数，返回退出码。"""
    elapsed = 0.0
    for turn in range(1, options.repeat + 1):
        if options.repeat > 1:
            print("第 %d/%d 轮" % (turn, options.repeat))
        context.turn, context.results, context.settled = turn, [], set()
        took = _round(options, database, context, programs, chosen, blocked)
        if took is None:
            return 2
        elapsed += took
        if options.repeat > 1:
            print("本轮 " + _figures(context.results, took))
        if context.cancelled():
            break
    # 结论、报告与退出码都按全部轮次算，不能只看最后一轮。
    context.results = [execute.merge(rounds) for rounds in context.rounds.values()]
    code = _summary(options, context, elapsed, named)
    return 2 if context.cancelled() else code


def _round(options, database, context, programs, chosen, blocked):
    """运行一轮；返回用时，运行器自身出错时返回 None。"""
    jobs = schedule.plan(programs, chosen, context.history)
    slots = win32.Slots(schedule.slot_count(), schedule.WAITING_SLOTS)
    slots_used = min(options.jobs or slots.count, slots.count)
    context.total = len(chosen) + len(blocked)
    estimate = max([j.estimate for j in jobs] + [sum(j.estimate for j in jobs) / slots_used]) if jobs else 0
    database.update("runs", "id=?", (context.id,), total=len(chosen) + len(blocked), estimate=round(estimate, 1))
    print("运行 %d 项，%d 个进程，最多同时 %d 个，预计 %s。编号 %s" % (len(chosen), len(jobs), slots_used, report.seconds(estimate), context.id))
    for case in chosen:
        context.queue(case)
    for case in blocked:
        context.finish(execute.Result(case, WAITING, reason="需要抢占前台，默认不跑。需要时用 --request %s 申请，用户同意后再跑" % case.id))
    begun = time.time()
    scheduler = schedule.Scheduler(context, jobs, slots)
    scheduler.limit = slots_used
    scheduler.run()
    _await_environment(options, context, programs, slots, slots_used)
    elapsed = time.time() - begun
    if context.errors:
        print("运行器内部错误：\n" + "\n".join(context.errors))
        return None
    return elapsed


def _await_environment(options, context, programs, slots, limit):
    """环境恢复后补跑，每个用例最多一次；等不到就保留“环境不满足”。"""
    deadline = time.time() + options.wait_env * 60
    while not context.cancelled():
        waiting = [r for r in context.results if r.state == ENVIRONMENT]
        ready = [r.case for r in waiting if r.case.id not in context.caught_up and not context.sensor.missing(r.case.level)]
        if ready:
            context.caught_up |= {case.id for case in ready}
            context.results = [r for r in context.results if r.case not in ready]
            print("环境已满足，补跑 %d 项" % len(ready))
            scheduler = schedule.Scheduler(context, schedule.plan(programs, ready, context.history), slots)
            scheduler.limit = limit
            scheduler.run()
            continue
        if all(r.case.id in context.caught_up for r in waiting) or time.time() > deadline:
            return
        time.sleep(1)


def _figures(results, elapsed):
    counts = collections.Counter(r.state for r in results)
    return "%s，用时 %s" % ("，".join("%s %d" % (LABELS[s], counts[s]) for s in LABELS if counts[s]), report.seconds(elapsed))


def _summary(options, context, elapsed, named):
    results = context.results
    counts = collections.Counter(r.state for r in results)
    print("\n%s%s" % ("共 %d 轮：" % context.turn if options.repeat > 1 else "", _figures(results, elapsed)))
    for state in (ENVIRONMENT, WAITING, store.SKIPPED):
        for result in results:
            if result.state == state:
                print("○ %s  %s：%s" % (LABELS[state], result.case.id, result.reason))
    slow = sorted((r for r in results if r.state == PASSED), key=lambda r: -r.seconds)[:3]
    if len(results) > 5 and slow:
        print("最慢：" + "、".join("%s %s" % (r.case.id, report.seconds(r.seconds)) for r in slow))
    stolen = context.foreground.events
    if stolen:
        print("测试窗口抢过前台 %d 次：%s" % (len(stolen), "、".join(dict.fromkeys(case for _, case, _ in stolen))))
    bad = [r for r in results if r.state in BAD]
    if bad:
        print("未通过：" + "、".join("%s（%s）" % (r.case.id, "，".join(filter(None, (LABELS[r.state], execute.tally(r))))) for r in bad))
    execute.dump_json(os.path.join(context.folder, "report.json"), {
        "run": context.id, "seconds": round(elapsed, 1), "counts": counts, "foreground": [list(e) for e in stolen],
        "environment": context.sensor.snapshot(), "uncovered": context.uncovered, "results": [report.as_dict(r) for r in results]})
    report.junit(os.path.join(context.folder, "junit.xml"), "Inkeys", results, elapsed)
    print("报告：%s/report.json" % report.relative(context.folder, ROOT))
    if options.coverage:
        from . import coverage
        coverage.summarise(ROOT, context, print, options.all and not options.words, git("rev-parse", "--short", "HEAD"), context.known)
    if bad:
        return 1
    # 全量默认不含抢前台的用例，它们没跑不算未完成；画面等待批准、环境不满足、自己跳过的都算。
    skipped = [r for r in results if r.state in (ENVIRONMENT, store.SKIPPED) or (r.state == WAITING and (named or not options.all or r.case.level != "desktop"))]
    return 3 if skipped else 0
