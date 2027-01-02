"""运行器自检：python Tests/run.py --self-test。只用临时目录，几秒内完成，不启动测试程序。

重点守住几条底线：没有得出结论的绝不算通过；拿不准影响范围的绝不收窄；清理绝不经过联接。
"""
import json
import os
import shutil
import subprocess
import tempfile
import threading
import types
import unittest
from unittest import mock

from . import affected, baseline, build, clean, execute, main, projects, schedule, store
from .catalog import Case
from .store import CRASHED, ENVIRONMENT, FAILED, FLAKY, PASSED, SKIPPED, TIMEOUT, WAITING


def case(name, *tags, program="ui3"):
    return Case(program + "/" + name, program, name, frozenset(tags or ("pure",)), source="Tests/%s/a.test.cpp:1" % program)


class Folder(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.mkdtemp(prefix="run-selftest-")
        self.addCleanup(shutil.rmtree, self.folder, True)

    def write(self, name, text):
        path = os.path.join(self.folder, name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8", newline="\n") as stream:
            stream.write(text)
        return path


class Judge(Folder):
    """从事件文件得出结论。"""

    def judge(self, events, code=0, killed="", names=("a", "b")):
        self.write("events.jsonl", "".join(json.dumps(e) + "\n" for e in events))
        context = types.SimpleNamespace(locator=types.SimpleNamespace(find=lambda line: ""), timeout_of=lambda c: 5)
        cases = [case(n) for n in names]
        return {r.case.name: r.state for r in execute._judge_events(context, cases, self.folder, "", code, killed, {}, 10)}

    @staticmethod
    def ran(name, passed=1, failed=0, skipped=0):
        return [{"e": "start", "case": name}, {"e": "end", "case": name, "passed": passed, "failed": failed, "skipped": skipped, "seconds": 0.1}]

    def test_normal(self):
        self.assertEqual(self.judge(self.ran("a") + self.ran("b", failed=1), 42), {"a": PASSED, "b": FAILED})

    def test_trouble_after_the_last_case_is_not_a_pass(self):
        for killed, code, state in (("crash", 0xC0000005, CRASHED), ("timeout", None, TIMEOUT), ("", 3, FAILED)):
            self.assertEqual(self.judge(self.ran("a") + self.ran("b"), code, killed), {"a": PASSED, "b": state})

    def test_crash_belongs_to_the_running_case(self):
        self.assertEqual(self.judge(self.ran("a") + [{"e": "start", "case": "b"}], 0xC0000005, "crash"), {"a": PASSED, "b": CRASHED})

    def test_skipping_or_checking_nothing_is_not_a_pass(self):
        self.assertEqual(self.judge(self.ran("a", passed=0, skipped=1) + self.ran("b", passed=0)), {"a": SKIPPED, "b": FAILED})

    def test_silent_exit_makes_progress(self):
        # 一个事件都没有却正常退出：必须给出结论，不能原样重新排队。
        self.assertEqual(self.judge([]), {"a": FAILED})

    def test_leftover_cases_are_returned_to_the_queue(self):
        self.assertEqual(self.judge(self.ran("a", failed=1), 42), {"a": FAILED})

    def test_missing_baseline_waits(self):
        shown = {"e": "visual", "name": "x", "importance": "major", "different": 0, "expected": "", "actual": "x.png", "diff": ""}
        events = [{"e": "start", "case": "a"}, shown, self.ran("a")[1]]
        self.assertEqual(self.judge(events, names=("a",)), {"a": WAITING})


class Approval(Folder):
    def setUp(self):
        super().setUp()
        self.database = store.Store(os.path.join(self.folder, "tests.db"))
        self.addCleanup(self.database.close)

    def context(self, run):
        context = main.Context.__new__(main.Context)
        context.store, context.id = self.database, run
        return context

    def claim(self, run, name):
        return self.context(run).claim(name)

    def refund(self, run, name):
        self.context(run).refund(name)

    def approve(self, name, payload="{}"):
        self.database.save("requests", {"kind": "desktop", "case_id": name, "state": "approved", "requested": 0, "requester": "", "payload": payload})

    def test_one_time_approval_is_used_once(self):
        self.approve("platform/x")
        self.assertEqual([self.claim("r1", "platform/x"), self.claim("r2", "platform/x")], [True, False])

    def test_a_run_voided_by_the_environment_returns_its_approval_once(self):
        self.approve("platform/x")
        self.assertTrue(self.claim("r1", "platform/x"))
        self.refund("other", "platform/x")
        self.assertFalse(self.claim("r2", "platform/x"))
        self.refund("r1", "platform/x")
        self.assertEqual([self.claim("r2", "platform/x"), self.claim("r3", "platform/x")], [True, False])
        self.refund("r2", "platform/x")
        self.assertFalse(self.claim("r3", "platform/x"))

    def test_approval_for_all_covers_one_run(self):
        self.approve("all")
        self.assertEqual([self.claim("r1", "a"), self.claim("r1", "b"), self.claim("r1", "a"), self.claim("r2", "a")], [True, True, False, False])
        self.refund("r1", "a")
        self.assertEqual([self.claim("r2", "a"), self.claim("r1", "a"), self.claim("r1", "a")], [False, True, False])

    def test_refund_never_overrides_a_denial(self):
        self.approve("a")
        row = self.database.rows("SELECT * FROM requests")[0]
        self.assertTrue(self.claim("r1", "a"))
        self.database.execute("UPDATE requests SET state='denied'")
        self.refund("r1", "a")
        self.assertFalse(main.Context._change(types.SimpleNamespace(store=self.database), row, "approved", {}))
        self.assertFalse(self.claim("r2", "a"))

    def test_expired_approval_is_refused(self):
        self.approve("a", json.dumps({"until": 1}))
        self.assertFalse(self.claim("r1", "a"))
        self.approve("a")
        self.database.execute("UPDATE requests SET decided=1")
        self.assertFalse(self.claim("r1", "a"))


class Selection(Folder):
    """受影响分析：哪些改动可以收窄。"""

    def local(self, name, before, after):
        self.write(name, before)
        git = lambda *a: subprocess.run(["git", *a], cwd=self.folder, capture_output=True, check=True)
        git("init", "-q")
        git("add", ".")
        tree = subprocess.run(["git", "write-tree"], cwd=self.folder, capture_output=True, text=True, check=True).stdout.strip()
        self.write(name, after)
        return affected.Narrowing._local(self.folder, name, tree, name.endswith(".cpp"))

    def test_function_body(self):
        self.assertTrue(self.local("a.cppm", "int F()\n{\n\treturn 1;\n}\n", "int F()\n{\n\treturn 2;\n}\n"))

    def test_constant_in_interface(self):
        self.assertFalse(self.local("a.cppm", "constexpr int A = 1;\n", "constexpr int A = 2;\n"))

    def test_constexpr_function(self):
        self.assertFalse(self.local("a.h", "constexpr int F()\n{\n\treturn 1;\n}\n", "constexpr int F()\n{\n\treturn 2;\n}\n"))

    def test_macro(self):
        self.assertFalse(self.local("a.h", "#define A 1\n", "#define A 2\n"))
        self.assertFalse(self.local("b.cpp", "#define A 1\n", "#define A 2\n"))

    def test_implementation_file(self):
        self.assertTrue(self.local("a.cpp", "#include \"a.h\"\n", "#include \"a.h\"\n#include \"b.h\"\nstatic int G() { return 1; }\n"))
        self.assertFalse(self.local("b.cpp", "int shared = 1;\n", "int shared = 2;\n"))
        self.assertTrue(self.local("c.cpp", "namespace X\n{\n\tconstexpr int A = 1;\n}\n", "namespace X\n{\n\tconstexpr int A = 2;\n}\n"))

    def test_exported_constant_in_implementation_file(self):
        for name, text in (("a.cpp", "extern constexpr double Duration = %d;\n"), ("b.cpp", "namespace X\n{\n\textern constexpr double Duration = %d;\n}\n"),
                           ("c.cpp", "extern const int Table[] = {\n\t0,\n\t%d,\n};\n"), ("d.cpp", "int Table[] =\n{\n\t0,\n\t%d,\n};\n")):
            self.assertFalse(self.local(name, text % 1, text % 2), name)
        self.write("shared.h", "extern const int Limit;\n")
        self.assertFalse(self.local("e.cpp", "const int Limit = 1;\n", "const int Limit = 2;\n"))
        self.assertTrue(self.local("f.cpp", "const int LimitOther = 1;\n", "const int LimitOther = 2;\n"))

    def test_data_and_unknown_files_run_everything(self):
        graph = types.SimpleNamespace(key=os.path.normcase, edges={})
        for name in ("Tests/draw3/data/x.txt", "Inkeys/new.cpp", "Inkeys/InkeysBase.vcxproj"):
            self.assertTrue(affected.classify(self.folder, graph, [name])[2], name)
        self.assertEqual(affected.classify(self.folder, graph, ["Tests/visual/bar/a.png"])[1], {"*visual"})


class Listing(Folder):
    PROJECT = '<Project>\r\n  <ItemGroup>\r\n    <ClCompile Include="stubs.cpp" />\r\n  </ItemGroup>\r\n  <Import Project="..\\Tests.targets" />\r\n</Project>\r\n'

    def project(self):
        with open(os.path.join(self.folder, "Tests", "bar", "bar.vcxproj"), "rb") as stream:
            return stream.read().decode("utf-8")

    def setUp(self):
        super().setUp()
        os.makedirs(os.path.join(self.folder, "Tests", "bar"))
        for name, text in (("bar.vcxproj", self.PROJECT), ("b.test.cpp", ""), ("a.test.cpp", ""), ("help.h", "")):
            with open(os.path.join(self.folder, "Tests", "bar", name), "wb") as stream:
                stream.write(text.encode("utf-8"))

    def test_lists_follow_the_folder(self):
        self.assertEqual(len(projects.sync(self.folder)), 1)
        text = self.project()
        self.assertLess(text.index('"a.test.cpp"'), text.index('"b.test.cpp"'))
        self.assertIn('<ClInclude Include="help.h" />', text)
        self.assertIn('"stubs.cpp"', text)
        self.assertNotIn("\n", text.replace("\r\n", ""))
        self.assertEqual(projects.sync(self.folder), [])
        for name in ("a.test.cpp", "b.test.cpp", "help.h"):
            os.remove(os.path.join(self.folder, "Tests", "bar", name))
        projects.sync(self.folder)
        self.assertEqual(self.project(), self.PROJECT)

    def test_only_list_changes_are_ignored(self):
        committed = types.SimpleNamespace(returncode=0, stdout=self.PROJECT)
        with mock.patch.object(projects.subprocess, "run", return_value=committed):
            projects.sync(self.folder)
            self.assertTrue(projects.only_lists(self.folder, "Tests/bar/bar.vcxproj", "HEAD"))
            self.write("Tests/bar/bar.vcxproj", self.project().replace("\r\n", "\n").replace("stubs.cpp", "other.cpp"))
            self.assertFalse(projects.only_lists(self.folder, "Tests/bar/bar.vcxproj", "HEAD"))
            self.assertFalse(projects.only_lists(self.folder, "Inkeys/InkeysBase.vcxproj", "HEAD"))


class Plan(unittest.TestCase):
    def test_special_cases_get_their_own_process(self):
        program = types.SimpleNamespace(batch=True, name="ui3")
        cases = [case("a"), case("b"), case("c", "pure", "nohook"), case("d", "pure", "alone"), case("e", "pure", "timing")]
        jobs = sorted(sorted(c.name for c in j.cases) for j in schedule.plan({"ui3": program}, cases, {}))
        self.assertEqual(jobs, [["a", "b"], ["c"], ["d"], ["e"]])


class Baselines(Folder):
    def setUp(self):
        super().setUp()
        self.database = store.Store(os.path.join(self.folder, "tests.db"))
        self.addCleanup(self.database.close)
        os.makedirs(baseline.folder(self.folder))

    def shown(self, text):
        return [{"name": "bar/x", "importance": "minor", "different": 0, "actual": self.write("run/%s.png" % text, text)}]

    def pending(self):
        return self.database.rows("SELECT * FROM requests WHERE kind='baseline' AND state='pending'")

    def test_same_picture_keeps_its_request(self):
        baseline.register(self.folder, self.database, "r1", "app/v", "", self.shown("one"))
        first = self.pending()[0]["id"]
        baseline.register(self.folder, self.database, "r2", "app/v", "", self.shown("one"))
        self.assertEqual([r["id"] for r in self.pending()], [first])
        baseline.register(self.folder, self.database, "r3", "app/v", "", self.shown("two"))
        self.assertNotEqual([r["id"] for r in self.pending()], [first])

    def test_accepting_needs_a_reason_and_only_takes_what_was_named(self):
        baseline.register(self.folder, self.database, "r1", "app/v", "", [dict(self.shown("one")[0], importance="major")])
        accept = lambda wanted, note: baseline.accept(self.folder, self.database, wanted, note, "agent", lambda text: None)
        self.assertEqual([accept("bar/x", " "), accept("minor", "理由"), accept("setting/*", "理由"), len(self.pending())], [2, 2, 2, 1])
        self.assertEqual([accept("bar/*", "理由"), len(self.pending())], [0, 0])

    def test_old_approvals_cannot_be_reverted(self):
        rows = []
        for text in ("one", "two"):
            baseline.register(self.folder, self.database, "r", "app/v", "", self.shown(text))
            rows.append(self.pending()[0])
            baseline.decide(self.folder, self.database, rows[-1], True, "用户", "")
        with self.assertRaises(ValueError):
            baseline.revert(self.folder, self.database, rows[0], "用户")
        baseline.revert(self.folder, self.database, rows[1], "用户")


class Repeat(Folder):
    """--repeat：每一轮的结果都要留下，失败不能被后面的通过盖掉。"""

    def repeat(self, *states, kill_in=0):
        """按 states 逐轮给出结果；返回（退出码, 事件库里的记录, 报告里的记录）。kill_in 表示第几轮途中被强行终止。"""
        options = types.SimpleNamespace(repeat=len(states), jobs=1, coverage=False, all=False, keep=False, wait_env=0)
        database = store.Store(os.path.join(self.folder, "tests.db"))
        self.addCleanup(database.close)
        context = main.Context.__new__(main.Context)
        context.options, context.store, context.id, context.folder = options, database, "r", self.folder
        context.lock, context._cancel, context._polled, context._printed = threading.Lock(), threading.Event(), 0.0, 0.0
        context.history, context.errors, context.uncovered, context.caught_up, context.rounds = {}, [], [], set(), {}
        context.active, context.settled, context.starved = {}, set(), False
        context.sensor = types.SimpleNamespace(snapshot=lambda quick=False: {}, missing=lambda level: "锁屏")
        context.foreground = types.SimpleNamespace(events=[])
        program = types.SimpleNamespace(name="ui3", batch=False, reproduce=lambda c: "")
        context.programs = {"ui3": program}
        database.save("runs", {"id": "r", "config": "Test"})

        class Killed(Exception):
            pass

        class Scheduler:
            def __init__(self, *arguments):
                pass

            def run(self):
                context.begin([case("a")], self_folder)
                if context.turn == kill_in:
                    raise Killed()
                state = states[context.turn - 1]
                context.finish(execute.Result(case("a"), state, 1.0, reason="" if state == PASSED else "原因%d" % context.turn))
        self_folder = self.folder
        with mock.patch.object(main.schedule, "Scheduler", Scheduler), mock.patch.object(main.win32, "Slots", lambda *a: types.SimpleNamespace(count=1)), \
                mock.patch.object(main.report, "failure_block", lambda *a: ""), mock.patch("builtins.print"):
            try:
                code = main._rounds(options, database, context, context.programs, [case("a")], [], True)
            except Killed:
                code = None
        path = os.path.join(self.folder, "report.json")
        shown = json.load(open(path, encoding="utf-8"))["results"][0] if os.path.exists(path) else None
        return code, database.rows("SELECT * FROM results")[0], shown

    def test_one_failure_among_passes_is_kept(self):
        code, row, shown = self.repeat(PASSED, FAILED, PASSED)
        self.assertEqual((code, row["state"], shown["state"]), (1, FLAKY, FLAKY))
        self.assertIn("3 轮中 1 轮未通过（第 2 轮）", row["reason"])
        self.assertIn("原因2", row["reason"])
        self.assertEqual([r["state"] for r in json.loads(row["detail"])["rounds"]], [PASSED, FAILED, PASSED])

    def test_failure_outranks_an_inconclusive_round(self):
        self.assertEqual(self.repeat(FAILED, ENVIRONMENT)[0], 1)

    def test_inconclusive_round_is_not_a_pass(self):
        code, row, _ = self.repeat(ENVIRONMENT, PASSED)
        self.assertEqual((code, row["state"]), (3, ENVIRONMENT))

    def test_same_failure_every_round_stays_recognisable(self):
        code, row, _ = self.repeat(FAILED, FAILED)
        self.assertEqual((code, row["state"], row["reason"]), (1, FAILED, "原因2"))

    def test_all_passing(self):
        code, row, _ = self.repeat(PASSED, PASSED)
        self.assertEqual((code, row["state"], len(json.loads(row["detail"])["rounds"])), (0, PASSED, 2))

    def test_single_round_is_unchanged(self):
        code, row, shown = self.repeat(PASSED)
        self.assertEqual((code, row["state"], row["detail"], "rounds" in shown), (0, PASSED, None, False))

    def test_killed_run_keeps_the_earlier_failure(self):
        self.assertEqual(self.repeat(FAILED, PASSED, kill_in=2)[1]["state"], FAILED)


class Configurations(unittest.TestCase):
    """测试程序没有的配置：只要主程序时照常构建，要跑测试时立刻说明。"""

    def check(self, config, platform, **more):
        options = types.SimpleNamespace(**{**dict(config=config, platform=platform, product=False, build_only=False, words=[], all=False, failed=False,
                                                  since=None, flavor=""), **more})
        only, problem = main.product_only(options, main.ROOT)
        return "refused" if problem else "product" if only else "normal"

    def test_release(self):
        for platform in ("x64", "Win32", "ARM64"):
            self.assertEqual(self.check("Release", platform, product=True, build_only=True), "product")
        self.assertEqual(self.check("Release", "x64"), "refused")
        self.assertEqual(self.check("Release", "x64", product=True), "refused")
        self.assertEqual(self.check("Release", "x64", product=True, build_only=True, words=["ui3"]), "refused")

    def test_usual_configurations(self):
        self.assertEqual([self.check("Test", "ARM64"), self.check("Debug", "x64"), self.check("Test", "ARM64", product=True, build_only=True)], ["normal"] * 3)
        self.assertEqual(self.check("Test", "Win32", product=True, build_only=True), "refused")


class SharedFiles(Folder):
    def test_simultaneous_writers_never_fail(self):
        path, errors = os.path.join(self.folder, "catalog.json"), []

        def work(number):
            try:
                for turn in range(40):
                    build.write_stamp(path, {"cases": [number, turn] * 200})
                    build.read_stamp(path)
            except OSError as error:
                errors.append(error)
        threads = [threading.Thread(target=work, args=(i,)) for i in range(6)]
        for thread in threads:
            thread.start()
        for thread in threads:
            thread.join()
        self.assertEqual(errors, [])
        self.assertEqual(os.listdir(self.folder), ["catalog.json"])
        self.assertEqual(len(build.read_stamp(path)["cases"]), 400)


class Cleaning(Folder):
    def test_links_are_never_followed(self):
        target = os.path.dirname(self.write("target/keep.txt", "x"))
        link = os.path.join(self.folder, "link")
        subprocess.run(["cmd", "/c", "mklink", "/J", link, target], capture_output=True, check=True)
        self.addCleanup(os.rmdir, link)
        self.assertIn("联接", clean.recycle(link))
        self.assertIn("联接", clean.recycle(os.path.join(link, "keep.txt")))
        self.assertTrue(os.path.exists(os.path.join(target, "keep.txt")))

    def test_unknown_bin_settings_are_refused(self):
        with mock.patch.object(clean, "bin_capacity", return_value=None):
            self.assertIn("回收站", clean.recycle(self.write("a.txt", "x")))
        self.assertTrue(os.path.exists(os.path.join(self.folder, "a.txt")))


def run():
    suite = unittest.defaultTestLoader.loadTestsFromModule(__import__(__name__, fromlist=["x"]))
    return 0 if unittest.TextTestRunner(verbosity=1).run(suite).wasSuccessful() else 1
