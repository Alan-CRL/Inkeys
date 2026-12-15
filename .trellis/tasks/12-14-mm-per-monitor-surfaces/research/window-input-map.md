# 每屏窗口：窗口层与输入层改动面（2026-12-15 调查，行号为当日工作树）

## A. 窗口创建与角色
- **规格（`IdtMain.cpp`）**：
  - 覆盖尺寸取主屏：4183-4188。
  - `MagnifierHost` 4216-4238，`MagnifierChild` 4240-4252，`AddOverlayWindow` 4254-4319。
  - `DrawpadPresentation`：4348-4350。`DefWindowProcW`，`bindMessages=false`，`LAYERED|TRANSPARENT`（4265-4271）。
  - `Drawpad`：4351-4364。`DrawpadMsgCallback`，发布 `createdDrawpadHwnd`。
  - 服务启动 4427-4449；全局 `drawpad_window` 4434（声明在 `Window.Legacy.cpp:22`）。
- **角色不能多实例**：
  - 角色枚举 `Window.cppm:25-40`，共 12 个固定角色；`Service::Handle(role)` 只返回一个 HWND（`Window.cppm:603`）。
  - `Start` 拒绝同一角色的第二份规格（`Window.cpp:235`）；`CreateDynamic` 遇到已存在的句柄也拒绝（4773）。
- **按角色索引的存储（`Window.cpp`）**：
  - 索引：`RoleIndex`/`RoleCount`（54-64）。
  - 成员：`presentationRevisions_` 4879、`candidateRetirements_` 4883、`surfaceSnapshots_` 4885、`specs_` 4891、`configured_` 4892、`records_` 4900、`rootRaiseEdges_` 4904、`safetyOverrides_` 4918、`intentVersions_` 4925、`commandFailureActive_` 4928。
  - 呈现租约用 64 位掩码（585-601），`candidateMailbox_` 也按角色（604-641）。
  - `EnvironmentWindowSnapshot::surfaces[RoleCount]`（`Window.cppm:482`）。
- **依赖枚举顺序或名称表的地方**：
  - `IsPpt`/`IsUiPopup` 按 `PptBottomLeft..Bar` 区间判断（81-90）；`OverlayChainPosition`（~92-100）；`CanChangeChainRole`（4842-4860）；`OverlayRootRole`（368-379）；`overlayCreationOrder`（1511）。
  - 名称表 2548；`rootNames` 与 `static_assert`（2732-2735）；`GroupRoles`（2457-2459）。
  - 定格排除列表 `filterRoles` 有 `static_assert(size==9)`（`IdtMagnification.cpp:91-102`）。
- **不占角色槽的先例**：白板候选窗口用独立记录 `candidateRecord_`/`candidateNative_`（4894-4899，1620 使用）。
- **副屏画布对的两种做法**：
  - (a) 固定数量的追加枚举（`DrawpadSecondary0..k`，放在 `Whiteboard` 之后），同步改名称表与 `static_assert`，总数须小于 64。
  - (b) 仿照 `candidateRecord_` 建每屏画布记录的旁表。

## B. 按单对画布设计的服务策略
- **Owner 链**：
  - 启动时在 1548-1585 建立，动态创建在 4777-4800。
  - 现链：`DrawpadPresentation` 的 owner 是 `MagnifierHost`，`Drawpad` 的 owner 是 `DrawpadPresentation`，PPT 窗口与主栏的 owner 是 `Drawpad`（1570-1571）；设置窗口也可能以 `Drawpad` 为 owner（734-791）。
  - **风险**：主栏只以主屏 `Drawpad` 为 owner，与副屏 `Drawpad` 没有 owner 关系，Win32 不保证主栏一定在副屏画布之上，需实机验证。
- **置顶**：
  - `RaiseEnvironmentRoot`（2674-2714）只提升根窗口，被 owner 的窗口自动跟随；`RefreshOverlayGroup` 2774-2779。
  - PPT/桌面环境读自 Drawpad 规格的 `pptPresentationActive`（2500-2502）。
  - `PrepareDraw3WindowTopmost` 写死 3 个角色（`IdtMain.cpp:1564-1570`）。
- **穿透与选择态**：
  - 服务侧：`SetClickThrough`（723-727、4375-4412）；`WorkspaceInput` 只遍历单对（3121-3132）。
  - 可见性：`ApplyDrawpadSurfaceVisibility`（4616-4732，单对的 Primary/Presentation/Hidden，只在主窗口释放捕获）；`ApplyDrawpadHandoff`（4591-4614）。
  - 产品侧：`SyncDrawpadClickThrough`（`IdtState.cpp:1129-1142`）。
  - 改法：命令带画布对序号，或在 owner 线程按组批量执行。
- **NonRude 与区域**：`EnsureCanvasPolicy`（2838-3040）用固定的 `std::array<…,2>`（2865-2867），只遍历单对（2931、2944、2952）。显示器已按 HWND 解析（2965-2969），所以逻辑本身可以逐窗口工作，数组须扩到 2N。
- **工作区事务**：
  - 类型：`WorkspaceWindowPolicy`（`Window.cppm:203-215`）；`WorkspaceWindowPrepared`（222-231）只有一对表面和单个 `targetMonitor`/`monitorBounds`/`dpi`。
  - `ApplyPrepareWorkspacePolicy`（3133-3214）只选一块屏；`Current()` 只校验这一块屏（3152-3160）。
  - `PrepareGeometry`（3166-3189）；`CapturePrepared`（3204-3211）；`WorkspacePreparedMatches`（3110-3119）。
  - `ApplyCompleteWorkspacePolicy`（3215-3251）只对单对设置可见性（3228-3243）。
  - 改法：`WorkspaceWindowPrepared` 改为 (表面, 显示器) 列表，`Current()` 逐屏校验；PPT 以放映屏那一对为目标，其他对隐藏。
- **`ApplyDrawpadBounds`**（4734-4769）用两窗口的 `DeferWindowPos` 移动这一对，再重新应用画布策略。`SetBounds(Drawpad)` 有特判（4349-4374）；新增的 `RequestSetBounds`（`Window.cppm:645`、`Window.cpp:5189`）。
- **`CaptureCommandSnapshot`**（3296-3370）：画布标志在 3306-3307；`SetDrawpadSurfaceVisibility`/`SetBounds(Drawpad)` 捕获这一对（3358-3360）；工作区命令还捕获区域与 NonRude（3330-3336）；回滚 3393-3516。
- **白板与 PPT 的显隐**：
  - `ApplyDesktopGroupVisibility`（3050-3074）遍历 `GroupRoles`。
  - `CaptureGroupIdentity` 2457-2485；`PlanWhiteboardWindowOperations`（`Window.cppm:248-267`）。
  - `ApplyCancelPointerCapture`（3076-3090）只覆盖 Drawpad 与弹出窗口。

## C. Draw3 Host 启动与目标
- **启动路径**：`Host::Start`（`Draw3.Host.cpp:5266-5272`）调用 `Impl::Start`（4289）。其中 `hwnd = desktopTarget.primary`（4293）。随后 `RegisterEnvironmentTarget` → `window.AttachExternal(hwnd)`（4365-4376）→ `InitializeInputProducers(hwnd)`（4900-4964）。
- **`EnvironmentTarget`**（`Draw3.EnvironmentTarget.h:151-157`）：`workspace`、`primary`、`auxiliary`、`kind`、`generation`。
- **`EnvironmentTargetTable`**（184-258）只有 `desktop_`/`whiteboard_` 两槽加 `active_`。启动后可以注册，但同一环境的新目标会顶替旧目标或成为其 `next`（194-202），不会并存；`reservedTarget` 检查在 5244-5245。
- **Host 单例**：`window` 1274；`graphics`/`renderer`/`sessions` 1387-1389；`stylus` 1395；`environmentTargets` 1424。
- **产品交接**：`IdtMain.cpp:1664-1671` 的 `desktopTarget` 用 `drawpad_window`、`Handle(DrawpadPresentation)`、`WindowGeneration(Drawpad)` 构造，传给 `StartProduct`（`Draw3.Product.cpp:135-160`）；样式回调只接受主 Drawpad（`IdtMain.cpp:4468-4476`）。
- **白板注册**：`IdtState.cpp:5233` 注册，5078 注销。
- **显示消息**：`Host::ForwardMessage`（5841-5868）只处理活动目标与预留目标的 HWND。

## D. 输入
- **绑定**：`AttachExternal`（`Draw3.WindowControl.cpp:950-954`）→ `BindExternalWindow`（984-1085）。设置单一 `window_`，在该 HWND 上装平板属性，提交客户区尺寸。
- **只有一份的每窗口状态（`WindowControl.cppm`）**：`pointerContacts_` 449、`mouseInput_` 490、`window_` 517、`externalWindow_` 523、`monitorDrawingScales_` 603、`inputCoordinator_` 635。
- **消息路径**：`DrawpadMsgCallback`（`Product.cpp:525`）→ `EnvironmentTargetMsgCallback`（496-520）→ `ForwardProductMessage`（285-300）→ `Host::ForwardMessage` → `HandleExternalMessage`（1144-1151）。**第二个 HWND 的消息一律交给 `DefWindowProcW`**（1147-1149）。
- **WM_POINTER**：3776-3779 → `HandlePointerContact`（1605），按收到消息的窗口做 `ClientToScreen` 换算；`WM_POINTERCAPTURECHANGED` 在 3677。笔和触摸靠隐式捕获，后续消息一直发给落下所在的窗口。
- **鼠标兼容**：
  - 3620-3636 → `HandleCompatibilityMouse`（1827-1850），保留带符号的客户区坐标（1836-1837），`SetCapture(window)` 在 1848，失败按捕获丢失处理（1849）。
  - 捕获丢失会取消这一笔（3637-3644）。持有捕获时，落笔窗口会继续收到客户区外的坐标，所以每个窗口有了自己的状态后，跨屏鼠标笔画可以成立。
- **RTS 模式下的鼠标**：窗口消息只管理光标样本与白板捕获（4156-4170）。
- **触控板**：只用于白板平移；`StartTouchpadNavigation`（1295-1312）、DM 视口（515）。
- **RTS**：
  - 创建：`RealTimeStylusInput`（`Draw3.RealtimeStylus.cppm:29-62`）。`Initialize` 依次 `CoCreateInstance`（2879）、`put_HWND`（2895）、`SetAllTabletsMode`（2907）、`AddStylusSyncPlugin`（3033）、`put_Enabled`（3050）；Host 在输入 owner 线程创建（`Host.cpp:4920-4935`）。
  - 换窗迁移：`Host.cpp:5275-5345`，由 `ServiceInputOwner` 驱动（1638-1675）。
  - **多个实例可以并存**：状态按实例保存（`attachedWindow_` 2056-2057 与每实例闸门）；`rtsDisplayRevision`（54）是进程级的，`NotifyRtsDisplayChanged`（3209）会通知所有实例。先例：接触测量自检会与产品同时跑第二个 RTS（`input-and-ink.md:858-863`）。
  - **接触键**：目前按 (`tabletContextId`, `contactId`)，只在一个实例内唯一（609-720）。多实例共用协调器时须加入窗口序号。
- **RTS 不能接收窗口外的落下**：唯一的区域控制 `put_WindowInputRectangle` 未使用，而且只限本窗口客户区；按文档，窗口内落下的一笔会继续采集到抬笔，即使移出矩形。所以每个窗口一个 RTS。

## E. 假定只有一个 Drawpad HWND 的产品代码
- **`IdtState.cpp`**：
  - 设置窗口 owner：190-210、233-247。
  - `ReleaseFatalDraw3Surfaces` 879-900；`LogDraw3PresentationFailure` 986-994；`TraceSelectionWindowState` 1032-1085。
  - `SyncDrawpadClickThrough` 1129-1142；`ApplyReadyDrawpadSurface` 1144+（成对快照在 1166-1167）；`IdtWindowsIsVisible.drawpadWindow` 1468-1474。
  - `ResolveCanvasHostBounds` 452-476；`RequestCanvasHostFollow` 1726-1760。
  - 离开白板时的 `SetBounds` 5645-5664；`policy.canvasBounds` 5805；白板事务 5155-5160 与 5220（`WindowGeneration(Drawpad)`）。
- **`IdtMain.cpp`**：
  - `PrepareDraw3WindowTopmost` 1564-1570；`StartDraw3ProductWithFallback` 与旧版重建 1649-1720；隐藏测试 1771-1860。
  - `RefreshWindowHandles` 4430-4437；样式回调 4468-4476。
  - 宿主退出时的隐藏与捕获检查 4716-4740；显示订阅与 `RequestCanvasHostFollow` 3884-3898。
- **PageControl**：窗口以 Drawpad 为 owner；放映屏跟随在 `PageControl.cpp:954-975`。
- **主栏**：以主 Drawpad 为 owner；只有一个笔宽上下文（`Bar.Layout.cppm:93-392`、`Bar.RenderLoop.cpp:5597,8442`）。
- **定格（`IdtMagnification.cpp`）**：`BuildCurrentFilterList` 89-121 是写死的 9 角色排除列表，须加入副屏画布；目前只有一组宿主覆盖一块屏；`MagnifierHost` 是画布链的根 owner。

## 单窗口跨屏的临时实现：须撤回的行
- **`IdtMain.cpp`**：
  - 4189-4194：`spanCanvas`/`canvasSpan`。
  - 4222-4229：放大镜宿主改写。
  - 4244-4246：`magnifierChildSpec` 宽高；恢复为 `SM_CXSCREEN` / `SM_CYSCREEN - 1`。
  - 4281-4288：画布规格的位置与尺寸改写。
- **`IdtState.cpp`**：465-472 是 `virtualBounds` 分支，453 的注释一并改；保留放映屏与主屏的逻辑（462-464、473-475）。
- **`Window.cpp`**：4754-4764，`ApplyDrawpadBounds` 移动 Mag 宿主。
- **`IdtMagnification.cpp`**：157-162 `SubmitSource`，恢复为 `{0, 0, CX-1, CY-1}`。
- **单窗口内的每屏标尺**（窗口只覆盖一块屏时不生效）：`Draw3.Host.cpp:3669-3700`、`WindowControl.cppm:131-140, 297-298, 603`、`WindowControl.cpp:2186-2196`、`DrawingController.cpp:27157-27170`。可删除，或改作每目标标尺（设计 §5）。
