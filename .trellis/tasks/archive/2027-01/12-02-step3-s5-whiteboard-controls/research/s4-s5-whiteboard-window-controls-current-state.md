# Research: S4/S5 白板窗口、背景与白板控件层——深入现状

- **Query**: 在父任务三份调查之上，深入核实 S4（独立白板窗口 + 背景并入 Draw3 帧）与 S5（白板主栏/翻页/形状编辑在 Draw3 线程用共享设备光栅化、共享配置、独立运行状态、白板 HWND 输入路由）所需的事实：UI3 绘制对 D2D 设备/上下文/缓存的假设、主栏运行状态拆分、主栏输入链、白板翻页与菜单、背景图案与平移、Freeze 依赖点、缝隙与阻碍。
- **Scope**: internal（只读源码调查；未构建、未运行；未做外部检索）
- **Date**: 2026-12-02
- **Baseline**: 分支 `refactoring/draw`，HEAD `8bb70ad2`。路径相对仓库根 `D:\Project\Inkeys\Repo\Inkeys`；`DC` = `Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp`，`UI/` = `Inkeys/Inkeys/UI/`。
- **前置调查（不重复）**: 父任务 `research/step3-whiteboard-ui-bar-current-state.md`（下称“UI 调查”）、`step3-window-topmost-taskbar-current-state.md`（“窗口调查”）、`step3-draw3-host-slots-resources-current-state.md`（“Draw3 调查”）。

标注：**【事实】** 有源码锚点；**【推断】** 由事实推出，未运行验证；**【未核实】** 未查到或未查完；**【外部常识】** 平台文档层面的一般知识，本次未联网核对。

---

## 0. 结论速览

| 问题 | 现状 |
|---|---|
| Draw3 是否已有 D2D | 生产路径**没有**。`Drawing/Draw3/` 中只有 `Draw3.RendererPattern.cpp` 的测试 `RunWhiteboardPatternValidation`（:157）在 Draw3 渲染器所用 D3D 设备上建 D2D（单线程工厂，:261-272）并与 `InkRenderer` 交替绘制。 |
| Draw3 设备能否承载 D2D | 设备以 `D3D11_CREATE_DEVICE_BGRA_SUPPORT` 创建（`Draw3.GraphicsInitialization.cpp:295`），满足 D2D 互操作前提；HARDWARE 失败可回退 WARP。 |
| UI3 绘制对“自己设备”的硬依赖 | 绘制器不持有设备，只记录帧目标给的上下文与代次；但**几何/文字工厂写死为 UI3 全局资产**：`GetGeometryFactory()`→`RenderPipeline::D2DFactory()`（`UI3.Renderer.cppm:219-220`），`SharedD2DFactory/SharedDWriteFactory/SharedFontCollection`（`UI3.Renderer.cpp:122-135`）。该工厂为 `D2D1_FACTORY_TYPE_MULTI_THREADED`（`RenderPipeline.cpp:1149-1150`）。 |
| 设备相关缓存如何失效 | 渲染器内缓存在 `NotifyFrameTargetDiscarded`→`DiscardDeviceDependentCaches` 清空（`UI3.Renderer.cpp:260-301`）；SVG/PNG 位图挂在**图元对象**上，只按“代次数值”判旧（`UI3.Renderer.cpp:2190-2191`、`:2291`）。 |
| 主栏输入 | 鼠标：Bar HWND 消息在窗口线程固化到布局空间后入 UI3 共享邮箱（`Bar.Interaction.cpp:10232-10289`）；触摸/笔：五窗 Touch 路由 → `DeliverBarTouch`（`:3134-3197`）。主栏**没有** `WM_NCHITTEST`，命中透明区靠 ULW 像素 alpha 由系统决定（`ProbeBarTouch` 注释，`:3134-3140`）。 |
| 翻页/形状编辑内容 | `BarPageSurface` 与 `ShapeEditorSurface` 已是“场景 + 宿主持有帧目标”的结构（`UI/Bar/Bar.Scene.cppm:117-239`），输入以点/屏幕坐标喂入，命中有显式查询。 |
| 背景平移退整帧 | `PlanPanPresentation` 遇白板图案即 `Full`（`DC:2181-2182`），原因注释为图案的屏幕 2×2 像素组导数抗锯齿。 |
| Freeze 依赖 | `WindowRole::Freeze` 在生产/测试中约 150 处（`Window.cpp` 76、`Whiteboard.cpp` 21、`window_tests.cpp` 18、`PageControl.cpp` 12 …），另有故障槽、启动里程碑与权重表、放大镜排除表、TopWindow 线程 `Show(Freeze)`。 |

---

## 1. UI3 在外部 D2D 上下文上绘制

### Files Found

| File | 作用 |
|---|---|
| `Inkeys/Inkeys/UI/RenderPipeline/RenderPipeline.{cppm,cpp}` | UI3 设备代次 `DeviceEpoch`、共享资产 `SharedAssets`、调度器 |
| `Inkeys/Inkeys/UI/UI3/UI3.Renderer.{cppm,cpp}` | `UIRendering`：画刷、几何、遮罩、模糊、文字 |
| `Inkeys/Inkeys/UI/UI3/UI3.Primitive.{cppm,cpp}` | `UiSVGClass`/`UiPNGClass` 位图缓存 |
| `Inkeys/Inkeys/UI/UI3/UI3.Host.{cppm,cpp}` | `FrameTarget`（GdiCompatible/Plain/External） |
| `Inkeys/Inkeys/UI/UI3/UI3.Format.cppm` | `FormatCache`（DirectWrite 文本格式） |
| `Inkeys/Inkeys/UI/UI3/UI3.Lighting.cpp` | 共享光照注册表 |
| `Inkeys/Inkeys/UI/Setting/Setting.ComponentEditor.cpp` | `ExternalContext` 生产调用方 |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.GraphicsInitialization.{cppm,cpp}` | Draw3 设备 |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.RendererPattern.cpp` | 唯一在 Draw3 设备上用 D2D 的代码（测试） |

### 1.1 UI3 设备与资产【事实】

- `DeviceEpoch{backend, generation, featureLevel, d3dDevice, d3dDevice1, immediateContext, dxgiDevice, dxgiFactory, d2dDevice}`（`RenderPipeline.cppm:41-52`）；`SharedAssets{d2dFactory, dwriteFactory, fontCollection}`（`:54-59`）。
- 工厂：`D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, ID2D1Factory1)`、`DWriteCreateFactory(SHARED)`（`RenderPipeline.cpp:1149-1157`）。初始后端为 WARP（`:1169`），`PrepareBackend/CommitPreparedBackend` 可换 HARDWARE（`:1244-1279`）。
- 设备：`D3D11CreateDevice(..., BGRA_SUPPORT, {11_1,11_0})`，`E_INVALIDARG` 时退 `{11_0}`（Win7，`:196-226`）；`factory->CreateDevice(dxgiDevice)` 得 `d2dDevice`（`:241-243`）。代次 `nextGeneration` 从 1 递增，仅 UI3 自己计数（`:183`、`:262`）。
- 字体集合：`InitializeFontCollection` 把私有字体注册到**同一个** DWrite 工厂（`RenderPipeline.cpp:1205-1232`）。

### 1.2 `UIRendering` 的设备假设【事实】

- 绘制器只保存 `deviceContext` 与 `deviceGeneration`，由帧目标通告（`UI3.Renderer.cpp:254-258`），注释明确“目标资源与帧生命周期归帧目标所有”（`UI3.Renderer.cppm:162-171`）。
- 所有绘制 API 都显式接收 `ID2D1DeviceContext*`（`UI3.Renderer.cppm:82-87`）。
- **全局工厂**：几何（`ID2D1PathGeometry`、`ID2D1TransformedGeometry`、圆角描边样式等）经 `SharedD2DFactory()` 创建（如 `UI3.Renderer.cpp:718`、`:740`、`:1992`）；文本格式与布局经 `SharedDWriteFactory()` + `SharedFontCollection()`（`:2385-2403`、`:2472-2479`）。
- 遮罩/模糊：遮罩用上下文从**当前绑定上下文的所属设备**新建（`deviceContext->GetDevice` → `CreateDeviceContext`，`UI3.Renderer.cpp:800-806`），再 `CreateEffect(CLSID_D2D1GaussianBlur)`（`:819-820`、`:1424-1425`）。即遮罩不依赖 UI3 设备本身。
- DPI：绘制器按 `frameZoom` 缩放，换算时读上下文 `GetUnitMode/GetDpi`（`UI3.Renderer.cpp:65`、`:209`、`:1094`）；位图目标与遮罩位图都按 96 DPI 建（`UI3.Renderer.cpp:867`、`:990`、`:1471`）；设置预览把外部上下文 `SetDpi(96,96)`（`Setting.ComponentEditor.cpp:200`）。
- 渲染器内设备相关缓存清单（`UI3.Renderer.cppm:421-454`）：渐变画刷、柔光遮罩（含精确整图候选）、几何遮罩、单一实色画刷 `frameSolidColorBrush`、高光渐变、取色器三把渐变、圆头描边、超椭圆几何、遮罩上下文、高斯模糊效果、精确遮罩画刷；`DiscardDeviceDependentCaches` 全部清空并调用服务 `resetDeviceCaches`（`UI3.Renderer.cpp:268-301`）。
- 实色画刷是**单个对象反复 `SetColor`**（`UI3.Renderer.cpp:576-593`），按创建它的上下文绑定设备。
- 主栏的 `resetDeviceCaches` 服务遍历 `owner->svgMap/pngMap`、按钮图标、笔预览、取色器（`UI/Bar/Bar.Main.cpp:78-91`）——即“哪些图元算本实例的设备资源”由 owner 决定。

### 1.3 SVG/PNG 与 WIC/GDI【事实】

- SVG 用 lunasvg 在 CPU 栅格化（`UI3.Primitive.cpp:28`、`:602`），再 `deviceContext->CreateBitmap` 上传（`:647`）；PNG 同样 `CreateBitmap`（`:860`）。**生产绘制路径没有 WIC**；WIC 只出现在形状编辑测试的存图函数 `SaveEditorPng`（`UI/Bar/Bar.ShapeEditor.cpp:243-263`）。
- 位图缓存字段在图元对象上：`cacheBitmap`、`cacheDeviceGeneration`（`UI3.Primitive.cppm:383-386`、`:437-440`）。判旧只比较代次数值：`if (svg.cacheBitmap && svg.cacheDeviceGeneration != deviceGeneration) svg.ResetCache();`（`UI3.Renderer.cpp:2190-2191`；PNG `:2291`）。
- GDI：只在 `GdiCompatibleBitmap` 帧目标的提交阶段 `GetDC(COPY)`（`UI3.Host.cpp:322`）；`ExternalContext` 形态不取 DC（`UI3.Host.cppm:103-107`、`:163-167`）。另有 `Bar.Zoom.cppm:64` 取屏幕 DC 读 DPI/缩放、`Whiteboard.cpp:594` 取屏幕 DC 供 ULW。

### 1.4 `ExternalContext` 帧目标与现有调用方【事实】

- `AttachExternalContext(context, generation, w, h)`：上下文指针**或**代次变化即 `Discard()` 再 `NotifyFrameTargetReady`（`UI3.Host.cpp:150-169`）；`Discard` 不替外部上下文 `SetTarget(nullptr)`（`:171-189`）。`BeginFrame` 外部形态只推裁剪（可关）、不 Clear（`:191-202`）；`EndFrame` 外部形态返回 S_OK，由宿主 `EndDraw` 后 `NotifyExternalEndDraw`（`:214-227`）。
- 位图形态 `Ensure(const RenderPipeline::DeviceEpoch&, w, h)`（`UI3.Host.cppm:55-56`）内部用 `epoch.d2dDevice->CreateDeviceContext` 与 `CreateBitmap`（`UI3.Host.cpp:107-125`），即位图形态的**参数类型**绑定 UI3 的 `DeviceEpoch` 结构（结构本身是普通值类型）。
- 设置组件页：自持 `dc`（UI3 `d2dDevice` 建）、D3D 纹理 + `CreateBitmapFromDxgiSurface`、`AttachExternalContext` → `BeginFrame` → paint → `EndDraw` → `NotifyExternalEndDraw`（`Setting.ComponentEditor.cpp:173-214`），纹理再以 SRV 交给 ImGui DX11 合成（`:60-82`）。这是“D2D 画进 D3D 纹理、同设备再由 D3D 合成”的现成样例。
- 离屏第二宿主测试与设置预览都使用 UI3 设备（UI 调查 §3.2）。

### 1.5 线程亲和性【事实 + 推断】

- `thread_local` 状态：`Button.cpp:598` 标签适配缓存；`PresentationProbe.cpp:25-29` SVG 观察范围（测试/诊断）；`Animation.cppm:898` 字号登记帧序；`FramePacing.cppm:513` 线程计时器；`RenderPipeline.cpp:42` 当前帧诊断指针。它们按线程各自一份，换线程只是另起一份。【推断】不阻止在 Draw3 线程运行，但 `CurrentFrameDiagnostics()` 在非 RenderPipeline 线程恒为空，UI3 诊断/阶段计时不会生效。
- 进程级、带锁的全局：共享光照 `GetSharedLightingRegistry()`（`UI3.Lighting.cpp:588-598`，`PublishSharedLighting` 在锁外回调订阅者 `:676-692`）；光照指针通知（`:701-743`）；主题监听（`UI3.Theme.cpp:30-38`）；Primitive 日志去重（`UI3.Primitive.cpp:54-55`）。
- 形状编辑的光照订阅回调直接 `RenderPipeline::Request(Client::SelectionOverlay)`（`UI/Bar/Bar.ShapeEditor.cpp:57-67`）——唤醒目标写死为 UI3 客户端。
- 主栏帧推进依赖 `RenderPipeline::FrameContext`（`frame.epoch.generation`、`frameTime`）与 `FrameResult`（`Bar.RenderLoop.cpp:9541-9547`、`:10233-10239`）；`BarAtomic::wait/sustainFlag/renderOnceFlag` 是进程全局（`UI/Bar/Bar.Atomic.cppm:11-19`）。

### 1.6 Draw3 侧 D2D 现状【事实】

- `GraphicsDeviceResources{device, context, dxgiDevice(IDXGIDevice1), adapter, factory(IDXGIFactory2), driverType, featureLevel}`（`Draw3.GraphicsInitialization.cppm:33-42`），无 D2D 成员。创建标志只有 `BGRA_SUPPORT`（`Draw3.GraphicsInitialization.cpp:295`），并 `SetMaximumFrameLatency(1)`（`:339`）。
- 产品代码 `Drawing/Draw3/` 下无 `ID2D1` 使用；唯一例外是测试 `RunWhiteboardPatternValidation`：WARP 设备上 `D2D1CreateFactory(SINGLE_THREADED)` → `CreateDevice(dxgi)` → `CreateDeviceContext`（`Draw3.RendererPattern.cpp:261-272`），在 Draw3 纹理上 `CreateBitmapFromDxgiSurface` 并 `BeginDraw/EndDraw`，与 `InkRenderer` 的 D3D 合成在同一线程交替执行（`:279-316`）。

### 1.7 推断与风险

- 【外部常识】D2D 资源（几何、描边样式）只能与同一工厂创建的设备/上下文混用，否则 `D2DERR_WRONG_FACTORY`。UI3 的几何来自 `RenderPipeline::D2DFactory()`，因此【推断】Draw3 上若要直接复用 UI3 绘制代码，其 D2D 设备须由 UI3 的同一个多线程工厂创建（或改动 UI3 的工厂来源）。上面的测试用了自建单线程工厂，只调用 `DrawThemePattern`（未经 UI3 几何），所以不构成反例。
- 【推断】代次命名空间：UI3 代次从 1 递增；若 Draw3 侧为其 D2D 上下文另编代次且数值与 UI3 重叠，`AttachExternalContext` 仍会因上下文指针不同而丢缓存，但挂在图元上的 SVG/PNG 位图只比数值，**同一图元对象若先后在两个设备上绘制**可能误用旧设备位图。白板实例若使用独立克隆的图元，此风险不出现。
- 【外部常识，未核实】D2D 与应用共用一个 D3D11 即时上下文时，D2D 的 `BeginDraw/EndDraw` 会改动/恢复多少 D3D 管线状态，与 OS 版本（Win7 Platform Update vs Win8+ 的 D3D11.1 `ID3DDeviceContextState`）相关；Draw3 渲染器是否在每个 pass 重设全部状态未逐项核对（`Draw3.Renderer.cpp`/`RendererShapes.cpp` 各约 18-19 处 `*SetShader/RSSetState/OMSetBlendState`）。
- 【推断】Draw3 设备在 WARP 回退时 D2D 同样可用（UI3 自身默认即 WARP）。

---

## 2. 主栏运行状态拆分

### 2.1 已是 `BarUISetClass` 成员（可随实例复制）【事实】

`UI/Bar/Bar.Main.cppm:940-1731`：

| 类别 | 成员（行） |
|---|---|
| 窗口/媒体/按钮 | `barWindow`(:979)、`barMedia`（含 `formatCache`）、`barButtonSet`（含已发布布局 `committedLayout` 等，`Bar.Button.cppm:241-252`） |
| 绘制 | `spec`(UIRendering)、`specTarget{spec}`（GDI 兼容帧目标）、`lightingStateMachine`、`penPreviewRendering`、`colorPicker` |
| 状态/样式 | `barState`(:1016)、`barStyle`、`startupPlacement` |
| 面板 | `geometryAttribute`、`constructionPrompt`、`eraserAttribute`、`statusIndicator`、`recallAttribute`、`mainPanel/morePanel/colorPickerPanel/annotationTooltipPanel/overflowTooltipPanel/bottomDockIndicatorPanel/drawAttributePanel`、`panelStack`(:1029-1043) |
| 撤回 chrome | `recallChromeMutex`(:1055)、`recallChrome`、`recallChromePresentation`、空闲期限 |
| 图元表 | `shapeMap/superellipseMap/svgMap`(:1063-1065)、`pngMap`、Logo 外观快照 |
| 命中快照 | `presentedButtonHits_/candidateButtonHits_/presentedVisualHits_`（:1469-1471） |
| 交互小件 | `mainButtonClickPulseSerial`、`toggleClickCoalescer`(:1592) |
| 边缘光标光 | `borderCursorLightMutex`(:1594) 起的一组：屏幕点、序号、可见区域 `borderCursorVisibleRegions[10]` |
| 窗口直移 | `directWindowDragMutex`(:1613) 起：直移阶段/位移、`committedWindowScreenBounds`、`committedWindowHandle`、`nativeDirectMove` |
| 显示 | `displaySubscription`(:1640)、`pendingDisplay*`、`pendingWorkArea*`、`pendingDisplayDpi` |
| 底部停靠 | `bottomDockMode`(:1658) 起约 60 个原子量（模式/相位/弹性偏移/已呈现映射/拖动会话/过渡序号） |

### 2.2 非成员的运行状态（文件级/进程级）【事实】

- `Bar.Main.cpp` 匿名命名空间：`currentPageHasContent`(:212)、`whiteboardActive`(:226) 等工作区/内容/PPT 事实（UI 调查 §2.1）。
- `Bar.Interaction.cpp`：`barPointerMouse`(:557)、`barTouchContext`(:558)、`barProducerRoute`、`barTouchProducer`、指针取消/序号原子量（:559-575）、`mainNativeCaptureOwnership`(:822)、`pendingMainInput`(:1133，≤512)、`mainInteractionAwaitContext`、`MainInteractionHandlerScope` 计数（:1955-1975）。
- `Bar.RenderLoop.cpp`：`barRenderCoordinator` 单例（:2036-2039）；`BarUISetClass::Rendering()` 只建一个（:2042-2058）。离屏测试另建协调器：`CreateBarOffscreenRenderCallback(owner, present)` 新建 `BarRenderLoopCoordinator(owner, present)`（:10245-10257），证明协调器本身可按 owner 多实例化，但提交端仍是 `UPDATELAYEREDWINDOWINFO`。
- `BarAtomic::wait/sustainFlag/renderOnceFlag`（`Bar.Atomic.cppm:11-19`）。
- 渲染辅助直接读全局实例：`DrawStyle(state)` 读 `barUISet.barStyle.darkStyle`（`Bar.RenderLoop.cpp:959-962`）。
- 交互热路径直接读全局：`FreezeMainPresentedButtonHit` 全部经 `barUISet.*`（`Bar.Interaction.cpp:1169-1215`）；`BarLayoutToScreen` 读 `barUISet.BottomDockPresentedSnapshot()`（:546-551）；`IsAutoCollapsePointerHit` 读 `floating_window` 与 `barUISet.borderCursorVisibleRegions`（:1030-1039）。
- 按钮动作 `clickFunc` 写 `barUISet.*` 与全局产品函数（UI 调查 §2.4）。

### 2.3 配置（共享）及读取点【事实】

- 持久配置：`BarLayoutConfigValues`、`GetBarLayout/ReplaceBarLayout/GetPanelLayout/ReplacePanelLayout`（`Other/Other.Config.cppm:352-364`、`:859-866`）。
- 每帧读取：`config.UI.Bar.IconOrder`、`ExpandDirectionAdjustment`（`Bar.RenderLoop.cpp:2208-2211`）；工作区入场配置 `config.UI.Bar.Workspace.{Whiteboard,Ppt}.{AutoDockMask,Direction}`（`Bar.RenderLoop.cpp:9849-9875`）；`BarUiEdgeLightingEnabled/BarUiDynamicEdgeLightingEnabled`（`Bar.Main.cpp:151-152`）、`BarUiDebugModeEnabled/BarUiDebugFrameRateEnabled`（`Bar.RenderLoop.cpp:5715-5717`）。
- 已发布布局的读取口挂在 `barUISet.barButtonSet`（设置预览即如此，`Setting.ComponentEditor.cpp:41-42`、`:143-172`）；渲染帧开头 `ConsumeLayoutReload()`（`Bar.RenderLoop.cpp:9549`）。
- 工具状态不是主栏私有：每帧 `GetStateModeVersionedSnapshot()`、`GetWorkspaceSceneSnapshot()`（`Bar.RenderLoop.cpp:2218-2236`）——笔/颜色/工具是进程级 `stateMode`。

### 2.4 动画推进与休眠【事实】

- 调度：RenderPipeline 唯一渲染线程，帧率只接受 30/60（`RenderPipeline.cpp:611`、`:622-625`）；无请求即 `WaitForSingleObject(wakeEvent)`（:731-745），有请求按 `interval` 节拍等待（:752-763）。客户端返回 `Continue/Retry` 则下一批续帧，`Idle` 不续（`DispatchState::Complete`，:338-371）。
- 主栏帧阶段：`WakeAndSnapshot → … → CalculateDirtyAndDrawPresent`（UI 调查 §2.2）；动画时钟 `FrameAnimationClock`（`Bar.RenderLoop.cpp:567`；类定义 `UI3.FramePacing.cppm:89-138`，休眠后首帧 dt=0、单帧 dt 上限 50 ms）。
- 续帧/休眠依据：`renderOnceFlag`、底栏拖动、光照变化（`Bar.RenderLoop.cpp:5667-5687`）、`sustainFlag`（:5714）、调试最终帧锁存 `DebugFrameSleepLatch`（:713；类 `UI3.FramePacing.cppm:277-312`）；无活动时 `animationClock.SuspendForIdle()` 并返回 Idle（:9469-9473），注释“共享调度器负责唯一休眠点”。
- 调试框：红=本帧刷新范围，绿=休眠前最终帧，蓝=本次 ULW 的 HWND 边界（`Bar.RenderLoop.cpp:8746`、`:8801-8820`）；PageControl 有同构字段（`PageControl.cpp:323`、`:1540`、`:1627`）。
- Draw3 线程的休眠：绘制线程在 `ContactInputCoordinator` 上等待（`WaitForWake`/`WaitForFrameDeadline`，`Draw3.ContactInput.cppm:316-323`；用例 `DC:8029-8053`），外部唤醒统一走 `PublishControlWake()`，唤醒种类只有 `General/Command`（`Draw3.ContactInput.cppm:224-228`）。

---

## 3. 主栏输入链

### 3.1 现状【事实】

- **鼠标**：Window Service 的 `messageCallback` → `QueueWindowMessageInLayoutSpace`（`IdtMain.cpp:4101-4110`；实现 `Bar.Interaction.cpp:10232-10289`）：过滤 Pointer 派生的兼容鼠标（`IsPointerGeneratedMouseMessage`）；取原始派发 `MSG.pt`；`BarScreenToLayout` 转布局空间；Down 时 `AcquireBarNativeCapture(hwnd)`（SetCapture 票据）；Down/Move/Up 带 `Pointer::Sample` 入 `EnqueueBarPointerSample`，其他消息走 `EnqueueMainInteractionMessage`。
- **入队**：`EnqueueMainInteractionMessage` 组 `SharedInputEnvelope`，入队前 `FreezeMainPresentedButtonHit` 冻结“已呈现”命中（`Bar.Interaction.cpp:1169-1215`、`:1241-1284`）；共享邮箱 `SubmitMainContentInput`，合并规则 `CanCoalesceMainInput`（:1218-1239）。
- **布局空间**：`BarScreenToLayoutPoint(point, presented.monitorOrigin, presentedTranslation)` / `BarLayoutToScreenPoint`（`Bar.Interaction.cpp:536-551`）——布局坐标 = 屏幕 − 显示器原点 − 直移位移。
- **worker**：`BarUISetClass::Interact()` 在交互线程 `BeginInteractionWorker` + `MainInteractionHandlerScope` + 协程 `BarInteractionSession::Run`，循环 `PollGlobalMouseInput`（全局 hook 轮询）/`PumpSharedInteraction`/`WaitInteractionInput`（`Bar.Interaction.cpp:8677-8732`）。UI3 侧“主内容处理器同一时刻只有一个”（`UI3.HostInput.cppm:102-104`），表面注册键 `HWND + contentInstance`、`contentInstance` 今天恒 0（`:43-53`）。
- **触摸/笔**：`barWindowMsgCallback` 先 `Pointer::Touch::HandlePointer`（PointerMode 下 Pointer 直接进业务，`Bar.Interaction.cpp:3233-3234`）；`RegisterNativeTouchInput` 把 Bar 作为五窗之一登记（`:3207-3212`）；`DeliverBarTouch` 把接触译成 `WM_LBUTTONDOWN/MOVE/UP` 的 `ExMessage`，坐标取样本屏幕点，`SetKeyBoardDown(VK_LBUTTON)`、`AcquireBarNativeCapture(hwnd, route)`（:3141-3189）；取消 `CancelBarTouch`（:3190-3203）。规范：`.trellis/spec/native-desktop/ui-pointer-session.md` §3（来源仲裁、五窗 TouchContext、“Move/Up 锁定 Down owner”）。
- **命中**：主栏无 `WM_NCHITTEST`；`ProbeBarTouch` 只看窗口可见/启用/呈现 alpha，注释“系统已按分层窗口像素把这一指投给主栏”（`Bar.Interaction.cpp:3134-3140`；规范“第十一轮替代”条）。对比：PageControl（`PageControl.cpp:3772-3778`）与 SelectionOverlay（`SelectionOverlay.cpp:236`）用显式场景命中回答 `WM_NCHITTEST`。
- **悬停/光效**：边缘光标光依赖 Bar HWND 的 `WM_INPUT` Raw 鼠标（`Bar.Interaction.cpp:3292-3300`）与 `RegisterBorderCursorLight`；悬停提示来源 `hoverHintSource`（`Bar.Main.cppm:1024`）。
- **长按/拖动**：主按钮移栏、预设拖选、选色板、粗细滑轨、FineDial 等连续操作用 `MouseChannel` Raw 补充与各自阈值（规范 §3 “Bar 主按钮移栏/停靠…”）。

### 3.2 Draw3 输入层可提供什么【事实】

- 主 Drawpad 只有一个绘制 producer：RTS（扩展/基础 XY）或 WM_POINTER 或 Win32Mouse（`.trellis/spec/native-desktop/input-and-ink.md:10-19`、`:161-170`）；RTS `SetAllTabletsMode(TRUE)`，即整窗所有触摸/笔（及鼠标）接触都进 RTS。RTS Down 发布点 `Draw3.RealtimeStylus.cpp:263-290`；WM_POINTER 分支 `Draw3.WindowControl.cpp:3382-3460`。
- 接触协调器已有“拒收但继续观察位置”的路径：`DiscardUntilTerminal` + `ObserveDiscardedContactCursor` + `TryReadObservedContact`（`Draw3.ContactInput.cppm:270-276`），以及整体门禁 `SetAdmissionBlocked`（:277）。
- RTS 模式下 `WM_MOUSE*` 只驱动光标反馈，不发布绘制接触（`input-and-ink.md:19`）。

### 3.3 推断

- 【推断】在单一白板 HWND 内，系统不再按 ULW alpha 替主栏做命中；主栏目前只有“已呈现按钮/面板/形状”的分项命中（`HitTestPresentedButton`、`FrontPresentedPanel`、`HitTestPresentedShape`，`Bar.Main.cppm:1004-1011`、`:1044-1047`）与 10 个外接矩形的可见区域表（`Bar.Interaction.cpp:8992-9083`），没有一个“该点是否落在主栏可见像素/交互区”的统一查询。
- 【推断】主栏交互代码假设 SetCapture、`GetGUIThreadInfo`、`WM_CANCELMODE/WM_CAPTURECHANGED` 等以 Bar HWND 为对象（`Bar.Interaction.cpp:3214-3270`），从 Draw3 接触喂入时这些窗口语义没有对应物。
- 【推断】Draw3 接触身份（tabletContextId/contactId、`ContactSnapshot`）与主栏的 `Pointer::Sample{source, device, contact, generation}` 是两套身份模型。

---

## 4. 白板翻页、菜单、主题面板与弹窗

### 4.1 现状【事实】

- `PageControl` 的白板形态 `WorkspaceMode::WhiteboardExpanded`，只用左右下两个 HWND（`PageControl.cppm:37-61`），始终锚定左右下角，不读 PPT 用户位置（`:1270-1272`）；白板态输入策略只允许点击（`:44-61`、`:214`、`:260-274`）。
- 白板状态 `WhiteboardState{expandedLayoutTarget, active, currentPage, totalPage, previous/page/next Enabled+Interactive, nextIsAdd, switching, generation, backgroundRgb, pattern, unsaved, menu}`（`PageControl.cppm:853-873`）；回调 `WhiteboardCallbacks{previousPage, nextPage, closeWhiteboard, changeTheme}`（`:954-960`）。
- 菜单控件 id（`PageControl.cpp:1068-1092`）：5=更多开关、8=主题开关（`menu` 0/1/2）、6=关闭白板（回调）、7=最小化（放映中拒绝，直接调全局 `RequestWhiteboardWindowView(true)`）、9-14=六种底色、15-17=三种纹理（回调 `changeTheme`）。菜单开合写 `publishedWhiteboard.menu` 并 `RequestAll()`（:1059-1066）。翻页 `InvokeDirection` 拒绝切换中/最小化中的请求（:982-1000）。
- 内容是 `BarPageSurface` 场景（`PageControl.cpp:137-138`），文案含关闭/最小化/主题（:1173）；每个 `SurfaceState` 堆上持帧目标并绑定场景（:256-265），提交为 GDI 兼容 + ULW（UI 调查 §1.1）。
- `BarPageSurface` 接口与宿主解耦：`ConfigurePagination/SetBounds/BindFrameTarget/PrepareDeviceGeneration/ReleaseDeviceResources/CommitPresented/SamplePointer/HitTest/PointerDown/Up/Move/Cancel/Advance/Render(ID2D1DeviceContext*, time)`，`SetHooks{invalidate, wake}`（`UI/Bar/Bar.Scene.cppm:110-182`）。
- 主题色板常量 `WhiteboardVisual::ThemeColors`（`Whiteboard.Theme.h:12-13`），主题预览用 `DrawThemePattern`（:17-38）。主题权威在 Draw3：产品 `RequestWhiteboardTheme` → `Draw3::RequestWhiteboardTheme`（`IdtState.cpp:1823-1831`），默认值写回配置（`IdtMain.cpp:4336`），页快照带回 `whiteboardTheme`（`IdtState.cpp:4729`、`:4884-4885`）。
- 白板中会出现的其他弹出物：主栏面板（笔属性、取色器、橡皮、几何、撤回、More、提示）都画在 Bar 同一 HWND（UI 调查 §2.2）；形状编辑在 `SelectionOverlay`；设置窗口（D7）。【未核实】白板流程中是否还有 `UI::MessageBox` 等模态弹窗（`ProbeBarTouch` 已把 `MessageBox::IsShowing()` 当阻挡，`Bar.Interaction.cpp:3139`）。

### 4.2 形状编辑宿主【事实】

- `SelectionOverlay::Render` 每帧取 `ProductShapeUiSnapshot()`、按图形中心找显示器工作区、`GetWindowRect(Bar)` 作为障碍 → `Configure` → `Advance`；最小化时请求一次失焦；`NeedsPresent` 才提交；`PrepareDeviceGeneration(frame.epoch.generation)` + `frameTarget.Ensure(frame.epoch, …)` + `PresentShapeEditorFrame` + ULW（`SelectionOverlay.cpp:103-145`）。
- 输入：UI3 表面事件 → `Contact(message, screenPoint, source, contactId, touch, pen, seconds, captureOwned, presentedRevision)` 或滚轮 `Pointer`（`SelectionOverlay.cpp:146-155`）；`Tick` 读快照的 `finishedEditingSession` 并 `QueueInteractionComponentAction(RestoreToolAfterShapeEditing)`（:156-170）。
- 场景接口 `ShapeEditorSurface`（`Bar.Scene.cppm:201-239`）：`Hit(POINT screen)` 可作 Down 路由判定；`SetActionSink` 是动作隔离缝；默认动作走静态 `IntentSender()` → `PublishShapeUiAction`（`Bar.ShapeEditor.cpp:515-540`）。

---

## 5. 白板背景与平移

### 5.1 图案绘制代码【事实】

- Freeze 归属（默认，`Draw3.WhiteboardModel.h:22-28`）：`ConfigureBackgroundScene` 的 `drawContent` 先 `FillRectangle` 底色，再 `DrawThemePatternPhase(dc, rect, rgb, pattern, followPhase.xDip, followPhase.yDip, brush)`（`UI/Whiteboard/Whiteboard.cpp:200-230`）；`DrawThemePatternPhase` 是纯 D2D（`FillEllipse`/`DrawLine`，按序号直算格点，`Whiteboard.Theme.h:43-71`）。
- Draw3 后备：`InkRenderer::DrawWhiteboardPatternUnder`——CPU 枚举 shape 16 线段图元、under 混合（`INV_DEST_ALPHA, ONE`）只写 `dirty∩画布` 并用 scissor 约束（`Draw3.RendererPattern.cpp:39-110`）；**不画底色**（底色当前由 Freeze 纯色提供，`Whiteboard.cpp:220`）。门控 `CanvasFrameTraits.background`：`None / Draw3Pattern / ExternalFreeze`（`Draw3.CanvasFrameView.h:13-41`）。
- 视觉常量与相位公式、两路不得同时绘制、主题失效规则：`.trellis/spec/native-desktop/whiteboard.md:197-340`（“白板点阵/网格背景的归属与视口跟随”）。

### 5.2 为何平移退整帧【事实】

- `PlanPanPresentation`：`if (!canShift || anchor.whiteboardPatternActive || frame.whiteboardPatternActive) return PanPresentPlan::Full;`，注释“图案用屏幕 2×2 像素组的距离导数抗锯齿，整数平移也可能改变边缘覆盖率”（`DC:2174-2208`，判定在 `:2181-2182`）。规范印证：PS 用 `1.5*fwidth(d)` smoothstep 边缘（`.trellis/spec/shaders/cpu-gpu-contracts.md:177`）；whiteboard.md C2b 段“Draw3 自绘白板纹理时滚动帧退回整帧”。
- 呈现身份 `PanPresentIdentity` 含交换链指针、表面代次、输出目标、工作区/页 GUID、raster key、场景/显示代次、DPI（`DC:2150-2160`）；Scroll 计划复用上一帧：滚动矩形 + 新露出条带 + 平移后的叠加物/淡出/无效区（`DC:2183-2207`）。
- 滚动矩形只在 DComp `FLIP_SEQUENTIAL` 可用；Win7Dwm 用 `SEQUENTIAL`（bitblt）单缓冲、不支持滚动（`Draw3.TransparentPresentation.cpp:2142-2147`；`.trellis/tasks/archive/2026-11/11-24-draw3-phase-c2-canvas-tile-cache/research/flip-model-whiteboard-20261128.md` “建议记入后续阶段”第 0 条）。`Present1` 参数组装 `MakeSwapChainPresentParameters`（`TP:1424-1453`），滚动失败回退 `RejectScrollParameters`（`TP:1455`）。
- 交换链 alpha：DComp 模式 `DXGI_ALPHA_MODE_PREMULTIPLIED`，其余 `UNSPECIFIED`（`TP:2142`）；呈现模式枚举 `UlwDirtyRect / DirectCompositionVisualTree / DwmBlurBehind`（`Draw3.TransparentPresentation.cppm:30-38`）。
- 视口：C2a 起恒为整数设备像素（`whiteboard.md` C2a 段）。

### 5.3 推断

- 【推断】背景若与墨迹同在一张被“滚动”的 backbuffer：滚动整体平移的像素包括背景；只有当图案光栅化对整数平移严格不变时，新露出条带才与平移部分拼得上——这正是 `:2181` 所否认的（导数 AA 依赖 2×2 quad 对齐，奇数像素平移可能不同）。D2D 路径（`DrawThemePatternPhase`）的面积覆盖 AA 是否对整数平移逐位不变，本次未验证。
- 【推断】叠加物（光标等）当前已按“锚帧叠加物平移后加入脏区”处理（`DC:2195-2198`）；控件若画进同一 backbuffer，会被滚动带走，需要同样处理或在独立层。

---

## 6. 白板窗口生命周期挂点与 Freeze 依赖

### 6.1 挂在 Freeze 上的白板窗口行为【事实】

- 规格：`role == Freeze` 时设图标、`whiteboardMinimizeAllowed = !PptPresentationActive()`、`whiteboardCloseRequested`、`whiteboardViewRequested`、`whiteboardMinimizedChanged`（后者通知 PageControl/SelectionOverlay 并 `Request(Bar)`、`Request(WhiteboardFreeze)`）（`IdtMain.cpp:4067-4082`）；Freeze 标题为白板窗口标题（`:4114-4115`）；`freeze_window = Handle(Freeze)`（`:4196`）。
- 消息：`DefaultWindowProc` 对 Freeze 处理 `WM_SYSCOMMAND SC_MINIMIZE/SC_RESTORE`→`DispatchWhiteboardViewRequest`、`WM_SIZE`→`ConfirmWhiteboardWindowView`、`WM_CLOSE`→`DispatchWhiteboardClose`（`Window.cpp:196-229`）；三者都以 `Handle(WindowRole::Freeze)==hwnd` 且 owner 线程为前提（`Window.cpp:737-760`）。
- 白板模块：业务回调 `Whiteboard::Initialize(BusinessCallbacks)`、`PublishActive/PublishExpandedLayoutTarget/PublishPageSnapshot/PublishCanvasViewport/BackgroundPrepared/BackgroundMatchesActive`（`Whiteboard.cppm:148-163`）；背景注册 `Client::WhiteboardFreeze`（`Whiteboard.cpp:1263-1265`）。
- 视口发布：`publishWhiteboardViewport` 仅 Freeze 归属且 `background == ExternalFreeze` 时发布（`DC:26900-26925`）。
- 存储：白板 `whiteboardStore.emplace(options)`（`options.root = observer_.whiteboardRoot`，`DC:27873-27891`），在 `Run()` 内（Draw3 调查 §1）。

### 6.2 Freeze 依赖点清单（删除 Freeze 需触及）【事实】

| 类别 | 位置 |
|---|---|
| 角色枚举/激活样式 | `Window/Window.cppm:24-40`（枚举）、`:137`（`ResolveOverlayActivationStyle` Freeze 分支） |
| 窗口服务 | `Window/Window.cpp` 76 处（组顺序 `:2390-2392`、owner 链 `:1486-1546`、`OverlayRoot` `:394-408`、白板最小化/恢复/关闭 `:2975-3202`、全屏 `Window.ShellFullscreen.h:47-64` 等，见窗口调查） |
| TopWindow 线程 | `Window.Legacy.cpp:40`（名称表）、`:114`（`IdtWindowsIsVisible.freezeWindow`）、`:151`（`Show(Freeze)`）；全局 `freeze_window`（`:23`） |
| 定格线程 | `IdtFreezeFrame.cpp:97-170` `FreezeFrameWindow`（设界 `:123-124`、首帧 `:162-167`）、`SubmitFreezeSurface/SetWhiteboardFreezeSurfaceOwned/WhiteboardFreezeSurfaceOwned`（:75-95、`IdtFreezeFrame.h:6-10`）；线程启动/停止 `IdtMain.cpp:4461-4468`、`:4644`、`:4671` |
| 故障槽 | `Helper/Helper.Fatal.h:23`（`Reason::FreezeFailures`）、`:55`（`FailureSlot::Freeze`）、`:123`；`Helper.Fatal.cpp:119`；记录点 `IdtFreezeFrame.cpp:156-157、191、202`；测试 `InkeysHeadlessTests/fatal_watchdog_tests.cpp:85-87、126-128` |
| 启动里程碑 | `Startup/Startup.Progress.cppm:44`（`FreezeFirstFrameCommitted`）；**权重表按枚举序号排列** `Startup.Progress.cpp:19-23`（41 项），删除枚举须同步权重；报告点 `IdtFreezeFrame.cpp:164-165` |
| 放大镜排除 | `IdtMagnification.cpp:89-101`（`filterRoles` 含 Freeze，数组长度 10） |
| 工作区事务 | `IdtState.cpp:4818、4846-4851、4936-4937`（`SetWhiteboardFreezeSurfaceOwned`、`Freeze::SetWhiteboardActive`）；前台判断 `:4899`；PPT 诊断角色表 `:998-1004` |
| UI3 客户端 | `RenderPipeline.cppm:77`（`Client::WhiteboardFreeze`）、`:264-268`（`WhiteboardMask`）、`RenderPipeline.cpp:64`；`IdtMain.cpp:4080`；`Setting.cpp:6919、6938`（调度顺序探针）；`InkeysHeadlessTests/render_scheduler_tests.cpp:237-253、376-391` |
| 白板背景模块 | `UI/Whiteboard/Whiteboard.cpp` 21 处 `WindowRole::Freeze` + `kWhiteboardPatternOwnedByFreeze` 分支（:88、212、500、524、629、677、890、907、947、1065、1362、1400） |
| Draw3 | `Draw3.CanvasFrameView.h:17、37`（`ExternalFreeze`）、`DC:26906-26912`；`Draw3.RendererPattern.cpp:695-698`；`Draw3.HiddenWindowTest.cpp:496、3103、5481、5664-5701、5804、5890`；`Draw3.FailedCleanupFixture.cpp:46` |
| PageControl 测试 | `PageControl.cpp:5891-6057`（Freeze 租约/几何/隐藏夹具） |
| Headless 测试 | `window_tests.cpp`（18 处，含 `2132-2154`、`2189-2191`）；`whiteboard_ui_tests.cpp:60、275、290`；`draw3_bridge_tests.cpp:1121-1122`；`draw3_canvas_pan_tests.cpp:3111-3117` |
| 其他读取 | `WhiteboardWindowGroupMinimized()` 被 Bar/PageControl/SelectionOverlay/Whiteboard/IdtState 读取（如 `Bar.Button.cpp:604、1032`、`Bar.KeyboardShortcuts.cppm:318`、`PageControl.cpp:991、2688`、`SelectionOverlay.cpp:120`、`Whiteboard.cpp:399`、`IdtState.cpp:4655-4659`） |

（`.trellis/.runtime/ui3-taskbar-dock-followup-baseline/` 下的 `IdtMain.cpp` 副本也含 Freeze，属运行时基线副本，非源码。）

---

## 7. S4/S5 的缝隙与阻碍（只列事实与风险，不设计方案）

### 7.1 已有缝隙【事实】

1. UI3 绘制入口全部接收外部 `ID2D1DeviceContext*`，遮罩上下文从所绑上下文的设备派生（§1.2）；`ExternalContext` 帧目标已在生产中使用（§1.4）。
2. Draw3 设备带 BGRA 支持；同线程 D2D+`InkRenderer` 交替绘制已在测试中跑通（§1.6）。
3. `BarPageSurface`/`ShapeEditorSurface` 是宿主无关场景，输入按点喂入，命中有查询（§4.1、§4.2）；`ShapeEditorSurface::SetActionSink` 可隔离动作。
4. 主栏协调器可按 owner 多建（离屏回调，§2.2）；`DrawMainBarContent` 与宿主解耦（UI 调查 §2.2）。
5. 主栏布局空间 = 屏幕 − 显示器原点 − 直移（§3.1），白板窗口覆盖主显示器（窗口调查 §1.2）时布局坐标与窗口客户坐标只差显示器原点。
6. Draw3 协调器有“拒收但观察位置”的接触通道（§3.2），可用于“接触不进墨迹但仍需位置”的场景。
7. 设置预览证明了“D2D→D3D 纹理→同设备 D3D 合成”的链路（§1.4），与 D1 的 Win7 手动合成形态同构。
8. Draw3 后备图案 under pass 与 D2D Freeze 相位已共享常量与相位公式（§5.1），两路都可编译。

### 7.2 阻碍与风险

**S4（窗口 + 背景）**
- 【事实】白板窗口行为（最小化/恢复/关闭、任务栏、全屏、Shell 重建）全部按 `Handle(WindowRole::Freeze)==hwnd` 判定（§6.1）。
- 【事实】Draw3 后备图案不画底色（§5.1）；现 DComp 交换链为预乘 alpha（§5.2）。【推断】不透明白板窗口需要由 Draw3 帧提供底色。
- 【事实】图案参与 backbuffer 时平移规划退整帧（§5.2）；Win7Dwm 无滚动矩形。
- 【事实】后备路径使用 Host 启动时的 DPI，未跟踪运行期 DPI（`whiteboard.md` §9 “已知限制”）。
- 【事实】启动里程碑权重表按序号排列，删枚举需同步（§6.2）。
- 【推断】`OverlayRoot()` 在无放大镜时以 Freeze 为根（窗口调查 §1.3），删除后根的回退顺序改变。

**S5（控件层）**
- 【事实】UI3 几何/文字工厂写死为 RenderPipeline 全局资产（§1.2）；【外部常识】跨工厂混用会失败。【推断】Draw3 侧 D2D 设备须来自同一工厂，否则要改 UI3 工厂来源。
- 【事实】UI3 帧推进、诊断、唤醒都以 RenderPipeline 为前提：`FrameResult`、`FrameContext.epoch`、`Request(Client::…)`（形状编辑光照订阅写死 `Client::SelectionOverlay`，§1.5）、`CurrentFrameDiagnostics()`（线程局部）。Draw3 线程的唤醒只有 `PublishControlWake` 两类（§2.4）。
- 【事实】主栏运行状态大量不在实例内：交互协程/邮箱/捕获票据/Touch 上下文、渲染协调器单例、`BarAtomic`、工作区事实原子量、按钮 `clickFunc`（§2.2）。
- 【事实】主栏命中依赖 ULW 像素 alpha 与 HWND 捕获语义（§3.1）；单 HWND 内没有现成的“主栏覆盖”统一查询。
- 【事实】主栏 dock/直移/`PresentDecision` 是“移动分层窗口”语义（UI 调查 §2.2、`Bar.Main.cppm:1612-1731`）。
- 【事实】形状编辑以 `GetWindowRect(Bar)` 作障碍、以 `canvasOrigin` 定位（§4.2）。〔2026-12-02 更正：`canvasOrigin` 在 `Draw3.ShapeRuntimeActions.inl:12–19` 有赋值，为 Drawpad 客户区屏幕原点减视口；UI 调查 §4.1 的“恒 0”为误记。〕
- 【事实】RTS 以整窗为单位接收所有接触（§3.2）；控件区接触须在 Draw3 输入层判定归属（S5 PRD“Down 时确定归属”）。
- 【推断】`stateMode`（工具/颜色）是进程级（§2.3）；“独立运行状态”的边界是否包括工具状态需在设计中界定。
- 【推断/未核实】D2D 与 Draw3 共用即时上下文时的 D3D 状态干扰（§1.7）；Win7 上 D2D 1.1 在 Draw3 HARDWARE 设备上的表现未验证（UI3 在 Win7 已用 D2D 1.1，但默认 WARP）。
- 【推断】UI3 调度只支持 30/60 Hz（§2.4），Draw3 画布帧率另有节拍；D1 要求“各层按各自刷新率”，两种节拍在同一线程上的协调未有先例。

---

## Related Specs

- `.trellis/spec/native-desktop/ui-pointer-session.md` — 主栏/分页指针会话、Raw 补充、五窗 TouchContext、主栏触摸准入（“第十一轮替代”）。
- `.trellis/spec/native-desktop/whiteboard.md:197-340` — 图案归属、相位、视口通道、Freeze 不变量、C2a/C2b/C2c 摘要。
- `.trellis/spec/native-desktop/canvas-pan.md` — 平移、惯性、触控板入口。
- `.trellis/spec/native-desktop/input-and-ink.md:5-25、114-170` — 输入归一化链、RTS 回退、输入后端选择。
- `.trellis/spec/native-desktop/ui3-layers.md` §4 — 宿主边界合同（`ExternalContext`、裁剪责任、`contentInstance`）。
- `.trellis/spec/shaders/cpu-gpu-contracts.md:177` — 后备图案 `fwidth` AA 与 D2D 差异。
- `.trellis/tasks/archive/2026-11/11-24-draw3-phase-c2-canvas-tile-cache/research/flip-model-whiteboard-20261128.md` — FLIP_SEQUENTIAL、滚动矩形支持范围、虚拟表面评估建议。

## External References

- 无（本次未联网）。标为【外部常识】的两条（D2D 跨工厂资源混用、D2D/D3D 即时上下文状态交互）需在设计阶段以官方文档核对。

## Caveats / Not Found

- 未逐行通读 `Bar.Interaction.cpp`（10339 行）与 `Bar.RenderLoop.cpp`；全局引用以 grep 与关键函数为据。
- 未核对 Draw3 渲染器每个 pass 是否完整重设 D3D 管线状态。
- 未核实白板流程中是否存在其他模态弹窗。
- 主栏跨显示器时布局空间与白板窗口（主显示器）的关系未核实。
- 未运行任何构建或测试。
