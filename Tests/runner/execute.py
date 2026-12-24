"""执行一批用例：启动进程、看护超时与崩溃、收集结果。"""
import copy
import json
import os
import shutil
import time

from . import diagnose, stacks, win32
from .store import BAD, CRASHED, ENVIRONMENT, FAILED, FLAKY, PASSED, SKIPPED, TIMEOUT, WAITING

CRASH_WAIT = 20
MISSING_REASON = "失败原因缺失"


class Result:
    def __init__(self, case, state, seconds=0.0, **more):
        self.case, self.state, self.seconds = case, state, seconds
        self.reason = more.pop("reason", "")
        self.step = more.pop("step", "")
        self.detail = more
        self.checks = more.pop("checks", None)
        self.started = more.pop("started", time.time())
        self.attempt = 1
        self.memory = self.cpu = 0.0


def merge(rounds):
    """把同一用例各轮的结果合成一条记录；rounds 是 {轮次: Result}。任何一轮失败都不会被其他轮的通过盖掉。"""
    turns = sorted(rounds)
    if len(turns) == 1:
        return rounds[turns[0]]
    bad = [t for t in turns if rounds[t].state in BAD]
    unsettled = [t for t in turns if rounds[t].state not in (PASSED, *BAD)]
    last = (bad or unsettled or turns)[-1]
    merged = copy.copy(rounds[last])
    merged.detail = dict(merged.detail, rounds=[{"round": t, "state": rounds[t].state, "seconds": round(rounds[t].seconds, 3), "reason": rounds[t].reason,
                                                 "folder": rounds[t].detail.get("folder", "")} for t in turns])
    # 每一轮都失败时保留原来的状态与原因，下次才能认出是同一个失败。
    if bad and any(rounds[t].state in (PASSED, FLAKY) for t in turns):
        merged.state = FLAKY
        merged.reason = "%s，结果不稳定；第 %d 轮原因：%s" % (tally(merged), last, merged.reason)
    return merged


def tally(result):
    """多轮运行的一句话统计；只有一轮时为空。"""
    rounds = result.detail.get("rounds") or []
    bad = [str(r["round"]) for r in rounds if r["state"] in BAD]
    if not bad:
        return ""
    if len(bad) == len(rounds):
        return "%d 轮全部未通过" % len(rounds)
    return "%d 轮中 %d 轮未通过（第 %s 轮%s）" % (len(rounds), len(bad), "、".join(bad[:10]), "等" if len(bad) > 10 else "")


def folder_name(index, case):
    # 目录名要短：用例还会在里面建自己的多级目录，而部分旧接口受 260 字符限制。
    return "%03d-%s" % (index, "".join(c if c.isalnum() or c in "-_" else "-" for c in case.id.split("/", 1)[-1])[:32])


def _environment(folder, extra):
    environment = dict(os.environ)
    temporary = os.path.join(folder, "tmp")
    environment.update(TEMP=temporary, TMP=temporary, INKEYS_TEST_ARTIFACTS=os.path.join(folder, "out"),
                       INKEYS_TEST_EVENTS=os.path.join(folder, "events.jsonl"))
    environment.update(extra)
    return environment


class LaunchError(Exception):
    """测试进程没有启动起来，用例没有运行。启动之后的读写错误不属于这一类，会作为运行器自身的错误报告。"""


ASAN = "ERROR: AddressSanitizer: "


def _asan_report(text):
    """内存检查报告的第一行与随后的调用栈；没有报告时返回空。"""
    at = text.find(ASAN)
    if at < 0:
        return None
    lines = text[at:].splitlines()
    return lines[0][len(ASAN):], [line.strip() for line in lines[1:40] if line.strip()]


def run(context, program, cases, folder):
    """运行同一程序的一批用例，返回 [Result]；没有轮到的用例不在返回值里，由调用方重新排队。"""
    out, temporary = os.path.join(folder, "out"), os.path.join(folder, "tmp")
    os.makedirs(out, exist_ok=True)
    os.makedirs(temporary, exist_ok=True)
    crash_path = os.path.join(folder, "crash.txt")
    hooked = "nohook" not in cases[0].tags
    environment = _environment(folder, {"INKEYS_TEST_CRASH": crash_path} if hooked and not context.options.asan else {})
    if context.options.asan:
        # 内存检查自己处理崩溃并打印报告。
        environment["ASAN_OPTIONS"] = "abort_on_error=0:exitcode=99:symbolize=1:alloc_dealloc_mismatch=0"
    command = program.command(cases, folder)
    if context.options.coverage:
        environment["INKEYS_TEST_COVERAGE"] = os.path.join(context.folder, "coverage", program.name)
        os.makedirs(environment["INKEYS_TEST_COVERAGE"], exist_ok=True)
    log = os.path.join(folder, "output.log")
    level = cases[0].level
    visible = level in ("present", "desktop")
    limit = sum(context.timeout_of(c) for c in cases)
    before = context.sensor.snapshot(quick=True)
    try:
        process = win32.Process(command, out, environment, log, not visible, "InkeysTest_%d_%s" % (os.getpid(), os.path.basename(folder)[:3]))
    except OSError as error:
        raise LaunchError(error) from error
    first = cases[0].id
    context.foreground.owners[first] = process
    diagnosis, code, killed, covered = {}, None, "", []
    search = os.path.dirname(command[0])
    try:
        deadline = process.started + limit
        sampled = 0.0
        live = _Live(context, cases, os.path.join(folder, "events.jsonl")) if program.batch else None
        while code is None:
            code = process.wait(0.1)
            if live:
                live.read()
            if code is not None:
                break
            if hooked and os.path.exists(crash_path):
                diagnosis = _crashed(process, crash_path, folder, search)
                killed = "crash"
                process.kill(0xDEAD)
            elif time.time() > (live.deadline(deadline) if live else deadline):
                threads = stacks.capture(process.handle, process.pid, search)
                stacks.write_dump(process.handle, process.pid, os.path.join(folder, "timeout.dmp"))
                diagnosis = {"threads": threads, "dump": os.path.join(folder, "timeout.dmp")}
                killed = "timeout"
                process.kill(0xDEAD)
            elif context.cancelled():
                killed = "cancel"
                process.kill(0xDEAD)
            elif visible and time.time() - sampled > 1:
                covered = win32.occluders(process.pids()) or covered
                sampled = time.time()
        elapsed = time.time() - process.started
        cpu, peak = process.usage()
    finally:
        context.foreground.owners.pop(first, None)
        process.close()
    if killed == "cancel":
        return []
    with open(log, encoding="utf-8", errors="replace") as stream:
        text = stream.read()
    after = context.sensor.snapshot(quick=True)
    if not killed and stacks.looks_crashed(code):
        # 快速失败会绕过进程内处理，只能在调试循环里复跑一次取栈。
        rerun = os.path.join(folder, "rerun")
        os.makedirs(os.path.join(rerun, "out"), exist_ok=True)
        os.makedirs(os.path.join(rerun, "tmp"), exist_ok=True)
        found = None if visible or "nohook" in cases[0].tags else stacks.debug_rerun(
            command, os.path.join(rerun, "out"), _environment(rerun, {}), search, min(limit, 120), context.cancelled)
        diagnosis = {"code": code, "threads": found[1] if found else [],
                     "note": "调用栈来自调试方式的复跑" if found else "进程没有留下现场，复跑也没有重现"}
        killed = "crash"
    results = _judge(context, program, cases, folder, text, code, killed, diagnosis, elapsed, limit)
    for result in results:
        result.memory, result.cpu = peak, cpu
        if result.state != PASSED:
            result.detail.update(output=log, folder=folder, code=code, environment=context.sensor.snapshot())
            if covered:
                result.detail["covered"] = covered
            # 只有环境在运行期间真的变了，才归为环境问题；没变就仍是失败，不替产品问题开脱。
            changed = [name for name in ("locked", "display", "monitors") if before.get(name) != after.get(name)]
            changed += context.sensor.changed_between(process.started, process.started + elapsed)
            if visible and changed and result.state in (FAILED, TIMEOUT):
                result.state = ENVIRONMENT
                result.reason = "运行途中环境发生变化（%s）；原结果：%s" % ("、".join(dict.fromkeys(changed)), result.reason)
    return results


class _Live:
    """边跑边读事件文件，让看板和进度行显示每个用例的真实状态，而不是整批一起变化。"""

    def __init__(self, context, cases, path):
        self.context, self.path, self.offset = context, path, 0
        self.cases = {c.name: c for c in cases}
        self.current, self.since, self.ended = None, 0.0, 0

    def deadline(self, overall):
        """一批里只看正在跑的那个用例的时限；用整批总和的话，卡住一个要等很久才能发现。全部结束后给一分钟收尾。"""
        if self.current:
            return self.since + self.context.timeout_of(self.current)
        return min(overall, self.since + 60) if self.ended >= len(self.cases) else overall

    def read(self):
        try:
            with open(self.path, "rb") as stream:
                stream.seek(self.offset)
                data = stream.read()
        except OSError:
            return
        end = data.rfind(b"\n") + 1
        self.offset += end
        for line in data[:end].splitlines():
            if not line.startswith((b'{"e":"start"', b'{"e":"end"')):
                continue
            try:
                event = json.loads(line)
            except ValueError:
                continue
            case = self.cases.get(event["case"])
            if case:
                self.current, self.since = (case if event["e"] == "start" else None), time.time()
                self.ended += event["e"] == "end"
                self.context.live(case, None if event["e"] == "start" else FAILED if event["failed"] else PASSED, event.get("seconds"))


def _crashed(process, path, folder, search):
    """进程内的处理程序写下「类型 异常码 线程号 异常指针」后停住，等这里取现场。"""
    text = ""
    for _ in range(50):
        with open(path, encoding="utf-8", errors="replace") as stream:
            text = stream.read()
        if text.endswith("\n"):
            break
        time.sleep(0.02)
    parts = text.split()
    kind, code, tid, pointers = (parts + ["?", "0", "0", "0"])[:4]
    exception = (int(tid), int(pointers, 16))
    dump = os.path.join(folder, "crash.dmp")
    stacks.write_dump(process.handle, process.pid, dump, exception)
    return {"kind": kind, "code": int(code, 16), "threads": stacks.capture(process.handle, process.pid, search, exception), "dump": dump}


def _stack_text(diagnosis):
    # 空闲的线程池线程没有信息量，不占用摘要。
    return [{"tid": t["tid"], "crashed": t["crashed"], "main": bool(t.get("main")), "frames": diagnose.interesting(t["frames"])}
            for t in diagnosis.get("threads", []) if t["crashed"] or t.get("main") or not stacks.idle(t["frames"])]


def _judge(context, program, cases, folder, text, code, killed, diagnosis, elapsed, limit):
    if program.batch:
        return _judge_events(context, cases, folder, text, code, killed, diagnosis, limit)
    case = cases[0]
    found = diagnose.failures(text, context.locator)
    more = {"checks": None, "failures": found, "started": time.time() - elapsed}
    last = diagnose.tail(text, 1)
    if killed == "crash":
        return [Result(case, CRASHED, elapsed, step=last[0][:300] if last else "", reason=_crash_reason(diagnosis),
                       threads=_stack_text(diagnosis), dump=diagnosis.get("dump"), note=diagnosis.get("note"), **more)]
    if killed == "timeout":
        return [Result(case, TIMEOUT, elapsed, step=last[0][:300] if last else "没有任何输出", reason="超过 %d 秒仍未结束" % limit,
                       threads=_stack_text(diagnosis), dump=diagnosis.get("dump"), **more)]
    if code == 0:
        return [Result(case, PASSED, elapsed, **more)]
    extra = diagnose.artifact_failures(os.path.join(folder, "out"))
    if extra:
        more["artifacts"] = [{"path": p, "lines": lines, "count": count} for p, lines, count in extra]
    if found:
        reason = "%d 条检查未通过（退出码 %d）" % (len(found), code)
    elif extra:
        reason = "检查未通过，明细在用例自己的日志里（退出码 %d）" % code
    else:
        reason = MISSING_REASON + "：用例只返回了退出码 %d，没有说明是哪一项；应修正用例的输出" % code
        more["tail"] = diagnose.tail(text)
    return [Result(case, FAILED, elapsed, step=last[0][:300] if last else "", reason=reason, **more)]


def _crash_reason(diagnosis):
    kind = diagnosis.get("kind", "")
    text = {"abort": "程序主动中止（abort 或未捕获异常）", "purecall": "调用了纯虚函数", "invalid": "CRT 无效参数"}.get(kind)
    return text or stacks.crash_name(diagnosis.get("code", 0))


def _judge_events(context, cases, folder, text, code, killed, diagnosis, limit):
    """Catch2 程序逐个报告用例。崩溃或超时只算在正在跑的那个头上，后面的重新排队。"""
    by_name = {c.name: c for c in cases}
    results, current, failed, steps, visuals, started = [], None, [], [], [], time.time()
    for event in diagnose.read_events(os.path.join(folder, "events.jsonl")):
        kind = event.get("e")
        if kind == "start":
            current, failed, steps, visuals, started = by_name.get(event["case"]), [], [], [], event.get("t", time.time())
        elif kind == "step":
            steps = event.get("path", [])
        elif kind == "fail":
            failed.append({k: event.get(k) for k in ("message", "expression", "actual", "place", "steps", "info") if event.get(k)})
        elif kind == "visual":
            visuals.append(event)
        elif kind == "end" and current:
            missing = [v["name"] for v in visuals if not v.get("different")]
            state = FAILED if event.get("failed") else WAITING if missing else PASSED
            # complete 表示用例跑到了结尾，画面清单可信。
            more = {"checks": event.get("passed", 0) + event.get("failed", 0), "started": started, "complete": True}
            reason = ""
            if state == PASSED and event.get("skipped"):
                state, reason = SKIPPED, "用例自己跳过了检查（SKIP），没有得出结论"
            elif state == PASSED and not more["checks"]:
                state, reason, failed = FAILED, "用例没有执行任何检查", [{"message": "用例没有执行任何检查"}]
            if visuals:
                more["visuals"] = visuals
            if state == FAILED:
                more["failures"] = failed[:20] + ([{"message": "…另有 %d 条，见完整输出" % (len(failed) - 20)}] if len(failed) > 20 else [])
                extra = diagnose.artifact_failures(os.path.join(folder, "out"))
                if extra:
                    more["artifacts"] = [{"path": p, "lines": lines, "count": count} for p, lines, count in extra]
                if len(cases) == 1 and any(MISSING_REASON in f.get("message", "") for f in failed):
                    # 用例自己没说清是哪一项时，把它打印过的失败行一并带上；一行都没有就附最后的输出。
                    # 多个用例共用一份输出时分不清是谁打印的，不附；Catch2 自己的汇总行也不算。
                    printed = [f for f in diagnose.failures(text, context.locator) if not f["message"].endswith("): FAILED:")]
                    more["failures"] += printed
                    if not printed and not extra:
                        more["tail"] = diagnose.tail(text)
            results.append(Result(current, state, event.get("seconds", 0.0), step=" › ".join(steps),
                                  reason=reason or "%d 条检查未通过" % event.get("failed", 0) if state in (FAILED, SKIPPED) else
                                  "%d 个画面还没有基准图，等待核对" % len(missing) if missing else "", **more))
            current = None
    done = {r.case.id for r in results}
    if current is None and len(done) < len(cases) and (killed or not results or code and not any(r.state == FAILED for r in results)):
        # 还没报告开始就退出，或者正常退出却一个用例都没报告：算在第一个没跑的用例上，否则会无限重排。
        current = next(c for c in cases if c.id not in done)
    elif current is None and (killed or code and not any(r.state == FAILED for r in results)):
        # 用例都报告结束了，进程却在收尾时崩溃、卡住或以错误码退出，算在最后一个用例上，不能当作通过。
        last = results.pop()
        current, started = last.case, last.started
        failed = (last.detail.get("failures") or []) + [{"message": "用例检查已全部结束，问题出在进程收尾阶段（静态对象析构、后台线程退出等）"}]
    if current is not None:
        seconds = time.time() - started
        common = {"failures": failed, "threads": _stack_text(diagnosis), "dump": diagnosis.get("dump"), "started": started, "step": " › ".join(steps)}
        memory = _asan_report(text)
        if memory:
            results.append(Result(current, CRASHED, seconds, reason="内存错误：" + memory[0], tail=memory[1], **common))
        elif killed == "timeout":
            results.append(Result(current, TIMEOUT, seconds, reason="超过 %d 秒仍未结束" % context.timeout_of(current), **common))
        elif killed == "crash":
            results.append(Result(current, CRASHED, seconds, reason=_crash_reason(diagnosis), note=diagnosis.get("note"), **common))
        else:
            results.append(Result(current, FAILED, seconds, reason="进程中途退出（退出码 %d），用例没有报告结束" % code,
                                  tail=diagnose.tail(text), **common))
    return results


def tidy(folder, passed, keep):
    """通过的用例只留摘要；失败的保留现场，但清掉空目录。"""
    if passed and not keep:
        shutil.rmtree(folder, ignore_errors=True)
        return
    for name in ("tmp", "out"):
        try:
            os.rmdir(os.path.join(folder, name))
        except OSError:
            pass


def dump_json(path, value):
    with open(path, "w", encoding="utf-8") as stream:
        json.dump(value, stream, ensure_ascii=False, indent=1, default=str)
