# D0 翻页迁入管线：映射表与开工前调查

日期：2026-12-07。基线 HEAD `8ac6bcd4`（分支 `refactoring/draw`）。只读调查，未改任何源码、工程或规范。
标注：**【核实】** = 读码确认；**【推断】** = 依据上下文推断、实现阶段须用用例确认。
行号均为当前 HEAD。A（`d4ac80fa`）只改了 `Bar.RenderLoop.cpp` 等桌面文件，**没有改** `PageControl.cpp`、`PageControl.cppm`、`Bar.Scene.cpp`、Draw3（`git show --stat d4ac80fa` 无这些文件）【核实】，所以这几个文件里 D 设计写的行号大体仍可用，只有个别写错（见 §2.1 末列）。

---

## 1 摘要

1. **D 不能直接按原设计落地，有 3 处前提不成立**：
   - 当前代码没有 `UlwPresenter`、`Draw3TilePresenter`、`PageSurfaceStages`、`SurfaceAdvanceFacts`、`SurfaceLighting` 这些类型。A 只交付了 `SurfacePresenterCaps{keepAlivePixel}`；桌面主栏的 ULW 提交仍写在 `Bar.RenderLoop.cpp` 里，没有抽成适配器类【核实】。
   - PPT 翻页窗口的像素受理现在发生在**窗口服务回执**时（`ConsumeNativeSurfaceReceipt`），晚于 ULW 一帧以上，不是 §7.1 的同步受理【核实】。父 design §4 已写“ULW 以事务成功为准”，但这会改掉 4 条现有断言和一条规范描述，需要用户裁定（Q-D1）。
   - 翻页光照是共享光照域的**订阅者**，A 的 `AdvanceSurfaceLighting` 推进的是**光源所有者**的状态机，两者语义不等价，不能直接替换（R-05）。
2. 翻页的“出帧需求分类 + 损伤解析 + 调试框 + 受理”目前是第二套完整实现，分散在 `PresentScene`、`RenderSurface`、`ConsumeNativeSurfaceReceipt`、场景自己的损伤账本、白板宿主的 index 分支、测试专用离屏回调，**共 6 处**（§3.0 映射表）。全部能映射到 A 的管线，不需要另外扩展分类规则；需要在 UI3 增加的只有“订阅者光照阶段”这一个函数。
3. 迁入后会出现 5 处可观察差异（像素不变）：推进但像素未变时，PPT 从整窗兜底改为 1 px 保活，白板翻页从整块改为不光栅；调试关闭时也会多一帧末帧；调试开关刷新帧的框标整窗；保活帧显示 8 px 红框；拒收后改为整块重试。这些都是父 R1 / 单一实现的直接结果，实机时要提醒用户（R-07）。
4. **门禁有遗漏**：“局部 = 整块”逐像素用例由 `--bar-eraser-offscreen-test` 运行，不在 `--page-control-hidden-test` 里，A 的门禁列表也没有它。PPT 像素基准是 `--ui3-golden-dump` 中的 5 个 page 场景。D 的变异点都不在 headless 工程里，A 的变异脚本（只构建 headless）抓不到，要换成整解决方案构建 + 产品自检（R-11、R-12）。
5. 需要用户裁定 3 项：
   - Q-D1 PPT 像素受理时机：推荐 ULW 成功即受理。
   - Q-D2 失败退避：推荐提交阶段的失败统一用 UI3 的退避，布局阶段的失败保留时间退避。
   - Q-D3 白板三块调试末帧：推荐每块独立锁存（需与 C 一致）。

---

## 2 现状清单

### 2.1 代码位置（当前 HEAD）

| 对象 | 位置 | 说明 | 与 D 设计行号对比 |
| --- | --- | --- | --- |
| `SurfaceState`（每窗状态，含 `scene`、`forceFullPresentation`、调试框 4 个字段、失败退避 6 个字段） | `PageControl.cpp:256-338` | `debugFrameSleepLatch` 在 324，`debugOverlayRefreshPending/Revision` 在 325-328，`retryAfter…repeatedFailureCount` 在 333-337 | — |
| `ConfigureSurface`（内容配置、闲置淡化、显隐透明度、中键吸附、边界动画、场景推进） | `PageControl.cpp:1341-1462` | 闲置淡化 1414-1436；中键吸附 1395-1406、1446-1447 | 设计写“约 1400–1760” |
| `PresentSceneResult` / `PresentScene` | `1478-1493` / `1496-1752` | 需求早退 1563-1572；锁存与活动 1573-1580；`ResolveFrameDamage` 1590-1591；调试框 1593-1607；事务、原生租约与 ULW 1615-1750 | prd 写“约 1560–1720”，对得上；设计 §0 写“PresentScene（约 4053）”是**错的**：4053 是离屏测试回调对它的调用 |
| `TraceSurfaceStage`（失败计数与时间退避） | `2200-2233` | 首两次立即重试，之后 100/200/400 ms，上限 500 ms | 设计未提 |
| `ReleaseHiddenSurfaceResources` | `2312-2326` | 置 `forceFullPresentation` | — |
| `NativeSurfaceFrame` / 在途候选 / 已确认候选 | `2328-2347` | 每窗只留最新候选 | “约 2300–2900”可用 |
| `ConsumeNativeSurfaceReceipt`（**目前在这里受理像素**） | `2367-2496` | 场景提交 `CommitPresentationCandidate` 在 2433；已提交尺寸/底图/设备与调试框记账、锁存在 2439-2453 | 同上 |
| `ConsumeNativePairMove`（中轴两窗直移确认快路） | `2499-2583` | 2576-2581 自己判断是否还要出帧（含调试锁存） | 同上 |
| `RenderSurface`（每窗帧，渲染线程） | `2585-2879` | 回执 2603；配置 2646；复用旧候选 2666-2671；`keepAnimating` 2730；`forceFullReplacement` 2766；`PresentScene` 2775；失败 2787-2817；捕获候选 2868；发布候选 2874 | 同上 |
| 注册到 RenderPipeline | `6725-6728` | 每窗一个 `Client`，共享渲染线程【核实】 | — |
| `SetDebugEnabled`（设置线程持渲染锁改调试字段） | `6968-6983` | — | — |
| 测试专用离屏回调 `CreatePageControlOffscreenRenderCallback` | `3986-4061` | **自带一套**整块判定、早退、`CommitPresented`/`ConsumeDamage` | 设计未提 |
| `WhiteboardPages::Impl` / `Prepare` / `Draw` / `DrawEnded` / `PendingDamage` / `Accept` / `Withdraw` / `Discard` / `NextDue` | `3716` / `3775` / `3815` / `3838` / `3843` / `3847` / `3858` / `3910` / `3924` | — | 设计写“约 3790–4060”，**实际是 3716–3950** |
| `WhiteboardPages` 声明 | `PageControl.cppm:1004-1043`（`Prepare` 1013、`DrawEnded` 1015、`Accept` 1017、`PendingDamage` 1033） | — | 与 prd 一致 |
| `BarPageSurface::Impl`（场景） | `Bar.Scene.cpp:107` | 损伤账本 `damage`、`invalidated`、`damageRevision` 在 167、197；登记表 205；`preparedVisualSerial/capturedVisualSerial` 208 | — |
| `RegisterVisuals` / `PrepareVisuals` / `FullDamage` / `Include` | `236` / `325-345` / `434-437` / `438-443` | `PrepareVisuals` 把登记表损伤并进自己的 `damage`（340） | — |
| `RefreshLighting` / `UpdateFeedback`（`appliedHover` 对账，B 处理） / `Advance` | `750-788` / `790-799` / `801-922` | `Advance` 中字号修正整块 810-813，常驻透明度整块 873-881 | — |
| 公共接口 `SetBounds`/`SetOpacity`/`SetIdleFade` | `1031-1059` | 都调用 `FullDamage()` | — |
| `PendingDamage` / `ConsumeDamage` | `1119` / `1120` | — | — |
| `AcceptHitLayout` / `CommitPresented` / `CapturePresentationCandidate` / `IsPresentationCandidateCurrent` / `CommitPresentationCandidate` | `1215-1228` / `1229-1238` / `1239-1247` / `1248-1252` / `1253-1270` | 三处都提交登记表并消费损伤 | — |
| 白板宿主 `Prepare` / `BeginBatch` / `Paint` / `DrawEnded` / `Accept` / `Discard` | `Draw3.WhiteboardControlsHost.cpp:436-492` / `536-628` / `630-636` / `638-672` / `674-738` / `387-402` | 翻页块（index 分支）判定在 605-620；三块联合末帧在 597-598 | — |
| Draw3 调用受理 | `Draw3.DrawingController.cpp:34042`（层表已提交修订变化时 `controlsHost->Accept`）；拒收回调在 34159-34170 → `Discard(false)` | — | — |

### 2.2 A 管线与桌面参照（`Bar.RenderLoop.cpp`，当前 HEAD）

| 步骤（§7.1） | 桌面位置 |
| --- | --- |
| 管线成员（跟踪器、决策之后声明，`SurfacePresenterCaps{true}`） | 979-982 |
| 登记表准备后 `ResetKeepAlive` | 2200 |
| 结构整块 `RequireFull`（16 处，例如） | 2939、3094、3223、10988、11051、11090 |
| 光照键 `MarkLighting` | 6371-6374 |
| `Classify` | 6376-6378 |
| `BeginDamage` | 9233-9234 |
| `ResolveBusiness` | 9802 |
| `ResolvePresent` → 1 px 保活像素 | 9884-9896 |
| `ResolveDebugPresent` | 9901-9902 |
| 延后或拒收 `Reject` + `RequireVisualRetry` | 10066-10069、10471 |
| 无计划失败 `Retain` | 9690、9756、9832、9843、11174 |
| `CompleteAttempt`（`BarPresentAttemptResult::Acquired` → 失败类别） | 10089-10099 |
| `Accept`（在 `CompleteAttempt` 成功之后） | 10173-10174 |
| `ObserveFont` | 11134 |
| 最小宿主示例 `CheckMinimalUi3Surface`（空范围不光栅，仍 `CompleteAttempt`+`Accept`） | `Bar.Host.Test.cpp` 中 `CheckMinimalUi3Surface` |

`UI3.SurfaceFrame.cppm` 的要点【核实】：
- `Classify` 总是以 `sleepLatch.Update(true, active)` 武装末帧锁存（473-474），与调试开关无关。
- `RequireFull` 在计划打开期间不改跟踪器（403）。
- `Accept` 会清空跟踪器的全部待定损伤（621）。
- `Reject` 只作废当前修订（634-637）。
- `Retain` 让跟踪器整块（642）。
- `SurfacePresenterCaps` 只有 `keepAlivePixel`（365-369）。
- 管线不可复制、不可移动（391-392）。

---

## 3 风险点逐条

### 3.0 逐条映射表（D0 交付主体）

记法：**删** = 与主栏同规则的重复实现，由管线替代；**事实** = 翻页特有事实，改为管线输入；**呈现** = ULW / Draw3 差异，进能力声明或提交实现；**宿主** = 窗口、业务或调度逻辑，与帧规则无关，保留。

#### A. `PresentScene`（PPT 每帧）

| # | 现有规则 | 位置 | 归类 | 迁入后写法 |
| --- | --- | --- | --- | --- |
| A1 | 业务损伤 = `scene.PendingDamage()` | 1563 | 删 | `BeginDamage` 并入登记表候选 → `ResolveBusiness()` |
| A2 | 早退：无损伤、无整块、无生命周期、无动画、无转圈、锁存不待定、无刷新、调试末帧已出 | 1566-1572 | 删 | `Classify(...)` 后判断 `!decision.ShouldPresent()`，走“无像素”路径（仍发布窗口候选，见 C5） |
| A3 | `ShouldTreatPageControlDamageAsActiveDebugFrame`（有损伤时按活动帧算） | 1573-1576；`PageControl.cppm:1148-1153` | 删 | 管线 `Classify` 的 `retryingNonSleepVisual`；连同 `.cppm` 辅助函数和 headless 断言一起删（见 §6） |
| A4 | `hasActiveRendering` 与 `debugFrameSleepLatch.Update(showDebugFrames, active)` | 1577-1580 | 删 | `Classify`。注意管线锁存**不看调试开关**（R-07 b） |
| A5 | `lifecycleRendering`（= `keepAnimating`）、`AnimationActive`、`LoadingIndicatorAnimationActive` | 参数，1567、1577 | 事实 | `SurfaceDemandInputs::advanced = keepAnimating \|\| scene.AnimationActive() \|\| scene.LoadingIndicatorAnimationActive()` |
| A6 | `debugRecolorOnly` | 1586-1588 | 删 | `ResolvePresent` |
| A7 | `ResolveFrameDamage(business, window, forceFullReplacement, false, false, recolor)` | 1590-1591 | 删 | `ResolvePresent({business, viewport, replace, false, false, attempt.HasDamage(), debug})`。差异：推进但像素未变时从整窗兜底改为 `keepAliveEligible` → 1 px（R-07 a） |
| A8 | `ResolveDebugDamage` + `ResolvePageControlDebugWindowDamagePolicy` + 并窗口 + 空则整窗 | 1593-1607；`.cppm:1133-1146` | 删 | `ResolveDebugPresent({present, business, viewport, {}, replace, false, debug, plan.debugFinalIdleFrame})`；删除 `.cppm` 策略函数 |
| A9 | 红/绿/蓝框描边 | 1623-1639 | 宿主 | 保留（§7.1：框由表面自己画），改用 `overlay.frame` 与 `ResolveDebugBoundaryRect(viewport)` |
| A10 | 本帧新启动的字号修正接回调度 | 1622 | 宿主 | 保留为续帧条件：`continueRendering = keepAnimating \|\| scene.FontAnimationsActive() \|\| decision.ShouldPresent()` |
| A11 | 原生呈现租约忙、直移或发布修订已变 → `EndWithoutPresent` | 1643-1656 | 呈现 | 保留；改为 `frame.Reject(plan.revision); decision.RequireVisualRetry();`（同桌面 10066-10069），不记失败 |
| A12 | ULW：`prcDirty = forceFullReplacement ? nullptr : &presentDirty` | 1676 | 呈现 | 保留：`replace ? nullptr : &overlay.present`；保活帧的 `overlay.present` 即 1×1 |
| A13 | `FrameTransaction.Commit`、四步结果、设备丢失、失败释放资源 | 1703-1745 | 呈现 | 结果换算为 `Bar::BarPresentAttemptResult::Acquired(getDc, presented, releaseDc, endDraw, presentation)` → `decision.CompleteAttempt(...)`。成功：`frame.Accept(...)`；设备丢失：`scene.ReleaseDeviceResources()` + `frame.Retain()`；其他失败：`frame.Reject(rev)` |
| A14 | 结果里带回调试框边界、窗口边界、覆盖层修订，等回执时再记账 | 1747-1749、`PresentSceneResult` 1481-1483 | 删 | 字段删除；受理时由 `Accept(rev, {debug, {}, overlay.frameBounds, debug ? viewport : RECT{}})` 记账 |

#### B. `RenderSurface` / 回执 / 直移 / 设置

| # | 现有规则 | 位置 | 归类 | 迁入后写法 |
| --- | --- | --- | --- | --- |
| B1 | `forceFullReplacement = forceFullPresentation \|\| 尺寸变 \|\| 底图变 \|\| 设备代次变` | 2753-2767 | 事实 + 呈现 | `replace` 同式计算。`replace` 为真时：`frame.RequireFull()`（结构事实，产生出帧需求），并作 `ResolvePresent/ResolveDebugPresent` 的整窗替换输入与 ULW `prcDirty=nullptr`。`forceFullPresentation` 仍是宿主的“下次 ULW 整窗替换”标志 |
| B2 | 复用在途候选：无新变化且候选仍当前时 Retry | 2666-2671 | 宿主 | 保留（窗口候选逻辑）。`IsPresentationCandidateCurrent` 仍以 `damageRevision` 判断 |
| B3 | 时间退避 `retryAfter` | 2638-2644、2200-2233 | 待裁 | 见 Q-D2 |
| B4 | 失败后 `forceFullPresentation = true`、底图归 1×1 | 2808-2811 | 呈现 | 保留标志；像素侧由 `Reject/Retain` 处理 |
| B5 | 无像素帧（隐藏、已确认隐藏、复用）仍发布窗口候选 | 2833-2878 | 宿主 | 保留；`!decision.ShouldPresent()` 时 `pixelsSubmitted=false` |
| B6 | 回执：校验 → `CommitPresentationCandidate`（**提交登记表、清损伤**）→ 记录已提交尺寸、底图、设备 → 调试框记账与锁存（按覆盖层修订） → 输入命中提交 → 页 ACK | 2367-2496 | 拆分 | Q-D1 选 A 时：像素部分（登记表、损伤、调试框、锁存、`forceFullPresentation=false`、已提交尺寸/底图/设备）移到 ULW 成功后的 `Accept`；回执只保留窗口与命中（命中、面板确认、窗口修订、句柄与代次、拖动、页 ACK、隐藏释放）。回执拒收或过期：`scene.Frame().RequireFull()` + `forceFullPresentation=true` |
| B7 | `debugOverlayRevision`（只让当前修订的回执消费刷新） | 328、2452、6977 | 删 | 同步受理后不再需要 |
| B8 | 直移快路判断是否还要出帧：`requiresFrame \|\| IsInvalidated \|\| 动画 \|\| 转圈 \|\| 刷新待定 \|\| (调试 && !锁存已出)` | 2576-2580 | 删（改读管线） | `requiresFrame \|\| scene.IsInvalidated() \|\| 动画 \|\| 转圈 \|\| frame.debug.refreshPending \|\| (debug && !frame.debug.sleepLatch.IsPresented()) \|\| decision.ShouldPresent()` |
| B9 | `SetDebugEnabled` 在设置线程持渲染锁写刷新标志、修订号，并重新武装锁存 | 6968-6983 | 删 | 只保留 `debugEnabled.exchange` + `RequestAll()`；开关边界由 `Classify` 比较 `observedEnabled` 处理（`UI3.SurfaceFrame.cppm:445-460`） |
| B10 | `ConfigureSurface`：新业务修订但场景没有失效时，置 `forceFullPresentation` | 1385 | 事实 | 保留（由 B1 统一转成 `RequireFull`） |
| B11 | `ReleaseHiddenSurfaceResources` 置 `forceFullPresentation` | 2325 | 事实 | 保留；同时会调用 `scene.ReleaseDeviceResources()`，内部 `RequireFull` |

#### C. 翻页特有推进（D-R4）

| 事实 | 位置 | 迁入后写法 |
| --- | --- | --- |
| 闲置淡化 | `ConfigureSurface` 1414-1436 → `SetIdleFade`（`Bar.Scene.cpp:1052-1058`，调用 `FullDamage`）；淡化值也登记在根组（`Bar.Scene.cpp:247`） | `SetIdleFade` 内 `FullDamage()` → `RequireFull()`；过渡帧由登记表比较；到期唤醒仍走 `idleDeadlines`（`UiDeadline`）。不写分类 |
| 显隐透明度 | 1432-1435 → `SetOpacity`（`FullDamage`） | 同上 |
| 加载转圈 | 环登记在 `page.ring`（`Bar.Scene.cpp:297-307`）；隐藏时 `Include(ringDamage)`（1330）；500 ms 门控用 `loadingDeadlines` | 计入 `advanced`；`Include` 改为 `tracker.IncludeDamage`；到期唤醒不变 |
| 中键吸附 | `UpdateMiddleSnap/ResolveMiddleSnapBounds` 1265-1339；`keepAnimating` 包含 `middleSnap.active`（2732） | 计入 `advanced`（经 `keepAnimating`）；每帧 `SetBounds` 改了逻辑位置 → `RequireFull`，与现状一样整窗（现状同样每帧整窗） |
| 边界动画（工作区过渡、入场） | `AdvanceBounds/RetargetBounds` 1203-1240 | 同上 |
| 窗口显示/隐藏 | `shouldShow`（2739）；隐藏时不调用 `PresentScene` | 只在 `shouldShow` 分支调用管线；隐藏期间累计的 `RequireFull` 需求留到显示后第一帧（不会空转：隐藏分支不调用 `Classify`） |
| 字号修正 | `Advance` 810-813（修正中整块，规范 `rendering-and-ui.md:916` 写明翻页仍整块） | 每帧在 `Classify` 前调用一次 `frame.ObserveFont(fontPending, fontPending)`（翻页的字号修正一律按“未登记”处理，与现状等价）；删除 `Advance` 里的 `FullDamage` |
| 字号策略、本地化排版、常驻透明度、几何映射、设备资源、`Invalidate` | 806、1015、873-881、748、1112-1117 | `FullDamage()` 的实现改为 `RequireFull()` |

#### D. 白板翻页（`WhiteboardPages` + 白板宿主 index 分支）

| # | 现有规则 | 位置 | 归类 | 迁入后写法 |
| --- | --- | --- | --- | --- |
| D1 | `damage = {PendingDamage(side), false}` | `Draw3.WhiteboardControlsHost.cpp:610` | 删 | `damage = s.pages.Plan(side, s.frame.settleAnimations, s.debug)`（新接口，取代 `PendingDamage`，见 R-08） |
| D2 | `full = settle \|\| (损伤空 && NextDue <= now)`：动画中无登记即整块 | 611-612 | 删 | `settle` → `RequireFull()`；“动画中无登记”由 `Classify` 判断：登记表确认像素未变 → 保活，Draw3 不声明保活能力，所以不光栅（R-07 a） |
| D3 | 三块联合末帧 `final` | 597-598 | 待裁 | 见 Q-D3 |
| D4 | `lastDamage[index]`（没有新损伤沿用上次的框） | 619-620 | 删 | 读管线 `debug.lastPresentedFrameBounds`；受理时 `Accept(rev, {debug, {}, tile.damage, {}})` |
| D5 | `Accept(side)` → `AcceptHitLayout(candidate, true)`：提交面板、提交**最近一次准备**的登记表序号、清全部损伤 | `PageControl.cpp:3847-3853`、`Bar.Scene.cpp:1215-1228` | 删（像素部分） | `Accept(side)`：命中与面板照旧；像素部分改为 `CompleteAttempt(成功)` + `frame.Accept(side.plannedRevision, …)` |
| D6 | `Discard(side)` 只丢命中候选 | 3910 | 补 | 再加 `frame.Reject(side.plannedRevision)` |
| D7 | `DrawEnded(side, hr)`：只通知外部目标 | 3838-3842 | 补 | 光栅失败时 `frame.Reject(rev)` |
| D8 | `NextDue` 只看动画、转圈、导航延迟 | 3924-3929 | 补 | `decision.ShouldPresent()` 时返回 `now`（整块重试、开帧后提出的 `RequireFull` 都会被调度） |
| D9 | `Withdraw(side)` 撤命中、退订光照 | 3858-3869 | 补 | 加 `frame.Retain()` + `frame.RequireFull()`：块被撤下后，再次出现的首帧必须整块【推断，需 R-12 用例确认右翻页重新显示的首帧】 |
| D10 | `ReleaseDeviceResources` | 3916-3923 | 补 | 场景内已 `RequireFull`；再加 `frame.Retain()` 作废在途计划 |

### R-01 设计行号与前提失准；A 没有迁 PageControl 的调试框状态

- 现象：handoff §5 写“D：PageControl 只迁了调试框状态，帧管线留给 D”。
- 证据：A `implement.md` 第 32 行写明“偏离：PageControl 的调试框状态不在 A 迁，D 把翻页整体接入管线时一并迁”；`git show --stat d4ac80fa` 中没有 `PageControl.cpp`；`SurfaceState` 仍有 `debugFrameSleepLatch` 等 4 个字段（`PageControl.cpp:322-328`）【核实】。
- 设计原写法：D-R1 只提“需求判定、`ResolveFrameDamage`、调试框状态改为管线”。
- 核实结论：调试框状态、锁存、覆盖层修订、`SetDebugEnabled` 的重新武装，都由 D 一并迁入（映射表 A4、A8、A14、B7、B9）。§2.1 列出了行号更正。
- 确定写法：按映射表执行。handoff §5 的那句应改为“PageControl 未迁（含调试框状态）”。

### R-02 `UlwPresenter` 不存在；PPT 窗口的呈现适配怎么写

- 现象：D-R1 要求“与桌面主栏同一个适配器类型”。
- 证据：全仓检索没有 `UlwPresenter`、`Draw3TilePresenter`、`SurfacePresenter` 类【核实】（`Draw3.TransparentPresentation.cpp:2776` 的 `UlwDirtyRectPresenter` 是画布 ULW，无关）。桌面只在构造管线时传 `SurfacePresenterCaps{true}`（`Bar.RenderLoop.cpp:979-980`），ULW 四步结果用 `Bar::BarPresentAttemptResult` 换算后交给 `BarPresentDecision::CompleteAttempt`（`Bar.PresentDecision.cppm:114-220`、`Bar.RenderLoop.cpp:10089-10099`）。
- 核实结论：现在“同一个 ULW 适配器类型”实际是 **`SurfacePresenterCaps{keepAlivePixel=true}` + `BarPresentAttemptResult`/`BarPresentDecision` 这一组失败换算**。如果另抽 `UlwPresenter` 类，就必须改桌面 `CalculateDirtyAndDrawPresent` 的提交段，碰到父 R5（桌面等价），超出 D 的范围。
- 确定写法：
  - 场景持有 `Bar::BarPresentDecision`（它是 `SurfacePresentDecision` 的子类，可以直接绑给管线）；PPT 构造场景时声明 `SurfacePresenterCaps{true}`。
  - ULW 提交（`FrameTransaction::Commit` + `UpdateLayeredWindowIndirect`，或测试 sink）保留在 `PresentScene`，作为“提交实现”。
  - 提交结果统一经 `BarPresentAttemptResult::Acquired(...)` 换算。
  - 不新增 `UlwPresenter` 类；规范里的“`UlwPresenter`”改称“ULW 呈现（能力声明 + `BarPresentAttemptResult` 换算）”。
  - 注意：`BarPresentDecision::CompleteAttempt(const BarPresentAttemptResult&)` 会**隐藏**基类同名重载。白板侧要用 `static_cast<SurfacePresentDecision&>(d).CompleteAttempt(outcome)`，或者构造 `Acquired(S_OK, TRUE, S_OK, S_OK, bounds)`。

### R-03 PPT 像素受理在窗口回执，而不是同步受理（→ Q-D1）

- 现象：§7.1 规定“同步、单计划、成功后先 `CompleteAttempt` 再 `Accept`”；PPT 现在是 ULW 成功后先发布窗口候选（2874），下一帧或更晚由 `ConsumeNativeSurfaceReceipt` 校验回执，再 `CommitPresentationCandidate`，这时才提交登记表、清损伤（`Bar.Scene.cpp:1253-1270`），并且只在“捕获后场景没有新变化”时才清损伤【核实】。
- 证据：`PageControl.cpp:2433`、`2441-2453`；回执之前还可能执行 `Advance`（复用检查 2665，直移快路 2523、2575）。
- 核实结论：
  1. 这就是 A 留给 C 的“光栅与受理分离”。如果保留现状，管线 `Accept` 会清掉“开帧之后才加进来”的损伤（`UI3.SurfaceFrame.cppm:621`）——直移快路里 `Advance` 加了损伤之后，同一帧随后的回执仍可能受理旧计划（2603 在下一次 `PresentScene` 之前），损伤会丢。
  2. 每窗同时最多一个在途候选：新帧绘制前先 `CancelNativeSurfaceFrame`（2758），所以“多份在途计划”在 PPT 不存在【核实】。
  3. ULW 成功时，分层窗口的位图已经是新像素；回执只确认窗口服务的显示、位置、代次。回执失败时现在本来就置 `forceFullPresentation`，下一帧整窗替换（2392、2399、2419、2437）。
- 设计原写法：父 design §4“ULW 以事务成功为准”，D 设计没有展开。
- 确定写法（推荐 Q-D1 选 A）：
  - 像素受理放在 `PresentScene` 内、ULW 四步全部成功之后（同桌面），不需要 C 的扩展。
  - 回执只确认命中、面板、窗口修订、拖动和页 ACK（映射表 B6）。
  - 回执拒收、过期、身份变化 → `scene.Frame().RequireFull()` + `forceFullPresentation = true`。
  - 已提交的尺寸、底图、设备代次随像素受理更新；窗口句柄、代次、窗口修订、`committedCompact*` 仍在回执时更新（拖动直移复用旧像素的判断依赖窗口确认）。
- 若选 B（保持回执受理）：C 的延迟受理扩展必须同时支持“像素已经上屏、受理推迟、受理时保留开帧之后才加的损伤”，并服务三种呈现（主栏块、翻页块、PPT 窗口）。D 要等 C 定稿才能开工。

### R-04 翻页的损伤账本迁入管线：场景内的结构与线程归属

- 现象：场景自己维护 `damage`/`invalidated`/`damageRevision`，`PrepareVisuals` 把登记表损伤并进来，三处提交函数各自提交登记表、清损伤，这是第二套受理与重试规则。
- 证据：`Bar.Scene.cpp:340-344`、`434-443`、`1119-1120`、`1215-1270`【核实】。
- 核实结论：
  - 管线要求表面持有 `DirtyRegionTracker&` 和 `SurfacePresentDecision&`，并且不能移动。`SurfaceState` 要能整体移动赋值（`PageControl.cpp:5346`、`5440`、`6708` 有 `surface=SurfaceState{}`），所以管线不能直接放进 `SurfaceState`。
  - 场景的 `Impl` 在堆上（`unique_ptr`），移动场景只移动指针，地址稳定【核实】；`Reset()` 会重建 `Impl`（1084-1098），宿主不能缓存管线引用。
- 确定写法：
  - `Bar.Scene.cppm`：
    - `explicit BarPageSurface(Inkeys::UI::UI3::SurfacePresenterCaps caps = {});`
    - 新增 `Frame() -> SurfaceFramePipeline&`、`PresentDecision() -> Bar::BarPresentDecision&`（每帧重新取，不缓存）。
    - 新增 `BarPageFrameFacts TakeFrameFacts(bool hostAdvanced)`：返回 `{advanced, progressOnly, lighting}`，内部每帧调用一次 `ObserveFont`。
    - 新增 `BeginFramePlan(bool rootReplaced)`：等于 `Frame().BeginDamage({0,0,w,h}, &visuals, &preparedAttempt, false, rootReplaced)`。
  - `Impl` 依次声明 `DirtyRegionTracker tracker; Bar::BarPresentDecision decision; SurfaceFramePipeline pipeline{tracker, decision, caps};`，`caps` 存在 `Impl` 里，`Reset()` 时带过去。
  - `FullDamage()` → `pipeline.RequireFull(); invalidated=true; ++damageRevision;`。
  - `Include(r)` → `tracker.IncludeDamage({}, r)`。`IncludeDamage` 按上一帧窗口裁剪；presentation 一变就整块，首帧也整块，所以等价【核实 `UI3.DirtyRegion.cppm:43-55、90-94`】。
  - `PrepareVisuals` 只保存 `preparedAttempt`（不再并入 `damage`），`revise` 时仍然 `++damageRevision`。
  - `progressOnly = visualsRegistered && !preparedAttempt.HasDamage() && !lightingThisFrame`；仅背景模式（未登记）为假。
  - `IsInvalidated()` = `tracker.HasPendingDamage() || pipeline.FullPending() || preparedAttempt.HasDamage()`。
  - `CommitPresented`、`AcceptHitLayout(…, true)`、`CommitPresentationCandidate` 去掉登记表提交与清损伤，只保留命中与面板。
  - 删除 `ConsumeDamage`、`PendingDamage`。
  - 线程：PPT 全部管线调用在 RenderPipeline 渲染线程、`renderTransactionMutex` 内（2606-2607、2385）；白板翻页全部在 Draw3 绘制线程（`PageControl.cppm:1003` 注释；`Accept` 与批次回调都由 `DrawingController` 驱动，同线程为【推断】）。输入线程只写悬停/按压（`inputMutex`，`Bar.Scene.cpp:923-931、1309-1320`），不碰管线。光照通知只增修订号并唤醒（`PageControl.cpp:3753-3755`）。

### R-05 `RefreshLighting` 不能改成 `AdvanceSurfaceLighting`

- 现象：D-R3 和本次任务要求把 `RefreshLighting` 改为 A 的 `AdvanceSurfaceLighting`。
- 证据：
  - `AdvanceSurfaceLighting(LightingStateMachine&, UIRendering&, dt, origin, UiFrameLightingInput)` 推进**光源所有者**的状态机（`UI3.Renderer.cpp:444-452`），调用方是桌面主栏、预览和最小示例。
  - 翻页是**订阅者**：读取 `ReadSharedLighting(domain)`（主栏或白板宿主发布，`Bar.RenderLoop.cpp:6351`、`Draw3.WhiteboardControlsHost.cpp:101-120`），用 `ResolveSurfaceFrameLightingSnapshot` 映射，再按可见面板计算边框带损伤（`Bar.Scene.cpp:750-788`）【核实】。
  - 形状编辑器另有一份订阅实现（`Bar.ShapeEditor.cpp:1815-1835`，算法不同：用 `ResolveSharedLightBorderDamage`）。
- 核实结论：如果改成 `AdvanceSurfaceLighting`，每个翻页都要自建一台状态机，自己算锚点、动画和接触门。光源会脱离主栏发布的那一份，语义不等价，违反“光照域由主栏或白板宿主发布”的合同（`ui3-layers.md` §7 表、`whiteboard.md:549`）。接触门（`PointLightContactGate`）属于发布方，订阅者不涉及；光照域不变。
- 确定写法：在 UI3 `:Renderer` 新增唯一的订阅者光照阶段（`UI3.Renderer.cppm` 483 行之后），算法与现有 `RefreshLighting` 逐条一致：

```cpp
export struct SubscribedSurfaceLighting
{
	std::uint64_t appliedRevision = 0;
	RECT appliedPresentation{};
	SurfaceSharedLighting applied;
	RECT previousCursorDamage{}, previousPrimaryDamage{};
	void Invalidate() noexcept { appliedRevision = 0; appliedPresentation = {}; }
};
export struct SubscribedLightingChange
{
	bool refreshed = false;  // 读到新光照并已写入绘制器
	bool full = false;       // 映射或总开关变化：表面 RequireFull
	RECT damage{};           // 表面局部像素：受影响边框带（旧 ∪ 新），已裁剪
};
// 订阅者光照阶段（唯一实现）：读共享光照域，按表面映射写入绘制器快照，给出边框带损伤。
export SubscribedLightingChange AdvanceSubscribedSurfaceLighting(SubscribedSurfaceLighting& state,
	UIRendering& renderer, LightingDomain domain, const RECT& presentation,
	const std::vector<LightingBorderBounds>& borders, bool edgeLightingEnabled);
```

  场景里：`borders` 由可见面板的交互边界、`Outset()` 外扩和 presentation 平移构成（即 761-771 现有公式）；`full` 时 `FullDamage()`；否则 `damage` 非空时 `tracker.IncludeDamage({}, damage)`，本帧光照事实为真，`++damageRevision`。`SetSharedLightingDomain` 换域时调用 `state.Invalidate()`。形状编辑器在 E 改用同一函数（E 自己判断损伤范围变大是否可以接受）。
- 不能在 headless 测：`:Lighting`、`:Renderer` 分区不在 `InkeysHeadlessTests.vcxproj` 里【核实】。用例放在 `RunOffscreenTests`（见 §6）。

### R-06 失败退避有两套（→ Q-D2）

- 证据：
  - PPT 用时间退避：按“阶段 + HRESULT + 错误码 + 发布修订 + 设备代次 + 位图上限”判断是否同一失败，前两次立即重试，之后 100/200/400 ms，上限 500 ms（`PageControl.cpp:2200-2233`、2638-2644）。它也覆盖提交以外的阶段（配置、底图上限、场景边界）。
  - 主栏用帧计数退避：1、2、4…帧，上限 60 帧，按失败类别 + 设备代次 + 需求代次分组（`UI3.SurfaceFrame.cppm:161-197、245-253`）【核实】。
- 核实结论：提交阶段的退避属于 §7 表里“受理/重试”，应只有 UI3 一份；配置、底图上限、场景边界失败发生在开帧之前，是窗口布局失败，不是帧规则。
- 推荐写法（Q-D2 选 A）：
  - 资源、GetDC、ULW、ReleaseDC、EndDraw 失败走 `decision.CompleteAttempt(BarPresentAttemptResult…, epoch.generation, renderSnapshot.revision, ++state.presentAttemptSerial)`。
  - 帧开始时先 `ObserveDeviceGeneration/ObserveDemandGeneration`，再用 `CanAttemptPresent(serial)` 拦截。
  - `TraceSurfaceStage` 只保留日志，以及配置、底图上限、场景边界这三类布局阶段的时间退避。
  - `Fatal::RecordSuccess/RecordFailure`（2794-2801）不变。

### R-07 统一后必然出现的可观察差异（像素不变）

1. 推进但像素未变（例如 dt=0 首帧的 `UiHoldOnZeroDt`，`Bar.Scene.cpp:883`）：PPT 从整窗兜底（1590 行 `ResolveFrameDamage` 的 fallback）改为 1 px 保活 ULW；白板翻页从整块（611-612）改为不光栅。父 R1 已裁定。
2. 管线末帧锁存不看调试开关（`UI3.SurfaceFrame.cppm:473`）：调试关闭时，每段活动结束后 PPT 多一次 1 px ULW；白板翻页没有保活能力，计划为空、不光栅。headless 断言“business damage schedules a final debug frame only while debug is enabled”（`page_control_tests.cpp:1905-1912`）的语义与此冲突，须删除。
3. 调试开关刷新帧的框标整窗（`UI3.SurfaceFrame.cppm:568-569`）。现状标的是业务损伤（1593）；规范 `rendering-and-ui.md:753` 本来就要求“刷新帧的框标记整窗”，迁入后与规范一致。
4. 保活帧显示 8 px 最小红框（与桌面相同）。
5. 拒收、取消、失败后的重试改为整块（`Retain` → 整块，`UI3.SurfaceFrame.cppm:640-646`）。现状 PPT 的取消也是整块（`forceFullPresentation`，2808），所以 PPT 不变；白板翻页现状是局部重试（`Discard` 保留局部损伤）。

- 确定写法：不另写规则；在 D 的 `implement.md` 记为预期差异，实机时请用户核对红/绿框。

### R-08 白板翻页与 C 的接口约束；`PendingDamage` 改为返回 `SurfaceDamage` 的影响面

- 影响面【核实】：`WhiteboardPages::PendingDamage` 只有 `Draw3.WhiteboardControlsHost.cpp:610` 一个调用方；场景的 `PendingDamage/ConsumeDamage` 被 `PageControl.cpp` 中 43 行测试或生产代码使用（`PresentScene` 1563、离屏回调 4056，其余都是 `RunOffscreenTests`），另有 `Bar.EraserAttribute.Test.cpp:3618、3624`。
- 确定写法：
  - `WhiteboardPages` 新增 `[[nodiscard]] Inkeys::UI::UI3::SurfaceDamage Plan(unsigned side, bool settle, bool debug);`，删除 `PendingDamage`。`Plan` 内部依次执行 `settle ? RequireFull : 无` → `TakeFrameFacts` → `Classify` → `!ShouldPresent` 时返回 `{{}, false, 0}` → `BeginFramePlan(false)` → `ResolveBusiness` → `ResolvePresent({business, extent, false, false, false, attempt.HasDamage(), debug})`。返回 `{plan.present, tracker.ResolvedFullDamage() || plan.fallback, plan.revision}`，并把修订号存到 `Side::plannedRevision`。
  - `Accept(side)`、`Discard(side)`、`DrawEnded` 见映射表 D5-D7。签名不变，修订号由 `Side` 保存，减少测试改动。
- 给 C 的约束（C 设计延迟受理扩展时必须同时满足主栏块与翻页块）：
  1. 每块一个管线、一份计划；层表整批提交 → 每块 `Accept(该块修订)`；整批拒收（`controlsRejected` → `Discard(false)`）→ 每块 `Reject(该块修订)`。
  2. 有计划但不光栅的块（计划为空、`redraw=false`）也要在整批受理时 `Accept`（与最小示例一致）。
  3. 在途批次未受理之前，同一块不得开新计划；如果确实开了，迟到的受理按 A 的合同整块重画，不能再推进快照。
  4. 准入信号：翻页块的 `decision.ShouldPresent()` 或 `NextDue` 到期都要能申请批次（目前靠 `Revision()` 与层时钟，见 `Draw3.WhiteboardControlsHost.cpp:433`、`724-737`）。
  5. 调试末帧按块还是按批，必须与 Q-D3 一致。
  6. `SurfaceDamage::revision` 要能从块传回宿主的 `Accept`。
- 现状下翻页块是单份在途（准备好的批次在被消费或取消前不会再准备，`Draw3.DrawingController.cpp:34231-34243`），所以即使 C 的扩展还没落地，翻页块也能先按同步合同接入【推断，需 R-12 的拒收重试用例确认】。

### R-09 测试专用帧路径：离屏回调另有一套规则

- 证据：`CreatePageControlOffscreenRenderCallback`（3986-4061）有自己的 `full` 判定、早退、`CommitPresented`+`ConsumeDamage`。像素基准 `Bar.Golden.Test.cpp:544` 和多目标基准 `Bar.MultiTarget.Test.cpp:480、879` 都走它【核实】。
- 核实结论：它命中 §7 判定条款“只给测试用的另一条帧路径”。D 迁完生产路径后，如果像素基准仍走这里，就验证不到新管线。
- 确定写法：从 `RenderSurface` 的 `shouldShow` 分支抽出 `PresentPageFrame(index, state, hwnd|sink, frameContext, presentation, backing, replace, debug, advanced)`：
  - 在 `PresentScene` 里按映射表 A 重写；
  - 生产代码和离屏回调都调用它，回调只替换最终提交端（sink），去掉自写判定与提交；
  - 回执只在生产路径存在。

### R-10 场景级旧断言编码了“回执受理”语义（Q-D1 附带）

- 证据：
  - `PageControl.cpp:4344-4369` 断言“ACK never consumes damage created after the captured frame”“latest matching ACK consumes only its own dirty work”“same-layout invalidation after capture survives a matching ACK”。
  - 4661-4662 断言“the stale candidate receipt keeps the repaint range”。
  - 大量测试用 `CommitPresented()+ConsumeDamage()` 绕过帧路径（4616、4620、4635、4679、4693 等）。
- 核实结论：损伤账本统一进管线后，回执不再清损伤；这些断言的意图（开帧或捕获之后的新变化不会被旧受理吞掉）由 A 合同保证：开帧后的 `RequireFull` 留到下一帧，迟到受理按失败保留。断言需要改写成管线等价形式，与 prd 的“既有用例不改断言”冲突。
- 确定写法：
  - `drawScene`（4533-4556）改为走管线：`TakeFrameFacts` → `Classify` → `BeginFramePlan` → `ResolveBusiness` → `ResolvePresent`；裁剪区取 `full ? 整块 : plan.present`；结束时 `CompleteAttempt`+`Accept`。
  - `CommitPresented()` 只保留命中提交；删除 `ConsumeDamage` 调用。
  - 上面 4 条断言改为用管线表达同样的意图（需用户同意，归入 Q-D1）。

### R-11 门禁与像素基准位置

- “局部 = 整块”逐像素用例在 `RunOffscreenTests`（`PageControl.cpp:4608-4665` 悬停/按压/取消/离开；4667-4700 转圈；`TestHostedPagePixels` 4064-4176 白板翻页对独立参考），由 `--bar-eraser-offscreen-test` 运行（`Bar.EraserAttribute.Test.cpp:3795` → `IdtMain.cpp:2417`）【核实】。
- `--page-control-hidden-test`（`IdtMain.cpp:2497` → `RunHiddenWindowTests` 6324）只覆盖隐藏真窗口的候选、工作区、性能与直移契约（`RunHiddenWindowCandidateContracts` 5949、`RunHiddenWorkspaceWindowContracts` 6164、`RunHiddenWindowTransitionPerformance` 5829、`RunHiddenPageDirectMoveTests` 6056），它们走生产 `RenderSurface`。
- PPT 像素基准：`--ui3-golden-dump <目录>` 的 5 个场景 `page-ppt-compact-light/dark`、`page-whiteboard-expanded-light`、`page-more-light`、`page-theme-light`（`Bar.Golden.Test.cpp:126-130`），产出 `.bgra` 与 `manifest.txt`。门禁标准是 35 个场景与基线逐字节一致（`ui3-layers.md:182`）。注意：场景没有静止时记为 **SKIP 而不是 FAIL**（`Bar.Golden.Test.cpp:551、897`）。如果迁入后管线一直不休眠，基准会悄悄跳过，比较时必须确认 5 个 page 场景都是 OK。
- A 门禁列表里没有 `--bar-eraser-offscreen-test`，D 必须加上。

### R-12 计数用例与变异工具

- prd 说“转圈期间不连带重画主栏、主栏动画不连带重画翻页（B 已有计数用例保持）”。检索 `Bar.Host.Test.cpp`、Draw3 测试、`PageControl.cpp`，没有这类计数用例；纹理任务 B5 只实现了行为，没加计数断言（`12-04-texture-b-partial-redraw/implement.md:31`）【核实】。D 需要**新增**。
- A 的变异脚本只构建 `InkeysHeadlessTests` 并运行 `--no-window`（`research/tooling.md` §5）。D 的变异点在 `Bar.Scene.cpp`、`PageControl.cpp`、`Draw3.WhiteboardControlsHost.cpp`，都不在 headless 工程里，必须改成“变异 → 整解决方案构建 → 跑对应产品自检”，每项约 10-15 分钟（构建 5-10 分钟）。

### R-13 多窗口：没有共享场景

- 证据：每个 `SurfaceState` 有自己的场景（256-260）、自己的 `Client` 注册（6725）；跨窗共享的只有直移对（`nativePairMoves` 452-461）、`groupLayoutBudget`、`middleSnap`、`pageCommit`（页 ACK 掩码），都是窗口或业务事实【核实】。
- 确定写法：每窗一份管线（在场景里），跨窗逻辑留在宿主，不进管线。直移快路只读管线的调试状态（映射表 B8）。

### R-14 桌面等价（R5）的影响面

- D 按推荐方案不动桌面帧代码：
  - 只新增 UI3 订阅者光照函数（桌面不调用）；
  - 复用 `BarPresentDecision`，不改它；
  - Q-D1 选 A 时不改 `UI3.SurfaceFrame.cppm`。
- 桌面风险来自共享模块的编译变化和 `Bar.Scene` 的公共接口变化（`Bar.Host.Test.cpp:142-180、3852-3871` 用到场景和翻页）。验证：`--ui3-golden-dump` 35 场景逐字节一致、`--ui3-attribute-dirty-test`、`--ui3-host-offscreen-test`。

---

## 4 需要用户裁定的事项

### Q-D1 PPT 翻页窗口的像素受理时机

- 选项 A（推荐）：ULW 四步成功即受理（同桌面，符合父 design §4“ULW 以事务成功为准”与 §7.1 同步合同）；窗口回执只确认命中、窗口、拖动和页 ACK；回执失败时整窗重画。代价：改写 4 条场景级旧断言（R-10）和规范 `rendering-and-ui.md:753` 中“翻页回执按覆盖层修订号消费刷新标记与锁存”的描述；删除 `debugOverlayRevision`。
- 选项 B：保持回执受理。需要 C 的延迟受理扩展同时覆盖“像素已上屏、受理推迟、保留开帧后损伤”；D 等 C 定稿；旧断言意图不变，但因为损伤账本进管线，写法仍要改。
- 推荐 A：像素正确性不依赖回执（ULW 成功时分层窗口位图已更新）；回执失败本来就整窗重画；不增加 C 的范围；去掉一套跨线程的覆盖层修订机制。

### Q-D2 失败退避

- 选项 A（推荐）：提交阶段（资源、GetDC、ULW、ReleaseDC、EndDraw）用 UI3 `SurfacePresentDecision` 的帧计数退避（1…60 帧）；配置、底图上限、场景边界这类布局阶段失败保留现有时间退避（0、0、100、200、400、500 ms）作为宿主布局策略。
- 选项 B：整体保留 PageControl 的时间退避（与桌面不同，违反单一实现）。
- 选项 C：全部改用帧计数退避（布局失败没有提交结果，强行套用会混淆失败类别）。
- 推荐 A。只影响故障场景的重试节奏，正常绘制不受影响。

### Q-D3 白板三块的调试末帧（绿框）

- 现状：三块联合判定 `final`（`Draw3.WhiteboardControlsHost.cpp:597-598`），只有主栏和两侧翻页都静止，才一起重涂为绿框；宿主自己记 `lastDamage`（619-620）。
- 选项 A（推荐）：每块用自己管线的末帧锁存，各自变绿。符合规范 `whiteboard.md:540`“与桌面主栏、PPT 翻页各为独立窗口时一样”，宿主不再记框。需要 C 对主栏块同样处理。
- 选项 B：保留联合判定（宿主继续写一条覆盖层规则，与“规则只在管线”冲突）。
- 推荐 A；可见差异只在调试模式下绿框出现的时机。

---

## 5 对子任务文档的修订建议（只写建议，未改原文件）

- **prd.md**
  - D-R1：改为“PPT 窗口改走管线；ULW 呈现 = `SurfacePresenterCaps{keepAlivePixel=true}` + `BarPresentAttemptResult` 换算（不新建 `UlwPresenter` 类）；像素受理按 Q-D1”。
  - D-R2：`PendingDamage` 改为 `Plan(side, settle, debug) -> SurfaceDamage`；“受理确认按修订号”写清修订号存在 `Side` 中，并引用 R-08 给 C 的约束。
  - D-R3：改为“`RefreshLighting` 改用 UI3 新增的订阅者光照阶段 `AdvanceSubscribedSurfaceLighting`（不是 `AdvanceSurfaceLighting`）”。
  - 验收第 1 条：加上 `--bar-eraser-offscreen-test`；“PPT 翻页像素基准不变”写明是 `--ui3-golden-dump` 的 5 个 page 场景必须 OK 且逐字节一致。
  - 验收第 2 条：改为“新增计数用例”（原文“B 已有”不成立）。
  - “既有用例不改断言”按 Q-D1 的结果放宽为“意图不变”。
  - 新增一条：删除测试专用离屏回调里的自写规则（R-09）。
- **design.md**
  - §0：按 §2.1 更正行号（`WhiteboardPages` 3716-3950；`PresentScene` 定义在 1496，4053 是测试调用）；补充回执、直移快路、`SetDebugEnabled`、离屏回调、`TraceSurfaceStage`。
  - §1：“`PageSurfaceStages`”改为“`BarPageSurface` 内置跟踪器、决策与管线，并提供 `TakeFrameFacts/BeginFramePlan/Frame/PresentDecision`”。
  - §1：写明线程归属（R-04）与 `SurfaceState` 不可移动问题的解法。
  - §2：变异改为整解决方案构建 + 产品自检（R-12），锚点见 §6。
  - 新增 §3：预期可观察差异（R-07）。
- **implement.md**
  - D1 前插入：“D1a UI3 订阅者光照阶段 + 场景账本迁入管线（PPT 与白板暂时保持旧调用，各自门禁全绿）”，两段式搬移。
  - D2 的前置写明：需要 C 的层表修订号回传，或按 R-08 的同步写法先接入。
  - 门禁行追加 `--bar-eraser-offscreen-test`、`--ui3-golden-dump`（基线对比）、`--ui3-attribute-dirty-test`。
- **handoff.md §5**：“D：PageControl 只迁了调试框状态”改为“PageControl 未迁（含调试框状态）”。

---

## 6 测试与门禁清单

### 6.1 自检参数（`Inkeys/IdtMain.cpp` 中逐字存在）

| 参数 | 位置 | 覆盖 |
| --- | --- | --- |
| `--page-control-hidden-test` | 2497 | 生产 `RenderSurface`、回执、直移、工作区；Q-D1 拆分后的回执路径 |
| `--bar-eraser-offscreen-test` | 2417 | `RunOffscreenTests`：局部 = 整块、转圈、闲置淡化、光照、白板翻页对独立参考、离屏回调故障注入 |
| `--ui3-golden-dump <目录>` | 2233 | 35 个场景（含 5 个 page）逐字节对比基线 manifest；page 场景必须是 OK |
| `--ui3-host-offscreen-test` | 2248 | 白板宿主三块、翻页块；新增计数与拒收用例；最小宿主示例 |
| `--draw3-layers-test` | 1990 | 层表、块准入 |
| `--draw3-environment-retarget-test` | 2001 | 白板环境切换 |
| `--ui3-attribute-dirty-test` | 2255 | 桌面不回退 |
| headless `--no-window` | — | 删除 `page_control_tests.cpp:1891-1912` 两组断言后全绿；`surface:` 用例不变 |

`--draw3-whiteboard-window-test`（2099）会开窗，跑之前要先问用户。

### 6.2 新增用例与落点

1. **PPT 生产帧：ULW 局部累计 = 整块**（`RunOffscreenTests`，`--bar-eraser-offscreen-test`）：经 `PresentPageFrame` 与离屏 sink，sink 按 `prcDirty`（空表示整窗）把 `hdcSrc` 合成到 CPU 画布，模拟分层窗口保留像素；逐帧与“新建场景整块渲染”比较。覆盖悬停、按压、取消、离开、转圈 500 ms 门控、闲置淡化进出、菜单开合、调试开关。
2. **PPT 推进但像素未变只保活**：空闲后恢复的 dt=0 首帧，sink 收到 `prcDirty` 为 1×1，不是整窗。对应变异 M-D1。
3. **白板翻页拒收后重试**（`RunOffscreenTests` 中 `TestHostedPagePixels` 旁新增）：`pages.PointerMove` 悬停 → `Prepare`+`Plan`（非空）→ `Draw`/`DrawEnded` → `Discard`（拒收）→ 下一轮 `Plan` 必须非空，且覆盖悬停变化（预期整块）→ `Draw`+`Accept` 后像素与独立参考一致；再下一轮 `Plan` 为空。对应变异 M-D2。
4. **白板三块互不牵连计数**（`Bar.Host.Test.cpp` 新增 `CheckWhiteboardPagerIndependence`，复用 `CheckWhiteboardStateDeadlines`（3910-4004）的 `stage/present` 写法）：
   - (a) `Prepare(..., switching=true, ...)` 进入加载，等过 500 ms 门控（宿主用真实时钟）后连续 N 批：块 1 的 `redraw` 次数大于 0，块 0 等于 0；
   - (b) `RequestDrawPanel(true)` 期间：块 1、块 2 的 `redraw` 等于 0；
   - (c) `InvokePage(0, More)` 菜单动画期间：块 0 等于 0。
5. **订阅者光照**（`RunOffscreenTests` 光照段 5250-5320 附近）：主光平移只产生边框带局部损伤（计划非整块）；开关切换整块；点光远离不唤醒（现有断言保留）。
6. **右翻页撤下后重新显示的首帧整块**（R-08 D9 的推断）：用 4 号用例的写法，从窄到宽切换，块 2 首批 `partial=false`。

### 6.3 删除或改写的断言（需随 Q-D1 一并获准）

- `PageControl.cpp:4344-4369` 的 4 条 ACK 损伤语义、4661-4662 的 1 条：改为管线等价断言。
- `page_control_tests.cpp:1891-1912`：`ResolvePageControlDebugWindowDamagePolicy` 与 `ShouldTreatPageControlDamageAsActiveDebugFrame` 随函数一起删除（语义由 `present_decision_tests.cpp` 的 `surface:` 覆盖），其中“只在调试开启时排末帧”与管线行为相反。
- `Bar.EraserAttribute.Test.cpp:3618、3624` 的 `ConsumeDamage`：改为走一次管线计划并受理。

### 6.4 变异 2 项（整解决方案构建 + 产品自检）

| 名称 | 目标位置（D 实现后的代码，以下片段由 D 按此写出并保证唯一） | 变异 | 应抓到的用例 |
| --- | --- | --- | --- |
| M-D1 `d-self-full-empty`（翻页恢复自写空损伤整块） | `Draw3.WhiteboardControlsHost.cpp` 的 `BeginBatch` 翻页分支 `damage = s.pages.Plan(...)` 之后 | 插入旧规则 `damage.full = damage.full \|\| (IsRectEmpty(&damage.local) && s.pages.NextDue(side, s.time, s.frame.settleAnimations) <= s.time);` | 6.2-4（悬停首帧或转圈等待段块 1 不重画）。补充变体：`Bar.Scene.cpp` 的 `TakeFrameFacts` 中 `progressOnly = false` → 6.2-2 |
| M-D2 `d-accept-before-commit`（受理前确认损伤） | `WhiteboardPages::DrawEnded` 成功分支 | 插入 `item.scene.Frame().Accept(item.plannedRevision, {});`（光栅结束就受理） | 6.2-3（拒收后重试必须非空）。PPT 对应变体：在 ULW 之前调用 `Accept` → 现有“failed final sink keeps a pending transaction”“successful retry uses production transaction”（4980-4986）与 6.2-1 |

### 6.5 门禁组合（D 追加到 A 门禁之后）

`--page-control-hidden-test,--bar-eraser-offscreen-test,--ui3-host-offscreen-test,--ui3-attribute-dirty-test,--draw3-layers-test,--draw3-environment-retarget-test` + `--ui3-golden-dump <dir>`（与开工基线 manifest 逐字节一致，5 个 page 场景为 OK）+ headless `--no-window`。用户实机：PPT 放映翻页（红/绿框、悬停、加载转圈、闲置淡化、中键吸附、拖动直移）与白板翻页（红/绿框、拒收恢复、光照）；同时提醒 R-07 列出的预期差异。

## 复核更正（2026-12-07）

本文已经 Codex 与 Claude 对抗式两路复核。统一合同、更正与待裁定事项以父任务 `12-06-ui3-hosted-surface-parity/research/prestart-review.md` 为准（本文对应 §5 中“d0”一条）；与之冲突处以该文件为准。
