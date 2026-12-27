# A 设计：管线核心与桌面迁入

## 0. 开工先核实（A0）

- 读 `Bar.RenderLoop.cpp`：`RenderFrame`（约 11040–11318）、`AdvanceAnimationsAndDeriveLayout` 末段（约 6287–6310）、`PrepareLightingAndDemand`（6312–6460）、`CalculateDirtyAndDrawPresent` 损伤段（约 9295–9310、9862–10000）与提交/重试段（`CommitPresented`、`RetainForRetry` 的全部调用点）、`BarPresentDecision`（`Bar.PresentDecision.cppm`）。
- 列出每个状态字段归属：进管线（`unclassifiedDamagePending`、`visualPanelsKeepAlive`、`visualPanelsProgressOnly`、`fontRegistryOnlyPending`、`debugFrameSleepLatch`、`debugOverlayRefreshPending`、`lastPresentedDebug*Bounds`、`presentDecision` 中与 ULW 无关的需求部分）还是留 Bar（视口、容量、映射、退避）。结果写 `research/a0-field-ownership.md`，有疑义先问用户。

## 1. 新模块

- `UI3.SurfaceFrame.cppm`（独立模块，可被 headless 导入）：`SurfaceAdvanceFacts`、`SurfacePresenterCaps`、`SurfaceFramePlan`、`SurfaceFramePipeline`（父 `design.md` §2 草案，以 A0 结果定稿）。
- `UI3.Lighting` 增 `SurfaceLighting`：`Advance(dt, origin, input, UIRendering&) -> bool`、`Damage(span<LightBorder>) -> LightDamage`，内部持上一帧快照；桌面主栏的 `PrepareFrameLighting` 与 `SnapshotFrameLighting` 副本（`UI3.Renderer.cpp:443–517`）收口到它。
- `UI3.DirtyRegion` 增 `SurfaceDebugOverlay`：迁入 Bar 与 PageControl 各自的框状态字段（B2 偏离项）。

## 2. 搬移方式（两段式）

1. 原样搬：把分类与解析代码段按原顺序搬成管线成员，参数显式化；桌面调用点改为调用管线。`verify_move.py` 比对搬移前后文本（去缩进）。
2. 桌面门禁全绿后再清理：删除桌面里的残余重复字段，改名对齐。

## 3. 呈现适配

- `UlwPresenter`（Bar 内部）：`caps = {partial=true, keepAlivePixel=true, deferredAcceptance=false}`；1 px 保活像素的位置计算、整窗替换（映射变化）判定在这里，以“整窗替换”事实报给管线（`SurfaceAdvanceFacts::structural` 或单独字段，A0 定）。
- `OffscreenPresenter`（UI3 测试支持，可供插件示例）：读回位图，`caps = {partial=true}`。

## 4. 测试

- headless `TestSurfaceFramePipeline`：分类/解析矩阵。
- `--ui3-host-offscreen-test` 增 `surface.minimal-host`：自定义表面（一个按钮 + 一个动画值 + 共享光照订阅），逐帧局部重画累积与整块逐像素一致，静止时不出帧。
- 变异：去掉 progressOnly 保活、去掉字号未覆盖整块、受理前提交跟踪器，各应被抓到。
