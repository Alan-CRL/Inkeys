# 停留纠正 — 实施计划

每步完成后增量构建 `InkeysRepo.sln Debug|ARM64`（ARM64 原生 MSBuild，超时 ≥ 5 分钟）；改动的 C++ 文件保持 UTF-8 BOM + CRLF。

## 步骤

1. **配置与设置**：`DwellCorrection` 配置项、下发链路、`kDwellCorrectionBit`、设置行、20 种语言文案（`Scripts/i18n.ps1 sync`，需 pwsh）。
2. **停留判定**：`Draw3.DwellDetector.h` 纯类 + headless 单测（静止触发、1 s 内缓慢漂移不触发、阈值内抖动触发、离开后重新武装、各设备档 D）。
3. **识别停留模式**：`LineRecognitionInput::dwell`、`ShapeRecognitionContext::dwell`、`RecognitionJob::dwell`；单测（出锋/不规则速度的直笔可拉直、弧线与折线仍拒绝、形状放宽生效）；抬笔模式回放与基线逐条一致。
4. **停留识别线程**：第二个 worker、提交/取消/取结果、诊断行。
5. **运行时转换**：直线跟笔（5.1）、形状抓顶点或定住（5.2）、抬笔提交与进入编辑、取消路径（5.3）；运动采集锁存条件。
6. **震动**：`playCorrectionHaptic`、停留纠正与抬笔落地两处调用、来源字段、连续反馈恢复。
7. **收尾**：更新 `.trellis/spec/native-desktop/draw3-integration.md`（停留合同）、`pen-haptics.md`（纠正震动）、`shapes.md`（运行时转换进入编辑）；识别断言、回放、全量 `--no-window`；交用户实机。

## 验证命令

- 构建：`MSBuild.exe InkeysRepo.sln -p:Configuration=Debug -p:Platform=ARM64 -m`
- 识别断言：`InkeysHeadlessTests.exe --shape-recognition-only`
- 全量：`InkeysHeadlessTests.exe --no-window`（只在最后一次）
- 回放：沿用上个任务 `.trellis/.runtime/line-recognition/recog.ps1` 对三份基线日志与 10:50 日志
- `git diff --check`、BOM/CRLF 检查

## 回滚点

步骤 1–3 互不依赖运行时改动，可单独保留；步骤 5 是唯一改动绘制主路径的步骤，出问题先回退它（停留开关关闭时整条路径不进入）。

## 需要用户实机确认

阈值（各设备 D、直线 ×1.5、形状 ×1.3/−0.08）、拖直线/顶点手感、编辑模式进入、震动体感与落地震动、书写是否卡顿。

## 实施记录（2026-12-10）

### 完成内容
- 配置 `Drawing.DwellCorrection`（默认开），独立原子量下发；设置页“形状识别”分组第三项；20 种语言文案（zh-CN：停留纠正 /“书写时停笔约 1 秒，就地拉直直线或纠正形状，并可继续拖动调整。”）。
- `Draw3.DwellDetector.h`：动态窗口停留判定、设备档阈值、续接 `Restart()`。
- 识别停留模式：`LineRecognitionInput::{dwell, holdPoint}`（跳过速度证据、容差 ×1.5）、`ShapeRecognitionContext::dwell`（轮廓带 ×1.3、置信度 −0.08）、`RecognitionJob::{dwell, holdPoint}`（只纠正末项）；停留任务只写一行 `dwell_job`。
- `Draw3.DwellCorrection.inl`：第二个识别线程、建任务、取结果校验、就地转换（直线跟笔、形状抓点或定住）；抬笔按形状工具路径入库并进入编辑（入库样式改为 Shape）。
- 纠正震动：停留转换成功与抬笔纠正落地成功，`Click` + 按钮强度，按笔身份核对。
- 规范：`draw3-integration.md`、`pen-haptics.md`、`shapes.md`。

### 圆与椭圆抓取（用户 2026-12-10 追加裁定）
正圆：停在圆周任意处抓半径点（旋转到半径点方向并按比例换算，不跳）；椭圆：长短轴四个端点抓对应轴点（另一侧中心对称）；其余形状的边上不抓，定住。

### Codex 复审（Sol 6.2 High，default，只读，三轮）
- 第 1 轮：1 阻断（形状以画笔样式入库失败、整笔丢失）+ 5 重要（结果先于本帧输入应用、真实 Up 等于上帧预测时漏推进会话、圆左侧外拖反而缩小、续接继承停留窗口、书写语境依赖抬笔开关）+ 2 次要 + 1 待实机。阻断与 5 条重要全部属实并修正。
- 第 2 轮：判定 5 条已修、1 条部分修（续接落下未喂给检测器）；新发现 2 条（已撤销笔画仍进书写语境、停留唤醒未进空闲判定），均已修正。
- 第 3 轮：三处确认修复，无新问题。
- 保留为已知限制（复审同意）：帧内越界又返回会被合并；停留拉直至少 3 个物理样本；停留 Click 后立刻抬笔部分设备可能截短震感（待实机）。报告见 `research/codex-code-review-r{1,2,3}.md`。

### 验证
- 构建 `InkeysRepo.sln` Debug|ARM64（Inkeys + InkeysHeadlessTests）通过，仅第三方原有警告。
- 识别断言 347/347（含停留判定、续接、停留模式直线与形状门槛新用例）。
- 抬笔识别回放：三份基线日志与 10:50 直线日志逐条一致（161 形状判定、129 直线判定）。
- 全量 `--no-window` 通过。
- `git diff --check` 通过；改动的 C++ 文件均为 BOM + CRLF。
- 未验证：运行时转换、抓点手感、编辑模式进入、震动体感与阈值，均需用户实机。

### 实机（2026-12-10）
用户实机测试后表示“基本满意”，同意提交并收尾。阈值暂按初值保留；后续如需微调，依据识别日志里的 `dwell_trigger` / `dwell_job` / `dwell_apply` / `correction_haptic` 行。
