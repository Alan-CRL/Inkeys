# C3 技术设计

基线：`refactoring/draw` `f2d19371`。行号只供定位，实施前按当前代码复核。现状证据见 `research/c3-draw-canvas-overlay-current-state.md`（下称“绘制调查”）与 `research/c3-input-measurement-current-state.md`（下称“输入调查”）。

## 0. 总体边界

- C3 只在 Draw3 内部和产品边界上加类型与入口，**像素、帧顺序、脏区、呈现后端选择、输入后端选择、接续匹配均不变**。
- 不动：文档槽位置（仍在 `Run()`）、窗口所有权（WindowService 管窗口、Draw3 管绘制与呈现）、`Draw3.Product.h`/`Draw3.Bridge.h`/形状回调的现有签名、UInk 格式。
- 尽量不碰与 `refactoring/drawpad-ui` 冲突的文件（`Bar.*`、`SelectionOverlay.cpp`、`Whiteboard.cpp`、`Other.Config.cpp`、`Setting.Controls.cpp`）。`IdtMain.cpp` 只在注册新自检参数时加最少行。
- 四个子阶段按 C3a → C3b → C3c → C3d 依次实施，各自构建、跑门禁、提交、Codex 审查。

## 1. C3a 叠加物描述与绘制入口

### 1.1 现状
帧内已有 `FrameOverlayItem{bounds, redraw}`（`DrawingController.cpp:8497`）与收敛循环 `includeOverlay`（`:33820–33845`）；光标、激光笔尖、调试标记分别由三段局部代码组装（`:33682–33743`），绘制顺序写死在 `composeFrame` 中。`CollectPanOverlayBounds`（`:8502–8524`）另把激光主体、粒子、光波、碎裂、调试板等“平移时需要重画的范围”并入，这是另一个概念。

### 1.2 设计
- 新增值类型（新头文件 `Draw3.FrameOverlay.h`，纯数据，可被 headless 编译）：
  - `enum class FrameOverlayKind { DrawingCursor, LaserTip, DebugMarker }`
  - `struct FrameOverlay { FrameOverlayKind kind; RECT bounds; bool redraw; std::uint32_t payloadIndex; }`
  - `struct FrameOverlaySet`：本帧叠加物列表（固定小容量，避免每帧分配），按**绘制顺序**排列；提供 `Bounds()`、按种类计数。
- **入列范围**：只放“画在最上层、每帧可能移动、第三步可能挪到独立表面”的三类——绘制光标（含橡皮精灵）、激光笔尖、调试标记。激光主体、粒子、点击光波、清屏碎裂、调试板与墨迹层交错（Under/OverBody），属于画布合成内容，**不入列**，仍由 `composeFrame` 原样绘制；这样“激光笔尖可独立呈现”不会改变激光主体的可见性或清除语义。
- **绘制入口**：`DrawFrameOverlays(InkRenderer&, const FrameOverlaySet&, const FrameOverlayPayload&)`，`payload` 持有光标视觉数组、激光笔尖点、调试标记绘制所需的数据引用。`composeFrame` 中原三段绘制替换为在原位置调用该入口；顺序保持“激光笔尖 → 光标 → 调试标记”（调试标记原本在帧最后，若与笔尖/光标之间还有其他绘制，入口按“绘制阶段”分两次调用，保证顺序逐字节不变）。
- **收敛循环**改为遍历 `FrameOverlaySet`；`CollectPanOverlayBounds` 的入参从 `FrameOverlaySet` 取三类叠加物的范围，其余范围来源不变。
- **呈现端可见性**：`TransparentPresentationController::Present` 增加只读参数 `const FrameOverlaySet* overlays = nullptr`（默认值保证旧调用不变）。三个现有后端只记录到诊断（各种类数量、总面积），不改变提交行为。第三步的独立表面后端从这里取数据。
- **不进缓存**：叠加物只写 backbuffer 的现状不变；新增断言/用例确认热前像捕获、概览、页面历史不读 backbuffer。

### 1.3 验证
像素与脏区不变：`--draw3-pan-scroll-test`、`--draw3-pan-scroll-swapchain-test`、`--draw3-canvas-debug-test`、`--draw3-laser-resources-test`、`--draw3-hidden-test`、`InkeysHeadlessTests --draw3-dirty-region-only`；新增 headless 用例覆盖 `FrameOverlaySet` 排序、范围、种类计数。

## 2. C3b 当前画布视图

### 2.1 现状
“当前画布”取法散落（约 42 处 `PageAt(currentPageIndex_)`、58 处 `kDefaultDeviceKey`），渲染相关工作区开关约 5 处：白板图案门控（`:23516–23535`、`:30397–30405`）、平移准入（`:23375`）、白板视口外发（`:26847–26872`）、选择态输出目标（`:31190–31208`）、性能计帧（`:34317`）。

### 2.2 设计
- 新增值类型 `CanvasFrameView`（放在 `Draw3.FrameOverlay.h` 同级的新头 `Draw3.CanvasFrameView.h`）：
  - `CanvasContentIdentity identity{ workspaceGuid, pageGuid, deviceKey, pageIndex }`——不含 HWND/显示器；
  - `InkViewport viewport`、raster key（复用 C2 现有键类型）；
  - `CanvasBackground background{ None, Draw3Pattern, ExternalFreeze }`；
  - `bool pannable`、`TransparentOutputTarget output`、`bool countsForDevicePerformance`；
  - `Workspace workspace` 仅供诊断。
- 纯函数 `ResolveCanvasFrameTraits(workspace, selectionMode, patternOwner, …)` 产出 background/pannable/output/countsForDevicePerformance，复用 `Bridge::SelectionUsesAuxiliaryOutput`、`MoveModePansCanvas`、`WhiteboardPatternDrawnByDraw3` 等现有纯函数，可在 headless 中测试全部组合。
- `Run()` 内新增 `resolveCanvasFrameView()`，在**状态变化点**（切工作区、翻页、视口变化、选择态变化、主题变化）重算并缓存；渲染路径（合成、平移规划、视口外发、选择态输出、计帧）读这份视图，不再直接问 `activeWorkspace` 或重复 `PageAt(currentPageIndex_)->FindCanvas(kDefaultDeviceKey)`。
- **只改渲染路径**：持久化、恢复、场景切换命令、输入准入中的工作区判断与取法保持原样（用户已定，槽搬出留给第三步）。
- 视图修订号：`CanvasFrameView` 带 `revision`，变化时 +1，供 C3c 对外发布与诊断对齐。

### 2.3 验证
`--draw3-history-raster-test`、`--draw3-page-overview-test`、`--draw3-tile-readiness-test`、`--draw3-pan-shift-test`、`--draw3-whiteboard-pattern-test`、`--draw3-hidden-test`（DComp/ULW 两轮，含选择态输出与白板平移）；headless 覆盖 `ResolveCanvasFrameTraits` 全组合与现有分支结果逐一相等。

## 3. C3c 产品边界与身份

### 3.1 设计
- `HostRuntimeSnapshot` 增加 `CanvasContentIdentity activeCanvas` 与 `canvasViewRevision`（来自 C3b），由绘制线程在视图变化时发布；外部可据此确认“画的是哪个内容”而不必用 HWND。
- 四种完成状态写成边界合同（写入 `.trellis/spec/native-desktop/draw3-integration.md`），对应现有机制：
  | 状态 | 机制 |
  | --- | --- |
  | 状态已发布 | `StateBridge::PublishState` 的 `revision`；`appliedProductRevision` 表示控制器已应用 |
  | 命令已受理 | `Bridge::CommandResult::Accepted`（仅入队） |
  | 内容已应用 | `commandProcessed` / `contentRevision` / `presentationReady` |
  | 已确认上屏 | `ShownFrameKey` → `ConfirmShownFrame` / `presentedContentRevision` |
  不新增第五种信号；若某入口目前只能表达其中一部分（例如 `PublishProductPage` 只返回 bool），在合同中写明其语义，不改签名。
- 单例假设：`Product.cpp` 唯一 Host、控制器写全局形状快照保持不变；在 `ShapeUiSnapshot` 发布处附带 `CanvasContentIdentity`（新增字段，旧读者不受影响），让形状浮层将来可按内容身份核对。
- 不删除当前未被外部使用的产品 API（合并兼容）。

### 3.2 诊断（R5）
- 现有帧诊断（`[Draw3Diag]` 系列）补充：视图修订、内容身份短码、呈现后端、本帧叠加物种类计数、提交结果分类（主动放弃 / 真实失败 / 设备丢失 / 确认上屏沿用现有分类）。只在已有的事件级日志点追加字段，不新增逐帧普通日志。

### 3.3 验证
`--draw3-control-fence-test`、PPT 系列自检（`--draw3-ppt-completion-delivery-test`、`--draw3-ppt-current-load-retry-test`、`--draw3-parked-ppt-retained-test`、`--draw3-fallback-stable-lane-test`）、`--draw3-whiteboard-storage-test`、`--draw3-hidden-test`；新增断言：切工作区/翻页后快照中的内容身份与控制器内部一致。

## 4. C3d 输入测量会话

### 4.1 设计
- **快照补充**（`Draw3.ContactInput.cppm` `ContactSnapshot`）：
  - `ContactAreaPath`：`PointerFormulaE`、`PointerRawFallback`（`rcContactRaw`）、`PointerNotReported`、`RtsConverted`、`RtsInvalid`（带现有无效原因）、`MouseNone`、`Unknown`；
  - `rawContactUnits`：`HidLogical`、`Pixels`、`Unknown`（消除 `rawContactSize` 单位随路径变化的歧义）。
  - 现有消费者（手掌橡皮、速度橡皮、画布调试）只读原字段，行为不变；画布调试样本补带 units/path（只影响调试显示数据，不改绘制）。
  - 红外等占位小值的“无效”判定**不在 C3**（沿用 C2.1 决定）；测量结果保留原始值与路径，由将来的页面决定如何提示。
- **WM_POINTER 解码抽出**：把 `WindowController` 中设备描述与单包解码的计算部分（`PointerDeviceFor`、`DescribePointerContactArea`、`HandlePointerContact` 中约 1483–1534 的面积/位置/压力计算）抽到 `Draw3.PointerDecode.h/.cpp`（不含产品副作用），`WindowController` 改为调用它，产品副作用（菜单收起、光标、触觉、笔反馈）留在原处。
- **RTS 实例化**：`rtsAttachedWindow`/`rtsDisplayRevision` 改为实例级状态（竖屏判定按实例的 HWND），`NotifyRtsDisplayChanged` 改为通知全部存活实例。产品单实例行为不变。
- **测量会话** `Draw3.ContactMeasurement.cppm/.cpp`：
  - `ContactMeasurementSession::Start(HWND target, const MeasurementOptions&)`：后端用 `ResolveInputBackend` 按当前配置解析（与产品一致，测到的就是产品会看到的）；自建 `ContactInputCoordinator` 实例；RTS 绑 `target`，或在 `target` 上处理 WM_POINTER（调用方把消息转发给 `HandleMessage`）；可设测量矩形（客户区像素），区外 Down 不入列。
  - 样本 `ContactMeasurementSample`：接触 id、阶段（Down/Move/Up/Cancel）、来源（笔/触摸/鼠标）、位置（`target` 客户区物理像素，标明坐标系）、`contactSize`+units+path、`rawContactSize`+rawUnits、可选压力（`std::optional`，未报告不当零）、QPC 时间戳。
  - 消费：调用方线程 `Drain(callback)` 读取并 `Recycle`；不启动 Draw3 绘制线程、不建墨迹、不写历史、不改产品工具。
  - `Stop()`：关准入 → 停生产者（RTS `Shutdown` / 指针停止）→ 生产者对在途接触发 Cancelled → 消费者排空并回收 → `ResetForNextRun`；与 Host 既有顺序一致。失焦/取消由调用方调用 `Cancel()`（只发 Cancelled、不停后端）。
  - 诊断：会话开始/结束各一条日志（后端、HWND、接触数、排空数、未送达数），不逐包写日志。
- **与产品画布并存**：测量会话与产品 Host 各用自己的协调器，互不共享准入；系统按命中窗口投递输入。RTS 全屏 drawpad 与上层设置窗口的命中关系代码中无依据，列为实机待验项，不在 C3 内补偿。

### 4.2 验证
- headless：`PointerDecode` 纯函数（E/回退/未报告三态、横竖屏、单位）；`ContactAreaPath`/`rawContactUnits` 在既有公式 E 用例上的取值；测量会话用合成快照驱动独立协调器——Down/Move/Up/Cancel、缺失压力与面积、Stop 时在途接触得到 Cancelled 并全部回收、Stop 后再无样本。
- 产品自检（隐藏窗口）：新增 `--draw3-contact-measurement-test`，在隐藏窗口上启动会话并通过测试钩子注入接触，同时运行产品 Host，断言产品协调器收不到任何 Down、Stop 后无串写。
- 回归：`InkeysHeadlessTests --no-window` 全量（含公式 E、接续、手掌）、`--draw3-palm-eraser-test`、`--draw3-control-fence-test`、`--draw3-hidden-test`。

### 3.4 实施调整（2026-12-01）

- 形状 UI 快照不再追加 `CanvasContentIdentity`：已有的 `ShapeUiIdentity` 就带工作区、页 ID、页序号与文档代次，且不含 HWND，满足 R3。再加一份会重复，还会增加与 `drawpad-ui` 合并时 `ShapeInteraction.h` 的冲突。
- 诊断只新增事件级 `[Draw3Diag][canvas-view]`（身份变化时一行：修订、工作区、页、设备键、页 GUID 前 4 字节）。叠加物计数保留在呈现端摘要 `LastFrameOverlaySummary()`，不写入逐帧日志，以免增加日常日志量。
- 身份由 `publishCanvasView()` 在白板视口的三个发布点发布，只在身份变化时递增修订；Host 快照字段为 `activeCanvas`/`canvasViewRevision`，表示“内容已应用”，不代表已上屏。

### 4.3 实施调整（2026-12-01，C3d）

- **不抽出 `PointerDecode`**：WM_POINTER 的设备描述与公式 E 换算与 `WindowController` 的产品状态交织较深，抽出会改动产品输入热路径。改为测量会话持有自己的 `WindowController`、`RealTimeStylusInput` 与 `ContactInputCoordinator`，绑定调用方窗口；采集与换算是同一份代码，与产品 Host 结构隔离。消息只按白名单转发（见 `input-and-ink.md` C3d 场景）。
- **路径用一个枚举**：`ContactAreaPath` 同时决定原始值单位（`RawContactUnitsOf`），不另加 `rawContactUnits` 字段。
- **RTS 实例化**：同步插件在创建时记录 `Initialize` 传入的窗口并交给解码器，不再用进程全局窗口，也不调用 `get_HWND`；显示修订号保持进程级。
- **画布调试样本不扩展**：调试显示不需要路径与原始值，保持原样以减少改动。
- **会话生命周期**：`attached`/`active` 分离；停产未证明时 `Stop` 返回 `complete=false` 并可重试，`Start` 回退链遇未证明停产即中止；`Cancel` 丢弃未读与活动接触；`WM_DESTROY` 自动 `Stop`。
- **自检边界**：合成接触直接写入会话协调器，另一窗口并行运行产品式 RTS 实例；真实触摸路由与叠窗命中只能实机验证。

## 5. 兼容与回滚

- 每个子阶段独立提交；任一阶段回归可单独 `git revert`，不影响前一阶段。
- 新类型均为新增字段/新参数带默认值，旧调用点编译不变；合并 `drawpad-ui` 时冲突面只多 `IdtMain.cpp` 的自检注册几行。
- Win7：C3 不改呈现与输入后端行为，Win7 实机验证并入中期重构最终集成清单。

## 6. 已知风险

- `Run()` 体量大、lambda 闭包多，C3b 的替换须逐处对照，不能批量正则替换；以 hidden test 两轮与 C2 系列自检为主要证据。
- 激光笔尖与光标之间若存在其他绘制，入口须分阶段调用保持顺序（实施时先读帧尾顺序再定）。
- RTS 实例化改动涉及 Win7 唯一可用后端，回归只能靠本机 RTS + 最终集成实机。
- 基线 hidden test 是否仍有既有失败（历史记录 `0xE143001D`）需在开工前实测确认。
