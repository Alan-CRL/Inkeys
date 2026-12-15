# 多屏 3 · 设计

## 1. 现状（r1 §4）

- 布局在“当前显示器局部坐标”：`state.monitorOrigin`，屏幕坐标 = origin + 局部（`Bar.RenderLoop.cpp:3150-3160, 3213-3240`）；HWND 只覆盖包络，每帧 ULW 提交位置与像素（`:2616-2667`）。
- 选屏：`BarUISetClass::PublishDisplaySnapshot`（`Bar.Initialization.cpp:75-121`）取 `Find(PptSceneMonitor())` 否则 `Primary()`。
- 拖动：`Seek` 协程（`Bar.Interaction.cpp:10023` 起），`BarBottomDockEnvironment environment{initialPresentedSnapshot.monitorBounds, ...}`（`:10154-10160`）在手势开始时锁定，Y/X 夹取都用它（`:10216-10222, 10437-10440, 10546, 10561-10583`）；`RebasePointerForPresentedEnvironment`（`:10426` 起）也用同一 environment。
- 显示过渡：`ApplyDisplayTransition`（`Bar.RenderLoop.cpp:3113-3330`）；拖动中 serial 变化时保持屏幕中心、直接切换倍率（`:3259-3320`）。

## 2. 改动

- **当前屏状态**：`BarSceneMonitor` 由“PPT 场景屏 / 主屏”扩为三态：`PptScene`（策略接管）、`BarCurrent{identity}`、`Primary`。`PublishDisplaySnapshot` 按此选择并发布 pending 快照（奇偶 serial 机制不变）。
- **拖动中切屏**：每个拖动采样后，用主栏中心的屏幕坐标做 `MonitorFromPoint`（只在快照中的屏中查找；落在空隙时取最近屏并把中心夹回该屏）。若与当前呈现屏不同：
  1. 更新 `BarCurrent{identity}` 并立即发布该屏的 pending 快照；
  2. 拖动协程把 `environment` 换成新屏（monitorBounds、workArea、dock 线），并调用现有 `RebasePointerForPresentedEnvironment` 换算指针基准；
  3. 渲染侧走 `ApplyDisplayTransition` 的“拖动中”分支：换 origin、保持屏幕中心、倍率直接切换。
  - 夹取改为“夹在当前屏”：Y 用当前屏 bounds，X 用 `ClampBarBottomDockMainCenterScreenX(..., 当前屏)`；但在越界判定之前先不夹 X 到旧屏（否则永远过不去）——判定顺序为“先按未夹取的中心判屏，再按新屏夹取”。
- **ULW 包络跨两屏**：拖动中主栏包络可短暂跨两屏（与 Windows 窗口一致），以中心所在屏为准；`SetWindowPos` 直移与 ULW 提交照常（PMv1 物理坐标）。开工核对时确认 PMv1 下程序移动跨 DPI 时是否收到 `WM_DPICHANGED`，若收到则忽略其建议矩形（主栏自管尺寸），只触发 `Refresh`。
- **主屏变化**：Display 订阅回调比较新旧快照的主屏身份；若不同且 `BarCurrent` 身份 = 旧主屏身份（或当前为 `Primary` 态），切到新主屏并走现有非拖动换屏过渡（`ResolveBarDisplayPlacement`，等价局部坐标夹取 + 0.4 s）；否则保持。
- **显示器移除**：`BarCurrent` 身份不在新快照中 → 切到主屏，同上过渡。
- **PPT**：进入 PPT 记录的“桌面基线屏”（`Bar.RenderLoop.cpp:11111-11122` 的 `desktopMonitor`）改为身份；离开时回到该身份屏（不在场则主屏）。
- **启动**：`Bar.Initialization.cpp:59-72, 293-316, 345-362` 保持主屏。

## 3. 测试

- 纯函数：呈现屏选择、主屏变化迁移判定、拖动中心判屏与夹取（含空隙、L 形排列、负坐标屏）。
- 本机：两屏不同 DPI 拖动、吸底跨屏、互换主屏、禁用副屏、PPT 进入退出。
