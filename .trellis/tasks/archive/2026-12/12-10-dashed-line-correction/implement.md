# 线形纠正（虚线、多笔直线、相邻拼接）— 实施计划

前提：规划文档经用户审阅、`task.py start` 之后才动代码。C++ 文件保持 UTF-8 BOM + CRLF。改中文内容用 Edit，不用 sed。

## 步骤

1. **文案**：
   - zh-CN 把 `LineStraightening.N/E` 改为“线形纠正”与新说明，`RecognitionPriority.E` 中的名称同步改。
   - 其余 19 种语言写回译文；`pwsh Scripts/i18n.ps1 sync` 跑两次（中间写回译文）。
   - 不改配置键、开关与快照。
2. **落地复查**：虚线提案沿用直线位（`kLineStraighteningBit`）的检查。
3. **判定**：
   - 在 `CV/LineRecognition.cppm/.cpp` 新增 `RecognizeDashedLine` 与 `RecognizeMultiStrokeLine`（design §11.1），把判定单位、分档、容差与单笔运动学硬否决抽成内部共用函数。
   - 写判定用例（design §8 的接受与否决清单）。
   - 先只跑 `--shape-recognition-only`。
4. **仲裁与提案**：
   - `RecognizeJob` 插入虚线判定。
   - 加入 `RecognitionProposalKind::DashedLine` 与 `holdUntilQpc`。
   - 多笔与延伸的后缀和 anchor；组种类与直线组几何；提案带原始端点、单位与分档。
   - 构造器 `BuildLineCorrectionStroke` 加线型参数。
   - 组种类与后缀起点规则。
   - 诊断行与数据集字段；回放解析器同步。
5. **调度器**：`ApplyLanding` 支持已结算任务的落地，同时处理在途任务；`RecognitionLanding.kind` 与组种类；调度用例。
6. **绘制线程**：
   - 加入 `heldDashed` 状态；取回结果时决定并入、立即落地或暂扣，到期转入正式落地。
   - 空闲等待超时取到 `holdUntilQpc`，并计入 `canIdle` 与两次入睡前复查。
   - 补充去向日志。
   - 相邻拼接：`SnapLineToNeighbor` 纯函数及其用例；在三条落地路径前统一调用；回执带最终端点。
7. **验证**：
   - 构建：`InkeysRepo.sln` Debug|ARM64（`Inkeys;InkeysHeadlessTests`），使用 ARM64 原生 MSBuild，超时 ≥ 5 分钟。
   - 用例：先跑 `--shape-recognition-only`。
   - 回放：三份基线日志与 10:50 日志中，形状与直线判定和基线一致，虚线接受逐条列出，用来检查误识别。
   - 最后一次跑全量 `--no-window`。
   - 检查：`git diff --check`，BOM/CRLF。
8. **规范**：
   - `draw3-integration.md`：线形纠正开关下的虚线契约（暂扣、并入、立即落地、延长），以及设置文案的更名。
   - `shapes.md`：说明纠正产生的虚线直线。
   - `pen-haptics.md`：如有变化再改。
9. **复审与实机**：用户要求时由 Codex（gpt-6.2-sol，high，default，read-only）复审，然后交给用户实机测试。提交与归档等用户授权。

## 回退点

- 步骤 3 结束：判定是独立的纯函数，还没接入，可以整体丢弃。
- 步骤 4 结束：形状与直线判定与基线回放一致；虚线接受逐条列出。
- 步骤 6 是唯一改动绘制线程调度的一步。有问题时可以退回“虚线提案不暂扣、立即落地”的简化版本，并在实施记录里写明。

## 实施记录（2026-12-10）

**范围**：以下全部按 design §2–§12 实现。

- 文案：20 种语言，“直线拉直”改名“线形纠正”，说明加上直线、虚线、箭头；优先级说明里的名称同步。i18n 同步通过。
- 判定：`LineRecognition` 新增虚线判定、多笔直线判定（含延伸）、相邻拼接、`ResolveLineUnits`；`RecognizeLine` 加 `motionPiece` 模式；单位换算与书写语境抽成共用函数，回放逐行不变。
- 仲裁与提案：`ShapeRecognition` 加入 `DashedLine` 种类、组种类与线形几何、仲裁顺序、虚线组排除、`RebuildLineReplacement`、`ReadLineShapeEndpoints`、`HasPendingRecord`、`RewindCursor`，诊断新增 `line_group`。
- 绘制线程：`DrawingController` 加入暂扣、到期、放行、游标回退、相邻拼接与回执几何，空闲等待按到期时刻封顶。
- 测试：`RunLineGroupTests` 覆盖判定、拼接和任务级用例；回放额外扫描多笔线形，接受的结果写到标准输出。

**实施中按样本修正的规则**（已同步到 design 与规范）：

- 平行错开的两笔整体拟合后仍在容差内 → 加入接头横向错位检查。
- 在 10:50 直线日志里扫描到 9 处“在同一位置重画一遍”，被合并成一条 → 加入“每笔须贡献新长度”（`retrace`）。扫描剩下 1 处（84/85），两笔大段重合后向外延伸 1365 px，符合用户允许的“重合不限长度”。

**Codex 复审**：gpt-6.2-sol、high、default、只读，三轮。报告见 `.trellis/.runtime/dashed/codex-review-r1..r3.md`。

- 第 1 轮：4 阻塞 + 2 重要 + 1 测试建议，全部属实，全部采纳。
  - 到期后可能一直睡下去。
  - 两段短节先被合成实线，之后凑不成虚线。
  - 组的代表项前驱是被隐藏的原稿，拼接找不到前一条。
  - 来回笔被当成延伸。
  - 重采样漏掉尖峰。
  - 暂扣从提交算起，晚于真实抬笔。
- 第 2 轮：首轮问题判 6 已修 1 部分修；另有 3 阻塞 + 3 重要，全部属实，全部采纳。
  - 到期时已有排队的落笔。
  - `DashLike` 拦下了已不可能成虚线的组合。
  - 拼接后续画虚线失败。
  - 横向弯曲被误判为折返。
  - 截断时取到旧的抬起。
  - 短补笔被贡献下限拦住。
- 第 3 轮：3 条部分修复，再修如下。
  - 先判到期再查条件。
  - `DashLike` 只在每个接头都有间隔时才拦。
  - 拼接后续画时，原稿沿线伸缩到落地两端。
  - 截断后的节间计时不修：只有超过 16384 个样本的超长笔才会截断，虚线节不可能遇到，记为已知限制。
- 自审另修一处：暂扣的虚线被下一笔放行后，如果作废或落地失败，那一笔会漏识别 → 加 `RewindCursor`。

**已知限制**：

- 两段短节隔着虚线间隔、之后没有第三节时，保持原样，不合成实线。
- 放行与新落笔之间仍有极小的竞态窗口。命中时只是先落地前几节，随后续画走再识别，结果收敛。
- 形状工具画的线只做拼接，不做延伸（它不在识别窗口里）。

**验证**：

- 构建：`InkeysRepo.sln` Debug|ARM64 构建通过（c13，含第三轮修复；c12 曾因用户开着 `Inkeys.exe` 报 LNK1168，用户关闭后重跑通过）。
- 识别断言：399/399 通过。
- 回放：5 份日志的形状与单笔直线判定与基线逐行一致。多笔线形扫描在真实书写里接受虚线 0 处、多笔直线 1 处（84/85，符合规则）。
- 全量 `--no-window`：c7、c11、c13 三轮均为 `NOWINDOW_EXIT=0`、0 FAIL。
- 检查：`git diff --check` 通过；改动的源文件都保持 BOM + CRLF（仓库存 LF，`core.autocrlf=true`）。
- 未验证：暂扣、到期、续画并入、放行与相邻拼接的运行时行为（无头测试不走真实绘制线程），待实机确认。

## 第三批实施记录（2026-12-11）

**范围**：design §14，虚线按平均密度铺满、首尾完整一节；线形纠正线宽以笔的设定宽度为下限。

- 样式与格式：`ShapeStyle` 加 `dashLength/dashGap`（线宽单位，0 为预设），`DashedPatternUnits` 统一取值；`ValidStyle`、`DashDistance`、`ClosedDashCoordinate`、shape 着色器（常量缓冲 64→80 字节）、`ShapeDashArray` 同步。UInk 1.1 对象样式只在自定义时写两个可选字段；读取时部件按对象样式的自定义节长匹配，不计回退；外来文件行为不变。辅助对角线强制预设；形状编辑换线型清零。
- 判定：`RecognizeDashedLine` 输出各节中心线平均长度与平均间隔（px）；新增纯函数 `FitDashPattern`（节数取整、同比例伸缩、实段 ≥ 0.5w、中心间隔先限到 ≥ 1.5w 再伸缩）。
- 组装：`BuildLineCorrectionStroke` 按密度拟合；`RebuildLineReplacement`（相邻拼接）按原密度重拟合；`dashed_extend`、`line_extend` 沿用落地线宽；单笔直线、原始多笔与虚线取 max(中位数, 设定宽度)。`RecognitionStroke::nominalWidth` 在入库与停留纠正两处取 `baseDiameter`，`motion_meta` 记 `nominal_width_px`。
- 依据：23:02 实机日志，形状纠正点宽中位数约 5.5–6 px，虚线每节只有 2–4 px（短节笔宽没升上来）。

**验证**：

- 构建：`InkeysRepo.sln` Debug|ARM64（`Inkeys;InkeysHeadlessTests`）通过；停留纠正补设定宽度后 Inkeys 单独重编。
- 识别断言 405/405；5 份日志回放与基线逐行一致（回放只调判定函数，线宽与密度不影响判定）。
- `Inkeys.exe --draw3-shape-core-test`：0 失败（含自定义虚线可见性与非法组合）；`--draw3-shape-renderer-test` 退出 0（闭合虚线 GPU/CPU 一致等）。
- `inkStrokeModelerTestTests`：新增“custom dash round trip”通过；唯一失败是 `highlighter_geometry_tests.cpp:663`（荧光笔点宽），与本批改动无关，未在基线上复核。
- 全量 `InkeysHeadlessTests --no-window`：`NOWINDOW_EXIT=0`、0 FAIL。
- 未验证：实机外观（虚线密度、首尾、线宽），待用户实测。

## 实机结论（2026-12-11）

用户实机测试第三批（含前两批的暂扣、续画并入、相邻拼接等运行时行为），结论“基本没有问题”，同意提交并归档。箭头纠正留到下一轮另开任务。
