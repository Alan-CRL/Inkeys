# Research: P8 白板每屏窗口改动面（多屏 6）

- **Query**：白板窗口生命周期与 owner 链、Draw3 白板呈现与背景 DPI、视口与平移、翻页与存储（含副屏设备墨迹丢失路径）、写死 Desktop 的附属目标代码点、风险与最小实施顺序。
- **Scope**：internal（只读调查，未改源码）
- **Date**：2026-12-15
- **行号说明**：行号取自 2026-12-15 09:34 的工作树。调查期间 `Draw3.DrawingController.cpp`、`Draw3.Host.cpp`、`Draw3.Environments.cppm`、`Window.cpp` 仍在被并行修改（行数在增长，偏移约 +10～+30 行）。请以文中的函数名或 lambda 名为准，行号只作定位参考。

## 0. 结论速览

- 白板窗口目前只有一个：角色 `WindowRole::Whiteboard`，无 owner，带 `WS_EX_APPWINDOW`，几何为主屏 `rcMonitor`。窗口状态机由 `WhiteboardNative`（`Window.Whiteboard.inl`）维护，产品侧事务由 `WhiteboardEnvironmentSwitch`（`IdtState.cpp:5040`）驱动。
- 副屏现有的全部“附属目标”机制，即窗口旁表、产品发布、Host 会话、输入挂接、DrawingController 作用域交换，都已经通用到“任意 HWND + 设备键”。但每一层都有一处写死 Desktop 或透明覆盖层，第 5 节逐条列出。
- `withTargetScope` 已经把渲染资源组、呈现会话、设备运行态和帧状态整体换入。在副屏作用域内，`RefreshCanvasBinding` 与 `UpdateCanvasViewBinding` 天然会给白板 `OpaqueWindow` 目标设置背景主题。背景缺的只有 DPI：`CompositeFinalRegions` 与 `syncWhiteboardPattern` 固定使用 `configuration_.dpiScale`。
- 平移现在是单实例：一个 `canvasPan`、一张 `gestureContacts`，只作用于主作用域的 `ActiveCanvas`，视口记忆只按页序号保存。
- **墨迹丢失风险**：白板保存、逐笔追加、退出保存都只截取运行态所属设备，在主作用域下就是默认设备。`EvictWhiteboardPage` 用“只有默认画布的空页 + 空运行态”整页替换，会静默丢掉同页的其他设备画布和 `inactiveDevices`。桌面有 `PageHasSecondaryInk` 防护，白板没有。

## 1. 白板窗口：创建、显示、隐藏、最小化与关闭

### 1.1 角色、样式与几何

| 位置 | 内容 |
|---|---|
| `Window.cppm:25-40` | 角色枚举共 12 个固定角色，`Whiteboard` 排在最后。`Service::Handle(role)` 一个角色只返回一个 HWND。 |
| `Window.cppm:234-241` `EnvironmentWindowExStyle` | 凡是 `role == Whiteboard`，一律强制加 `WS_EX_APPWINDOW`，并去掉 `NOACTIVATE`、`TOOLWINDOW`、`TOPMOST`。`Drawpad`、`DrawpadPresentation` 则强制加 `NOACTIVATE \| TOOLWINDOW`。 |
| `Window.cpp:4343-4376`（`Execute` 中的 `command.whiteboardIdentity` 分支） | 按需创建白板窗口。`spec.style = WS_POPUP\|WS_SYSMENU\|WS_MINIMIZEBOX`，`exStyle = WS_EX_APPWINDOW \| (command.enabled ? WS_EX_NOREDIRECTIONBITMAP : 0)`（4349-4350）。几何取 `WhiteboardMonitorBounds`（4355），然后调用 `CreateDynamic`。 |
| `Window.Whiteboard.inl:17-23` `WhiteboardMonitorBounds` | `MonitorFromPoint({0,0}, PRIMARY)` 的 `rcMonitor`。 |
| `Window.cpp:4920-4968` `CreateDynamic` | 白板走 `else if (!IsSetting && role != Whiteboard)` 之外的分支，所以 `owner = nullptr`（4949）。 |
| `Window.cpp:1726-1999` `CreateWindowFor` | 白板窗口固定绑定 `whiteboardNative_`，候选窗口绑定 `candidateNative_`（1735）。窗口过程固定为 `WhiteboardWindowProc`（1770），`lpParam = board`（1880），并设置 `board->fullscreen = shellFullscreen_`（1863-1866）。 |
| `IdtMain.cpp:4301-4327` | 白板规格模板：`windowProc = EnvironmentTargetMsgCallback`（4306），另有 `whiteboardIntent`（4307-4312）和 `whiteboardCursor`（4313-4326）。产品没有设置 `whiteboardGeometryChanged`。 |
| `Window.Whiteboard.inl:241-251` | 收到 `WM_DPICHANGED`/`WM_DISPLAYCHANGE` 时，重新加载抓手光标，并把窗口重设到主屏 `rcMonitor`。 |

### 1.2 owner 链、任务栏与 Alt+Tab

- 白板不属于桌面 owner 链（Mag → DrawpadPresentation → Drawpad → PPT/Bar），见 spec `whiteboard.md:245`。根置顶对白板不生效：`RaiseEnvironmentRoot` 在 `environment == Whiteboard` 时返回 `EnvironmentInactive`（`Window.cpp:2811`）。
- 任务栏按钮只有白板自己一个，最小化时也保留（spec `whiteboard.md:268`）。Shell 全屏标记只针对这一个 HWND：`ITaskbarList2::MarkFullscreenWindow`（`Window.ShellFullscreen.h:150-166`，`WhiteboardTarget` 在 48-52）。
- 设置窗口可以以白板为 owner：`RequestSettingOwner` 见 `Window.cpp:846-865`，`PrepareSettingZOrder` 见 867-883。`DestroyDynamic(Whiteboard)` 在设置窗口仍以白板为 owner 时拒绝销毁（4976-4986）。
- 进入白板时隐藏的是桌面组 `GroupRoles`（Mag、DrawpadPresentation、Drawpad、四个 PPT 窗、Bar），见 `Window.cpp:2581-2583`，由 `ApplyDesktopGroupVisibility` 执行（3175-3199）。`WhiteboardWindowMode()` 就是 `desktopGroupHidden_`（896-899）。在这个模式下，`Show` 命令会拒绝白板和设置以外的角色（4398）。
- 项目已经依赖“owner 最小化时 owned 窗口被系统隐藏”的行为，见 `Window.cppm:253` 的注释：“离开时设置窗口必须先改挂，否则会随白板最小化被系统藏起”。

### 1.3 状态机与原生意图（`Window.Whiteboard.inl`）

- `WhiteboardNative`（25-299）：
  - 状态机 `WhiteboardWindowMachine`（`Window.cppm:303-372`）；
  - `BeginTransition`（156）、`SetView`（168-176，用 `ShowWindow` 设置 `SW_SHOWMINNOACTIVE`、`SW_SHOWNOACTIVATE` 或 `SW_HIDE`）、`ApplyTransition`（178-192，进入 Shown 时调用 `SetForegroundWindow`）、`FinishTransition`（194-212）；
  - `Dispatch`（214-298）：`SC_MINIMIZE/RESTORE/CLOSE`、`WM_CLOSE`，以及 iconic 状态翻转的 `WM_SIZE`，都解码成意图交给产品（263-284）；`WM_SETCURSOR` 由策略回调决定（227-232）。
- 服务命令 `WhiteboardTransition` 只认唯一的白板 HWND 和代次（`Window.cpp:4321-4338`）。
- 候选窗口重建，即 `RecreateWithoutRedirectionStyle` 路线，由 `ApplyWhiteboardCandidate` 处理（`Window.cpp:4147-4269`）：
  - 候选按原规格去掉 `WS_EX_NOREDIRECTIONBITMAP` 后创建（4156-4194）；
  - `Commit` 时交换 `whiteboardNative_` 与 `candidateNative_`、交换记录，再销毁旧 HWND（4237-4266）。

### 1.4 产品侧事务 `WhiteboardEnvironmentSwitch::Impl`（`IdtState.cpp:5040-5523`）

- `Prepare`（5372-5403）：
  1. 取窗口快照。
  2. 进入白板时调用 `RequestEnsureWhiteboardWindow({route == Composition}, ...)`（5389-5391）；重建时走候选窗口；离开时直接用快照里的旧 HWND。
- `StartNative`（5344-5371）：调用 `RegisterEnvironmentTarget(Target(*board))`（5349），白板目标为 `{Whiteboard, hwnd, nullptr, OpaqueWindow, generation}`（5117-5121）；然后执行 `BeginShow/BeginMinimize/BeginClose`，再 `StartHost`。
- `PollHost`（5404-5451）把 Host 的 T 阶段映射为窗口步骤 `WindowSteps`（5244-5316），步骤顺序见 `PlanWhiteboardWindowOperations`（`Window.cppm:248-267`）：
  - 进入：ShowDestination = `HideDesktop, ApplyBoard`；PrepareCommit = `MoveSetting`；回滚 = `RestoreDesktop, RestoreSetting, RestoreBoard`。
  - 离开：`MoveSetting, ApplyBoard, ShowDesktop`，然后 `MoveSetting, RaiseDesktop`。
- `Committed` 时执行 `Native(Commit)` 或 `Candidate(Commit)`（5438-5448）。关闭提交后，`ReleaseBoard`（5152-5183）先注销目标，再 `RequestDestroyWhiteboardWindow`；最小化只提交、保留窗口。

### 1.5 白板控件宿主

- `WhiteboardControlsHost`（`Draw3.WhiteboardControlsHost.h`）在绘制线程把控件光栅进 `presentation_.SceneTarget().upperLayers` 的 `Controls` 层。
- 输入注册：`registerControlsInput` 调用 `controlsHost->RegisterInput(&presentation_.SceneTarget())`（`DrawingController.cpp:24885-24892`），条件是 `activeWorkspace == Whiteboard` 且 `presentation_.Target().kind == OpaqueWindow`。
- 布局：`controlsHost->Changed/Prepare(layer, client, configuration_.dpiScale, ...)`（37653、37658）。UI 倍率取主屏（`WhiteboardControlsHost.cpp:37-50`）。
- 每个会话都有自己的 `SceneTarget`，也就各有独立的 `upperLayers` 和 `inputRouter`。副屏会话的 `upperLayers` 是空的。

### 1.6 每屏增加 owned 副屏白板窗口：需要什么，能复用什么

**需要新增或修改**

- **不能直接用 `WindowRole::Whiteboard` 走 `CreateWindowFor`**：
  - `EnvironmentWindowExStyle` 会强制加上 `WS_EX_APPWINDOW`，窗口就有了任务栏按钮；
  - 会绑定 `whiteboardNative_`，并换上 `WhiteboardWindowProc`，覆盖主白板的 `spec` 和 `fullscreen`（`Window.cpp:1735, 1770, 1863-1866`）。
- **也不宜照搬副屏画布对的 `Drawpad` 规格**：`IsCanvas(role)`（`Window.cpp:67-70`）会套用画布策略，即 NonRude 属性加底行裁剪区域（`ApplySecondaryCanvasPolicy` 5123-5149），而且样式是分层、穿透的覆盖层。
- **副屏窗口规格**：`WS_POPUP`，`WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE`，owner 为主白板 HWND。`WS_EX_NOREDIRECTIONBITMAP` 须与主白板一致，因为建窗后不可更改，选路依赖这个样式（`TransparentPresentation.cpp:3940-3954`）。`windowProc = EnvironmentTargetMsgCallback`，不能用 `WhiteboardWindowProc`。
- **激活**：Draw3 对已挂接的附属窗口返回 `MA_NOACTIVATE`（`Draw3.WindowControl.cpp:2327-2329`）。快捷键走全局低级钩子（`Input/KeyboardShortcuts.cpp:167`），不要求白板处于前台。不过 `Bar.KeyboardShortcuts.cppm:315-336` 会在前台窗口变化时重置路由代次，`whiteboardMinimized` 也只看主白板（320-321）。
- **成组显隐**（Win32 行为见“外部参考”）：
  - owner 最小化时系统会自动隐藏 owned 窗口；owner 被 `SW_HIDE` 时则不会。
  - 进入白板（窗口隐藏创建，T3 才显示）、关闭（`SetView(false)` 发出 `SW_HIDE`）、回滚和候选重建的 `PrepareCommit`（隐藏旧窗）这几处，都要显式同步副屏窗口。
  - owner 被销毁时，系统会连带销毁 owned 窗口。所以候选重建 `Commit`（`Window.cpp:4237-4266`）会把挂在旧 HWND 上的副屏窗口一起销毁，必须先改挂或重建。`DestroyDynamic(Whiteboard)` 与 HideAll 销毁序（2046-2050）也须先退休副屏窗口，先例是 `DestroyDynamic(DrawpadPresentation)` 中的 `DestroySecondaryCanvases`（4975）。
- **首帧门**：主白板在 T2 隐藏准备首帧，T3 才显示。副屏会话由 Host 在产品发布之后才建立，所以副屏窗口必须等首帧呈现后再显示。现有门 `SetSecondaryCanvasPresented` 会豁免带 `WS_EX_NOREDIRECTIONBITMAP` 或 `WS_EX_LAYERED` 的窗口（`SyncSecondaryCanvases` 中的 `paintable`，`Window.cpp` 约 5476）。DComp 路线的白板副屏也恰好带 `NOREDIRECTIONBITMAP`，因此这条豁免规则不能直接沿用。

**可复用（模式或代码）**

| 机制 | 位置 | 复用方式 |
|---|---|---|
| 旁表记录（不占角色槽） | `SecondaryCanvasRecord`（`Window.cpp:5024-5032`）；`CreateWindowFor(..., alternate)`（1726-1731） | 照此另建白板副屏旁表 |
| 按身份对齐：增、删、移屏 | `ApplySecondaryCanvasPairs`（5293-5365）、`MoveSecondaryCanvas`（5261-5291） | 可复用逻辑；owner 与规格须替换 |
| 线程安全快照、首帧登记 | `PublishSecondaryCanvasSnapshot`（5081-5101）、`SetSecondaryCanvasPresented`（606） | 可复用 |
| 消息循环末尾的按键收敛与 250 ms 重试 | `SecondarySyncKey`/`ReadSecondarySyncKey`/`SyncSecondaryCanvases`（5034-5041、5410-5436、5438-5511）；循环入口 1597-1599 | 模式可复用；输入键改为“主白板可见、非 iconic、不处于隐藏准备阶段” |
| 产品侧期望集合（全部在场屏去掉宿主屏，白板宿主即主屏） | `ResolveSecondaryCanvasRequests`（`IdtState.cpp:475-497`）、`UpdateSecondaryCanvasPairs`（514-558，带每秒重发） | 计算逻辑可直接复用；调用点为 1843 与 5625 |
| 发布给 Draw3 | `PublishSecondaryCanvasTargets`（`IdtState.cpp:561-590`） | 需按工作区发布 Whiteboard + OpaqueWindow |
| 抑制 | `SetSecondaryCanvasesSuppressed` 与 `SecondaryCanvasesSuppressed`（469-473）；白板模式时 `ReadSecondarySyncKey` 自动抑制（5429） | 桌面副屏在白板期间继续保持隐藏，不必改 |

## 2. Draw3 如何呈现白板

### 2.1 OpaqueWindow 目标与呈现路线

- 目标结构 `EnvironmentTarget{workspace, primary, auxiliary, kind, generation}`（`Draw3.EnvironmentTarget.h:151-157`）。白板目标为 `OpaqueWindow`，且不能带 auxiliary（`PresentationSessions::Create` 271-272）。
- `EnvironmentTargetTable`（184-258）只有桌面和白板两个槽，加一个 `active_`。副屏目标不进这张表，走 `SecondaryCanvasTarget` 列表（`Draw3.Host.h:565-570`）。
- 选路：
  - `SelectWhiteboardRoute`/`CreateWhiteboardRoute`（`EnvironmentTarget.h:128-147`）决定路线；
  - `TransparentPresentationController::Initialize` 对 `OpaqueWindow` 会清掉 `preferredMode` 与 `requireMode`（`TransparentPresentation.cpp:3867-3872`），再按窗口是否带 `WS_EX_NOREDIRECTIONBITMAP` 选择 DComp、`OpaqueHwndFlip` 或 `OpaqueWin7Sequential`（3940-3954）。
  - 因此 Host 的 `InitializeSecondaryTarget` 传入的 `requiredMode = *desktopMode` 对白板目标会被忽略，选路完全由窗口样式决定。
- 呈现：
  - `PrepareManualCanvas`（3378-3425）把 `Whiteboard` 或 `OpaqueWindow` 当作 board 处理，不进入选择态 ULW 分支。
  - DComp 滚动只在 `CanPresentScroll()` 成立时生效（4656-4661）。`presentSecondaryTargets` 不传 `scroll` 参数（`DrawingController.cpp` 约 35946），副屏一律按整帧或脏区呈现。

### 2.2 背景栈

- `CanvasContentRef.background`（`WhiteboardBackground`，`Draw3.Background.cppm`）包含底色与图案两个来源。`SetTheme` 位于 `UpdateCanvasViewBinding`（`Environments.cppm:1001-1038`），只在 `workspace == Whiteboard && window.kind == OpaqueWindow` 时设置（约 1031-1034）。
- 绘制：`CompositeFinalRegions` 从 `presentation_.SceneTarget().canvasViews.front()` 取栈，调用 `DrawBackgroundStackUnder(stack, view.viewport, configuration_.dpiScale, rects)`（`DrawingController.cpp:24308-24319`）。在副屏作用域内，`presentation_` 已被换成副屏会话，所以取到的是副屏视图和副屏视口。
- `syncWhiteboardPattern`（25403-25425）在主作用域按 `configuration_.dpiScale` 计算图案键与来源修订，变化时整帧重合成。这两个量都是 Run 的局部变量，不在 `TargetFrameState` 里。
- 图案参数：`MakeWhiteboardPatternParams`（`Draw3.WhiteboardPattern.h:59-78`）。`stepPx = 24 DIP × dpiScale`，相位为 `fmod(canvasHalf - viewport, step)`，画布宽高取 `renderer.viewportWidth/Height`（`RendererPattern.cpp:63-85`）。资源组切换后，宽高已经是副屏的值。

### 2.3 图案间距使用的 DPI

- `configuration_.dpiScale = CreateStrokeModelConfiguration(QueryCompatibleWindowDpi(windowHandle))`（`Draw3.Host.cpp:4888`）：Host 启动时取桌面 Drawpad 的 DPI，之后不再更新。白板背景、控件布局（37653、37658）、清空粒子等都用这个值。
- 每屏 DPI 已有两个来源：
  1. `window_.MonitorDrawingScalesSnapshot()` 中 `bounds == binding.bounds` 那一项的 `1/dipPerPixelX`（Host `PumpDisplayScale` 3823-3851，只在显示器数 ≥ 2 时填充）；
  2. `secondaryDeviceDescriptors_[key].scaleFactor`（`DeviceForSecondary`，`DrawingController.cpp:23941-23963`）。
- 主目标是白板窗口，位于主屏，可以继续用现值。不过这个现值是启动时的桌面 DPI，运行中缩放改变后不会跟随（属于既有行为）。

## 3. 白板视口与平移

### 3.1 视口存放位置

- **权威视口**：每个设备画布 `InkCanvas::Viewport()` 各存一份，即每页、每设备各一份。
- **会话侧表** `WhiteboardViewportMemory`（`Environments.cppm:520-543`），挂在 `environments_.whiteboard.viewports`（596），**只按页序号** `size_t page` 记录：
  - 写入：`rememberWhiteboardViewport`（`DrawingController.cpp:25224-25229`）写的是 `environments_.ActiveCanvas()->Viewport()`。调用点有：翻页前 34372；离开或停放白板 33579、33786；平移提交后 29453。
  - 读取：只有冷读安装 `SettleWhiteboardPageLoad` 用到，它只恢复默认设备画布（6146-6148）。
  - 清空：`ResetSlots` 时清空（`Environments.cppm` 约 698）。
- **新建设备画布**：`DrawingEnvironments::SetActiveDevice`（643-668）在当前页缺少该设备画布时，按**默认设备画布的视口**新建（655-656）。只有当前页会创建，其他页要等成为当前页、再次进入作用域时才会创建。
- 存盘：`CaptureCanvasTail` 写出所属设备画布的视口（1765-1802）；读回时 `SettleWhiteboardPageLoad` 侧表优先。

### 3.2 平移如何应用

1. **接触登记**：移动模式下的 Down 经 `processCommand` 进入 `HandleSelectionDown(input_, handle, true, activeWorkspace, canvasPan, CanvasPanScaleFromSnapshot(window_.CanvasPanDisplayContextSnapshot()), ...)`（29167-29169，函数体在 5996-6027），再由 `canvasPan.Register` 登记到共用的 `gestureContacts`（`CanvasPanInput::Register` 约 5578-5625）。副屏 Down 也会进入这里，因为 `processCommand` 是在 `withTargetScope(target)` 中执行的（29214）。但 `canvasPan` 不记录接触属于哪个目标；接触键带目标别名（`CanvasTouchKey` 5167-5190），目标可以从 `handle.record->DownSnapshot().target` 读到。
2. **每帧推进**：`updateCanvasNavigation`（29302-29463）在主作用域调用（36952）。
   - 它执行 `canvasPan.Step(..., TargetSize())`，再对 `page->FindCanvas(environments_.ActiveDevice())` 调用 `canvasPan.ApplyToCanvas(*canvas, delta, commitViewport)`（约 29424-29437）。
   - `commitViewport` 即 `beginViewportRefresh(..., PanShift, &next)`（31592+）。它调用 `RefreshViewportL2`（约 2872）：先 `SetViewport`，然后 `TryShiftL2` 搬移 L2 并移动**当前资源组**的环形原点（`SurfaceGroup::l2Origin`，`Renderer.cppm:846`）。
   - 最后执行 `rememberWhiteboardViewport`、`RefreshCanvasBinding`。
3. **精确视口**：精确位置按画布指针记忆（`ExactViewportFor`/`exactCanvas_`，5836-5876），不同设备画布本来就互不干扰。
4. **DComp 滚动**：只在 `panShiftMayScroll && presentation_.CanPresentScroll()` 时使用（`panShiftMayScroll`/`scrollAnchor` 声明在 31590-31591）。这两个是 Run 局部变量，不在 `TargetFrameState` 里。
5. **显示标尺**：`canvasPan.ObserveDisplay(CanvasPanScaleFromSnapshot(window_.CanvasPanDisplayContextSnapshot()))`（29306）取主窗的 `SpeedEraserDisplayScale`（`WindowControl.cpp:2724-2728`）。`window_.SetTouchPanActive(...)`（29360）只作用于主窗。

### 3.3 “只平移手势起始屏”需要改为按目标或按设备的内容

- **平移批次的目标**：以首个 Pan 接触的 `DownSnapshot().target` 为准。其他目标的接触应作为 Suppressed，只跟踪到终态。`ApplyToCanvas` 与 `beginViewportRefresh` 要放进 `withTargetScope(panTarget)` 内执行，`ActiveCanvas`、L2 环形原点、`tileReadiness`、`panCachePhase`、`postStop*` 这些状态随作用域交换。`TargetFrameState`（35513-35551）已经包含后面这几项。
- **`panShiftMayScroll` 与 `scrollAnchor`**：要么并入 `TargetFrameState`，要么副屏一律整帧呈现。
- **`canvasPan` 的 `scale_`**：Register 与 ObserveDisplay 时都要换成起始屏的 DPI。现在一旦取到的标尺变化，会触发 `Stop("display-metric-changed")`（约 5571）。
- **`WhiteboardViewportMemory`**：键改为 `(page, DeviceKey)`。设计文档写的是 `(pageGuid, DeviceKey)`，现实现以页序号为键。`rememberWhiteboardViewport` 在副屏作用域里调用时，会用副屏视口覆盖主屏那一页的记录。
- **翻页、冷读、停放**：每个设备画布都要恢复自己的视口。目前冷读只恢复默认设备（6148），而冷页本来也只有默认设备画布，见第 4 节。
- **`stopCanvasNavigation`**：翻页、命令、Resize 等场景下，现在只停止唯一的那个 `canvasPan`（27095-27103）。

## 4. 翻页与存储，以及副屏设备墨迹

### 4.1 翻页流程（`DrawingController.cpp` 约 34290-34466，NextPage/PreviousPage/SetPage）

1. `rememberWhiteboardViewport`（34372）和 `ExtendWhiteboardThemes`。
2. 对每一页调用 `saveWhiteboardPage(index, leaving…)`（约 34376-34382）。
3. 目标页是冷页时，`beginWhiteboardLoad`（25511-25528）读盘，读完后由 `consumeWhiteboardCompletions`（25537-25617）经 `SettleWhiteboardPageLoad`（6110+）安装，安装时只装默认设备画布（6146-6155，`ReplacePage`），再发出内部 `SetPage`。
4. 热页：
   - `stopCanvasNavigation("page-change")`，`currentPageIndex_ = target`（34402-34403）；
   - 主作用域 `RefreshCanvasBinding`；
   - `historyGpuCache.DiscardHotPreimages/DiscardCompositionCache`（34409）；
   - 对其他页执行 `CountedWhiteboardEviction`（34412-34419）；
   - `resetGpuForPageSwitch` 与 `startProgressivePageRestore`（34431+），这两步只针对主目标。
5. **副屏目标没有翻页钩子**：`secondaryFrameStates` 不会被标记 `viewportRefreshPending`（其设置点只在 35611、35669、35763、35853、35879 附近）。副屏会继续显示旧页的 L2，直到下一次刷新。

### 4.2 存储与驱逐

| 路径 | 位置 | 多设备行为 |
|---|---|---|
| 页修订推进 | `markPresentationMutation`（25206-25210） | 白板中执行 `++whiteboardPages[currentPageIndex_].revision`；在副屏作用域内同样推进 |
| 整页保存 | `saveWhiteboardPage` → `SaveWhiteboardPage`（1922-1946）→ `BuildWhiteboardSaveRequest`（1832-1881）→ `CaptureCanvasTail(page, runtime)`（1765-1802） | 截取 `runtime.device` 对应的画布。主作用域下 `runtimes[index]` 是默认设备运行态，所以只存默认设备 |
| 逐笔追加（C1.6b） | `submitStrokeAppend`（30848+）用 `CaptureStrokeForAppend`（1805-1829，固定 `kDefaultDeviceKey`） | 主路径以 `passTarget == 0` 把关（39228），跨屏分段以 `pending.target == 0` 把关（约 38975） |
| 页驱逐 | `EvictWhiteboardPage`（837-874） | 用 `InkPage empty(guid)`，只建默认画布，并以 `runtimes[page] = CanvasPageRuntimeState{}` 整页替换。**其他设备画布与 `inactiveDevices` 被静默丢弃**。驱逐资格只看页修订和确认修订，而确认的内容只有默认设备 |
| 驱逐触发点 | 翻页 34412-34419；保存回执 25596、25610；离开或停放白板 `evictParkedWhiteboard`（25483-25489；调用点 33669、33839、36363） | 离开白板（最小化、关闭、去 PPT）后，等默认设备写盘确认就会驱逐。回到白板时副屏墨迹已经没有了 |
| 退出 | `SaveWhiteboardAtExit`（3297-3320，调用点 31028） | 只存各页的默认设备。桌面退出留档会把附属设备页写进布局（`desktopInkLayout` 24714+），白板没有对应路径 |
| 清空 | `clearCurrentPage` 走 `ApplyCanvasClearDocument`（约 4351-4386，保留 `inactiveDevices`，只清本设备）；`CommitWhiteboardClear`（约 3270-3280）只把默认设备的清前快照写进 Clear | 桌面的“一并清副屏”只对 Desktop 生效（33914、33997） |
| 重做清空 | `ApplyCanvasClearDocument` 的 continuation 分支对 `continuation->page` 执行 `ReplacePage`（约 4358-4364）。`CaptureClearRedoContinuation`（738-764）复制的是整页，包含捕获时的全部设备画布 | 其他设备画布会回到捕获时的状态，而运行态保留当前的 `inactiveDevices`。是否会不一致尚未验证 |
| 整页替换时搬运副屏画布 | `CarrySecondaryCanvases`/`CarrySecondaryRuntime`（1006-1031） | 只在桌面的 `restoreCurrentPageFromSnapshot`（32650-32665）与另一处（约 32698）使用。白板冷读和驱逐都没有用到 |
| 桌面防驱逐（对照） | `EvictDesktopPage` 中的 `PageHasSecondaryInk`（996-1002、1036-1038） | 桌面页只要有副屏墨迹就保持常驻。白板没有这项防护 |

- **白板重建路径会写错设备**：`requestWhiteboardRecreation` 分支（36610 起）在主作用域对 `active` 中的全部笔画调用 `CommitRuntimeStoredStrokeCpu`（约 36612-36633），不按 `runtime->target` 过滤。副屏上的笔画会以副屏客户区坐标写进默认设备画布。
- **结论**：今天白板没有任何副屏设备画布。白板期间附属集合为空，`initializeStroke` 也拒绝非 Desktop 的副屏 Down。一旦 P8 允许在副屏书写，上表的驱逐、离开、退出三条路径都会静默丢失副屏墨迹。PRD 要求“不得静默丢弃”，最小防护可以照搬桌面：白板页有非默认设备墨迹时不驱逐，在 `EvictWhiteboardPage` 入口检查 `PageHasSecondaryInk`。退出时只能保存默认设备，副屏墨迹在多设备读写完成前（子任务 8）仍会丢失，这一过渡状态需要记录。

## 5. DrawingController/Host 中为附属目标写死 Desktop 的位置

| # | 位置 | 现状 | 白板需要 |
|---|---|---|---|
| H1 | `Draw3.Host.cpp:3988-3995` `DesktopPresentMode` | 只在 `presentation.Target().workspace == Desktop && kind == TransparentOverlay` 时返回模式 | 主目标是白板（OpaqueWindow）时也要允许建立副屏会话 |
| H2 | `Host.cpp:3997-4045` `InitializeSecondaryTarget` | 没有 `desktopMode` 就返回 false；固定 `requireMode` 与 `requiredMode = *desktopMode`（4006-4007） | 白板目标不传 `requiredMode`，路线由窗口样式决定；`target.mode` 应取 `session.ActiveMode()` |
| H3 | `Host.cpp:4048-4132` `ApplySecondaryTargets` | 初始化与“后端变化则重建”都以 `desktopMode` 为条件（4087、4096、约 4103）；`SecondaryTarget.mode` 默认 `UlwDirtyRect`（1405） | 按目标工作区分别判断 |
| H4 | `Host.h:563-570`、`Product.h:51-53` 注释 | 写明附属目标 `workspace == Desktop`，白板期间为空集合 | 更新合同 |
| P1 | `IdtState.cpp:469-473` `SecondaryCanvasesSuppressed` | 只要不是已提交的 Desktop 就抑制 | 桌面副屏保持现状；白板副屏另设条件，例如已提交 Whiteboard 且不在切换中 |
| P2 | `IdtState.cpp:561-590` `PublishSecondaryCanvasTargets` | 写死 `EnvironmentTarget{Desktop, drawpad, presentation, TransparentOverlay, gen}`（581-582） | 白板时发布 `{Whiteboard, board, nullptr, OpaqueWindow, gen}` |
| W1 | `Window.cpp:5293-5365` `ApplySecondaryCanvasPairs` | owner 为主 `DrawpadPresentation`，要求主 Drawpad 存在 | 白板副屏另建旁表，owner 为主白板 |
| W2 | `Window.cpp:5180-5220` `CreateSecondaryCanvas` | 照抄 Drawpad 与 DrawpadPresentation 规格，另带放大镜 | 白板副屏用独立规格（见 1.6） |
| W3 | `Window.cpp:5410-5511` `ReadSecondarySyncKey`/`SyncSecondaryCanvases` | 镜像主 Drawpad 的显隐与穿透；白板模式时抑制（5429） | 白板副屏跟随主白板显隐和 iconic 状态 |
| D1 | `DrawingController.cpp:27367-27378` `initializeStroke` | `down.target != 0` 且 `activeWorkspace != Desktop` 时拒收；激光与图形工具一律拒收 | 放行 Whiteboard；激光与图形维持现状（PRD 只要求形状编辑浮条按目标，属于后续步骤） |
| D2 | `35775-35778` `secondaryPassesAllowed` | 只允许 Desktop。`secondaryWorkPending`、`serviceSecondaryRefresh`（35866+）、`presentSecondaryTargets`（35903+）都依赖它 | 放行 Whiteboard（绑定目标的工作区须与 `activeWorkspace` 一致） |
| D3 | `35638-35664` `latestSecondaryOperationTarget` | 非 Desktop 返回 0，白板撤回不跨设备 | 放行 Whiteboard（共用撤回） |
| D4 | `34251` `stackRequired` | 只有 Desktop 按目标栈重做 | 同上 |
| D5 | `33914-33923`、`33997-34001` 清空 | 只有 Desktop 会一并清副屏，以及“主屏空、只清副屏” | 白板清空也要覆盖所有设备 |
| D6 | `35725-35728`、`34197`、`25347` 清空留底 | `restoreSecondaryClearStash` 与 `canUndo` 只对 Desktop 生效 | 白板撤回清空 |
| D7 | `35798-35802` `restoreHiddenSecondaryPages` | 只对 Desktop 生效（桌面留档隐藏页专用） | 白板不需要 |
| D8 | `38893` 跨屏笔分段 | 只对 Desktop 生效 | D1 也要求白板跨屏拆段，属于子任务 7 |
| D9 | `24885-24892` `registerControlsInput` | 没有 `currentTargetOrdinal == 0` 判断。它在 `processCommand`（29104）中调用，而 `processCommand` 在副屏作用域内执行。副屏白板会话同为 `OpaqueWindow`，会把控件注册到副屏的 `SceneTarget` | 只在主作用域注册 |
| D10 | 约 36610-36633 白板重建提交循环 | 不按 `runtime->target` 过滤（见 4.2） | 附属目标的笔画按取消处理，或在其作用域内提交 |
| D11 | `24317`、`25419`、`37653/37658` | 背景、图案键、控件布局固定用 `configuration_.dpiScale` | 背景按目标 DPI（第 2.3 节）；控件只在主屏 |
| D12 | `25224-25229`、29302-29463、`31590-31591` | 视口记忆、平移、滚动呈现只有一份 | 见第 3.3 节 |
| D13 | 34290-34466 翻页 | 不通知副屏 | 标记所有 `secondaryFrameStates[*].viewportRefreshPending/forceFullPresent`，并在作用域内重绑视图 |
| D14 | `25403-25425` `syncWhiteboardPattern` | 主题与图案变化只让主目标 `forceFullPresent` | 副屏同样需要整帧重绘 |
| D15 | `EvictWhiteboardPage` 837-874 | 没有 `PageHasSecondaryInk` 防护 | 见第 4 节 |

`withTargetScope`（35601-35637）、`swapTargetFrameState`、`runInSecondaryTarget`（35666）和 `clearSecondaryTargets`（35677）本身不判断工作区；`DeviceForSecondary`（23941）按显示器身份分配设备键。桌面与白板中同一块屏得到同一个 `DeviceKey`，两者属于不同文档，互不冲突。

## 6. 风险与建议的最小实施顺序

### 6.1 风险

1. **owned 窗口的系统行为**：owner 最小化会隐藏 owned 窗口，owner 被销毁会连带销毁 owned 窗口，owner 被 `SW_HIDE` 则不会隐藏它们。候选重建（`Window.cpp:4237-4266`）、关闭（`ReleaseBoard`）、回滚这三处都可能留下或误删副屏窗口。
2. **首帧可见性**：DComp 白板副屏带 `NOREDIRECTIONBITMAP`，会被现有首帧门豁免。若在会话建立前就显示，可能露出桌面或旧帧。主白板的首帧状态机（T2 隐藏准备、T3 显示）不覆盖副屏。
3. **副屏任务栏与全屏**：Shell 全屏标记只针对主白板（`ShellFullscreen.h:150-166`）。副屏白板非 TOPMOST，副屏任务栏是否压在上面需要实机验证。
4. **设置窗口 z 序**：设置窗口和副屏白板都是主白板的 owned 窗口，二者互为兄弟，相对次序没有保证。设置窗口拖到副屏时可能被遮住。
5. **焦点与快捷键**：附属窗口返回 `MA_NOACTIVATE`。若窗口没有 `WS_EX_NOACTIVATE`，点击仍可能因 `SetForegroundWindow` 或系统行为而激活。快捷键路由会在前台变化时重置（`Bar.KeyboardShortcuts.cppm:325-333`）。
6. **静默丢失**：见第 4 节，涉及驱逐、离开或停放、退出、重建提交四条路径。
7. **性能**：
   - `withTargetScope` 每次进入都会对**全部白板页**执行 `SetActiveDevice` 和 `SwitchPageDevice`（`Environments.cppm:643-668`），开销为 O(页数 × 目标数)，首次还会为每页建立空运行态。
   - 副屏刷新是同步整页重放（`serviceSecondaryRefresh` → `restoreResizedHistory`，35879-35883），没有概览渐进恢复。
   - 翻页、平移时副屏没有 DComp 滚动增量。
8. **平移跨屏接触**：多指分落两块屏时，`canvasPan` 是单批次，必须规定只接受起始屏的接触。
9. **DPI**：`configuration_.dpiScale` 只取启动时的一个值。副屏 DPI 来源 `MonitorDrawingScales` 在显示器数少于两块或回退快照时为空，需要兜底。
10. **并行改动**：调查期间多个文件仍在变化，开工前须按函数名重新定位。

### 6.2 建议的最小实施顺序（每步保证单屏及开关关闭时行为不变）

1. **先加数据防护**：
   - `EvictWhiteboardPage` 遇到 `PageHasSecondaryInk` 时不驱逐；
   - 白板重建提交循环跳过 `target != 0`；
   - `registerControlsInput` 只在主作用域执行。
   
   这些改动在副屏启用前就安全，不改变单屏行为。
2. **窗口层**：
   - 新建白板副屏旁表与命令（Request、Snapshot），用独立规格：owner 为主白板，TOOLWINDOW、NOACTIVATE，NOREDIRECTIONBITMAP 与主白板一致，`windowProc` 为 `EnvironmentTargetMsgCallback`。
   - 实现成组显隐同步：跟随主白板的可见、iconic 和 Shown 状态，并加首帧门。
   - 在主白板销毁或候选提交前先退休副屏窗口。
3. **产品层**：白板已提交且不在切换中时，用 `ResolveSecondaryCanvasRequests` 的屏集合请求白板副屏，并按 Whiteboard/OpaqueWindow 发布给 Draw3；桌面副屏的抑制逻辑保持不变。
4. **Host**：把 `DesktopPresentMode` 推广为按主目标工作区决定能否初始化；白板目标不使用 `requiredMode`，`mode` 记录会话实际选中的模式。
5. **DrawingController 放行**：处理 D1–D6、D13、D14，即书写、刷新与呈现、跨设备撤回、重做、清空，以及翻页和主题变化时的副屏刷新。
6. **视口与平移**：`WhiteboardViewportMemory` 改为 `(page, DeviceKey)`；平移批次锁定起始目标，并在其作用域内执行 `ApplyToCanvas`、`beginViewportRefresh` 与视口记忆；`canvasPan` 的标尺改用起始屏的值。
7. **背景按目标 DPI**：在作用域内用目标 DPI 覆盖 `configuration_.dpiScale`，照 `targetSizeOverride_` 的写法实现。
8. **光标与形状编辑浮条**：放在最后，PRD R6、R7 要求按目标。
9. **门禁**：在单屏或开关关闭的条件下重跑 `--draw3-whiteboard-window-test`、`--draw3-whiteboard-storage-test`、`--draw3-whiteboard-pattern-test`、`--draw3-pan-shift-test`、`--draw3-pan-scroll-test`、`--draw3-pan-scroll-swapchain-test`、`--draw3-environment-retarget-test`。这些参数都在 `IdtMain.cpp` 中出现。

## 相关 spec

- `.trellis/spec/native-desktop/whiteboard.md`：§3.1 窗口（245-249）、§3.4 任务栏（266-272）、移动模式平移（187-197）、C2b 平移增量（206-211）。
- `.trellis/spec/native-desktop/canvas-pan.md`：平移合同。
- `.trellis/spec/native-desktop/draw3-integration.md`：环境宿主与目标事务。
- `.trellis/tasks/12-14-mm-per-monitor-surfaces/research/p3-window-layer-report.md`、`engine-multitarget-map.md`、`window-input-map.md`：副屏画布对的先例与引擎多目标改动面。

## 外部参考（Win32 行为，来自已知文档，本次未联网核对）

- [Window Features: Owned Windows](https://learn.microsoft.com/windows/win32/winmsg/window-features#owned-windows)：owned 窗口总在 owner 之上；owner 被销毁时自动销毁；owner 最小化时隐藏。
- [Extended Window Styles](https://learn.microsoft.com/windows/win32/winmsg/extended-window-styles)：`WS_EX_TOOLWINDOW` 不出现在任务栏和 Alt+Tab 中；`WS_EX_APPWINDOW` 强制出现在任务栏；`WS_EX_NOACTIVATE` 点击时不激活。
- [ITaskbarList2::MarkFullscreenWindow](https://learn.microsoft.com/windows/win32/api/shobjidl_core/nf-shobjidl_core-itaskbarlist2-markfullscreenwindow)：按窗口逐个标记；对副屏任务栏的效果未验证。

## Caveats / Not Found

- 没有找到白板专用的多设备 UInk 读写路径（属于子任务 8）；白板 `PagedInkStore` 每页只有一个画布。
- 重做清空的 continuation 整页替换在多设备下是否会让其他设备画布与运行态不一致，只做了静态推断，未验证。
- 副屏任务栏、owned 窗口与设置窗口的 z 序、焦点等系统行为均未实机验证。
- 行号会随并行修改漂移，见文首说明。
