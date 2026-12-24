"""结果呈现：命令行摘要、JSON、JUnit XML。摘要要让人不打开日志就知道哪一项、为什么。"""
import os
import xml.etree.ElementTree as X

from .environment import describe
from .store import BAD, CRASHED, ENVIRONMENT, FAILED, FLAKY, LABELS, PASSED, SKIPPED, TIMEOUT, WAITING

MARKS = {PASSED: "✓", FAILED: "✗", CRASHED: "✗", TIMEOUT: "✗", FLAKY: "~", ENVIRONMENT: "○", WAITING: "○", SKIPPED: "○"}


def seconds(value):
    return "%.1f 秒" % value if value < 60 else "%d 分 %02d 秒" % divmod(int(value), 60)


def failure_block(result, reproduce, root, limit=6):
    """单个失败的固定格式摘要。"""
    detail = result.detail
    lines = ["%s %s  %s  %s" % (MARKS[result.state], LABELS[result.state], result.case.id, seconds(result.seconds)), "  原因: " + result.reason]
    for item in (detail.get("failures") or [])[:limit]:
        lines.append("  检查: " + (item.get("message") or item.get("expression") or ""))
        if item.get("expression") and item.get("message"):
            lines.append("    表达式: " + item["expression"])
        if item.get("actual"):
            lines.append("    实际: " + item["actual"])
        for note in item.get("info") or []:
            lines.append("    说明: " + note)
        if item.get("steps"):
            lines.append("    步骤: " + " › ".join(item["steps"]))
        if item.get("place"):
            lines.append("    位置: " + item["place"])
    more = len(detail.get("failures") or []) - limit
    if more > 0:
        lines.append("  另有 %d 条检查未通过，见 JSON" % more)
    changed = [v for v in detail.get("visuals") or [] if v.get("different")]
    for item in changed[:3]:
        lines.append("  画面 %s：" % item["name"] + "，".join("%s %s" % (label, relative(item[key], root)) for key, label in
                     (("expected", "基准"), ("actual", "实际"), ("diff", "差异")) if item.get(key)))
    if len(changed) > 3:
        lines.append("  另有 %d 个画面不同，见看板" % (len(changed) - 3))
    for item in detail.get("artifacts") or []:
        lines.append("  明细: %s（%d 行失败记录）" % (relative(item["path"], root), item["count"]))
        lines += ["    " + text for text in item["lines"][:limit]]
    if result.step and not detail.get("failures"):
        lines.append("  最后步骤: " + result.step)
    for thread in (detail.get("threads") or [])[:1 if result.state == CRASHED else 6]:
        lines.append("  %s线程 %s:" % ("崩溃" if thread["crashed"] else "主" if thread.get("main") else "", thread["tid"]))
        lines += ["    " + frame for frame in thread["frames"][:12]]
    if detail.get("note"):
        lines.append("  注意: " + detail["note"])
    if detail.get("retry"):
        lines.append("  复跑: " + detail["retry"])
    if detail.get("covered"):
        lines.append("  遮挡窗口: " + "、".join(detail["covered"]))
    if detail.get("tail") and not detail.get("failures"):
        memory = result.reason.startswith("内存错误")
        lines.append("  报告:" if memory else "  最后输出:")
        lines += ["    " + text[:200] for text in (detail["tail"][:16] if memory else detail["tail"][-12:])]
    if detail.get("environment"):
        lines.append("  环境: " + describe(detail["environment"]))
    if detail.get("output"):
        lines.append("  完整输出: " + relative(detail["output"], root))
    if detail.get("dump") and os.path.exists(detail["dump"]):
        lines.append("  转储: " + relative(detail["dump"], root))
    lines.append("  重现: " + reproduce)
    return "\n".join(lines)


def relative(path, root):
    try:
        return os.path.relpath(path, root).replace("\\", "/")
    except ValueError:
        return path


def junit(path, name, results, elapsed):
    """标准 JUnit XML，便于接入现成的查看工具。"""
    suite = X.Element("testsuite", name=name, tests=str(len(results)), time="%.3f" % elapsed,
                      failures=str(sum(r.state in (FAILED, FLAKY) for r in results)),
                      errors=str(sum(r.state in (CRASHED, TIMEOUT) for r in results)),
                      skipped=str(sum(r.state in (ENVIRONMENT, WAITING, SKIPPED) for r in results)))
    for result in results:
        folder, _, leaf = result.case.id.partition("/")
        node = X.SubElement(suite, "testcase", classname=folder, name=leaf, time="%.3f" % result.seconds)
        if result.state in BAD:
            text = "\n".join((f.get("place") or "") + " " + (f.get("message") or f.get("expression") or "") for f in result.detail.get("failures") or [])
            X.SubElement(node, "failure" if result.state in (FAILED, FLAKY) else "error", message=_clean(result.reason), type=result.state).text = _clean(text)
        elif result.state != PASSED:
            X.SubElement(node, "skipped", message=_clean(result.reason))
    X.ElementTree(suite).write(path, encoding="utf-8", xml_declaration=True)


def _clean(text):
    return "".join(c if c in "\t\n\r" or ord(c) >= 32 else "?" for c in text)


def as_dict(result):
    return {"case": result.case.id, "title": result.case.title, "tags": sorted(result.case.tags), "state": result.state,
            "label": LABELS[result.state], "seconds": round(result.seconds, 3), "attempt": result.attempt, "step": result.step,
            "reason": result.reason, "checks": result.checks, "memory": round(result.memory), "cpu": round(result.cpu, 2), **result.detail}
