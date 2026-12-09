# 桌面跟随用的画布移动，与白板平移是不是同一套

日期：2026-12-08。只读代码，结论：**渲染和缓存是同一套，没有另起一套；不同的只是“位移从哪来”这一层。**

## 共用的部分

| 环节 | 位置 | 白板手势平移 | 桌面跟随 |
| --- | --- | --- | --- |
| 视口换算与限位 | `Draw3.CanvasNavigation.cpp:21` `ApplyCanvasContentTranslationChecked` | 用 | 用（`Draw3.DrawingController.cpp:31206`） |
| 视口提交与 L2 搬移 | `Draw3.DrawingController.cpp:30324` `beginViewportRefresh(…, PanShift, &target)` → `RefreshViewportL2` | 用（`:33906`） | 用（`:31230`） |
| 缺块恢复、瓦片就绪表、淡入继承 | 同一个 lambda 内 | 用 | 用 |
| 滚动式呈现 | `panShiftMayScroll` → `PlanPanPresentation`（`:36424`） | 用 | 用 |
| 整数像素视口 | 提交前取整 | 用 | 用（`:31210`） |
| 所在帧循环 | 同一个 Draw3 owner 帧，跟随在先、手势在后（`:33889`、`:33902`） | — | — |

两者都运行在同一个 `DrawingController` 里，靠 `activeWorkspace` 区分桌面和白板。跟随只在桌面工作区生效（`:31195`）。

## 不同的部分

| | 白板手势平移 | 桌面跟随 |
| --- | --- | --- |
| 位移来源 | `canvasPan` 控制器：触摸、触控板输入，带惯性和估速（`:5606` `ApplyToCanvas`） | `Follow::Channel` 里的绝对目标，视口 = 基准视口 − 累计位移 |
| 精确位置的累计 | `canvasPan` 自己按画布累计精确值，提交时取整 | Tracker 保留精确累计，owner 每次按绝对目标取整，误差不累积 |
| 会话协议 | 手势开始与结束 | 自有的 Begin、Applied、Presented、End 屏障与身份核对 |
| 历史与保存 | 按白板规则 | 不建 Undo；运行中不保存，正常结束后登记一次视口变化（`:31238`） |
| 产品开关 | 白板里启用 | 桌面上的双指导航仍然关闭；跟随不经过这个开关 |

## 一个需要留意的差异

“画布是否正在移动”这个信号只看手势和触控板：`cacheMotionActive()` 取的是 `canvasPan.DiagnosticMotionActive() || window_.TouchpadNavigationActive()`（`:30109`），`EnterPanRest` 传入的也是 `canvasPan.DiagnosticMotionActive()`（`:33917` 附近）。跟随不算在内。

于是跟随每应用一次位移，`beginViewportRefresh` 把缓存阶段设为 `Moving`，同一帧稍后 `EnterPanRest` 又因为“手势没在动”把它转回 `AtRest`，并调用 `NormalizeL2()`、重置停止后的补块队列（`:2776`、`:33917`）。

现在每秒只有几次位移，这样做相当于“每一步都当作一次停下”，问题不大。第二版把位移提到每帧一次以后，就变成每帧都走一遍“进入移动、立刻判为静止”。它是否带来可测的开销、是否影响滚动式呈现，没有测过，这里只指出代码路径。子任务 E 接入每帧发布时要核实这一点，必要时让跟随在目标持续到达期间也计入“正在移动”。

## 对第二版的含义

- 第二版不需要为桌面另写画布移动，继续复用这条路径。
- 白板平移在这条路径上做过的优化（C2 的瓦片缓存、滚动式呈现、整数视口）跟随都已经享受到。
- 需要改的只有上面那个“是否在移动”的信号，范围很小，归入子任务 E。
