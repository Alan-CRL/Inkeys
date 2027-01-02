# C0 拆分清单：白板宿主主栏迁入表面帧管线（开工前调查）

日期：2026-12-07。基线 HEAD `8ac6bcd4`（A 已提交 `d4ac80fa`）。只读调查，未改任何源码与任务文件。
行号全部是当前 HEAD；C 的 `prd.md`/`design.md` 与父审计里的行号基于 `ff6bd0a4`，已逐条重新定位（对照见 §5.4）。
标注：**[核实]** = 读码确认；**[推断]** = 未逐行验证或依赖运行时情形。

## 1. 摘要

1. 宿主分支的自写规则集中在 `Bar.RenderLoop.cpp:7532`（`active`）、`7533`（自更新末帧锁存）、`7595–7601`（`RequireFull(0,{false,false})` + 直接 `ForceFullDamage` + 直接 `ResolveDamage`）与 `CompleteExternal` `7752–7754`（直接 `CommitPresented`／登记表 `Commit`／`ClearFull`）。推进、观察段、包络测量、绘制闭包都已共用或属于呈现适配，可原样保留。[核实]
2. **核心风险结论（需用户裁定 D1）**：Draw3 控件层**同一时刻最多一份已光栅未提交的候选**（`prepared[i].ready` 单槽），但**层表受理（`WhiteboardControlsHost::Accept`）可以晚于下一批的 `BeginBatch`**（环境事务进行中 `syncControlsCommit` 提前返回，`Draw3.DrawingController.cpp:34033`、`34208`），且多次提交可合并成一次 `Accept`。主栏块现在是**按光栅确认**（`DrawEnded` 里直接 `CompleteExternalFrame`，`Draw3.WhiteboardControlsHost.cpp:646–656`），层表拒收由 Draw3 的 carry 补画（规范 `ui3-layers.md` §4.2 与 `whiteboard.md:541` 已写明“UI 侧已按光栅确认的损伤”）。因此**把主栏块的确认点定在光栅结束，A 的 §7.1 同步单计划合同无需扩展**；C-R4 原文“经层表受理回到管线”若照做，需要跟踪器与登记表支持多代待提交（UI3 大改）或“在途禁止开新计划”（动画会停滞），不推荐。
3. 独立准入信号可按 `PresentationLayer::advanceRequested` 落地，但必须同步改 4 个消费点并保持预算估算等价（§3.6）。
4. 尺寸档切换：白板换档是**定格帧**（样式变化即 `settleAnimations`，`7325–7328`），且白板**没有主按钮**（`Bar.MainLayoutPolicy.cppm:29–30`、`Bar.RenderLoop.cpp:6661`），C-R2 里的“动画”在白板不可见；真正缺的是**收起附属面板**，且必须在白板内容状态的持有者（交互 worker）上做（§3.7，需用户确认 D2）。
5. Q2 已是现状：桌面在白板期间 `RenderFrame` 直接 Idle（`10571–10577`），状态指示器命令留在全局队列，回到桌面后才 `Advance`；宿主图不消费（`6159`）。写法改为按策略 `owner_.policy.showMainButton` 声明（§3.9）。
6. 非宿主外部帧分支只被 `Bar.Host.Test.cpp` 的 `CheckExternalFrames` 使用；**`Bar.MultiTarget.Test.cpp` 实际走宿主路径**（`238` 传 `&hosted`），父审计这条有误（§3.10）。
7. 门禁与变异：C 的变异点全在 `Bar.RenderLoop.cpp` 与 Draw3，**不在 `InkeysHeadlessTests` 里**，A 的 `mutate_a.py` 模板（只构建 headless）抓不到，需要改成构建 Inkeys 并跑 `--ui3-host-offscreen-test`；变异“尺寸档 SetDirect”在白板是等价变异，需换锚点（§6.4）。

## 2. 现状清单

### 2.1 `RenderExternalFrame` / `CompleteExternalFrame`（`BarUISetClass`）

| 行 | 内容 | 归属 | C 的处理 |
| --- | --- | --- | --- |
| 7176–7219 | 取快照（锁内）、宿主样式 `ScopedThemeStyle`、懒建 `externalGraph_` 与协调器、调用 `RenderExternal`、`Continue` 时 `CaptureExternalHits(++externalFrameVersion_)` | 状态应用 / 呈现适配 | 留；删非宿主后 `dc` 参数与可空 `hosted` 变成死参数（§3.10） |
| 7221–7234 | 设备丢失取消路由输入、`CompleteExternal`、按需受理命中、未应用快照时返回 `Continue` | 呈现适配 | 留 |
| 7292–7298 | `ExternalNextDue`：快照未应用 → `time_point::min()`（Draw3 据此立即排批） | 呈现适配（唤醒入口） | 留（见 §3.12：每次重发快照仍会排一批无光栅批次） |

### 2.2 `BarRenderLoopCoordinator::RenderExternal`（7300–7728）逐段归属

| 行 | 内容 | 归属 | C 的处理 |
| --- | --- | --- | --- |
| 7308 | `externalPending_` 守卫：上一帧未收尾不开新帧 | 呈现适配（单计划守卫） | 留，它正是“同一时刻一份计划”的保证 |
| 7312–7323 | `replaced`、`ExternalContextSink::Attach`、目标图像失败 | 非宿主 | 删 |
| 7325–7328 | `styleChanged`（深浅色、透明度、尺寸档）→ `hosted->settleAnimations = true` | 状态应用（结构事实） | 留，作为 `RequireFull()` 的事实之一 |
| 7329–7332 | `whiteboardFrame_`、`hostedShape_`、`updated`、`sceneChanged` | 状态应用 | 留；`updated` 不再作为出帧需求 |
| 7334–7336 | `hostedStructural`（布局、面板布局、布局代次、缩放、DPI） | 结构事实 | 留，喂 `RequireFull()` |
| 7337–7338 | 非宿主静止早退 | 非宿主 | 删 |
| 7339–7362 | `nextDue_`、`externalTarget_`、`ExternalCoordinates` 结构体、`!hosted` 时 `emplace` | 结构体被绘制闭包复用（7621） | 结构体留，`7361–7362` 删，`externalTarget_` 删 |
| 7364–7429 | `if (updated)`：抄交互状态、面板布局、撤回外观、尺寸档、按钮布局、`feedback` lambda、`ApplyExternalFeedback`、常驻透明度/主题、光照输入闭包 | 状态应用 | 留；`7376–7383` 改调共享入口且只在档位变化时调用（§3.7）；`7389–7411` 与 `7412` 归 B；`7413–7415` 的 `hosted ? … : …` 删非宿主分支 |
| 7430–7442 | 场景投影（`hasContent`、激光、撤回可用性） | 状态应用 | 留；`sceneChanged` 作为结构事实 |
| 7444–7483 | 组装 `BarRenderFrameSnapshot`、宿主缩放与外框、根节点锚点 | 推进输入 / 宿主外框 | 留；`7452`、`7478`、`7482` 的非宿主三元分支删 |
| 7484 | `RefreshLocalizedText` | 推进（共用） | 留 |
| 7485 | `fontPending = FontAnimationsActive()` | 分类输入 | 改为 `ObserveFont(pending, uncovered)`（§3.8） |
| 7487 | `fontPolicyChanged` | 结构事实 | 留，喂 `RequireFull()` |
| 7488–7490 | `SetFrameZoom`、`BeginFontFrame` | 推进（共用） | 留 |
| **7491** | `state.dirtyRegionTracker.BeginFrame(block)` | **分类/解析（自写）** | 删，由 `BeginDamage` 开帧（观察只在 `ObserveBarVisuals` 内，`8503–8857`，开帧晚于推进安全） |
| 7492、7499 | `SubmitTargetsAndLayout`、`AdvanceAnimationsAndDeriveLayout` | 推进（共用） | 留；返回值即 `advanced`，`state.visualPanelsProgressOnly` 即 `progressOnly` |
| 7493–7498、7500–7512 | 悬停提示计时测试钩子、轮播唤醒 | 推进 / 测试观察 | 留 |
| 7513–7531 | 光照输入（宿主光标样本、定格时重置状态机）+ `PrepareFrameLighting`（= UI3 `AdvanceSurfaceLighting`，`Bar.Main.cpp:99–104`） | 光照阶段（共用）+ 宿主光标样本 | 留；`MarkLighting` 要提前到这里（§3.2） |
| **7532** | `active = updated \|\| sceneChanged \|\| replaced \|\| animated \|\| lightChanged \|\| fontPending` | **分类（自写，R1 根因）** | 删 |
| **7533** | `state.surface.debug.sleepLatch.Update(true, active && !settle)` | **分类（自写）** | 删（`Classify` 内部更新同一锁存，重复调用会错拍） |
| 7534–7539 | 非宿主空闲早退 | 非宿主 | 删 |
| 7541 | `hostedIdleFrame_ = !active \|\| settle` | 分类派生 | 改由 `Classify` 结果派生（§3.2） |
| 7542–7585 | 面板继承同步、本体与外框测量、`PredictMainBarAnimationEnvelope`、`reserve`/`animating` | 包络/外框测量（呈现适配输入） | 留 |
| **7586–7606** | `IncludeDamage(attempt)`、`MarkLighting`、`RequireFull(0,{false,false})`（7597）、直接 `ForceFullDamage`（7598）、`ObserveBarVisuals`、直接 `ResolveDamage`（7601）、写 `hosted->damage` | **分类与解析（自写）** + 观察段（共用） | 只留 `ObserveBarVisuals`；其余改为 `BeginDamage → ResolveBusiness → ResolvePresent → ResolveDebugPresent` |
| 7607 | `hosted->lighting` | 呈现适配输出 | 留 |
| 7608 | `hosted->finalFrame = settle \|\| finalFrame \|\| (!active && !retry)` | 分类派生 | 改由 `Classify` 结果派生 |
| 7609–7611 | `panelMask`、`externalBlock_` | 呈现适配输出 | 留 |
| 7612–7689 | `hosted->paint` 绘制闭包（附着 Draw3 上下文、事务、`DrawMainBarContent`、测试标签） | 绘制回调 | 留 |
| 7690–7692 | `externalPending_ = true`、`frameOrdinal_`、`Continue` | 呈现适配 | 留，并记下本帧计划修订号（§3.2） |
| 7695–7727 | 非宿主绘制：只认 `PanelMembers` 键否则整块、自画调试框、自己 `Clear` | 非宿主（第三套规则） | 删 |

### 2.3 `CompleteExternal`（7730–7763）

| 行 | 内容 | 归属 | C 的处理 |
| --- | --- | --- | --- |
| 7733–7737 | 守卫、`rasterized` 时 `NotifyExternalEndDraw` | 呈现适配 | 留（守卫同时保证“无计划的 DrawEnded”无副作用，§3.11） |
| 7738–7750 | 失败：`surface.Retain()`、设备丢失丢目标、返回 `Retry`/`DeviceLost` | 受理失败 | 改为 `Reject(revision)`（无计划时 `Retain()`）+ `CompleteAttempt(失败)` |
| **7752–7754** | 直接 `dirtyRegionTracker.CommitPresented()`、`visualPanels.Commit(serial)`、`surface.ClearFull()` | **受理（自写）** | 删，改 `CompleteAttempt(成功)` → `Accept(revision, {}, &final)` |
| 7755 | `externalDebugBounds_ = pendingDebugBounds_` | 非宿主 | 删（连同成员 `externalDebugBounds_`/`pendingDebugBounds_`，2599） |
| 7756 | `formatCache->Clean()` | 呈现适配 | 留 |
| 7757–7762 | 锁存 `CommitPresented() \|\| hostedIdleFrame_` → 挂起时钟、`nextDue_` | 休眠 | 改用 `Accept` 给出的 `finalCommitted`（`Accept` 内部已 `CommitPresented` 锁存） |

### 2.4 Draw3 侧（`Draw3.WhiteboardControlsHost.cpp` 全文已读，786 行）

| 位置 | 内容 | 与管线的关系 |
| --- | --- | --- |
| 123–129 `FinishSkippedBar` | 主栏 `S_FALSE` 批次延迟到受理/下一批/取消时按无光栅帧收尾 | C 删除（§3.5） |
| 388–403 `Discard` | 主栏未收尾时 `CompleteExternalFrame(E_FAIL)`；清翻页候选 | 留（取消路径的拒收） |
| 436–492 `Prepare` | 状态变化或层时钟到期时登记批次；`486–491` 预标三块 `redraw = true` 作为准入信号 | C 改为 `advanceRequested`（§3.6） |
| 536–628 `BeginBatch` | `546` `FinishSkippedBar`；`567` `RenderExternalFrame`；`599–621` 三块各自判定（主栏取 `s.frame.damage`，翻页取 `PendingDamage` 并在动画/定格时整块） | 主栏块改取管线计划；翻页段不动（D） |
| 630–636 `Paint` | 主栏调 `s.frame.paint`，翻页调 `pages.Draw` | 不变 |
| 638–672 `DrawEnded` | 主栏：`S_FALSE` 记 `barSkipped`，否则立刻 `CompleteExternalFrame(hr)`（**光栅即确认**）；翻页：`pages.DrawEnded` | 主栏改为光栅结束即收尾计划（成功受理/失败拒收/`S_FALSE` 空计划受理） |
| 674–736 `Accept` | 层表新修订：`FinishSkippedBar`、受理命中、翻页 `Accept`、发布白板光照域、排下一帧 | 主栏块不再在这里收尾；其余不变 |

`Draw3.TransparentPresentation.cpp`（只读相关段）：

| 位置 | 内容 |
| --- | --- |
| 1541–1631 | `SurfaceContent`、`TileRasterHistory`（carry）、`RasterCarryPending`（1575）、`PlanTileRaster`（1583） |
| 2297–2312 `SettleRasterCarry` | 屏上纹理修订 = 最新光栅修订时清 carry |
| 2316–2340 `WorkSubmission` | 析构时：本次拒收 → `controlsRejected`（→ `host->Discard(false)`）；已提交或拒收 → 清 `prepared[i]` |
| 3312–3320 `SetControlsPainter` | 注册 `beginBatch`/`drawEnded`/`rejectBatch` |
| 3467–3489 `PrepareLayerWork` | `LayerChanged` 为假则取消候选；`prepared[i].ready` 为真时**不再准备**（单槽） |
| 3491–3501 `PrepareOverdueLayerWork` | 同样只在无候选时准备 |
| 3503–3612 `PrepareWorkUnit` | `dirtyTiles`（3513）、`AdmitLayerBatch`（3531）、`beginControlsBatch` 只在 `!dirty.empty()` 时调用（3541–3546）、光栅后 `controlsDrawEnded(j, hr)`（3590）、未光栅块 `controlsDrawEnded(j, S_FALSE)`（3594–3597，仅整体成功时）、失败 `controlsRejected` + `RejectCandidate`（3600–3607） |
| 3643–3651 | DComp 树重建时就地 `ApplyLayer`：只对形状编辑器回调 DrawEnded，控件块就地光栅不回调 |
| 4196–4202、4330–4350 | 手动合成：carry 未清的块标 `redraw`；无预绘候选时就地 `PaintManualTile` 并回调 `controlsDrawEnded` |

`Draw3.DrawingController.cpp`（调用方，只读相关段）：

| 位置 | 内容 |
| --- | --- |
| 34013–34106 `syncControlsCommit` | 已提交修订变化时才 `controlsHost->Accept`（34040–34046）；`controlsParked` 或“环境事务进行中且未冻结”时提前返回（34033） |
| 34107–34244 `stageControls` | 34208 先同步受理；34232–34238 已有候选且状态又变 → 取消候选 + `Discard`；34239–34242 无候选才 `Prepare` |
| 34110–34174 | `SetControlsPainter` 注册（弱引用宿主） |
| 24071–24095 `setControlsFrozen` | 冻结/解冻时直接把 `controlsRevision` 设为当前已提交修订（**跳过该修订的 `Accept`**） |
| 36063–36078、36254、36594–36600 | 提交后同步受理的三个调用点 |

## 3. 风险点逐条

### 3.1 设计与当前 API 不符（A 实际交付的管线没有 `SurfaceAdvanceFacts`/`Plan`）

- 现象：父 `design.md` §2 与 C `design.md` §1 写的是 `SurfaceAdvanceFacts`、`pipeline.Plan(facts, observe)`、`Rasterized/Accepted/Rejected`、`SurfacePresenterCaps::deferredAcceptance`、`SurfaceFramePlan::Kind`。
- 证据：A 交付的公开接口是 `RequireFull`/`ObserveFont`/`MarkLighting`/`Classify(SurfaceDemandInputs)`/`BeginDamage`/`ResolveBusiness`/`ResolvePresent`/`ResolveDebugPresent`/`Accept`/`Reject`/`Retain`（`UI3.SurfaceFrame.cppm:400–646`），能力声明只有 `keepAlivePixel`（`365–369`）。[核实]
- 结论：C 的实现必须按 `ui3-layers.md` §7.1 的调用顺序写，不再引入 `Plan()`/`deferredAcceptance`。对应写法见 §3.2。

### 3.2 宿主帧改走管线的确定写法

现象/证据见 §2.2、§2.3。确定写法（伪代码，行号为插入位置）：

```cpp
// RenderExternal（宿主）——状态应用之后（≈7442 之后）
// 结构事实：没有视觉键登记，按 §7.1 用默认 RequireFull（立即整块 + 要求出帧）。
if (externalRetry_ || styleChanged || hostedStructural || sceneChanged || fontPolicyChanged || frame.settleAnimations)
    state.surface.RequireFull();
// ≈7485：字号需求与桌面同一入口（桌面 11126–11134）
state.surface.ObserveFont(state.spec.FontAnimationsActive(), state.spec.UncoveredFontAnimationsActive());
// 删 7491 的 BeginFrame；7492/7499 推进不变
const bool advanced = AdvanceAnimationsAndDeriveLayout(state, frame);
// 7531 光照阶段之后，Classify 之前标记光照键（§7.1 第 2 步）
if (lightChanged) state.surface.MarkLighting(…DidFramePrimaryLightChange(), …DidFrameCursorLightChange(),
    GetBarDirtyVisualKey(PrimaryLight), GetBarDirtyVisualKey(CursorLight));
const auto demand = state.surface.Classify({ advanced, /*sustain*/false, lightChanged,
    /*renderOnce*/ B 交付的快照出帧序号变化, state.visualPanelsProgressOnly,
    BarUiDebugModeEnabled, BarUiDebugModeEnabled && BarUiDebugFrameRateEnabled });
hostedIdleFrame_ = !demand.hasActiveRendering || frame.settleAnimations;
// 7542–7585 外框与包络测量不变，得到 bounds（布局坐标）
hosted->damage = {};                         // 默认：无损伤、非整块（Draw3 判定无需光栅）
hostedRevision_ = 0;
if (state.presentDecision.ShouldPresent())
{
    state.surface.BeginDamage(block, &state.visualPanels,
        state.visualPanelsPrepared ? &state.visualPanelsAttempt : nullptr, false, false);
    (void)ObserveBarVisuals(state, { frame.zoom, …MainBar…, &frame.moreButtons, false, {}, {} });
    const RECT business = state.surface.ResolveBusiness();
    const auto plan = state.surface.ResolvePresent({ business, bounds, false, false, false,
        state.visualPanelsPrepared && state.visualPanelsAttempt.HasDamage(), /*debug*/ … });
    const auto present = state.surface.ResolveDebugPresent({ plan.present, plan.business, bounds, {},
        false, false, /*debug*/ …, plan.debugFinalIdleFrame });
    RECT local = present.present; OffsetRect(&local, -bounds.left, -bounds.top);
    const RECT extent{ 0, 0, bounds.right - bounds.left, bounds.bottom - bounds.top };
    hosted->damage.local = IntersectDirtyRect(local, extent);
    hosted->damage.full = state.dirtyRegionTracker.ResolvedFullDamage() || plan.fallback;
    hosted->damage.revision = hostedRevision_ = plan.revision;
    hostedPlanHasPixels_ = !DirtyRegionTracker::IsEmpty(present.present);
}
hosted->finalFrame = frame.settleAnimations || demand.finalIdleFramePending || !demand.hasActiveRendering;
```

```cpp
// CompleteExternal（宿主）
if (!externalPending_) return Idle;              // 无计划的 DrawEnded（就地重画、重复回调）无副作用
externalPending_ = false;
if (rasterized) state.specTarget.NotifyExternalEndDraw(hr);
const auto revision = std::exchange(hostedRevision_, 0);
externalRetry_ = FAILED(hr);
if (FAILED(hr) || (!rasterized && hostedPlanHasPixels_))   // 后者是防御：有像素的计划不能按无光栅受理
{
    if (revision) state.surface.Reject(revision); else state.surface.Retain();
    (void)state.presentDecision.CompleteAttempt({ true, false, recreate, 0, {} });
    … 设备丢失/重建处理同 7741–7749 …
}
bool final = false;
if (revision)
{
    (void)state.presentDecision.CompleteAttempt({ true, true, false, 0, externalBlock_ });
    (void)state.surface.Accept(revision, {}, &final);    // 先 CompleteAttempt 再 Accept（§7.1）
}
owner_.barMedia.formatCache->Clean();
if ((final || hostedIdleFrame_) && !state.presentDecision.ShouldPresent()) { 挂起时钟; nextDue_ = externalHintDeadline_; … }
return Continue;
```

要点：
- `sustain` 恒为假：白板策略不可拖动（`Bar.MainLayoutPolicy.cppm:30` `draggable=false`），桌面 `sustainFlag` 只来自整栏直拖（`Bar.RenderLoop.cpp:6353–6367`）。这是事实输入，不是分支。[核实]
- `renderOnce` 的来源依赖 B（B-R4：出帧信号以序号进入快照）。现状 worker 写的是交互实例的 `frameSignals.renderOnceFlag`（`Bar.Interaction.cpp:6641`），宿主图读不到。[核实]
- 新增协调器成员 `std::uint64_t hostedRevision_ = 0; bool hostedPlanHasPixels_ = false;`（放在 2600 行旁）。`HostedBarFrame::damage.revision`（`UI3.DirtyRegion.cppm:465` 已有字段）只作诊断与测试断言；不改 `CompleteExternalFrame` 签名，单计划由 `externalPending_` 保证配对。
- 视口用 `bounds`（块的布局坐标）而不是 `block`：整块兜底应等于整块；映射替换（块平移/尺寸变化）由 Draw3 `PlanTileRaster` 的坐标比较自己退化整块（`1610–1611`），宿主报 `mappingReplacement=false`。[核实]
- `RequireFull()` 默认 `immediate=true` 在 `planOpen_` 为真时不会改跟踪器（`UI3.SurfaceFrame.cppm:403`）。宿主下一次 `RenderExternal` 只会在上一帧收尾后开始（`7308` 守卫），所以此时 `planOpen_` 恒为假。[核实]
- 删除 `7533` 后，末帧锁存只在 `Classify` 里推进一次；`Accept` 内部 `sleepLatch.CommitPresented()`（`626`）。若保留 `7533` 会与 `Classify` 双推进，末帧错拍。[核实]

### 3.3 Draw3 受理语义与 §7.1 同步单计划合同（核心风险）

逐问核实：

1. **同一时刻最多几份控件计划在途？** 已光栅未提交的候选最多 1 份：`PrepareLayerWork` 与 `PrepareOverdueLayerWork` 只在 `!prepared[i].ready` 时准备（`Draw3.TransparentPresentation.cpp:3486`、`3497`），`stageControls` 只在无候选时 `Prepare`（`Draw3.DrawingController.cpp:34239`）；`BeginBatch` 与该批光栅在同一次 `PrepareWorkUnit` 调用里同步完成（`3541–3597`）。主栏协调器另有 `externalPending_` 守卫（`Bar.RenderLoop.cpp:7308`）。[核实]
2. **光栅（DrawEnded）与层表受理（Accept）之间会不会开始下一批？** 正常路径不会：提交后立刻 `syncControlsCommit` → `Accept`（`36254`、`36598–36600`），之后才 `PrepareOverdueLayerWork`。但**会**发生在：环境事务进行中且控件未冻结时 `syncControlsCommit` 提前返回（`34033`），而 `stageControls` 仍会在无候选时 `Prepare`（`34208` 跳过同步，`34239` 照样准备）→ 下一批 `BeginBatch`、光栅、提交都可能先于上一批的 `Accept`；`controlsParked` 同理。[核实代码路径；实际触发频率推断为环境切换期间]
3. **Accept/Discard 会不会乱序、迟到、重复？** `Accept` 只在已提交修订变化时调用、每个修订最多一次（`34040`），但**多次提交可合并为一次 `Accept`**（只看最新修订，宿主 `s.frame`/`s.hits` 已被后来的 `BeginBatch` 覆盖）；冻结/解冻**跳过** `Accept`（`24079`）。`Discard` 来自取消候选（`34232–34238`）、层表拒收（`WorkSubmission` 析构 `2334`）、准备失败（`3603`）、冻结/失效（`Draw3.WhiteboardControlsHost.cpp:371`、`407`）；都发生在两次 `PrepareWorkUnit` 之间，不会与光栅交错。重复的主栏收尾被 `barCompleted`（宿主）与 `externalPending_`（协调器）挡住。[核实]
4. **设备丢失**：`DrawEnded(0, 设备丢失)` → `CompleteExternalFrame` 取消路由输入 → `CompleteExternal` `Retain` + 丢目标 + `DeviceLost`（`7738–7748`）；准备失败 → `controlsRejected` → `Discard(false)`（主栏已收尾，空操作）→ `MarkRuntimeFailure`；恢复后目标代次变化 → `invalidateControls` → `Invalidate` → `Discard` + `DiscardHostedDevice`（`externalRetry_ = true`）。[核实前半；恢复链路推断]

据此的写法比较（与 A 合同的兼容性）：

| 方案 | 主栏块确认点 | 对 A 合同 | 代价 |
| --- | --- | --- | --- |
| **甲：按光栅确认（推荐）** | `DrawEnded(0, hr)`：成功 → `Accept`；失败 → `Reject`；`S_FALSE` → 空计划 `Accept` | 不扩展：计划从 `RenderExternal` 开帧到 `DrawEnded` 收尾，同步单计划；层表拒收不碰管线 | 层表拒收后靠 Draw3 carry 补画（规范与测试已覆盖：`ui3-layers.md` §4.2、`whiteboard.md:541`、`--draw3-layers-test` “manual partial redraw survives a rejected commit” `6328–6357`） |
| 乙：按层表受理确认 + 在途禁开新计划 | `Accept` | 需新增“已光栅待受理”状态；在途时下一批不开计划 | 环境事务/停放期间主栏动画停滞；合并受理与跳过受理（`24079`）需要额外的修订映射与超时作废 |
| 丙：按层表受理确认 + 修订号队列 | `Accept(revision)` 逐个确认 | 需多份在途计划 | `DirtyRegionTracker` 只有一代待提交（`BeginFrame` 清观察、`CommitPresented` 以当前帧序号校准，`UI3.DirtyRegion.cppm:43–55`、`140–150`），`VisualDirtyRegistry` 也只按单序号 `Commit`；要做就得把跟踪器/登记表改成多代，属于 UI3 大改 |

- 甲与现状语义一致：现在 `CompleteExternalFrame` 就在 `DrawEnded` 里调用（`Draw3.WhiteboardControlsHost.cpp:646–656`），只是绕过了管线；规范早已把主栏定为“按光栅确认”。
- 甲需要的管线新增：**无**（不新增状态与 API）。只需把 §7.1 末句“由任务 12-06 C 扩展本合同”改写为“Draw3 图层块按光栅确认：光栅成功即受理，层表拒收由 Draw3 carry 补画；管线仍是同步单计划”。
- 甲对 D 的影响：白板翻页现在是“按受理确认损伤”（`whiteboard.md:538`、`TileRasterHistory` 注释 `1551–1552`）。D 若复用同一 `Draw3TilePresenter`，应同样按光栅确认（carry 已保证不漏画），D 设计里的变异“受理前确认损伤”届时不再是缺陷（需在 D0 改写）。
- 结论：推荐甲，但它改变了 C-R4 原文（“经层表受理回到管线 Accepted/Rejected”），列为 **D1** 请用户裁定。

### 3.4 呈现能力声明：宿主图沿用了 ULW 的保活能力

- 现象：`BarRenderLoopState::surface` 用成员默认初始化写死 `SurfacePresenterCaps{ true }`（ULW），宿主图（`BarRenderLoopCoordinator(std::unique_ptr<BarUISetClass>, …)`，`2482–2483`）用的是同一个结构。
- 证据：`Bar.RenderLoop.cpp:979–982`；构造入口 `2721–2727`。[核实]
- 影响：宿主帧一旦进入“推进但像素未变”，`ResolvePresent` 会给出 `keepAlivePixel=true`（`UI3.SurfaceFrame.cppm:556–557`），宿主若按它提交就会每帧 1 px 光栅。
- 确定写法：`BarRenderLoopState` 构造函数加参数 `Inkeys::UI::UI3::SurfacePresenterCaps caps`，`surface` 改在构造函数初始化列表里用它初始化（成员声明顺序不变，仍在跟踪器与需求决策之后）；桌面构造入口传 `{ .keepAlivePixel = true }`，外部图构造入口传 `{}`。桌面行为不变。

### 3.5 “推进但无光栅”的批次收尾（取代 `FinishSkippedBar`）

- 现状：`S_FALSE` 只记 `barSkipped`（`Draw3.WhiteboardControlsHost.cpp:649`），到受理（`692`）或下一批开始（`546`）才 `CompleteExternalFrame(S_OK,false,false)`；取消时 `Discard` 按 `E_FAIL` 收尾（`391`）。规范描述见 `whiteboard.md:539`。[核实]
- 确定写法（配合方案甲）：
  - `DrawEnded(0, S_FALSE)` 立即 `owner->CompleteExternalFrame(S_OK, false, /*rasterized*/false)`，置 `barCompleted = true`；删除 `barSkipped` 与 `FinishSkippedBar`（及 `546`、`692` 两处调用）。
  - 协调器侧：有计划且计划无像素 → `CompleteAttempt(成功)` + `Accept`（即管线“空批次收尾”，与最小示例 `Bar.Host.Test.cpp:4278–4298`（`CompleteAttempt` 4297、`Accept` 4298）相同）；没有计划（`ShouldPresent()` 为假）→ 只做休眠记账；有像素的计划却没光栅 → 防御性 `Reject`。
  - `Discard` 的 `E_FAIL` 收尾保留（取消发生在光栅前的情形；`S_FALSE` 只在整批成功时下发，`3594`）。
- 语义差异：现在被拒收的“无光栅批次”会让主栏 `Retain`（整块重画一次），改后不会——它没有光栅任何像素，不需要保留；命中仍只在层表受理时发布。这是去掉一次多余整块，不影响正确性。[推断，需 `--draw3-whiteboard-window-test` 的拒收重试用例（`retryOrder`）确认]

### 3.6 独立准入信号 `advanceRequested`

- 现状：`Prepare` 预标三块 `redraw = true`（`Draw3.WhiteboardControlsHost.cpp:486–491`），让 `LayerChanged`（`Draw3.PresentationLayers.h:186–195`，经 `TileChanged` 的 `redraw` 项 `138–140`）为真、`dirtyTiles` 非空，从而 `PrepareWorkUnit` 走到 `beginControlsBatch`（`3541`）；`BeginBatch` 再按真实损伤改写 `redraw`（`617`）。[核实]
- 确定写法：
  - `Draw3.PresentationLayers.h` `PresentationLayer` 加 `bool advanceRequested = false; // 宿主有推进需求：准入后先 BeginBatch 推进，再按块损伤决定光栅`。
  - `Prepare`：非冻结分支把 `tile.redraw = true` 循环改为 `layer.advanceRequested = true`（保留 `tiles.resize(3)` 与空 bounds 兜底）；冻结分支不设。
  - `LayerTable::LayerChanged`：`if (slot && slot->advanceRequested) return true;`（否则 `PrepareLayerWork` 3479 会取消并跳过，`HasChanges`/`SettleUnchanged` 也依赖它）。
  - `PrepareWorkUnit`：准入估算沿用“全部可见块”（`advanceRequested ? 全部块索引 : dirty`），保证 `AdmitLayerBatch`（3531）的预算判定与现在逐条等价——`dirty.empty()` 时 `AdmitLayerBatch` 直接放行（`Draw3.PresentationLayers.h:67`），不这样做会让推进批次绕过墨迹优先预算；`beginControlsBatch` 条件改为 `slot->advanceRequested || !dirty.empty()`。
  - `BeginBatch` 开头清 `layer.advanceRequested = false`。
  - `UpdateSleepFrames` 的 `active`（`266`）并入 `layer.advanceRequested`，保持与预标 `redraw` 时相同的末帧/调试框判定。
  - 目标重建（`334`）仍把 `redraw` 全置真，这条路径不受影响。
- 风险：选区 ULW 隐藏模式下（`hidden`）原来预标 `redraw` 会使层表提交一次隐藏态，改后要等 `BeginBatch`。[推断，需 `--draw3-layers-test` 与 `--draw3-whiteboard-window-test` 验证]
- 测试辅助：`Bar.Host.Test.cpp:3929–3935` 的 `admit` 按 `redraw` 收集脏块，必须同步改为与生产相同的估算，否则 `bar.hosted.deadline.*` 会误报。

### 3.7 尺寸档切换：共享入口与宿主副作用屏蔽

- 桌面现状（`RenderFrame` 10957–11057）：门禁（非拖动、直拖空闲，10961–10962）→ 档位/度量/主按钮边长/Logo 缩放/`mainBodyHeight.SetTar`（10964–10973）→ 收起附属面板（10975–10982）→ `ConsumeLayoutReload(next)`（10985）→ 清悬停提示源、`sizeScaleTransitionPending`、`RequireFull`、`RequireVisualRetry`（10986–10989）→ 发布显示快照、悬浮态夹回工作区（10991–11017）→ `PageControl::NotifyLayoutChanged`、`Request(PptPageMask)`（11018–11019）；`mainBodyHeight` 的推进只在桌面帧（11054–11056）。[核实]
- 宿主现状：每次 `updated` 都无条件执行档位/度量/Logo 缩放与 `mainBodyHeight.SetDirect`（7376–7383），不收面板；按钮布局来自 worker 的 `barButtonSet.Load()`（`Bar.Interaction.cpp:9434–9440`）经快照 `LoadLayoutLocked`（7384–7388）。[核实]
- 关键事实：
  1. 白板换档是**定格帧**：`styleChanged` 包含尺寸档（7327）→ `settleAnimations`（7328）→ 所有动画直接落定。[核实]
  2. 白板**没有主按钮**：`Whiteboard()` 策略 `showMainButton=false`，主按钮整段绘制被 `6661` 跳过；`mainBodyHeight` 只影响主按钮与桌面吸附几何。[核实]
  3. 宿主不推进 `mainBodyHeight`：若宿主改用 `SetTar` 而不推进，它会永远停在“未到终点”。[核实]
  4. `ConsumeLayoutReload` 在宿主图上调用是错误的：它从配置重载按钮并递增宿主图的布局代次（`Bar.Button.cpp:1402–1413`），与 worker 的布局来源打架。[核实]
  5. 收面板若在宿主图上做，下一份快照会把 worker 仍打开的面板状态抄回来（7366）。[核实]
- 确定写法：
  - 渲染图部分抽成协调器成员 `void ApplyBarSizeMode(BarRenderLoopState&, BarSizeMode next, bool animate)`，内容即 10963–10973（`previousSide` 到 `mainBodyHeight`）；桌面调用处 `animate = !frame.settleAnimations && UiAnimationEnabled`（桌面帧 `settleAnimations` 恒假，等价于现在的 `UiAnimationEnabled`），宿主在 `inputs->layout.sizeMode != state.sizeMode` 时调用同一函数、同一表达式（定格帧即直接落定）。桌面其余步骤原位不动、顺序不变。
  - 内容状态部分抽成 `void BarUISetClass::CollapseAuxiliaryPanelsForSizeSwitch()`（10975–10982 原样：五个面板标志、`ClosePenTypeMenu`、`SettleRecallChromeForWorkspace`）。桌面在原位置调用；白板由内容状态持有者 worker 调用：在 `Bar.Interaction.cpp:9436–9440` 的 `revision != sharedRevision_` 分支里，`SyncHostedStyle()` 前后比较 `barStyle.appliedSizeMode`，变化时调用它（同一 worker 线程，随后 `PublishExternalRenderSnapshot`）。
  - 桌面专属副作用（显示快照、悬浮夹回、`sizeScaleTransitionPending`、PPT 翻页布局通知、拖动门禁）留在桌面调用处，宿主天然不触发。宿主的 `RequireFull` 由结构事实给出（`hostedStructural` 含布局变化）。
- 结论：C-R2 的“动画”在白板不可见且与定格规则冲突；按上面写法，白板得到的是“同一入口 + 定格 + 收起面板”。是否接受“白板换档仍定格、不做尺寸动画”列为 **D2**。

### 3.8 宿主缺项改为管线输入

| 缺项 | 现状 | 改法 | 证据 |
| --- | --- | --- | --- |
| 字号（登记表覆盖/未覆盖） | 只看 `FontAnimationsActive()` 进 `active`（7485、7532） | `ObserveFont(FontAnimationsActive(), UncoveredFontAnimationsActive())`，位置与桌面相同（`BeginFontFrame` 前） | 桌面 11126–11134；管线 `UI3.SurfaceFrame.cppm:432–437` |
| `renderOnce` | 宿主不消费 | `Classify` 的 `renderOnce` 取 B 交付的快照出帧序号变化 | `Bar.Interaction.cpp:6641`；B-R4 |
| `sustain` | 无 | 恒假（白板不可拖动） | `Bar.MainLayoutPolicy.cppm:30` |
| 光照（宿主光标、白板域） | 光照阶段已是 UI3（`PrepareFrameLighting` → `AdvanceSurfaceLighting`）；光照键在分类之后才标 | `MarkLighting` 提前到 `Classify` 前；光标样本（`hosted->cursorLayout`）与白板域发布（Draw3 `PublishLighting`，受理后）属宿主允许提供的输入，不动 | `Bar.RenderLoop.cpp:7513–7531`、`7590–7593`；`Draw3.WhiteboardControlsHost.cpp:101–121`、`713` |
| 字号策略变化 | 进整块条件 | 结构事实 `RequireFull()` | 7487、7595 |
| 末帧/休眠 | 自更新锁存 | `Classify` 结果 + `Accept` 的 `finalCommitted` | 7533、7757 |

### 3.9 Q2 状态指示器：现状核实与写法

- 核实结果（与用户判断一致，已是现状）：
  - 指示器命令是进程级队列，`Queue` 只唤醒桌面实例（`Bar.StatusIndicator.cpp:55–64`）；白板期间桌面 `UpdateRendering` 改为通知白板 worker（`Bar.Main.cpp:456–462`），桌面 `RenderFrame` 直接 Idle（`Bar.RenderLoop.cpp:10571–10577`），命令一直留在队列里。[核实]
  - 回到桌面后第一次 `Advance` 才 `model_.Publish(spec, now)`（`Bar.StatusIndicator.cpp:136–143`），通知类条目的计时从显示时开始——即“出现了状态但主按钮不存在时保留，等主按钮出现再出现”。[核实]
  - 宿主图不推进（`Bar.RenderLoop.cpp:6159` `!externalGraph_`），也不绘制（主按钮整段被 `6661` 的 `showMainButton` 跳过，指示器绘制在其中 `6690–6707`）。[核实]
  - 桌面停放时主栏窗口是否可见：[推断] 停放即不再出帧，指示器不会在白板上方显示。
- 确定写法：`6159` 的 `!externalGraph_` 改为 `owner_.policy.showMainButton`，注释写明“状态指示器只附着主按钮（用户裁定 Q2）；没有主按钮的实例不消费共享命令队列，状态留给桌面主按钮出现时显示”。对三种既有实例逐一等价：桌面（真/真）、白板宿主图（假/假）、非宿主测试图（白板策略，假/假）。预览实例不走此函数（`Bar.ContentInstance.cpp` 自有推进），不受影响。[核实]
- 不需要用户再裁定。

### 3.10 非宿主外部帧分支：位置、依赖与迁移

- 位置：`RenderExternal` 的 7312–7323、7337–7338、7361–7362、7413–7415/7452/7478/7482 的三元分支、7534–7539、7695–7727；`CompleteExternal` 7755；成员 `externalTarget_`、`externalDebugBounds_`、`pendingDebugBounds_`（2598–2599）；快照字段 `anchor`、`residentBackgroundOpacity`、`residentContentOpacity`、`appliedTheme`、`debug`（`320` 起、填充于 365–375、416–418）与 `PublishExternalRenderSnapshot(POINT)` 的锚点参数。[核实]
- 依赖它的测试：**只有** `Bar.Host.Test.cpp` `CheckExternalFrames`（4311–4599，调用 4430、4438）。`Bar.MultiTarget.Test.cpp` 的 `PaintWhiteboardBenchmarkFrame` 传的是 `&hosted`（238），走宿主路径；`Bar.Interaction.cpp:2797` 只用 `CompleteExternalFrame(D2DERR_RECREATE_TARGET)` 取消路由输入（无协调器时早退）。父审计 §3-5 说 MultiTarget 依赖非宿主分支，与代码不符。[核实]
- `CheckExternalFrames` 依赖的特殊行为与迁移改法：

| 断言 | 依赖的非宿主行为 | 迁到宿主路径后的写法 |
| --- | --- | --- |
| `bar.external.idle-before-publication` | 无快照返回 Idle | 宿主同样 `!snapshot → Idle`（7189），不变 |
| `bar.external.continue-deadline`、`retry-keeps-deadline`、`device-lost` | `nextDue_` 与 `CompleteExternal` 失败分支 | 宿主共用同一段，不变（按宿主帧画进 `PlainBitmap`，照 `CheckHostedFrameHandoff` 4009–4055 的写法） |
| `bar.external.active-red-and-block-blue`、`final-green` | 非宿主自己画调试框（7701、7721） | 宿主不画调试框（Draw3 画）；改断言 `hosted.finalFrame` 在活动帧为假、静止末帧为真；红/绿框的像素断言由 Draw3 侧既有用例负责 |
| `bar.external.final-frame-and-sleep` | 静止后 `render()` 返回 Idle | 宿主每次调用都返回 `Continue`；改为“`ExternalNextDue()==UiNoDeadline` 且 `hosted.damage.Empty()`” |
| `bar.external.desktop-content-does-not-wake-whiteboard` | `render()==Idle` | 只断言 `ExternalNextDue()==UiNoDeadline`（Draw3 据此不排批），不再调用 `render()` |
| `bar.batch.*`、`bar.routed.queued-down-*` | 命中版本与受理 | 与路径无关，不变 |
| `bar.external.republished-state-and-recovery` | 读回整幅目标 | 宿主按 `hosted.bounds` 画进位图后读回，比较展开/收起不同 |

- 删分支后 `RenderExternalFrame` 的 `dc` 参数恒为空、`hosted` 恒非空。建议改签名为 `RenderExternalFrame(const FrameContext&, const RECT& client, duration, HostedBarFrame&)`，调用点：`Draw3.WhiteboardControlsHost.cpp:567`、`Bar.Host.Test.cpp:3844/4023/4104`（+ 迁移后的 `CheckExternalFrames`）、`Bar.MultiTarget.Test.cpp:238`。若坚持最小 diff，至少在 `hosted == nullptr` 时返回 `Retry` 并去掉非宿主代码。死快照字段与锚点参数一并删除（规范 §7“只给测试用的另一条帧路径”）。
- 风险：`bar.external.*` 的检查名是门禁日志里的稳定名，改断言不改名，避免误判“用例消失”。

### 3.11 线程与数据竞争

- `Prepare`/`BeginBatch`/`Paint`/`DrawEnded`/`Accept`/`Discard`/`UpdateMouseLighting` 全部在 Draw3 绘制主循环线程（`stageControls`、`PrepareLayerWork`、`SubmitLayers` 同线程，DComp 提交处有 `ownerThread` 断言 `Draw3.TransparentPresentation.cpp:3631`）。[核实]
- 交互 worker 线程只在 `externalSnapshotMutex` 内发布不可变快照（`Bar.RenderLoop.cpp:336` 起），渲染侧锁内取引用（7184–7188）。B 的状态与出帧序号随快照传递，同样不可变。[核实]
- 管线、跟踪器、登记表、需求决策都在宿主图的 `BarRenderLoopState` 里，只被 Draw3 线程访问；`ExternalNextDue`（读 `nextDue_`）也只在 Draw3 线程调用（`Changed`、`Accept`）。**不需要新增锁或原子量**。[核实]
- worker 侧新增的收面板调用发生在 worker 线程、作用于交互实例（`owner_` 即 `s.owner`），与渲染图无共享。`SettleRecallChromeForWorkspace` 内部 `UpdateRendering(false)` 在白板实例上走白板分支。[推断，需实测无重入]
- 预存问题（C 不改，但写法必须对它无副作用）：DComp 树重建时控件块可就地光栅而不回调 DrawEnded（3643–3651），手动合成可就地光栅并回调 DrawEnded（4342–4347），二者都可能在没有计划时调用 `Paint`/`DrawEnded`；`ResolveTileCapacities` 在 `BeginBatch` 之后失败（3543–3545）时既不 DrawEnded 也不拒收，计划悬挂到恢复 `Invalidate`。§3.2 的 `externalPending_` 守卫与“无修订不受理”保证这些路径不会误确认。[核实路径；悬挂时长推断]

### 3.12 R1 修复后可能暴露的缺登记变化（桌面等价之外的正确性风险）

- 现象：现在任何快照到达都整块，掩盖了“状态变了但没有视觉键/登记表/动画”的路径。修 R1 后这些路径会留旧像素。
- 证据：宿主状态应用（7364–7442）中直接写入的项：`externalPresentation_`、`recallChrome`、`committedPanelLayout`、按钮布局、常驻透明度/主题、`stateModeSnapshot`。桌面帧在推进前还调用 `AdvanceRecallChromeIdle`、`PrepareMainPanels`（11141–11142），宿主不调用。[核实差异；是否会留旧像素为推断]
- 已有兜底：布局/面板布局/代次/缩放/DPI（`hostedStructural`）、样式（`styleChanged`）、场景投影（`sceneChanged`）、字号策略都继续作为结构事实整块。
- 验证写法：离屏宿主矩阵用例按“每类快照字段变化 → 局部累积 = 整块逐像素”跑（§6.2），覆盖工具切换、笔色/粗细、撤回可用性、面板开关、主题/透明度、橡皮/形状/撤回面板；发现缺口时按规范补视觉键或作为结构事实上报，不在宿主写分类分支。
- 附带观察：每次重发快照仍会产生一次无光栅的层表提交，因为每批 `CaptureExternalHits(++externalFrameVersion_)`（7217）使 `mainBarHitVersion` 变化（`Draw3.PresentationLayers.h:138`）。验收“0 光栅”满足；“0 提交”不在 C 范围。[核实]

### 3.13 白板翻页块与主栏块互不牵连

- 现状：`BeginBatch` 三块各自判定（599–621）：主栏只看 `s.frame.damage`，翻页只看 `pages.PendingDamage(side)` 与自身动画/定格；`Paint`/`DrawEnded` 按块索引分流（630–672）；共享的只有调试框“末帧”合成标志（597–598）与定格标志。[核实]
- C 之后：主栏块只把 `s.frame.damage` 的来源换成管线计划，翻页分支一行不动；主栏的计划收尾只在 `index == 0` 的 `DrawEnded` 里发生，翻页的 `DrawEnded`/`Accept` 路径不变。规范 `whiteboard.md:538` 的“主栏动画不连带重画翻页，翻页加载转圈不连带重画主栏”继续成立。
- 测试：沿用 `--draw3-whiteboard-window-test` 中三块计数；新增离屏用例里断言“只改主栏状态时翻页块 `damage` 为空”。

### 3.14 桌面行为/像素等价（父 R5）

C 对桌面的改动及验证：

| 改动 | 等价论证 | 验证 |
| --- | --- | --- |
| 抽 `ApplyBarSizeMode`、`CollapseAuxiliaryPanelsForSizeSwitch`（原位调用、顺序不变） | 纯搬移 | `verify_move.py` 比对；`--ui3-geometry-attribute-test`（`Bar.GeometryAttribute.Test.cpp:1932–1945` 桌面换档）；`--ui3-golden-dump` 35 场景逐字节 |
| `BarRenderLoopState` 构造参数 caps（桌面 `{true}`） | 值相同 | 同上 + `--ui3-host-offscreen-test` 的 `RunScene`（每次 ULW 提交逐帧抓取并交给三个第二宿主比对） |
| 状态指示器门控改策略 | 三种实例逐一等价（§3.9） | 门禁 + `status_indicator_tests`（headless） |
| 管线若加 `ownsDebugOverlay`（§4 D3 备选） | 默认假，桌面路径不变 | headless `surface:` 新用例 + 桌面调试框自检 `--ui3-attribute-dirty-test` |

现有设施能做桌面逐帧读回比对：`RunScene`（`Bar.Host.Test.cpp:4601` 起）在每次 ULW 提交成功后把同一帧交给第二宿主逐字节比较；`--ui3-golden-dump` 比对基线。C 不改桌面帧时序，这两项足够。

## 4. 需要用户裁定的事项

### D1 主栏块的确认点（C-R4）

- 问题：C-R4 原文要求“`SurfaceDamage::revision` 经层表受理回到管线 `Accepted/Rejected`”。核实发现层表受理可以晚于下一批开帧、可以合并或被跳过（§3.3），而 A 的管线是同步单计划，跟踪器与登记表只有一代待提交。
- 选项：
  - 甲（推荐）：主栏块按光栅确认（光栅成功即 `Accept`，失败 `Reject`，无光栅空计划 `Accept`），层表拒收由 Draw3 carry 补画。不扩展 A 合同、不新增管线状态；与现状语义和规范 `ui3-layers.md` §4.2、`whiteboard.md:541` 一致。D 的白板翻页随后同样改为按光栅确认。
  - 乙：按层表受理确认 + 在途期间禁开新计划。环境事务/停放期间主栏动画会停住；合并受理与跳过受理需要额外的修订映射和超时作废。
  - 丙：按层表受理确认 + 修订号队列。需要把 `DirtyRegionTracker`、`VisualDirtyRegistry` 改成多代待提交，是 UI3 大改，桌面也要重新验证。
- 推荐甲。理由：唯一不改 A 合同的方案；正确性由已有、已测的 carry 机制保证；乙、丙都要新增复杂状态且收益只是“屏上确认更晚”，用户可见行为没有差别。

### D2 白板尺寸档切换是否需要“动画”（C-R2）

- 问题：C-R2 要求宿主尺寸档切换“与桌面同一路径（动画、收起附属面板、`ConsumeLayoutReload`）”。核实：白板换档是定格帧，白板没有主按钮，`mainBodyHeight` 只在桌面推进；`ConsumeLayoutReload` 在白板由 worker 的 `Load()` 承担（§3.7）。
- 选项：
  - 甲（推荐）：共用 `ApplyBarSizeMode`（宿主在定格帧上直接落定）与 `CollapseAuxiliaryPanelsForSizeSwitch`（白板由 worker 调用）；白板换档保持定格，不做尺寸动画；布局重载继续由 worker 负责。
  - 乙：白板也做尺寸动画：需要把桌面的显示过渡缩放混合（`sizeScaleBlend*`、`displayUiBaseScale`）搬成共享能力，并把尺寸档移出“样式变化即定格”，超出 C 范围，可另开任务。
- 推荐甲。理由：白板现状就是定格，用户没有提出换档动画需求；乙需要搬桌面显示过渡，改动面大且没有可见收益（白板无主按钮）。收起附属面板这一项无论选哪个都要做（修复旧尺寸几何锁存）。

## 5. 对子任务 prd/design/implement 的修订建议（只写建议，不改原文件）

### 5.1 `prd.md`

- C-R1：把“报告 `SurfaceAdvanceFacts` → 管线计划”改为“按 `ui3-layers.md` §7.1 调用 `RequireFull`/`ObserveFont`/`MarkLighting`/`Classify`/`BeginDamage`/`ResolveBusiness`/`ResolvePresent`/`ResolveDebugPresent`/`Accept`/`Reject`”；删除清单改用本文 §2.2/§2.3 的当前行号。
- C-R2：按 D2 结论改写尺寸档条款；明确“收起附属面板”在白板由 worker 执行；`ConsumeLayoutReload` 改为“布局重载由 worker `Load()` + 快照 `LoadLayoutLocked` 承担（已是同一来源）”。
- C-R3：删去“`Bar.MultiTarget.Test.cpp` 相关用例改走宿主路径”（它已是宿主路径），只迁 `CheckExternalFrames`。
- C-R4：按 D1 结论改写：甲方案下“`Draw3TilePresenter` 按光栅确认，`deferredAcceptance` 不需要”；保留独立准入信号与空批次收尾。
- 验收新增：“推进但像素未变”的宿主帧不光栅（宿主图声明无保活能力）。

### 5.2 `design.md`

- §0：行号改为当前 HEAD（`RenderExternal` 7300–7728、`CompleteExternal` 7730–7763、`RenderExternalFrame` 7176–7219、尺寸档 10957–11057、状态指示器 6159、Draw3 `PrepareWorkUnit` 3503–3612／`beginControlsBatch` 3541／`PlanTileRaster` 1583／`RasterCarryPending` 1575）。C0 以本文为交付。
- §1 第 1–5 步替换为 §3.2 的写法；新增 §1.6“呈现能力：宿主图 `SurfacePresenterCaps{}`（无保活像素），桌面 `{true}`，由 `BarRenderLoopState` 构造参数传入（§3.4）”；新增 §1.7“调试覆盖层归 Draw3：宿主向管线报 `debugEnabled=false`，或为管线加能力位 `ownsDebugOverlay`”（见下）。
- 调试覆盖层：Draw3 在纹理里自己画框（`PlanTileRaster` 1588–1594、1621–1631；`BeginBatch` 620），管线若按真实开关并入旧框/开关整块会与 Draw3 重复。建议在 `SurfacePresenterCaps` 加 `bool ownsDebugOverlay = false;`（呈现自绘调试框：管线不管理覆盖层范围、不做开关整窗刷新，仍给出末帧锁存），在 `Classify`/`ResolvePresent`/`ResolveDebugPresent` 内部屏蔽；headless 加 `surface:` 用例。备选是宿主直接传 `false` 并写注释——更小，但“差异只在能力声明里”（§7）更符合前者。这属于设计细化，不需要用户裁定。
- §2 准入与确认：按 D1 改写；写明 `advanceRequested` 的 4 个消费点与预算等价要求（§3.6）；空批次收尾写法（§3.5）。
- §3 测试：采用 §6 的清单；变异第 3 项换锚点（§6.4）。

### 5.3 `implement.md`

- C1（尺寸档）：拆成“渲染图入口 `ApplyBarSizeMode`” + “内容状态入口 `CollapseAuxiliaryPanelsForSizeSwitch`（桌面原位调用、白板 worker 调用）”；桌面门禁加 `--ui3-geometry-attribute-test`。
- C2 之前加一步“caps 每实例化”（§3.4）。
- C4：去掉“修订确认链经层表受理”（甲方案）；加“删 `barSkipped`/`FinishSkippedBar`、`S_FALSE` 即收尾”“`advanceRequested` 与 `Bar.Host.Test.cpp:3929–3935` 的 `admit` 助手同步”。
- C6 规范：`ui3-layers.md` §7.1 末句改写（Draw3 图层块按光栅确认）、§4.2 不变；`whiteboard.md` §3.1（538–541）改写准入信号与 `S_FALSE` 收尾；把“Q2：状态指示器只附着主按钮”写进 `whiteboard.md` 白板控件层一节。
- 门禁：变异工具改为构建 Inkeys（§6.4）；开窗自检（`--draw3-whiteboard-window-test`、`--draw3-hidden-test`）先问用户。

### 5.4 旧行号 → 当前行号

| 设计里的位置（`ff6bd0a4`） | 当前 HEAD |
| --- | --- |
| `RenderExternal` 约 7365–7832 | 7300–7728；`CompleteExternal` 7730–7763 |
| C-R1 7390–7401 | 7325–7336（`styleChanged`/`hostedStructural`） |
| C-R1 7597–7606 | 7532–7541（`active`/锁存/`hostedIdleFrame_`） |
| C-R1 7651–7675 | 7586–7606（观察段与自写解析） |
| C-R3 7764–7797 | 7695–7727 |
| 状态指示器 6172 | 6159 |
| `feedback` lambda 7454–7476 | 7389–7411 |
| 尺寸档 `RenderFrame` 约 11080–11112 | 10957–11057（核心 10961–10989） |
| 宿主 `SetDirect` 7440–7448 | 7376–7383 |
| 外框与包络测量 7609–7650 | 7542–7585 |
| `PrepareWorkUnit` 调 `beginControlsBatch` 约 3173、3234 | 3541–3546（`dirtyTiles` 3513） |
| `PlanTileRaster` 约 1583 | 1583（未变） |
| worker 重发快照 9429–9444 | 9424–9444 |

## 6. 测试与门禁清单

### 6.1 自检入口（`Inkeys/IdtMain.cpp` 实际名称）

`--ui3-host-offscreen-test`（2248，离屏不开窗）、`--draw3-layers-test`（1990）、`--draw3-whiteboard-window-test`（2099，开窗）、`--draw3-hidden-test`（2506，开窗）、`--draw3-environment-retarget-test`（2001）、`--page-control-hidden-test`（2497）、`--ui3-attribute-dirty-test`（2255）、`--ui3-geometry-attribute-test`（2227）、`--ui3-golden-dump <目录>`（2233）、`--ui3-input-worker-test`（2430）、`--ui3-multitarget-benchmark`（2421，基准，不进门禁）。

### 6.2 `--ui3-host-offscreen-test` 新增与改动（`Bar.Host.Test.cpp`）

- 位置：新函数放在 `CheckHostedPartialDamage`（4059–4171）之后，在 `RunUi3HostOffscreenTest` 的调用序列（5052–5056）里 `CheckHostedPartialDamage` 之后调用。驱动方式沿用 4059 的写法：白板策略交互实例 + `PublishExternalRenderSnapshot({})` + `RenderExternalFrame(..., &hosted)` + 两块 `PlainBitmap`（局部累积 / 每帧整块）。无光栅帧按 Draw3 的方式调用 `CompleteExternalFrame(S_OK, false, /*rasterized*/false)`。
- `bar.hosted.republish-no-raster`：静止落定后连续 6 次只重发相同快照，断言每帧 `hosted.damage.Empty()`、光栅帧计数 0、无 `full`。对应 U1 与变异 1。
- `bar.hosted.current-tool-cursor-partial`：当前工具按钮的点取命中点（`TestExternalButtonPoint` 或已呈现命中表，不用 `inhX`，见父 `exp-hosted-dirty.patch` 的说明），每帧在按钮内移动 `cursorLayout` 并重发快照；断言每帧 `!full`、局部面积小于块面积一半、局部累积 = 整块逐像素。
- `bar.hosted.panel-hover-partial`：打开绘制属性面板落定，经 B 交付的状态接口让色块/软笔/中粗细悬停；断言首帧不整块、像素确有变化（对比悬停前）、局部累积 = 整块。依赖 B。
- `bar.hosted.size-switch`：面板打开时切到小尺寸（交互实例改 `barStyle` 档位后走 worker 同款入口，再发布）；断言首帧整块、`ExternalPanelMask()` 不再含附属面板、`hosted.body` 高度 = 小尺寸度量 × 缩放、局部累积 = 整块。对应替换后的变异 3。
- `bar.hosted.raster-failure-retains`：点光扫过期间第 k 帧上报 `E_FAIL`（局部位图不画），后续帧局部累积仍须 = 整块。对应变异 2。
- `bar.hosted.partial-damage-matches-full` 扩展：在现有点光扫过 + 按压（4094–4098）之后追加面板打开、悬停、按压、尺寸档切换四段；统计门槛按段累加。
- `bar.hosted.pager-untouched`：只改主栏状态的批次，翻页块损伤为空（经 `WhiteboardControlsHost` + `LayerTable` 驱动，写法照 `CheckWhiteboardStateDeadlines` 3910–4007）。
- 改动：`CheckExternalFrames` 迁到宿主路径（§3.10 表）；`CheckWhiteboardStateDeadlines` 的 `admit`（3929–3935）改为与生产相同的准入估算。

### 6.3 `--draw3-layers-test`（`Draw3.TransparentPresentation.cpp` `RunPresentationLayersTest`，5558 起）

- 位置：在形状编辑器预绘批次检查块（约 6533–6600）之后新增一段控件层检查：用 `presenter.SetControlsPainter(painter, beginBatch, drawEnded, rejected)` 注册桩，`table.Ensure(LayerKind::Controls)` 建一块 `partial` 块。
- 断言：只设 `advanceRequested` 且块 `redraw=false` 时 `PrepareLayerWork` 会调用 `beginBatch`；桩在 `beginBatch` 里给出空损伤并递增 `mainBarHitVersion`、置 `debug.finalFrame`；之后 `paints` 不变、`drawEnded(0, S_FALSE)` 被调用一次、`submit()==Accepted`、已提交块的 `mainBarHitVersion` 更新、层 `sleep.sleeping` 为真、`advanceRequested` 已清；不设 `advanceRequested` 时 `beginBatch` 不被调用。
- headless（`whiteboard_ui_tests.cpp` 已包含 `Draw3.PresentationLayers.h`，101 行起有 `LayerTable` 用例）：加“`advanceRequested` 使 `LayerChanged` 为真、不改变 `TileChanged`、`UpdateSleepFrames` 视为活动”三条。

### 6.4 变异 3 项的锚点可行性

- 工具前提：A 的 `mutate_a.py` 只构建并运行 `InkeysHeadlessTests`（`research/tooling.md` §5），而 `InkeysHeadlessTests.vcxproj` 不包含 `Bar.RenderLoop.cpp`、`Draw3.WhiteboardControlsHost.cpp`、`Draw3.TransparentPresentation.cpp`（检索计数 0）。C 的变异脚本必须改为：写回变异源码 → 构建 `InkeysRepo.sln` Debug|ARM64（ARM64 原生 MSBuild，超时 ≥10 分钟）→ 运行 `Inkeys.exe --ui3-host-offscreen-test`（离屏，不开窗）→ `FAIL` 行含 `bar.hosted.` 即抓到 → `finally` 还原并重建。每项预计一次增量构建（`Bar.RenderLoop.cpp` 单文件 + 链接）。

| 变异 | 锚点 | 可行性 | 抓它的用例 |
| --- | --- | --- | --- |
| 1 快照到达算需求 | `Classify` 的 `advanced` 实参改为 `advanced \|\| updated` | 可行 | `bar.hosted.republish-no-raster` |
| 2 拒收时提交跟踪器 | `CompleteExternal` 失败分支 `Reject/Retain` 改为 `Accept` | 可行（甲方案下“拒收”= 光栅失败；层表拒收不触及管线，由 Draw3 既有 carry 用例覆盖） | `bar.hosted.raster-failure-retains` |
| 3 尺寸档 `SetDirect` | 宿主改回 `mainBodyHeight.SetDirect` | **等价变异，不可行**：白板换档是定格帧（7328）且白板无主按钮（6661），`SetTar`+定格与 `SetDirect` 像素相同 | 无 |

- 建议替换第 3 项为两项：3a“白板换档不收起附属面板”（删 worker 侧 `CollapseAuxiliaryPanelsForSizeSwitch` 调用）→ `bar.hosted.size-switch` 的面板掩码断言；3b“宿主换档不经共享入口（度量留旧档）”→ `bar.hosted.size-switch` 的本体高度断言。原第 3 项按 A 的惯例在实施记录里写明等价理由。

### 6.5 门禁组合

- A 门禁 11 项（`research/tooling.md` §4）+ `--draw3-environment-retarget-test`、`--ui3-geometry-attribute-test`、`--ui3-golden-dump`（与基线比对）+ headless `--no-window`。
- 开窗项（先问用户再跑）：`--draw3-whiteboard-window-test`、`--draw3-hidden-test`（含白板换档夹具 `Draw3.HiddenWindowTest.cpp:4870–4906`，验证收起面板不破坏撤回浮窗用例）。
- 外观抓图：白板主栏红/绿框、悬停、换档（自检通过不等于外观正确）。
- 合并实机（A+B+C）：U1/U2 复现步骤、红/绿框、悬停观感、尺寸档切换、三处光源。

## 复核更正（2026-12-07）

本文已经 Codex 与 Claude 对抗式两路复核。统一合同、更正与待裁定事项以父任务 `12-06-ui3-hosted-surface-parity/research/prestart-review.md` 为准（本文对应 §5 中“c0”一条）；与之冲突处以该文件为准。
