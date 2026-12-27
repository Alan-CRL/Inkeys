#!/usr/bin/env python3
"""E1 静态门禁 v2（G1 单一所有者、G4 门禁表达式、G7 E0→E1 差异块冻结）。G0 只用于 E0 阶段，E1 起不再适用。
后端 Initialize/Shutdown 只由 Host 调用（RAII，不在 E1 范围），名字与缓存等对象重名，G1 不检查。

用法：
  python -I e1_gates.py <repo> <e0-tree>             校验
  python -I e1_gates.py <repo> <e0-tree> --freeze    生成 E0→E1 的 DC 差异块清单（需审阅后把 SHA-256 写入本脚本）
<e0-tree>：E0 完成状态的文件树（基线提交 + E0 补丁复原）。
"""
import difflib
import hashlib
import json
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
MANIFEST = os.path.join(HERE, "e1_blocks.json")
APPROVED_E1_SHA256 = "756945e6ae537906defe431f187ba67e0f16a86dc491f31b02c4f88f2f7656fc"
# E1 审定时的仲裁器与 DC 模块接口（LF 规范化后 SHA-256）；E1 阶段门禁，E2a 起由各阶段门禁接管。
APPROVED_FILES = {
    "Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl": "c50873466643e0ea4a02acdc6da57b96aa63d432d4c5a1cebd26aa7655f9f082",
    "Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cppm": "0a36d4b9372c2b29e39261d77b522c93cb3482f82ef030e4bf398e1c4d9ad47f",
}
D3 = "Inkeys/Inkeys/Drawing/Draw3/"
DC = D3 + "Draw3.DrawingController.cpp"
DCM = D3 + "Draw3.DrawingController.cppm"
CALLS = re.compile(r"(\.|->)\s*(AttachPointerId|DetachPointer|StopFeedback|TickContinuous|PlayDiscrete|LogDiagnosticsSnapshot)\s*\(")
BACKEND_SETENABLED = re.compile(r"(\.|->)\s*SetEnabled\s*\(")
# 基线（ed2c8292）中的门禁表达式 → 当前适配器中承接它的函数。
GATES = [
    ("FrameContinuousAllowed", r"const bool continuousAllowed = (.*?);\n\t+// 绘制开关不作废"),
    ("CanvasGateOpen", r"hapticCanvasRevision == window_\.HapticPointerRevision\(\) && (\(hapticPenContacts\(\) <= 1\) &&.*?);\n\t+\};"),
    ("ClickGateClosed", r"if \((!active\.empty\(\) \|\| canvasPan\.HasContacts\(\) \|\| input_\.HasQuarantinedContacts\(\))\) \{ HapticDiagnostics::Log\(\"click_gate\""),
]


def read(path):
    with open(path, "rb") as f:
        data = f.read().decode("utf-8", errors="replace").replace("\r\n", "\n")
    return data[1:] if data.startswith("﻿") else data


def norm(text):
    return re.sub(r"\s+", " ", text).strip()


def blocks(e0_text, cur_text):
    old, new = e0_text.split("\n"), cur_text.split("\n")
    out = []
    for group in difflib.SequenceMatcher(None, old, new, autojunk=False).get_grouped_opcodes(3):
        a1, a2, b1, b2 = group[0][1], group[-1][2], group[0][3], group[-1][4]
        out.append(["\n".join(old[a1:a2]), "\n".join(new[b1:b2])])
    return out


def main():
    repo, e0 = sys.argv[1], sys.argv[2]
    dc, dcm = read(os.path.join(repo, DC)), read(os.path.join(repo, DCM))
    e0_dc = read(os.path.join(e0, DC))
    if "--freeze" in sys.argv:
        with open(MANIFEST, "w", encoding="utf-8", newline="\n") as f:
            json.dump(blocks(e0_dc, dc), f, ensure_ascii=False, indent=1)
        with open(MANIFEST, "rb") as f:
            print(f"NOT APPROVED: review {MANIFEST}, then set APPROVED_E1_SHA256 = \"{hashlib.sha256(f.read()).hexdigest()}\"")
        return 0
    errors = []

    # G1：DC 不持有、不调用后端。
    if re.search(r"\bhaptics_\b", dc + dcm):
        errors.append("G1: DrawingController still references haptics_")
    for name, text in ((DC, dc), (DCM, dcm)):
        for n, line in enumerate(text.split("\n"), 1):
            if CALLS.search(line):
                errors.append(f"G1: backend-style call in {name}:{n}: {line.strip()[:120]}")
            if "IHapticBackend" in line and "IHapticBackend* haptics" not in line:
                errors.append(f"G1: IHapticBackend outside the ctor parameter in {name}:{n}: {line.strip()[:120]}")
            if BACKEND_SETENABLED.search(line) and "hapticClicks" not in line:
                errors.append(f"G1: SetEnabled call in {name}:{n}: {line.strip()[:120]}")

    # G4：适配器函数的完整返回表达式与基线门禁表达式逐字（规范空白）相同。
    base = subprocess.run(["git", "-C", repo, "show", "ed2c8292:" + DC], capture_output=True, check=True).stdout.decode("utf-8").replace("\r\n", "\n")
    for function, pattern in GATES:
        m = re.search(pattern, base, re.S)
        if not m:
            errors.append(f"G4: base expression for {function} not found (script out of date)")
            continue
        body = re.search(r"\b" + function + r"\(\) override\s*\{\s*return (.*?);\s*\}", dc, re.S)
        if not body:
            errors.append(f"G4: adapter function {function} not found")
        elif norm(body.group(1)) != norm(m.group(1)):
            errors.append(f"G4: {function} differs from base\n    base: {norm(m.group(1))}\n    now : {norm(body.group(1))}")

    # G7：E0→E1 的 DC 差异块必须与已审定清单逐字相同。
    current = json.dumps(blocks(e0_dc, dc), ensure_ascii=False, indent=1)
    with open(MANIFEST, "rb") as f:
        raw = f.read()
    if hashlib.sha256(raw).hexdigest() != APPROVED_E1_SHA256:
        errors.append("G7: e1_blocks.json is not the approved manifest")
    if current != raw.decode("utf-8"):
        errors.append("G7: E0→E1 DrawingController diff differs from the approved block manifest")

    for path, pinned in APPROVED_FILES.items():
        digest = hashlib.sha256(read(os.path.join(repo, path)).encode("utf-8")).hexdigest()
        if digest != pinned:
            errors.append(f"G7: {path} is not the approved E1 version ({digest})")

    if errors:
        print("E1 GATES FAIL")
        for e in errors:
            print(" -", e)
        return 1
    print("E1 GATES PASS (G1, G4, G7)")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as error:
        print(f"E1 GATES FAIL: {error}")
        sys.exit(2)
