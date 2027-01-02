# B 交互视觉反馈统一

父任务：`12-06-ui3-hosted-surface-parity`。前置：A 完成。父 `prd.md` Q1 已答（2026-12-07）：方案 S 状态对账（研究见父 `research/q1-interaction-architecture.md`：问题在于“交互 → 渲染树的视觉变化传递”没有 UI3 封装，桌面闭包队列隐含“交互树 = 渲染树”）。

## Goal

所有悬停/按压反馈统一为“输入只写状态、渲染侧经 UI3 对账对象派生视觉”，桌面与白板一致；删除交互线程直接驱动渲染图视觉的旧模式、`RenderExternal` 的 `feedback` 桥与 7 份 `appliedHover_` 对账。

## Requirements

- B-R1 UI3 `HoverPressReconciler`（或同等对象，名称在设计定稿）：输入为当前悬停/按压状态与控件视觉部件，内部调用现有 `StartButtonHoverVisual`/`StopButtonHoverVisual`/`SetButtonPressedVisual`/`UpdateButtonHoverVisual`，视觉曲线、时长、按下续接（`preserveVisual`）与现状一致。
- B-R2 旧模式控件全部迁移：主栏与 More 按钮悬停、绘制属性面板全部悬停（11 色块、取色入口、笔/软笔/激光/荧光、笔型扩展与自由线、三档粗细、调节、批注/溢出信息）、More 关闭、取色器色调/关闭。
- B-R3 新模式 7 处（形状面板、橡皮面板、撤回面板、构造提示、状态指示器、翻页 `Scene`、形状编辑器）改用同一对象。
- B-R4 快照只带状态；`renderOnceFlag`／`sustainFlag` 以序号进入快照并转成 `SurfaceAdvanceFacts`；`ApplyExternalFeedback` 只抄状态。
- B-R5 清理疑似遗留的形状悬停阶段字段（`geometryStraightLineHoverStage` 等，审计 §3 注），先核实无用再删。

## Acceptance Criteria

- [ ] 白板离屏：属性面板色块/软笔/粗细悬停读回像素有变化（实验基线为 0），损伤为该按钮局部，与桌面同操作范围一致。
- [ ] 桌面：悬停/按压读回与改动前逐帧一致（或差异列表经用户裁定）；`--ui3-attribute-dirty-test` 不回退。
- [ ] 检索：无交互线程对渲染图的 Start/Stop 悬停调用；无 `appliedHover_` 自写对账；`feedback` lambda 已删。

## 开工前复核裁定（2026-12-07，优先于上文）

Q-B1 A：帧首对账（RenderFrame 顶部、白板 RenderExternal 的 updated 块），悬停提示来源同样并入帧首读取，`QueueInteractionVisualFeedback` 整体删除；Q-B2：forcedOverflow 悬停提示缺陷只记录。设计细节按 `research/b0-feedback-inventory.md` 与复核更正（序号+离开方式+按下位的原子请求、`LeaveAndPress`、ColorPicker 内部对账、快照补 forcedOverflow 且列表标识三值、`--ui3-input-worker-test` 入门禁、Scene 按下续接用序号语义）。
权威汇总：`12-06-ui3-hosted-surface-parity/research/prestart-review.md`（§2 统一合同、§5 更正）。
