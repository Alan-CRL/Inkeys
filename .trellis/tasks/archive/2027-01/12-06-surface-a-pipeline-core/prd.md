# A UI3 表面帧管线核心与桌面主栏迁入

父任务：`12-06-ui3-hosted-surface-parity`（先读父 `prd.md`、`design.md`、`handoff.md`、`research/ui3-encapsulation-audit.md`）。

## Goal

在 UI3 建立唯一的表面帧管线（出帧需求分类、损伤解析、计划、受理/重试/修订确认、休眠唤醒）以及光照阶段 `SurfaceLighting`、调试框状态 `SurfaceDebugOverlay`、呈现适配接口；桌面主栏改为调用它，行为与像素不变。提供只用公开接口的最小离屏宿主测试，证明插件可用。

## Requirements

- A-R1 管线规则从桌面等价搬移：`PrepareLightingAndDemand` 需求分类、`RenderFrame` 字号需求、`CalculateDirtyAndDrawPresent` 损伤解析；不改语义。
- A-R2 管线位于 UI3，不引用 Bar；桌面专用的视口映射、吸附、拖动保留表面、ULW 失败退避与 1 px 保活像素位置留在 Bar 的 `UlwPresenter`。
- A-R3 落地 B 遗留：`SurfaceLighting` 类（光照推进 + 主光/点光损伤）、`SurfaceDebugOverlay`（上一帧框/文字/窗口范围、刷新待定、末帧锁存）。
- A-R4 修订确认链：计划带 `revision`，`Accepted/Rejected/DeviceLost` 驱动跟踪器、登记表与锁存的提交或保留。
- A-R5 最小离屏宿主：表面只用 `Inkeys.UI.UI3` 公开接口（设备代次取自 UI3 帧目标所需的 `Inkeys.UI.RenderPipeline` 设备入口），跑出动画、局部脏区、光照（悬停对账在 B 落地后补进同一用例）。

## Acceptance Criteria

- [ ] headless 单测：分类与解析逐条覆盖（推进有/无登记、progressOnly 保活、renderOnce、sustain、字号覆盖/未覆盖、结构变化、末帧、调试开关刷新、拒收重试、设备丢失）。
- [ ] 桌面门禁全绿且像素基准不变：A 门禁 + `--ui3-attribute-dirty-test`、`--page-control-hidden-test`、调试框自检。
- [ ] 检索：`Bar.RenderLoop.cpp` 桌面路径不再自写分类与兜底（调用管线）；搬移文本经比对确认逐条等价。
- [ ] 最小离屏宿主测试通过。
