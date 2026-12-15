# 多屏 5 · 设计

## 1. 现状（r1 §3、r2 §1、§4，r3 §1–§3）

- 窗口：一对 `Drawpad`/`DrawpadPresentation`（`IdtMain.cpp:4226-4262, 4312-4329`），owner 链 `Mag -> DrawpadPresentation -> Drawpad -> PPT/Bar`（rendering-and-ui.md:2084）；置顶、穿透、NonRude、工作区事务都按单对设计。
- Host：`WindowController window`（`Draw3.Host.cpp:1237`）一次绑一个 HWND（`Draw3.WindowControl.cpp:984-1009`）；`GraphicsDeviceResources`、`InkRenderer`、`TargetPresentationSessions`（active + retiring）、`RealTimeStylusInput`、`DrawingController` 各一（`Draw3.Host.cpp:1346-1355`）；`EnvironmentTargetTable` 只有桌面/白板两槽（`Draw3.EnvironmentTarget.h:184-258`）。
- 渲染：renderer backbuffer 取当前交换链（`Draw3.Renderer.cpp:1136-1140`），`RebindRenderer` 整组重建（`Draw3.TransparentPresentation.cpp:3771-3777`）。
- 视图：`PresentationTarget{canvasViews{1}, ...}`，`HitCanvasView` 恒返回首个（`Draw3.Environments.cppm:926-976`）；`RefreshCanvasBinding`（`DrawingController.cpp:24071-24089`）。
- 参数：`PumpDisplayScale`（`Draw3.Host.cpp:3513-3628`）只按活动目标窗口所在屏。
- 输入：鼠标兼容与 WM_POINTER 鼠标同一生产者，Down 时 `SetCapture`（`Draw3.WindowControl.cpp:1844-1850`）；其他 HWND 的消息交默认处理（`:1144-1151`）；RTS 换窗需全停迁移（`Draw3.Host.cpp:5162-5185`）。

## 2. 窗口层

- 规格：`WindowSpec` 增加“附属画布对”角色（如 `DrawpadSecondary`/`DrawpadPresentationSecondary`，或带屏序号的实例化角色——开工核对 Window Service 的角色枚举 `Window.cppm:25-40` 能否实例化后定）。副屏对由显示订阅在 owner 线程创建/销毁/重定位。
- Owner 链：副屏 `Drawpad` 以主屏 `DrawpadPresentation` 为 owner（与主屏对同层），主栏、翻页窗仍以主屏 `Drawpad` 为 owner，保证主栏在所有画布之上；置顶维护对“画布组”整体执行（S1 根置顶规则扩到组）。
- 穿透/选择态：选择态时各屏 `DrawpadPresentation` 的 ULW 前置面与穿透标志成组切换。
- PPT：放映期间非放映屏的画布对 `SW_HIDE`（D10）；PPT 目标为放映屏那一对（若放映屏是副屏，则 PPT 环境目标绑定副屏对——主屏对此时隐藏）。

## 3. Draw3 多目标

- `EnvironmentTargetTable`：每环境 `vector<TargetSlot{DeviceKey, EnvironmentTarget, next}>`；`ActiveEnvironmentTarget()` 改为 `ActiveTargets()`；PPT 环境只含放映屏 slot。
- 会话：`TargetPresentationSessions` 每目标一组（active + retiring）；T0–T5 切换事务（环境切换）按“目标组”整体推进，组内任一失败按现有失败补偿处理整组。
- `InkRenderer`：抽出 `TargetSurfaceResources{backbuffer, L2(+环形原点), L1, L0, 激光层, 形状临时层, width, height}`；renderer 持有“当前绑定组”指针，绘制循环逐目标 `Bind(group)`；创建/尺寸变化只影响该组。L1/L0 可在该目标首次有活动笔画时分配，空闲一段时间后释放（单屏始终分配，保证单屏不变）。
- 视图：每目标一个 `CanvasView`（引用活动页的**该目标设备画布**，视口桌面为 0）；`RefreshCanvasBinding` 逐目标。
- 历史缓存：`currentRasterKey()` 按目标设备；热前像、`TileReadiness`、驻留范围按目标；合成瓦片按 `(page, device)`。
- 帧节拍：`DriverTarget` = 最近 Down/Move 的接触所在目标（无接触时为主屏目标）；循环等待其 waitable/DWM 相位；其他目标有脏区时尝试提交，其 waitable 未就绪则跳过、脏区保留；DWM 时序按目标各自采样（去掉“副屏不采样”的限制）。
- 显存：单屏时资源组即现在的一套；多屏时副屏 L2 常驻（需要显示已落定内容），L1/L0 延迟分配。

## 4. 输入

- `WindowController` 绑定目标集合：每个 HWND 一组生产者状态（WM_POINTER、鼠标兼容、触摸板、DM），消息分派按 HWND 找到所属组（替换“非 `window_` 交默认处理”）。
- RTS：每个画布窗口一个 RTS 实例（共享回调与接触池）；增删目标时只停/启该窗口的实例，不再全停迁移（保留现有全停路径作为环境切换用）。
- 接触键：`(windowOrdinal, sourceContactId)`；接触池容量按现有上限（多窗口共享）。
- 坐标：每点 `世界 = 窗口客户区原点(屏幕) + 客户区点`；Down 时 `HitCanvasView(target, world)` 命中，锁存目标、该目标视图与设备、以及该目标的 `DisplayScale`/`PenWidth::Context`；后续点仍按落笔目标客户区存储（子任务 7 再做跨目标换算与渲染）。

## 5. 按屏参数

- `PumpDisplayScale` 改为逐目标计算 `DisplayScale`、`PenWidth::Context`，存于目标 slot；`window.SetSpeedEraserDisplayScale` 与 `penWidthContextChanged` 回调改为带目标/设备键（产品侧 `IdtMain.cpp:4528-4535`、`IdtState.cpp:2226-2238` 的“当前笔宽上下文”改为按设备的表，主栏显示的笔宽预览用主栏当前屏的上下文）。
- 锁存点 `DrawingController.cpp:27555-27620` 取落笔目标的值。
- 模型 `dpiScale`：预测参数随笔按落笔目标；白板图案间距按目标（子任务 6 使用）。
- 旧全局 `drawingScale`、`stopTimingError`（`IdtMain.cpp:3883-3902`、`IdtDraw.cpp:378-396`）若仍有 Draw3 消费者，改为按设备；若只剩旧路径消费者，保持主屏并记录。

## 6. 开关关闭

- `MultiMonitorDrawingEnabled() == false`：目标集合只含绘图面所在屏一个（子任务 2 的行为），不创建副屏对、不建多余 RTS。

## 7. 实施修订（2026-12-15 晚，用户确认每屏独立窗口后）

依据 `research/engine-multitarget-map.md` 与 `research/window-input-map.md`：

- **主目标不动**：主屏（PPT 时为放映屏）那一对窗口继续走现有的环境切换事务（T0–T5、退休会话、回滚）。
- **副屏作为附属目标**：每块其他在场屏一组 `{DeviceKey, 画布窗口对, 呈现会话, 渲染资源组, 输入绑定, RTS}`，只在桌面环境挂上；PPT 期间隐藏（D10），白板由子任务 6 另做。
- **一律用“交换”实现多目标，不改调用点**：
  - 渲染器：`InkRenderer::BindSurfaceGroup` 成员交换（P1 已完成，`--draw3-renderer-upload-test` 覆盖）；
  - 呈现：`TransparentPresentationController` 会话之间交换 `impl_`，`presentation_` 的 191 处引用不改；
  - 绘制循环：按目标的局部量（引擎调查 §C 表）打包成 `TargetFrameState`，在目标切换边界交换；
  - 页运行态：`DrawingEnvironments::SetActiveDevice`。
- **绑定纪律**：调用某目标会话的任何方法（含 ULW 异步回读的服务调用）之前，必须先绑定该目标的资源组与会话；帧末恢复到主目标。
- **窗口层**：副屏画布对用旁表记录（仿白板候选窗口 `candidateRecord_`），不扩角色枚举；owner 设为主屏 `DrawpadPresentation`。
- **输入**：`WindowController` 按 HWND 保存生产者状态；每窗口一个 RTS；接触键加窗口序号。
- **顺序**：P3 窗口 → P2 Host 附属目标与会话 → P5 帧循环 → P4 输入 → P6 跨屏实时笔。
