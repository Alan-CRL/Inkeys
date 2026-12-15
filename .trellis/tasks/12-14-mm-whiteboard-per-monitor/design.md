# 多屏 6 · 设计

## 1. 现状

- 白板窗口 `WindowRole::Whiteboard`：普通、不透明、`WS_EX_APPWINDOW`，几何为主屏 `rcMonitor`（`Window.Whiteboard.inl:16-23`；spec `whiteboard.md:88, 220-290`），按需创建（`Window.cpp:4190-4210`，候选换窗 `:4005-4030`）。
- 控件：`WhiteboardControlsHost`（`Draw3.WhiteboardControlsHost.h`）在绘制线程光栅进白板目标 `Controls` 上层，`RegisterInput(presentationTarget)` 注册输入路由；UI 倍率取主屏（`Draw3.WhiteboardControlsHost.cpp:37-50`）。
- 视口：`WhiteboardViewportMemory`（`Draw3.Environments.cppm:484-507`）写回该页默认画布的视口；导航 `CanvasNavigation`（`Draw3.CanvasNavigation.cpp:55-60`），平移由 L2 环形原点与 DComp 滚动矩形实现（spec `draw3-integration.md:925-954`）。
- 背景：`DrawBackgroundStackUnder(stack, view.viewport, configuration_.dpiScale, rects)`（`DrawingController.cpp:24064-24067`）。

## 2. 窗口

- 副屏白板窗口角色（实例化方式与子任务 5 的副屏画布对一致）：`WS_POPUP`、不透明、`WS_EX_TOOLWINDOW`（无任务栏按钮）、owner = 主白板窗口；激活时把激活转交主白板（避免副屏抢走键盘焦点后快捷键失效——开工核对快捷键路由后定）。
- 生命周期：主白板创建/显示/隐藏/最小化/还原/销毁时，同步副屏窗口（`ShowWindow` 成组）；主白板最小化时副屏窗口隐藏。
- 候选换窗（`Window.cpp:4005-4030`）的事务扩到窗口组。

## 3. Draw3

- 白板环境目标集合 = 每屏一个白板目标；控件层只挂在主屏目标；副屏目标的上层表只有形状编辑与光标。
- 视图：每目标引用当前页的该设备画布；`WhiteboardViewportMemory` 键改为 `(pageGuid, DeviceKey)`；切页时逐目标恢复视口。
- 平移：平移会话（`CanvasNavigation`）记录起始目标，只改该目标设备的视口；L2 环形原点与滚动矩形按目标。触摸板/DM 平移按“指针所在目标”。
- 背景：`DrawBackgroundStackUnder` 的 DPI 参数改为该目标的 DPI（子任务 5 已按目标提供）。
- 翻页：`TryAppendBlankPage` 等为在场设备建画布（子任务 4 已支持）；翻页卸载/冷读走现有路径（多设备读写由子任务 8 完成；本子任务内若 8 未完成，白板 UInk 暂只保存主屏设备并在 `handoff.md` 记录过渡状态——按顺序 8 在 6 之后，完成 8 时补齐）。

## 4. 控件与光标

- 主栏实例、翻页、更多菜单、`WhiteboardControlsHost::Prepare(...)` 只用主屏目标的客户区与 DPI。
- 系统光标外框规则（`12-09-whiteboard-controls-system-cursor`）只对主屏目标生效。
- 形状编辑浮条：按图形所在设备的目标显示。
