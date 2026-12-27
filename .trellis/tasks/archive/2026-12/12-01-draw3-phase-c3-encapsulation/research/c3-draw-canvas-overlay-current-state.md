# Research: C3 绘制／画布／叠加物／呈现端／产品边界现状

- **Query**：为 C3 封装摸清 Draw3 的画布＋视口数据模型、三工作区绘制分叉、叠加物、呈现端接口、产品 API 边界与可用回归门禁
- **Scope**：internal（只读）
- **基线**：`refactoring/draw` HEAD `f2d19371`
- **Date**：2026-12-01
- 路径前缀：`D3/` = `Inkeys/Inkeys/Drawing/Draw3/`；`DC` = `D3/Draw3.DrawingController.cpp`（34525 行）。行号仅供定位。
- 口径：A–F 节为**代码事实**；最后一节「对 C3 的启示」为**建议**。

---

## 0. 先给结论（事实摘要）

1. 三个工作区在 `DrawingController::Run()` 里共用**一套**活动文档引用（成员 `document_` + `currentPageIndex_` + Run 局部 `pageRuntimeStates`），通过整槽 swap 切换；非活动的桌面槽、白板槽、PPT 停放槽都是 `Run()` 的**栈上局部变量**，外部拿不到。
2. 内容／历史身份 = 每次 `Run()` 新生成的 workspace GUID + 页 GUID + `DeviceKey`；`DeviceKey` 在全部生产路径恒为 `kDefaultDeviceKey`(0)。没有 HWND／HMONITOR 进入内容或历史身份，但「一控制器 = 一 HWND = 一 renderer = 一活动文档」是结构性绑定。
3. 绘制／合成／呈现路径本身**几乎不按工作区分叉**：`CompositeFinalRegions` 与帧尾 `composeFrame` 不看 workspace；按工作区的判断集中在持久化、恢复、场景切换和输入准入。与渲染直接相关的工作区判断只有 5 处左右（见 B 节）。
4. 叠加物（光标、激光笔尖、调试标记）已经在帧内以 `FrameOverlayItem{bounds, redraw}` 逐项登记，但只是 `Run()` 内的局部数据和硬编码的绘制顺序，**没有对外类型或接口**；全部画进 backbuffer，不进 L0/L1/L2、热前像、概览或历史。激光笔尖与激光主体在代码里已经是两份独立数据。
5. 呈现端接口只有「把已合成好的 backbuffer 按脏矩形提交」：`TransparentPresentationController::Present(dirtyRects, presentFull, contentRevision, scroll, diagnostics)`。DComp/Win7Dwm 下 renderer 的 backbuffer **就是**交换链 buffer 0，呈现端没有叠加物或多表面的概念。

---

## A. 画布与视口的数据模型

### A.1 文档类型（`D3/Draw3.InkDocument.cppm`）

| 类型 | 位置 | 内容 |
|---|---|---|
| `InkGuid` | :19 | 16 字节页面／工作区身份 |
| `DeviceKey` | :37–48 | `uint64` 值；注释「只标识设备画布，不暴露平台显示器句柄语义」；`kDefaultDeviceKey{0}` :50 |
| `InkViewport` | :53–58 | `{x, y, scale}`；`SetViewport` 只接受固定 1× 缩放（:127–128） |
| `InkCanvas` | :122–148 | **同时持有** `device_`、`viewport_`、`strokes_`（即需求文档说的「合并持有设备键、视口和笔迹」）；构造函数私有，只能由 `InkPage` 创建 |
| `InkPage` | :150–165 | 页 GUID + `vector<InkCanvas>`，`FindCanvas(DeviceKey)` / `GetOrCreateCanvas` |
| `InkCanvasCollection` | :167–188 | workspace GUID + 页序列；`TakePages()` 注释「Presentation 拓扑迁移时取走整组页面」 |

`DeviceKey` 的实际取值：全仓 `DeviceKey(` 构造只出现在定义与 `DC:6368` 一个局部字段；`kDefaultDeviceKey` 在 DC 中出现 186 次（helper 17／测试 111／类与 Run 58）。`currentRasterKey()`（DC:23703–23711）也硬编码 `kDefaultDeviceKey`、`scale=1.0f`。→ **事实上每页只有一张 canvas**。

### A.2 历史与 GPU 缓存身份

- CPU 历史：`CanvasRuntimeHistory`（`D3/Draw3.InkHistory.cppm:220–276`）不含任何设备／窗口字段，按 `RenderItemId` 管理可见性、redo、空间索引、`ContentStamp`。
- 每页运行态：`CanvasPageRuntimeState`（DC:527–549），含 `history`、`operations`、`rasterState`、`before/afterStates`、`undoFloor`、Clear 撤回分支等。
- GPU 侧身份：`HistoryCanvasIdentity{pageGuid, device}`（`D3/Draw3.InkHistoryGpu.cppm:26–37`）、`InkHistoryRasterKey{device, scale, targetFormat, pipelineGeneration}`（:40–54，注释「viewport 平移不进入 key」）。热前像请求 `HotPreimageCaptureRequest`（:85–94）、概览请求 `PageOverviewRequest`（:217–228）都以 `HistoryCanvasIdentity` 为键。
- `InkHistoryGpuCache historyGpuCache` 是 `Run()` 局部（DC:23735），三个工作区共用同一个实例，按页 GUID 区分。
- 平移滚动锚 `PanPresentIdentity`（DC:~2148–2158）= 交换链指针 + 表面代次 + 输出目标／版本 + workspace GUID + 页 GUID + raster key + scene + 显示代次 + DPI。这是**呈现**身份，不是内容身份。
- 检索结果：`DC`、`DesktopInkSnapshots.cpp`、`PagedInkStore.cpp`、`InkHistory*.cpp`、`WindowControl.cpp` 中 `HMONITOR|MonitorFrom` 计数均为 0；DC 中 `HWND` 在 22571 行以后不出现。

### A.3 三个工作区如何表示「当前画布＋视口＋页＋撤销历史」

`DrawingDocumentSlot`（DC:1023–1036）：`optional<InkCanvasCollection> document`、`vector<CanvasPageRuntimeState> pageRuntimeStates`、`retainedSlides`、`currentPageIndex`、`presentationTarget`、`presentationPages`、`presentationStore*`、`persistenceInitialized`、`loadPending`、`slotGeneration` 等。

`Run()` 开头（DC:23156–23263）：

| 对象 | 行 | 说明 |
|---|---|---|
| `activeWorkspace` | 23156 | 初值 Desktop |
| `document_.emplace(workspaceGuid)` | 23158–23168 | 成员；**始终是活动工作区的文档** |
| `pageRuntimeStates` | 23181 | Run 局部，活动文档的每页运行态 |
| `desktopSlot` / `whiteboardSlot` | 23191–23192 | 停放槽（Run 局部） |
| 白板专属：`whiteboardThemes`、`whiteboardPages`、`whiteboardViewports`（会话内视口记忆）、`whiteboardStore` 等 | 23193–23222 | 白板页主题、修订、读写状态 |
| 桌面专属：`desktopJournal`、`desktopJournalStore` | 23225–23240 | C1.6b 活动区间文件 |
| PPT：`isolatedPresentationSlot`、`presentationSlots`（`map<PresentationLaneKey, DrawingDocumentSlot>`）、`activePresentation*` 一组 | 23243–23258 | 每个文稿 lane 一个停放槽 |
| `activeDocumentSlot`（`ActivePresentationSlotRefs`） | 23259–23263 | 把成员 `document_`／`currentPageIndex_` 与上述局部变量打包成一组引用 |

- **视口**：存于 `InkCanvas::viewport_`（每页一份）。白板另有 `whiteboardViewports` 会话表（`rememberWhiteboardViewport` DC:23398–23404）。平移准入只在白板：`WindowController::SetCanvasPanWorkspace(whiteboard)`（`D3/Draw3.WindowControl.cpp:1855`，由 DC:23375 调用）、`Bridge::MoveModePansCanvas`（`D3/Draw3.Bridge.h:199–203`）。桌面／PPT 视口事实上保持 (0,0)。
- **页**：桌面单页（Clear 换区间）；白板多页 + `PagedInkStore`；PPT 每张幻灯片一页，`presentationPages` 与页序 lane／StableSlideId lane 两种绑定（`Bridge::SlideBindingMode`）。

### A.4 活动文档槽切换与 PPT CPU 槽驱逐

- 槽交换：`SwapActiveDocumentSlot`（DC:1130 起）逐字段 `swap`；`parkedActiveSlot()`（DC:27847–27857）按 `activeWorkspace` 返回桌面／白板／PPT lane／隔离槽。
- `SetWorkspace` 命令（DC:30411–30476）：校验目标 → `rememberWhiteboardViewport` → `saveActivePresentation` → `createBlankSlot(destination)`（白板还要 `startWhiteboardPagedStore`）→ 停导航、取消白板读 → `swapActiveDocument(*source); swapActiveDocument(*destination);`（30458–30459）→ 若离开 PPT 则 `EvictPresentationCpuSlot(*source)`（30460）→ `restoreSwitchedDocument()` → `stageWorkspaceReady()`。
- PPT 目标命令（约 DC:30280–30393）：同 lane 翻页／换 lane 走 `SwitchPresentationCpuSlot`（DC:1285 一带的 helper），失败分 `ProtectedConflict` 与重试。
- 驱逐条件：`CanEvictPresentationCpuSlot`（DC:1044–1064）要求已初始化持久化、无 pending 写、确认修订与修订一致、无历史分支（`HasPresentationHistoryBranch` DC:1038–1042：clear redo／undo 延续、redo 项、形状编辑）、无区间加载；`EvictPresentationCpuSlot`（DC:1066–1087）在 `ScopedPagedInkEviction` 下清槽，页序 lane 保留拓扑。回执重试 `RetryPresentationEvictions`（DC:1097–1107）。白板单页驱逐 `EvictWhiteboardPage`（DC:859 起）。
- GPU 侧换页：`resetGpuForPageSwitch`（DC:27859 起）不判断工作区；`restoreSwitchedDocument`（DC:29747 起）是换页／换工作区／恢复的统一安装入口。

---

## B. 绘制调用路径与工作区分叉

### B.1 文件结构（量级）

| 区段 | 行范围 | 内容 |
|---|---|---|
| 匿名命名空间 helper | 87–~9300 | 槽、驱逐、PPT lane、激光、脏区、平移规划等自由函数；`#include "Draw3.ShapeRuntime.inl"` @4082 |
| 生产探针／测试 | ~9312–22570 | 约 30 个 `Run*Probe/Test`；`#include` `PresentationStorageTests.inl`@14973、`ShapeRuntimeTests.inl`@15315、`PanScrollTests.inl`@16512、`PanHistoryTests.inl`@16513 |
| 类成员 | 22571–23133 | 构造、Set/Get、`CompositeLayersToBackBuffer`、`CompositeFinalRegions`、`DrawWhiteboardPatternUnder`、`PresentFrame`、`ClearCanvas`、`PresentFullCanvas`、`ProcessPendingResize` |
| `Run()` | 23134–~34500（约 1.14 万行） | 216 个 `auto x = [&]` lambda、7 处 `std::function`；`#include "Draw3.ShapeRuntimeActions.inl"` @29089 在 Run 体内；主帧循环 `while (true)` @31178 |

### B.2 合成与呈现主干（通用，无工作区判断）

- `CompositeFinalRegions`（DC:22884–22901）顺序：L2 拷入 backbuffer → 可选概览占位 → `ApplyActiveOperatorLayers`(L1/L0) → `DrawDebugPlateUnder` → `DrawWhiteboardPatternUnder`（under 混合）。
- 帧尾 `composeFrame`（DC:~33935–33995）：`CompositeFinalRegions`（滚动帧）或 `CompositeLayersToBackBuffer` → 清屏碎裂快照 → 激光粒子(UnderBody) → 点击光波 → 激光已烘颜色 + `DrawLaserStrokeLayers` → 粒子(OverBody) → 激光笔尖 → 光标 → 调试标记。随后 `SubmitWithScrollRetry` → `PresentFrame`。
- `PresentFrame`（DC:22933–23002）只调用 `presentation_.Present(...)` 并处理指标、Fatal 计数、`observer_.presented`。
- C2 的「画布＋视口」能力（瓦片就绪、概览占位、热前像、合成缓存、整数平移滚动 `PlanPanPresentation` DC:~2171–2203）都以 `document_->PageAt(currentPageIndex_)->FindCanvas(kDefaultDeviceKey)` 的视口与 `HistoryCanvasIdentity` 为输入，**不看工作区**。DC 中 `PageAt(currentPageIndex_)` 出现 42 次，是「当前画布」的事实取法（没有统一的 `currentCanvas()` 访问器；现有的只有 `currentPageHasContent` DC:23434、`currentPageRevision` DC:28328、`currentRasterKey` DC:23703）。

### B.3 `Workspace::` 分叉统计

DC 共 173 处 `Workspace::`：helper 19、测试 61、类与 Run 93。Run 内按用途粗分（逐行见 `grep -n "Workspace::"`）：

| 用途 | 代表位置 | 约数 |
|---|---|---|
| 持久化／自动保存／恢复（桌面区间、白板存储、PPT store、崩溃恢复） | 23460–23467, 28178–28620, 29615–29905, 30023, 30539–30746, 30865–30905 | ~55 |
| 场景切换命令（SetWorkspace、PPT 目标、白板主题／翻页命令守卫） | 23274–23333, 30316–30488, 30954 | ~25 |
| 输入准入（白板加载中、PPT 加载中拒绝新输入） | 26774, 30082, 32040 | ~4 |
| **与渲染／呈现直接相关** | 见下 | ~5 |

渲染相关的 5 处：

1. 白板图案门控 `syncWhiteboardPattern`（DC:23516–23535）→ `WhiteboardPatternDrawnByDraw3(activeWorkspace == Whiteboard)`；主题命令里同样判断（DC:30397–30405）。
2. 平移准入 `window_.SetCanvasPanWorkspace(...)`（DC:23375）。
3. 白板视口外发 `publishWhiteboardViewport`（DC:26847–26872，只在白板工作区发布给 Freeze）。
4. 选择态输出目标 `Bridge::SelectionUsesAuxiliaryOutput(selectionMode, activeWorkspace, ...)`（DC:31190–31208）：桌面／PPT 选择态切到辅助 ULW 输出，白板选择态仍输出主画布（可平移）。
5. 设备性能计帧排除 `computerSelection`（DC:34317），只影响统计。

（`Bridge.h:192–216` 的 `SelectionUsesAuxiliaryOutput`、`MoveModePansCanvas`、`PresentationInputSuppressed` 是这些判断的纯函数来源。）

### B.4 统一成本判断（事实层面）

- 「画布＋视口」绘制调用在合成层已经是一条路径；三工作区的差异不在 draw call 上，而在**谁是当前文档**（槽交换）和**背景／平移／选择输出**三个开关。
- 成本主要不在 draw call 合并，而在「当前画布」的取法散落（42 处 `PageAt(currentPageIndex_)`、58 处 `kDefaultDeviceKey`）以及这些读取都是 Run 内 lambda 对局部变量的闭包捕获。

---

## C. 叠加物现状

### C.1 帧内登记结构

- `struct FrameOverlayItem { RECT bounds; bool redraw; }`（DC:8497–8501）。
- `CollectPanOverlayBounds(...)`（DC:8502–8524）把激光层、激光稳定范围、粒子、点击光波、激光笔尖、各光标、调试标记、调试板、清屏碎裂、L0/L1 内容范围并入 `nextAnchor.overlays`，供平移滚动时「旧位置平移后的矩形 + 新位置」重画（`PlanPanPresentation` DC:~2192–2193）。
- 帧内组装（DC:33682–33743）：`buildDrawingCursorVisuals()`（定义 DC:27154 起）产出 `currentCursorVisuals` 与 `laserTipVisuals`；`laserTipOverlay`（:33691）、`cursorOverlays`（容器声明 DC:31174，:33709–33730 逐个填充）、`debugMarkerOverlay`（:33732–33742）。
- 收敛循环 `includeOverlay`（DC:33820–33845）：与帧脏区相交但未标记重画的叠加物，把其范围并入脏区并标记 redraw，循环直到稳定；`invalidFrameRegion`（>16 或重叠）时整体外接并全部重画（:33865–33881）。
- C1 PRD 里提到的「全部光标并成一个 `cursorVisualBounds`」在当前代码中**已不存在**（检索 0 命中），已改为逐光标 `FrameOverlayItem`。

### C.2 各叠加物明细

| 叠加物 | 数据来源 | 范围计算 | 绘制时机（composeFrame 内） | 进 L0/L1/L2／热前像／概览／历史？ |
|---|---|---|---|---|
| 绘制光标（笔/鼠标/橡皮/触摸软硬笔） | `DrawingCursorVisual{visible,x,y,appearance}`（`D3/Draw3.PenCursor.cppm:116–122`，注释「不进入 L0/L1/L2 的持久状态」） | `DrawingCursorVisualBounds`（`D3/Draw3.PenCursor.cpp:670–696`，橡皮精灵按档留 AA 边距）；变化判定 `AreDrawingCursorVisualsEquivalent`（:698–705） | 激光笔尖之后：`renderer_.DrawTransientDrawingCursor`（实现 `D3/Draw3.RendererPrimitives.cpp:374`，画到当前绑定的 backbuffer RTV） | 否 |
| 橡皮光标精灵 | `EraserCursorAppearance`（`D3/Draw3.EraserCursor.h:14`）；跨档烘焙 `ResolveEraserCursorBakeShortSide`（:40）、`EnsureEraserCursorSprite`（Renderer.cppm:643） | 同上 | 同上 | 否 |
| 激光笔尖 | `laserTipVisuals`：主指针来自 pen/mouse 采样（DC:~27248–27258），触摸激光来自各 `RuntimeStroke::lastModelSnapshot`（DC:27322–27333） | `RectFromLaserDots`（DC:8526–8544） | 粒子 OverBody 之后、光标之前：`DrawLaserDots` | 否 |
| 激光主体（留存／淡出／溶解） | `laserStrokeLayers`（`LaserStrokeLayer` DC:7452–7464）、`laserStableBounds`、生命周期 `LaserTrailPhase{Inactive,Active,Hold,Fade,Dissolve}`（`D3/Draw3.InkPrediction.cppm:114`） | 各层 `bounds`、`addBakedLaserAnimationDirty` | 笔尖之前：`ResolveLaserCompositedColor` + `DrawLaserStrokeLayers` | 写入 renderer 自有的激光 coverage／已烘颜色纹理（`D3/Draw3.RendererLaser.cpp`），不进 L0/L1/L2 与页面历史；有独立的激光撤回 `UndoBakedLaserStroke`（DC:~7821） |
| 激光粒子、点击光波 | `renderer_.StepLaserParticles`、`laserClickWaves` | 粒子快照 `activeBounds` + 本帧批次 + 光波（DC:33662–33680） | 主体之前（UnderBody、光波）与之后（OverBody） | 否 |
| 清屏碎裂过渡 | `canvasClearCrumble*` | `canvasClearCrumbleBounds` | 合成后最先 `ResolveCanvasClearSnapshot` | 否 |
| 画布调试板 | `canvasDebugOverlay->PlateRect()` | 板矩形 | `CompositeFinalRegions` 内 `DrawDebugPlateUnder`（under，在墨迹之下） | 否 |
| 画布调试标记 | `canvasDebugOverlay->MarkerBounds()` | 常驻覆盖每个呈现帧（:33735–33741） | 最后：`drawCanvasDebugMarkers`（DC:24765） | 否 |

- 热前像来源是 L2：`InkHistoryGpuCache::CapturePreimage` 先 `NormalizeL2()` 再 `CopySubresourceRegion(... layerL2Texture ...)`（`D3/Draw3.InkHistoryGpu.cpp` 约 2099–2170）。概览由 `PageOverviewRequest{documentCanvas, history}` 从 CPU 文档重画。叠加物只写 backbuffer，所以都不进入这三者。
- **激光笔尖与激光内容可分**：笔尖是 `laserTipVisuals`（每帧由指针／接触重建），主体是 `laserStrokeLayers` + renderer coverage 纹理 + 生命周期状态；两者的范围（`currentLaserTipBounds` vs 层 bounds）、重画标志、绘制调用都是分开的。笔尖的 `redraw` 由 `drawingCursorRequested || laserTipBoundsChanged` 决定（DC:33691）。
- 选择态下 `buildDrawingCursorVisuals` 直接返回空（DC:27159–27170）。

### C.3 测试覆盖

- `D3/Draw3.PanScrollTests.inl:267–303` 直接构造 `FrameOverlayItem` 并调用 `CollectPanOverlayBounds`。
- `DC:11718–11725` 光标范围与判等。
- `RunCanvasDebugOverlayValidation`（`D3/Draw3.RendererDebugOverlay.cpp` 约 300–510，按 `CompositeLayersToBackBuffer` 相同顺序逐像素验证）。

---

## D. 呈现端

### D.1 名称澄清

`D3/Draw3.Presentation.h/.cpp` 是 **PowerPoint 放映**（描述符 JSON、`ResolvePresentationTarget`、slot 复用判断、`DCompRetirementSlot`），不是画面呈现。画面呈现是 `D3/Draw3.TransparentPresentation.cppm/.cpp`（4241 行）。

### D.2 `TransparentPresentationController` 接口（`D3/Draw3.TransparentPresentation.cppm`）

- 后端：`TransparentPresentMode{UlwDirtyRect, DirectCompositionVisualTree, DwmBlurBehind}`（:~28–33）；ULW 主窗自行承担选择态，不建辅助窗（`PresentModeUsesAuxiliarySelection`）。
- 输出目标：`TransparentOutputTarget{PrimaryDrawpad, SelectionUlw}`（:45–49），`SetOutputTarget`／`RequestedOutputTarget`（:227–228）。
- 初始化：`Initialize(HWND primaryWindow, HWND selectionWindow, graphics, renderer, w, h, callbacks, options)`（:222）。
- 呈现：`Present(span<RECT> dirtyRects, bool presentFull, contentRevision, DCompScrollRect*, DCompPresentDiagnostics*)`（:238）；注释「交换链脏矩形必须覆盖本帧已合成的像素；超过 16 个时调用方须已合成外接矩形」。`CanPresentScroll`／`ScrollReceipt`（:241–242）。
- 其余：帧延迟（`PrepareFrameLatency`、`ConsumePresentLatencyWait`）、ULW 读回节流（`BeginUlwFrame`、`ServiceUlwBeforeFrameWait`、`DiscardUlwAccumulated`、`CompleteUlwBeforeIdle`）、恢复（`MarkRuntimeFailure`、`RecoveryPending`、`RecoverFromRuntimeFailure`）、`ConfirmShownFrame(target, outputRevision, contentRevision)`（:281）、`SwapChain()`（:293，ULW 返回空）。
- renderer 与交换链耦合：`InkRenderer::CreateSizeDependentResources`（`D3/Draw3.Renderer.cpp:973–993`）在有交换链时 `backBufferTexture = swapChain->GetBuffer(0)`，无交换链（ULW、无窗口测试）时建离屏纹理；`ProcessPendingResize` 先 `renderer_.Resize(presentation_.SwapChain(), ...)` 再 `presentation_.Resize`（DC:23110–23118）。
- **接口形状**：控制器把一切（墨迹、底纹、叠加物）合成进 `renderer_.backBufferTexture`，呈现端只拿脏矩形与滚动参数提交。呈现端无「叠加物」「多表面」「多视觉层」概念。

### D.3 `WindowController`（`D3/Draw3.WindowControl.cppm:161` 起）

单个外部 HWND（`AttachExternal(HWND, callbacks)` :166），同时承担：窗口消息与输入启动（RTS/WM_POINTER/鼠标/触控板）、尺寸提交、画布命令队列（`TryDequeueCanvasCommand`、`EnqueueCanvasCommand`）、工具与选择态、光标样本 mailbox（`ReadPenCursorSample`/`ReadMouseCursorSample`）、橡皮设置、平移准入、退出请求等。

### D.4 白板背景（点阵／网格）

- 归属开关：`kWhiteboardPatternOwner = Freeze`（`D3/Draw3.WhiteboardModel.h:22–26`），门控 `WhiteboardPatternDrawnByDraw3`／`ByFreeze`（:29–39）。
- Freeze 路径：绘制线程 `publishWhiteboardViewport` → `observer_.whiteboardViewportChanged` → Host → `IdtMain.cpp:4267` 回调 → `Inkeys::UI::Whiteboard::PublishCanvasViewport`（`Inkeys/Inkeys/UI/Whiteboard/Whiteboard.cppm:158–160`）→ seqlock `ViewportChannel`（`UI/Whiteboard/Whiteboard.PatternFollow.h:24` 起）→ Freeze 窗口（`WindowRole::Freeze`，`IdtMain.cpp:4051`）在 UI3 渲染线程重画相位。
- Draw3 后备路径：`syncWhiteboardPattern`（DC:23516–23535，注释写明默认 Freeze 下此路径恒惰性）→ `DrawWhiteboardPatternUnder`（DC:22903–22931）→ `InkRenderer::DrawWhiteboardPatternUnder`（`D3/Draw3.RendererPattern.cpp:62`），几何在 `D3/Draw3.WhiteboardPattern.h`（`ResolveWhiteboardPatternForFrame` :82，桌面/PPT 恒不启用以保 `SelectionUlw` 零 alpha）。
- 平移影响：`PlanPanPresentation` 遇到 `whiteboardPatternActive` 直接返回 `Full`（DC:2180），即 Draw3 后备纹理开启时整数平移退回整帧。

### D.5 产品窗口角色

`IdtMain.cpp:1458`：`MagnifierHost, Freeze, DrawpadPresentation, Drawpad`；形状编辑控件在 UI3 的 `SelectionOverlay` 窗口（`Inkeys/Inkeys/UI/SelectionOverlay/SelectionOverlay.cpp:85` 取 `WindowRole::SelectionOverlay`），从全局 `ProductShapeUiSnapshot()` 读编辑框、手柄与 `canvasOriginX/Y`（`D3/Draw3.ShapeInteraction.h:22–37`）。

---

## E. 产品边界

### E.1 `Draw3.Product.h` 自由函数与外部使用

单例：`Product.cpp:13` `Host productHost;`、`:14` `productMutex`、`:18` 全局 `shapeUiSnapshot`、`:20` `shapeUiRefresh`；`ProductHost()` :66。

| 函数 | 外部调用方（不含 Draw3 自身） |
|---|---|
| `StartProduct` / `StopProduct` | `IdtMain.cpp`（2 / 9） |
| `ProductHost()` | 70 处，见 E.2 |
| `ProductRuntimeSnapshot` / `ProductRunning` | 40 / 21 处（IdtState、Bar、Setting 等） |
| `PublishProductState` | `IdtMain.cpp`、`IdtState.cpp` |
| `PublishProductWorkspace` / `SetProductWorkspaceTransitionPending` | `IdtState.cpp`（5 / 2） |
| `PublishProductPresentationTarget` / `ClearProductPresentationTarget` | `IdtState.cpp`（1 / 2） |
| `PublishProductPresentationUiReady` / `SetProductPresentationInputSuspended` | `IdtPlug-in.cpp`（1 / 2） |
| `PublishProductCommand` | `IdtState.cpp`、`UI/Bar/Bar.Button.cpp`、`Bar.EraserAttribute.cpp`(+Test) |
| `RequestWhiteboardTheme` | `IdtMain.cpp`、`IdtState.cpp/.h` |
| `NotifyProductWorkspaceProgress` | `IdtState.cpp`(7)、`UI/Whiteboard/Whiteboard.cpp`(4) |
| `RetryProductCanvasRecovery` | `IdtPlug-in.cpp`、`UI/Setting/Setting.cpp` |
| `SetProductActivationAllowed` | `IdtState.cpp` |
| `ProductFirstFrameReady`、`InjectProductDebugFatal`、`ProductHapticContext`、`PublishProductHapticClick`、`CancelInkRecoveryPrompts` | 各 1–6 处 |
| `DrawpadMsgCallback` | `IdtMain.cpp`（Window Service 的 Drawpad WndProc） |
| **未被外部使用**：`WaitForProductContentRevision`、`ForwardProductMessage`、`PublishProductPage` | — |

形状回调（`Draw3.ShapeInteraction.h:167–175`）：`ProductShapeUiSnapshot`（Bar.Interaction/RenderLoop/Scene/ShapeEditor、SelectionOverlay 共 12 处）、`PublishShapeUiAction`（Bar.ShapeEditor）、`RequestShapeEditorFocusLoss`（IdtPlug-in 3、SelectionOverlay 1）、`SetShapeUiRefreshCallback`、`ShapeToolEntryEpoch`（IdtState 5，函数内 static）、`ShapeFocusLayerEnabled`（全局 atomic，DC:33186 与 `ShapeRuntimeActions.inl:472` 读取）。

### E.2 经 `ProductHost()` 直接调用的 `Host` 成员

`ProductBridge().Snapshot`（26）/`.PublishState`（1）；`SetPalmEraserOptions`、`SetMultiTouchToolOptions`、`SetLiveTaperOptions`、`SetLaserOptions`、`SetInterruptedStrokeReconnect*`、`SetHapticPreferences`、`SetDevicePerformanceRecording`、`SetCanvasPanInertiaOptions`、`SetCanvasDebugOptions`、`EraserDisplayScaleSnapshot`（各 2）；`SetUlwMultiStepCommitEnabled`、`SetGeneralDrawingOptions`、`SetEraserDevelopmentOptions`、`RuntimeSnapshot`、`Running`、`RequestShownFrame`、`IsAcceptedStrokeCurrent`、`EraserDevelopmentOptions`、`DevicePerformanceSnapshot`、`ClearDevicePerformance`、`CanvasInformation`、`CanvasFallbackReport`、`AcknowledgeAuxiliarySurfaceHidden`（各 1）。

`Inkeys/Inkeys/UI/Ppt/*` 只引用 `CanvasRecoveryState` 与 `Bridge`（`Ppt.Recovery.h`）；`Inkeys/Inkeys/Window/*` 只用 `DiagnosticOutput`；PPT 业务（`Business/PptSession.cpp`）只用 `Presentation.h` 的描述符解析。

### E.3 四种「完成」状态在现有代码中的落点

| 状态 | 现有机制 |
|---|---|
| 状态已发布 | `Bridge::StateBridge::PublishState`（`Bridge.h:305`），`ProductState::revision`；`HostRuntimeSnapshot::appliedProductRevision` 表示控制器已应用到哪个修订 |
| 命令已受理 | `Bridge::CommandResult{Accepted, Unsupported, QueueFull, NotRunning}`（`Bridge.h:235–241`），只表示入队 |
| 内容已应用 | `observer_.commandProcessed`（DrawingController.cppm:105）、`contentRevision`、`WaitForProductContentRevision/RuntimeRevision`；PPT 有 `presentationReady`（控制器提交首帧后）与 `presentationUiReady`（UI 侧）两份身份（`Host.h:~467–469`） |
| 已确认上屏 | `ShownFrameKey`／`ShownFrameRequest`（`Host.h:248–269`）→ `Host::RequestShownFrame`（`Host.cpp:4189`）→ 绘制线程 `presentation.ConfirmShownFrame`（`Host.cpp:3153`）；`presentedContentRevision`（`Host.cpp:1440, 2058`）。外部唯一使用方 `IdtState.cpp:1066–1130` |

### E.4 单例假设分布

- `Product.cpp:13–20`：唯一 `Host`、全局形状快照与刷新回调。
- **控制器内部直接写全局**：`ShapeRuntime.inl:148` `PublishShapeUiSnapshot(...)`、DC:23173 退出时清空 → DrawingController 实例不是自包含的。
- `ShapeToolEntryEpoch`、`ShapeFocusLayerEnabled`、`ShapePreviewMetrics`（`ShapeInteraction.h:21, 126, 132`）为函数内 static。
- `Inkeys::Fatal::*` 槽位（DC 中 17 处，`FailureSlot::Draw3Present`、`Slot::Draw3Loop`）。
- `GetDCompRetirementSlot()`（`Presentation.h:37`）进程级。
- DC 内若干 `static thread_local`／`static std::atomic` 诊断去重（如 :22923、:33876）。
- Host 自身组合：`Host::Impl` 持有 `WindowController window`（Host.cpp:1230）、`InkRenderer renderer`（:1340）、`TransparentPresentationController presentation`（:1341）、`unique_ptr<DrawingController> drawing`（:1347）；创建于 :3508，`drawing->Run()` 于 :3595。一个 Host = 一个 Drawpad HWND + 一个辅助呈现 HWND。

---

## F. 可作回归门禁的无界面测试

调用方式：产品自检 `Inkeys.exe <参数>`（`IdtMain.cpp:1873–2335`，全等匹配，注意参数不得带尾随空格，见记忆 `inkeys-selftest-launch-pitfall`）；无窗口单测 `InkeysHeadlessTests.exe [--xxx-only] --no-window`（入口 `InkeysHeadlessTests/animation_tests.cpp:1721`）。

| 覆盖面 | 参数 | 实现 |
|---|---|---|
| 产品 Host 全链（隐藏 HWND，DComp 与 ULW 两轮，含工作区、选择态输出、光标） | `--draw3-hidden-test`；橡皮子集 `--draw3-eraser-hidden-test`；形状焦点 `--draw3-shape-focus-hidden-test` | `RunHiddenWindowIntegrationTest`（`D3/Draw3.HiddenWindowTest.cpp:5598`，`RunMode` :1364） |
| 平移滚动＋叠加物范围 | `--draw3-pan-scroll-test`、`--draw3-pan-scroll-swapchain-test`、`--draw3-pan-shift-test` | `PanScrollTests.inl`、`RunPanShiftTest` DC:16516 |
| 热前像／合成缓存／概览／瓦片就绪 | `--draw3-history-raster-test`、`--draw3-page-overview-test`、`--draw3-tile-readiness-test`、`--draw3-cold-flip-benchmark` | DC:15477、15795、16101、17985 |
| 槽切换与 PPT CPU 槽 | `--draw3-parked-desktop-exit-test`、`--draw3-parked-ppt-retained-test`、`--draw3-loaded-retained-install-test`、`--draw3-pending-topology-load-test`、`--draw3-fallback-stable-controller-test`、`--draw3-fallback-stable-lane-test`、`--draw3-ppt-current-load-retry-test`、`--draw3-ppt-completion-delivery-test` | `PresentationStorageTests.inl`、DC:22026 |
| 白板存储／主题 | `--draw3-whiteboard-storage-test` | DC:18209 |
| 命令屏障／内容证明 | `--draw3-control-fence-test` | `RunDraw3ControlFenceProductionProbe` |
| 形状文档与历史 | `--draw3-shape-core-test`（含 `RunShapeDocumentProductionTest`）、`--draw3-shape-renderer-test` | DC:15317 |
| 叠加物像素：调试板、白板纹理、激光资源、辅助呈现读回 | `--draw3-canvas-debug-test`、`--draw3-whiteboard-pattern-test`、`--draw3-laser-resources-test`、`--draw3-auxiliary-resource-lifecycle-test`、`--draw3-renderer-pixel-test` | `RendererDebugOverlay.cpp`、`RendererPattern.cpp` 等 |
| 呈现端 | `--draw3-ulw-pipeline-test`、`--draw3-ulw-copy-benchmark` | `TransparentPresentation.cpp` |
| 无窗口纯逻辑 | `--draw3-dirty-region-only`、`--canvas-debug-only`、`--canvas-pan-only`、`--ulw-readback-pacing-only`、`--composition-clock-only`、`--palm-eraser-only` | `InkeysHeadlessTests/draw3_dirty_region_tests.cpp:469` 等 |

规范中常用的组合：完整 `InkeysRepo.sln Debug|ARM64` 构建后 `InkeysHeadlessTests.exe --no-window` + `Inkeys.exe --draw3-hidden-test`（`.trellis/spec/native-desktop/draw3-integration.md:301, 368, 426`）。

### Related Specs

- `.trellis/spec/native-desktop/draw3-integration.md` — 产品接入、PPT 槽、滚动呈现（:813）、各阶段门禁命令
- `.trellis/spec/native/runtime-and-rendering.md` — 画布层与白板纹理归属（:733）
- `.trellis/spec/native-desktop/whiteboard.md:201–219` — `kWhiteboardPatternOwner` 约束（两值都须可编译）
- `.trellis/spec/native-desktop/draw3-cursors.md` — 光标规则
- `.trellis/spec/native-desktop/canvas-pan.md`、`memory-resource-lifecycle.md` — 平移与资源释放

---

## 对 C3 封装的启示（**以下为建议，非代码事实**）

### 低成本可抽出的边界

1. **叠加物清单**：`FrameOverlayItem`、`CollectPanOverlayBounds`、`RectFromLaserDots`、`DrawingCursorVisualBounds` 已是自由函数／值类型，测试也已直接调用。可以把「本帧叠加物 = {种类, bounds, redraw, 绘制入口}」定为一个值类型列表，由 `composeFrame` 按现有顺序遍历绘制，行为不变；呈现端拿到同一份列表后，backbuffer 后端照旧，第三步的独立表面后端改为只更新表面。激光笔尖与主体本来就分开，列表里只放笔尖，主体留在墨迹侧，符合「不改变激光可见性／清除语义」。
2. **当前画布视图**：每帧在一处求出 `{workspaceGuid, pageGuid, DeviceKey, viewport, rasterKey, 背景种类, 可平移, 选择态输出}`，替换散落的 `PageAt(currentPageIndex_)->FindCanvas(kDefaultDeviceKey)`。工作区相关的 5 处渲染开关都能折成这份视图的属性，绘制主干不需要再问 workspace。
3. **内容身份对外**：`HistoryCanvasIdentity` 已不含 HWND；对外只需在快照／回调里同时给出 `{workspaceGuid, pageGuid, DeviceKey}`，新调用方即可不用 HWND 作身份。

### 高风险处

- `Run()` 约 1.14 万行、216 个按引用捕获的 lambda，槽、白板／桌面／PPT 状态都是 Run 栈局部。把槽或文档移出 Run（例如做成独立对象供第三步换窗口）会触及几乎全部持久化与恢复 lambda，C3 期间不宜做。
- 控制器直接写全局形状快照、Fatal 槽；renderer backbuffer 即交换链 buffer，一个 Host 一个 HWND。多实例或多视图会同时碰到这些点，C3 只宜在边界上加适配，不宜消除。
- 渲染主干改动必须同时守住 ULW 累计脏区、DComp 滚动回执、Win7Dwm 交接和辅助选择态输出；hidden test 的 DComp/ULW 两轮是主要证据。

### 建议的最小切分（2–4 个子阶段）

| 子阶段 | 内容 | 主要门禁 |
|---|---|---|
| C3a 叠加物描述与绘制入口 | 抽出叠加物列表值类型（光标、激光笔尖、调试标记；调试板、碎裂、粒子是否入列另定），`composeFrame` 改为遍历；呈现端接口增加「本帧叠加物」只读参数，backbuffer 后端忽略即可；不改顺序与像素 | `--draw3-pan-scroll-test`/`-swapchain-test`、`--draw3-canvas-debug-test`、`--draw3-hidden-test`、`--draw3-dirty-region-only` |
| C3b 画布视图统一 | 每帧一次求当前画布视图，替换渲染路径中的当前页／视口／raster key 取法与 5 处工作区渲染开关；不动槽交换 | `--draw3-history-raster-test`、`--draw3-page-overview-test`、`--draw3-tile-readiness-test`、`--draw3-pan-shift-test`、`--draw3-whiteboard-pattern-test`、`--draw3-hidden-test` |
| C3c 产品边界与身份 | 在 `HostRuntimeSnapshot`／观察回调中补内容身份；把「已发布／已受理／已应用／已上屏」四态写成边界契约（现有机制见 E.3）；保留 `Product.h`、`Bridge.h`、形状回调不变，只做薄适配 | PPT 系列自检、`--draw3-control-fence-test`、`--draw3-whiteboard-storage-test`、`--draw3-hidden-test` |
| （C3d 输入测量） | 需求第 3 节的输入封装，本调查未覆盖，需另做调查 | — |

---

## Caveats / Not Found

- 未逐行通读 `Run()`；B.3 的用途分类按行号与上下文抽样归纳，数量为约数。
- 未读 `TransparentPresentation.cpp` 三条后端的内部实现细节（DComp 视觉树、Win7Dwm 交接、ULW 读回）。D 节只描述对外接口。
- C1 PRD 记录的跨档烘焙尖峰、激光书写抽动仍是待测项，本调查未复现。
- 测试列表来自源码中的入口，**未在本次运行**；基线通过状态需另行实测（历史记录提到 hidden test 出现过既有的 0xE143001D，是否仍存在未核实）。
- 未检索 UI 分支代码；两分支合并后的状态以合并时重新调查为准。
