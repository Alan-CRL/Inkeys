# 每屏窗口：Draw3 引擎多目标改动面（2026-12-15 调查，行号为当日工作树；DC = Draw3.DrawingController.cpp，Run() 约 24369–39338）

## A. 渲染表面
- **成员**：每个随尺寸变化的表面都是唯一 `InkRenderer` 的成员（`Renderer.cppm:304-312`）。包括 backbuffer、L2、L1、L0 和两个激光层。
- **私有成员**（`:643,649,658,661-662,732-743,772-782`）：形状临时层、L0/L1 写入跟踪、稳定层代次、backbuffer 的 D2D 位图、`l2Size_`/`l2Origin_`（L2 环形原点）、L2 复制带、清空快照、实时/撤回激光覆盖。`viewportWidth/Height` 在 `:346`。
- **创建**：`CreateSizeDependentResources(swapChain,w,h)`（`Renderer.cpp:1129-1193`）一次建齐全部表面。
  - backbuffer 取 `swapChain->GetBuffer(0)`（1138）；ULW 没有交换链时用离屏纹理（1141-1152）。
  - 依次建 L2（1166）、L1/L0（1173-1174），重置 `l2Origin_`，再调 `SetScreenSize`（内部 `RSSetViewports`，570-576）。
- **调整与释放**：`Resize`（1287-1340）与 `ReleaseSizeDependentResources`（1195-1235）都整组处理。激光层延迟创建（`EnsureLaserResources` 1090），形状层同（`EnsureShapeLayers`）。
- **只绑一条交换链**：只有一个 backbuffer，所有绘制都经 `renderer.layerL*`。使用处：
  - `CommitStablePrefixToL1`/`DrawL0LiveComposite`（`StrokeGeometry.cpp:3634,3981`）；
  - `InkHistoryGpu.cpp:883-1074`（22 处）；
  - DC（`Run` 内 50 处 `renderer_.layerL*`、6 处 backbuffer）。
- **绑定者**：`TransparentPresentationController::Initialize` 调 `CreateSizeDependentResources` 或 `Init`（`TransparentPresentation.cpp:3166-3169`）；`RebindRenderer` 整组重建（3793-3799）；带 `preserveDeviceResources` 释放的会话调 `ReleaseSizeDependentResources`（2904）。
- **可以按目标分组**：
  - 着色器、常量缓冲、墨迹缓冲环、形状缓存、橡皮精灵是设备级资源，可共享。
  - 按 DPI 存的两项须按目标设置：`shapeRoundedCornerRadiusPixels_`、`laserStyleConstants_`。
  - 激光粒子系统保存的是单目标的屏幕坐标。
- **已有交换先例**：`SwapManualCanvasTarget` 把 `renderer->backBufferTexture/RTV` 与会话的 `cleanCanvas` 互换（`TransparentPresentation.cpp:3453-3459`）。`Bind(group)` 可以照这个模式用成员交换实现。

## B. 呈现会话
- **`PresentationSessions<Session>`**（`EnvironmentTarget.h:261-319`）：只有一个 `active_` 和一个可选 `retiring_`。
  - `Create` 在有 retiring 时拒绝，并把 active 移到 retiring（271-277）。
  - `Restore`/`Remove`（294-314）：retiring 只释放自己的输出资源（`ReleaseSession(false)`），渲染器共享。
- **目标表**：`EnvironmentTargetTable`（184-258）只有桌面、白板两槽加一个 `active_`。
- **Host**：`graphics`/`renderer`/`sessions` 各一（`Host.cpp:1387-1389`）；`presentation = sessions->Active()`（1390）是固定引用；`CreatePresentationSession` 经 `sessions->Create(..., renderer, ...)`（4274-4277）。
- **DC**：`TransparentPresentationController& presentation_`（`DrawingController.cppm:327`，在 DC:23795 赋值），191 处使用。
- **会话直接读 `renderer->backBufferTexture`**：ULW 呈现 `TransparentPresentation.cpp:4484-4535`；ULW 异步回读 4793、4819、4834；其他 2774、3407、3989、4288-4318。DComp 呈现渲染器取用的那条交换链的缓冲。
- **环境切换 T0–T5**：`AdvanceEnvironment`（`Host.cpp:1885-2230`），全部针对唯一的 `presentation`。
  - T2：建候选会话（2109），回滚时 `RebindRenderer`/`Resize`（2118-2121）。
  - `RestorePresenter`：`sessions->Restore` 置 `oldRendererDetached`（2220-2221）。
  - 退休：`sessions->Remove(previousTarget)`（1896）。
- **两个会话不能同时活动的原因**：
  1. 容器只有一个 active 槽；
  2. 只有一组渲染表面，`Initialize` 会接管它，旧会话随之失去 backbuffer；
  3. `presentation_` 与 Host 的 `presentation` 都只引用 active；
  4. `WindowController` 只绑一个 HWND，其他窗口的消息交给 `DefWindowProc`（`WindowControl.cpp:1144-1151`）；
  5. `PumpDisplayScale` 只读活动目标所在屏（`Host.cpp:3554-3573`）。

## C. Run 内隐含“唯一目标”的局部量

| 局部量（DC 行号） | 改造后 |
|---|---|
| `currentRasterKey`，写死 `kDefaultDeviceKey`（25368-25376），34 处 | 按目标（设备键） |
| `rasterPipelineGeneration`（25367） | 共享 |
| `historyGpuCache`（25400，`Initialize(renderer_)`） | 共享：键已含 `DeviceKey`（`InkHistoryGpu.cppm:27-55`），读当前绑定的层 |
| `compositionMaintenance`（25418） | 共享队列，项内带画布身份 |
| `viewportTilePlan`/`viewportPlanRasterKey`/`viewportPlanCanvas`/索引（25772-25775），44 处 | 按目标 |
| `viewportRefreshPending`、`failedSettleGeneration`、`viewportRecoveryPending`、`sharedLayersRebuiltEpoch`、`viewportVisibleClear`（25770-25779） | 按目标 |
| `tileReadiness`（25780，类型在 2266），72 处 | 按目标 |
| `pageOverviewDisplay`/`panOverviewDisplay`、`panCachePhase`、`postStop*`、`pendingResidencyEviction`、`leadingCacheTiles`、`displayedOverviewStamp`、`idleOverviewAttempt`（25781-25793） | 按目标 |
| `appendCurrentOverviewItem`（25794-25800，`kDefaultDeviceKey` + `window_.Size()`） | 按目标 |
| 热前像 `CapturePreimage`（31571、31967、32085）、`RestoreComposition`（29824、30879、31584、31937、34605…） | 经身份/键参数按目标 |
| `frameRegion`/`addFrameDirty`（36255-36270）、`forceFullPresent`（35602）、`frameOverlays`（35156）、`frameRects`（38536）、`composeFrame`（38640-38685）、`DrawCanvas`（38689）、`PresentFrame`（38729） | 按目标 |
| 可等待对象 `PrepareFrameLatency`（35894） | 只等驱动目标；其他目标需要非阻塞版本（尚不存在） |
| ULW `BeginUlwFrame`（35927，非阻塞）、`ServiceUlwBeforeFrameWait`（29187）、`CompleteUlwBeforeIdle`（29166） | 按目标 |
| DWM 节拍 `ManualLayerDeadlineMs`（38595）、`SampleDisplayTiming`（38808、39059）、`FramePhaseAdjustMs`（39104）、`canvasClock` 与提交耗时均值（24734-24735） | 驱动目标 |
| `layerSlot` → `SceneTarget().upperLayers`（24737；`Run` 内 35 处）、`cursorSlot`（35778）、光标时钟（38364-38378、38804-38809、39118-39147） | 驱动/主目标（形状编辑、控件、光标层） |
| 激光（25706-25763）：`laserCoverageMode`、`laserResourcesReady`、`laserStrokeLayers`、`laserStableBounds`/`laserLiveBounds`、粒子跟踪 | 只在所属目标；粒子是屏幕坐标，渲染器只有一个粒子系统 |
| `active`（25491）、`RuntimeStroke`（4383） | 共享列表，但每笔要加目标/设备字段（现在只存 `viewport` 与所属页） |
| 笔画光栅循环：L1 提交（37283→37530）、先清一次 L0 再画全部笔（37797-37814）、完成（37838-37860） | 按目标分组 |
| `ProcessPendingResize`（24331）、`RecoverFromRuntimeFailure`（35637）、`lastBoundViewRevision_`、`lastPresentSucceeded_`、`configuration_.dpiScale`（22 处） | 按目标 |

`Run` 内 `kDefaultDeviceKey` 45 处（全文件 184 处），`window_.Size()` 40 处。

## D. 视图
- **结构**：`PresentationTarget{window, canvasViews{1}, transform, upperLayers, inputRouter}`（`Environments.cppm:968-975`）。
- **绑定**：`UpdateCanvasViewBinding`（977-1013）恒写 `canvasViews.front()` 并绑定 `page->FindCanvas(kDefaultDeviceKey)`；`HitCanvasView` 恒返回 `front()`（1015-1018）。
- **使用方**：`RefreshCanvasBinding`（DC:24139-24157）用 `presentation_.Target()`、`window_.Size()`、`lastBoundViewRevision_`，`Run` 内调用 19 次；`CompositeFinalRegions` 从 `canvasViews.front()` 取背景（DC:24132）；`ReleaseSession` 把视图 `resize(1)`（`TransparentPresentation.cpp:3814`）。
- **加第二个视图**：每个会话的 `SceneTarget` 各一个视图（不是同一 vector 里多放一项）；`UpdateCanvasViewBinding` 加 `DeviceKey` 参数，`RefreshCanvasBinding(target)` 逐会话调用。
- **`SetActiveDevice`**（`Environments.cppm:632-641`）已能交换各页运行态并按基础视口建设备画布，但尚未被调用。注意：
  - 新设备空状态的 `rasterState == 0`（88），须用 `allocateRasterStateToken()`（DC:25366）分配；
  - 交换后不能保留指向运行态的引用（80），例如 DC:37896 的 `pageRuntime`。

## E. 带偏移绘制实时笔画
- **已存笔画**：可以。`DrawStoredStroke` 接受 `StoredStrokeRasterTarget{layer, originX, originY, w, h, scale}`（`InkPrediction.cppm:795-806`）；完成笔画已用画布视口作原点（DC:37947-37950），尾段同（37997-37999）。
- **实时 L1/L0**：不行。
  - `CommitStablePrefixToL1`、`DrawL0LiveComposite`、`CommitEraserRealPointsToL1` 只接收 `ActiveStroke`（点是目标本地像素），直接绑定 `renderer.layerL1/L0`（`StrokeGeometry.cpp:3609-3634, 3973-3982`）。
  - 着色器常量没有平移项（`Renderer.cppm:816-825`，有空闲的 `padding[3]`）。
  - 增量状态（`committedIndex`、`l1WriteRegion`、`l1Prefix*`）按笔而不按目标保存。
- **把同一笔画进第二个目标**：需要着色器偏移、HLSL 修改加每目标 L1 记账，或者每帧重放一份平移后的副本。
- **调查者的建议**：实时笔只画在落笔目标，其他目标只显示已提交内容。注意这**不满足需求第 4 条**（越界后墨迹实时画在另一屏），子任务 7 须做跨目标实时绘制。

## F. 推荐架构：(i) 一个 DrawingController、一条绘制线程，逐目标循环
1. **渲染器**（`Renderer.cpp:1079-1340`，约 200 行）：A 列出的成员抽成 `TargetSurfaceResources`，由各会话持有；`InkRenderer::Bind(group*)` 用成员交换换入（同 `SwapManualCanvasTarget`），并重新 `SetScreenSize`。这样 `InkHistoryGpu` 22 处、`StrokeGeometry` 与 `Run` 50 处都不用改。
2. **会话**（呈现约 60 行，`EnvironmentTarget.h` 约 150 行）：改为 `{DeviceKey, PresentationSessions}` 列表；ULW/DComp 读会话自己的组，不再读 `renderer->backBufferTexture`（约 12 处）；环境切换不再需要 `RebindRenderer`。
3. **DC**（约 700–1000 行）：
   - `presentation_` 改成指针（191 处，机械修改）。
   - C 中按目标的局部量打包成 `TargetFrameState`，在每次换目标的边界与 `Run` 局部量交换（保住大量 `[&]` lambda 的引用）。
   - 同一边界调用 `environments_.SetActiveDevice(device)`；45 处 `FindCanvas(kDefaultDeviceKey)` 与 `currentRasterKey` 改用活动设备。
   - 三个笔画光栅循环按 `runtime->target` 分组，每组开头绑定。
   - 合成与呈现逐个有脏区的目标进行；只等驱动目标的可等待对象，其他目标未就绪就跳过。
4. **Host**（约 300 行）：T0–T5 按目标组进行，`PumpDisplayScale` 按目标计算。

合计约 1.5–2k 行，大多是机械修改。单目标时 `Bind` 不做事、交换是恒等，单屏行为不变。

- **否决 (ii) 每目标一个 DrawingController**：`environments_`（文档、页运行态、存储、日志）是控制器成员（cppm:356）；`historyGpuCache` 归 `Run` 所有；`input_` 是单一出队队列（DC:35430）；震动仲裁器是唯一后端所有者（cppm:363）；D3D11 立即上下文不是线程安全的。
- **否决 (iii) 一张覆盖虚拟桌面的渲染表面**：与 InkPage 每设备画布各自独立的视口冲突；`InkHistoryRasterKey.scale` 只有一个值，破坏每屏 DPI；外接矩形空隙浪费显存（L2、L1、L0 与 backbuffer 合计约 20 B/px）；还有交换链尺寸上限。
