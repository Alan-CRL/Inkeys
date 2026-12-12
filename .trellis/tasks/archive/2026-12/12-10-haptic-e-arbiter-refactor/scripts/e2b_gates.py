#!/usr/bin/env python3
"""E2b 静态门禁（G1 单一所有者、G4 门禁表达式、G7 E2a→E2b 差异块冻结）。

用法：
  python -I e2b_gates.py <repo> <e2a-tree>             校验
  python -I e2b_gates.py <repo> <e2a-tree> --freeze    生成 E2a→E2b 的 DC 差异块清单（审阅后把 SHA-256 写入本脚本）
<e2a-tree>：E2a 完成状态（Codex r4 批准）的文件树，只需 DC 的 .cpp / .cppm。
"""
import difflib
import hashlib
import json
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
MANIFEST = os.path.join(HERE, "e2b_blocks.json")
# 实机 12-11 修正：适配器新增环境切换、门禁重置与补登记方法（块 0、2），封口改为保留同窗候选，重新冻结。
# 实机 12-12：取消进入白板补发，适配器删去环境切换方法与切换进行中指针（块 0、2），重新冻结。
# 实机 12-12（第四轮前）：激光笔合格（门禁去 Laser 实参、hapticEligible 不排除 Laser）、形状编辑拖动登记与适配器 ShapeDragCursor，重新冻结。
APPROVED_E2B_SHA256 = "12bc554aeab86329044212f56c39eeaf17c53d22baec51dec68d4e1031c09c23"
D3 = "Inkeys/Inkeys/Drawing/Draw3/"
DC = D3 + "Draw3.DrawingController.cpp"
DCM = D3 + "Draw3.DrawingController.cppm"
CALLS = re.compile(r"(\.|->)\s*(AttachPointerId|DetachPointer|StopFeedback|TickContinuous|PlayDiscrete|LogDiagnosticsSnapshot)\s*\(")
BACKEND_SETENABLED = re.compile(r"(\.|->)\s*SetEnabled\s*\(")
# 基线（ed2c8292）中的门禁表达式 → 当前适配器中承接它的函数（E2a、E2b 不改这两项）。
GATES = [
    ("FrameContinuousAllowed", r"const bool continuousAllowed = (.*?);\n\t+// 绘制开关不作废"),
    ("CanvasGateOpen", r"hapticCanvasRevision == window_\.HapticPointerRevision\(\) && (\(hapticPenContacts\(\) <= 1\) &&.*?);\n\t+\};"),
]
# W4 审定的 Click 门禁（转移表 §1、§6.4）。
CLICK_GATE = "UnfinishedEligiblePen() || canvasPan.HasContacts() || input_.HasQuarantinedContacts()"
UNFINISHED_BODY = "for (const auto* runtime : active) if (runtime && !runtime->ended && runtime->hapticEligible) return true; return false;"


def read(path):
    with open(path, "rb") as f:
        data = f.read().decode("utf-8", errors="replace").replace("\r\n", "\n")
    return data[1:] if data.startswith("﻿") else data


def norm(text):
    return re.sub(r"\s+", " ", text).strip()


def blocks(old_text, new_text):
    old, new = old_text.split("\n"), new_text.split("\n")
    out = []
    for group in difflib.SequenceMatcher(None, old, new, autojunk=False).get_grouped_opcodes(3):
        a1, a2, b1, b2 = group[0][1], group[-1][2], group[0][3], group[-1][4]
        out.append(["\n".join(old[a1:a2]), "\n".join(new[b1:b2])])
    return out


def main():
    repo, e1 = sys.argv[1], sys.argv[2]  # e1：E2a 树（变量名沿用）
    dc, dcm = read(os.path.join(repo, DC)), read(os.path.join(repo, DCM))
    e1_dc, e1_dcm = read(os.path.join(e1, DC)), read(os.path.join(e1, DCM))
    if "--freeze" in sys.argv:
        with open(MANIFEST, "w", encoding="utf-8", newline="\n") as f:
            json.dump(blocks(e1_dc, dc), f, ensure_ascii=False, indent=1)
        with open(MANIFEST, "rb") as f:
            print(f"NOT APPROVED: review {MANIFEST}, then set APPROVED_E2B_SHA256 = \"{hashlib.sha256(f.read()).hexdigest()}\"")
        return 0
    errors = []

    # G1：DC 不持有、不调用后端。
    if re.search(r"\bhaptics_\b", dc + dcm):
        errors.append("G1: DrawingController references haptics_")
    for name, text in ((DC, dc), (DCM, dcm)):
        for n, line in enumerate(text.split("\n"), 1):
            if CALLS.search(line):
                errors.append(f"G1: backend-style call in {name}:{n}: {line.strip()[:120]}")
            if "IHapticBackend" in line and "IHapticBackend* haptics" not in line:
                errors.append(f"G1: IHapticBackend outside the ctor parameter in {name}:{n}: {line.strip()[:120]}")
            if BACKEND_SETENABLED.search(line) and "hapticClicks" not in line:
                errors.append(f"G1: SetEnabled call in {name}:{n}: {line.strip()[:120]}")

    # G4：未改的门禁与基线逐字相同；Click 门禁为 W4 审定表达式。
    base = subprocess.run(["git", "-C", repo, "show", "ed2c8292:" + DC], capture_output=True, check=True).stdout.decode("utf-8").replace("\r\n", "\n")
    for function, pattern in GATES:
        m = re.search(pattern, base, re.S)
        body = re.search(r"\b" + function + r"\(\) override\s*\{\s*return (.*?);\s*\}", dc, re.S)
        if not m or not body:
            errors.append(f"G4: {function} not found (script out of date)")
        # 实机 12-12 用户裁定：激光笔也播连续波形，门禁去掉 Laser 实参（ContinuousAllowed 同步删参），其余逐字不变。
        elif norm(body.group(1)) != norm(m.group(1)).replace("window_.ActiveTool() == DrawingTool::Laser, ", ""):
            errors.append(f"G4: {function} differs from base\n    base: {norm(m.group(1))}\n    now : {norm(body.group(1))}")
    body = re.search(r"\bClickGateClosed\(\) override\s*\{\s*return (.*?);\s*\}", dc, re.S)
    if not body or norm(body.group(1)) != norm(CLICK_GATE):
        errors.append("G4: ClickGateClosed is not the approved W4 expression")
    body = re.search(r"\bUnfinishedEligiblePen\(\) override\s*\{(.*?)\n\t+\}", dc, re.S)
    if not body or norm(body.group(1)) != norm(UNFINISHED_BODY):
        errors.append("G4: UnfinishedEligiblePen is not the approved body")

    # G7：E2a→E2b 的 DC 差异块与已审定清单逐字相同；DC 模块接口不变。
    current = json.dumps(blocks(e1_dc, dc), ensure_ascii=False, indent=1)
    if not os.path.exists(MANIFEST):
        errors.append("G7: e2b_blocks.json missing (run --freeze and review)")
    else:
        with open(MANIFEST, "rb") as f:
            raw = f.read()
        if hashlib.sha256(raw).hexdigest() != APPROVED_E2B_SHA256:
            errors.append("G7: e2b_blocks.json is not the approved manifest")
        if current != raw.decode("utf-8"):
            errors.append("G7: E2a→E2b DrawingController diff differs from the approved block manifest")
    if dcm != e1_dcm:
        errors.append("G7: DrawingController.cppm changed in E2b")

    if errors:
        print("E2B GATES FAIL")
        for e in errors:
            print(" -", e)
        return 1
    print("E2B GATES PASS (G1, G4, G7)")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as error:
        print(f"E2B GATES FAIL: {error}")
        sys.exit(2)
