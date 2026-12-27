# A0 字段归属与搬移映射（2026-12-06）

基线 HEAD `ff6bd0a4`（工作区只有规划文件与规范改动）。行号为 `Inkeys/Inkeys/UI/Bar/Bar.RenderLoop.cpp`。

## 1. 桌面帧现状（参考实现）

`RenderFrame`（约 11040–11318）：
1. 帧首：尺寸档落地（11080–11112，含 `unclassifiedDamagePending = true`、`ForceFullDamage`、`RequireVisualRetry`）、紧凑指示器变宽（11183–11216）、`ApplyDisplayTransition`、桌面恢复。
2. 字号需求（11250–11260）：`FontAnimationsActive` / `UncoveredFontAnimationsActive` → `fontRegistryOnlyPending`；未覆盖 → 未分类 + 视觉重试；仅覆盖 → `AddDemand(visual)`。
3. `SubmitTargetsAndLayout` → `AdvanceAnimationsAndDeriveLayout`（返回 `needRendering`，末尾 `PrepareBarPanelVisuals` 产出 `visualPanelsAttempt`，计算 `visualPanelsProgressOnly`，6304–6309）。
4. `PrepareLightingAndDemand`（6312–6452）：renderOnce（`frameSignals.renderOnceFlag` 或拖动保留表面不匹配）、光照推进（`PrepareFrameLighting`）、**桌面域共享光照发布**、sustain、调试开关观察（6370–6387）、`hasActiveRendering`（6388–6397）、末帧锁存（6404）、sustain 标记四组键（6408–6419）、光照标记主光/点光键（6420–6431）、未分类或保活判定（6432–6446）、`presentDecision.AddDemand`（6447–6451）。
5. `CalculateDirtyAndDrawPresent`（8935–10620）：`ShouldPresent` 门控（8954）→ 视口/容量（ULW）→ 开帧（9300）、并入登记表（9302–9303）、强制整块（9304–9306）→ 观察段 `ObserveBarVisuals`（9580）→ 解析（9872–9879 `ResolveDamage`）→ 视口映射与整窗替换（9924–9955，ULW）→ `registryOnlyNoDamage`/`debugRecolorOnly`/`keepAliveEligible`/`ResolveFrameDamage`（9958–9973）→ 1 px 保活像素（9976–9980，ULW）→ 调试框范围（9985–10010）→ 绘制与提交 → `presentDecision.CompleteAttempt`（10209）→ 成功：跟踪器与登记表提交（10285–10286）、映射提交、命中发布与各面板 `CommitPresented`（10502–10515）、调试框边界（10528–10535）、`unclassifiedDamagePending = false`（10539）；失败：`RetainForRetry(true)`（10593 等）。

## 2. 字段归属

| 字段（`BarRenderLoopState`） | 归属 | 说明 |
| --- | --- | --- |
| `dirtyRegionTracker` | 产品持有，管线引用 | 视觉键是产品定义；管线负责开帧、强制整块、解析、提交、保留 |
| `visualPanels`、`visualPanelsAttempt`、`visualPanelsPrepared` | 产品持有，管线引用 | 登记表成员由产品注册；`Prepare` 仍在推进阶段末尾；管线负责并入损伤与按修订提交 |
| `visualPanelsProgressOnly`、`visualPanelsKeepAlive` | 前者为推进事实（输入），后者进管线 | |
| `unclassifiedDamagePending`、`debugUnclassifiedSource` | 进管线 | 产品通过 `RequireFull(source)` 报告“无登记的变化”（18 处写入点改调它，其中只有需求分类那一处带来源位），不再直接写字段 |
| `fontRegistryOnlyPending` | 推进事实 | |
| `presentDecision`（`BarPresentDecision`） | 进 UI3（改名 `SurfacePresentDecision`，失败类别改为适配器给的 `std::uint8_t`） | 本身是纯 constexpr 状态机：需求累计、整块重试、失败退避；Bar 保留别名 |
| `debugFrameSleepLatch`、`debugOverlayRefreshPending`、`observedDebugModeEnabled`、`observedDebugFrameRateEnabled`、`lastPresentedDebugTextBounds/FrameBounds/WindowBounds` | 进 UI3 `SurfaceDebugOverlay` | 调试框绘制仍由产品画（框矩形由管线给） |
| `presentationAlpha`、`alphaAttempt`、`alphaOnlyDemand` | ULW 适配器 | 以事实 `alphaOnly`、`fullWindowReplacement` 报给管线 |
| `viewportController`、`capacityOrigin/Size`、`presentMappingTracker`、`fixedDragSurface`、`releasedWindowSurface`、`bottomDockRootLayoutChanged`、吸附映射 | Bar / ULW 适配器 | `bottomDockRootLayoutChanged`、映射变化以事实 `fullWindowReplacement` 报给管线 |
| 1 px 保活像素位置（9976–9980） | ULW 适配器（`caps.keepAlivePixel`） | |
| `finiteObserver`、`finiteSvgProbe`、`visualShadowObserver` | Bar（诊断），挂在管线的受理/拒收回调 | |
| 成功后提交列表（命中发布、各面板 `CommitPresented`、`ReleaseRetiredLayoutInstances`、`RefreshBorderCursorVisibleRegions`、`window.CommitGeometry`） | 产品的“受理阶段”（`SurfaceStages::OnAccepted`） | **白板宿主现在不调用这些**（`CompleteExternal` 7799–7832 只提交跟踪器、登记表与锁存）；C 迁入后宿主也走同一受理阶段，届时核实对命中路径无副作用 |
| 光照：`PrepareFrameLighting` 结果、`DidFramePrimaryLightChange`/`DidFrameCursorLightChange` | 进 `SurfaceLighting`（A5） | 主光/点光视觉键改由管线导出常量，产品观察段沿用 |
| 桌面域共享光照发布（6340–6365） | 宿主（桌面主栏） | 只有发布去向不同，计算由 `SurfaceLighting` 给 |
| sustain 标记四组键（6408–6419） | 产品 | 主栏特有的键选择，不是分类规则 |

## 3. 管线接口定稿（替代父 design §2 草案）

```cpp
export namespace Inkeys::UI::UI3
{
    struct SurfaceFrameFacts            // 推进阶段与宿主报告的事实
    {
        bool advanced = false;          // = 桌面 needRendering（含登记表有损伤）
        bool progressOnly = false;      // = visualPanelsProgressOnly
        bool sustain = false, renderOnce = false;
        bool lightChanged = false;      // 主光或点光本帧变化（键已由 SurfaceLighting 标记）
        bool fontRegistryOnly = false, fontUncovered = false;
        bool alphaOnly = false;         // 只有整窗 alpha 变化（ULW）
        bool fullWindowReplacement = false; // 映射/根布局变化（ULW）或宿主坐标替换
    };
    struct SurfacePresenterCaps { bool keepAlivePixel = false; bool deferredAcceptance = false; };

    class SurfaceFramePipeline
    {
    public:
        SurfaceFramePipeline(DirtyRegionTracker&, VisualDirtyRegistry*, SurfacePresenterCaps);
        void RequireFull(std::uint32_t source);      // 无登记的变化（原 unclassifiedDamagePending = true）
        void RequireVisualRetry();                    // 原 presentDecision.RequireVisualRetry
        // 需求分类（原 6388–6451 去掉光照推进/发布与 sustain 标键）；返回是否需要进入呈现阶段
        bool Classify(const SurfaceFrameFacts&, const VisualAttempt* registryAttempt, SurfaceDebugOverlay&);
        // 开帧 + 并入登记表 + 强制整块（原 9300–9306）
        void BeginDamage(RECT surfaceBounds, const VisualAttempt* registryAttempt, bool structuralFull);
        // 解析（原 9872–9879、9958–9973）；observe 前由调用方运行观察段
        SurfaceFramePlan Resolve(RECT viewport, const SurfaceFrameFacts&, const SurfaceDebugOverlay&);
        void Accepted(const SurfaceFramePlan&);      // 原 10285–10286、10535、10539 等管线部分
        void Rejected(bool forceFull);               // 原各处 RetainForRetry(true)
        SurfacePresentDecision& Decision();          // 退避与 CompleteAttempt 仍由适配器结果驱动
    };
}
```

`Classify` 与 `Resolve` 都是原代码段的原样搬移（参数显式化），A2/A3 用 `verify_move.py` 比对。

## 4. 风险与核对点

- `unclassifiedDamagePending` 18 处写入点逐一改为 `RequireFull(source)`，`source` 沿用 `debugUnclassifiedSource` 位定义，诊断日志 `[FullWindowPresent]` 不变。
- `presentDecision` 改名后 `Bar.Presentation.Test.cpp` 等测试引用通过别名保持。
- 光照键常量迁移要求观察段 `primaryLightKey`/`cursorLightKey` 与管线同源，否则局部光照漏画（A5 读回比对把关）。
- 不确定项：无。需要用户裁定的事项：无（Q4 分工在 A8 前确认即可）。
