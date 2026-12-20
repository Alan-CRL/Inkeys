# Research: 第3步白板窗口——现有白板 UI、主栏架构与 UI3 宿主现状

- **Query**: 为“独立全屏白板窗口（背景 → 墨迹画布 → 控件，同窗；桌面/白板主栏共享配置不共享运行状态）”调查现有白板 UI、主栏单例性、UI3 `ExternalContext`、形状编辑浮条/选择浮层定位、白板裁剪规则，以及第二主栏实例与动作隔离的缝隙和阻碍。
- **Scope**: internal（只读调查，未改代码）
- **Date**: 2026-12-02
- **Baseline**: 分支 `refactoring/draw`，HEAD `8bb70ad2`。下文 `file:line` 均以此为准；路径相对 `Inkeys/Inkeys/`，另注明者除外。
- **需求出处**: `.trellis/tasks/11-16-inkeys3-midterm-refactor/research/Inkeys3-C3与中期第三步-画布输入窗口和呈现-背景与需求-2026-11-30.md` §2（L19-30）、§4（L47-56）、§5（L58-63）；合并记录 `.trellis/tasks/archive/2026-12/12-01-merge-drawpad-ui-into-draw/prd.md` L21、L34。

标注约定：**【事实】** 有代码锚点；**【推断】** 由多处事实推出，未经运行验证；**【未核实】** 没查到或没查完。

---

## 0. 结论速览

| 问题 | 现状（一句话） |
|---|---|
| 白板控件在哪些窗口 | 背景＝`Freeze` 全屏 ULW；翻页/菜单/主题面板＝复用 PPT 的 `PptBottomLeft/Right` 两个 ULW；主栏＝同一个桌面主栏 `Bar` ULW；形状编辑＝`SelectionOverlay` ULW。墨迹在 `Drawpad`（DComp 或 ULW）。共 5 类 HWND，全部是独立顶层分层窗。 |
| 线程 | UI3 侧所有表面（Bar、Ppt*、WhiteboardFreeze、SelectionOverlay、Settings）共用 RenderPipeline 唯一渲染线程；Draw3 有自己的绘制线程与 D3D 设备；主栏输入在 Bar 交互线程上的 UI3 输入 worker。 |
| 跟随视口 | 只有背景跟随：Draw3 绘制线程 → `whiteboardViewportChanged` → `Whiteboard::PublishCanvasViewport` 无锁通道 → Freeze 渲染回调重画相位。主栏/翻页固定在屏幕；形状编辑在平移时被 Draw3 结束焦点。 |
| 主栏是否单例 | 是。`BarUISetClass barUISet` 全局对象，按钮 `clickFunc` 直接写 `barUISet.*` 和全局产品函数；渲染协调器、窗口、输入 worker 的主内容处理器都只有一份。 |
| 已实例化的部分 | `BarContentInstance`（设置组件页预览）是完全独立实例：克隆按钮、`clickFunc` 置空、沙盒状态、自有渲染器，经 `ExternalContext` 画进宿主上下文。但它是“预览/编辑器”，不是可操作产品的主栏。 |
| UI3 能否画进宿主上下文 | 能。`FrameTargetKind::ExternalContext` + `AttachExternalContext` + `NotifyExternalEndDraw`，已有设置页与离屏第二宿主测试两类调用方。限制：渲染器缓存按“上下文 + 代次”绑定；Draw3 与 UI3 用两套不同的 D3D/D2D 设备和线程。 |
| 白板裁剪 | 由 `WhiteboardActive()`（读统一工作区 Committed）驱动：A2 只剩白板按钮（2×2）、隐藏 Freeze/EndShow/Pierce；Select 变“移动”；选择态空页不折叠 Eraser/Geometry；白板按钮显示关闭/返回放映/恢复。 |

---

## 1. 现有白板 UI：窗口、绘制方式、线程、视口跟随

### Files Found

| File | 作用 |
|---|---|
| `UI/Whiteboard/Whiteboard.cppm` | 白板模块导出：业务回调、页状态事务、`Initialize/Shutdown/PublishActive/PublishPageSnapshot/PublishCanvasViewport` |
| `UI/Whiteboard/Whiteboard.cpp` | 白板背景宿主（Freeze 表面）、页快照转发给 PageControl、视口跟随 |
| `UI/Whiteboard/Whiteboard.PatternFollow.h` | 视口通道与点阵/网格相位计算 |
| `UI/PageControl/PageControl.{cppm,cpp}` | 4 个分页 HWND 的唯一 owner；白板复用 `PptBottomLeft/Right` |
| `IdtFreezeFrame.cpp`（仓库 `Inkeys/` 根下） | Freeze 表面提交 `SubmitFreezeSurface` 及“白板持有 Freeze”标志 |
| `IdtMain.cpp`（仓库 `Inkeys/` 根下） | 窗口规格、Draw3 启动、白板模块初始化与回调接线 |
| `IdtState.cpp`（仓库 `Inkeys/` 根下） | 工作区切换事务中对白板/主栏/Freeze 的发布 |
| `Drawing/Draw3/Draw3.WhiteboardModel.h` | 点阵/网格纹理归属常量与 `WhiteboardViewportSample` |

### 1.1 窗口与绘制方式【事实】

- 白板没有自己的“白板窗口”，白板窗口就是 **`WindowRole::Freeze`**：标题用 `WhiteboardWindowTitle`，带应用图标，并挂上白板最小化/关闭/视图回调（`../IdtMain.cpp:4067-4082`，`../IdtMain.cpp:4114`）。overlay 公共样式是 `WS_POPUP` + `WS_EX_LAYERED|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW`（`../IdtMain.cpp:3986-3987`），Freeze 另加 `WS_EX_TRANSPARENT`（`../IdtMain.cpp:4114-4115`）。
- 窗口组固定顺序：`MagnifierHost, Freeze, DrawpadPresentation, Drawpad, PptBottomLeft, PptBottomRight, PptMiddleLeft, PptMiddleRight, Bar`（`Window/Window.cpp:2390-2392`）。`SelectionOverlay` 与 `Setting` 不在这组里。
- **背景**：`Whiteboard.cpp` 持有一个 `BarPageSurface backgroundScene` 和一个 GDI 兼容 `FrameTarget backgroundTarget`（`UI/Whiteboard/Whiteboard.cpp:80-85`）。渲染回调走帧事务（`UI/Whiteboard/Whiteboard.cpp:562`），提交端 `SubmitFreezeSurface(hwnd, &info, true, &ulwFailed)`（`UI/Whiteboard/Whiteboard.cpp:596`），内部就是 `UpdateLayeredWindowIndirect`（`../IdtFreezeFrame.cpp:85-95`）。即**整屏 ULW**。
- 背景内容：`kWhiteboardPatternOwner = Freeze`（`Drawing/Draw3/Draw3.WhiteboardModel.h:27-28`），所以 Freeze 画底色 + 带相位的点阵/网格；若改成 Draw3 归属，Freeze 只画纯色（`UI/Whiteboard/Whiteboard.cpp:208-221`）。
- **翻页/更多菜单/主题面板**：`PageControl` 是 4 个分页 HWND 的唯一 owner，白板复用 `PptBottomLeft/Right`（spec `.trellis/spec/native-desktop/whiteboard.md:7`）。模式枚举 `WorkspaceMode::{Hidden, PptCompact, WhiteboardExpanded}`（`UI/PageControl/PageControl.cppm:37-42`）；白板态只允许点击，不允许拖动、长按、滚轮、记位置（`UI/PageControl/PageControl.cppm:44-61`）。白板状态结构 `WhiteboardState`（`UI/PageControl/PageControl.cppm:853-873`）。每个表面也是 GDI 兼容帧事务 + ULW（`UI/PageControl/PageControl.cpp:1677`、`UI/PageControl/PageControl.cpp:1758`）。菜单和主题面板画在左下同一 HWND 里，不另开 popup（spec `whiteboard.md:8`）。
- 白板的业务回调：上一页/下一页/关闭/换主题由 `Whiteboard::Initialize` 转交 `PageControl::SetWhiteboardCallbacks`（`UI/Whiteboard/Whiteboard.cpp:1234-1259`）；产品侧实参是 `RequestWhiteboardPreviousPage/NextPage/RequestWhiteboardActive(false)/RequestWhiteboardTheme`（`../IdtMain.cpp:4376-4380`）。PageControl 里按控件 id 调用（`UI/PageControl/PageControl.cpp:1084-1089`）。
- **墨迹画布**：Draw3 只启动一次，参数是同一组 `Drawpad` + `DrawpadPresentation` HWND（`../IdtMain.cpp:1578-1581`；`Drawing/Draw3/Draw3.Product.cpp:68-77`）。现代路径是 DComp：`CreateTargetForHwnd` → 根 visual `SetContent(swapChain)`（`Drawing/Draw3/Draw3.TransparentPresentation.cpp:1521-1536`），交换链 `FLIP_SEQUENTIAL` + `CreateSwapChainForComposition`（如 `Drawing/Draw3/Draw3.DrawingController.cpp:18056-18059`）；DComp 起不来时重建窗口链以 ULW 重试（`../IdtMain.cpp:1584-1635`）。
- **主栏**：白板中仍是桌面那个 `Bar` ULW 窗口（见 §2），只是投影不同（见 §5）。
- **形状编辑**：`SelectionOverlay` ULW 窗口（见 §4）。

### 1.2 线程【事实】

- UI3 侧：`RenderPipeline::Client` 固定枚举 `Bar, StartupPreview, PptBottomLeft..PptMiddleRight, Settings, WhiteboardFreeze, SelectionOverlay`（`UI/RenderPipeline/RenderPipeline.cppm:68-79`），注释写明“唯一渲染线程由 RenderPipeline 持有”（`UI/Bar/Bar.Initialization.cpp:241`）。白板背景注册为 `Client::WhiteboardFreeze`（`UI/Whiteboard/Whiteboard.cpp:1263-1264`）。
- UI3 设备：RenderPipeline 自建 D3D11/D2D 设备（`UI/RenderPipeline/RenderPipeline.cpp:210`、`:241`），以 `DeviceEpoch{generation, d3dDevice, d2dDevice...}` 发给各客户端（`UI/RenderPipeline/RenderPipeline.cppm:40-51`）。
- Draw3：独立绘制线程与独立 D3D11 设备（`Drawing/Draw3/Draw3.GraphicsInitialization.cpp:104`）；`Drawing/Draw3/` 目录内没有任何文件引用 `RenderPipeline`（grep 为空）。
- 主栏输入：`Bar::Initialization` 起一个 `interactionThread` 跑 `barUISet.Interact()`（`UI/Bar/Bar.Initialization.cpp:250`），它承载 UI3 输入 worker。

### 1.3 跟随 Draw3 视口【事实】

- 写端：Draw3 绘制线程 `publishWhiteboardViewport`，在 `CanvasBackground::ExternalFreeze` 时发 `{active, moving, page, generation, x, y}` 并去重（`Drawing/Draw3/Draw3.DrawingController.cpp:26900-26925`）→ Host 直转 `runtimeCallbacks.whiteboardViewportChanged`（`Drawing/Draw3/Draw3.Host.cpp:2188-2194`）→ 产品回调 `Whiteboard::PublishCanvasViewport(sample)`（`../IdtMain.cpp:4339-4343`）。
- 读端：`PublishCanvasViewport` 无锁写 `viewportChannel`，仅在 Freeze 归属、非空白纹理且白板激活时 `Request(Client::WhiteboardFreeze)`（`UI/Whiteboard/Whiteboard.cpp:1398-1425`）；渲染回调读取最新样本算相位后重画（`UI/Whiteboard/Whiteboard.cpp:500-530`、`:629-680`）。
- 结果：背景与墨迹是**两个窗口、两条线程、两套设备**，靠“发布视口 → 下一帧重画”跟随。需求文档 §5 已经记下这一点（需求文档 L60）。【推断】这正是需求 §4“背景和墨迹同页、同视口、同帧”在现结构下拿不到硬保证的原因。

### 1.4 工作区切换中的发布顺序【事实，摘要】

`IdtState.cpp` 的工作区事务依次发布 `Whiteboard::PublishExpandedLayoutTarget/PublishPageSnapshot/PublishActive`，以 `BackgroundPrepared/BackgroundMatchesActive` 等真实回执作为门槛，最后 `Bar::SetWhiteboardActive`、`Freeze::SetWhiteboardActive`，退出时清 `SetWhiteboardFreezeSurfaceOwned(false)`（`../IdtState.cpp:4726-4937`）。

---

## 2. 主栏架构

### Files Found

| File | 作用 |
|---|---|
| `UI/Bar/Bar.Main.cppm` | `BarUISetClass` 定义（窗口/按钮/状态/面板/命中/dock 全部成员）与全局导出函数 |
| `UI/Bar/Bar.Main.cpp` | `barUISet` 全局实例；工作区/内容/PPT 等文件级全局与访问函数 |
| `UI/Bar/Bar.Button.{cppm,cpp}` | `BarButtonSetClass`：按钮注册、布局提交、投影；按钮 `clickFunc` |
| `UI/Bar/Bar.MainContent.{cppm,cpp}` | 共享编排：`ResolveMainBarPresentation`、样式解析、批次/目标/悬停提示 |
| `UI/Bar/Bar.ContentInstance.{cppm,cpp}` | 可实例化的预览主栏（设置组件页） |
| `UI/Bar/Bar.RenderLoop.cpp` | `BarRenderLoopCoordinator`、`DrawMainBarContent`、ULW 提交 |
| `UI/Bar/Bar.Initialization.cpp` | 主栏启动、窗口绑定、渲染注册、交互线程 |
| `UI/Bar/Bar.Interaction.cpp` | 主栏输入（指针会话、Seek、dock 拖动等） |
| `UI/Bar/Bar.PresentDecision.cppm` | ULW 映射/全窗替换/失败重试决策（窗口坐标语义） |
| `Other/Other.Config.cppm` | 布局配置 `BarLayoutConfigValues`、`GetBarLayout/ReplaceBarLayout/GetPanelLayout/ReplacePanelLayout` |

### 2.1 单例【事实】

- `export extern BarUISetClass barUISet;`（`UI/Bar/Bar.Main.cppm:1740`），定义在 `UI/Bar/Bar.Main.cpp:470`。
- `BarUISetClass` 本身是普通类，成员都是“每实例”的：`barWindow`、`barButtonSet`、`UIRendering spec`、`FrameTarget specTarget{spec}`（GDI 兼容）、`barState`、`barStyle`、各属性面板、`PanelStack`、dock 原子量、命中快照等（`UI/Bar/Bar.Main.cppm:978-1061`、`:1467-1731`）。测试里确实会另造 owner：`std::make_unique<BarUISetClass>()`（`UI/Bar/Bar.Host.Test.cpp:748`、`:1016`；`UI/Bar/Bar.EraserAttribute.Test.cpp:427`），并用 `CreateBarOffscreenRenderCallback(owner, present)` 渲染（`UI/Bar/Bar.Main.cppm:1773-1776`；`UI/Bar/Bar.RenderLoop.cpp:10246`）。
- 但运行路径大量经由全局名访问：`barUISet` 在 `Bar.Interaction.cpp` 出现 296 次、`Bar.Button.cpp` 41 次、`Bar.State.cpp` 9 次（grep 计数）。
- 文件级全局（非成员）：
  - `Bar.Main.cpp` 匿名命名空间：`currentPageHasContent`、`laserVisibleOnCanvas`、`pptPresentationActive`、`pptSceneState`、`endShowDispatcher`、`whiteboardActive`、`committedChromeScene`、`whiteboardBottomDockRequested`、`whiteboardDockLockActive` 等（`UI/Bar/Bar.Main.cpp:195-230`）。
  - `Bar.Interaction.cpp`：指针会话序号、触摸代次、自动收起上下文等（`UI/Bar/Bar.Interaction.cpp:560-596`、`:947`、`:959`）。
  - `Bar.RenderLoop.cpp`：`unique_ptr<BarRenderLoopCoordinator> barRenderCoordinator`（`UI/Bar/Bar.RenderLoop.cpp:2036-2039`），`BarUISetClass::Rendering()` 只建一个（`UI/Bar/Bar.RenderLoop.cpp:2042-2058`）。
  - `BarAtomic::wait/sustainFlag/renderOnceFlag`（`UI/Bar/Bar.Atomic.cppm:11-19`）。

### 2.2 窗口与渲染循环【事实】

- 窗口：全局 `floating_window`（`Window/Window.Legacy.cpp:21`），角色 `WindowRole::Bar`（`../IdtMain.cpp:4138`）；`InitializeWindow` 只检查它存在并预设 1×1 范围，真实范围由首帧 ULW 提交（`UI/Bar/Bar.Initialization.cpp:277-299`）。窗口消息入队时就固化到布局空间（`../IdtMain.cpp:4101-4110`）。
- 渲染：`BarRenderLoopCoordinator` 以 `Client::Bar` 注册单帧回调（`UI/Bar/Bar.RenderLoop.cpp:9510-9527`）。帧内依次 `WakeAndSnapshot → ApplyDisplayTransition → SubmitTargetsAndLayout → AdvanceAnimationsAndDeriveLayout → PrepareLightingAndDemand → CalculateDirtyAndDrawPresent`（`UI/Bar/Bar.RenderLoop.cpp:1955-1990`）。
- 绘制入口已与宿主解耦：`DrawMainBarContent(state, renderer, dc, mapping, content, probe)` 注释明确“不读取窗口、帧目标或屏幕信息”（`UI/Bar/Bar.RenderLoop.cpp:1984-1990`，定义 `:5817`）；生产调用 `UI/Bar/Bar.RenderLoop.cpp:8738-8743`。
- 提交仍是 ULW 专用：视口裁剪、`pptDst/psize/prcDirty`、直移平移量、`UpdateLayeredWindowIndirect(floating_window, &ulwi)`（`UI/Bar/Bar.RenderLoop.cpp:8890-8963`）；`Bar.PresentDecision.cppm` 的映射元组含 `windowSize/source`（`UI/Bar/Bar.PresentDecision.cppm:30-35`）。
- `BarRenderLoopState` 的成员全是对 owner 成员的引用（`UI/Bar/Bar.RenderLoop.cpp:430-460`），渲染状态跟着 owner 走；`Bar.RenderLoop.cpp` 里直接写 `barUISet` 只有 1 处（`UI/Bar/Bar.RenderLoop.cpp:961`）。
- 颜色选择器等面板也画在同一个 Bar 窗口内，不另建 HWND（`UI/Bar/Bar.RenderLoop.cpp:4802`）。

### 2.3 布局 / 预设配置的存储与共享【事实】

- 持久化：`Inkeys::config` 的 `BarLayoutConfigValues{a1, a2, compactA1, compactA2, extension}`（`Other/Other.Config.cppm:352-364`），读写口 `GetBarLayout/ReplaceBarLayout/GetPanelLayout/ReplacePanelLayout`（`Other/Other.Config.cppm:859-866`）。
- 运行时发布：`BarButtonSetClass` 持 `committedLayout`、按尺寸解析的 `committedSizeLayouts[2]`、`committedPanelLayout`，注释“同时发布完整配置与按尺寸解析的模型，渲染和设置预览只复制当前模型”（`UI/Bar/Bar.Button.cppm:241-252`）。读写 API：`ReadBarLayout/ApplyBarLayout/ReadPanelLayout/ApplyPanelLayout`（`UI/Bar/Bar.Button.cppm:193-204`）。
- 设置预览如何共享：组件编辑器每帧 `buttons.ReadBarLayout()` / `ReadPanelLayout()`，变化时 `instance.SetLayout/SetPanelLayout`（`UI/Setting/Setting.ComponentEditor.cpp:143-172`）。`buttons` 的类型是 `decltype(barUISet.barButtonSet)`，即**直接读全局主栏的已发布布局**（`UI/Setting/Setting.ComponentEditor.cpp:41-42`）。
- 工作区入场位置/方向等另有配置 `config.UI.Bar.Workspace.{Whiteboard,Ppt}.{AutoDockMask,Direction}`（`UI/Bar/Bar.RenderLoop.cpp:9849-9875`）。

### 2.4 命令如何到达产品【事实】

- 按钮动作是 `BarButtonClass::clickFunc` lambda，全部调全局：
  - Select → `ChangeStateModeToSelectionFromButton()`（`UI/Bar/Bar.Button.cpp:295-298`）。
  - Draw → 读全局 `stateMode`，`ChangeStateModeToPen()`，写 `barUISet.barState.drawAttribute/geometryAttribute`，用 `barUISet.TryBeginToggle`（`UI/Bar/Bar.Button.cpp:329-365`）。
  - Eraser / Geometry 同理写 `barUISet.*`（`UI/Bar/Bar.Button.cpp:397-416`、`:449-475`）。
  - Recall/Redo → `barUISet.OpenRecallFromUndo/Redo()`（`UI/Bar/Bar.Button.cpp:506-510`、`:531-535`）。
  - Whiteboard → `DispatchBarWhiteboardButtonAction(WhiteboardRequested(), ..., RequestWhiteboardWindowView, RequestWhiteboardActive, CancelFailedWhiteboardTransitionIfRevision)`（`UI/Bar/Bar.Button.cpp:600-607`）。
  - EndShow → `Inkeys::UI::Bar::RequestEndShow()`（`UI/Bar/Bar.Button.cpp:719`）。
- 全局产品入口声明：`extern StateModeClass stateMode;`、`RequestWhiteboardWindowView`、`ChangeStateModeToSelectionFromButton`、`ChangeStateModeToPen`、`RequestWhiteboardActive`（`../IdtState.h:169`、`:193`、`:238`、`:261`、`:323`）。
- 形状编辑：`ShapeEditorSurface::Impl::Emit` 先看 `actionSink`，为空则 `SubmitShapeUiIntent` → 全局静态 `IntentSender()` → `PublishShapeUiAction`（`UI/Bar/Bar.ShapeEditor.cpp:863-876`、`:515-540`）；`PublishShapeUiAction` / `ProductShapeUiSnapshot` 是 Draw3 产品级单例（`Drawing/Draw3/Draw3.ShapeInteraction.h:167-168`；`Drawing/Draw3/Draw3.Product.cpp:26-33`）。

### 2.5 已实例化 vs 全局（组件编辑器 C2 之后）【事实】

| 部分 | 每实例 | 全局 |
|---|---|---|
| 预览主栏 `BarContentInstance` | 布局模型、沙盒工具模式、按钮克隆（`state=&localState`、`clickFunc={}`）、More/面板开合、相机、动画时钟、`UIRendering`、格式缓存、光照、命中几何（`UI/Bar/Bar.ContentInstance.cpp:2124-2190`、`:440-447`） | 读全局：选择/穿透模式 `GetSelectAndClickThroughMode()`（`UI/Bar/Bar.ContentInstance.cpp:2419`） |
| 共享编排函数 | `ResolveMainBarPresentation`、`Resolve*Style`、`ResolveMainBarBatch`、`ApplyMainBarButtonTargets`、悬停提示（`UI/Bar/Bar.MainContent.cppm:43-165`）——纯函数或显式 state 参数 | — |
| 真实主栏 `BarUISetClass` | 成员都可每实例 | 但动作、交互线程、渲染注册、窗口、工作区与内容事实、PPT 场景、白板 dock 锁都是全局（§2.1） |

- 预览投影时 `whiteboard` 恒为 `false`（`UI/Bar/Bar.ContentInstance.cpp:2420-2422`）；spec 也写明“沙盒默认 IdtPen/软笔，无画布、白板或放映会话……预览不派发真实画布或主栏动作”（`.trellis/spec/native-desktop/settings-component-editor.md:31`）。

---

## 3. UI3 宿主：`FrameTarget` / `ExternalContext`

### Files Found

| File | 作用 |
|---|---|
| `UI/UI3/UI3.Host.{cppm,cpp}` | `FrameTarget`、`FrameTransaction`、坐标映射 |
| `UI/UI3/UI3.HostInput.cppm` | 共享输入邮箱、表面注册、主内容处理器 |
| `UI/Setting/Setting.ComponentEditor.cpp` | `ExternalContext` 生产调用方（设置预览） |
| `UI/Bar/Bar.Host.Test.cpp` | 第二宿主测试（Plain / External / External 无裁剪） |
| `.trellis/spec/native-desktop/ui3-layers.md` | 宿主边界合同 §4 |

### 3.1 能力【事实】

- 三种形态：`GdiCompatibleBitmap`、`PlainBitmap`、`ExternalContext`；后者“调用方提供已处于 BeginDraw 状态的设备上下文；帧目标不创建资源、不 Begin/End/Clear”（`UI/UI3/UI3.Host.cppm:22-30`）。
- `AttachExternalContext(context, generation, w, h)`：上下文或代次变了就先 `Discard()`（通知绘制器清设备缓存）再 `NotifyFrameTargetReady`（`UI/UI3/UI3.Host.cpp:150-169`）。`Discard` 不会替外部上下文 `SetTarget(nullptr)`（`UI/UI3/UI3.Host.cpp:181-182`）。
- 帧：`BeginFrame` 对外部上下文只推可选脏区裁剪，不 Clear（`UI/UI3/UI3.Host.cpp:191-201`）；`EndFrame` 对外部上下文直接返回 S_OK（`:214-222`）；宿主自己 `EndDraw` 后必须 `NotifyExternalEndDraw(hr)`（`:224-227`）。`FrameTransaction::Commit` 对外部上下文只调用提交端（可为空）（`:346-358`）。
- 关闭脏区裁剪时宿主必须自己裁到视口（`UI/UI3/UI3.Host.cppm:50-52`；spec `ui3-layers.md:137`）。
- 内容入口不认识宿主（spec `ui3-layers.md:138`），主栏的 `DrawMainBarContent` 符合（§2.2）。

### 3.2 现有调用方【事实】

- 设置组件页：`FrameTarget target{instance.Renderer(), FrameTargetKind::ExternalContext}`（`UI/Setting/Setting.ComponentEditor.cpp:88`）；自建 `dc`（从 RenderPipeline 的 `d2dDevice`）、`SetTarget(texture.bitmap)`、`BeginDraw/Clear`、`AttachExternalContext`、`BeginFrame`→`paint`→`FinishDrawCommands`→`EndFrame`→`EndDraw`→`NotifyExternalEndDraw`（`UI/Setting/Setting.ComponentEditor.cpp:173-214`）。纹理再作为 ImGui DX11 SRV 合成（`:75-82`）。
- 第二宿主测试：生产路径每帧经 `BarMainBarContentReplay` 把同一帧主栏内容重放进第二宿主（`UI/Bar/Bar.Main.cppm:1756-1771`），测试建 Plain / External / External 无裁剪三种宿主（`UI/Bar/Bar.Host.Test.cpp:3786-3790`、`:298-320`）。这里的设备代次取 `Pipeline::GetDeviceEpoch()`（`UI/Bar/Bar.Host.Test.cpp:3778`），即与主栏同一设备。

### 3.3 把 UI3 画进 Draw3 交换链 backbuffer 或 DComp visual 需要什么【推断】

- API 层面不缺：只要宿主能给出一个处于 BeginDraw 的 `ID2D1DeviceContext`、一个代次号，并在帧尾调用 `NotifyExternalEndDraw`。
- 设备：Draw3 和 UI3 是两套 D3D 设备（§1.2）。若在 Draw3 的 backbuffer 上画，D2D 上下文要来自 Draw3 设备；UI3 渲染器按“上下文 + 代次”建缓存（`AttachExternalContext` 换上下文就整体丢缓存），每个渲染器不能在两套设备间来回切。若在独立 DComp visual / 独立交换链上画，UI3 可继续用 RenderPipeline 设备，但需要在白板窗口的 DComp 树里多挂一个 visual，并且两个设备各自提交，“同帧”不是自动的。
- 线程：UI3 渲染器与主栏状态都在 RenderPipeline 渲染线程上推进（`BarRenderLoopCoordinator`）；Draw3 的 backbuffer 在 Draw3 绘制线程上。画进 backbuffer 意味着跨线程交接或把 UI3 内容绘制挪到 Draw3 线程。
- 输入：输入表面注册键已有 `HWND + contentInstance`，但“今天全部调用方恒为 0”（`UI/UI3/UI3.HostInput.cppm:43-52`；spec `ui3-layers.md:139`）；主内容处理器“同一时刻只有一个”（`UI/UI3/UI3.HostInput.cppm:102-104`）。
- 主栏专属的窗口语义（ULW 视口裁剪、直移、dock 映射、`PresentDecision`）都假定“主栏自己是一个移动的分层窗口”（§2.2、`UI/Bar/Bar.Main.cppm:1612-1639`）。嵌在全屏窗口里时，这一层需要另一种提交与命中映射。

---

## 4. 形状编辑浮条与选择浮层

### Files Found

| File | 作用 |
|---|---|
| `UI/SelectionOverlay/SelectionOverlay.{cppm,cpp}` | 形状编辑宿主：窗口、渲染回调、输入表面 |
| `UI/Bar/Bar.ShapeEditor.cpp` | `ShapeEditorSurface` 内容：手柄、浮条、色板、边数、取色器、意图发送 |
| `UI/Bar/Bar.Scene.cppm` | `ShapeEditorSurface` 接口与 `PresentShapeEditorFrame` |
| `UI/Bar/Bar.ConstructionPrompt.cpp` | 主栏内的构造提示（同样读 `ShapeUiSnapshot`） |
| `Drawing/Draw3/Draw3.ShapeInteraction.h` | `ShapeUiSnapshot`、`ShapeUiAction`、产品级发布/读取 |

### 4.1 定位【事实】

- 窗口：`WindowRole::SelectionOverlay`，`WS_POPUP` + `WS_EX_LAYERED|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW`（`UI/SelectionOverlay/SelectionOverlay.cpp:314-316`）；`Client::SelectionOverlay` 渲染回调，按内容外框 `SetBounds` + `Show`，GDI 兼容 + ULW（`UI/SelectionOverlay/SelectionOverlay.cpp:104-144`）。
- 每帧输入：`ProductShapeUiSnapshot()`、显示器工作区（按图形中心找显示器）、`GetWindowRect(Bar)` → `ShapeEditorSurface::Configure(snapshot, work, bar)`（`UI/SelectionOverlay/SelectionOverlay.cpp:109-117`）。
- 坐标：手柄/外框/浮条锚点都用 `snapshot.canvasOrigin{X,Y} + 画布坐标` 换成屏幕坐标（如 `UI/Bar/Bar.ShapeEditor.cpp:1385-1387`、`:1406-1407`、`:1523-1526`）。`canvasOriginX/Y` 字段默认 0（`Drawing/Draw3/Draw3.ShapeInteraction.h:36`），~~生产代码里没找到对它赋值的地方~~〔2026-12-02 更正：生产赋值在 `Draw3.ShapeRuntimeActions.inl:12–19`，为 Drawpad 客户区屏幕原点减视口〕。
- 浮条避让主栏：主栏屏幕矩形被当作障碍（`UI/Bar/Bar.ShapeEditor.cpp:1397`、`:1408`、`:1093`）；同时用工作区 `safeWork` 夹紧。
- 视口变化：白板平移时，若有焦点图形或编辑器对象，Draw3 先以 `CanvasFocusEndReason::ViewportChange` 结束焦点再平移（`Drawing/Draw3/Draw3.DrawingController.cpp:27079-27089`；枚举 `Drawing/Draw3/Draw3.ShapeRuntime.inl:40-44`）。即编辑浮条目前不需要在平移中跟随视口。
- 白板窗口组最小化时，浮层视为失焦并请求一次 `RequestShapeEditorFocusLoss()`（`UI/SelectionOverlay/SelectionOverlay.cpp:118-126`）。

### 4.2 使用的全局【事实】

- `ProductShapeUiSnapshot()` / `PublishShapeUiAction()` / `SetShapeUiRefreshCallback()`（`Drawing/Draw3/Draw3.ShapeInteraction.h:167-170`；`UI/SelectionOverlay/SelectionOverlay.cpp:329`）。
- 意图发送器是函数内静态单例 `IntentSender()`（`UI/Bar/Bar.ShapeEditor.cpp:515-526`）。
- `GetStateModeSnapshot()` 取当前工具状态算笔宽（`UI/Bar/Bar.ShapeEditor.cpp:1013-1016`）。
- `Window::GetService().Handle(WindowRole::Bar)`、`WhiteboardWindowGroupMinimized()`（`UI/SelectionOverlay/SelectionOverlay.cpp:116-120`）。
- 完成编辑后恢复工具：`QueueInteractionComponentAction(RestoreToolAfterShapeEditing(...))`（`UI/SelectionOverlay/SelectionOverlay.cpp:158-169`）。
- 共享光照订阅里直接 `Request(Client::SelectionOverlay)`（`UI/Bar/Bar.ShapeEditor.cpp:55-67`）。
- 已有的隔离缝：`ShapeEditorSurface::SetActionSink`（`UI/Bar/Bar.ShapeEditor.cpp:2279-2283`）；测试用它截获动作，生产不设置（为空即走全局意图）。

---

## 5. 现有的白板主栏裁剪

【事实】全部由 `WhiteboardActive()` 驱动，它读统一工作区 `GetWorkspaceSceneSnapshot().committed == WorkspaceScene::Whiteboard`（`UI/Bar/Bar.Main.cpp:720-723`）。

| 规则 | 锚点 |
|---|---|
| A2 投影：白板中 `{whiteboardTwoTwo = featureEnabled, freezeVisible = false, endShowVisible = false}`，Pierce 也不显示 | `UI/Bar/Bar.A2.cppm:48-53` |
| 白板按钮：尺寸按 A2，功能关闭则隐藏，白板中为 Selected | `UI/Bar/Bar.MainContent.cpp:53-57` |
| 选择态空页折叠只在非白板发生（Eraser/Geometry 不隐藏） | `UI/Bar/Bar.MainContent.cpp:28-30`、`:42-49` |
| Select 按钮在白板中显示“移动”（`barMove` / `MoveLabel`） | `UI/Bar/Bar.MainContent.cpp:105-110` |
| 白板按钮文案：关闭白板 / 返回放映 / 恢复白板 | `UI/Bar/Bar.MainContent.cpp:132-139`；`UI/Bar/Bar.Button.cpp:1175-1188` |
| 投影输入汇总（读白板、PPT、内容、激光、Freeze、设置可见、More 等全局） | `UI/Bar/Bar.Button.cpp:968-1033` |
| Draw3 侧同口径的紧凑判定 `ShouldCompactDrawpadBar(whiteboard, …)` | `Drawing/Draw3/Draw3.PresentationState.h:110`；调用 `UI/Bar/Bar.Button.cpp:978-979` |
| 进入白板时按配置自动停靠/居中 | `UI/Bar/Bar.RenderLoop.cpp:9805-9882` |
| 白板 dock 锁、底栏请求 | `UI/Bar/Bar.Main.cpp:725-753`；`UI/Bar/Bar.RenderLoop.cpp:2829-2830`、`:9803` |
| 白板中按下主栏时收起白板菜单 | `UI/Bar/Bar.Interaction.cpp:1062-1064`、`:1523-1524` |
| 键盘：穿透模式下 X 在白板不清空；白板最小化/切换中为模态 | `UI/Bar/Bar.KeyboardShortcuts.cppm:222`、`:317-320` |
| 底部 inset 按白板/PPT/最小化 | `UI/Bar/Bar.Main.cpp:646-652` |

- 需求文档说“白板去除主按钮是样式候选，不是已冻结外观”（需求文档 L54）。代码里**没有**白板专属“去掉主按钮”的裁剪【事实，grep `WhiteboardActive` 在 `Bar/` 下只有上表这些命中】。

---

## 6. 缝隙与阻碍

### 6.1 (a) 在白板窗口里托管第二个主栏实例

已有缝隙【事实】：
- `BarUISetClass` 可以多次构造，离屏测试已这么做，并能用 `CreateBarOffscreenRenderCallback(owner, present)` 驱动渲染（§2.1）。
- 主栏内容绘制入口与宿主解耦（`DrawMainBarContent`），第二宿主测试已证明同一帧内容能画进 `ExternalContext`（§3.2）。
- 共享编排函数、布局读取 API、`BarContentInstance` 都已存在，配置共享可沿“读已发布布局”路线（§2.3）。
- 输入表面注册键预留了 `contentInstance`（§3.3）。

阻碍【事实 + 推断】：
1. **全局 `barUISet` 写死在动作里**：按钮 `clickFunc` 写 `barUISet.barState`、`barUISet.TryBeginToggle` 等（§2.4）。第二实例的按压若触发 `clickFunc`，会改桌面主栏的面板开合状态。【推断】
2. **交互只有一份**：`Bar.Interaction.cpp` 文件级指针会话全局 + 296 处 `barUISet`；UI3 主内容处理器同一时刻只能有一个（`UI/UI3/UI3.HostInput.cppm:102-104`）。
3. **渲染注册只有一个 `Client::Bar` 槽位**，`barRenderCoordinator` 也是单个静态（§2.2）。RenderPipeline 客户端是固定枚举（`UI/RenderPipeline/RenderPipeline.cppm:68-79`）。
4. **提交路径是 ULW 专用**（`floating_window`、视口裁剪、直移、`PresentDecision`），不适用于“画进全屏窗口的一块区域”（§2.2）。dock、直移、底栏吸附的大量原子量是“窗口移动”语义（`UI/Bar/Bar.Main.cppm:1612-1731`）。
5. **布局读取口挂在全局实例上**：设置预览读的是 `barUISet.barButtonSet.ReadBarLayout()`；配置写回经 `ApplyBarLayout` 也在这个对象上（§2.3）。两个真实主栏都持有 `BarButtonSetClass` 时，谁是配置发布者需要明确。【推断】
6. `BarContentInstance` 虽是独立实例，但定位是预览/编辑：克隆按钮无动作、沙盒状态、`whiteboard` 恒 false（§2.5）。直接拿来当白板主栏会缺少真实动作、属性面板业务和撤回 chrome。【推断】

### 6.2 (b) 按环境隔离动作

阻碍【事实】：
- 工具与工作区命令都是进程级全局：`stateMode`、`ChangeStateModeTo*`、`RequestWhiteboardActive`、`RequestEndShow`（§2.4）。没有“命令目标/环境”参数。
- 主栏状态事实来自全局：`WhiteboardActive()` 读统一工作区；`CurrentPageHasContent/LaserVisible/PptPresentationActive` 是 `Bar.Main.cpp` 文件级原子量（`UI/Bar/Bar.Main.cpp:212-229`、`:565-590`）。桌面与白板两个实例若同时存在，读到的是同一组事实。
- 形状编辑：`PublishShapeUiAction` / `ProductShapeUiSnapshot` 是产品级单例，快照身份含 `workspace/pageId/pageIndex`（`UI/Bar/Bar.ShapeEditor.cpp:498-509`），但发送口只有一个静态 `IntentSender()`。需求文档已点明“真实形状编辑仍有全局产品调用，不能把‘可以复用绘制’当成‘动作已隔离’”（需求文档 L54）。
- 已有的局部隔离点：`ShapeEditorSurface::SetActionSink`（§4.2）；`BarContentInstance` 的 `clickFunc={}` + `Activate` 沙盒（§2.5）；PageControl 的 `WorkspaceInputPolicy` 按模式区分能力（`UI/PageControl/PageControl.cppm:44-61`）。

### 6.3 其他风险【推断】

- **同帧**：背景（Freeze ULW，UI3 设备与线程）与墨迹（Drawpad DComp/ULW，Draw3 设备与线程）现在靠视口发布跟随（§1.3）。若背景并入白板窗口但仍在 UI3 线程，同帧仍需跨线程交接；若并入 Draw3 帧，需求文档 §5 已记下平移退回整帧的风险（需求文档 L60）。
- **形状编辑跟随视口**：目前平移会结束编辑（§4.1），所以“编辑控件用同一视口定位”的需求在现代码里实际上没被考验过；`canvasOriginX/Y` 生产恒为 0〔2026-12-02 更正：实际有赋值，为 Drawpad 客户区屏幕原点减视口，`Draw3.ShapeRuntimeActions.inl:12–19`，本句推论不成立〕，等于假设画布窗口原点在屏幕 (0,0)。【未核实】多显示器或白板窗口不在主屏原点时是否成立。
- **PageControl 被 PPT 与白板共用**：同一批 HWND 和 `SurfaceState` 在两种模式间过渡（spec `whiteboard.md:7`、`:30`）。白板翻页改进白板窗口后，PPT 侧仍需这些 HWND。
- **窗口组/置顶**：白板现在的根是 Freeze 窗口，组内 9 个 HWND（§1.1）；需求文档 §6 要求“只抬根”（需求文档 L65-67）。新白板窗口若取代 Freeze 作为任务栏锚点，最小化/关闭/Shell 全屏回调目前挂在 Freeze 规格上（`../IdtMain.cpp:4067-4082`）。
- **设置预览共享配置**：spec 要求预览不读实时偏好、不派发真实动作（`settings-component-editor.md:31`、`:136`）。若引入白板主栏实例，设置预览仍应只读已发布布局，不与白板实例耦合。

---

## Related Specs

- `.trellis/spec/native-desktop/whiteboard.md` — 白板 UI/线程所有权（L5-15）、场景与底栏（L29-36）、三工作区交接（L77-92）、背景归属与视口跟随（L197 起）。
- `.trellis/spec/native-desktop/ui3-layers.md` — UI3 四层与宿主边界合同（§4，L87-200）。
- `.trellis/spec/native-desktop/settings-component-editor.md` — 预览实例、共享编排、`MainBarPresentationInput` 新增两项（L26-53）。
- `.trellis/spec/native-desktop/rendering-and-ui.md` — UI3 原生窗口候选与真实回执（whiteboard.md L92 引用）。
- `.trellis/spec/native-desktop/shapes.md` — 形状编辑与构造。

## External References

- 无（本次为纯内部调查）。

## Caveats / Not Found

- `canvasOriginX/Y` 的生产赋值没找到；是否有意恒为 0 需与 Draw3 负责人确认。 〔2026-12-02 更正：生产赋值在 `Draw3.ShapeRuntimeActions.inl:12–19`（Drawpad 客户区屏幕原点减视口），此条不成立。〕
- 白板与桌面是否在 Draw3 内用同一个 `Drawpad` HWND、只换活动文档槽：从 `StartProduct` 只接一组 HWND（§1.1）和需求文档 L30 推得，未逐行追 Draw3 的工作区切换。
- 没有评估 ULW → 同窗合成后对 Win7/无 DComp 路径的影响，也没有评估 Independent Flip。
- 未运行任何构建或测试。
