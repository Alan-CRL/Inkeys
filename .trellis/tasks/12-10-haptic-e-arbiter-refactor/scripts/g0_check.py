#!/usr/bin/env python3
"""G0 静态门禁 v2（E0）：生产代码剥离批准的接缝后，必须与基线提交逐字相同。

用法：
  python -I g0_check.py <repo> [--base ed2c8292]            校验
  python -I g0_check.py <repo> --freeze                      仅首次：把非 DC 生产文件的接缝块冻结到 g0_seams.json
  python -I g0_check.py <repo> --self-test                   用反例验证门禁会拒绝未批准改动

规则（可达性表 §7、§9.4、§9.8；Codex E0 审核 r1 阻塞 2）：
- 枚举整个 Inkeys/ 下的已改与未跟踪文件；只允许清单内的生产文件与测试文件，其余任何改动即失败；git 失败即失败。
- DrawingController.cpp：逐行剥离严格格式的轨迹标记、Site 标记、else 结果标记、固定接缝行（Park、trace_ 赋值、宏定义），
  并按固定次数逆向替换 5 处时钟、4 处返回边界注入、诊断指针条件与类型替换；结果须与基线逐字相同。
  标记参数不得含赋值 / 自增 / 自减，函数调用只允许白名单。
- 其余生产文件（.cppm、WindowControl、HapticRequest.h、HapticFeedback.cppm、IdtMain.cpp）：接缝块逐字冻结在 g0_seams.json，
  逆向替换后须与基线逐字相同。
"""
import json
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SEAMS_PATH = os.path.join(HERE, "g0_seams.json")
D3 = "Inkeys/Inkeys/Drawing/Draw3/"
DC = D3 + "Draw3.DrawingController.cpp"
# IdtMain.cpp：只允许 --draw3-haptic-trace-test 自检入口（可达性表 §7 白名单）。
FROZEN_FILES = [
    D3 + "Draw3.DrawingController.cppm",
    D3 + "Draw3.WindowControl.cpp",
    D3 + "Draw3.WindowControl.cppm",
    D3 + "Draw3.HapticRequest.h",
    D3 + "Draw3.HapticFeedback.cppm",
    "Inkeys/IdtMain.cpp",
    # 测试源同样编入正式程序：只允许冻结的 include / import / .inl 包含行与入口声明。
    D3 + "Draw3.HiddenWindowTest.cpp",
    D3 + "Draw3.HiddenWindowTest.h",
]
# 新增的测试源（整文件编入正式程序）：内容按 SHA-256 固定，变化须审阅后更新。
PINNED_NEW_FILES = {
    D3 + "Draw3.HapticTraceTests.inl": "e6936ffd32b19baf6fa6a07d945a4a0f3fbfd635aea9e64646246ef525e4c075",
}
TEST_FILES = set(PINNED_NEW_FILES)

MACRO_BLOCK = [
    "// 触觉轨迹自检接缝（E0）：trace_ 为空（生产）时不执行；参数只读已有值，不改变求值顺序。",
    "#define HAPTIC_TRACE(...) do { if (trace_) trace_->Mark(::Inkeys::Drawing::Draw3::Haptics::TraceEvent{ __VA_ARGS__ }); } while (false)",
    "#define HAPTIC_TRACE_SITE(site) HAPTIC_TRACE(.point = ::Inkeys::Drawing::Draw3::Haptics::TracePoint::Site, .a = (site))",
    "",
]
EXACT_SEAM_LINES = {
    "if (trace_) trace_->Park(); // 触觉轨迹自检步进锁：循环顶部不持锁；生产为空不执行。",
    "trace_ = observer_.hapticTrace; // 触觉轨迹自检接缝；生产为空。",
    "else HAPTIC_TRACE(.point = Haptics::TracePoint::PointerEndResult, .b = 0);",
}
# (新文本, 旧文本, 次数)
DC_REVERSE = [
    ("(HapticDiagnostics::Enabled() || trace_) ? &dropped : nullptr", "HapticDiagnostics::Enabled() ? &dropped : nullptr", 1),
    ("((trace_ && trace_->Inject(Haptics::TraceInject::CompositionChange)) ? false : presentation_.RefreshAfterCompositionChanged())",
     "presentation_.RefreshAfterCompositionChanged()", 1),
    ("((trace_ && trace_->Inject(Haptics::TraceInject::ManualCanvas)) ? false : presentation_.PrepareManualCanvas(selectionMode, forceFullPresent))",
     "presentation_.PrepareManualCanvas(selectionMode, forceFullPresent)", 1),
    ("(trace_ && trace_->Inject(Haptics::TraceInject::LatencyTripped)) || latencyWait.state == FrameLatencyWaitState::Tripped",
     "latencyWait.state == FrameLatencyWaitState::Tripped", 1),
    ("(trace_ && trace_->Inject(Haptics::TraceInject::UlwFailed)) || ulwFrame.failed", "ulwFrame.failed", 1),
    ("hapticNow()", "GetTickCount64()", 5),
    ("IHapticBackend* haptics", "PenHapticFeedback* haptics", 1),
]
MARK_RE = re.compile(r"^\t*HAPTIC_TRACE\(\.point = Haptics::TracePoint::[A-Za-z]+(, \.(a|b|c|value|object|text) = [^;]+)*\);$")
SITE_RE = re.compile(r"^\t*HAPTIC_TRACE_SITE\((\d+)\);$")
MARK_CALLS = {"get", "ContactId", "static_cast"}
# 已审定的接缝清单（g0_seams.json）的 SHA-256；清单变化即失败。重新冻结后须人工审阅新块再更新此值。
APPROVED_SEAMS_SHA256 = "04d955970fdb17788853c1275f3524015b530acc4207a9236c8e88f5a5ba5316"


def git(repo, *args, allow_fail=False):
    result = subprocess.run(["git", "-C", repo, *args], capture_output=True)
    if result.returncode != 0 and not allow_fail:
        raise RuntimeError(f"git {' '.join(args)} failed: {result.stderr.decode('utf-8', 'replace')}")
    return result.stdout


def text_of(data):
    # 仓库为 text=auto：基线（git show）为 LF，工作树为 CRLF；统一按 LF 比较（编码与换行另由 BOM/CRLF 检查负责）。
    s = data.decode("utf-8").replace("\r\n", "\n")
    return s[1:] if s.startswith("\ufeff") else s


def base_text(repo, base, path):
    return text_of(git(repo, "show", f"{base}:{path}"))


def work_text(repo, path):
    with open(os.path.join(repo, path), "rb") as f:
        return text_of(f.read())


def mark_args_ok(line):
    body = re.sub(r'"[^"\\]*"', '""', line.strip())
    inner = body[len("HAPTIC_TRACE("):-2]
    # 设计符之外不得出现赋值；不得自增 / 自减 / 复合赋值。
    without_designators = re.sub(r"(^|, )\.(point|a|b|c|value|object|text) = ", r"\1", inner)
    if re.search(r"(\+\+|--|[^=!<>]=[^=]|[+\-*/%&|^]=)", without_designators):
        return False
    for call in re.findall(r"([A-Za-z_][A-Za-z0-9_]*)\s*[(<]", without_designators):
        if call not in MARK_CALLS and call not in {"InputDeviceType", "ContactPhase"}:
            return False
    return True


def strip_dc(new, errors):
    lines = new.split("\n")
    out = []
    i = 0
    macro_found = False
    sites = []
    def after_braceless_control():
        # 紧邻的上一条保留行以 ')' 结尾（if/for/while 条件末行）或为单独的 else：插入行会成为其受控语句。
        previous = out[-1].strip() if out else ""
        return previous.endswith(")") or previous == "else"

    while i < len(lines):
        line = lines[i]
        if lines[i:i + len(MACRO_BLOCK)] == MACRO_BLOCK:
            macro_found = True
            i += len(MACRO_BLOCK)
            continue
        stripped = line.strip()
        if stripped in EXACT_SEAM_LINES:
            i += 1
            continue
        is_seam = stripped in EXACT_SEAM_LINES or SITE_RE.match(line) or MARK_RE.match(line)
        if is_seam and not stripped.startswith("else ") and after_braceless_control():
            errors.append(f"DC: seam line placed as the body of a braceless control statement: {stripped}")
        m = SITE_RE.match(line)
        if m:
            site = int(m.group(1))
            if not 1 <= site <= 21:
                errors.append(f"DC: site out of range: {stripped}")
            sites.append(site)
            i += 1
            continue
        if MARK_RE.match(line):
            if not mark_args_ok(line):
                errors.append(f"DC: trace mark has side effects or calls: {stripped}")
            i += 1
            continue
        if "HAPTIC_TRACE" in line or "trace_" in line and not any(n in line for n, _, _ in DC_REVERSE):
            errors.append(f"DC: unapproved seam form: {stripped}")
        out.append(line)
        i += 1
    if not macro_found:
        errors.append("DC: macro block missing or altered (null guard must stay exact)")
    text = "\n".join(out)
    for new_text, old_text, count in DC_REVERSE:
        found = text.count(new_text)
        if found != count:
            errors.append(f"DC: expected {count} x '{new_text[:60]}', found {found}")
        text = text.replace(new_text, old_text)
    expected_sites = set(range(1, 22)) - {6, 14}
    if set(sites) != expected_sites:
        errors.append(f"DC: site marks {sorted(set(sites))} != expected {sorted(expected_sites)}")
    return text


def check(repo, base, errors, overrides=None):
    overrides = overrides or {}
    # 枚举整个仓库（产品工程也直接编译 Inkeys/ 以外的源）；只放行任务文档与基线数据目录。
    changed = git(repo, "diff", "--name-only", base).decode("utf-8").splitlines()
    untracked = git(repo, "ls-files", "--others", "--exclude-standard").decode("utf-8").splitlines()
    allowed = {DC, *FROZEN_FILES, *TEST_FILES}
    allowed_prefixes = (".trellis/", "InkeysHeadlessTests/data/haptic-trace/")
    for path in sorted(set(changed + untracked + list(overrides))):
        if path not in allowed and not path.startswith(allowed_prefixes):
            errors.append(f"unapproved change: {path}")
    get = lambda p: overrides.get(p, work_text(repo, p))
    import hashlib
    for path, pinned in PINNED_NEW_FILES.items():
        digest = hashlib.sha256(get(path).encode("utf-8")).hexdigest()
        if digest != pinned:
            errors.append(f"{path}: content is not the approved version (sha256 {digest} != {pinned})")
    # 规则：DC 剥离严格格式的接缝后与基线逐字相同（审定接缝的形态与参数）。
    stripped = strip_dc(get(DC), errors)
    if stripped != base_text(repo, base, DC):
        errors.append("DC: stripped content differs from base (unapproved change)")
        report_first_difference(base_text(repo, base, DC), stripped, errors)
    # 位置：全部生产文件（含 DC）的接缝按带前后各 3 行上下文的 diff 块逐字冻结；挪动 / 插入 / 改写接缝均失败。
    import hashlib
    with open(SEAMS_PATH, "rb") as f:
        raw = f.read()
    digest = hashlib.sha256(raw).hexdigest()
    if digest != APPROVED_SEAMS_SHA256:
        errors.append(f"g0_seams.json is not the approved manifest (sha256 {digest} != {APPROVED_SEAMS_SHA256})")
    seams = json.loads(raw.decode("utf-8"))
    for path in [DC, *FROZEN_FILES]:
        text = get(path)
        for new_block, old_block in seams.get(path, []):
            if text.count(new_block) != 1:
                errors.append(f"{path}: frozen seam block not found exactly once: {new_block[:80]!r}")
                continue
            text = text.replace(new_block, old_block)
        if text != base_text(repo, base, path):
            errors.append(f"{path}: content differs from base after removing frozen seams")
            report_first_difference(base_text(repo, base, path), text, errors)


def report_first_difference(a, b, errors):
    al, bl = a.split("\n"), b.split("\n")
    for n, (x, y) in enumerate(zip(al, bl)):
        if x != y:
            errors.append(f"    first difference at line {n + 1}:\n      base: {x.strip()[:120]}\n      new : {y.strip()[:120]}")
            return
    errors.append(f"    length differs: base {len(al)} lines, new {len(bl)} lines")


def freeze(repo, base):
    import difflib
    errors = []
    strip_dc(work_text(repo, DC), errors)
    if errors:
        print("refuse to freeze: DC seams violate the rules")
        for e in errors:
            print(" -", e)
        return 1
    seams = {}
    for path in [DC, *FROZEN_FILES]:
        old = base_text(repo, base, path).split("\n")
        new = work_text(repo, path).split("\n")
        blocks = []
        for group in difflib.SequenceMatcher(None, old, new, autojunk=False).get_grouped_opcodes(3):
            a1, a2, b1, b2 = group[0][1], group[-1][2], group[0][3], group[-1][4]
            # 到达文件末尾的块不再补换行（split 后末元素为空串即代表末尾换行）。
            tail_new = "" if b2 == len(new) else "\n"
            tail_old = "" if a2 == len(old) else "\n"
            blocks.append(["\n".join(new[b1:b2]) + tail_new, "\n".join(old[a1:a2]) + tail_old])
        seams[path] = blocks
    with open(SEAMS_PATH, "w", encoding="utf-8", newline="\n") as f:
        json.dump(seams, f, ensure_ascii=False, indent=1)
    import hashlib
    with open(SEAMS_PATH, "rb") as f:
        digest = hashlib.sha256(f.read()).hexdigest()
    print(f"frozen {sum(len(v) for v in seams.values())} seam blocks into {SEAMS_PATH}")
    print(f"NOT APPROVED: review the blocks, then set APPROVED_SEAMS_SHA256 = \"{digest}\" in g0_check.py")
    return 0


def self_test(repo, base):
    dc = work_text(repo, DC)
    wc = work_text(repo, D3 + "Draw3.WindowControl.cpp")
    park = "if (trace_) trace_->Park(); // 触觉轨迹自检步进锁：循环顶部不持锁；生产为空不执行。"
    braceless = "if (!drawingHapticsEnabled_ && previousDrawingHapticsEnabled && hapticCanvasBound)\n"
    else_mark = "else HAPTIC_TRACE(.point = Haptics::TracePoint::PointerEndResult, .b = 0);"
    seal_mark = "HAPTIC_TRACE(.point = Haptics::TracePoint::Seal, .a = force);"
    cases = {
        "extra statement after Park": {DC: dc.replace(park, park + " window_.RequestExit();", 1)},
        "mark with increment": {DC: dc.replace(".point = Haptics::TracePoint::Seal, .a = force", ".point = Haptics::TracePoint::Seal, .a = force++", 1)},
        "mark reads another value": {DC: dc.replace(seal_mark, "HAPTIC_TRACE(.point = Haptics::TracePoint::Seal, .a = active.size());", 1)},
        "macro null guard removed": {DC: dc.replace("do { if (trace_) trace_->Mark", "do { trace_->Mark", 1)},
        "new backend call": {DC: dc.replace(park, park + "\n\t\t\thaptics_->StopFeedback();", 1)},
        "condition changed": {DC: dc.replace("if (!continuousAllowed) window_.ResetHapticPointer();", "if (continuousAllowed) window_.ResetHapticPointer();", 1)},
        "mark between braceless if and statement": {DC: dc.replace(braceless, braceless + "\t\t\t\t\tHAPTIC_TRACE(.point = Haptics::TracePoint::ClickPass);\n", 1)},
        "else mark moved": {DC: dc.replace("\t\t\t\telse " + else_mark[5:] + "\n", "", 1).replace(seal_mark, seal_mark + "\n\t\t\t" + else_mark, 1)},
        "seam block moved": {DC: dc.replace("\t\t\t" + seal_mark + "\n", "", 1).replace("\t\t\tclearLaserTrail();\n", "\t\t\t" + seal_mark + "\n\t\t\tclearLaserTrail();\n", 1)},
        "provider returns early": {D3 + "Draw3.WindowControl.cpp": wc.replace("PointerDetails details;", "PointerDetails details; return details;", 1)},
        "unlisted production file": {D3 + "Draw3.Host.cpp": "x"},
        "change outside Inkeys/": {"inkStrokeModelerTest/draw3/uink_model.cpp": "x"},
        "global initializer in test source": {D3 + "Draw3.HiddenWindowTest.cpp":
            work_text(repo, D3 + "Draw3.HiddenWindowTest.cpp") + "\nstatic const int g_exitOnStart = (std::exit(1), 0);\n"},
        "inl content changed": {D3 + "Draw3.HapticTraceTests.inl": work_text(repo, D3 + "Draw3.HapticTraceTests.inl") + "\n// x\n"},
    }
    failed = 0
    # 规则层必须独立拒绝“无花括号 if 与语句之间插标记”（即使清单被重新生成）。
    rule_errors = []
    strip_dc(cases["mark between braceless if and statement"][DC], rule_errors)
    if not any("braceless" in e for e in rule_errors):
        print("SELF-TEST FAIL: braceless interposition passed the rule layer")
        failed += 1
    else:
        print("self-test ok: braceless interposition rejected by the rule layer")
    for name, overrides in cases.items():
        synthetic = name in ("unlisted production file", "change outside Inkeys/")
        changed = any(v != work_text(repo, k) for k, v in overrides.items() if os.path.exists(os.path.join(repo, k)) and not synthetic)
        if not changed and not synthetic:
            print(f"SELF-TEST BROKEN: mutation '{name}' did not apply")
            failed += 1
            continue
        errors = []
        check(repo, base, errors, overrides)
        if not errors:
            print(f"SELF-TEST FAIL: '{name}' was accepted")
            failed += 1
        else:
            print(f"self-test ok: '{name}' rejected")
    return failed


def main():
    repo = sys.argv[1]
    base = "ed2c8292"
    if "--base" in sys.argv:
        base = sys.argv[sys.argv.index("--base") + 1]
    if "--freeze" in sys.argv:
        return freeze(repo, base)
    if "--self-test" in sys.argv:
        return 1 if self_test(repo, base) else 0
    errors = []
    check(repo, base, errors)
    if errors:
        print("G0 FAIL")
        for e in errors:
            print(" -", e)
        return 1
    print("G0 PASS")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as error:  # git 失败等一律判失败
        print(f"G0 FAIL: {error}")
        sys.exit(2)
