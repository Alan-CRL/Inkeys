# D 实施记录

## D-a 场景内置管线 + UI3 订阅者光照（2026-12-08，快照 `surface-d-a` = `eb305de4`）

PPT 窗口（`PageControl.cpp` 的 `PresentScene`/回执）与白板宿主（`WhiteboardPages`）本步**未改调用**，仍走旧账本；像素与行为不变（只有光照损伤范围按 §2.3 变大，见下）。

### 改了什么

1. **UI3 `:Renderer` 订阅者光照阶段（唯一实现）**：`UI3.Renderer.cppm/.cpp` 新增
   - `SubscribedSurfaceLighting`（已应用修订号、映射、光照、上次主光/点光影响圆，`Invalidate()`）；
   - `SubscribedLightingChange{refreshed, full, damage}`；
   - `AdvanceSubscribedSurfaceLighting(state, renderer, domain, mapping, std::span<const RECT> litBounds, edgeLightingAllowed)`：读域 → 修订号与映射都未变即返回 → 写绘制器快照 → 影响圆取绘制器同一份换算（`GetFrame*LightDamageBounds`，与绘制同精度同外扩）→ 映射或总开关（`edgeLightingEnabled`）变化 `full` → 否则主光、点光**各自变化时**把“旧圆 ∪ 新圆”与每个受光范围相交并入损伤，裁到表面。E 可直接复用（传自己的面板/图元外框与 `bounds`）。
   - 状态存**影响圆**而不是旧的“圆 ∩ 面板”：面板移动后光源再变时，旧光在新位置上的像素也能被擦掉（旧实现存交集，面板移动后旧光残留不在损伤里）。
2. **共享光照唤醒同口径**：`UI3.Lighting.cppm` 的 `LightingBorderBounds` 加 `bool whole=false`；`ResolveSharedLightBorderDamage` 对 `whole` 的范围按 `outer ∩ 影响圆` 计入。翻页 `SnapshotLightingTarget` 声明 `whole=true`（形状编辑器仍按边框带，E 再改）。
3. **`BarPageSurface` 内置管线**（`Bar.Scene.cppm/.cpp`）：
   - `Impl` 依次持有 `caps`、`DirtyRegionTracker tracker`、`BarPresentDecision decision`、`SurfaceFramePipeline pipeline{tracker,decision,caps}`；新增构造 `explicit BarPageSurface(SurfacePresenterCaps)`（保留无参构造，`SurfaceState{}` 聚合初始化需要非 explicit 默认构造）；`Reset()` 带 `caps` 重建。
   - `FullDamage()` 先 `pipeline.RequireFull()`；`Include()` 加 `tracker.IncludeDamage({}, r)`；`PrepareVisuals()` 保存 `preparedAttempt`、`ResetKeepAlive()`，**有成员损伤时先 `tracker.MarkChanged(PageMembersDirtyKey)`**。
   - 新公共接口：`Frame()`、`PresentDecision()`、`TakeFrameFacts(hostAdvanced, settle)`（每帧一次：`ObserveFont(fontPending, fontPending)`——翻页字号修正一律按未登记；`advanced = 宿主推进 || 场景动画 || 加载环 || 登记表损伤 || tracker.HasPendingDamage()`；`progressOnly = 已登记 && 非背景模式 && 无登记表损伤 && 无光照`；`lighting` 取走本帧标志）、`BeginFramePlan(rootReplaced)`（表面 = presentation 客户区，并入本帧候选）。
   - `RefreshLighting()` 改为调用订阅者阶段：受光范围 = 各面板**候选与已呈现**中可见者的交互范围（像素、平移到 presentation、外扩 `Outset()`）；`full` → `FullDamage()`；局部 → `tracker.IncludeDamage` + 本帧光照事实。
4. **用例**（`PageControl.cpp` `RunOffscreenTests`，`--bar-eraser-offscreen-test` 运行）：V7 局部=整块段内新增“点光横扫翻页按钮，局部累积等于整幅重画”（§2.3 要求的确认用例），并检查扫描确实改变像素（边缘光开启时）。

### 偏离及理由

- **旧账本并行保留（过渡）**：`damage/invalidated/damageRevision` 及 `PendingDamage/ConsumeDamage/IsInvalidated/CommitPresentationCandidate/AcceptHitLayout(…,true)` 原样保留，`FullDamage/Include/RefreshLighting/PrepareVisuals` 同时写两份账本。理由：PPT 回执受理期间登记表快照只在回执推进，旧账本靠“每次准备都并入”覆盖“已确认 A、B 待回执又回到 A”；若此时 `PendingDamage` 改由 tracker + 最近候选推导会漏刷，无法满足本步“调用方行为不变”。D-b/D-c 调用点迁入管线后删除旧账本（代码里标了“过渡”注释）。新管线账本本步在生产中只积累不消费（无调用方），无副作用。
- **受光范围取候选 ∪ 已呈现面板**（任务写“已提交面板的范围”）：两者取并更稳——光源变化时新旧两帧面板上的光都要重画；面板自身移动/开合由登记表补画。
- `IsInvalidated()` 本步仍是旧账本语义（d0 R-04 的新定义留给 D-b，调用方 `ConfigureSurface`/直移快路仍依赖旧语义）。

### 等价性要点

- 旧调用路径：旧账本写入点与内容除光照外逐条不变；光照损伤从“面板边框带”变为“面板 ∩ 影响圆”（超集），只扩大局部重画范围，不改像素。
- 光照刷新条件（修订号或映射变化）、首次/换域整块、`SetSharedLightingSubscribed(true)` 只清修订号（映射不清，不强制整块）与旧实现一致。
- 点光只在 `SharedCursorLightChanged` 时计入（旧实现每次刷新都并入点光旧∪新）；未变化的点光不需要重画，面板移动由登记表覆盖。
- 管线侧：`MarkChanged` 的键从不被观察，`ResolveDamage` 不因它产生范围，仅让 `Classify` 看到“有登记的变化”而不误判整块；范围由 `BeginDamage` 并入的候选给出（与桌面 `PanelMembers` 键同一写法）。

### 测试

- 构建：`build-d-a.log` `EXIT=0`。
- 自检（`selftest-d-a`）：`--bar-eraser-offscreen-test` exit 0（`[PageControlUI3] failures=0`，含新增光照横扫用例）；`--page-control-hidden-test` exit 0（`[BarNativeMove] failures=0`、`[PageControlHidden] failures=0`）；`--ui3-host-offscreen-test` exit 0（`checks=1116 failures=0`）。
- golden（`d-a-golden`）：`scenes=37 ok=35 skipped=2 failed=0`，与基线相同（基线同样 skipped=2，非 page 场景）；`manifest.txt` 与 `base-golden` 逐行一致，全部 `.bgra` 逐字节一致；5 个 page 场景均为 OK。
- 未跑 headless（本步未改 headless 工程内的文件）。未验证旧边框带算法是否会让新增光照用例失败（按测试原则不做变异）。

### 遗留问题

- D-b/D-c：PPT 与白板调用点切到 `TakeFrameFacts → Classify → BeginFramePlan → ResolveBusiness/ResolvePresent → CompleteAttempt/Accept` 后，删除旧账本、`PendingDamage/ConsumeDamage`，`IsInvalidated()` 改为管线定义，`Advance` 中字号修正的 `FullDamage()` 改由 `ObserveFont` 单独负责。
- 不变量“开帧期间只允许 `RequireFull`”：`Render()` 内的 `Advance(now,false)` 在 frameTime 与开帧前推进相同时早退，不会 `RefreshLighting`；宿主须保证同一 frameTime（§2.5 D 条），D-b 接入时核对。
- 形状编辑器（E）改用 `AdvanceSubscribedSurfaceLighting` 与 `whole=true` 唤醒。

## D-b PPT 翻页窗口走管线（2026-12-08，快照 `surface-d-b` = `ab9a865d`）

白板翻页（`WhiteboardPages`）本步未改，仍走旧账本（`PendingDamage`/`AcceptHitLayout(…,true)`），留给 D-c。

### 改了什么

1. **`PresentScene` → `PresentPageFrame`**（`PageControl.cpp`，生产 `RenderSurface` 与离屏回调共用，回调只替换提交端 sink）。顺序：
   - 整窗替换 `replace` 在函数内统一判定（`forceFullPresentation`、未就绪、尺寸、底图、设备代次；参数 `forceFullReplacement` 只给测试强制整窗）→ 入口 `scene.Advance(frameTime)`（见不变量）→ `replace` 时 `Frame().RequireFull()`；
   - 退避序号 `++presentAttemptFrameSerial`、`ObserveDemandGeneration(发布修订)`、`ObserveDeviceGeneration`；
   - `TakeFrameFacts(hostAdvanced)` → `Classify`；`!ShouldPresent()` 直接返回成功无像素（原自写早退删除）；
   - `HasFailureBackoff && !CanAttemptPresent(序号)` → 返回 `deferred` 的 Retry（不记失败、不叠时间退避）；
   - Ensure 资源（失败：`Retain` + `RequireFullDirtyRetry` + `RecordFailure(DeviceResources)`，`context` 缺失同）；
   - `BeginFramePlan(false)`（改为返回登记表候选是否有损伤）→ `ResolveBusiness` → `ResolvePresent({business, 窗口, replace, …, registryHasDamage, debug})` → `keepAlivePixel` 时 1×1 → `ResolveDebugPresent(...)`；
   - 帧事务按最终范围裁剪绘制，调试开启时用 `overlay.frame`、`plan.debugFinalIdleFrame` 选色，`StrokeDebugFrames` 描边；
   - 原生租约忙/直移/发布修订变化：`EndWithoutPresent` + `Reject(rev)` + `RequireVisualRetry()`（EndDraw 失败另记 EndDraw 类别）；
   - ULW：`prcDirty = replace ? nullptr : &overlay.present`；四步结果经 `BarPresentAttemptResult::Acquired` 交 `decision.CompleteAttempt(…, 设备代次, 发布修订, 序号)`；设备丢失 `ReleaseDeviceResources` + `Retain`；其他失败保留原有 `ReleaseDeviceResources` + `Reject(rev)`；成功 `Accept(rev, {debug, {}, overlay.frameBounds, debug?窗口:{}})`，同时记 `committedPresentationSize/BackingCapacity/DeviceGeneration/PresentationReady`、清 `forceFullPresentation`（原来在回执里）。
   - 续帧 `continueRendering = hostAdvanced || 场景动画 || 加载环 || 字号修正 || decision.ShouldPresent()`。
2. **删除**：`SurfaceState` 的 `debugFrameSleepLatch/debugOverlayRefreshPending/debugOverlayRevision/lastPresentedDebugFrameBounds/lastPresentedDebugWindowBounds`；`PresentSceneResult` 的调试框字段；`PageControl.cppm` 的 `ResolvePageControlDebugWindowDamagePolicy`、`ShouldTreatPageControlDamageAsActiveDebugFrame` 及 headless `page_control_tests.cpp` 中对应两组断言；`RenderSurface` 自算 `forceFullReplacement`；离屏回调自写的整块判定、早退与 `ConsumeDamage`/提交记账。检索：`PageControl.cpp` 已无 `ResolveFrameDamage`、`ForceFullDamage`、`PendingDamage()`（白板 `WhiteboardPages::PendingDamage` 一处除外，D-c）、`debugFrameSleepLatch`。
3. **回执（Q-D1 A）**：`ConsumeNativeSurfaceReceipt` 只确认命中、面板、窗口修订/句柄/代次、`committedCompact*`、拖动、页 ACK；身份失效、候选不再当前、回执拒收、`CommitPresentationCandidate` 失败四处改为 `forceFullPresentation=true` + `scene.Frame().RequireFull()`；修订变化未消费（`publishedRevision/directMoveRevision` 不符的早退）与新帧前 `CancelNativeSurfaceFrame` 不动。`BarPageSurface::CommitPresentationCandidate` 删除 `pixelsSubmitted` 参数，不再提交登记表、不再清旧账本；`CommitPresented` 不再提交登记表（只命中与面板）；`capturedVisualSerial` 删除。
4. **Q-D2 A**：`TraceSurfaceStage` 增加 `timeBackoff`（默认真）；`PresentSceneResult::commitStage` 标记资源/上下文/GetDC/ULW/ReleaseDC/EndDraw 失败，`RenderSurface` 对它们传 `timeBackoff=false`（只记日志）；配置、`backing-limit`、`scene-bounds`、`target-backing-limit`、`window-receipt`、`invalid-presentation` 仍时间退避（0、0、100、200、400 ms）。
5. **`SetDebugEnabled`** 只剩 `exchange` + `RequestAll()`。**直移快路**（`ConsumeNativePairMove`）改读管线：`IsInvalidated() || 动画 || 加载环 || frame.debug.refreshPending || debug != frame.debug.observedEnabled || (debug && !sleepLatch.IsPresented()) || decision.ShouldPresent()`。
6. **`IsInvalidated()` 改为管线定义**：`tracker.HasPendingDamage() || pipeline.FullPending() ||（登记表候选有损伤且序号 > 已确认序号）`。`SurfaceState::scene` 以 `SurfacePresenterCaps{true}`（保活像素）构造；5 处 `surface=SurfaceState{}` 自动带能力。
7. **测试改写（按意图，不删光）**：`RunOffscreenTests` 顶部加 `openPagePlan/acceptPagePlan`（与生产同序：`TakeFrameFacts→Classify→BeginFramePlan→ResolveBusiness→ResolvePresent`，提交成功后 `CompleteAttempt`+`Accept`）；`drawScene` 局部时裁剪取 `plan.present`，绘制成功后受理；原 4344–4369 的回执受理损伤断言改为“提交受理先消费损伤；最新回执只提交自己的命中；开帧后同布局失效在受理与匹配回执后都保留”；原 4661–4662 改为“B 已上屏并受理后回到 A，旧回执后仍 `IsInvalidated()`”；离屏故障用例的 `PendingDamage` 读数改为 `IsInvalidated()`、实际 `prcDirty`（页码局部范围）与 `!FullPending()`；`Bar.EraserAttribute.Test.cpp` 字号策略用例的 `ConsumeDamage` 改为一次计划受理；场景用例中多余的 `ConsumeDamage()` 调用删除。

### 偏离及理由

- `PresentPageFrame` 入口再调用一次 `scene.Advance(frameTime)`：生产路径此前已用同一 frameTime 推进（同帧早退，只重做一次去重的登记表准备）；测试调用方（工作区交接、字号等）有的最后一次推进时间与 `frameContext.frameTime` 不同，入口推进把“开帧前推进与 Render 同一 frameTime”从约定变为保证。原先 Render 内部 `Advance(now,false)` 同样会推进到该时间，像素等价。
- 离屏回调只在 `pixelsSubmitted` 时 `CommitPresented`：原回调的自写早退不提交命中，无像素帧现在走管线“不出帧”路径，同样不提交，避免空帧推进命中代次。
- 退避被拦截的帧报 `deferred`（不进 `Fatal::RecordFailure`、不写时间退避日志），与桌面“backoffSkipped 返回 Retry”一致。
- `NativeSurfaceFrame::presentationSize/backing/deviceGeneration` 仍赋值但回执不再使用（保持最小改动，D 收尾时可一并清理）。
- `Advance` 中字号修正的 `FullDamage()` 仍保留（白板仍依赖旧账本；与 `ObserveFont` 重复只多一次整块标记，无像素差异），D-c 后交 `ObserveFont` 单独负责。

### 等价性要点

- 管线 `Classify`、末帧锁存、调试开关刷新、整窗兜底、保活与原 PageControl 自写规则的差异即 d0 R-07 的预期差异（Q-D4 已接受）：推进但像素未变从整窗兜底改为 1 px 保活；调试关闭时活动结束后多一次 1 px ULW；开关刷新帧框标整窗；保活帧 8 px 最小红框；拒收/失败后整块重试（PPT 原本也是整窗）。
- 像素受理从回执提前到 ULW 成功：ULW 成功时分层窗口位图已是新像素；回执失败一律整窗重画，因此不会漏刷。开帧后提出的整块（含 `ReleaseDeviceResources`、Render 内字号策略）按 A 合同留到下一帧。
- 每窗同时只有一份计划：`PresentPageFrame` 内所有返回路径都关闭了计划（Accept/Reject/Retain 或不开帧）。

### 测试

- 构建 `build-d-b.log`：`EXIT=0`。
- 自检（`selftest-d-b`）：`--page-control-hidden-test` exit 0（`[WindowCandidateNative]`、`[WorkspaceWindowNative]`、`[PageDirectNative]`、`[BarNativeMove]`、`[PageControlHidden]` 均 failures=0）；`--bar-eraser-offscreen-test` exit 0（`[PageControlUI3] failures=0`）；`--ui3-host-offscreen-test` exit 0（`checks=1116 failures=0`，Bar.Scene 接口变化的回归确认）。
- golden（`d-b-golden`）：`scenes=37 ok=35 skipped=2 failed=0`；`manifest.txt` 与 `base-golden` 逐行一致；35 个 `.bgra` 逐字节一致；5 个 page 场景均为 OK（跳过的 2 个为非 page 场景，与基线相同）。
- headless `--no-window`（`no-window-d-b.log`）：exit 0，`FAIL` 计数 0（467 s）。
- 未跑：`--ui3-multi-target` 基准（离屏回调的另一使用者，非门禁）；开窗自检。

### 遗留问题

- D-c：白板翻页改走管线后删除旧账本（`damage/invalidated/damageRevision` 的像素部分、`PendingDamage/ConsumeDamage`、`AcceptHitLayout(…,true)`、`preparedVisualSerial`）与 `Advance` 中字号修正的 `FullDamage`；`IsPresentationCandidateCurrent` 仍以 `damageRevision` 判断（窗口候选复用，属宿主逻辑）。
- 规范 `rendering-and-ui.md` 中“翻页回执按覆盖层修订号消费刷新标记与锁存”的描述待 D5 按 Q-D1 改写。
- 实机：PPT 放映翻页红/绿框、悬停、加载转圈、闲置淡化、中键吸附、拖动直移，及 R-07 预期差异（1 px 保活帧、调试关闭时的末帧 ULW）需用户核对；提交阶段失败的重试节奏改为帧计数（最长 60 帧）。

## D-c 白板翻页走管线 + 规范（2026-12-08，快照 `surface-d-c` = `b7c3e38a`）

### 改了什么

1. **`WhiteboardPages`（`PageControl.cppm/.cpp`）**：
   - 删除 `PendingDamage(side)`，新增 `Plan(side, settleAnimations, debug, bool* finalFrame = nullptr) -> SurfaceDamage`：上一份未收尾的计划先 `Reject`；`settle` → `RequireFull`；`TakeFrameFacts(false, settle)` → `Classify`；`finalFrame = settle || finalIdleFramePending || !hasActiveRendering`（与主栏块同一派生）；`!ShouldPresent()` 返回 `{{}, false, 0}`；否则 `BeginFramePlan(false)` → `ResolveBusiness` → `ResolvePresent({business, 块范围, false, false, false, registryHasDamage, debug})`，返回 `{plan.present, ResolvedFullDamage() || plan.fallback, plan.revision}`，`Side::plannedRevision/plannedPixels` 记下本批计划。
   - `Side::scene` 以 `SurfacePresenterCaps{false, true}` 构造（`ownsDebugOverlay`，无保活像素）。
   - `DrawEnded(side, hr)`：先照旧通知外部目标（S_FALSE 不通知）；无打开计划时无其他副作用；失败或“S_FALSE 但计划有像素”→ `Reject`；成功（含 S_FALSE 空计划）→ `static_cast<SurfacePresentDecision&>` 的 `CompleteAttempt({true,true})` 后 `Accept(rev, {})`。
   - `Accept(side)` 改调新的 `BarPageSurface::AcceptBatchHitLayout`（命中 + 面板 `CommitPresented`，不碰登记表与损伤）；`Discard(side)` 拒收打开的计划；`Withdraw(side)` 加 `Frame().Retain()` + `RequireFull()`；`ReleaseDeviceResources` 清计划并 `Retain()`；`NextDue` 在 `PresentDecision().ShouldPresent()` 时返回 `now`。
   - `PageControl.cppm` 增 `import Inkeys.UI.UI3.DirtyRegion;`（`SurfaceDamage` 出现在导出签名里）。
2. **`BarPageSurface`（`Bar.Scene.cppm/.cpp`）删除旧账本**：`Impl::damage`、`invalidated`、`preparedVisualSerial`；`PendingDamage/ConsumeDamage`；`AcceptHitLayout` 的 `acceptRenderedFrame` 参数；`BarSurfaceRenderResult::invalidated/damage`（无读者）。`PrepareVisuals` 按 d0 R-04 只在 `changedSincePrevious` 时 `++damageRevision`；`FullDamage/Include/RefreshLighting` 只保留管线写入与 `++damageRevision`（窗口候选复用 `IsPresentationCandidateCurrent` 仍靠它）。新增 `ResolvedFullDamage()`（跟踪器本次是否解析为整块）、`AcceptBatchHitLayout`。
3. **`Draw3.WhiteboardControlsHost.cpp` `BeginBatch`**：翻页块 `damage = s.pages.Plan(...)`，删除“动画中无登记即整块”与三块联合 `final`；三块调试框统一为“有光栅报本批损伤，否则沿用该块已提交的框（`upperLayers.Committed(Controls).tiles[index].debug.damage`）”，末帧各取各的；删除 `State::lastDamage`（含 C 留下的 `[0]`）。准入沿用 C 的 `advanceRequested`：`Accept` 里 `pageDue` 读 `NextDue`，管线有需求时为 `now` → 下一拍层时钟到期 → `Prepare` 设信号。
4. **用例**（`Bar.Host.Test.cpp`，`--ui3-host-offscreen-test`）：`CheckWhiteboardPagerIndependence`——开动画、关边缘光；`present` 与生产同序（无需光栅的块 `DrawEnded(i,S_FALSE)`，层表受理才 `host.Accept`）；先等三块连续 3 批不重画，`switching=true` 跑 1.2 s：`bar==0 && left>0`；恢复并等静止后开绘制面板跑 0.6 s：`bar>0 && left==0 && right==0`。
5. **规范**：`rendering-and-ui.md`「PageControl 与 Bar 按钮单一来源合同」§3 新增“帧管线”条（PresentPageFrame、Q-D1 ULW 四步成功即受理、回执只确认命中/窗口/拖动/页 ACK、Q-D2 退避分工、白板块引用 whiteboard.md），“调试覆盖层事务”改为“调试框描边”；调试框条中“翻页回执按覆盖层修订号消费刷新标记与锁存”改写为管线受理；登记表合同的翻页条、矩阵行、Wrong/Correct 示例，以及“原生窗口候选与真实回执”的受理条、矩阵行、Good/Bad、Wrong/Correct 中涉及 `ConsumeDamage`/回执确认像素的旧描述同步改写。`whiteboard.md` 白板控件层 §3.1：翻页取 `Plan`、新增翻页块光栅确认条、调试框改为三块各自末帧。`ui3-layers.md` §7：光照行写入订阅者光照阶段、迁移进度（A/C/D 已迁）、§7.1 第 2 步订阅者分支、第 5 步“D 白板翻页块已落地”。三份规范保持无 BOM + CRLF。

### 偏离及理由

- `Plan` 多一个可选出参 `finalFrame`（任务签名为三参）：Q-D3 A 要求翻页末帧取本块管线锁存，宿主需要它填 `tile.debug.finalFrame`；比另加查询接口改动小。
- `Plan` 开头对未收尾的旧计划 `Reject`（防御；正常每份计划都由 `DrawEnded` 或 `Discard` 收尾）。
- 失败路径只 `Reject`，不额外 `CompleteAttempt(失败)`：计划开出时需求必然待定，`Reject` 后跟踪器整块，需求仍在，下一批整块重画（主栏块另报失败是为了丢设备处理，翻页块丢设备由宿主 `Invalidate` → `ReleaseDeviceResources` 处理）。
- 调试框由“宿主自记 lastDamage”改为“读已提交块的 `debug.damage`”，与 C 对主栏块的写法一致。
- 删除了 `BarSurfaceRenderResult::invalidated/damage` 两个字段（随旧账本一起失去意义，全仓无读者）。
- 规范顺带改写了登记表合同与“原生窗口候选与真实回执”节中仍按回执确认像素/`ConsumeDamage` 的旧句子，否则与 Q-D1 矛盾。
- **未做**：`Advance` 中字号修正的 `FullDamage()` 保留（D-b 遗留建议交给 `ObserveFont`）。它现在只做管线 `RequireFull` + `++damageRevision`；去掉会改变 PPT 窗口候选复用（`IsPresentationCandidateCurrent`）与直移快路读到的 `IsInvalidated`，超出本步范围，像素上与 `ObserveFont` 的整块重复无差异。
- 新用例关闭了边缘光：光源随主栏变化时翻页受光重画属于光照合同，不是“联合批次牵连”。

### 等价性要点

- 白板翻页像素确认点从“层表受理时提交最近一次准备 + 清全部损伤”改为“光栅成功时只确认开帧时那份候选”（§2.1）；层表拒收/取消由 Draw3 carry 与 `retry_` 补画，捕获后的新变化不会被受理吞掉。
- “动画中无登记即整块”改由管线分类：登记表确认像素未变 → `progressOnly` → 保活资格，Draw3 无保活像素能力 → 本块不光栅（d0 R-07 a，Q-D4 接受）。
- 末帧：原“主栏末帧且两侧 NextDue==max”联合判定改为每块自己的锁存；活动结束后多一个空批次（S_FALSE）收末帧（prestart §5 d0 D-07）。等待加载延迟（未到 500 ms）期间翻页现在可报末帧，原先因有期限不报。
- `Withdraw` 后再显示的首帧整块；PPT 路径不受影响（`AcceptBatchHitLayout` 仅白板用，`AcceptHitLayout` 只少了白板专用的布尔参数）。

### 测试

- 构建 `build-d-c.log`：`EXIT=0`。
- 自检 `selftest-d-c`：`--ui3-host-offscreen-test` exit 0（`checks=1119 failures=0`，比 D-b 多 3 条即新用例的 baseline/loading/panel）；`--draw3-layers-test` exit 0；`--draw3-environment-retarget-test` exit 0；`--bar-eraser-offscreen-test` exit 0（`[PageControlUI3] failures=0`）；`--page-control-hidden-test` exit 0（`[WindowCandidateNative]`、`[WorkspaceWindowNative]`、`[PageDirectNative]`、`[BarNativeMove]`、`[PageControlHidden]` 均 failures=0；`[HostedPages]` 白板翻页逐像素 8 组 maxChannelDelta ≤ 1）。
- golden `d-c-golden`：`scenes=37 ok=35 skipped=2 failed=0`；`manifest.txt` 与 `base-golden` 逐行一致；35 个 `.bgra` 逐字节一致；5 个 page 场景均在清单中（OK）。
- 未跑：headless `--no-window`（本步未改 headless 工程文件）；开窗自检；`--ui3-multi-target`。

### 遗留问题

- 实机待用户核对：白板翻页红/绿框（现在三块各自变绿，时机可不同）、悬停、加载转圈、闲置淡化；PPT 放映翻页同 D-b 所列。
- `Advance` 字号修正的 `FullDamage()` 与 `ObserveFont` 重复（见上），以及 `NativeSurfaceFrame` 中回执不再读的字段，留给 D 收尾评审决定是否清理。
- 形状编辑器（E）待接入订阅者光照阶段与 Draw3 五条合同。

## 修复轮 1（Codex）

依据：Codex 复审 `review-d-report.md` 三条阻塞；“重要”一条（`TestHostedPagePixels` 绕过生产 `Plan`）按用户测试原则不处理。快照 `surface-d-fix1`（见 snapshots.txt）。

### 改了什么

1. **阻塞 1 白板翻页块独立末帧**（`PageControl.cpp` `WhiteboardPages::NextDue`）：在 `ShouldPresent()` 之外，`!scene.Frame().debug.sleepLatch.IsPresented()` 时也返回 `now`。最后一拍活动帧受理后锁存复位为“未待定、未呈现”，需求已被 `CompleteAttempt` 清掉；末帧只能在下一次 `Classify` 判定，因此必须再申请一个批次。宿主 `Accept` 的 `pageDue` 读到 `now` 后层时钟到期，`Prepare` 设 `advanceRequested`，`BeginBatch` → `Plan` → `Classify`（无活动）→ 锁存待定 → 需求 → 空计划（`DrawEnded(S_FALSE)`）→ `CompleteAttempt` + `Accept` → `sleepLatch.CommitPresented()`；此后 `NextDue` 回到无期限，不会空转。隐藏的右侧块宿主不查询 `NextDue(1)`，整体撤下时 `Accept` 在查询前返回。
2. **阻塞 2 取色器悬停退场晚一帧**（`Bar.RenderLoop.cpp` 协调器的 `CloseColorPicker` 包装）：`owner_.CloseColorPicker` 之后调用 `owner_.colorPicker.ReconcileHover()`。该包装只在 `SubmitTargetsAndLayout`（渲染线程，桌面与白板渲染图共用）调用；交互线程直接调 `BarUISetClass::CloseColorPicker`，路径不变。桌面换档收起经同一段 `SubmitTargetsAndLayout` 关闭取色器，一并覆盖。
3. **阻塞 3 光栅失败漏报**（`WhiteboardPages::DrawEnded`）：失败或“S_FALSE 但计划有像素”时先 `static_cast<SurfacePresentDecision&>(...).CompleteAttempt({true,false})`（失败类别 0、无帧序号，不进入退避门控，与 C 主栏块 `CompleteExternal` 同写法），再 `Reject`。无打开计划的 `DrawEnded` 仍在此之前返回，无副作用。

### 测试

- 构建 `build-surface-d-fix1.log`：`Build succeeded`，`0 Error(s)`。
- 自检 `selftest-surface-d-fix1`：`--ui3-host-offscreen-test` exit 0（`checks=1119 failures=0`）；`--page-control-hidden-test` exit 0（五组 failures=0）；`--bar-eraser-offscreen-test` exit 0（`[PageControlUI3] failures=0`）；`--ui3-attribute-dirty-test` exit 0（`violations=0 hoverEqDiffs=0`）；`--draw3-layers-test` exit 0。
- 未新增用例、未做变异（按测试原则）；三条修复均无专门用例覆盖，实机需核对白板翻页调试框末帧变绿、工具切换时取色器悬停淡出。


## 收尾（主 Agent，2026-12-08）

- 主 Agent 核对修复 1：`DebugFrameSleepLatch` 初始 presented_=false，从未活动的翻页块只多一次空批次受理末帧，之后无期限，不空转。
- Codex 复审“重要”一条（像素用例绕过生产 Plan）为测试覆盖类，按用户要求不处理。
- 状态：D 完成（未提交）。实机待核对项见 D-b/D-c/修复轮 1 的遗留问题。
