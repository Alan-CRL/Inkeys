# Research: 显示器感应、窗口几何、DPI 适配、主栏/PPT 控件定位与设置·显示器页

- **Query**: 为“多显示器绘图基础支持”规划，调查 Inkeys.Display 的快照/订阅与刷新触发、进程 DPI 感知、各顶层窗口的放置与尺寸、主栏位置/拖动/吸底/缩放、PPT 控件定位、设置·显示器页与“重启生效”开关模式、现有主屏假设。
- **Scope**: internal（只读代码 + `.trellis/spec`）
- **Date**: 2026-12-14
- 路径均相对仓库根 `D:\Project\Inkeys\Repo\Inkeys`。`Inkeys/` 是工程目录（IdtMain.cpp、Inkeys.vcxproj），`Inkeys/Inkeys/` 是模块目录（Display、Window、UI、Drawing…）。

---

## 0. 速览

- `Inkeys.Display` 已逐屏枚举（EnumDisplayMonitors + DisplayConfig + EDID + 任务栏），快照含所有显示器的 bounds/workArea/有效 DPI/方向/主屏标记/virtualBounds，并有 generation 与串行订阅。**感应层本身已具备多屏能力**；单屏假设全部集中在消费者一侧（几乎都调用 `snapshot->Primary()`）。
- 进程为 **Per-Monitor v1**（manifest `PerMonitorHighDPIAware` + `SetProcessDpiAwareness(PROCESS_PER_MONITOR_DPI_AWARE)`），所有坐标为物理像素；只有 MessageBox 临时切到 PMv2 线程上下文。
- 画布 `Drawpad`/`DrawpadPresentation` 创建时按**主屏像素尺寸**放在 (0,0)，生产代码**没有**在显示变化后改它们的位置/尺寸；白板窗口固定主屏 `rcMonitor`，`WM_DPICHANGED/WM_DISPLAYCHANGE` 时重新贴回主屏。
- 主栏坐标是“当前显示器局部坐标 + monitorOrigin”；目标显示器 = PPT 场景显示器（放映窗所在屏）或主屏。拖动被夹在**拖动开始时的显示器 bounds** 内，**用户无法把主栏拖到另一块屏**；只有进入 PPT（放映在副屏）时主栏会随场景换屏，离开时回到进入前的屏。
- PPT 四个分页窗一律按**主屏**布局（`LayoutMonitor()` 取 `Primary()`），与主栏的“PPT 场景屏”不一致。
- 设置·显示器页目前只有“暂不支持多显示器绘图”提示 + 每屏只读信息卡；“重启生效”开关的既有模式是 `ToggleRow(..., note = RestartRequired)` + 写 `Inkeys::config` + `QueueConfigWrite()`，运行期从 `configOnce` 读取。

---

## 1. `Inkeys.Display`（`Inkeys/Inkeys/Display/Display.cppm` / `Display.cpp`）

### 1.1 公开 API 与数据

| 项 | 位置 | 说明 |
|---|---|---|
| `ChangeReason { Startup, Display, Device, Settings, Manual, Taskbar, TaskbarVisibility }` | Display.cppm:20 | 刷新原因；`Taskbar*` 只重采任务栏，不重新枚举显示器 |
| `MonitorInfo` | Display.cppm:140 | `handle`(HMONITOR)、`deviceName`(`\\.\DISPLAYn`)、`bounds`、`workArea`、`pixelWidth/Height`、`effectiveDpiX/Y`、`taskbarThicknessPx`、`taskbar`(edge/autoHide/exposure/dockTopPx)、`orientation`、`primary`、`fallback`、`targetIndex`、`edid`、`physicalSize` |
| `Snapshot` | Display.cppm:161 | `generation`、`monitors`、`activeTargets`(DisplayConfig 路径：adapter/source/target、`monitorDevicePath`、`monitorFriendlyName`、EDID)、`primaryIndex`、`virtualBounds`(所有屏并集)、`topology`(Single/Extended/CloneOrMixed)、`fallback`；方法 `Primary()`、`Find(HMONITOR)`、`SemanticallyEquals` |
| `GetSnapshot()` | Display.cppm:269 / Display.cpp:1566 | `std::atomic<shared_ptr<const Snapshot>>` 无锁读取 |
| `Subscribe(callback)` → `Subscription` | Display.cppm:270 / Display.cpp:1571 | 订阅后立即排队一次当前快照；`Subscription::Reset()` 等待回调退出 |
| `Initialize()` / `Refresh(reason)` / `Shutdown()` | Display.cpp:1450 / 1459 / 1534 | `Initialize = Refresh(Startup)` |
| `QueryEffectiveDpi(HMONITOR)` | Display.cpp（约 1441） | 不发布快照；Mini 启动与白板光标用 |
| `QueryTaskbarMonitorInfo(HMONITOR)`、`QueryUiScaleBase(...)` | Display.cppm:232/247 | 启动预览用的单屏迷你采样 |
| `ResolveUiScaleBase(snapshot, monitor, mode, ...)` | Display.cppm:239-246；实现 Display.cpp:1380-1398 | 主栏/分页/白板控件的 UI 基准倍率；`TaskbarActual` 模式在本屏无任务栏时按“主屏厚度×本屏DPI/主屏DPI”折算 |
| `ResolveDesktopBottomDockLine(monitor)`、`ShouldProtectTaskbarBottomEdge(monitor)` | Display.cppm:229-230 | 主栏贴底线，按屏计算 |
| `WindowProc()` | Display.cppm:271 → `DisplayWindowProc` Display.cpp:974 | 供 DisplayObserver 窗口使用 |

- 有效 DPI：`QueryMonitorDpi` 动态取 `Shcore!GetDpiForMonitor(MDT_EFFECTIVE)`，失败用 `CreateDCW(L"DISPLAY", deviceName)` + `LOGPIXELSX`（Win7 路径）（Display.cpp:372-405）。
- 枚举：`EnumerateSnapshot()`（Display.cpp:669-760）对每个 HMONITOR 取 `GetMonitorInfoW`、DPI、`EnumDisplaySettingsW` 方向；DisplayConfig 映射到 target/EDID；计算 `primaryIndex`（找不到主屏时把第 0 个标为主屏）与 `virtualBounds`。
- 首次失败用 `MakeFallbackSnapshot()`：单屏 `{0,0,SM_CXSCREEN,SM_CYSCREEN}`（Display.cpp:763-780）。
- 语义比较 `EqualMonitor/EqualSnapshot`（Display.cpp:192-224）：比较 handle、deviceName、bounds、workArea、DPI、任务栏、方向、primary、EDID 等；**无语义变化不递增 generation、不通知**。

### 1.2 刷新触发（谁会调用 `Refresh`）

| 触发 | 位置 | 原因 → 是否重新枚举显示器 |
|---|---|---|
| 启动 | IdtMain.cpp:3416（触控设备在 Mini 前提前初始化）、IdtMain.cpp:3640-3643 | Startup → 枚举 |
| DisplayObserver 窗口 `WM_DISPLAYCHANGE / WM_DEVICECHANGE / WM_SETTINGCHANGE` | Display.cpp:1034-1036 | Display/Device/Settings → 枚举 |
| DisplayObserver 定时器：结构 5 s、自动隐藏兜底 5 s、WinEvent 25 ms 合并、`TaskbarCreated` | Display.cpp:986, 1013-1031 | Taskbar/TaskbarVisibility → **复制上一快照，只重采任务栏**（Display.cpp:1484-1487） |
| 主栏窗口 `WM_DISPLAYCHANGE / WM_SETTINGCHANGE` | Bar.Interaction.cpp:3919-3927 | Display/Settings → 枚举 |
| 主栏窗口 `WM_DPICHANGED` → `PublishWindowDpi` | Bar.Interaction.cpp:3921-3922 → Bar.Initialization.cpp:123-129 | `Refresh(Display)` 后用新快照重新发布主栏目标 |
| 主栏尺寸档切换 | Bar.RenderLoop.cpp:11281 | 仅 `PublishDisplaySnapshot(GetSnapshot())`，不刷新 |

- **注意**：DisplayObserver 以 `HWND_MESSAGE` 创建（Window.cpp:1727-1732；规格 IdtMain.cpp:4371-4379）。Win32 文档规定 message-only 窗口不接收广播消息，因此 Display.cpp:1034-1036 这三条分支在实际运行中很可能不会触发（未实测）。代码中也没有 `RegisterDeviceNotification`（全仓 grep 为空）。按现状，能确认的完整重枚举入口是**主栏 HWND 转发的 `WM_DISPLAYCHANGE / WM_SETTINGCHANGE / WM_DPICHANGED`**（主栏是 layered/toolwindow 顶层 popup，能收到广播）。5 秒定时器只走任务栏快路径，**不会**发现新增/移除的显示器。
- 没有处理 `WM_DPICHANGED` 来刷新整个快照的独立机制；`WM_DPICHANGED` 只发给跨越 DPI 的那个顶层窗口。

### 1.3 线程模型

- `Refresh` 在调用线程同步执行：`refreshMutex` 保护采样，最多两轮补采，发布前 `SemanticallyEquals` 去重；同线程重入（Shell 查询同步派发消息）只把请求合并到 `pendingRefreshRequests` 并返回 false，之后由 observer 消息 `deferredDisplayRefresh` 补做（Display.cpp:1459-1532、452-470、136-147）。
- 发布：新快照先原子存入 `currentSnapshot`，再进入串行 publication 队列；**回调在发起刷新（或订阅）的线程上、所有内部锁之外执行**，同一订阅者 generation 单调不重复（Display.cpp:795-857、1571-1592）。若另一线程正在 drain，新发布由那个线程投递。
- 规范（cpp-conventions.md “显示快照与订阅合同”）：回调只发布目标/唤醒，不直接操作 HWND 或 D2D 资源；一次操作只持一个 `SnapshotPtr`。
- 任务栏 WinEvent hook 只能在 observer owner 线程装卸（Display.cpp:902-972）。

### 1.4 订阅者与快照消费者（全量 grep `import Inkeys.Display`）

| 文件 | 用法 | 选哪块屏 |
|---|---|---|
| IdtMain.cpp:3883-3902 | **订阅**：`RequestShapeEditorRefresh()`；旧全局 `drawingScale`（像素/1920×1080）与 `stopTimingError`（停留拉直误差） | `Primary()` |
| Draw3.Host.cpp:4742-4747 | **订阅** → `PublishDisplaySnapshot` → 绘制线程 `PumpDisplayScale()`（Draw3.Host.cpp:3513-3600）：速度橡皮 `DisplayScale`（DIP/px、cm/px、方向）与 `PenWidth::Context`（effectiveDpi、像素尺寸） | `MonitorFromWindow(ActiveEnvironmentTarget().primary)`，即当前活动环境主 HWND 所在屏（**单屏**） |
| Bar.Initialization.cpp:131-139 | **订阅** → `PublishDisplaySnapshot`（75-121） | `Find(PptSceneMonitor())`，否则 `Primary()` |
| PageControl.cpp:6988-6992 | **订阅** → `RequestAll()` 重新布局 | 布局时 `LayoutMonitor()` 取 `Primary()`（943-968） |
| Bar.Zoom.cppm:57-60, 166-180 | 启动 `dpiZoom` 与 `uiBaseZoom` | `Primary()` |
| Bar.Initialization.cpp:293-316, 332-365 | 主栏窗口初始 bounds、折叠启动位置 | `Primary()` |
| Draw3.WhiteboardControlsHost.cpp:37-50 | 白板控件 UI 倍率 | `Primary()` |
| Window.cpp:3108-3200 | 工作区策略准备/校验：比对目标屏 bounds/DPI 是否变化 | `MonitorFromRect(Drawpad 窗口)` |
| Setting.cpp:461-475 | 设置窗口 DPI 回退（无 `GetDpiForWindow` 时） | `MonitorFromWindow(hwnd)` |
| Setting.cpp:2476-2498 | `SettingWindowBegin` 初始尺寸/居中 | `Primary()->workArea` |
| Setting.Pages.cpp:2111 | 显示器信息卡 | 全部屏 |
| IdtDraw.cpp:378-396 | `GetStopTimingError()` / `GetDrawingScale()` | `Primary()` |
| IdtStart.cpp:50-62 | 硬件信息上报（屏幕尺寸、方向） | `Primary()` |

### 1.5 可用于“按显示器保存/恢复”的身份字段

- 运行期身份：`MonitorInfo::handle`（HMONITOR，仅本次运行有效，拓扑变化后会变）、`deviceName`（`\\.\DISPLAYn`，重插/驱动变化可能改号）。
- 较稳定的字段：`edid.devicePath`/`edid.deviceId`、`ActiveDisplayTargetInfo::monitorDevicePath`、`monitorFriendlyName`、EDID 原始字节（Display.cppm:65-89）。目前没有任何代码把它们用作持久键（未找到）。

---

## 2. 进程 DPI 感知与 `WM_DPICHANGED`

- Manifest：Inkeys.vcxproj 六个配置（Win32/x64/ARM64 × Debug/Release）均 `<EnableDpiAwareness>PerMonitorHighDPIAware</EnableDpiAwareness>`（Inkeys.vcxproj:212, 253, 292, 331, 372, 413），即 `dpiAware=true/pm`，**PMv1**（没有 PerMonitorV2 的 `dpiAwareness` 元素）。
- 代码：`EnsureProcessDpiAwareness()`（IdtMain.cpp:234-253）动态调用 `SetProcessDpiAwareness(PROCESS_PER_MONITOR_DPI_AWARE)`，`E_ACCESSDENIED`（manifest 已设置）视为成功；Win7 回退 `SetProcessDPIAware()`（system-aware）。启动最早调用（IdtMain.cpp:3411），失败即致命 0xD001。
- 线程级：只有 MessageBox 用 `ThreadDpiContext` 临时 `SetThreadDpiAwarenessContext(PMv2)`（MessageBox.Window.cpp:177-200）。
- 规范记录：样本坐标为客户区物理像素（input-and-ink.md:836）。PMv1 下非客户区不会自动缩放，设置窗口的 sizing frame 仍按旧系统度量（rendering-and-ui.md:2101）。

| 窗口 | `WM_DPICHANGED` 处理 | 是否采用建议矩形 |
|---|---|---|
| 主栏 Bar | Bar.Interaction.cpp:3873-3874 取消触摸接触；3919-3929 `PublishWindowDpi`（重新 Refresh + 发布快照），`return 0` | 否 |
| Drawpad / 白板（Draw3 目标） | Draw3.Host.cpp:5715-5733 标记 `displayScaleDirty`、`displayEpoch++`（候选目标）；Draw3.WindowControl.cpp:4095-4099 请求整帧重建，`return 0` | 否 |
| 白板窗口外层 | Window.Whiteboard.inl:241-251：重载抓手光标，`SetWindowPos` 到**主屏** `rcMonitor`（WhiteboardMonitorBounds，16-23） | 否（贴主屏） |
| 设置窗口 | Setting.cpp:2372-2392：记录客户区 DPI、`UpdateSettingScale`、字体图集重建、`SetWindowPos(suggested)`、同步外框 | **是** |
| MessageBox | MessageBox.Window.cpp:1517 起：按建议矩形所在屏重建布局 | 是 |
| PPT 分页窗（PageControlWindowProc, PageControl.cpp:3603） | 无（依赖 Display 订阅 → RequestAll） | — |
| Window Service 消息泵 | Window.cpp:1427-1432：`WM_DPICHANGED` 等视为原生状态变化，使候选失效并发布原生快照 | — |
| UI 触摸会话 | ui-pointer-session.md:269：`WM_DPICHANGED` 结束接触且不产生点击 | — |

---

## 3. 顶层窗口清单

窗口统一由 Window Service（`Inkeys/Inkeys/Window/Window.cpp`）创建，角色枚举见 Window.cppm:25-40；规格在 IdtMain.cpp:4170-4380 组装。基础 owner 链：`Mag -> DrawpadPresentation -> Drawpad -> PPT/Bar`（rendering-and-ui.md:2084）。

| 角色 / 窗口 | 创建位置 | 所在显示器 | 尺寸算法与单位 | 对显示/DPI 变化的反应 |
|---|---|---|---|---|
| `Drawpad`（主画布，输入+Draw3 呈现）与 `DrawpadPresentation`（选择态 ULW 前置面） | IdtMain.cpp:4226-4262, 4312-4329；`overlayWidth/Height = Primary()->pixelWidth/Height`（4172-4175），`x=y=0`（WindowSpec 默认，Window.cppm:425-428） | 主屏（坐标 (0,0) 即主屏原点） | 物理像素，主屏全幅 | **生产代码不改其几何**：`ApplyDrawpadBounds`（Window.cpp:4718-4741）仅经 `SetBounds(Drawpad)` 调用，而 `SetBounds(Drawpad)` 只在测试中出现。Draw3 在 `WM_SIZE` 才重建资源（Draw3.WindowControl.cpp:~4075）；`WM_DISPLAYCHANGE` 只把指针设备标记为 stale（4089-4093）。非全屏底行裁剪用 `MonitorFromRect(窗口)` 的 `rcMonitor`（Window.cpp:2950-2968、Window.CanvasPolicy.h:100-111） |
| `Whiteboard`（独立白板，可激活 `WS_EX_APPWINDOW`） | 规格 IdtMain.cpp:4285-4310；按需创建 Window.cpp:4190-4210（候选换窗 4005-4030） | 主屏 `MonitorFromPoint({0,0}, PRIMARY)` 的 `rcMonitor`（Window.Whiteboard.inl:16-23） | 物理像素，主屏全幅 | `WM_DPICHANGED/WM_DISPLAYCHANGE` → 重新贴到主屏并回调 `whiteboardGeometryChanged`（生产未设置该回调，grep 仅定义处） |
| 白板控件（白板主栏实例 + 翻页） | Draw3.WhiteboardControlsHost.cpp，画在白板窗口内（HostedBarFrame） | 随白板窗口（主屏） | UI 倍率取 `Primary()` 的 `ResolveUiScaleBase`（37-50） | 随 Display 快照 |
| 形状编辑浮条/构造提示 | Draw3.ShapeEditorLayer.inl:205-207，作为画布上层 Layer 绘制，不是独立 HWND | 按形状中心 `MonitorFromPoint(..., NEAREST)` 取 `rcWork` | 物理像素 | 每帧取当前屏工作区；IdtMain 订阅回调触发 `RequestShapeEditorRefresh` |
| 自绘光标（笔/橡皮/激光） | 画在 Draw3 画布内（draw3-cursors.md），无独立窗口；白板系统抓手光标在白板窗口 | 同画布 | — | 白板抓手按 DPI 重载 |
| `Bar`（UI3 主栏） | IdtMain.cpp:4341-4342（AddOverlayWindow，WS_EX_LAYERED/NOACTIVATE/TOOLWINDOW）；初始 bounds Bar.Initialization.cpp:293-316（主屏左上 1×1） | 主屏或 PPT 场景屏（见 §4） | ULW 每帧提交 `pptDst = monitorOrigin + viewport + 直移量`、`psize = 包络`（Bar.RenderLoop.cpp:2616-2667） | 订阅 Display + 窗口过程转发，显示过渡动画（§4.3） |
| `PptBottomLeft/Right`、`PptMiddleLeft/Right`（四个分页窗） | IdtMain.cpp:4263-4271, 4329-4340（初始 230×80 / 43×165）；PageControl 经 Window 候选提交 bounds | **主屏**（PageControl.cpp:943-968） | 物理像素：`DIP × ResolvePptUiScale(dpiScale, uiScale)`，偏移量为物理像素（PageControl.cppm:1303-1373） | Display 订阅 → `RequestAll()` 重新布局（仍取主屏） |
| `Setting` | 规格 IdtMain.cpp:4345-4368；位置 `SettingWindowBegin`（Setting.cpp:2476-2498：主屏 workArea 居中）；创建时按中心点所在屏工作区夹取（Window.cpp:1700-1723） | 初始主屏，之后可被用户拖到任意屏 | 物理像素，DIP×设置缩放 | 普通顶层窗口，`WM_DPICHANGED` 接受建议矩形；`WM_GETMINMAXINFO` 用所在屏 workArea（Setting.cpp:2338-2353） |
| `MagnifierHost/Child`（定格） | IdtMain.cpp:4196-4222；source `{0,0,SM_CXSCREEN-1,SM_CYSCREEN-1}`（IdtMagnification.cpp:155-161） | 主屏 | `SM_CXSCREEN × (SM_CYSCREEN-1)` | 无 |
| `DisplayObserver` | IdtMain.cpp:4371-4379；`HWND_MESSAGE`（Window.cpp:1727-1732） | — | 1×1 | 见 §1.2 注意 |
| 启动预览窗 | StartupPreview.cpp:227-231；几何来自 IdtMain.cpp:3484-3540（`MonitorFromPoint({0,0}, PRIMARY)`） | 主屏 | DIP×主屏 DPI×UI 基准 | 短生命周期 |
| MessageBox | MessageBox.Window.cpp:1680；所在屏 = owner 所在屏，否则光标/主屏（310-330） | owner 屏 | PMv2 线程上下文 | 处理 `WM_DPICHANGED` |
| 设置外框热区窗 | Setting.cpp:668 | 跟随设置窗口 | — | 随设置同步 |
| Draw3 TransparentPresentation / ContactMeasurementSession 中的 `CreateWindowExW` | Draw3.TransparentPresentation.cpp:5596/6756/6963、Draw3.ContactMeasurementSession.cpp:344/355 | — | — | 均为自检/基准用隐藏窗口，非产品窗口 |

---

## 4. 主栏

### 4.1 坐标系与窗口
- 布局在“当前显示器局部坐标”中进行，`state.monitorOrigin = targetBounds.left/top`；屏幕坐标 = monitorOrigin + 局部坐标（Bar.RenderLoop.cpp:3150-3160, 3213-3240）。
- HWND 只覆盖内容包络，每帧 `UpdateLayeredWindowIndirect` 同时提交位置与像素（Bar.RenderLoop.cpp:2616-2667）；`state.barWindow.w/h` 被设为目标显示器全幅，作为布局容量（Bar.RenderLoop.cpp:3254, 3303-3306、Bar.Initialization.cpp:299-306）。
- 鼠标消息在入队时固化到布局空间（`QueueWindowMessageInLayoutSpace`，IdtMain.cpp:4273-4281）。

### 4.2 选屏逻辑
- `BarUISetClass::PublishDisplaySnapshot`（Bar.Initialization.cpp:75-121）：`monitor = snapshot->Find(PptSceneMonitor())`，找不到则 `snapshot->Primary()`；把该屏 bounds、workArea、`effectiveDpiX`、`uiBaseScale`、`desktopDockLine`、`protectBottomEdge` 以奇偶 serial 发布到原子 pending 字段（`BarPendingDisplaySnapshot`，Bar.Main.cppm:924-933, 1486-1514）。同屏同值不重发。
- `PptSceneMonitor` 原子（Bar.Main.cpp:754-767）：`UpdatePptSceneMonitor(PptPresentationWindow())` 取放映窗 `MonitorFromWindow(NEAREST)`；`UpdateSceneMonitor(nullptr)` 回到主屏。
  - 进入 PPT 工作区：记录桌面基线 `desktopScreenX/Y` 与 `desktopMonitor = MonitorFromPoint(...)`（Bar.RenderLoop.cpp:11111-11122）；若按“放映场景”策略接管（展开底栏或命中勾选），`UpdatePptSceneMonitor(PptPresentationWindow())`，主栏移到放映屏居中底栏（11143-11169）；已展开底栏也跟随（11170-11175）。
  - 离开：`UpdateSceneMonitor(state.desktopMonitor)` 回到进入前的屏（11124-11141）。
- 白板期间桌面主栏停放，白板用独立主栏实例（whiteboard.md:35）。

### 4.3 显示过渡（`ApplyDisplayTransition`，Bar.RenderLoop.cpp:3113-3330）
- `targetDpiScale = dpi/96`（夹 0.5–4）；`targetZoom = uiBaseScale × configZoom`。
- 首帧：直接采用目标屏。
- 非拖动且 serial 变化：
  - 同屏同 DPI 同倍率 → 只重定任务栏贴底线（3189-3195）。
  - 吸底锁定 → 用 `ClampBarBottomDockMainCenterScreenX` 把 X 夹进新屏、Y 重算到新屏 dock 线，直接设置（3196-3226）。
  - 浮动 → `ResolveBarDisplayPlacement`（Bar.DisplayTransition.cppm:24-48）：先换 origin、以等价局部坐标为起点，再把**旧局部中心**夹到新屏范围内作为终点，0.4 s 动画；倍率也 0.4 s 过渡（3227-3252）。即换屏时是按“相同局部坐标”搬到新屏，而不是按屏幕绝对位置。
- 拖动中 serial 变化（3259-3320）：换 origin 但保持屏幕中心不变，倍率直接切换（“displayCenter 已是物理像素，只切换比例即可保持指针下的屏幕中心”）。这是现有的“拖动中 DPI 变化不打断拖动”的代码路径。

### 4.4 拖动
- 入口 `BarUISetClass::Seek`（Bar.Interaction.cpp:10023 起），协程跑在 UI3 交互 worker 上；`policy.draggable && layoutMode == Free` 才可拖。
- 捕获：`DesktopBarCapture::Acquire` → `SetCapture(barHwnd)`（Bar.Interaction.cpp:3714-3730）；窗口外拖动用私有 Raw Mouse / 触摸会话（ui-pointer-session.md）。不是 `WM_NCHITTEST/HTCAPTION`，也不是系统 move loop。
- 位移：每个采样计算 `directWindowDragTranslationX/Y`（物理像素），经 Window Service 候选 `PublishCandidate`（`target.bounds = 已提交窗口矩形 + delta`，Bar.Interaction.cpp:9757-9781）在 owner 线程 `SetWindowPos` 直移旧位图；形态变化时改走渲染 ULW 提交。
- **夹取**：`BarBottomDockEnvironment environment{ initialPresentedSnapshot.monitorBounds, workArea, ... }`（10154-10160）；Y 夹在 `[monitorBounds.top + 半高, monitorBounds.bottom − 半高]`（10216-10220, 10437-10440, 10561-10566, 10580-10583），X 用 `ClampBarBottomDockMainCenterScreenX(..., environment.monitorBounds, ...)`（Bar.BottomDock.cppm:540-552；调用 10222, 10546）。`environment` 在手势开始时锁定为当前呈现屏，环境交接（`RebasePointerForPresentedEnvironment`，10426 起）也用同一 `environment.monitorBounds`。**结论：拖动无法越出当前显示器。**
- 吸底：`BarBottomDockDragTracker`/`CenterDragTracker`（Bar.BottomDock.cppm），dock 线 `ResolveBarBottomDockLine(monitorBounds, workArea, insetDip, dpiScale, desktopDockLine)`（Bar.BottomDock.cppm:461）。任务栏线规则见 rendering-and-ui.md:2802-2809。

### 4.5 位置存储与恢复
- 不持久化主栏坐标。启动位置只来自 `UI.Bar.StartupPlacement` 预设（6 种，`Inkeys/Inkeys/UI/StartupPlacement.cppm:18-111`），Mini 读取后冻结（IdtMain.cpp:3436-3440），初始化 `InitializeStartupPlacement`（Bar.Initialization.cpp:59-72），折叠态按主屏 bounds/workArea 计算（Bar.Initialization.cpp:345-362）。
- 运行期“恢复”只有工作区切换的桌面基线（§4.2）。

### 4.6 缩放
- `barStyle.zoom = uiBaseZoom × configZoom`（Bar.Zoom.cppm:78-80）；`dpiZoom` = 真实 DPI/96（启动取主屏，Bar.Zoom.cppm:57-75），用于笔宽/屏幕 DIP；`uiBaseZoom = ResolveUiScaleBase(主屏)`（166-180）。运行期显示过渡用 pending 快照的 `uiBaseScale`（§4.3）。规范：rendering-and-ui.md:2794-2800、configuration-i18n-and-assets.md:755-756。

### 4.7 主屏变化
- 主屏变化后 `Primary()` 变为新屏，`PublishDisplaySnapshot` 发布新屏 → 浮动态按“局部坐标”搬到新主屏（§4.3），吸底态贴到新主屏 dock 线。现状下主栏**总是**跟随主屏（PPT 场景除外），不存在“主栏留在非主屏”的状态。

---

## 5. PPT 分页控件（PageControl）

- `LayoutMonitor()`（PageControl.cpp:943-968）：`snapshot->Primary()` 的 bounds、`dpi/96`、`ResolveUiScaleBase(主屏) × Zoom2`；注释写明“分页仍按主屏布局”。无快照时回退 `{0,0,SM_CXSCREEN,SM_CYSCREEN}`。
- 布局 `ResolveSurfaceLayout(surface, monitor, dpiScale, ppt, whiteboard)`（PageControl.cppm:1303-1373）：锚定显示器四边/竖直中线，偏移 `ppt.layout.bottomPairWidth/Height`、`middlePairWidth/Height` 直接按**物理像素**加减；白板展开态固定锚左右下角。
- 用户拖动：`ResolvePptDragCandidate(moved, monitor, ...)` 与 `ClampPageControlLayout`（PageControl.cppm:1385 起）夹在同一（主）屏内（PageControl.cpp:1985-2010）。
- 持久化：`PptSettings::Positions{bottomX, bottomY, middleX, middleY}` ↔ JSON `BottomBothWidth/Height`、`MiddleBothWidth/Height`（`Inkeys/PptSettingsPersistence.h:14-41`），值在 `Inkeys::config.PlugIn.PPTHelper`（`Inkeys/IdtConfiguration.h:10-15`）。
- 与放映窗/放映屏**无几何关联**：没有代码读取放映窗矩形来定位分页窗（`PptSession` 只携带 `showWindow` 句柄，Business/PptSessionToken.h:13；`MonitorFromWindow(放映窗)` 只出现在主栏 Bar.Main.cpp:766）。也没有代码把 `Drawpad` 移到放映屏。规范 whiteboard.md:643 记为“放映在副屏时白板仍在主屏”。

---

## 6. 设置 · 显示器页 / 重启生效开关 / 配置声明

### 6.1 页面定义
- 导航：`PageId::Window = 18`，子页 `Section::WindowDisplay`（Setting.Navigation.h:28, 63-68, 81）；侧栏名“窗口与显示器”，子页“显示器”。
- 渲染：`RenderWindowDisplay()`（Setting.Pages.cpp:2104-2185），由 `RenderGeneral(GeneralDraft&, NavigationDestination)` 分派（2204），**不接收 draft/events**。内容：
  1. `Notice("##multi-monitor-notice", MultiMonitorNotice.N/E)`——zh-CN：“暂不支持多显示器绘图 / 连接多台显示器时，绘图功能暂时无法跨显示器使用，后续版本会逐步完善。”（`Inkeys/src/i18n/zh-CN.jsonc:1119-1123`，20 种语言均有此键）。
  2. 每屏一张只读卡：名称（target friendly name）、Windows 名（DISPLAYn）、分辨率、DPI、物理尺寸；主屏标题用 `PrimaryTitle`。
- i18n 键：`SettingsUI/Monitor/*`（IdtI18nKeys.g.h:1120-1138）。
- 规范：settings-navigation.md:18-20（显示器为“空页”，后续只在 `RenderXxx` 补内容）、44（“Good：新增‘显示器’设置只在 RenderXxx 内补行与事件，导航表不变”）。

### 6.2 “重启生效”开关的既有模式
- 控件：`bool ToggleRow(id, title, description, glyph, bool& value, const char* note = nullptr, ...)`（Setting.Controls.h:150-151）；note 传 `IA(I18nKey.SettingsUI.Design.RestartRequired)`（“重启软件后生效。”，zh-CN.jsonc:397）即显示蓝色 i 提示（settings-attention-notes.md:36, 42）。
- 例 1（直写配置）：调试页 console 开关（Setting.cpp:6006-6014）——`if (ToggleRow(..., RestartRequired)) { saved = value; QueueConfigWrite(); }`。
- 例 2：画布帧率 `ComboRow(..., RestartRequired)` → `Inkeys::config.Drawing.FrameRate = ...; QueueConfigWrite();`（Setting.cpp:5668-5679）；内联开关 `InlineToggle(..., restartRequired, ...)`（兆芯兼容，5685-5713）。
- 例 3（Draft/Event 模式，窗口页）：`GeneralDraft::desktopCanvasNonFullscreen`（Setting.Pages.h:353）+ `GeneralEvents::desktopCanvasNonFullscreenChanged`（401）；渲染 Setting.Pages.cpp:1764-1767；载入 Setting.cpp:3871, 3879（注意 `GeneralDraft` 采用**位置初始化**，新字段放末尾以免错位，见 3870 注释与 Setting.Pages.h:383）；提交 Setting.cpp:4364-4371（`if (destination.section == Section::WindowBehavior)` 分支内写配置 + `QueueConfigWrite()`；该项是即时生效所以还调用 `SetDrawpadNonFullscreen`）。
- 运行期读取：启动 `ReadAll` 后 `configOnce = Inkeys::config`（IdtMain.cpp:3820；声明 Other.Config.cppm:1021）。窗口与 Draw3 启动参数从 `configOnce` 读（IdtMain.cpp:4179, 4393, 4442-4472），这就是“重启生效”的实现方式；窗口规格组装（4170 起）在 `configOnce` 赋值之后。

### 6.3 配置声明与持久化
- 所有用户配置在 `Inkeys/Config/main.json`，schema 为 `INKEYS_CONFIG_SCHEMA` X-macro（Other.Config.cppm:512 起），条目形如 `X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, DesktopCanvasNonFullscreen, false)`（UI 组，Other.Config.cppm:525-529）。读写/默认/Reset 由 SchemaWalker 统一处理（Other.Config.cpp）。
- Mini 启动早读的键要列在 `ReadMini({...})`（IdtMain.cpp:3426-3434）。
- 规范：新增字段一律进入 `Inkeys.Other.Config` schema（native-desktop/index.md “配置归属”决策门；configuration-i18n-and-assets.md）。

---

## 7. 现有多屏处理与“仅主屏”假设清单

已有逐屏/多屏感知：
- Display 全屏枚举、拓扑分类、逐屏 EDID/物理尺寸/任务栏（§1）。
- 主栏 PPT 场景换屏与显示过渡（§4.2-4.3）；拖动中的 DPI 切换保持指针下中心。
- 设置窗口、MessageBox 按所在屏处理 DPI/工作区。
- Draw3：`PumpDisplayScale` 按活动目标 HWND 所在屏取 DPI/物理尺寸；ULW 刷新率按窗口所在屏（Draw3.TransparentPresentation.cpp:2503-2517, 4860-4875）；RTS 方向按绑定窗口所在屏（Draw3.RealtimeStylus.cpp:57-68，`MONITOR_DEFAULTTOPRIMARY` 回退）。
- 形状编辑浮条按形状中心所在屏工作区（Draw3.ShapeEditorLayer.inl:205-207）。
- 画布非全屏底行按窗口所在屏（Window.cpp:2963-2968）。

明确主屏假设（grep `Primary()`、`MONITOR_DEFAULTTOPRIMARY`、`SM_CXSCREEN`）：

| 位置 | 假设 |
|---|---|
| IdtMain.cpp:4172-4175 | 画布窗口 = 主屏像素尺寸 @ (0,0) |
| IdtMain.cpp:4196-4222、IdtMagnification.cpp:155-161 | 放大镜 = `SM_CXSCREEN/SM_CYSCREEN` |
| IdtMain.cpp:3484-3540 | 启动预览在主屏 |
| IdtMain.cpp:3419-3425 | 大屏设备默认判定用主屏物理尺寸 |
| IdtMain.cpp:3827-3836 | 笔宽偏好初始化上下文用主屏 DPI/像素 |
| IdtMain.cpp:3883-3902、IdtDraw.cpp:378-396 | `drawingScale`、`stopTimingError` 用主屏 |
| IdtStart.cpp:50-62 | 硬件信息上报主屏 |
| Window.Whiteboard.inl:16-23, 239-251 | 白板窗口 = 主屏 `rcMonitor`；光标 DPI 取主屏 |
| Bar.Initialization.cpp:80, 302-306, 349-351 | 主栏默认屏、初始窗口、折叠启动位置 = 主屏 |
| Bar.Zoom.cppm:59-60, 169-180 | 主栏启动 DPI / UI 基准 = 主屏 |
| PageControl.cpp:952-967 | 四个分页窗 = 主屏 |
| Draw3.WhiteboardControlsHost.cpp:43-47 | 白板控件 UI 倍率 = 主屏 |
| Setting.cpp:2481-2484 | 设置窗口初始居中于主屏工作区 |
| Display.cpp:763-770 | 枚举首次失败的回退快照 = 单屏 `SM_CXSCREEN` |

未找到：`SM_XVIRTUALSCREEN/SM_CXVIRTUALSCREEN/SM_CMONITORS` 的任何使用；`snapshot->virtualBounds` 除 Display 自身外无消费者。

---

## 8. 相关 Spec

- `.trellis/spec/native-desktop/cpp-conventions.md` §“显示快照与订阅合同”（约 78-90 行）与“显示物理尺寸业务标尺”——单快照读取、回调不碰 HWND、刷新重入规则、物理尺寸按屏判定。**改 Display 或新增消费者必读。**
- `.trellis/spec/native-desktop/rendering-and-ui.md`：§“Win32、DPI 与坐标”（2414）；Window Service 线程/owner 链合同（2080-2090）；设置窗口 DPI/最大化协议（2101, 2162, 2291）；§“UI3 任务栏基准与真实 DPI 隔离”（2794）；§“任务栏方向、显隐与主栏贴底”（2802-2809，含“固定 held 的透明 HWND 允许越屏”等）。
- `.trellis/spec/native-desktop/whiteboard.md`：35-36（场景与底栏，“白板主屏，PPT 放映屏”）、246（白板窗口几何=主屏 rcMonitor 与 DPI 处理）、643（现状限制）。
- `.trellis/spec/native-desktop/settings-navigation.md`：13, 18-20, 44（显示器页空页约定与扩展方式）。
- `.trellis/spec/native-desktop/settings-attention-notes.md`：重启提示放在 note、不拼进描述（36, 42, 44）。
- `.trellis/spec/native-desktop/configuration-i18n-and-assets.md`：配置 schema、i18n 生成链；755-756 `UseTaskbarHeightAsScaleBase` 语义。
- `.trellis/spec/native-desktop/startup-preview.md`：241-245, 321（Mini 期主屏 DPI/任务栏采样）。
- `.trellis/spec/native-desktop/ui-pointer-session.md`：269（`WM_DPICHANGED` 取消接触）、347（副屏边缘路由未实机）。
- `.trellis/spec/native-desktop/input-and-ink.md`：836（坐标为物理像素、PerMonitorHighDPIAware），226（建议手测多显示器）。
- `.trellis/spec/native-desktop/pen-width.md`（笔宽 DIP 与显示上下文，DIP 粗细统一相关；细节由 Draw3 方向的调查覆盖）。
- `.trellis/spec/native-desktop/draw3-integration.md`、`.trellis/spec/native/platform-and-resources.md`（外部 HWND、resize 合同；由其他调查覆盖）。

---

## 9. 对多显示器的影响（需要改变的现有假设）

1. **刷新来源**：完整重枚举目前实际依赖主栏 HWND 转发广播消息；DisplayObserver 是 message-only 窗口，5 s 定时器只走任务栏快路径。若主栏隐藏/停放或改为多实例，显示器增删可能无法被发现。需要一个可靠的顶层（非 message-only）接收者或其他通知来源。
2. **画布窗口一对一主屏**：`Drawpad/DrawpadPresentation` 是单对、主屏尺寸、创建后不再调整几何；owner 链、置顶、click-through、NonRude、工作区事务（`WorkspacePreparedMatches` 只比对一块目标屏）都按单对设计。每屏绘图需要每屏一组画布（或一个跨屏窗口），并在拓扑/分辨率变化时重新定位/重建。
3. **Draw3 显示标尺单屏**：`PumpDisplayScale` 只取活动目标主 HWND 的一块屏来决定 DIP/px、cm/px、笔宽上下文；按屏统一 DIP 粗细需要按落笔屏取值。
4. **白板窗口固定主屏**：创建与 DPI/显示变化都贴回主屏；每屏白板需要多窗口和按屏几何。
5. **主栏单屏局部坐标 + 拖动夹在起始屏**：跨屏拖动需要放开 `environment.monitorBounds` 夹取，并在越屏时切换 pending 显示快照（现有拖动中显示切换路径保持屏幕中心、直接换倍率，可作为现成机制）；选屏逻辑需从“PPT 场景屏或主屏”改为“主栏当前所在屏”；`WM_DPICHANGED` 目前忽略建议矩形，只触发重新发布。
6. **主屏变化规则**：现状主栏总是跟随主屏；需求要求“仅当主栏还在原主屏时才迁移”，需要记录主栏当前所在屏身份。
7. **PPT 分页窗固定主屏**，与主栏“PPT 场景屏”不一致；需求要求控件在主屏，现状已符合，但放映在副屏时画布与放映屏无关联。
8. **主屏派生的全局量**：`drawingScale`、`stopTimingError`、`GetDrawingScale/GetStopTimingError`、笔宽启动上下文、白板控件倍率、启动 DPI 均来自主屏，按屏绘制时需明确取哪块屏。
9. **持久显示器身份**：现快照没有跨运行稳定的显示器键；UInk 按显示器拆分保存需要从 EDID/devicePath/deviceName 等字段确定身份与匹配规则。
10. **设置页**：显示器页现为空页 + “暂不支持多显示器绘图”提示；新增“启用多显示器绘图（重启生效，默认开）”需要：schema 新键、`RenderWindowDisplay` 接入 draft/events（或直写配置模式）、`RestartRequired` note、提示文案调整、运行期从 `configOnce` 读取。

## Caveats / Not Found

- “DisplayObserver 收不到广播”依据是 Win32 文档对 message-only 窗口的描述与代码中 `HWND_MESSAGE` 的使用，未做实机验证。
- 未找到生产代码对 `Drawpad` 调用 `SetBounds`；Draw3 内部是否另有途径改变 Drawpad 尺寸，已 grep `SetWindowPos/MoveWindow`（Draw3 中只有测试/基准窗口），未发现。
- PPT 放映在副屏时 Drawpad 是否需要/已经有其他对齐机制：未找到相关代码。
- 主栏 HWND 在 PMv1 下被程序移动跨越 DPI 时是否收到 `WM_DPICHANGED`、以及 ULW 包络跨两屏时的系统行为，未验证。
- Draw3 渲染、指针输入、UInk 细节不在本文范围（其他调查覆盖）。
