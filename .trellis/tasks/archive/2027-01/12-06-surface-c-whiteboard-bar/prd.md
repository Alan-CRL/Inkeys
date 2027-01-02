# C 白板宿主主栏迁入管线

父任务：`12-06-ui3-hosted-surface-parity`。前置：A、B 完成。父 Q2 须已确认。

## Goal

白板宿主主栏改用 A 的帧管线与 B 的对账，修复用户现象 U1、U2；删除 `RenderExternal` 自写规则与测试专用外部帧分支；Draw3 控件批次拆出独立准入信号并接入修订确认链。

## Requirements

- C-R1 `RenderExternal` 宿主分支只保留：应用快照状态 → 推进（共用 `AdvanceAnimationsAndDeriveLayout`）→ 报告 `SurfaceAdvanceFacts` → 管线计划 → 绘制回调。删除 `active`/`hostedStructural`/`(active && !HasPendingDamage)` 等自写分类（`Bar.RenderLoop.cpp` 约 7390–7401、7597–7606、7651–7675）。
- C-R2 宿主缺项随管线补齐：字号覆盖/未覆盖、`renderOnce`/`sustain`、尺寸档切换与桌面同一路径（动画、收起附属面板、`ConsumeLayoutReload`），状态指示器按 Q2 结论由策略声明（已答：白板不显示；指示器只附着在主按钮上，主按钮不存在时状态保留、等主按钮出现再出现——开工时核实现状是否已如此，不是则按此修正）。
- C-R3 删除非宿主外部帧分支（约 7764–7797），`Bar.Host.Test.cpp`、`Bar.MultiTarget.Test.cpp` 相关用例改走宿主路径。
- C-R4 Draw3：`WhiteboardControlsHost` 用 `Draw3TilePresenter`（`deferredAcceptance=true`）；`PresentationLayer` 增独立准入信号（推进需求），不再靠 `Prepare` 预标 `redraw`；`SurfaceDamage::revision` 经层表受理回到管线 `Accepted/Rejected`；无需光栅的批次走管线的空批次收尾（取代 `FinishSkippedBar` 自写逻辑）。
- C-R5 白板翻页暂不迁（D 负责），但其 `PendingDamage` 接口在 D 改为 `SurfaceDamage`；C 只保证主栏块与翻页块各自判定不互相牵连。

## Acceptance Criteria

- [ ] 离屏宿主：重发相同快照 0 光栅；当前工具按钮内移动只重画点光影响区；属性面板悬停局部且像素变化（B 用例在宿主路径通过）。
- [ ] `bar.hosted.partial-damage-matches-full` 扩展到属性面板打开、悬停、按压、尺寸档切换，均逐像素一致。
- [ ] 检索：宿主分支无自写分类与整块兜底；外部帧测试分支已删。
- [ ] 用户实机（与 A、B 一起）：U1、U2 消失；白板底部控件红/绿框与桌面一致；悬停观感不变。

## 开工前复核裁定（2026-12-07，优先于上文）

Q-C1 甲：主栏块像素在 DrawEnded 光栅成功时确认，命中在层表受理时提交，补写 prestart-review §2.1 的五条合同；C-R4 原文“按层表受理确认”作废。Q-C2 甲：白板换档保持定格，共用尺寸应用入口，worker 收起附属面板；C-R2“含动画”作废。调试框用 `ownsDebugOverlay`；宿主图能力按实例声明。Q-X1（每次移动仍一次无光栅提交）只记录。
权威汇总：`12-06-ui3-hosted-surface-parity/research/prestart-review.md`（§2 统一合同、§5 更正）。
