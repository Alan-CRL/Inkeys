# 多屏 2 · 设计

## 1. 画布窗口对几何

- 现状：`overlayWidth/Height = Primary()->pixelWidth/Height`、原点 (0,0)（`IdtMain.cpp:4172-4175`），之后生产代码不再改几何；`ApplyDrawpadBounds`（`Window.cpp:4718-4741`）只经测试用的 `SetBounds(Drawpad)` 调用；工作区策略 `WorkspacePreparedMatches`（`Window.cpp:3108-3200`）比对目标屏 bounds/DPI。
- 新增“画布所属屏”概念（`CanvasHostMonitor`，以身份记录）：无 PPT 会话时为主屏，PPT 会话期间为放映窗口所在屏。订阅 Display 快照（回调只发布请求，在 owner 线程执行，遵守 cpp-conventions 显示快照合同），当所属屏 bounds 变化时经 Window Service 调 `SetBounds(Drawpad/DrawpadPresentation)`。
- 与工作区事务的关系：几何变更作为工作区策略的一部分走现有准备/校验路径（`WorkspacePreparedMatches` 已在比较目标屏），不得绕过 T0–T5；切换期间到达的显示变化按现有“准备失效即重做”处理。
- Draw3：`WM_SIZE` → `ProcessPendingResize`（`DrawingController.cpp:24263-24299`）已能处理；桌面视口为 0，原点随窗口走，所以墨迹在新原点下仍按“屏局部”显示（本子任务不变换墨迹坐标，分辨率变化后的缩放属于子任务 8）。

## 2. PPT 跟随放映屏

- 放映屏：`MonitorFromWindow(PptPresentationWindow(), NEAREST)`（主栏已在用，`Bar.Main.cpp:754-767`），抽成共享查询，供画布与翻页窗使用。
- 进入 PPT：所属屏切到放映屏 → 画布窗口对移屏（在进入 PPT 的工作区事务内完成，避免先在主屏画一帧）；退出 PPT：回到主屏。
- 翻页窗：`LayoutMonitor()`（`PageControl.cpp:943-968`）由 `Primary()` 改为“PPT 会话期间的放映屏，否则主屏”；`ResolvePptDragCandidate`/`ClampPageControlLayout`（`PageControl.cpp:1985-2010`）用同一屏。偏移保存格式不变。
- 主栏：现有 `UpdatePptSceneMonitor` 逻辑（`Bar.RenderLoop.cpp:11143-11175`）已是“策略接管时移到放映屏”；本子任务只核对并补测试。

## 3. ULW 尺寸回写

- 现状（父任务 11-16 第3步 prd 收尾裁定 S3）：ULW 提交把当前 DIB 尺寸写回同一 HWND；`WM_SIZE` 邮箱只保留最新请求，绘制线程忽略与当前逻辑尺寸相同的请求 → 系统改成新尺寸后又有一帧旧尺寸 ULW 提交，窗口被改回旧尺寸，重建被跳过。
- 修复方向（二选一，开工核对后定，倾向前者）：
  1. ULW 提交带 `ULW` 位置/尺寸参数时，尺寸取“最后一次请求的窗口尺寸代次”，若当前 DIB 尺寸与之不同，则本帧不提交（丢弃、等待重建）。
  2. 尺寸请求带代次，绘制线程按“最后一次请求的尺寸”比较，而不是按当前逻辑尺寸比较。
- 移除自检夹具中对该问题的规避，验证 ULW 后端改尺寸。Win7 实机验证留到集成。

## 4. DPI 变化入口

- 画布窗口、白板窗口的窗口过程在 `WM_DPICHANGED` 时调用 `Inkeys::Display::Refresh(ChangeReason::Display)`（异步到 observer 线程，避免在绘制线程同步枚举）。

## 5. 开关关闭（D9）

- 本子任务的行为正是开关关闭时的最终行为；开关开启时，子任务 5 会把“一对画布窗口”扩为“每屏一对”，PPT 环境只用放映屏那一对。
