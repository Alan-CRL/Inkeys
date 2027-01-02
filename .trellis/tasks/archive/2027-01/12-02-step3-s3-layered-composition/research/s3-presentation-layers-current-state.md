# Research: S3 分层合成——呈现后端、帧循环、光标、形状编辑与 UI3 休眠/调试框现状

- **Query**：为第3步 S3（Draw3 线程上的分层合成：墨迹画布之上的形状编辑层、光标/叠加物层；Win8+ 各层独立 DComp visual，Win7/无 DComp 由统一辅助循环手动合成并 `Present1` 多脏区；层纹理按内容动态扩展；保留休眠与红/绿/蓝调试框；SelectionOverlay 迁入 Draw3 线程光栅化）摸清现状与接缝。
- **Scope**：internal（只读；未构建、未运行）。
- **基线**：`refactoring/draw` HEAD `8bb70ad2`（工作区仅有未提交的 trellis 文档）。
- **Date**：2026-12-02
- 路径前缀：`D3/` = `Inkeys/Inkeys/Drawing/Draw3/`；`DC` = `D3/Draw3.DrawingController.cpp`（34607 行）；`TP` = `D3/Draw3.TransparentPresentation.cpp`（4252 行）；`SRA` = `D3/Draw3.ShapeRuntimeActions.inl`；`SO` = `Inkeys/Inkeys/UI/SelectionOverlay/SelectionOverlay.cpp`；`SE` = `Inkeys/Inkeys/UI/Bar/Bar.ShapeEditor.cpp`；`BRL` = `Inkeys/Inkeys/UI/Bar/Bar.RenderLoop.cpp`。
- 口径：**事实**带 `file:line`；**〔推断〕**为读码推出、未运行验证；**〔外部〕**为平台文档常识、未在本仓库验证。行号只供定位。
- 前序：父任务 `research/step3-draw3-host-slots-resources-current-state.md`（Host/槽/资源）、`research/step3-whiteboard-ui-bar-current-state.md`（UI3 宿主、形状编辑定位）；C3 `design.md` §1（`FrameOverlaySet`）。

---

## 0. 结论摘要

1. **三个后端、一份 backbuffer**：DComp（`CreateSwapChainForComposition` FLIP_SEQUENTIAL 2 缓冲 + **单个** root visual，`Commit` 只在初始化/退休时调用）、Win7Dwm（枚举名 `DwmBlurBehind`：`CreateSwapChainForHwnd` **SEQUENTIAL 单缓冲** + `DwmEnableBlurBehindWindow`）、ULW（无交换链，离屏 backbuffer → staging 读回 → DIB → `UpdateLayeredWindowIndirect`，每次调用一个 `prcDirty`，多脏区靠多次调用）。**Win7Dwm 与 DComp 走同一 `PresentSwapChain`，今天已经用 `Present1` 提交最多 16 个脏矩形**（`TP:2320–2356, 2780–2792`）。
2. **叠加物仍画进同一 backbuffer**：`FrameOverlaySet`（激光笔尖/光标/调试标记）由 `DrawFrameOverlays` 在合成末尾画入，`Present(..., overlays)` 只记摘要 `LastFrameOverlaySummary`，不改提交（`TP:2711–2712`）。叠加物范围靠“与帧脏区相交即补画”的收敛循环并入画布脏区（`DC:33918–33943`）。
3. **帧循环**：固定帧率 `1000/target_fps`（启动时选定），帧开头 DComp 可选 waitable 等待（`PrepareFrameLatency`），帧尾 `WaitForFrameDeadline`（QPC + 粗等 `WaitForSingleObject` + 末段自旋）并按后端合成时钟微调相位；空闲时 `WaitDequeue` 完全阻塞，由输入、控制唤醒（`RequestControlWake`）、命令唤醒、节拍唤醒叫醒。**Draw3 绘制线程是 D3D 即时上下文唯一使用者，全仓没有任何 `SetMultithreadProtected`/`ID3D1xMultithread`**。
4. **Draw3 生产路径没有 D2D**：渲染全为 D3D11 着色器；D2D 只出现在一个像素对照测试里（`D3/Draw3.RendererPattern.cpp:266`）。设备创建标志已含 `D3D11_CREATE_DEVICE_BGRA_SUPPORT`（`D3/Draw3.GraphicsInitialization.cpp:295`）。
5. **形状编辑今天分两半**：图形本体（编辑中对象）由 Draw3 画进 **L1 焦点层**（构造期在 L0），随画布合成上屏（`SRA:158–185`）；外框、控制点、连接线、浮条、色板、取色器、边数面板全部由 **SelectionOverlay（UI3/D2D，RenderPipeline 渲染线程，UI3 设备）** 绘制，独立 ULW 窗口、**每次呈现整窗重画、不带脏区**（`SE:2601–2637`），窗口按内容外框 `SetBounds`（拖动时按 256×scale 块只扩不缩，`SE:1548–1562`）。**SelectionOverlay 没有红/绿/蓝调试框**。
6. **输入**：SelectionOverlay 自己是一个分层窗，`WM_NCHITTEST` 按已呈现帧命中返回 `HTCLIENT/HTTRANSPARENT`，触摸按像素 alpha 投递；自己处理 `WM_TOUCH`/`WM_POINTER`(笔)/鼠标 → UI3 交互 worker → `ShapeEditorSurface::Contact`（含本地预测 `EditSession`）→ `PublishShapeUiAction` → Host bridge 命令 + 命令唤醒 → Draw3 `shapePreviewSlot` 合并执行 → `PublishShapeUiSnapshot` → 刷新回调请求 UI3 重画（`SO:86–95, 145–229`；`D3/Draw3.Host.cpp:5013–5023`）。Draw3 不感知 SelectionOverlay 的存在。
7. **UI3 可借鉴的机制**：`DirtyRegionTracker`（按视觉键记录已提交/当前范围，解出**单矩形**损伤）、`ResolveDebugDamage`/`ResolveDebugFrameRect`（红/绿框几何与擦旧框）、`DebugFrameSleepLatch`（活动结束后补一帧绿框最终帧）、主栏容量（只在突破时扩、闲置且明显过大才收）`CanShrinkIdleBarBacking`、`FrameResult::{Idle,Continue,Retry,DeviceLost}` 休眠协议。蓝框颜色 `RGB(0,120,255)` 是主栏本地常量。
8. **C1 遗留**：橡皮精灵按 32..1024 的 2 次幂分档，跨档时在绘制线程同步 CPU 栅格化整枚精灵和全部 mip 并建 IMMUTABLE 纹理（`D3/Draw3.RendererPrimitives.cpp:311–372`），C1 日志 13–15 ms（Debug，推测，未单独计时）；激光书写抽动仅有“可先对比关闭预测”一句线索，无调查数据。

---

## 1. 呈现后端现状

### 1.1 模式与选路

| 项 | 事实 | 位置 |
|---|---|---|
| 枚举 | `TransparentPresentMode{UlwDirtyRect, DirectCompositionVisualTree, DwmBlurBehind}`；首选 DComp；Win7（<6.2）候选 DComp/DwmBlurBehind/ULW | `D3/Draw3.TransparentPresentation.cppm:29–38` |
| 辅助选择输出 | 只有非 ULW 模式建辅助 presenter（`DrawpadPresentation` ULW）；ULW 主窗自己切 `WS_EX_TRANSPARENT` 承担选择态 | `.cppm:40–44`；`TP:2207–2214` |
| 输出目标 | `TransparentOutputTarget{PrimaryDrawpad, SelectionUlw}`；帧开头按 `CanvasSelectionUsesAuxiliaryOutput` 计算并 `SetOutputTarget` | `.cppm:46–50`；`DC:31273–31296` |
| Impl 成员 | `primaryWindow`、`selectionWindow`、单个 `swapChain`、`primaryUlwPresenter`、`selectionUlwPresenter`、`directCompositionPresenter`、`dwmBlurPresenter` | `TP:1593–1600, 1988–1991` |
| 初始化顺序 | `ReleaseAttempt` → 能力检查 → `ConfigureWindow`（改样式）→ 非 ULW 才 `CreateSwapChain` → `renderer->Init(device, context, swapChain, w, h)` → `InitializePresenter` | `TP:2217–2318` |

### 1.2 DComp（Win8+）

- **树结构（事实）**：`DCompositionCreateDevice(dxgiDevice)` → `CreateTargetForHwnd(window, TRUE)` → `CreateVisual(rootVisual)` → `rootVisual->SetContent(swapChain)` → `SetRoot` → `Commit`（`TP:1500–1538`）。**只有一个 visual**，没有子 visual、没有 `IDCompositionSurface`/`VirtualSurface`、没有 `SetOffsetX`（全仓 grep `AddVisual|CreateSurface|CreateVirtualSurface|SetOffsetX` 无命中）。
- **Commit**：只在 `Initialize`（`TP:1537`）与 `Reset` 退休（`TP:1489`，有界等待 `WaitForDCompRetirement`，超时不得复用旧表面）。**每帧不 Commit**，每帧只对 composition 交换链 `Present1`。
- **交换链**：`B8G8R8A8_UNORM`、`ALPHA_MODE_PREMULTIPLIED`、`FLIP_SEQUENTIAL`、2 缓冲、窗口尺寸（`TP:2133–2147`）。可选 `FRAME_LATENCY_WAITABLE_OBJECT` + `SetMaximumFrameLatency(1)`，取不到句柄回退普通链；waitable 关闭时不留标志（注释给出无界堆积实测 400→1840 ms）（`TP:2080–2131, 2149–2157`）。
- **Present**：`MakeSwapChainPresentParameters` 填 `DirtyRectsCount/pDirtyRects` 与可选 `pScrollRect/pScrollOffset`（`TP:1424–1439`）；`PresentSwapChain` 先补等 waitable，再 `Present1(0, 0, &params)`，成功后插 GPU 空闲查询（`TP:2320–2356`）。超过 16 个脏区时调用方须已合成外接矩形（`TP:2783–2788`）。滚动呈现仅 DComp 主画布可用（`CanPresentScroll`，`TP:2881–2886`）。
- **输出交接屏障**：`SetOutputTarget(PrimaryDrawpad)` 时 `dcompHandoffBarrier.Arm`；交接后的首个**全帧** Present 成功后调用 `DwmFlush` 等 DWM 上屏（`TP:2525–2555, 2804–2822`）。
- **窗口样式**：DComp 需创建期 `WS_EX_NOREDIRECTIONBITMAP`（父任务调查 `IdtMain.cpp:4060–4065`）。

### 1.3 Win7Dwm（`DwmBlurBehind`）是什么

- **事实**：HWND 交换链 `CreateSwapChainForHwnd(device, primaryWindow, ...)`，`ALPHA_MODE_UNSPECIFIED`，**`DXGI_SWAP_EFFECT_SEQUENTIAL`、BufferCount 1**；注释说明 Win7 Aero 下 FLIP 链能创建且 Present 成功但 DWM 模糊合成读不到内容而黑屏（`TP:2062–2078, 2142–2147`）。
- 透明靠 `DwmEnableBlurBehindWindow` + 空区域 `CreateRectRgn(0,0,-1,-1)`：客户区按 alpha 合成且不模糊（`TP:1541–1577`）。能力检查 `CheckWin7Dwm`（`TP:179`）。Resize 时重新 `UpdateWin7Dwm`（`TP:2681–2683`）。
- **Present1 / 多脏区可用性**：Win7Dwm 与 DComp 共用 `PresentSwapChain`，**今天就以 `Present1` 传最多 16 个脏矩形**（`TP:2780–2792`），`lastObservation.dirtyRectCount` 记录实际个数（`TP:2831–2833`）。没有 scroll（`CanPresentScroll` 仅 DComp）。相位对齐用 `DwmGetCompositionTimingInfo(nullptr)` 的整桌面合成时序（`TP:1544–1545, 1682–1696`）。
- 〔外部〕bitblt（SEQUENTIAL）模型下 `Present1` 的脏矩形对 DWM 是“提示”性质，运行时仍要求 backbuffer 全部内容有效；单缓冲 SEQUENTIAL 下 backbuffer 内容跨帧保留，所以“只重画脏区再 Present1”在语义上成立——这与现在 Draw3 的做法一致，但本次未在 Win7 实机验证 DWM 实际只拷脏区。
- 运行期恢复：自动选中过 Win7Dwm 时只降到 ULW，不再重进（`TP:1628–1632`）；Win7Dwm 失败→ULW 时产品侧可重建窗口链（父任务调查 `IdtMain.cpp:4345–4350`）。

### 1.4 ULW

- **事实**：不建交换链，renderer 走离屏 backbuffer（`TP:2277–2292`）。`UlwDirtyRectPresenter`：staging 纹理（同步 1 个，异步再加 `stagingTextureAlt`）、GDI DIB section、`memoryDC`（`TP:498–583`）。
- 读回：`CopySubresourceRegion` 脏区到 staging 槽 → `Map(READ, 可 DO_NOT_WAIT)` → 只拷 `commit.region` 的行到持久 DIB（SIMD，抽样诊断）→ `UpdateLayeredWindowIndirect`（`TP:989–1156`）。
- **prcDirty**：每次调用一个矩形；全帧时 `prcDirty=nullptr`。默认一次提交外接矩形；开启“多步提交”（`multiStepCommitEnabled`，设置页开关）且区域多于 1 个时，先 `Normalize(kUlwCommitDirtyCost)` 再逐矩形多次调用（`TP:1098–1127`）。C1 实测平均每帧约 1.4 次 ULW、单次约 0.2 ms（C1 `implement.md:449`）。
- 异步读回：最多领先一帧、按刷新率节流并可对齐合成时钟（`BeginUlwFrame` 帧开头探测、`ServiceUlwBeforeFrameWait` 帧尾、`CompleteUlwBeforeIdle` 空闲前阻塞完成），会话级熔断（`TP:1668–1680, 3001–3059`）。
- `Present` 内按目标分三路：`SelectionUlw` → 辅助 presenter 同步、只用外接矩形；ULW 主画布 → `DirtyRegion` 区域；其余 → 交换链（`TP:2737–2862`）。

### 1.5 DrawpadPresentation 辅助输出

- 第二个 HWND（`WS_EX_LAYERED|TRANSPARENT|NOACTIVATE|TOOLWINDOW`），**非 ULW 模式下的桌面/PPT 选择态**改向它输出：读回同一 backbuffer，单矩形 ULW（`TP:2738–2746`），读回像素按需建立、可在隐藏回执后由 Host 回收（`ReleaseAuxiliaryReadbackResources`，`D3/Draw3.Host.cpp:3208–3238`）。白板选择态不用它（父任务调查 4.3）。
- 窗口显隐切换由 Host 侧 `readyOutputTarget`/`readyOutputRevision` 驱动：只有**全帧**成功提交后才更新 ready（`D3/Draw3.Host.cpp:2015–2045`），即“目标首个完整帧成功前不改变窗口可见性”（`.cppm:227`）。

### 1.6 合成与提交在帧里的位置；FrameOverlaySet 如何被消费

顺序（`DC` 主循环一帧内）：

1. 叠加物登记：`buildDrawingCursorVisuals()` → 激光笔尖 `FrameOverlay` → 每个光标一项（`redraw` = 数量变/外观不等价；不重画时 bounds 并入上一份范围）→ 调试标记项（`joinsConvergence=false`）（`DC:33772–33839`）。
2. 平移规划（DComp 滚动）用 `CollectPanOverlayBounds` 把叠加物范围当“不可滚动内容”（`DC:8514–8533, 33899–33912`）。
3. **收敛循环**：脏区裁剪、`Normalize(kCompositeDirtyCost)`，必要时折成单矩形；任何与脏区相交但本帧未重画的叠加物被并入脏区并标重画，直到不再新增（`DC:33915–33943`）。注释：叠加物底图重合成后必须补画，否则半透明光标叠在旧像素上会变深（`DC:33917`）。
4. 守卫：>16 个或互相重叠的矩形 → 合成外接矩形并全部叠加物重画（`DC:33953–33978`）。
5. `composeFrame`：`CompositeLayersToBackBuffer`/`CompositeFinalRegions`（L2 拷贝 → 占位遮罩 → L1/L0 算子 → 调试板 under → 白板纹理 under，`DC:22925–22942`）→ 清屏碎裂 → 激光粒子/光波/激光主体 → `DrawFrameOverlays`（只画 `redraw` 项，顺序：激光笔尖→光标→调试标记，`DC:8555–8584, 34042–34093`）。
6. `PresentFrame(frameRects, forceFull, ..., &frameOverlays)` → `presentation_.Present(...)`；滚动失败可整帧重合成再提交（`SubmitWithScrollRetry`，`DC:34122–34135`，`.cppm:142–148`）。
7. 呈现端：`impl_->lastFrameOverlays = SummarizeFrameOverlays(*overlays)`，“现有三个后端只记录摘要，提交行为不变”（`TP:2711–2712`；`D3/Draw3.FrameOverlay.h:95–119`）。

`FrameOverlay` 字段：`kind`、`bounds`（画布像素；未重画时含上一份实际范围）、`redraw`、`payloadIndex`、`joinsConvergence`（`D3/Draw3.FrameOverlay.h:29–40`）。注释明确激光主体/粒子/光波/清屏碎裂/调试板属于画布合成内容，不在此列（`:16–20`）。

---

## 2. Draw3 帧循环与节奏

| 项 | 事实 | 位置 |
|---|---|---|
| 帧率 | `configuration_.timingProfile.target_fps`，“画布帧率仍只在启动时选定（改档必须重启）” | `DC:34454`；`.trellis/spec/native-desktop/draw3-cursors.md:209` |
| 帧开头 | 恢复/Resize 之后、读输入之前 `PrepareFrameLatency`（仅 DComp waitable 有界等待；超时照常呈现；熔断则重建为普通链）；随后 `BeginUlwFrame` | `DC:31584–31630`；`.cppm:245–247` |
| 帧尾（活动） | `waitForPacedFrame(workMs)`：`intervalMs - workMs + presentation_.FramePhaseAdjustMs(...)` → `input_.WaitForFrameDeadline`；ULW 先 `ServiceUlwBeforeFrameWait` | `DC:34452–34506` |
| 等待原语 | `WaitForFrameDeadline`/`WaitForWake`：QPC 截止，余量 ≥1.25 ms 时 `WaitForSingleObject(wakeEvent, coarse)`，末段 `YieldProcessor` 自旋；被 frame-wake/wake 代次变化打断 | `D3/Draw3.ContactInput.cpp:1360–1430` |
| 计时器精度 | `timerPeriod.SetSelectionMode(...)`（选择态释放 1 ms 节拍，激光/平移保留） | `DC:31298` |
| 进入空闲条件 | `idleForCache`：无活动接触、无导航、无强制全帧、无光标请求、无速度橡皮悬停动画、无激光/粒子动画、帧脏区为空；`canIdle` 另要求无保留的形状预览、无白板唤醒 | `DC:32221–32223, 32262` |
| 空闲前 | 先 `completeUlwBeforeIdle`（ULW 最后一帧上屏）、可做后台缓存维护（每 tile 间检查输入）、概览构建、驻留驱逐、性能账本提交、崩溃恢复保存 | `DC:32225–32308` |
| 空闲等待 | 默认 `input_.WaitDequeue(record)` 完全阻塞；激光 Hold 期等 deadline；画布调试开启时每 0.5 s 醒一次；加载重试有界等待 | `DC:32302–32380` |
| 接触但不出墨 | 掌触/续接/速度橡皮面积期限：按最近 deadline `WaitForWake`；橡皮静止用 `WaitForEraserIdle` | `DC:34516–34551`；`DC:8023–8054` |
| 唤醒来源 | 输入记录（RTS/Pointer/鼠标）、`PublishControlWake`（如 `RequestFullPresent`、`RequestDrawingCursorRender`）、`PublishPacedWake`（接触中光标，不打断帧尾等待）、Bridge 命令预约唤醒（形状动作、工作区命令等） | `D3/Draw3.ContactInput.cppm:292–329`；`D3/Draw3.WindowControl.cpp:1780–1784, 2622–2633`；`D3/Draw3.Host.cpp:5013–5023` |
| 即时上下文所有者 | Host 绘制线程创建设备（父任务调查 `Host.cpp:3374`）、renderer/presenter 借用；读回、Present、光栅、缓存维护全在这条线程 | `TP:1597`；`D3/Draw3.Renderer.cpp:1180` |
| 多线程保护 | 全仓 `SetMultithreadProtected`/`ID3D10Multithread`/`ID3D11Multithread` **零命中**；Draw3 创建标志只有 `BGRA_SUPPORT` | grep；`D3/Draw3.GraphicsInitialization.cpp:295` |
| UI3 线程 | UI3 所有表面（Bar、Ppt*、WhiteboardFreeze、SelectionOverlay、Settings）共用 RenderPipeline 唯一渲染线程与 UI3 自己的设备 | 父任务 UI 调查 §1.2；`.trellis/spec/native/runtime-and-rendering.md:733` |

〔外部〕`ID3D11Multithread` 属于 `d3d11_4.h`（Windows 10 起）；Win7 上 D3D11 设备只能 QI `ID3D10Multithread`。D4 的“不开多线程保护、一个循环独占即时上下文”与现状一致。

〔推断〕现循环是“有活动就按固定帧率、无活动就零唤醒阻塞”的单一节奏，没有“多个层各自的到期时刻”这一概念；所有非画布刷新（光标、激光、形状预览）都借画布帧出图。

---

## 3. 光标渲染

### 3.1 种类与尺寸

| 种类 | 生成 | 尺寸/特点 | 位置 |
|---|---|---|---|
| 主光标（鼠标/笔） | `ResolvePrimaryDrawingCursorVisual`，样式 Arrow/Pen/HighlightPen/Dot/HighlightDot | 箭头 13×19.5 DIP；PenIcon 24 DIP；Dot 随笔宽；荧光笔矩形预览 | `draw3-cursors.md:11–17, 57–60` |
| 触摸笔光标 | 每个 Touch runtime 一个 `MakeTouchPenDrawingCursorVisual` | 逐接触，Up/Cancel 消失 | `DC:27406–27435`（`buildDrawingCursorVisuals` 自 `DC:27238`）；spec `:57` |
| 橡皮（含速度橡皮、手掌、逐 Touch） | `EraserSprite` 形状：整枚预烘焙精灵 | 速度橡皮直径随速度变（`RuntimeSpeedEraserContactDiameter`）；精灵档 32..1024 | `DC:27306–27380`；`D3/Draw3.EraserCursor.h:40–68` |
| 拒收触摸光标 | `rejectedTouchCursors` | 按帧率跟随、不出墨 | `DC:27459` 起；spec `:206` |
| 激光笔尖 | `laserTipVisuals`（主指针与各触摸激光），一个 `FrameOverlay` 覆盖并集 | `RectFromLaserDots` 半径+2 px | `DC:8535–8553, 33773–33794` |

`DrawingCursorVisual{visible, x, y, appearance}`；`DrawingCursorAppearance` 含形状、宽高、颜色/描边、中心偏移、`eraserCursor`/`eraserBaseShortSide`/`eraserDpiScale`（`D3/Draw3.PenCursor.cppm:30–55, 116–122`）。

### 3.2 预烘焙精灵与跨档尖峰

- 档位：`ResolveEraserCursorBakeShortSide`：从基准尺寸起 2 次幂，绘制短边超过当前档 1.25 倍才升档，同外观/基准/DPI 继承已升档位（`D3/Draw3.EraserCursor.h:40–68`）。
- 烘焙：`EnsureEraserCursorSprite` 配方变化时同步 `RasterizeEraserCursor`（CPU，预乘 BGRA + 完整 mip）→ `CreateTexture2D(IMMUTABLE, initialData)` + SRV（`D3/Draw3.RendererPrimitives.cpp:311–372`）；失败登记配方避免逐帧重试；设备重建 `InvalidateEraserCursorCache`（`:301–309`）。spec 合同：不在 RTS 工作、不用 `GenerateMips`、不跨设备共享（`draw3-cursors.md:159`）。
- C1 记录：Debug 构建合成段 41、80 ms 尖峰与跨档吻合（推断）（C1 `design.md:434`；`research/dirty-stats.md:154`）；实机日志“无重建帧多次 13–15 ms CPU 光栅尖峰，推测为橡皮光标跨档重烘焙（未验证）”（C1 `implement.md:448`）。C1 第 9 步“精灵预烘焙”未做，并入第3步（`11-16` 父 PRD 第3步行 ④）。

### 3.3 激光抽动

- 仅有：“激光笔书写有一定抽动，届时排查（可先对比关闭预测时是否改善）”（`11-16-inkeys3-midterm-refactor/prd.md:35` ⑤；C1 `implement.md:453`）。**未找到**任何测量数据或根因分析。

### 3.4 当前光标重画/脏区处理

- 每个光标一项 `FrameOverlay`；外观不等价或数量变化才 `redraw`，并把旧/新范围加入帧脏区（`DC:33796–33824`）。
- 光标与墨迹同处 backbuffer：移动光标 = 旧/新位置下的画布（L2 拷贝 + L1/L0 算子 + under）重新合成后再画光标，再提交该区域；C1 估算单指大橡皮约 6% 画布/帧（C1 `prd.md:207–216, 222–236`）。
- 悬停不限速（C1 `prd.md:204`：悬停每秒合成提交 700–800 次）；接触中被拒收的触摸光标走节拍唤醒（`RequestDrawingCursorRenderPaced`）。

---

## 4. 桌面形状编辑现状

### 4.1 SelectionOverlay 窗口与渲染

| 项 | 事实 | 位置 |
|---|---|---|
| 窗口 | `WS_POPUP`，`WS_EX_LAYERED|NOACTIVATE|TOOLWINDOW`，`RegisterTouchWindow(TWF_WANTPALM)` | `SO:312–318` |
| owner / Z 序 | UI 弹窗 owner 为 Drawpad；整组排序后 `PlaceSelectionOverlayBelowBar` 放在主栏下方、画布上方 | `Inkeys/Inkeys/Window/Window.cpp:1530–1531, 2566–2578, 2591` |
| 渲染线程/设备 | `RenderPipeline::Register(Client::SelectionOverlay, Render)`；UI3 设备，`FrameTarget` GDI 兼容位图 | `SO:47, 97–102, 319–331` |
| 每帧 | `ProductShapeUiSnapshot()` + 显示器工作区 + 主栏窗口矩形 → `Configure` → `Advance(frameTime)`；不可见或白板组最小化则 `Hide`；`NeedsPresent()` 为假时不重画；`frameTarget.Ensure(bounds 尺寸)` → `PresentShapeEditorFrame` → 成功后 `SetBounds`+`Show` → `CommitPresented`（命中真值随成功帧提交） | `SO:103–144` |
| 呈现事务 | `FrameTransaction` 整窗裁剪并**透明清空**，`content.Draw`，`GetDC` → `UpdateLayeredWindowIndirect`（**无 `prcDirty`**）→ `ReleaseDC` → `EndDraw` | `SE:2601–2637` |
| 外框计算 | 控制点 ±56×scale、对象 bounds ±8×scale、frameRect 四角 ±(2.5×scale+1)、浮条/面板；拖动期间按 `max(64, 256×scale)` 块只扩不缩，手势结束后收回 | `SE:1520–1564` |
| 动画 | `editOpacity`（入 .28 s EaseOutCubic / 出 .16 s）、`toolbarMotion`（.4/.24）、面板/色板/取色器、控制点 hover/press、停靠残差 `.4 s`；`FrameAnimationClock`；`AnimationActive()` 为真返回 `FrameResult::Continue` | `SE:1097–1116, 1118–1143, 1433`；`SO:129, 143` |
| 光照 | 共享光照订阅变化时直接 `Request(Client::SelectionOverlay)` | `SE:55–68, 1797–1804` |
| 调试框 | **无**（`DebugFrameSleepLatch`/`ResolveDebugDamage` 只被 `BRL` 与 `PageControl.cpp:324, 1655` 使用） | grep |

### 4.2 输入路径

- 命中：`WM_NCHITTEST` → `target->Hit(point).occupied ? HTCLIENT : HTTRANSPARENT`（按最近成功呈现帧）（`SO:236`）；spec：SelectionOverlay 是“按像素 alpha 收触摸的 ULW”，原生覆盖必须与 `Hit()` 一致，不可见热区用 alpha≤1 填充（`.trellis/spec/native-desktop/shapes.md:55, 437`；`SE:372–400`）。
- 原生：`WM_TOUCH`（`GetTouchInputInfo`，主触点优先）、`WM_POINTER*` 仅 `PT_PEN`、鼠标（过滤 Pointer 生成的兼容鼠标消息）→ `NativeContactRouting`（首触点锁定来源，最多 16 指，仅 Touch 本体手势可加指）→ `SetCapture` + 票据 → `UI3::SubmitSurfaceInput`（`SO:193–280`）。
- UI3 交互 worker：`Input` → `ShapeEditorSurface::Contact/Pointer`（`SO:145–154`）；worker 用共享核心 `EditSession` 先行算候选（`localSnapshot/localGeometry`），渲染线程 `Configure` 合并本地候选与权威快照，抬手后 500 ms 内等权威快照交还（`SE:711–726, 1023–1075`）。
- 动作：`Emit` 先看 `actionSink`（测试用），否则 `SubmitShapeUiIntent` → 静态 `IntentSender()` → `PublishShapeUiAction`（父任务 UI 调查 §2.4；`SE:515–540, 863–876`）→ `Host::PublishShapeAction`：预约命令唤醒 → `bridge.PublishShapeAction`（同手势预览可合并）→ 发布唤醒（`D3/Draw3.Host.cpp:5013–5023`）。
- Draw3 侧：`shapePreviewSlot` 接收/合并预览，批末执行最新预览（`DC:30170–30182, 31047–31049`）；`IsShapePreviewAction`/`SameShapeEditGesture`（`D3/Draw3.ShapeInteraction.h:86–99`）。
- 与 Drawpad 输入的关系（事实）：Draw3 代码中没有任何 SelectionOverlay 相关判断（`Drawing/` grep 无 `SelectionOverlay`）；分流完全靠窗口层级 + 分层窗命中。〔推断〕落在编辑层不透明像素上的触摸由系统投递给 SelectionOverlay，不会进入 Drawpad 的 RTS；`shapes.md:469` 记“SelectionOverlay 的原生触摸路径暂不改（后续并入画布窗口）”。

### 4.3 与 Draw3 的接口

- `ShapeUiSnapshot`（身份含 session/generation/documentGeneration/displayGeneration/objectRevision/objectId/pageId/workspace/pageIndex；对象、控制点、bounds、frameRect、构造状态、`canvasOriginX/Y`、displayScale 等）（`D3/Draw3.ShapeInteraction.h:12–37`）。
- **`canvasOriginX/Y` 生产有赋值**：`shapeScene()` 中 `ClientToScreen(window_.Handle())` 减去当前画布视口（`SRA:12–19`），变化时递增 `displayGeneration`（`SRA:21–29`）。〔更正〕父任务 UI 调查 §4.1 写“生产代码里没找到赋值”，与此不符。
- 发布：`PublishShapeRuntimeSnapshot` 内容相同则不发，否则递增 generation 后 `PublishShapeUiSnapshot`（`D3/Draw3.ShapeRuntime.inl:142–149`）；产品单例原子快照 + 在 `shapeUiRefreshMutex` 内调用刷新回调（`D3/Draw3.Product.cpp:26–38`）。SelectionOverlay 的回调只 `Request` UI3 帧、必要时请求主栏、唤醒交互 worker（`SO:86–95`）。
- 失焦：`RequestShapeEditorFocusLoss` 发布当前身份的 `CloseEditor`（`D3/Draw3.Product.cpp:46–55`）；白板组最小化时 SelectionOverlay 调用一次（`SO:118–122`）。完成编辑后的工具恢复经 `Tick` → `QueueInteractionComponentAction(RestoreToolAfterShapeEditing)`（`SO:155–176`）。
- 全局：`ShapeToolEntryEpoch`、`ShapeFocusLayerEnabled`、`ShapePreviewMetrics` 为函数内 static（`D3/Draw3.ShapeInteraction.h:21, 126–136`）。

### 4.4 Draw3 已经画的形状编辑内容（L0/L1）

- **焦点层**：完成的图形先进入 `CanvasFocusSession.pending`（Z 序可见后缀，当前最多一项），`drawFocusLayer` 每次清空 L1 后把待落定项（编辑中以 `editor.preview` 候选代替）画进 **L1**，不触 L2/tile/缓存（`D3/Draw3.ShapeRuntime.inl:57–98`；`SRA:158–185`）。
- **落定**：`materializeFocusLayer` 补热前像后用与笔画首次提交相同的 L1→L2 算子写入 L2，再清 L1（`SRA:213–271`）；失败走权威重放（`SRA:194–212, 272–293`）。
- **构造**：`renderPendingShapeConstruction` 在 L0 画构造预览（`SRA:764` 起；调用 `DC:33734–33739`）。
- 唯一失焦入口 `endCanvasFocus(reason)`，`PageSwitch/Resize/DeviceLost/ViewportRefresh` → Drop，其余 Materialize（`D3/Draw3.ShapeRuntime.inl:39–56`；`SRA:351–367`）。
- 每帧检查：选择模式、场景/工具变化 → `endCanvasFocus(SelectionMode|SceneChange|ToolChange)` + 清 L0 + `RequestFullPresent`（`SRA:745–762`）。
- **控制点、外框、连接线、角标、浮条均不在 Draw3 绘制**；Draw3 只发布几何（handles、frameRect）。

### 4.5 选绘切换与放映页交接如何避免旧帧

- 选择态切换：帧开头重算输出目标并 `SetOutputTarget`；ULW 模式切向辅助前先 `CompleteBeforeIdle` 把主画布停在最新画面（`TP:2530–2540`）；切回主画布时 DComp 交接屏障在首个全帧后 `DwmFlush`（`TP:2544–2545, 2804–2822`）；窗口显隐等 `readyOutputTarget`（只在全帧成功后更新，`D3/Draw3.Host.cpp:2027–2035`）。同一帧形状编辑被 `SelectionMode` 失焦落定并请求全帧（`SRA:755–757`），快照随之无对象 → SelectionOverlay `Hide`（`SO:123–126`）。
- 显示回执（PPT/工作区交接）：产品侧构造 `ShownFrameKey` 并 `ProductHost().RequestShownFrame(receipt)`（`Inkeys/IdtState.cpp:1065–1130`）；Host `PumpSurfaceRequests` 对主画布请求“先消费请求，再从画布重画全帧，窗口显示消息触发的早先帧不能冒充回执”（`D3/Draw3.Host.cpp:3198–3206`），`FinishShownFrame` 要求场景键仍当前且 `ConfirmShownFrame` 成功（`:3163–3187`）。
- 〔推断〕SelectionOverlay 与上述机制无耦合：它的隐藏/显示只跟随快照与 UI3 帧，与 Draw3 的 shown-frame/ready 目标不同步；今天两者的时序一致性依赖“快照先变空 → UI3 下一帧隐藏”。

---

## 5. UI3 渲染循环中可复用/对照的概念

| 概念 | 机制（事实） | 位置 |
|---|---|---|
| 帧结果协议 | `FrameResult{Idle, Continue, Retry, DeviceLost, Stop}`；客户端 `Request(Client)` 唤醒，返回 Idle 即休眠 | `UI/RenderPipeline/RenderPipeline.cppm:82–90, 283–317` |
| 脏区追踪 | `DirtyRegionTracker`：`BeginFrame(windowBounds)` → 每个视觉键 `Observe(key, bounds)`/`MarkChanged` → `ResolveDamage()`（**单个 RECT**，可回退全窗）→ 成功后 `CommitPresented`，失败 `RetainForRetry`；平移 `TranslateCommitted` | `UI/UI3/UI3.DirtyRegion.cppm:30–216` |
| 调试框颜色 | 红 `DebugDirtyColor RGB(255,0,0)`、绿 `DebugPresentedColor RGB(0,255,0)`，`ResolveDebugFrameColor(finalIdleFrame)`；蓝为主栏本地 `RGB(0,120,255)`，表示本次 ULW 的 HWND 边界，内缩半像素 | `UI3.DirtyRegion.cppm:16–26`；`BRL:8799–8820` |
| 调试框几何/擦除 | `ResolveDebugFrameRect`（裁剪、最小 8 px、内缩 2.5 px）；`ResolveDebugDamage`：提交区 = 业务损伤 ∪ 上一帧文字 ∪ 上一帧框（关闭调试也擦旧框）∪ 本帧框；最终空闲帧无新范围时沿用上一帧框 | `UI3.DirtyRegion.cppm:345–433`；调用 `BRL:8640–8670` |
| 最终帧锁存 | `DebugFrameSleepLatch::Update(enabled, hasActiveRendering)`：活动结束后置 pending 补一帧（绿框），`CommitPresented` 后不再维持循环；调试开关切换时重新武装 | `UI/UI3/UI3.FramePacing.cppm:277–313`；`BRL:713, 5715–5735` |
| 动态纹理容量 | 主栏按完整包络（含动画锚点扫掠、缩放终点）求所需容量；只在突破时加 `viewportPadding` 扩大；**闲置、几何稳定、无最终帧 pending** 且现容量像素 > 2× 所需且差额 ≥ 256K 像素时才收缩；`specTarget.Ensure(capacity)` | `BRL:99–107, 8415–8445` |
| 帧时钟/等待 | `FrameAnimationClock`、`WaitForRemainingFrameTime`（waitable timer，Win7/失败有界回退）、`HighPrecisionWait` | `UI3.FramePacing.cppm:89, 315–330` |
| 外部上下文宿主 | `FrameTarget` 三形态（`GdiCompatibleBitmap`/`PlainBitmap`/`ExternalContext`），`AttachExternalContext(context, generation, w, h)` 换上下文即丢渲染器设备缓存 | 父任务 UI 调查 §3.1（`UI/UI3/UI3.Host.cppm:22–52`、`UI3.Host.cpp:150–227`） |

对照 Draw3：Draw3 的 `DirtyRegion` 是**多矩形**（容量 16，`D3/Draw3.DirtyRegion.cppm:31`）；Draw3 画布调试（`CanvasDebug::Overlay`）是接触标记/调试板/统计，**不是**红绿蓝框（`D3/Draw3.CanvasDebug.cppm:71–151`）。

---

## 6. 接缝与阻碍（只列事实与风险，不设计方案）

### 6.1 (a) 在 Drawpad DComp 树里加每层 visual

- 接缝：`DirectCompositionPresenter` 已持有 `compositionDevice`/`rootVisual`，设备由同一 `dxgiDevice` 创建（`TP:1521`）；`Present` 已收到 `FrameOverlaySet`（C3 预留，`.cppm:281–283`）。
- 阻碍/风险（事实为主）：
  - 现在只有 root visual 直接 `SetContent(swapChain)`，每帧不 `Commit`；加子 visual 后位置/内容变化需要 `Commit`，与 Present1 是两条提交路径，〔推断〕跨层同帧一致需要另定口径（D1 已接受“不强求同步提交”）。
  - DComp 退休有界等待且进程级单槽（`TP:1478–1498`；`D3/Draw3.Presentation.h:37–46`）；层资源要纳入同一退休/恢复（`RecoverFromRuntimeFailure` `TP:2568` 起、`ReleaseAttempt` `TP:2040–2054`）。
  - 滚动呈现与平移锚把叠加物范围当作不可滚动内容（`DC:33899–33912`），叠加物移出后锚的 overlays 集合与 `PlanPanPresentation` 输入会变化。
  - 收敛循环与“叠加物底图重合成须补画”的逻辑（`DC:33915–33978`）只适用于叠加物在同一 backbuffer 的情形。
  - DrawpadPresentation 辅助 ULW 读回的是同一 backbuffer（`TP:2741–2742`）；〔推断〕叠加物离开 backbuffer 后选择态下光标/编辑层的显示需另有承载。
  - `PresentModeUsesAuxiliarySelection`、`SetOutputTarget` 交接屏障、shown-frame 回执都只认识“主画布一张图”。

### 6.2 (b) Win7 手动合成 + Present1 多脏区

- 接缝：Win7Dwm 交换链已是单缓冲 SEQUENTIAL（内容跨帧保留），`Present1` 多脏区（≤16）已在用（`TP:2320–2356, 2780–2792`）；C1 已有“合成前冻结叠加物写域”和多矩形规范化。
- 阻碍/风险：
  - 今天没有“不含叠加物的画面”缓存：叠加物移动必须从 L2/L1/L0 重新合成底图（父任务 ② 的需求即为此）。〔推断〕手动合成要么保留一张“不含叠加物”的中间纹理，要么继续按区域重合成。
  - 节奏：只有一个固定帧率帧尾等待 + 零唤醒空闲（§2），没有按层到期时刻调度；Win7 相位对齐基于整桌面 DWM 时序（`TP:1544–1545`）。
  - ULW 后端（Win7 Basic/经典、Win7Dwm 失败回退）每次 `UpdateLayeredWindowIndirect` 只能一个 `prcDirty`，多脏区靠多次调用（`TP:1098–1127`），且需 CPU 读回；Win7Dwm 运行期失败只降到 ULW（`TP:1628–1632`）。
  - 〔外部〕bitblt 模型下 DWM 对 `Present1` 脏矩形的实际使用未在 Win7 实机验证。
  - 16 个矩形上限与“重叠矩形 → 外接矩形”守卫（`DC:33953–33977`；`TP:2719, 2783–2788`）对多层合成同样适用。

### 6.3 (c) 把形状编辑绘制迁到 Draw3 线程/设备

- 接缝：
  - Draw3 设备已带 `BGRA_SUPPORT`（D2D 互操作的前提，`D3/Draw3.GraphicsInitialization.cpp:295`）。
  - UI3 `FrameTarget::ExternalContext` 已允许宿主提供处于 BeginDraw 的 `ID2D1DeviceContext` + 代次（父任务 UI 调查 §3.1–3.2，设置组件页为现成调用方）。
  - `ShapeEditorSurface` 的 `Configure/Advance/Draw/Bounds/Hit/Contact/CommitPresented/SetActionSink` 与宿主分离（`SE:2189–2300`），`PresentShapeEditorFrame` 已把提交端抽象成 sink（`SE:2601–2637`）。
  - Draw3 侧已有快照身份、`displayGeneration`、`canvasOrigin`（`SRA:2–30`）。
- 阻碍/风险：
  - **Draw3 生产路径没有 D2D 工厂/设备/上下文**（仅测试 `RendererPattern.cpp:266`）；`UIRendering` 依赖 D2D + DWrite 排版（`SE:605`、`MakeBarLocalizedTypographyServices`）。〔推断〕Win7 上 `ID2D1DeviceContext` 需要 Platform Update；UI3 现已依赖它，但在 Draw3 设备（可能是 WARP 回退）上的行为未验证。
  - 线程：`ShapeEditorSurface` 状态由 RenderPipeline 渲染线程推进，输入在 UI3 交互 worker，两者用 `inputMutex` 共享 `presented` 帧（`SE:669–670, 2249–2265`）；动画时钟、光照订阅（`SE:55–68`）、`GetStateModeSnapshot`（`SE:1013`）、主栏窗口矩形（`SO:116`）、显示器工作区都来自 UI 侧。
  - 输入：今天形状编辑靠独立分层窗命中与 `WM_TOUCH`/`WM_POINTER`；迁入 Drawpad 合成后，同 HWND 下需要 Draw3 输入路由把编辑层命中交给编辑器（D1 推论“白板 HWND 统一接收输入”同理）。`WindowController::AttachExternal` 单 HWND，RTS 是唯一 producer（父任务调查 6.1）。
  - 资源与代次：UI3 渲染器按“上下文 + 代次”缓存，换设备整体丢缓存（`PrepareDeviceGeneration` `SE:2231–2242`）；Draw3 设备丢失恢复在 `RecoverFromRuntimeFailure`，两套代次需对齐。
  - 全局：`PublishShapeUiAction`/`ProductShapeUiSnapshot`/`IntentSender()` 为产品单例（`D3/Draw3.Product.cpp:18–45`；`SE:515–526`），`Bar::RetryShapeUiIntents`、`ClearShapeUiIntents` 由 SelectionOverlay 生命周期驱动（`SO:175, 337`）。
  - 主栏联动：SelectionOverlay 刷新回调同时请求主栏重画（构造提示、会话开闭，`SO:84–93`），主栏也读快照（`BRL:5508`）。
  - Z 序：今天编辑层在主栏之下（`Window.cpp:2566–2578`）；迁入 Drawpad 合成后编辑层位于 Drawpad 内，主栏仍是独立窗，〔推断〕相对层级关系不变。

---

## Files Found

| File Path | Description |
|---|---|
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.TransparentPresentation.cppm` / `.cpp` | 三后端、交换链、DComp 树、ULW 读回、Present、交接屏障 |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.FrameOverlay.h` | `FrameOverlay`/`FrameOverlaySet`/摘要 |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp` | 帧循环、叠加物登记与收敛、合成、PresentFrame、空闲 |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.ContactInput.cppm` / `.cpp` | 唤醒代次、帧截止等待 |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.WindowControl.cpp` | `RequestFullPresent`、光标渲染请求 |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.GraphicsInitialization.cpp` | 设备创建标志 |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.PenCursor.cppm`、`Draw3.EraserCursor.h`、`Draw3.RendererPrimitives.cpp` | 光标视觉、精灵分档与烘焙 |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeInteraction.h`、`Draw3.ShapeRuntime.inl`、`Draw3.ShapeRuntimeActions.inl`、`Draw3.Product.cpp`、`Draw3.Host.cpp` | 形状快照/动作、焦点层、产品单例、Host 命令与 shown-frame |
| `Inkeys/Inkeys/UI/SelectionOverlay/SelectionOverlay.cpp` | 编辑层窗口、渲染回调、原生输入 |
| `Inkeys/Inkeys/UI/Bar/Bar.ShapeEditor.cpp` | `ShapeEditorSurface`、外框、动画、呈现事务 |
| `Inkeys/Inkeys/UI/UI3/UI3.DirtyRegion.cppm`、`UI3.FramePacing.cppm` | 脏区追踪、调试框、最终帧锁存 |
| `Inkeys/Inkeys/UI/Bar/Bar.RenderLoop.cpp` | 主栏容量扩缩、调试框绘制 |
| `Inkeys/Inkeys/UI/RenderPipeline/RenderPipeline.cppm` | `FrameResult`、请求协议 |
| `Inkeys/Inkeys/Window/Window.cpp` | SelectionOverlay owner 与 Z 序 |
| `Inkeys/IdtState.cpp` | shown-frame 回执请求 |

## Related Specs

- `.trellis/spec/native-desktop/draw3-cursors.md` — 光标样式、橡皮精灵分档（:147–175）、接触中光标跟随帧率（:187–239）
- `.trellis/spec/native-desktop/shapes.md` — SelectionOverlay 层级与命中（:55）、按像素 alpha 收触摸（:437）、原生触摸路径后续并入画布窗口（:469）
- `.trellis/spec/native-desktop/ui3-layers.md` — UI3 宿主边界（ExternalContext）
- `.trellis/spec/native-desktop/canvas-freeze-boundaries.md`、`canvas-pan.md` — 输出交接、滚动呈现
- `.trellis/spec/native/runtime-and-rendering.md:733` — UI3 与 Draw3 设备不共享
- 任务文档：C1 `.trellis/tasks/archive/2026-11/11-23-draw3-phase-c1-dirty-regions/{prd.md:200–250, design.md:434, implement.md:440–453}`；C3 `.trellis/tasks/archive/2026-12/12-01-draw3-phase-c3-encapsulation/design.md` §1

## External References

- 未进行网络检索。文中〔外部〕两处（`ID3D11Multithread` 的系统版本、bitblt 模型 `Present1` 脏矩形语义）为平台常识，未在本仓库或实机验证。

## Caveats / Not Found

- 未运行构建、自检或实机；所有“每帧/空闲”行为来自读码。
- `Run()` 只逐段读了帧开头（`DC:31262–31630`）、叠加物与合成（`DC:33734–34160`）、空闲与帧尾（`DC:32200–32380, 34430–34552`）；中间输入消费与命令处理未逐行核对。
- 激光书写抽动：未找到任何测量或根因记录。
- 橡皮精灵跨档耗时：仓库内只有 Debug 构建的推测数据，没有发布版单独计时。
- Win7Dwm 下 DWM 实际是否只拷贝 `Present1` 脏区、以及 D2D1.1 在 Draw3 WARP 设备上的可用性，均未验证。
- `ShapeEditorSurface` 的 `Contact/Pointer` 内部（`SE:2300–2590`）只读了入口与本地预测合并部分。
