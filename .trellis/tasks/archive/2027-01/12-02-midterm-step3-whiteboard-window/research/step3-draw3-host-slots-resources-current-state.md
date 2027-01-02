# Research: 第3步——Draw3 Host／文档槽／环境资源与卸载现状

- **Query**：为中期第3步（独立全屏白板、与桌面／PPT 互斥、“能恢复才卸载”的非活动环境资源释放）摸清 Draw3 的 Host／控制器结构、文档槽、各环境 GPU 资源、CPU 笔迹卸载、白板呈现方式、视口与页身份恢复、换 HWND／第二控制器的接缝与阻碍、现有资源诊断。
- **Scope**：internal（只读，未运行构建或测试）
- **基线**：`refactoring/draw` HEAD `8bb70ad2`
- **Date**：2026-12-02
- 路径前缀：`D3/` = `Inkeys/Inkeys/Drawing/Draw3/`；`DC` = `D3/Draw3.DrawingController.cpp`（34607 行）；`TP` = `D3/Draw3.TransparentPresentation.cpp`；`IHG` = `D3/Draw3.InkHistoryGpu.cpp`。
- 口径：**事实**均带 `file:line` 锚点；标注 **〔推断〕** 的是由代码推出但未运行验证的结论。行号只供定位。
- 前序：C3 调查 `.trellis/tasks/archive/2026-12/12-01-draw3-phase-c3-encapsulation/research/c3-draw-canvas-overlay-current-state.md`（基线 `f2d19371`）。本文在其基础上更新到 `8bb70ad2` 并补足资源／卸载细节，不重复其叠加物与产品 API 部分。

---

## 0. 结论摘要（事实）

1. **一个产品 Host = 一个 Drawpad HWND + 一个辅助选择态 HWND + 一个 D3D 设备 + 一个 renderer + 一个 presenter + 一个 DrawingController。** 产品 Host 是进程单例（`D3/Draw3.Product.cpp:13`）。桌面、PPT、白板三个工作区**共用同一个 Drawpad HWND 与同一个交换链／DComp 视觉树／ULW 目标**，切工作区只在 `Run()` 内换文档槽。
2. **文档槽**：活动文档是成员 `document_`／`currentPageIndex_` 加 `Run()` 局部；停放槽 `desktopSlot`、`whiteboardSlot`、`isolatedPresentationSlot`、`presentationSlots`（按 PPT lane 的 map）**全部是 `Run()` 的栈局部变量**（`DC:23232–23300`）。`Run()` 跨 `DC:23175–34605`（约 1.14 万行，`auto x = [&]` lambda 211 个）。
3. **切工作区时释放的 GPU 资源只有两类**：热前像（undo 池页纹理）和合成缓存（合成池页纹理），经 `DiscardHotPreimages` / `DiscardCompositionCache` 直接清空页向量（`DC:28178–28186` → `IHG:2295–2302, 2687–2695`）。**L0/L1/L2、backbuffer、交换链、DComp 树、ULW staging/DIB、激光／清屏快照／形状层等尺寸相关纹理只被清空不被释放**（`DC:27943–27982`）。**低分辨率概览不随换工作区丢弃**，按页 GUID 键入、非当前画布按 LRU 保留到 16 MiB（`IHG:1753–1769`、`D3/Draw3.InkHistoryGpu.cppm:215`）。
4. **D3D 设备**由 Host 绘制线程创建一次（`D3/Draw3.Host.cpp:3374`），renderer 与 presenter 只借用；只有设备丢失恢复会重建（`TP:2568` 起）。
5. **CPU 卸载**：PPT 停放槽有整槽驱逐（检查持久化初始化、待写、确认修订、历史分支、区间加载、文件健康）；白板有**逐页**驱逐（只针对非当前页，不检查 redo／形状编辑等历史分支）；**桌面槽没有任何驱逐路径**。存储 `Save` 返回 `Accepted` 只表示入队，`pendingWrites`/`confirmedRevision` 才区分“已排队”和“已确认落盘”。
6. **白板呈现**：白板的底色与点阵／网格默认由独立 `Freeze` 窗口（UI3 D2D）绘制，Draw3 只在同一 Drawpad HWND 上画透明墨迹；视口经无锁通道从绘制线程发布给 Freeze。Draw3 后备路径（`kWhiteboardPatternOwner=Draw3`）在 backbuffer 做 under pass，此时平移规划因抗锯齿边缘可能变化而直接退回整帧（`DC:2181–2182`）。
7. **视口**：存在 `InkCanvas::viewport_` 中，随停放槽保留；白板额外有会话内 `WhiteboardViewportMemory`，仅在冷页重新装入时用于恢复（`DC:5768–5791, 5864`）。桌面／PPT 视口事实上恒为 (0,0)。
8. **资源计数／字节诊断**：`InkHistoryGpuCache::Residency()`（热前像／合成池页、槽、字节）和 `PageOverviewBytes()` 已存在，但生产中只在画布平移诊断开关打开时写日志（`DC:28941–28946, 29080–29087`）；`InkRenderer::QueryVideoMemoryUsageMiB()` 已实现但**无调用方**；没有按环境归属的资源计数，也没有 CPU 卸载／未卸载原因日志。

---

## 1. Host／控制器结构与文档槽

### 1.1 所有权链

| 层 | 位置 | 事实 |
|---|---|---|
| 产品单例 | `D3/Draw3.Product.cpp:13–21` | `Host productHost;`、`productMutex`、`productCallMutex`（递归，允许 SetWindowPos 重入）、全局 `shapeUiSnapshot` 与刷新回调 |
| 启动入口 | `D3/Draw3.Product.cpp:67–76` | `StartProduct(HWND drawpad, HWND drawpadPresentation, ...)` → `productHost.Start(...)`；`ProductHost()` `:66` |
| Host::Impl 成员 | `D3/Draw3.Host.cpp:1230, 1339–1347` | `WindowController window`、`GraphicsDeviceResources graphics`、`InkRenderer renderer`、`TransparentPresentationController presentation`、`unique_ptr<DrawingController> drawing` |
| 启动顺序（绘制线程） | `D3/Draw3.Host.cpp:3300`（`window.AttachExternal(hwnd)`）→ `:3374`（`InitializeGraphicsDevice`）→ `:3424`（`presentation.Initialize(windowHandle, presentationWindowHandle, graphics, renderer, w, h, ...)`）→ `:3537`（`make_unique<DrawingController>(input, window, renderer, ...)`）→ `:3624`（`drawing->Run()`） | |
| 控制器引用 | `D3/Draw3.DrawingController.cppm:176, 261–264, 293` | 构造时绑定 `input_`、`window_`、`renderer_`、`presentation_` 引用；`std::optional<InkCanvasCollection> document_` 是成员 |
| 产品调用方 | `Inkeys/IdtMain.cpp:1578, 1625` | 以 `WindowRole::Drawpad`、`WindowRole::DrawpadPresentation` 两个 HWND 启动；Win7Dwm→ULW 失败时重建窗口链再启动（`IdtMain.cpp:4345–4350` 注释与 `StartDraw3ProductWithFallback`） |

**一控制器 = 一 HWND = 一 renderer**：成立。`WindowController::AttachExternal` 只接受一个 HWND，且已有外部窗口时直接返回 false（`D3/Draw3.WindowControl.cpp` `AttachExternal` 开头 `if (externalWindow_.load(...)) return false;`；声明 `D3/Draw3.WindowControl.cppm:166–167`）。Attach 时会清空画布命令队列和 PPT/桌面 completion（“Host generation 之间不得继承”），即 Attach/Detach 属于一次 Host 代次。

### 1.2 `Run()` 内的槽与工作区状态（`DC`）

| 对象 | 行 | 内容 |
|---|---|---|
| `activeWorkspace` | 23197 | 初值 Desktop |
| `document_.emplace(workspaceGuid)` + 首页 | 23199–23208 | **每次 `Run()` 新生成 workspace GUID**；即 Host 重启 = 新文档会话 |
| `pageRuntimeStates` | 23222–23224 | 活动文档每页运行态（`CanvasPageRuntimeState`） |
| `desktopSlot`、`whiteboardSlot` | 23232–23233 | 停放槽 |
| 白板专属 | 23234–23263 | `whiteboardThemes`、`whiteboardPages`（`WhiteboardPageState`）、`whiteboardViewports`（会话视口记忆，23237）、`whiteboardLoading*`、`whiteboardStore`（`optional<PagedInkStore>`，23259） |
| 桌面专属 | 23262–23278 | `desktopJournal`（C1.6b 活动区间）、`desktopJournalStore` |
| PPT | 23284–23298 | `isolatedPresentationSlot`、`presentationSlots`（`map<PresentationLaneKey, DrawingDocumentSlot>`）、`activePresentation*` 一组 |
| `activeDocumentSlot` | 23300–23304 | `ActivePresentationSlotRefs`：把 `document_`/`currentPageIndex_` 与上述局部变量打包成引用 |
| `resolveCanvasFrameView` | 23307–23320 | C3b 的当前画布视图，每次按当前活动文档求值 |
| 预建白板槽与存储 | 27897–27898 | `Run()` 开始就 `createBlankSlot(whiteboardSlot, 1)` 并 `startWhiteboardPagedStore`；即使从未进入白板，白板槽（1 空页）与 `PagedInkStore` 已存在 |
| 桌面区间存储 | 27899–27924 | `whiteboardRoot` 非空时创建 `desktopJournalStore` |

`PagedInkStore` 构造即启动 worker 线程（`D3/Draw3.PagedInkStore.cpp:378`，`std::thread worker` `:1665`）。〔推断〕因此当前进程只要 Draw3 运行，白板存储 worker 就常驻，与是否打开白板无关。

### 1.3 槽类型与换槽

- `DrawingDocumentSlot`（`DC:1025–1038`）：`optional<InkCanvasCollection> document`、`pageRuntimeStates`、`retainedSlides`、`currentPageIndex`、`presentationTarget`、`presentationPages`、`presentationStore*`、`persistenceInitialized`、`emptyLaneVerified`、`loadPending`、`slotGeneration`。**只含 CPU 文档与运行态，不含任何 GPU 资源。**
- `SwapActiveDocumentSlot`（`DC:1131–1145`）逐字段 swap；`parkedActiveSlot()`（`DC:27931–27941`）按 `activeWorkspace` 返回桌面／白板／PPT lane／隔离槽。
- `SetWorkspace` 命令（`DC:30494–30552`）：校验目标 → `rememberWhiteboardViewport()`(30508) → `saveActivePresentation()` → `createBlankSlot(destination)`（白板另 `startWhiteboardPagedStore`）→ 离开白板时 `saveWhiteboard()`(30528) → `stopCanvasNavigation`、`cancelWhiteboardReads` → `swapActiveDocument(*source); swapActiveDocument(*destination);`(30540–30541) → 若离开 PPT 则 `EvictPresentationCpuSlot(*source)`(30542) → `activeWorkspace = target; ++whiteboardGeneration;` → `restoreSwitchedDocument()`(30549) → `stageWorkspaceReady()`。
- 产品侧发布：`IdtState.cpp:1982`（`SwitchWorkspaceStateMode` 内 `PublishProductWorkspace(workspace, stillDesired)`）。

### 1.4 每个槽／环境实际持有什么

| 持有物 | 归属 | 位置 |
|---|---|---|
| CPU 文档、页、每页 `InkCanvas`（含视口与笔迹） | 槽 | `D3/Draw3.InkDocument.cppm`（`InkCanvas` 同时持有设备键、视口、笔迹） |
| 每页历史 `CanvasPageRuntimeState`（`history`、`operations`、`rasterState`、`before/afterStates`、`undoFloor`、Clear 撤回分支等） | 槽 | `DC:527` 一带（见 C3 调查 A.2） |
| PPT 页存储状态 `PresentationPageState`（`revision`、`confirmedRevision`、`pendingWrites`、`degraded`…） | 槽（`presentationPages`） | `DC:987–1012` |
| 白板页存储状态 `WhiteboardPageState`（含 `cold`） | **Run 局部、不随槽交换**（`whiteboardPages`） | `DC:23235` |
| 白板主题 | Run 局部 `whiteboardThemes` | `DC:23234` |
| 桌面区间写入状态 | Run 局部 `desktopJournal` | `DC:23262–23276` |
| 热前像、合成缓存、概览 | **全局一个 `InkHistoryGpuCache`**，Run 局部 | `DC:23793` |
| L0/L1/L2、backbuffer、激光纹理等 | **renderer 成员**，全局一份 | `D3/Draw3.Renderer.cppm:276–284` |

---

## 2. 各环境的 GPU 资源

### 2.1 资源清单与键

| 资源 | 归属与键 | 尺寸 | 换工作区时 | 位置 |
|---|---|---|---|---|
| D3D 设备／上下文／DXGI 工厂 | Host `graphics`，全局 | — | 不动 | `D3/Draw3.GraphicsInitialization.cppm:33–42`；`Host.cpp:3374` |
| 交换链（DComp：`CreateSwapChainForComposition`；Win7Dwm：`CreateSwapChainForHwnd(primaryWindow)`） | presenter `Impl::swapChain`，绑定 `primaryWindow` | 窗口尺寸 | 不动 | `TP:1600, 2068, 2075`；FLIP_SEQUENTIAL 2 buffer（`TP:2146–2147`） |
| DComp device/target/root visual | `DirectCompositionPresenter`，绑定 HWND | — | 不动 | `TP:1465–1497` |
| ULW staging 纹理（同步 1 个、异步再 1 个）、GDI DIB section | `UlwDirtyRectPresenter`：`primaryUlwPresenter`（Drawpad）与 `selectionUlwPresenter`（DrawpadPresentation） | 窗口尺寸 | 不动 | `TP:498–513, 572, 852, 1988–1991` |
| backbuffer | renderer；有交换链时 = `swapChain->GetBuffer(0)`，否则离屏纹理 | 窗口尺寸 | 清空（`ClearRTV`） | `D3/Draw3.Renderer.cpp:973–993` |
| L2（BGRA8 屏幕尺寸）＋横竖窄带 | renderer | 窗口尺寸 | 清空 | `Renderer.cpp:1004–1031` |
| L1、L0（各 add + retain 两纹理） | renderer | 窗口尺寸 | 清空 | `Renderer.cpp:1013–1014`、`Renderer.cppm:278–279` |
| 激光已烘颜色／coverage、清屏碎裂快照、形状材质／合成层 | renderer，惰性分配 | 窗口尺寸 | 视情况清空，不释放 | `Renderer.cpp:1035–1068`（`ReleaseSizeDependentResources` 一并释放这些） |
| 热前像池（undo 页纹理，128² tile × 256/页） | `InkHistoryGpuCache`；条目键 `HistoryCanvasIdentity{pageGuid, device}` + `InkHistoryRasterKey` | 预算 `UndoCachePolicy{64 MiB, maxEntries 20}` | **释放**（`DiscardHotPreimages` 清空 `undoPages`） | `D3/Draw3.InkHistory.cppm:24–43`；`IHG:2295–2302` |
| 合成缓存池（256² tile × 6 B/px，64 tile/页） | 同上；节点键含画布身份与 raster key | 预算 `CompositionCachePolicy{192 MiB}`（=512 槽） | **释放**（`DiscardCompositionCache` 清空 `compositionPages`），PPT 同 lane 翻页例外 | `InkHistory.cppm:28–43`；`IHG:2687–2695` |
| 页面概览（低分辨率，≤2048 边、≤1 Mpx） | 同一 cache，按 `HistoryCanvasIdentity` | 非当前画布合计 ≤16 MiB（LRU） | **不丢弃** | `InkHistoryGpu.cppm:211–215`；`IHG:1753–1769` |
| 白板图案 under pass 管线（blend state + primitive 向量） | renderer，设备寿命 | — | 惰性（默认 Freeze 归属时不使用） | `Renderer.cppm:713–719` |

- 缓存预算只有产品默认值：`DrawingController::SetUndoCachePolicy/SetCompositionCachePolicy`（`D3/Draw3.DrawingController.cppm:235–237`）在全仓**没有生产调用方**（仅测试直接对 cache 调 `SetCompositionPolicy`）。绘制线程每帧检查 `historyCachePolicyGeneration_` 并应用（`DC:31503–31516`）。
- `PanPresentIdentity`（`DC:2150–2160`）把交换链指针、表面代次、输出目标、workspace GUID、页 GUID、raster key、scene、显示代次、DPI 纳入呈现身份；切工作区后 workspace GUID 变化 → 平移锚失效，下一帧整帧。

### 2.2 切工作区时 GPU 侧实际发生什么

`restoreSwitchedDocument()`（`DC:29831–29839`）→ `restoreAfterDocumentSlotSwitch()`（`DC:28170–28222`）：

1. `historyGpuCache.DiscardHotPreimages()`；`keepCompositionCache=false` 时 `DiscardCompositionCache()` 并递增 `rasterPipelineGeneration`（`DC:28178–28186`）。
2. 清维护队列、视口恢复计划、`tileReadiness.MarkAllReady`、`endPageOverviewDisplay()`、光标与激光笔尖缓存（`DC:28187–28201`）。
3. `resetGpuForPageSwitch`（`DC:27943–27982`）：结束形状焦点、`ClearShapeRenderCache`、推进 `acceptedStrokeSceneGeneration`、**`ClearRTV(layerL2)`、`ClearOperatorLayer(L1/L0)`、`ClearRTV(backBuffer)`**、默认清激光轨迹与粒子、强制整帧。
4. `startProgressivePageRestore` 对新活动页做渐进恢复（`DC:28209`）。

**事实**：除两个池以外，不存在“释放某环境 GPU 资源”的代码路径；也没有环境专属 GPU 资源（全部 GPU 资源只有一份，跟随“当前活动文档”复用）。`historyGpuCache.Release()` 只在设备丢失恢复时调用（`DC:31399`），`renderer_.ReleaseResources()`/`ReleaseSizeDependentResources()` 只在 Resize 或 Host 停止时走到（`Renderer.cpp:1122–1135`）。

〔推断〕由于 GPU 资源是单份并随窗口尺寸，第三步若“白板和桌面互斥且各自窗口”，非活动侧的“交换链／呈现表面／尺寸相关纹理”在现结构下就是同一份；要做到“释放非活动环境 GPU 资源”，要么让这一份随环境切换迁移到新 HWND，要么分出第二套。

### 2.3 设备是否共享

- 设备在 Host 绘制线程创建，`InkRenderer::Init` 注释“渲染器只借用外部统一创建的 D3D 设备”（`Renderer.cpp:1180`）。presenter 也持 `GraphicsDeviceResources*`（`TP:1597`）。
- UI3 的 Freeze／Bar 使用 UI3 自己的 D2D/WARP 管线（`.trellis/spec/native/runtime-and-rendering.md:733`），**与 Draw3 设备不共享**。

---

## 3. CPU 笔迹卸载

### 3.1 PPT 停放槽（整槽驱逐）

- 条件 `CanEvictPresentationCpuSlot`（`DC:1046–1066`）：槽有文档、`persistenceInitialized`、无 `loadPending`、有 `presentationStore`、页数一致；每页：`HasPresentationHistoryBranch`（`DC:1040–1044`：`clearRedoContinuation`、`clearUndoHistory`、`LastRedoItem`、`HasShapeEditOperations`）为假，`intervalLoadPending` 与 `previousLoadBoundary` 为空；需要持久化的页须 `pendingWrites == 0` 且 `IsPageEvictable`（确认修订 == 当前修订、非降级、文件健康、未在整理）。`retainedSlides` 同样检查。
- 执行 `EvictPresentationCpuSlot`（`DC:1068–1087`）：在 `ScopedPagedInkEviction` 许可下 `slot = {}`；页序 lane 保留拓扑 `presentationTarget`。
- 触发点：离开 PPT（`DC:30542`）；PPT lane 切换（`DC:1356`）；**停放槽每次收到保存回执后**（`DC:30307`）；冷重投影后（`DC:30368`）；`presentationEvictionWake` 唤醒后 `RetryPresentationEvictions`（`DC:30112–30114`，`1099–1109`）。
- 文件许可：`TryBeginEviction` 遇到正在保存或整理时置 `evictionRetryPending` 并拒绝（`D3/Draw3.PagedInkStore.cpp:1812–1823`）；整理结束复用控制唤醒报告屏障解除（`:1379–1380`）。

### 3.2 白板（逐页驱逐）

- `EvictWhiteboardPage`（`DC:861–891`）：拒绝 `cold`、`pendingWrites != 0`、当前页、加载目标、降级、确认修订 ≠ 修订、文件不健康；通过后用空壳页替换并置空运行态，`state.cold = true`。
- **不检查 redo／Clear 撤回／形状编辑分支**：测试 `DC:19430–19445` 断言“带 `clearUndoHistory` 与形状编辑的已确认页可被驱逐”，冷装回后只剩 `boundaryFallback`（`DC:19441–19446`）。〔推断〕白板非当前页被驱逐后，热 redo 与内存中的 Clear 撤回历史丢失，撤回能力退化为磁盘上的区间与操作日志所能表达的部分；这与 PPT 槽“有分支就不驱逐”的口径不同。
- 触发点：白板保存回执成功后对该页尝试驱逐（`DC:23711–23714`）；`RetryWhiteboardEvictions`（`DC:893–901, 23719–23724`）；翻页时（`DC:30998`）。
- 白板停放时：`whiteboardDocumentRefs()` → `SelectWhiteboardDocument` 在非白板工作区返回停放槽（`DC:3346–3351, 23279–23282`），所以**停放中的白板仍按回执逐页驱逐，但其 `currentPageIndex` 页永不驱逐**。停放期间到达的白板 `Load` 回执被丢弃（`DC:23696`：`activeWorkspace != Whiteboard → continue`）。
- 离开白板时只 `saveWhiteboard()` 排队写入（`DC:30528`），不等待回执、不整槽释放。

### 3.3 桌面

- **没有任何桌面槽驱逐代码**（`Evict*` 全部只用于 PPT／白板）。桌面槽停放时完整保留在 `desktopSlot`。
- 桌面持久化只有两条：C1.6b 活动区间文件（`saveDesktopJournal`，仅 `window_.CrashRecoverInkEnabled()` 时写，`DC:28258–28262`）和退出／Clear 快照（`DesktopInkSnapshots`，`window_.AutoSaveEnabled()`，`DC:28629, 29719`）。〔推断〕即便开启崩溃恢复写入，现代码也没有“桌面确认落盘即可卸载 CPU”的结算口径。

### 3.4 “写入已排队”与“已写入”

- `PagedInkStore::Save` 返回 `PagedInkAdmission{Accepted, Closed, FileFailed, InvalidRequest, ReservationFailed}`（`D3/Draw3.PagedInkStore.cppm:37, 262`），`Accepted` 只表示准入队列。
- 结算在回执：`PagedInkCompletion{result, error, confirmedRevision, file, ...}`（`PagedInkStore.cppm:156–170`）。调用方以 `pendingWrites` 计数（准入时 `++`，如 `DC:28490`）和 `confirmedRevision`（回执确认）区分；`PresentationPageState::Dirty()`/`MustPersist()`（`DC:1005–1006`）。
- 驱逐门槛统一要求 `confirmedRevision == revision` 且 `pendingWrites == 0`（`PagedInkStore.cpp:334–338`；`DC:866–869, 1058–1060`）。即**现有两类驱逐都不把“已排队”当作可丢弃**。
- 文件健康：`IsEvictionFileHealthy` = `!failed && !sealed && !tailUnconfirmed`（`PagedInkStore.cpp:229–232`）。

### 3.5 持久化关闭或不可用

- PPT：`ObservePresentationStore` 在 `autoSaveRoot` 为空时返回 `nullptr`（`D3/Draw3.Host.cpp:2378–2383`）→ 槽无 `presentationStore` → `CanEvictPresentationCpuSlot` 恒假，PPT 槽只能常驻。
- 白板：`startWhiteboardPagedStore` 不检查 root 是否为空（`DC:27866–27894`，`options.root = observer_.whiteboardRoot`，`Host.cpp:3508` 取 `startOptions.autoSaveRoot`）。〔推断，未验证〕root 为空时写入很可能文件失败 → `file.failed` → 驱逐被拒，页常驻；需实测确认。
- 桌面：区间写入受 `CrashRecoverInkEnabled` 控制；关闭时 CPU 槽就是唯一副本（且本就无驱逐）。

---

## 4. 当前白板如何呈现

### 4.1 窗口

- 白板与桌面／PPT **共用 Drawpad HWND**（Draw3 只附着一个 HWND，见 1.1）。
- 窗口组 owner 链（`Inkeys/Inkeys/Window/Window.cpp:1458–1546`）：创建顺序 `MagnifierHost → MagnifierChild → Freeze → DrawpadPresentation → Drawpad → Ppt* → Bar, SelectionOverlay → DisplayObserver`；`Freeze` 的 owner 为 `MagnifierHost`（若有），`DrawpadPresentation` 的 owner 固定为 `Freeze`（`:1501–1515`），`Drawpad` 的 owner 为 `DrawpadPresentation`（`:1516–1529`），UI 弹窗 owner 为 `Drawpad`（`:1530–1531`）。
- `Freeze` 窗口规格：带应用图标、白板最小化／关闭／还原回调（`Inkeys/IdtMain.cpp:4067–4082`），标题为白板窗口标题（`:4114`）。`Drawpad` 在 DComp 能力探测通过时预置 `WS_EX_NOREDIRECTIONBITMAP`（`IdtMain.cpp:4060–4065`）；`DrawpadPresentation` 固定 `WS_EX_LAYERED|TRANSPARENT|NOACTIVATE|TOOLWINDOW`（`:4053–4059`）。三者尺寸 = 主显示器像素尺寸（`IdtMain.cpp:3990–3991`）。

### 4.2 背景与图案

- 编译期开关 `kWhiteboardPatternOwner = Freeze`（`D3/Draw3.WhiteboardModel.h:22–28`）；Draw3 侧唯一门控 `WhiteboardPatternDrawnByDraw3`（`:31–35`）。`CanvasFrameTraits.background` 取值 `None / Draw3Pattern / ExternalFreeze`（`D3/Draw3.CanvasFrameView.h:13–18, 30–41`）。
- **Freeze 路径（默认）**：绘制线程 `publishWhiteboardViewport`（`DC:26904–26924`，按 `(active, moving, page, generation, x, y)` 去重）→ `observer_.whiteboardViewportChanged` → `IdtMain.cpp:4339–4342` → `Inkeys::UI::Whiteboard::PublishCanvasViewport`（`Inkeys/Inkeys/UI/Whiteboard/Whiteboard.cpp:1398`）→ seqlock 通道（`Whiteboard.PatternFollow.h:27`）→ UI3 渲染线程在 Freeze 的 `RenderBackground` 读相位，`ConfigureBackgroundScene` 里先 `FillRectangle` 底色再 `DrawThemePatternPhase`（`Whiteboard.cpp:199–219`）。
- **Draw3 后备路径**：`syncWhiteboardPattern`（`DC:23574–23592`）→ `DrawWhiteboardPatternUnder`（`DC:22944`）→ `InkRenderer::DrawWhiteboardPatternUnder`（`D3/Draw3.RendererPattern.cpp:62`），几何 `ResolveWhiteboardPatternForFrame`（`D3/Draw3.WhiteboardPattern.h:82`）。此时 Freeze 只画纯色（`Whiteboard.cpp:220`）。
- **为何平移退整帧**：`PlanPanPresentation`（`DC:2174–2208`）中 `if (!canShift || anchor.whiteboardPatternActive || frame.whiteboardPatternActive) return PanPresentPlan::Full;`（`:2182`），注释“图案用屏幕 2×2 像素组的距离导数抗锯齿，整数平移也可能改变边缘覆盖率”（`:2181`）。锚帧的 `whiteboardPatternActive` 在 `DC:33898` 由 `appliedWhiteboardPatternKey.kind != Blank` 设置。
- 规范记录 Freeze 路径的已知代价：60 Hz 采样下约 50–65 ms 视口滞后，高速拖动可能可见错位（`.trellis/spec/native-desktop/whiteboard.md:309`，标注为推断）。

### 4.3 选择态与平移准入

- 白板选择态仍从主画布输出（可平移），桌面／PPT 选择态切到 `DrawpadPresentation` 辅助 ULW（`CanvasFrameTraits.selectionKeepsPrimaryOutput`，`CanvasFrameView.h:37–39`）。
- 平移准入在 `publishWorkspaceReadyAfterPresent` 中 `window_.SetCanvasPanWorkspace(...movePansCanvas)`（`DC:23433`）。

---

## 5. 返回某环境时的视口与页身份

| 项 | 事实 | 位置 |
|---|---|---|
| 视口存放 | 每页 `InkCanvas::viewport_`；停放槽原样保留 | `D3/Draw3.InkDocument.cppm`（C3 调查 A.1） |
| 白板会话视口记忆 | `WhiteboardViewportMemory`（`Remember/Recall/Restore`）；离开白板、翻页前 `rememberWhiteboardViewport()` | 类 `DC:5768–5791`；记忆 `DC:23455–23462`；调用 `DC:27110, 30399, 30508, 30952` |
| 记忆的使用 | **只在白板冷页装入时**用 `viewports.Restore(index, *canvas, canvas->Viewport())`，盘上视口作回退 | `DC:5864`（`SettleWhiteboardPageLoad`） |
| 热页返回 | 直接沿用停放槽内 canvas 的视口；无额外恢复步骤 | 由 `SwapActiveDocumentSlot` 交换文档实现 |
| 页身份 | workspace GUID（每次 `Run()` 新生成）+ 页 GUID + `DeviceKey`（恒 `kDefaultDeviceKey`） | `DC:23199`；`CanvasContentIdentity` `CanvasFrameView.h:47–56` |
| 页身份发布 | `publishCanvasView` → `observer_.canvasViewChanged` + `[Draw3Diag][canvas-view]` 日志 | `DC:26930–26955` |
| 场景代次 | `whiteboardGeneration` 每次进入白板／翻页递增，迟到的 `SetPage`/Load 按代次丢弃 | `DC:23283, 30544, 30566–30570` |
| PPT 返回 | `SetPresentationTarget` 走 `SwitchPresentationCpuSlot`（`DC:1271` 起，调用 `DC:30419`）；若槽已被驱逐则需重新 `LoadLane` | `DC:30409–30470` |
| 就绪发布 | `stageWorkspaceReady` → 首次呈现后 `publishWorkspaceReadyAfterPresent` → `observer_.workspaceChanged` | `DC:23416–23440` |

桌面／PPT 视口事实上恒为 (0,0)（平移仅白板准入）。

---

## 6. 换 HWND 或第二控制器：接缝与阻碍（只列事实与风险，不设计方案）

### 6.1 (a) 让同一 renderer 按环境切换到不同 HWND

**已有接缝（事实）**

- presenter 运行期重建：`RecoverFromRuntimeFailure`（`TP:2568` 起）在绘制线程内 `ReleaseAttempt()` 后按 `impl_->primaryWindow` 的客户区尺寸重建呈现，设备丢失时还重建设备；控制器侧对应 `historyGpuCache.Release()` → 重建 → `Initialize` → 清 L0/L1/L2 → `RebuildActiveLayers`（`DC:31398–31467`）。这是“在同一线程内拆掉并重建呈现资源”的现成路径。
- `TransparentPresentationController::Shutdown()`（`TP:2390–2424`）清空 `primaryWindow/selectionWindow/graphics/renderer`；`Initialize(primaryWindow, selectionWindow, ...)`（`TP:2426`）。
- `ProcessPendingResize`（`DC:23138–23172`）：`renderer_.Resize(presentation_.SwapChain(), w, h)` → `presentation_.Resize` → `window_.CommitSize`，说明尺寸相关资源可在运行期整体重建并保留左上交集。
- 渲染主干对工作区的依赖已收敛到 `CanvasFrameTraits`（C3b，`CanvasFrameView.h:20–41`）。

**阻碍与风险（事实为主）**

- `Impl::primaryWindow/selectionWindow` 只在 `Initialize` 写入，`RecoverFromRuntimeFailure` 要求两者都非空（`TP:2570–2572`），**没有改 HWND 的入口**。
- 输入：`WindowController::AttachExternal` 单 HWND、已附着即拒绝，且 Attach 会清空命令队列（`WindowControl.cpp` `AttachExternal`）；RTS／WM_POINTER／鼠标／触控板都挂在这一 HWND 上。Host 注释“启动握手保证绘制线程先拥有独立 GPU 资源，再启用唯一 RTS producer”（`Host.cpp:3344`）。
- DComp 要求窗口创建时就有 `WS_EX_NOREDIRECTIONBITMAP`（不可变样式，`IdtMain.cpp:4061–4065`）；新 HWND 必须同样预置。
- DComp 退休：`DirectCompositionPresenter::Reset` 有界等待旧视觉树退休，超时返回 false 且不得复用旧表面（`TP:1479–1497`）；进程级 `GetDCompRetirementSlot()`（`D3/Draw3.Presentation.h:37`）。
- 呈现身份 `PanPresentIdentity` 含交换链指针与表面代次（`DC:2150–2160`），换 HWND 必然整帧；ULW 异步读回熔断、帧延迟 gate 等是会话级状态（`TP:1636–1658`）。
- 辅助选择态 HWND（`DrawpadPresentation`）与桌面／PPT 的选择穿透耦合；白板不使用它（4.3）。
- 〔推断〕换 HWND 后 L2/backbuffer 内容不可延续，需要按新活动页重建；现有 `restoreAfterDocumentSlotSwitch` 已是整页渐进恢复，所以内容侧成本与现在切工作区相当，主要风险在输入重绑定、DComp 退休时序和窗口样式。

### 6.2 (b) 运行第二个控制器

**阻碍（事实）**

- 产品 Host 单例与全局形状快照：`D3/Draw3.Product.cpp:13–21`；控制器直接写全局 `PublishShapeUiSnapshot`（`D3/Draw3.ShapeRuntime.inl:148`），`Run()` 退出时清空（`DC:23214`）。
- `ShapeToolEntryEpoch`、`ShapeFocusLayerEnabled`、`ShapePreviewMetrics` 为函数内 static／全局（C3 调查 E.4；`Draw3.ShapeInteraction.h:21, 126, 132`）。
- `Inkeys::Fatal::*` 槽位 17 处（`DC` 中 `Fatal::`），`FailureSlot::Draw3Present`、`Slot::Draw3Loop` 是进程级。
- `Run()` 内的 `static thread_local` / `static std::atomic` 诊断去重（`DC:22964, 33972`）。
- 文档槽与存储都是 `Run()` 局部：第二个控制器会有自己的一套 desktop/whiteboard/PPT 槽、自己的 `whiteboardStore`／`desktopJournalStore`（同一 `whiteboardRoot`），以及自己新生成的 workspace GUID。〔推断〕两个实例并存时，白板文件、崩溃恢复会话（`recoverySession`，Host 级，`Host.cpp:3318–3321`）和 PPT 存储（Host 级 `presentationStores`）的归属需要重新界定。
- 输入：`ContactInputCoordinator input` 属于 Host；RTS 是“唯一 producer”（`Host.cpp:3344`）。
- 设备：每个 Host 在自己的绘制线程创建设备（`Host.cpp:3374`）；第二个 Host 即第二个设备。〔推断〕若要共享设备，需改变“设备由 Host 绘制线程独占创建与恢复”的现状。
- 产品 API 70 处 `ProductHost()` 直接调用（C3 调查 E.1–E.2），均假定唯一实例。
- Host 重启即新会话：`Run()` 开始重新 `emplace` 文档（`DC:23199`），退出走 `captureExitAutoSave`（`DC:28590` 起）。所以“停一个 Host 再起另一个”会丢失未持久化的 CPU 状态（桌面槽无持久化时尤甚）。

---

## 7. 现有资源计数与缓存字节诊断

| 诊断 | 内容 | 何时输出 | 位置 |
|---|---|---|---|
| `InkHistoryGpuCache::Residency()` | undo/合成池页数、slice、热条目、驻留节点、预建节点、`undoBytes`、`compositionBytes`、热 tile；带画布参数的重载另给范围外节点／热 tile | 生产中仅 `panDiagnostics`（`CanvasPanDiagnosticsEnabled()`，`DC:31313`）打开时 | 结构 `InkHistoryGpu.cppm:197–206`；实现 `IHG:2661–2685, 2825`；日志 `DC:28941–28946`、`29080–29087`（`cache-residency ...`）、`LogHistoryCacheCompaction` `DC:2299` |
| `PageOverviewBytes()` | 概览纹理 + 暂存层字节 | **生产无调用**（仅测试） | `IHG:3026–3034` |
| `InkRenderer::QueryVideoMemoryUsageMiB()` | DXGI `QueryVideoMemoryInfo` local + non-local | **全仓无调用方** | `D3/Draw3.Renderer.cpp:426–440`，`Renderer.cppm:468` |
| `[InkHistory] ppt-same-lane-switch keep_composition_cache=...` | PPT 同 lane 保留合成缓存次数与首帧命中 | 诊断输出可用时 | `DC:28212–28214` |
| `[Draw3Diag][canvas-view]` | 内容身份变化（工作区、页、页 GUID 短码） | 事件级 | `DC:26949–26955` |
| `[Draw3Diag][page-save]`、`[Draw3.WhiteboardStore]` | 白板保存回执阶段、字节；合并／取消／文件失败原因 | 事件级 | `DC:23704`、`23658` |
| `HistoryProbe` 工作集 | `GetProcessMemoryInfo` 工作集字节 | 只在历史探针中 | `D3/Draw3.HistoryProbe.cpp:70–90` |
| RuntimeMetrics | `allocatedBytes`、`controllerPayloadBytes` 等指标会话自身字节，不是画布资源 | 运行指标开启时 | `D3/Draw3.RuntimeMetrics.cppm:120, 179` |

**未找到**：按环境（桌面／PPT／白板）归属的 GPU 资源计数；交换链／L0–L2／ULW staging 的字节统计；CPU 槽驱逐成功或拒绝原因的日志（`EvictPresentationCpuSlot` / `EvictWhiteboardPage` 失败时静默返回）。

---

## Files Found

| File Path | Description |
|---|---|
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp` | 槽 helper（861–1145）、平移规划（2150–2208）、`Run()`（23175–34605） |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cppm` | 控制器成员、缓存策略 setter |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.Host.cpp` / `Draw3.Host.h` | Host::Impl 组合与启动握手 |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.Product.cpp` | 产品单例 |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistory.cppm` | 热前像／合成缓存预算与 tile 尺寸 |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistoryGpu.cppm` / `.cpp` | GPU 缓存 API、Residency、Discard、概览 LRU |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.Renderer.cppm` / `.cpp` | 尺寸相关资源生命周期、显存查询 |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.TransparentPresentation.cpp` | presenter Impl、ULW/DComp presenter、Shutdown、运行期恢复 |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.PagedInkStore.cppm` / `.cpp` | 准入／回执、驱逐许可、文件健康、worker |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.WhiteboardModel.h`、`Draw3.CanvasFrameView.h` | 图案归属开关、画布性质、内容身份 |
| `Inkeys/Inkeys/Window/Window.cpp` | 窗口组 owner 链 |
| `Inkeys/IdtMain.cpp` | 窗口规格、Draw3 启动、视口回调桥 |
| `Inkeys/Inkeys/UI/Whiteboard/Whiteboard.cpp` | Freeze 背景绘制 |

## Related Specs

- `.trellis/spec/native-desktop/memory-resource-lifecycle.md:105–112` — 缓存静止维护顺序与预算（192 MiB/512 槽、64 MiB/20 条）
- `.trellis/spec/native-desktop/whiteboard.md:201–219, 276, 309` — 图案归属开关约束与 Freeze 滞后推断
- `.trellis/spec/native/runtime-and-rendering.md:733` — 白板图案不属于画布层
- `.trellis/spec/native-desktop/draw3-integration.md` — 产品接入、PPT 槽、门禁命令
- `.trellis/spec/native-desktop/canvas-pan.md` — 平移与滚动呈现

## Caveats / Not Found

- 未运行任何构建、自检或 GUI；所有“释放／保留”结论来自源码阅读。
- 未逐行通读 `Run()`；切工作区相关路径已逐段读过（`SetWorkspace`、`restoreAfterDocumentSlotSwitch`、`resetGpuForPageSwitch`、白板回执），其余 GPU 状态（激光粒子池、橡皮光标精灵等）只按 renderer 成员表列出，没有逐项核对切工作区时是否释放（按代码只见清空调用）。
- 白板持久化根为空时的实际行为（3.5）未验证。
- 白板驱逐丢失 redo／热撤回分支的程度（3.2）基于测试断言与驱逐条件推断，未核对 UInk 页快照能恢复的完整操作集。
- `TP` 内三条后端的完整初始化细节（`ReleaseAttempt`、各模式 `Initialize`）只读了与 HWND 绑定相关的部分。
- UI3 侧（白板主栏、PageControl、SelectionOverlay）的动作隔离不在本调查范围。
