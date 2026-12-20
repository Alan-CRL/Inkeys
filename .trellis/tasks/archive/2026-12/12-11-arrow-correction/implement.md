# 线形纠正：箭头 — 实施计划

前提：规划文档经用户审阅、`task.py start` 之后才动代码。C++ 文件保持 UTF-8 BOM + CRLF，改动经 `.trellis/.runtime/dashed/editlib.py` 或 Edit，不用 sed。

## 步骤

1. **判定**（design §3）：
   - `CV/LineRecognition.cppm/.cpp` 新增 `ArrowHeadInput`、`ArrowHeadResult`、否决原因与 `RecognizeArrowHead`，复用直线判定的分档、单位与噪声。
   - 判定用例（design §8 接受与否决清单），先只跑 `--shape-recognition-only`。
2. **样式与存储**（design §10）：
   - `ShapeStyle` 加 `arrowHeadLength/arrowHeadWidth`，`ValidStyle`、Arrow 构造、辅助部件清零、形状编辑切换预设清零。
   - UInk 1.1：四个自定义参数改写 `object.style.extra`（`x-inkeys-` 前缀），读取先 `extra` 后兼容顶层 `dashLength/dashGap`；更新 `TestShapeV11CustomDash`，新增箭头头部往返用例。
   - 形状核心用例：自定义头部几何、非法组合。
3. **仲裁与提案**（design §4）：
   - 判定输出头部尺寸（design §3.2 第 6 步）。
   - `RecognitionProposalKind::Arrow`、`RecognitionGroupKind::Arrow`；`IsLineKind()` 含 Arrow。
   - `RecognizeJob` 在闭合图形之后、虚线之前插入箭头（组杆与锚点杆两种后缀，颜色一致检查）。
   - `BuildArrowCorrectionStroke`；箭头组加进图形后缀排除，不作杆。
   - 诊断行 `[ShapeRecognition] arrow`，数据集字段与回放解析器同步。
4. **锚点**（design §5）：
   - `RecognitionStroke` 加锚点字段；`submitRecognitionRecord` 捕获。
   - 提案带 `anchorItem`；普通落地校验对 `expected[0]` 放宽为锚点核对；原地标条件后追加箭头。
   - 有后来各笔时作废（`anchor_followers`）；核对失败记 `anchor_changed`。
5. **绘制线程其余**：`snapLineProposal` 跳过 Arrow；`describeLandingGroup` 映射 Arrow。
6. **用例**：仲裁、锚点、UInk 往返（条件 Shape、虚线杆箭头）。
7. **验证**：
   - 构建：`InkeysRepo.sln` Debug|ARM64（`Inkeys;InkeysHeadlessTests`），ARM64 原生 MSBuild，超时 ≥ 5 分钟（`.trellis/.runtime/dashed/build.ps1`）。
   - `--shape-recognition-only` 与 5 份日志回放（`recog.ps1`、`cmp.py`，在 `.trellis/.runtime/dashed` 目录运行）：形状、直线、虚线判定与基线一致，箭头接受逐条列出。
   - `Inkeys.exe --draw3-shape-core-test`；UInk 测试工程 `build-uink-tests.ps1`。
   - 最后一次全量 `InkeysHeadlessTests --no-window`。
   - `git diff --check`，BOM/CRLF 检查。
8. **规范**：`draw3-integration.md`（箭头仲裁、锚点、组种类）、`shapes.md`（纠正产生的箭头、自定义头部、相邻拼接仍只认直线）、`uink-storage.md`（`object.style.extra` 私有参数与兼容读取）。
9. **实机**：交给用户实测。提交与归档等用户授权。

## 回退点

判定（步骤 1）、样式与存储（步骤 2）、仲裁与提案（步骤 3）、锚点（步骤 4）可分别回退：去掉锚点后只剩组杆箭头；去掉仲裁插入后识别行为与上一轮完全一致；存储改动独立，回退后虚线节长回到顶层键写法。

## 实施记录（2026-12-11）

- 判定：`CV/LineRecognition` 新增 `RecognizeArrowHead`（`kArrowTiers` 与 `kArrow*` 常量，翼长上限 64 / 80 DIP、50 mm 与杆长 1/4）、否决原因与名称函数。混入笔按整笔最近点判断（design §3.2 第 4 步）。
- 样式与存储：`ShapeStyle::arrowHeadLength/arrowHeadWidth` 与 `ArrowHeadUnits`；`ValidStyle`、箭头构造、辅助部件清零。UInk 1.1 的四个自定义参数改写 `object.style.extra`（`x-inkeys-` 前缀），读取先 `extra`、再兼容顶层 `dashLength/dashGap`（`V11ReadStylePair`）；箭头头部不合法计 `invalidShapeConstruction`。形状编辑器无需改动。
- 识别：`RecognitionProposalKind::Arrow`、`RecognitionGroupKind::Arrow`、`IsLineKind()` 含 Arrow；`RecognitionLineAnchor` 与 `RecognitionStroke::lineAnchor`；`RecognizeJob` 在虚线之前判箭头（组杆、锚点杆）；箭头组不进图形后缀；暂定替换 `BuildArrowCorrectionStroke`；`RebuildArrowReplacement`；`RebuildLineReplacement` 拒绝箭头；数据集新增 `record=arrow`。
- 绘制线程：`submitRecognitionRecord` 捕获锚点（前一活动项是可见形状直线、且它前面不是条件原稿）；`prepareArrowProposal` 在所有落地路径前按杆的直线图形重建箭头，杆变了作废（`anchor_changed`）；锚点遇到后来各笔作废（`anchor_followers`）；普通落地与 `applyShapeCorrection` 只对锚点第一项放宽为 Shape（`ShapeCorrectionPlan::firstIsShapeAnchor`）；`describeLandingGroup` 与结果日志加箭头。

**验证**：

- 构建：`InkeysRepo.sln` Debug|ARM64（`Inkeys;InkeysHeadlessTests`）通过（`.trellis/.runtime/arrow/build.ps1`）。
- `--shape-recognition-only`：428 条断言全过（新增 16 条判定用例、组杆与锚点杆的任务级用例、重建用例）。修正前有 2 条失败（翼过长被先判成混入笔），已按 design §3.2 调整。
- 5 份日志回放与上一轮逐行一致；回放只调用判定函数，不覆盖箭头。
- `Inkeys.exe --draw3-shape-core-test` 0 失败（含自定义头部几何、随线宽缩放、非法组合）；`--draw3-shape-renderer-test` 515 例通过。
- `inkStrokeModelerTestTests`：新增“custom arrow head round trip”、改写的“custom dash round trip”（含旧顶层键兼容）通过；唯一失败仍是既有的 `highlighter_geometry_tests.cpp:663`。
- 全量 `InkeysHeadlessTests --no-window`：`NOWINDOW_EXIT=0`、0 FAIL。
- 检查：`git diff --check` 通过；11 个源文件均为 BOM + CRLF。
- Codex 复审（gpt-6.2-sol，high，default，read-only）三轮，处理见 design §11。修复后：
  - 识别断言 430 条全过（新增箭尖换端虚线相位、带变换杆的画布空间重建）；5 份回放与上一轮一致。
  - 图形核心 0 失败，渲染 515 例通过；全量 `--no-window` 再跑一次 `NOWINDOW_EXIT=0`、0 FAIL（double 行列式改动之前跑的，之后重跑了构建、识别断言、回放、核心与渲染）。
  - `InkCanvas::ReplaceStroke` 改为保留条件标志，影响面已由全量自检覆盖。
- 未验证：撤回与重做、保存重开、锚点杆落地、撤回后编辑形状杆等运行时行为（无头测试不走真实绘制线程），待实机。

## 实机结论（2026-12-11）

用户实机测试后表示“基本满意”，同意提交。日志 `2026-12-11T15-02-26.log`：

- 箭头判定 18 条，接受 7 条，全部落地成功（`outcome=applied kind=rerecognition`）。接受的头部翼长 19–63 DIP、单翼夹角 13°–57°；有箭尖在终点的，也有在起点的。
- 否决：
  - 单翼等待补齐 6 条（`one_wing`），补上另一翼后多数成立。
  - 翼长超限 5 条（`wing_long`）。其中一组 4 笔头部的翼长约 66.6–66.9 DIP（杆长 327），略超 64 DIP 上限，始终没有成立，后续可按实测再调上限。
  - 张角过大 1 条（`wing_angle`，83.7°）、顶点远 1 条（`apex_far`）。
- 这份日志里的杆都来自手绘纠正（`source=group`），形状工具直线作杆（锚点路径）没有出现在日志里，仍待实机覆盖。
