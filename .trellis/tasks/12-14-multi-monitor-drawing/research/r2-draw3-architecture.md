# Research: Draw3 绘制架构与“每显示器一个绘制表面、共享一个逻辑画布”

- **Query**：从 Draw3 架构角度调查多显示器绘图：环境／目标／交换链／设备、逻辑画布与坐标、笔宽 DPI、渲染管线与缓存、白板、纠正与撤回单元、清空语义。
- **Scope**：internal（只读代码与 spec；显示器几何、指针输入、UInk 序列化由其他调查覆盖，这里只在相关处点到）
- **Date**：2026-12-14
- **基线**：`feature/multi-monitors` `5915f63d5`。行号只供定位。
- **路径约定**：未写目录的 `Draw3.*` 文件都在 `Inkeys/Inkeys/Drawing/Draw3/` 下；`DC` = `Draw3.DrawingController.cpp`（39k 行）；`TP` = `Draw3.TransparentPresentation.cpp`。

---

## 0. 一页结论

1. **现在每种对象各只有一份**：Host 只有一个 D3D11 设备（`GraphicsDeviceResources`）、一个 `InkRenderer`（L0/L1/L2/backbuffer 都按**单个窗口**尺寸分配）、一个 `WindowController`（同一时刻只绑定一个 HWND）、一个 RTS、一个 `DrawingController`，并且同一时刻只有一个活动呈现会话（另加一个退休会话）。三个环境（桌面、PPT、白板）互斥，PPT 复用桌面目标。
2. **数据模型已经为“设备画布”留了位置，但只用了一个**：`InkPage` 按 `DeviceKey` 持有多个 `InkCanvas`，每个画布有自己的视口；缓存键（`HistoryCanvasIdentity`、`InkHistoryRasterKey`）和内容身份（`CanvasContentIdentity`）都带 `deviceKey`。不过全部生产代码都只读写 `kDefaultDeviceKey`（DC 中出现 183 次）。**每页只有一份运行态** `CanvasPageRuntimeState`，其中 `history` 的项按 `strokeIndex` 指向**同一个**画布。
3. **D14 的“内容／视图／目标”结构已经落地，但每类只实例化一个**：`PresentationTarget{window, canvasViews{1}, transform, upperLayers, inputRouter}`，`HitCanvasView` 恒返回第 0 个视图。父任务 D14 原文已经把多显示器写成“同一内容在多个目标中各一个视图，视口偏移为显示器在世界坐标中的位置”。
4. **存储坐标是画布像素**：画布坐标 = 客户区设备像素 + 视口（整数，缩放固定为 1x）。桌面视口恒为 0，所以桌面笔迹坐标就是 Drawpad 客户区像素，原点在 Drawpad 所在显示器（现为主显示器）的左上角。读入时不做任何 DPI 换算。Resize 不改变笔迹坐标，只按交集保留纹理，再从文档重建 L2。
5. **笔宽**：只在 Down 时把 `widthDip × effectiveDpi/96` 换算一次，得到画布像素。`effectiveDpi` 取自活动目标主 HWND 所在显示器（`MonitorFromWindow`）。此外还有两路**独立的** DPI 来源：模型参数的 `configuration_.dpiScale`（Host 启动时一次性取窗口 DPI）和速度橡皮／识别标尺 `SpeedEraser::DisplayScale`。
6. **撤回单元 = 一个 RenderItem = 一个 InkStroke**。每次撤回只弹出一项 journal 操作（`Append` 一项或 `Replace` 一项）。多笔形状纠正**不是**“多项一起撤”：原稿被标成条件项（`renderOnlyWhenLatest`），纠正结果作为**一项**追加，撤回这一项后原稿重新显示。**目前没有“一次撤回移除多个追加项”的机制**；冷读时同一 `undoId` 的多笔也会拆成独立撤回项（已有测试断言）。
7. **清空**以页为单位，但只清 `kDefaultDeviceKey` 这一个画布；清空前的撤回快照复制的是整个 `InkPage`（包含全部画布）和该页运行态。

---

## 1. 环境、目标、会话、设备

### 1.1 Host 持有的单例资源

| 对象 | 位置 | 份数 |
|---|---|---|
| `WindowController window` | `Draw3.Host.cpp:1237` | 1，同一时刻绑定一个外部 HWND |
| `GraphicsDeviceResources graphics` | `Draw3.Host.cpp:1346` | 1 个 D3D11 设备与即时上下文 |
| `InkRenderer renderer` | `Draw3.Host.cpp:1347` | 1 |
| `shared_ptr<TargetPresentationSessions> sessions` + `presentation = sessions->Active()` | `Draw3.Host.cpp:1348-1349` | 1 个活动会话，加最多 1 个退休会话 |
| `RealTimeStylusInput stylus` | `Draw3.Host.cpp:1354` | 1 |
| `unique_ptr<DrawingController> drawing` | `Draw3.Host.cpp:1355`；构造见 `:5846` | 1 |
| `Targets::EnvironmentTargetTable environmentTargets` | `Draw3.Host.cpp:1383`；`ActiveEnvironmentTarget()` `:1387-1391` | 每环境一个槽 |

- 父任务 D4（`12-02-midterm-step3-whiteboard-window/prd.md:132-134`）规定桌面与白板共用一个 HARDWARE 设备。由于兼容 Win7、不开 D3D 多线程保护，即时上下文只能由一个手动调度的绘制循环独占。D4 同时说明：将来同一循环要轮流服务多个窗口，本期不得把“当前目标”写成单例，但也不预建多目标调度。

### 1.2 “环境”是什么

- `Bridge::Workspace` 有 Desktop、Presentation（PPT）、Whiteboard 三个值（`Draw3.EnvironmentTarget.h:345-354` 的 `WorkspaceName`）。
- 环境数据在 `DrawingEnvironments`（`Draw3.Environments.cppm:541-649`）：
  - `desktop{slot, journal, store, clearGeneration, clearRecovery, ...}`；
  - `whiteboard{slot, themes, pages, viewports, store, ...}`；
  - `presentation{isolatedSlot, slots, active*, ...}`；
  - `activeWorkspace`，以及活动文档 `document`、`currentPageIndex`、`pageRuntimeStates`。
- `ActivePage()` 与 `ActiveCanvas()`（`:590-599`）固定取 `page->FindCanvas(kDefaultDeviceKey)`。

### 1.3 目标（EnvironmentTarget）与目标表

- `EnvironmentTarget{workspace, primary, auxiliary, kind, generation}`（`Draw3.EnvironmentTarget.h:151-157`）。
  - `kind` 取 `TransparentOverlay`（桌面／PPT：DComp、Win7Dwm 或 ULW）或 `OpaqueWindow`（白板）。
  - `auxiliary` 是桌面选择态的辅助 ULW 输出（DrawpadPresentation）；白板没有辅助输出（`:271` 的断言）。
  - **结构里没有显示器字段**。
- `EnvironmentTargetTable`（`:184-258`）：
  - `Register` 只接受 Desktop 和 Whiteboard 两个槽（`:189-191`），PPT 解析到桌面目标（`Resolve`，`:218-222`）；
  - 每个槽只有 `target` 和候选 `next` 两个位置，外加一个 `active_`。
- `PresentationSessions<Session>`（`:261-319`）：
  - 只有 `active_` 加 `optional retiring_`；
  - `Create` 在存在退休会话时拒绝（`:271-272`）；
  - 没有按目标遍历的接口。

### 1.4 呈现器（每目标一个会话）

- `TransparentPresentationController`（`Draw3.TransparentPresentation.cppm:240-402`）。每个会话独占：交换链或 DComp 树或 ULW staging、Win7 `cleanCanvas`、读回熔断、帧延迟门，以及 `PresentationTarget sceneTarget`（`TP:2281`、`:3256`）。
- `Initialize(target, graphics, renderer, width, height, ...)`（`.cppm:295-298`）表明 renderer 由各会话**共享**，归绘制线程。
- renderer 的 backbuffer 直接取当前交换链的 `GetBuffer(0)`（`Draw3.Renderer.cpp:1136-1140`）。换目标时 `RebindRenderer` 会重建 renderer 的全部尺寸相关资源（`TP:3771-3777`）。所以 **renderer 一次只服务一个交换链**。
- DWM 合成时序只在窗口位于主显示器时采样（`TP:4864-4870`，注释写“副屏采用其当前模式，避免混用主屏节拍”）。

### 1.5 与窗口、尺寸的绑定

- Drawpad 几何是**单个显示器的矩形**。`Window.cpp:3140-3154` 用 `MonitorFromRect(Drawpad)` 找显示器，并要求 `monitor->bounds == bounds` 且 DPI 不变。白板窗口的几何是主显示器的 `rcMonitor`（`.trellis/spec/native-desktop/whiteboard.md:88`、`:246`）。
- 输入：`WindowController::BindExternalWindow`（`Draw3.WindowControl.cpp:984-1009`）一次只绑定一个 HWND，换绑要先证明旧窗口已停产；S2 设计 §2.4 也写明“`AttachExternal` 拒绝第二个 HWND”。
- 尺寸：`ProcessPendingResize`（`DC:24263-24299`）按顺序执行：
  1. `renderer_.Resize`；
  2. `presentation_.Resize`；
  3. `window_.CommitSize`；
  4. `RefreshCanvasBinding`。
  
  尺寸来源是唯一的 `window_.Size()`。
- DPI 与显示变化：`Host::ForwardMessage`（`Draw3.Host.cpp:5715-5733`）只对活动目标的主／辅助 HWND 置 `displayScaleDirty`；`WindowController` 在 `WM_DPICHANGED` 时只请求一帧完整重建（`Draw3.WindowControl.cpp:4095-4099`）。

**小结：现在没有“每环境多个目标”或“目标对应显示器”的概念。显示器只以 `MonitorFromWindow(活动主 HWND)` 的形式间接进入 DPI 与标尺计算（§3）。**

---

## 2. 逻辑画布、页、层与坐标

### 2.1 文档模型（`Draw3.InkDocument.cppm`）

| 类型 | 行号 | 内容 |
|---|---|---|
| `DeviceKey` | `:36-50` | 注释为“只标识设备画布，不暴露平台显示器句柄语义”；`kDefaultDeviceKey{0}` |
| `InkViewport{x, y, scale}` | `:53-58` | `InkCanvas::SetViewport` “仅接受有限坐标和固定 1x 缩放”（`:131-132`） |
| `StoredInkPoint{x, y, width}` | `:80-85` | 单位为画布像素（见 2.2） |
| `InkCanvas{device_, viewport_, strokes_}` | `:126-155` | `ClearStrokes` 只清本画布，视口保留（`:145-146`） |
| `InkPage{pageGuid_, canvases_}` | `:157-172` | `FindCanvas` 与 `GetOrCreateCanvas(DeviceKey, viewport)` 支持多画布 |
| `InkCanvasCollection{workspaceGuid_, pages_}` | `:174-195` | 页集合 |

- 新页只创建默认画布（`DC:545-562` `TryAppendBlankPage`）；冷读 `MaterializeCanvasPage` 也只建 `kDefaultDeviceKey`（`Draw3.Environments.cppm:215-279`，`:221`）；导出 `CaptureCanvasTail` 也只读默认画布（`DC:1722-1727`）。
- spec `uink-storage.md:33-35`：三个场景都是隐式 Device，`deviceNum = 1`。

### 2.2 坐标空间

- 输入是**客户区设备像素**。`TargetPointToContent` 只加视口：`world = client + viewport`，注释“输入已是客户区设备像素，DPI 只影响工具尺寸。Down 锁存此偏移，直至该笔结束”（`Draw3.Environments.cppm:979-989`）。
- 抬笔时 `FinalizeStoredStroke(runtime.stroke, ..., runtime.viewport.x, runtime.viewport.y)` 把 Down 时锁存的视口加进去，入库为画布像素（`DC:6530-6533`）；视口在 Down 时由 `HitCanvasView(...).viewport` 锁存（`DC:27562-27569`）。
- 视口始终为整数设备像素：载入时取整（`Draw3.Environments.cppm:220-223`），`UpdateCanvasViewBinding` 用 `lround` 发布 `viewportOffset`（`:969-970`）。
- 桌面视口恒为 0，所以**桌面画布原点就是 Drawpad 客户区左上角**（当前为所在显示器的左上角）。**不是虚拟屏幕坐标**。
- 读入笔迹不重乘 DPI。spec `pen-width.md:25` 写“历史uink/撤销几何保持原物理语义，不对读取墨迹重乘DPI”；`MaterializeCanvasPage` 也是原样拷贝点（`:251-253`）。
- `ViewTransform{clientOriginOnScreen, viewportOffset, dpiScale, revision}`（`:670-681`）：`ContentOriginOnScreen()` = 客户区原点 − 视口。形状编辑场景的屏幕原点就从这里取（`Draw3.ShapeRuntimeActions.inl:8-17`）。

### 2.3 视图绑定（唯一更新点）

- `DrawingController::RefreshCanvasBinding`（`DC:24071-24089`）：`ClientToScreen(presentation_.Target().primary)` 加 `window_.Size()`，然后调用 `UpdateCanvasViewBinding`（`Draw3.Environments.cppm:935-971`）。该函数：
  - 用活动环境的活动页和默认画布填写 `canvasViews.front()`；
  - 设置 `clipInTarget = {0,0,w,h}`；
  - 在页、视口、尺寸、DPI 或原点任一项变化时 `++revision`；
  - 当目标是白板 `OpaqueWindow` 时，按页主题设置背景栈。
- `PresentationTarget`（`:926-933`）：`std::vector<CanvasView> canvasViews{1}`；`HitCanvasView` 恒返回 `front()`（`:973-976`）。

### 2.4 每页运行态与历史

- `CanvasPageRuntimeState`（`Draw3.Environments.cppm:46-71`）按页一份，包含：
  - `history`（`CanvasRuntimeHistory`）；
  - journal（`operations`、`operationCursor`、`operationFloor`、`appendOperationSequences`）；
  - `beforeStates`／`afterStates`（栅格状态令牌）；
  - `undoFloor`、Clear 边界（`clearUndoHistory`、`boundaryFallback`、`clearRedoContinuation`）；
  - 识别旁挂（最近 6 笔的 provenance）。
- `RenderItemState.strokeIndex`（`Draw3.InkHistory.cppm:110-125`）指向**单个**画布的 `Strokes()`。**没有设备维度**：一页的历史天然对应一个画布。

### 2.5 Resize 会改变什么

- `InkRenderer::Resize` 保留左上角交集（`Draw3.Renderer.cppm:622-623`）。
- 帧循环里的 Resize 分支（`DC:35531-35556`）依次执行：停止平移、重置激光、`retireResizeRaster()`、结束焦点层、`restoreResizedHistory(size)`（L2 从文档重建）、`RebuildActiveLayers`。注释写“Footprint 是 Canvas-local 真值，窗口 Resize 不需要遍历全页重算”。
- **笔迹坐标不随分辨率或 DPI 缩放或位移**。用户需求 5 要求“显示器变化时可见墨迹缩放／拉伸和位移”，属于新行为。
- spec 父任务“收尾裁定 S3 ULW 尺寸回写”（`prd.md:216`、`:225`）已定在本多显示器任务中一并修复：ULW 提交会把旧尺寸写回 HWND，导致 Resize 被跳过。

---

## 3. 笔宽：DIP 到渲染像素

- `Business/PenWidthPolicy.hpp`：
  - `Context{revision, paintDevice, effectiveDpi, pixelWidth, pixelHeight}`（`:19-26`）；
  - `SystemScale = effectiveDpi/96`，范围 [1,1536]，非法时回退 1（`:49-53`）；
  - `PresetDip`：大屏模式按 `min(max(W,H)/1920, min(W,H)/1080)` 换算（`:68-88`）；
  - `CanvasWidthPx = widthDip × SystemScale`（`:89-95`）；
  - `EquivalentContext` 比较 paintDevice、scale、W、H（`:111-115`）。
- Draw3 只在一处换算：`CanvasDiameterForTool(tool, visualStyle, /*modelDpiScale 未用*/)`（`DC:332-342`）对 Pen、HardPen、Highlighter、Laser 与形状调用 `CanvasWidthPx(diameter, visualStyle.penWidthContext)`；`ProductTargetScale = SystemScale(penWidthContext)`（`DC:429-432`）。
- **Down 时锁存**：`downVisualStyle = window_.ProductVisualStyleSnapshot()`（`DC:27036`）→ `runtime->visualStyle`（`:27584`）→ `baseDiameter = CanvasDiameterForTool(...)`（`:27611-27612`）。橡皮固定直径走 `SpeedEraser::FixedDiameterPx(dip, runtime->speedEraserDisplayScale)`（`:27619`，`:27579-27580`）。活动笔画不受之后的上下文变化影响（spec `pen-width.md:23`）。
- **使用哪台显示器的 DPI**：`Host::Impl::PumpDisplayScale`（`Draw3.Host.cpp:3513-3628`）
  1. 取 `hwnd = ActiveEnvironmentTarget().primary`；
  2. 用 `MonitorFromWindow(hwnd, NEAREST)` 找显示器，再从显示快照 `Find(monitor)` 取 `effectiveDpiX`、`pixelWidth/Height`（`:3532-3545`）；
  3. 组装 `penContext` 并经 `runtimeCallbacks.penWidthContextChanged` 回调产品（`:3599-3627`）；
  4. 产品侧 `IdtMain.cpp:4528-4535` 补上 `paintDevice` 后调用 `ApplyPenWidthContext`（`IdtState.cpp:2226-2238`：写入 `stateMode.penWidthContext`、重新解析宽度、推进修订、`PublishDraw3State`）。
  
  启动时的上下文取主显示器（`IdtMain.cpp:3825-3837`）。
- **另外两路 DPI，都不是笔宽来源**：
  - 模型参数 `configuration_.dpiScale = CreateStrokeModelConfiguration(QueryCompatibleWindowDpi(windowHandle))`，Host 启动时取一次（`Draw3.Host.cpp:4391-4392`）。用于 Kalman 期望速度（`Draw3.InkPrediction.cpp:259-266`）、白板图案间距（`DC:24067`）、画布调试等，Run 期间不随显示器变化。
  - `SpeedEraser::DisplayScale{monitor, dipPerPixel, cmPerPixel, pixelWidth/Height, desktopLeft/Top, logicalOutputKnown}`（`Draw3.Host.cpp:3524-3557`）在 Down 批次锁存（`DC:27570`），供速度橡皮、手掌、固定橡皮直径和形状识别标尺使用（`CaptureShapeRecognitionScale`，`DC:6595-6596`）。
- spec `pen-width.md:25`：“全局激光粒子是单独瞬态视觉缓存，不修改成新多屏模拟”。

**对多屏的含义**：所有 DPI 都是“活动目标所在的一台显示器”的值。混合 DPI 下，同一 DIP 在两台显示器上的像素宽度不同；一笔跨屏时，Down 锁存的像素宽度会原样带到另一台显示器。是否在跨屏处改变像素宽度需要用户裁定（见 §8）。

---

## 4. 渲染管线

### 4.1 层与纹理（每个 renderer 一套，按窗口尺寸）

- `InkRenderer` 成员（`Draw3.Renderer.cppm:295-312`）：`backBufferTexture`、`layerL2Texture`、`layerL1`、`layerL0`（`OperatorLayerResources` = Add `B8G8R8A8` + Retain `R16_FLOAT`，`:232-240`；`Renderer.cpp:1025`、`:1033`），以及激光颜色与覆盖层。
- `CreateSizeDependentResources(swapChain, w, h)`（`Draw3.Renderer.cpp:1129-1175`）按 w×h 建 L2、L1、L0 和窄带。各层作用：
  - **L2**：已落定的完整画布，屏幕空间，带**环形原点**供白板平移（`L2Origin`、`AdvanceL2Origin`、`MapL2Rect`、`NormalizeL2`，`Draw3.Renderer.cppm:313-321`）；
  - **L1**：当前笔画已确认的前缀；
  - **L0**：每帧变化的笔锋与预测。
- 每 1080p 目标约占：L2 8 MiB，L1 与 L0 各约 12 MiB，合计约 32 MiB，另加交换链缓冲。4K 约为 4 倍。
- 合成顺序：L2 + L1/L0 → 背景栈以 under pass 垫在下面 → 叠加物与光标（`DC:24058-24068`）。

### 4.2 上层（S3）

- `Layers::LayerKind{ShapeEditor, Controls, Cursor}`（`Draw3.PresentationLayers.h:18-19`），`LayerTable upperLayers` 挂在每个 `PresentationTarget` 上。DComp 下为子 visual，Win7 或无 DComp 时手动合成进 `cleanCanvas`。
- `TargetInputRouter` 也挂在每个目标上（`Draw3.Environments.cppm:741-924`、`:1052-1115`）：控件与形状编辑层先命中，未命中的才进画布。

### 4.3 脏区

- `DirtyRegion`（`Draw3.DirtyRegion.cppm:28-51`）是**目标客户区坐标**下最多 16 个矩形，`ClipTo(width, height)` 也只针对一个目标。不同提交方式各有代价档（`kPresentDirtyCost`、`kUlwCommitDirtyCost` 等）。

### 4.4 历史 GPU 缓存（C2）

- 瓦片在**画布空间**：撤回瓦片 128，合成瓦片 256（`Draw3.InkHistory.cppm:23-31`）；`SignedTileCoordinate` 可以为负（`:45-53`）。
- 驻留范围：`RasterCacheBounds{viewport, residency}` 与 `ComputeRasterCacheBounds(viewport, w, h, margins)`（`:64-79`），**按一个视口计算**。
- 缓存键带设备：`HistoryCanvasIdentity{pageGuid, device}`、`InkHistoryRasterKey{device, scale, format, pipelineGeneration}`（注释“viewport 平移不进入 key”，`Draw3.InkHistoryGpu.cppm:27-55`）。生产代码里的 `currentRasterKey()` 恒为 `{kDefaultDeviceKey, 1.0f, BGRA8, gen}`（`DC:25255-25263`）。
- `InkHistoryGpuCache`（`Draw3.InkHistoryGpu.cppm:251-360`）：
  - 热前像：`CapturePreimage`／`PasteHotPreimage(plan, viewport, canvasW, canvasH)`，从 L2 拷出、贴回 L2，与**单个目标的 L2** 绑定；
  - 合成缓存：`RestoreComposition`、`Prebuild*`，按画布空间瓦片缓存算子合成；
  - `TryShiftL2`：环形平移；
  - 页面概览：最多 16 MiB。
  
  每个 Run 只有一个实例，`Initialize(renderer_)`（`DC:25287-25288`），默认预算为热前像 64 MiB、合成 192 MiB（`Draw3.InkHistory.cppm:34-43`），S6 改为档位。
- 存储笔迹的光栅入口：`DrawStoredStroke(stroke, renderer, StoredStrokeRasterTarget{operatorLayer, originX, originY, width, height, scale})`，以及只取与目标相交笔段的 `PlanStoredStrokeRasterRanges`（`Draw3.InkPrediction.cppm:795-830`）。**接口已经支持任意原点、尺寸和缩放**，概览就是用 `scale < 1` 调用的。

### 4.5 共享与按显示器拆分

| 资源 | 现状归属 | 多屏时的性质（依据） |
|---|---|---|
| D3D11 设备、即时上下文、着色器、管线状态、常量缓冲 | Host 单例 | 可共享（D4：一个设备、一个手动循环） |
| 交换链、DComp 树、ULW staging、Win7 `cleanCanvas`、读回熔断、帧延迟门 | 每会话 | 必须每个窗口一份（本来就按目标） |
| backbuffer、L2（含环形原点）、L1、L0、激光层、形状临时层 | renderer 单份，按单窗口尺寸 | 屏幕空间资源，每个目标需要一份，或做成可切换的“目标资源组”。现在 `RebindRenderer` 会整组重建（`TP:3771-3777`），不能逐帧来回切 |
| 上层表（形状编辑、控件、光标）与输入路由 | 每个 `PresentationTarget` | 已经按目标 |
| `TileReadiness`、视口驻留、热前像 | 跟随单一视口与 L2 | 热前像是 L2 快照，必须每个目标一份；就绪表与驻留范围必须按视图计算或取并集 |
| 合成缓存瓦片、页面概览 | 画布空间，键带设备 | 只要各目标的画布像素与屏幕像素 1:1，同一画布的合成瓦片理论上可以跨目标复用；概览与目标无关 |
| 文档、历史、journal、识别调度 | 每页、每环境 | 逻辑画布一份，共享 |
| 帧节拍、DWM 相位、waitable | 每会话（`FramePhaseAdjustMs`、`SampleDisplayTiming`） | 各显示器刷新率可能不同，需要选择以哪台显示器的节拍为准（现在副屏不采样 DWM 时序，`TP:4864-4870`） |

---

## 5. 白板

- **窗口**：独立的 `WindowRole::Whiteboard`，普通样式、不透明、`WS_EX_APPWINDOW`，几何为主显示器 `rcMonitor`。`WM_DPICHANGED` 和 `WM_DISPLAYCHANGE` 时重设大小，并通知 Draw3 更新视图绑定（spec `whiteboard.md:220-290`，S4 `design.md` §1）。
- **呈现路线**：`Targets::SelectWhiteboardRoute` 在 DComp composition、HWND flip、Win7 sequential 之间选择（`Draw3.EnvironmentTarget.h:128-147`）。
- **控件**：白板主栏、左右翻页与“更多”菜单由 `WhiteboardControlsHost`（`Draw3.WhiteboardControlsHost.h`）在 Draw3 绘制线程用 D2D 光栅进白板目标的 `Controls` 上层。`RegisterInput(presentationTarget)` 把它注册进该目标的 `TargetInputRouter`。`Prepare(layer, SIZE client, dpiScale, ..., POINT clientOrigin)` 按单个客户区布局（D10：居中底栏、位置固定）。形状编辑为 `ShapeEditor` 层，光标层在最上（D15）。
- **背景栈**：`WhiteboardBackground`（`Draw3.Background.cppm:61-99`）由纯色和图案组成，作为页内容，经视图携带（`CanvasContentRef.background`）。绘制时以 `DrawBackgroundStackUnder(stack, view.viewport, configuration_.dpiScale, rects)` 垫在墨迹下（`DC:24064-24067`）。图案间距用启动时的模型 DPI，相位只由世界坐标决定（S4 design §2.3）。
- **导航**：
  - 只有平移，没有缩放（`InkCanvas::SetViewport` 只接受 1x）；
  - `CanvasNavigation`：`ScreenToCanvas = screen + viewport`（`Draw3.CanvasNavigation.cpp:55-60`），输入与公共输出单位为系统 DIP，视口为整数设备像素（`Draw3.CanvasNavigation.cppm:52-80`）；
  - 平移由 L2 环形原点与 DComp 滚动矩形实现（spec `draw3-integration.md:925-954`）；
  - 每页的视口存在 `WhiteboardViewportMemory` 侧表（`Draw3.Environments.cppm:484-507`），写回的是**该页默认画布**的视口。
- **白板坐标空间**：世界像素 = 白板客户区像素 + 页视口。视口挂在 `InkCanvas` 上，也就是**每个设备画布各有一个视口**。

---

## 6. 纠正、拉直、停留纠正与撤回模型

### 6.1 一笔如何成为撤回单元

- `CommitRuntimeStoredStrokeCpu`（`DC:6461-6600`）依次执行：
  1. `FinalizeStoredStroke`；
  2. `BuildStrokeTileFootprint`；
  3. `canvas->AppendStroke`；
  4. `SolidifyLatestConditionalGroup`；
  5. `history.DiscardRedoBranch()`；
  6. `history.AppendStroke(strokeIndex, footprint)`；
  7. 追加 `beforeStates`／`afterStates`；
  8. `RecordRuntimeAppend`（`DC:619-623`）。
  
  结果是一笔对应一个 RenderItem 和一项 journal 操作。
- Journal：`CanvasOperation{kind: Append|Replace, item, before, after, operationSequence}`，**每项只有一个 item**（`Draw3.InkHistory.cppm:213-221`）。普通追加在建立 journal 之前只记 `appendOperationSequences`（`DC:597-617`）。
- 撤回：`undoCurrentPage`（`DC:31544-31670`）。
  - 每次只处理 `operations[cursor-1]`：`Replace` 走 `applyReplacementHistory`；`Append` 必须等于 `history.LastVisibleItem()`（`:31593`），之后 `ApplyAppendUndo` 只撤**一项**。
  - 落到 floor 后，命令层再尝试跨 Clear 恢复（`DC:33384-33420`）。
- **没有多项撤回组**：页内没有 group 或 transaction 标识；`UndoLastVisible` 和 journal 游标都是一次一项。

### 6.2 多笔形状纠正、线形纠正、箭头

- `applyShapeCorrection`（`DC:31302-31420`）：
  - 来源各项必须是可见、非条件的 Pen（箭头锚点可以是 Shape）；
  - 先 `SetRenderOnlyWhenLatest(sourceItems, true)` 把原稿标成**条件原稿**；
  - 再把纠正结果（**一个** Shape 类 `InkStroke`）作为一项追加（`:31358-31363`）。
- 可见性规则：`visible = active && (!renderOnlyWhenLatest || 后方不存在 active 非条件项)`。“撤回矩形仍只消耗一个历史项；之后原稿按原 Stroke 顺序逐笔撤回”（spec `draw3-integration.md:315`、`:326`）。
- 多部件形状在内存中是**一个** `InkStroke` 加 `ShapeObject`；只有写 UInk 时才拆成多个部件，部件共用 `undoId`（spec `shapes.md:26`、`uink-storage.md:28`）。
- 识别线程与窗口：`RecognitionStroke`（`Draw3.ShapeRecognition.cppm:119-154`）的点为画布像素，携带 `scale`（`ShapeRecognitionScaleSnapshot{context, displayGeneration, monitor, ...}`，`:27-35`）。组上下文要求各笔的“显示器、显示代次、标尺数值与最新一笔一致”，否则不采用物理标尺（`:160-163`）。阈值以 DIP 或 mm 表示（如 24/32 DIP、20 mm，spec `draw3-integration.md:321-322`）。
- 再识别与延后落地：`applyRecognitionTransaction`（`DC:34045`）在候选运行态里连续撤回多项再追加多项（`DC:34261` 逐项 `RecordRuntimeAppend`）。这是**程序内部的事务**；用户可见的撤回单元仍是每项一个。
- 停留纠正（`Draw3.DwellCorrection.inl`）与直线拉直：在活动笔画或抬笔时把笔画转成 Shape，入库仍是一个 `InkStroke`（`DC:6522-6528`）。

### 6.3 冷读

- UInk 1.1 只存可见（active）项与最多一个 Clear。冷读时**每笔一个撤回项**；共用 `undoId` 的多笔也会拆开：测试 `DC:19433-19438` 断言 “multi-stroke imported group splits into independent Draw3 undo items”（`CountWhiteboardSplitUndoStrokes` `DC:3163-3173` 只做计数诊断）。

**对“跨屏一笔拆两段、撤回时一起撤”的含义**：现有 journal 与 `CanvasRuntimeHistory` 没有能让两项一起撤回的结构。条件原稿机制是“一项隐藏多项”，不是“一项代表多项”。冷读路径也会主动拆开共用 `undoId` 的组。要实现需求 5，必须在下面三种做法中选一种：

- **(a)** 给 journal 增加多项操作（例如 `CanvasOperation` 带 item 列表，或带组标识让撤回循环到组首），并相应修改 `ApplyAppendUndo`、热前像、移动中的撤回（`applyMovingPageHistory`）、Redo、冷读分组和 UInk `undoId` 写出；
- **(b)** 在内存中保持一个 `InkStroke`（跨屏不拆），只在存储层按显示器拆分；
- **(c)** 引入“代表项”：一项可见的组合笔画，原理类似 Shape 多部件在内存中合为一个对象。

---

## 7. 清空（Clear）语义

- `clearCurrentPage`（`DC:32031-32097`）先调用 `ApplyCanvasClearDocument`（`DC:4225-4269`），再执行：
  - 桌面：推进 `desktopClearGeneration`、轮换 `desktop-live` 文件、提交 Clear 快照；
  - 丢弃热前像与合成缓存，`++rasterPipelineGeneration`；
  - `resetGpuForPageSwitch`。
- `ApplyCanvasClearDocument` 的具体步骤：
  1. 有编辑操作时，把**整个 `InkPage`**（全部画布）连同运行态复制为 `clearUndoHistory`（`:4233-4244`）；
  2. 只对 `kDefaultDeviceKey` 画布执行 `ClearStrokes()`（`:4229-4231`、`:4258`）；
  3. 换上新的运行态，记录 Clear 序号（`:4266-4267`）。
- 范围是**当前页**、当前环境的活动文档；视口保留。PPT 下 `intervalOrdinal = 1`。跨 Clear 撤回走 `clearUndoHistory`、`boundaryFallback`、`LoadPreviousInterval`，桌面走 `desktopClearRecovery`（`DC:33396-33420`）。
- 用户需求 5 要求清空时一并清掉看不见的显示器的墨迹。如果采用每设备一个画布，清空必须遍历该页的全部 `canvases_`，否则只清默认画布。

---

## 8. 对“每显示器一个表面、共享一个逻辑画布”的含义与候选设计

> 这里只列结构选项与取舍，供规划讨论，不是结论。

### 8.1 前提事实

- 运行期每个环境只有一个目标；renderer 的尺寸相关层只有一套，绑定一个交换链。输入只绑定一个 HWND（这一点由输入调查覆盖）。
- 文档、缓存键和内容身份都已有设备维度；视图结构（`canvasViews` 向量、`HitCanvasView`、`TargetPointToContent`）已预留多视图，D14 明确把多显示器描述为“一个内容、多个目标、各一个视图”。
- 每页运行态、历史和 journal 都假定**单画布、单项撤回**。

### 8.2 方案 A：一个逻辑画布（单个 `InkCanvas`）+ 每显示器一个视图

逻辑坐标取虚拟桌面物理像素（或以主显示器左上为原点的物理像素）。每个显示器目标是一个 `CanvasView`，`viewportOffset` 取该显示器在世界中的位置。

**优点**
- 与 D14 原文一致。
- 历史、journal、识别、拉直、清空都不需要设备维度，现有单画布逻辑基本不动。
- 跨屏的活动笔画在逻辑上天然是一笔。
- 合成缓存可以跨视图共享（画布瓦片，1:1 像素）。
- 白板平移时内容可以在显示器之间连续移动。

**缺点**
- 用户要求“UInk 按显示器拆 canvas”“落笔后存为两段且撤回一起”“显示器分辨率／位置变化后该显示器的可见墨迹缩放和位移”。在单画布里，这需要每笔记住所属显示器（例如保存 `DeviceKey` 标签）才能按显示器变换或导出。拓扑变化时要对一部分笔迹做坐标变换，而现有 `CanvasRuntimeHistory` 的足迹与瓦片都是画布真值，需要重建。
- 两段笔迹共存于同一画布时，重叠部分在所有目标上都会绘制。半透明荧光笔可能叠加出错误的 alpha。
- 混合 DPI 下，一笔的像素宽度在两段之间可能需要不同（见 §3）。

### 8.3 方案 B：每显示器一个设备画布（`DeviceKey` 对应显示器）

每台显示器有一个 `InkCanvas`，使用该显示器的局部像素；逻辑画布等于“页 + 显示器布局”。跨屏笔画在提交时按边界切开，分别写进两个画布。

**优点**
- 与 UInk 每显示器一个 canvas、显示器消失后隐藏该画布、分辨率变化时只缩放该画布（局部坐标乘比例）、位置变化时只改视图偏移这几条需求自然对应。
- 每个目标只画自己的画布，不会出现跨目标的 alpha 叠加。
- 每段可以使用本显示器的 DIP 换算宽度。
- `HistoryCanvasIdentity` 和 `InkHistoryRasterKey` 已带设备维度。

**缺点**
- `CanvasPageRuntimeState.history` 与 `RenderItemState.strokeIndex` 只对应单画布，需要改成页级历史（项带 `(device, strokeIndex)`）或每设备一份历史加页级 journal。撤回顺序必须是全局的（逻辑画布只有一个）。
- 识别候选的回找（`LastVisibleItem` 前驱链）、条件原稿、Clear、冷读、导出、`ActiveCanvas()` 等 183 处 `kDefaultDeviceKey` 都要逐处判断。
- **白板平移**与“每显示器一个画布”有冲突：平移后，A 屏画布里的笔迹按理应移到 B 屏显示。除非白板每屏视口独立平移，否则“画布 = 显示器”的划分在白板上不成立（见 §8.5 待决问题 1）。

### 8.4 方案 C：混合（内存用方案 A，存储边界用方案 B）

内存中只有一个逻辑画布，每笔额外带“所属显示器”标签（不改坐标）。UInk 写出时按标签拆成多个 canvas，读入时按当前布局平移或缩放后合并。显示器缺失时，该组笔迹仍在内存中但不在任何目标上显示，清空时一并清掉。

**优点**
- 历史与识别模型基本不变。
- 存储形态满足需求 5。
- 白板可以继续保持一个世界。

**缺点**
- 拓扑或分辨率变化时，要在单画布里对一部分笔迹做变换，并重建足迹与缓存。
- 跨屏“两段 + 一起撤回”仍然需要 §6 的 (a)、(b) 或 (c) 之一。
- 重叠绘制和 alpha 问题与方案 A 相同。可以对每笔按所属显示器裁剪绘制（`PlanStoredStrokeRasterRanges` 与 `StoredStrokeRasterTarget` 已支持区域），但这会改变“同一画布在所有视图中显示相同”的不变量。

### 8.5 各方案都要解决的共同项

1. **renderer 的每目标资源组**：backbuffer、L2（含环形原点）、L1、L0、激光层、形状临时层要按目标分组，绘制循环逐目标准备与提交。现在的 `RebindRenderer` 会整组重建，不能用于逐帧切换。
2. **会话容器**：`PresentationSessions` 需要从“active + retiring”扩展为每个环境一组目标；`EnvironmentTargetTable` 需要支持多个目标（按显示器）；T0–T5 切换事务需要按组执行。
3. **活动笔画跨目标显示**：L0/L1 目前是单目标的客户区坐标。跨屏时活动笔需要按逻辑坐标同时画进两个目标的 L0/L1（或只画到所在目标），抬笔时再按需求拆分。
4. **帧节拍**：多台显示器刷新率不同、DWM 相位各异（现在副屏不采样 DWM 时序）。需要决定由哪个目标驱动，或者逐目标排程。
5. **DPI 来源统一**：笔宽上下文、模型 `dpiScale`（启动时固定）、速度橡皮／识别标尺这三路，在多屏下要明确各自按 Down 所在显示器、按逻辑画布，还是按全局取值。

### 8.6 待用户或规划裁定的问题

1. **白板多屏**：所有显示器是共用一个世界、一起平移（D14 的写法），还是每屏独立画布、独立平移？前者与“UInk 每显示器一个 canvas”难以对应。
2. **混合 DPI 下的跨屏笔画宽度**：进入另一台显示器后，是保持 Down 时的像素宽度（视觉上 DIP 宽度改变），还是在边界处切换为该屏的 DIP 宽度（像素宽度跳变）？
3. **跨屏两段的撤回组**：在 journal 层做多项操作（方案 a），还是在内存中保持一笔、只在存储层拆分（方案 b）？后者与“落笔后即存为两段”的字面要求是否相符？
4. **形状纠正跨屏**：识别组上下文要求同一显示器（`ResolveRecognitionGroupContext`），跨屏的多笔组会退回非物理标尺。需求写的“不影响纠正”是否接受这种降级？

---

## Caveats / Not Found

- 没有细查 `Draw3.HiddenWindowTest.cpp`（9k 行）与 `TP` 内部的每会话字段；呈现器内部细节以 `.cppm` 接口与 S2/S3 设计为准。
- 没有核实进程的 DPI 感知级别（PMv2 下虚拟桌面坐标是物理像素，方案 A 与 C 依赖这一点），由显示器几何调查覆盖。
- 输入侧（`WM_POINTER` capture 期间越界坐标、RTS 多窗口）只引用了 S2 §2.4 与 `BindExternalWindow`，由指针输入调查覆盖。
- UInk Device 与 Canvas 字段的写法只引用了 spec（`uink-storage.md:28-35`），由 UInk 调查覆盖。
- 行号基于 `5915f63d5`；DC 文件很大，开工前按当时代码复核。
