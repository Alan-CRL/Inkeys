# C 实施记录

## C-a 共享入口与能力声明（2026-12-08，快照 `surface-c-a`）

目标：为宿主迁入管线铺路，桌面行为不变。宿主帧分类本步未改（仍是 C2 之前的自写规则）。

### 改动

- `Inkeys/Inkeys/UI/UI3/UI3.SurfaceFrame.cppm`
  - `SurfacePresenterCaps` 增加 `bool ownsDebugOverlay = false;`（呈现自绘调试框，Draw3 图层块声明）。
  - 私有 `DebugEnabled(bool)`：`enabled && !caps_.ownsDebugOverlay`。在 `Classify`（开关比较与观察值）、`ResolvePresent`（`debugRecolorOnly`）、`ResolveDebugPresent`（入参副本的 `debugEnabled`）、`Accept`（覆盖层三范围）内部使用。
  - 构造函数：声明该能力时把初始 `observedEnabled/observedFrameRateEnabled` 记为假，避免首次分类误判为开关切换（宿主图初始覆盖层取自 `BarUiDebugModeEnabled`）。
  - 末帧锁存、`debugFinalIdleFrame`、`finalCommitted` 不受影响。
- `Inkeys/Inkeys/UI/Bar/Bar.RenderLoop.cpp`
  - `BarRenderLoopState` 构造函数新增参数 `SurfacePresenterCaps caps`；`surface` 去掉成员默认初始化，改在初始化列表里（位置在 `presentationAlpha` 与 `mainLogoPenColor` 之间，与声明顺序一致）用 `caps` 初始化，调试覆盖层初值不变。
  - `BarRenderLoopCoordinator` 主构造函数末尾加 `caps = SurfacePresenterCaps{ true }`（桌面两处调用点不改，仍是保活像素）；外部图构造函数传 `{ .ownsDebugOverlay = true }`。
  - `AdvanceAnimationsAndDeriveLayout`：状态指示器门控 `!externalGraph_` → `owner_.policy.showMainButton`，注释按 Q2。
  - 协调器新增私有成员 `ApplyBarSizeMode(state, next, animate)`（原桌面 `RenderFrame` 换档段的档位/度量/主按钮边长/Logo 基准/`mainBodyHeight`，原样搬移）。桌面原位调用，`animate = !frame.settleAnimations && UiAnimationEnabled`。
  - `RenderExternal` 的 `if (updated)` 段：原无条件六行（含 `mainBodyHeight.SetDirect`）改为 `inputs->layout.sizeMode != state.sizeMode` 时调用 `ApplyBarSizeMode`，`animate = !(hosted && hosted->settleAnimations) && UiAnimationEnabled`（即后文 `frame.settleAnimations` 的同一表达式；该处 `frame` 尚未组装）。
- `Inkeys/Inkeys/UI/Bar/Bar.Main.cppm`、`Bar.Interaction.cpp`
  - 新增 `BarUISetClass::CollapseAuxiliaryPanelsForSizeSwitch(bool renderThreadOwnsTree)`：五个面板标志、笔型菜单关闭、`SettleRecallChromeForWorkspace()`，顺序与原桌面段相同。
  - 桌面 `RenderFrame` 原位调用 `owner_.CollapseAuxiliaryPanelsForSizeSwitch(true)`。
  - 白板 worker（`Bar.Interaction.cpp` 发布快照处的 `revision != sharedRevision_` 分支）在 `SyncHostedStyle()` 前后比较 `AppliedSizeMode()`，变化时调用 `CollapseAuxiliaryPanelsForSizeSwitch(false)`，随后照常 `Load()`、`StateUpdate`、发布快照。
- `InkeysHeadlessTests/present_decision_tests.cpp`：`TestSurfaceDemandClassification` 新增一组 `surface:` 用例（5 条检查）。

### 与 c0 / 复核更正的偏离及理由

1. `CollapseAuxiliaryPanelsForSizeSwitch` 带一个布尔参数（c0 §3.7 写的是无参）。原桌面段调用的是**协调器**的 `ClosePenTypeMenu()`（渲染线程版：`ClosePenTypeMenuState()` + 当帧 `ClearPenTypeMenuHoverStages()`，不写清理请求），而 worker 上应调用 `BarUISetClass::ClosePenTypeMenu()`（写阶段清理请求，经快照到达渲染树）。无参写法会改变其中一侧的行为，因此按调用线程区分，桌面传 `true` 与搬移前逐条相同。
2. 主构造函数用默认参数声明桌面能力，而不是改桌面两处构造调用点：值相同、改动最小；外部图构造函数显式声明自己的能力。
3. 宿主换档的 `animate` 表达式写成 `!(hosted && hosted->settleAnimations) && UiAnimationEnabled`：`frame.settleAnimations` 在该段之后才赋值（`= hosted && hosted->settleAnimations`），两者等值。

### 等价性要点

- 桌面：`ApplyBarSizeMode` 与 `CollapseAuxiliaryPanelsForSizeSwitch(true)` 是纯搬移，调用顺序不变；桌面帧 `settleAnimations` 恒假，`animate` 等于原 `UiAnimationEnabled`。能力 `{ true }` 与原默认初始化同值，`ownsDebugOverlay=false` 时管线所有分支与原来逐条相同（`DebugEnabled(x) == x`）。
- 状态指示器：桌面（主按钮 真 / 非外部图 真）、白板宿主图（假/假）、测试用外部图（全部为白板策略，假/假），三类实例逐一等价。`Bar.Interaction.cpp` 中 `Desktop()` 策略的 `ExternalContext` 实例（路由输入测试）不经 `RenderExternalFrame`。
- 宿主换档：外部图在 `InitializeUI` 中以首份快照的档位落定 `appliedSizeMode`，`BarRenderLoopState` 在其后构造，首帧 `state.sizeMode` 与快照一致；宿主图从不 `SetTar` `mainBodyHeight`，原先每次 `updated` 的 `SetDirect(当前边长)` 与 Logo `*= 1` 都是空操作；换档必伴随 `styleChanged` → `settleAnimations`，`animate=false` → `SetDirect`，与原写法相同。非宿主测试路径（`CheckExternalFrames`）不换档。
- 宿主图声明 `ownsDebugOverlay` 的影响：本步宿主分支尚未调用 `Classify/ResolvePresent/ResolveDebugPresent/Accept`（只用 `RequireFull/FullPending/ClearFull/Retain/MarkLighting/debug.sleepLatch`），声明对当前宿主帧无行为影响；`keepAlivePixel` 由真变假同理（`ResolvePresent` 未被宿主调用）。
- worker 首次同步：Draw3 宿主创建实例时已 `SyncHostedStyle()` 后再 `InitializeUI`，worker 第一次同步档位不变，不会误收面板。

### 构建与测试

- 构建：`build.ps1 -Log …\build-surface-c-a.log` → `EXIT=0`（2 分 12 秒），无 `error C`/`error LNK`/`warning C`。
- headless `--no-window`（`headless.ps1 -Tag surface-c-a`）exit=0（492 s），`FAIL` 行 0。新增用例在 `RunPresentDecisionTests` → `TestSurfaceDemandClassification` 中无条件执行（`Check` 只打印失败）：
  - `surface: a presenter owning the debug overlay gets no overlay plan and still commits the final frame`
  - `surface: a presenter owning the debug overlay records no overlay bounds`
  - `surface: toggling debug does not wake a presenter owning the overlay`
  - `surface: an active frame of a presenter owning the overlay stays partial with debug on`
  - `surface: the final frame latch rearms after activity for a presenter owning the overlay`
- 自检（`selftest-surface-c-a`）：`--ui3-geometry-attribute-test` exit=0（`checks=1589162 frames=144 failures=0`，含桌面换档）；`--ui3-host-offscreen-test` exit=0（`checks=1113 failures=0`）。
- golden：`--ui3-golden-dump …\c-a-golden` exit=0，`scenes=37 ok=35 skipped=2 failed=0`；`manifest.txt` 与 `base-golden\manifest.txt` 逐行相同，35 个 `.bgra` 逐字节相同。
- 未跑：开窗自检（`--draw3-whiteboard-window-test`、`--draw3-hidden-test`）；其余门禁按约定由主 Agent 最后统一跑。

### 遗留

- worker 侧收面板只有离屏与真机能验证：`SettleRecallChromeForWorkspace` 在 worker 线程对白板实例调用 `UpdateRendering(false)`（白板实例不走停放分支）。宿主路径的换档用例（`bar.hosted.size-switch`）按计划在 C2 之后加入；开窗自检 `--draw3-hidden-test` 的白板换档夹具未跑（开窗，需先问用户）。

## C-b 白板宿主帧改走管线 + 删除非宿主外部帧分支（2026-12-08，快照 `surface-c-b`）

目标：修 U1/U2 的根因 R1（快照到达即整块）；宿主帧按 `ui3-layers.md` §7.1 调用管线；删除只给测试用的非宿主外部帧路径。快照先存、本节后写（快照不含本节）。

### 改动

- `Inkeys/Inkeys/UI/Bar/Bar.RenderLoop.cpp`
  - `BarRenderLoopCoordinator::RenderExternal`（宿主唯一路径）：
    - 结构事实 `externalRetry_ || styleChanged || hostedStructural || sceneChanged || fontPolicyChanged || frame.settleAnimations` → `state.surface.RequireFull()`（默认立即整块并要求出帧；位置在字号帧之前，计划未打开）。
    - 字号：`BeginFontFrame` 前读 `FontAnimationsActive()/UncoveredFontAnimationsActive()`，之后 `ObserveFont(pending, uncovered)`（与桌面 `RenderFrame` 同序）。
    - 删自写开帧 `dirtyRegionTracker.BeginFrame(block)`；推进不变。
    - `MarkLighting` 移到 `PrepareFrameLighting` 之后、`Classify` 之前。
    - `Classify({ animated, sustain=false, lightChanged, renderOnce=快照 renderOnceSerial 变化, visualPanelsProgressOnly, 真实调试开关, 调试&&FPS })`；B 的“renderOnce 并入 active”临时写法删除。
    - 删自写 `active`、自更新末帧锁存（原 `sleepLatch.Update(true, active && !settle)`）、`RequireFull(0,{false,false})`、直接 `ForceFullDamage`/`ResolveDamage`/`IncludeDamage`。
    - `hostedIdleFrame_ = !demand.hasActiveRendering || settle`；`hosted->finalFrame = settle || demand.finalIdleFramePending || !demand.hasActiveRendering`。
    - 外框/包络测量不变（原 `if (hosted)` 改为普通块，缩进不动）。之后：默认 `hosted->damage = {RECT{}, false}`（无计划时空且非整块）；`ShouldPresent()` 时 `BeginDamage(block, 登记表, 候选, false, false)` → `ObserveBarVisuals` → `ResolveBusiness` → `ResolvePresent({business, bounds, …, registryHasDamage, debug})` → `ResolveDebugPresent`；`damage.local` = 最终提交范围平移到块局部并裁剪，`full = ResolvedFullDamage() || plan.fallback`，`revision = plan.revision`；记 `hostedRevision_`、`hostedPlanHasPixels_ = !damage.Empty()`。
    - 非宿主路径全部删除：`replaced`/`ExternalContextSink::Attach`/目标图像、非宿主静止与空闲早退、`coordinates`、所有 `hosted ? … : …` 的非宿主分支、尾部整段非宿主绘制（只认 PanelMembers、自画调试框）。
  - `CompleteExternal`：无打开帧仍无副作用；`revision/planHasPixels` 用 `std::exchange` 取出；失败（或防御：有像素计划却未光栅）→ 有计划 `Reject(revision)`、无计划 `Retain()`，`CompleteAttempt(失败, recreate)`，设备丢失/重建处理同原；成功且有计划 → 先 `CompleteAttempt(成功, externalBlock_)` 再 `Accept(revision, {}, &final)`（空计划同样受理）；休眠条件 `(final || hostedIdleFrame_) && !ShouldPresent()`。删除直接 `CommitPresented`/登记表 `Commit`/`ClearFull`/`externalDebugBounds_`。
  - 需求决策调用 UI3 基类 `SurfacePresentDecision::CompleteAttempt`（`static_cast` 取基类引用）：主栏派生类的同名函数按 ULW 四步换算，不适用于图层块。
  - 成员：删 `externalTarget_`、`externalDebugBounds_`、`pendingDebugBounds_`；新增 `hostedRevision_`、`hostedPlanHasPixels_`。`DiscardHostedDevice` 去掉 `externalTarget_.Reset()`。
  - 快照删只服务非宿主的字段 `anchor`、`residentBackgroundOpacity`、`residentContentOpacity`、`appliedTheme`、`debug` 及其填充；`PublishExternalRenderSnapshot()` 去掉锚点参数。
  - `BarUISetClass::RenderExternalFrame` 去掉 `dc` 参数，`hosted` 不再有默认值；`hosted == nullptr` 返回 `Retry`。`RenderExternal` 同步去掉 `dc`。
  - R1 暴露的缺登记（笔型菜单开合，B 登记的 (356,172)/(356,168)）：成员登记表 `draw.extension-{softpen,hardpen,highlighter}` 的状态采样补 `DrawAttributeBar_PenTypeExtensionArrow` 的 `angle`。见下“缺陷定位”。
- `Bar.Main.cppm`：两个声明同步（`PublishExternalRenderSnapshot()`、`RenderExternalFrame(frame, block, interval, hosted)`）。
- 调用点只改实参（`({})`→`()`、去掉 `nullptr,`）：`Draw3.WhiteboardControlsHost.cpp`（2 行）、`Bar.Interaction.cpp`（2 行）、`Bar.MultiTarget.Test.cpp`（4 行）、`Bar.Host.Test.cpp`。
- `Bar.Host.Test.cpp`
  - `CheckExternalFrames` 迁到宿主路径（检查名不变）：每帧 `RenderExternalFrame(context, block, interval, &hosted)`，`Continue` 时把 `hosted.paint` 整块画进 1200x400 存储再 `CompleteExternalFrame`。`active-red-and-block-blue` 改为“首帧 `!hosted.finalFrame`”，`final-green` 改为“静止末帧 `hosted.finalFrame`”（红/绿框由 Draw3 自画）；其余断言不变（宿主 `CompleteExternal` 休眠时同样返回 `Idle`，`desktop-content-does-not-wake-whiteboard` 的 `render()==Idle` 仍成立）。
  - `CheckHostedPartialDamage`（`bar.hosted.partial-damage-matches-full`）：56 帧扩到 200 帧，追加 56 帧打开绘制属性面板、96/116 色块 4 悬停进入/离开、136/142 色块按压/松开、160 帧面板打开时切小尺寸（交互实例改 `appliedSizeMode/requestedSizeMode` → `CollapseAuxiliaryPanelsForSizeSwitch(false)` → `Load()` → 发布，即 worker 同一换档入口）；全程逐帧局部累积 = 整块。
  - 新增 `bar.hosted.size-switch`（放在同一函数尾）：换档首帧 `damage.full`、发布后 `ExternalPanelMask()` 不含绘制/橡皮/形状/More、本体高度差 = 大/小尺寸 `barHeight` 差（缩放 1，误差 ≤1px）。
  - 新增 `CheckHostedRepublish`（在 `CheckHostedPartialDamage` 之后调用）：`bar.hosted.republish-no-raster`（静置到空闲后重发相同快照 6 次，每帧损伤空、0 光栅）；`bar.hosted.current-tool-cursor-partial`（选中态按钮即当前工具按钮，按钮内 24 个光标位置、每帧重发快照；每帧非整块、局部面积 < 块一半、局部累积 = 整块，且至少有局部帧）。无光栅帧按 Draw3 方式 `CompleteExternalFrame(hr, true, false)`。
  - `CheckHostedHoverFeedback`：静置阶段改严格（删 `frame(bool strict)` 的容忍分支与 `settleMismatch*` 统计；不一致时 `broken` 带阶段名）。

### 与 c0 / 复核更正的偏离及理由

1. `RenderExternalFrame` 保留 `HostedBarFrame*` 指针形参（c0 建议改引用）：只删 `dc`，调用点改动最小；空指针返回 `Retry`。
2. 需求决策走 UI3 基类 `CompleteAttempt`：c0 伪代码写的 `state.presentDecision.CompleteAttempt({true,…})` 在 `BarPresentDecision` 上会解析到 ULW 版本（参数类型不同），编译不过且语义不符。
3. 换档用例放进 `CheckHostedPartialDamage` 的同一脚本（而不是单独函数）：同一次运行同时满足“扩展段逐像素一致”和 `size-switch` 三条断言，少一份夹具。
4. `hostedPlanHasPixels_` 取 `!damage.Empty()`（块局部、已裁剪），与 Draw3 判定 `S_FALSE` 的条件一致。
5. 笔型菜单缺边：在成员登记表采样处补箭头角度（规范要求的“在登记处修”），没有在宿主写分类分支，也没有扩包络。

### 缺陷定位（B 登记的笔型菜单开合缺边）

- 临时诊断（已删除）：静置阶段不一致时把累积图、整块图、上一帧整块图落盘，比对差异包围盒。菜单打开的 12 帧里，差异始终在 x≈355–367、y≈165–178 的小块，而本帧整块相对上一帧的变化范围也延伸到 y≈178；损伤矩形底边只到 162–172。
- 该小块是绘制属性面板笔型扩展入口的箭头：`Bar.DrawAttribute.cpp` 约 1066–1074 在菜单开合时 `extensionArrow->angle.SetTar(...)` 旋转；登记表 `draw.extension-*` 的采样只含进度、文字透明度、缩放、位置、颜色、光材质、当前/按压，不含角度，所以旋转帧登记表判定“像素未变”，箭头留下旧像素。桌面共用同一登记表，属同一缺口（桌面自检未覆盖菜单开合）。
- 修法：三个槽位的采样都加 `angle.val`。箭头在槽位包络内旋转，包络不变；角度只在推导阶段写入、绘制循环不按槽位改写，纯度检查不受影响（`--ui3-attribute-dirty-test` `purity=0`）。修后静置阶段严格比较通过。

### 等价性要点

- 桌面：`RenderFrame` 未改；唯一共享改动是登记表多采样一个角度值，只在箭头旋转帧增加损伤。`--ui3-attribute-dirty-test` 全部计数与 B 收尾相同，golden 35 个 `.bgra` 与基线逐字节相同。
- 宿主出帧/整块：快照到达不再是需求；原自写 `active` 中的 `updated`、`replaced` 去掉，`animated/lightChanged/renderOnce` 作为 `Classify` 事实，`fontPending` 改为 `ObserveFont`；结构事实整块集合与原来逐项相同（原条件里的 `active && !HasPendingDamage` 现在由 `Classify` 的未分类兜底给出）。
- 定格帧：原先锁存以“定格视为无活动”更新，本帧即末帧；现在定格帧走 `RequireFull`，锁存按有活动处理，受理后靠 `hostedIdleFrame_` 休眠，下一次批次（若有）补一个无像素的空计划把锁存推到已呈现。只多一次无光栅批次，像素不变。
- 失败：原先失败一律 `Retain`；现在有计划时 `Reject(revision)`（同为 `RetainForRetry(true)`）。原先无光栅批次被拒收也整块，现在无计划的成功收尾不碰跟踪器（它没有光栅任何像素）。
- `CheckExternalFrames` 换路径后 bar.external.* 检查名全部保留，无用例消失。

### 构建与测试

- 构建：`build-surface-c-b.log` EXIT=0（2 分 11 秒）；诊断构建 `build-surface-c-b-diag.log` EXIT=0（诊断代码已删）；最终 `build-surface-c-b2.log` EXIT=0，无 `error C`/`error LNK`。
- `--ui3-host-offscreen-test`（最终二进制，`selftest-surface-c-b2`）exit=0：`checks=1116 failures=0`（C-a 为 1113，新增 `size-switch`、`republish-no-raster`、`current-tool-cursor-partial`）。`bar.hosted.partial-damage-stats compared=200 partial=101 full=25 skipped=74 changed=90 small=76`；`bar.hosted.hover-stats probes=32 partialFrames=1163 penProbes=4 thicknessProbes=3 …`（静置阶段严格，无不一致）。修箭头前的一次运行（宽容版）同样 1116/0，但 `settleMismatches=42`。
- `--draw3-layers-test` exit=0（`PASS UlwDirtyRect manual composition`、`PASS DComp`）；`--draw3-environment-retarget-test` exit=0（DComp/ULW PASS）；`--ui3-input-worker-test` exit=0（PASS）。
- `--ui3-attribute-dirty-test` exit=0（因改了桌面共享登记表而加跑）：`steps=89 frames=4190 compared=4169 violations=0 prodViolations=0 purity=0`，`NATURAL-SUMMARY … mismatches=0 missed=0 unsettled=52 transient=9 partial=88 meanArea=0.0424568`，`HOVER-EQ-SUMMARY passes=4 frames=3688 presented=1431 diffs=0`，与 B 收尾相同。
- golden：`--ui3-golden-dump …\c-b-golden` exit=0，`scenes=37 ok=35 skipped=2 failed=0`；`manifest.txt` 与 `base-golden` 逐行相同，35 个 `.bgra` 逐字节相同。
- 检索：`RenderExternal`/`CompleteExternal` 内无 `ForceFullDamage`、`ResolveDamage`、`sleepLatch`、`CommitPresented`、`ClearFull`、`active`、`ResolveFrameDamage`；唯一 `RequireFull` 是结构事实。
- 未跑：开窗自检（`--draw3-whiteboard-window-test`、`--draw3-hidden-test`）、headless、`--ui3-geometry-attribute-test`、MultiTarget 基准。

### 遗留

- Draw3 侧本步未动：`FinishSkippedBar`/`barSkipped` 仍把无光栅批次延到受理或下一批再 `CompleteExternalFrame(S_OK,false,false)`；协调器的“无计划无副作用、空计划受理”与此兼容。独立准入信号、`S_FALSE` 立即收尾属下一步（C4）。
- c0 §3.12 提到宿主不调用 `AdvanceRecallChromeIdle`、`PrepareMainPanels`（桌面帧有）；本步的离屏矩阵（面板开合、悬停、按压、换档、工具按钮内光标、重发快照）未暴露由此导致的旧像素，未改。
- 每次重发快照仍会产生一次无光栅批次（命中版本递增，Q-X1 只记录）。
- `CheckHostedHoverFeedback` 开头注释“不重发快照，避开 R1 整块兜底”已过时，未改。

## C-c Draw3 准入信号、空批次收尾、确认合同、调试框、规范（2026-12-08，快照 `surface-c-c` 4813cc52）

目标：Draw3 侧接上 A 的管线合同（Q-C1 甲、Q-D3 A）：控件批次拆出独立准入信号，无光栅批次立即收尾，所有终态收尾打开的主栏计划，主栏块的末帧只取主栏管线。快照先存，本节后写（快照不含本节）。

### 改动

- `Draw3.PresentationLayers.h`
  - `PresentationLayer::advanceRequested`（宿主推进需求）。
  - `LayerTable::LayerChanged`：信号为真即为真（`TileChanged`、`Submit`、`AddChangedBounds` 不看它：本身不是像素/命中变化，提交由 `BeginBatch` 改写后的块决定）。
  - `UpdateSleepFrames`：`active` 并入信号。
- `Draw3.WhiteboardControlsHost.cpp`
  - `Prepare`：非冻结分支不再预标三块 `redraw`，改设 `layer.advanceRequested = true`（保留 `tiles.resize(3)` 与空 bounds 兜底）；冻结分支清信号。
  - `BeginBatch`：首行（冻结判断之前）清信号；`RenderExternalFrame` 未返回 `Continue`（未成批）时恢复信号再返回 false。删除 `FinishSkippedBar` 调用。
  - 主栏块调试框：`debug = {redraw ? 本批损伤 : 已提交主栏块的框（裁到块内）, s.frame.finalFrame, 调试开关}`，不再与翻页联合判定末帧，也不再写 `lastDamage[0]`。翻页两块保持原联合 `final` 与 `lastDamage`。
  - `DrawEnded(0, S_FALSE)`：立即 `CompleteExternalFrame(S_OK, false, false)`；其他结果 `CompleteExternalFrame(hr, false)`；两者都置 `barCompleted`。删除成员 `barSkipped` 与 `FinishSkippedBar`（含 `Accept` 内调用）；`Discard` 的 `E_FAIL` 收尾保留。
- `Draw3.TransparentPresentation.cpp`
  - `PrepareLayerWork`：隐藏取消处（`hidden` 为真时）清该层信号。
  - `PrepareWorkUnit`：准入估算在信号为真时用全部块（沿用 `dirtyTiles` 的可见性过滤 `visible || dcomp`），否则用 `dirty`；`beginControlsBatch` 条件 `advance || !dirty.empty()`；`beginControlsBatch` 之后容量解析失败时先调 `controlsRejected()`（宿主 `Discard(false)` → 主栏计划拒收）再 `MarkRuntimeFailure`。S_FALSE 处注释改为“立即按空批次收尾”。
  - `RunPresentationLayersTest`（DComp 段，形状编辑器预绘批次块之后）新增一条用例，见下。
- `Draw3.DrawingController.cpp` `stageControls` 冻结/最小化分支清信号。
- `Bar.Host.Test.cpp` `CheckWhiteboardStateDeadlines` 的 `admit`：`advanceRequested || redraw` 收集块（与生产 DComp 估算相同：生产在有信号时按全部块）。
- 规范：`ui3-layers.md` §7.1 第 5 条末句改为按光栅确认并列出五条 Draw3 合同；第 6 条补 `ownsDebugOverlay`。`whiteboard.md` 白板控件层 §3.1 改写准入信号、主栏块按光栅确认与 S_FALSE 立即收尾、主栏块独立末帧与框、状态指示器只附着主按钮（Q2）；§2 的 `RenderExternalFrame` 签名去掉 `dc`（C-b 已删）。两文件保持无 BOM + CRLF。

### 合同核实（prestart-review §2.1 五条）

1. 无计划时仍给绘制回调：`RenderExternal` 宿主分支在 `ShouldPresent()` 为假时给空、非整块损伤，`hosted->paint` 无条件赋值（读码确认，未改）。
2. 取消候选不清信号：`CancelPreparedLayerWork` 不碰信号与 `redraw`；只在 `BeginBatch` 首行、冻结/最小化、`Prepare` 冻结、隐藏取消处清；`BeginBatch` 未成批时恢复。宿主取消候选（`stageControls` 的 `Changed` 分支）→ `Discard(restage)` → `dirty` → 下一次 `Prepare` 重新申请。
3. 终态收尾：容量失败此前只 `MarkRuntimeFailure` 后返回，计划要等恢复链（推断为目标代次变化 → `invalidateControls` → `Invalidate` → `Discard`）；恢复链跨 `DrawingController` 多处，未能在只读范围内逐条证实一定走到，故按“否则补调”在失败处补 `controlsRejected()`（`Discard` 对已收尾计划是空操作，恢复后的再次 `Discard` 同样无副作用）。前块失败 `break` 已经走 `FAILED(hr)` 分支的 `controlsRejected`（读码确认）。光栅失败的块 0 在 `DrawEnded` 已拒收，随后的 `Discard` 是空操作。无计划/未光栅的 `DrawEnded`（手动合成就地补画回调 `controlsDrawEnded`）由协调器 `externalPending_` 守卫保证无副作用（C-b 已有）。
4. 设备代次：`DiscardHostedDevice` 置 `externalRetry_`，下一帧开计划前 `RequireFull`（C-b 已有）。
5. carry：未改，`RasterCarryPending` 照旧进入 `dirtyTiles`。

### 与 c0 / 复核更正的偏离及理由

1. `BeginBatch` 未成批时恢复信号（c0 只写“开头清”）：原先预标的 `redraw` 在未成批时不会被改写，层继续判定变化、下一轮重试；只清不恢复会让 `externalPending_` 之类的暂时失败后层停止申请（`staged` 仍为真，`Prepare` 只在 `Changed` 时重登记）。恢复后与原行为等价，也符合合同 2“直到重新成批”。
2. 主栏块无光栅批次沿用**已提交**主栏块的框（读 `s.target->upperLayers.Committed(Controls)`），而不是置空：置空会让调试开启时每次“框 X → 空”都触发 `TileChanged` 与 DComp 脏块判定，多光栅一次。框的实际范围仍由 Draw3 按光栅计划的 `mark` 画；宿主不再自记。离屏测试中宿主没有 `target`，取空。
3. 隐藏取消处清信号后，若层已以隐藏态提交且无其他变化，`Submit` 为 `Unchanged`、不回调 `Accept`，`staged` 保持为真、控件层时钟保持活动且已到期（`layerWait` 可能给 0 等待）。原先预标 `redraw` 会让隐藏期每次登记都提交一次并 `Accept`。白板工作区选择态不走辅助输出（`Bridge::SelectionUsesAuxiliaryOutput` 对白板为假），控件层只在白板存在，隐藏只可能出现在切换过渡帧；按任务要求落地，记为遗留观察项。
4. 新用例的桩在 `beginBatch` 首行自己清信号：清除点按规定在宿主 `BeginBatch`，Draw3 不清；桩按同一合同实现。

### 等价性要点

- 准入：有信号时估算 = 全部块（`visible || dcomp`），与原先预标 `redraw` 时 `dirtyTiles` 的结果逐条相同（`TileNeedsRaster` 对 `redraw` 恒真），`AdmitLayerBatch` 的预算判定不变；`withdrawingHit`、保底准入不变。`bar.hosted.deadline.*`（`!admit(0) && admit(100)` 等）全部通过。
- 原先预标 `redraw` 的块若 `BeginBatch` 判定无损伤会被改写为假，所以开批次后的光栅集合不变；差别只在开批次前：`dirtyTiles` 不再因预标而含全部块（只用于估算，已替换），`TileChanged`/`Submit` 在开批次前不再因预标视为变化（推断：开批次前若有提交走到控件层，原先会因预标而就地光栅、调用已清空的 `frame.paint`；现在不会被判为需要光栅。未专门验证该路径是否可达）。
- `UpdateSleepFrames`：信号与原预标 `redraw` 同样使层为活动；`debug.damage` 在开批次前由“整块”变为“空”，但 `BeginBatch` 整体改写 `tile.debug`，不进入提交。
- S_FALSE：原先延到层表受理（或下一批开始）才收尾；现在光栅阶段立即收尾，`Accept` 读 `ExternalNextDue()` 仍在其后。被拒收的无光栅批次不再让主栏 `Retain` 整块（它没有光栅任何像素），命中仍只在层表受理时发布。
- 调试关闭时主栏块 `debug.damage` 不参与变化判定（`showCapacity` 为假），像素路径与调试框改动无关。

### 新增用例（`--draw3-layers-test`，DComp 段）

`controls advance request without raster completes an empty batch`：控件块（可见、局部、空损伤）先以公共绘制器提交为基线；挂上桩后只设 `advanceRequested`（块 `redraw=false`）→ `PrepareLayerWork`：断言 `beginBatch` 调用 1 次（桩给空损伤、命中版本 +1、`debug.finalFrame=true`）、控件绘制 0 次、`drawEnded(0, S_FALSE)` 恰 1 次且无其他回调、信号已清、存在预备候选、`submit()==Accepted`、已提交块的命中版本为新值、层 `sleep.sleeping`。用例结束清空控件桩。第一次运行因桩未清信号失败（`requested=1`），桩补上与宿主相同的首行清除后通过。

### 构建与测试

- 构建：`build-surface-c-c.log` EXIT=0（1 分 17 秒）；改桩后 `build-surface-c-c2.log` EXIT=0；无 `error C`/`error LNK`。
- 自检（`selftest-surface-c-c`，第一次构建）：`--ui3-host-offscreen-test` exit=0（`checks=1116 failures=0`，与 C-b 相同，含 `bar.hosted.deadline.*`）；`--draw3-environment-retarget-test` exit=0（DComp/ULW PASS）；`--page-control-hidden-test` exit=0（`[PageControlHidden] failures=0`）；`--draw3-layers-test` exit=1（新用例桩问题，见上）。
- `--draw3-layers-test`（`selftest-surface-c-c2`，改桩后构建）exit=0：`PASS UlwDirtyRect manual composition`、`SKIP Win7Dwm`、`PASS DComp`。第二次构建只改了该测试桩，其余三项沿用第一次结果。
- headless `--no-window`（`headless.ps1 -Tag surface-c-c`）exit=0（379 s），`FAIL` 行 0。
- 未跑：开窗自检 `--draw3-whiteboard-window-test`（含拒收重试 `retryOrder`、三块计数、调试框）、`--draw3-hidden-test`；`--ui3-geometry-attribute-test`、golden、全量门禁按约定由主 Agent 统一跑。

### 遗留

- 上文偏离 3：隐藏（选区 ULW）过渡期控件层可能保持“时钟活动且已到期、无提交”的状态，直到下一次宿主 `Changed`；需要 `--draw3-whiteboard-window-test`／实机确认白板进出选择态与切换工作区时无空转。
- 容量失败补调 `controlsRejected` 只读码验证，没有故障注入用例。
- 主栏块与翻页块的末帧现在各自判定，调试开启时主栏绿框可能先于翻页出现（Q-D4 已接受）；开窗与实机未看。
- `WhiteboardControlsHost::State::lastDamage[0]` 不再使用（数组保留三格，D 迁翻页时一并清理）。

## 修复轮 1（Codex）（2026-12-08，快照 `surface-c-fix1` 5d96eee1）

依据 `review-c-report.md`。按用户测试原则：只修行为缺陷、只跑相关最小自检，不做变异、不补用例与测试辅助接口；报告第 5 条（测试可绕过）不处理。

### 1. 阻塞 1：开帧后抛异常使计划悬挂

- 根因核实：`RenderExternal` 末尾先赋 `hosted->paint` 再置 `externalPending_`，返回后 `RenderExternalFrame` 才 `CaptureExternalHits`（分配命中候选）。宿主原先在 `RenderExternalFrame` 返回 `Continue` 之后才 `barCompleted = false`，抛 `std::bad_alloc` 时 Draw3 `PrepareWorkUnit` 捕获 → `controlsRejected` → `Discard(false)`，但 `barCompleted` 仍为真，跳过 `CompleteExternalFrame(E_FAIL)`，`externalPending_` 永远为真。
- 修法（`Draw3.WhiteboardControlsHost.cpp` `BeginBatch`）：调用 `RenderExternalFrame` 之前置 `barCompleted = false`；返回非 `Continue`（未开计划）时恢复为真再返回。异常路径下 `frame.paint` 已赋值（只有开了计划才赋值，赋值与置在途之间无可抛语句），`Discard` 收尾拒收；`Invalidate`（设备恢复）先 `Discard` 同样收尾。
- “无计划的 DrawEnded/Discard 无副作用”保持：未成批时恢复为真；在开计划前抛出时 `frame.paint` 为空（`BeginBatch` 开头 `s.frame = {}`），`Discard` 不调用协调器；即使调用，`CompleteExternal` 无在途计划时也直接返回。

### 2. 阻塞 2：主栏末帧使整层休眠

- `Draw3.PresentationLayers.h`
  - `Submit` 受理后与 `AdvanceIdleLatch`：层级末帧由“任一可见块末帧”改为“至少一块可见且所有可见块都末帧”（`all_of(!visible || finalFrame)`）。容量解析（`ResolveTileCapacities` 的 `idle = sleeping || 块末帧`）与 `UpdateSleepFrames` 读到的 `sleeping` 因此不再被主栏块单独带成休眠，翻页块的容量只由自己的末帧与真实整层休眠决定。
  - `UpdateSleepFrames`：控件层块在层未活动时增加“沿用已提交块自己的末帧”（`ownFinal`，只对 `LayerKind::Controls`）。否则主栏块独立末帧受理后，下一画布帧层级 `sleeping` 为假，会把主栏块改回非末帧、调试开启时重新提交并光栅（Q-D3 被破坏）。其他层的块末帧本来就是层级统一值，不受影响。
- 核对的其余层级 sleep 读点：`(due && finalFramePending)` 保留——控件层时钟只在宿主无排程（`Accept` 后无期限）或已登记待受理时“到期而未活动”，翻页仍在动画时宿主会排程、到期即 `Prepare` 设准入信号使层活动，不会走到这一项；去掉它会让调试开关切换后层停在 `finalFramePending`、`layerWait` 返回 0。`layerWait`（`finalFramePending` 计入期限）、`HasPendingFinalFrame`、自检读点不改。
- 已知小影响（仅调试开启）：主栏块独立末帧后，`UpdateSleepFrames` 按既有规则把末帧块的框换成整块范围，会多一次该块的提交与光栅（与 C 之前整层休眠时多一次相同，此后稳定）。

### 3. 阻塞 3：worker 换档后仍发布取色器开启

- 核实：桌面换档后同帧 `SubmitTargetsAndLayout`（`Bar.RenderLoop.cpp` 约 3405–3436）因属性栏已收起，按条件调用 `CloseColorPicker(true)`、`CloseThicknessSlider(true)`（协调器版即转调实例同名函数）；worker 换档后立即 `PublishExternalRenderSnapshot`，不经该段；worker 自己的 `HandleCommonHoverAndOcclusion` 要等下一次输入才清。
- 修法（`Bar.Interaction.cpp` `CollapseAuxiliaryPanelsForSizeSwitch`）：`renderThreadOwnsTree == false` 时，在 `SettleRecallChromeForWorkspace()` 之后按桌面同一条件（取色器打开/按下/捕获；粗细滑块悬停、固定、按压、拖动、预览拖动、微调拖动/物理、激活预览/驻留/进度、视图非 Preview、捕获）调用 `CloseColorPicker(true)`、`CloseThicknessSlider(true)`，顺序与桌面（收面板 → 笔型菜单 → 撤回外观 → 渲染图清理）一致。桌面分支（`true`）一行未改。

### 4. 重要 4：sustain

- `RenderExternal` 的 `Classify` 第二个实参由常量 `false` 改为 `inputs->sustain`（B 发布的电平）。桌面在 sustain 时另外标记四个功能组视觉键，那是整栏直拖的专用处理；白板策略不可拖动，宿主未搬此段。

### 5. 自报疑点（隐藏取消后空转）核实：真实，已修

- 读码链：`Prepare` 在状态变化或时钟到期时置 `staged = true`、`clock.active = true`、`nextDue = nowMs`、设准入信号；`PrepareLayerWork` 隐藏分支取消并清信号；若已提交块已是隐藏态（`visible` 已按 `!hidden` 提交）且无其他变化，`Submit` 为 `Unchanged`，修订不变，`syncControlsCommit` 不调用 `Accept` → `staged` 保持真；之后 `Prepare` 因 `staged` 直接返回，`layerWait` 对控件层 `clock.active` 为真、`nextDue` 已过，返回 0，主循环空转。到达条件：隐藏（`SelectionUlw` 或手动合成选择态）持续期间宿主再次到期（主栏/翻页仍有排程）或状态变化。白板通常不走辅助输出，但路径存在。
- 修法（`Draw3.TransparentPresentation.cpp` `PrepareLayerWork` 隐藏分支）：信号为真时清信号并把该层各块标 `redraw = true`，即恢复 C 之前“预标 redraw”在隐藏期的行为：`Submit` 照常提交隐藏态并清 `redraw`，修订变化 → 宿主 `Accept` 结束登记、按 `ExternalNextDue`/翻页期限重排（按帧率节拍，不空转）；宿主无期限时时钟停，层休眠。未采用“只让时钟休眠”：若隐藏开始到解除之间没有一次提交，宿主会停在登记态且时钟不再到期，解除隐藏后主栏不再推进。
- 风险说明：若隐藏在提交前解除，残留的 `redraw` 使下一轮 `dirty` 非空 → 正常 `beginControlsBatch` → `BeginBatch` 按真实损伤改写 `redraw`，不会以空绘制回调光栅。

### 构建与测试

- 构建：`build-surface-c-fix1.log` EXIT=0（1 分 10 秒），0 error，无 `error C`/`error LNK`/`warning C`。
- 自检（`selftest-surface-c-fix1`，因改了桌面换档共用入口加跑几何）：`--ui3-host-offscreen-test` exit=0（`checks=1116 failures=0`）；`--draw3-layers-test` exit=0（`PASS UlwDirtyRect manual composition`、`PASS DComp`）；`--page-control-hidden-test` exit=0（`[PageControlHidden] failures=0`）；`--draw3-environment-retarget-test` exit=0（DComp/ULW PASS）；`--ui3-geometry-attribute-test` exit=0（`checks=1589162 frames=144 failures=0`）。
- 未跑：开窗自检（`--draw3-whiteboard-window-test`、`--draw3-hidden-test`）、headless、golden、`--ui3-attribute-dirty-test`。修复 1、2、5 的异常/调试/隐藏路径与修复 3 的取色器换档没有新增用例覆盖（按用户要求不补），只经读码与上述回归。


## 修复轮 2 与收尾（主 Agent，2026-12-08）

- Codex 修复轮 1 复核（review-c-fix1-report.md）：
  - 阻塞 1（开计划后到置在途之前分配失败不拒收）：RenderExternal 在 BeginDamage 后用守卫 `OpenPlanGuard` 记下管线，异常退出时 `Retain()` 作废本次计划；绘制回调赋值后（同一块内）解除守卫。
  - 重要 2（ownsDebugOverlay 构造时未清初始覆盖层范围）：管线构造在该能力下同时清 `lastPresentedText/Frame/WindowBounds`。
  - 3、4（测试可绕过）：测试覆盖类，按用户要求不处理。
- 验证：构建 EXIT=0；`--ui3-host-offscreen-test`、`--draw3-layers-test` exit=0；headless `--no-window` 0 FAIL。
- 遗留（记录）：环境事务推迟 Accept 期间控件层时钟保持到期的同类空转（C 之前已有）；开窗自检（`--draw3-whiteboard-window-test`、`--draw3-hidden-test`）待最后征得用户同意后跑；每次重发快照仍有一次无光栅层表提交（Q-X1）。
- 状态：C 完成（未提交）。

## 父收尾：白板窗口开窗自检（主 Agent，2026-12-09）

- `--draw3-whiteboard-window-test` 在 B–F 开工前的 `8ac6bcd4` 上就已失败，失败点是翻页位置探针。原因是纹理任务树改为局部重画后，翻页块不再每批光栅，探针读到空矩形。
- 本任务树的 C/D 让主栏块和翻页块在无变化时都不光栅，同类探针问题扩大到主栏文字与悬停提示。修正只改测试探针（`Draw3.WhiteboardControlsHost.cpp` 的 `CopyAppearanceForTest`、`BeginBatch` 的文字记录、`DrawEnded` 主栏成功时替换），产品路径不变。
- 恢复用例改为“首批受理关闭位置，然后休眠”。详见父 `handoff.md` §6。
- 结果：三个开窗自检全部通过。

