# C2a 设计对抗审查第 1 轮（2026-11-28）

> 来源：Codex `gpt-6.2-sol` High 只读审查，代码基准 `e302280b`。Claude 已核实第 2、5 条（`Draw3.DrawingController.cpp:4942`、`:26174`，`Draw3.InkHistoryGpu.cpp:119`）。11 条全部采纳，处理见 `design.md` §12。

## 事实

**C2a 的 S0 有阻断项。** 最先要修订的是 L2 恢复所用的历史版本、概览帧开门的条件，以及 §6 对合成树量化的假设。已直接读取当前树，核对 `refactoring/draw` 指向 `e302280b`。以下 `Draw3.*`、`Assets/*` 均相对于 `Inkeys/Inkeys/Drawing/Draw3/`。未修改文件、未运行测试。`.git/HEAD:1` · `.git/refs/heads/refactoring/draw:1` · `implement.md:19`

1. **阻断｜§2 漏列 L2 入口，也把三种操作都归为写前补齐。** 产品访问清单如下，粗体为未明确列出的入口。

   | L2 访问 | 当前源码 |
   |---|---|
   | 抬笔、橡皮、Redo 采前像并混合，热 Undo 拷回，冷 Undo/Redo 清块、重放与回滚 | `Draw3.DrawingController.cpp:27679,27744,23795,23838,23873,24006,24055,24074,24081` · `Draw3.InkHistoryGpu.cpp:1261,1325` |
   | 图形候选与 Replace 回滚，**焦点失焦采前像并落定、焦点失败回放、多步构造旧路径与回滚** | `Draw3.DrawingController.cpp:23675,23687` · `Draw3.ShapeRuntimeActions.inl:113,125,200,239,244,270,482,488` |
   | **启动清屏、换页/工作区、Clear 及跨 Clear 恢复、CPU 崩溃恢复、设备恢复、Resize 读旧面并拷贝交集、视口清屏与预算回放** | `Draw3.Host.cpp:3532` · `Draw3.DrawingController.cpp:18689,23059,23109,24202,24231,24257,24411,24997,25481,25855,25951,26177` · `Draw3.Renderer.cpp:994,1006` · `Draw3.InkHistoryGpu.cpp:697,726,739,787,1509` |
   | 可信快照（帧末、**焦点落定**），Clear 碎裂 GPU 整面拷贝及 CPU 整面读回，**普通及平移回退合成**；ULW 读最终 backbuffer，DComp/Win7Dwm 提交已合成面 | `Draw3.DrawingController.cpp:28165,7013,7046,18565,28183` · `Draw3.ShapeRuntimeActions.inl:195` · `Draw3.RendererLaser.cpp:96,146` · `Draw3.RendererSnapshot.cpp:172,199` · `Draw3.TransparentPresentation.cpp:2670,2692` |

   **改文：**「依赖旧像素的混合与采样，先补齐实际读写域，含前像的整块屏幕矩形。清屏、回放、回滚和热拷回按覆盖域提交就绪状态。呈现按瓦片状态选底图。Resize 只继承有效像素或重置。碎裂走完整采样域，缺块时允许跳过特效，Clear 继续执行。」

2. **阻断｜§2 焦点项已经可见，抬笔项也先进入历史。** Up 在采前像前已 `AppendStroke`。焦点图形也在可见历史内，只是暂在 L1。预算回放取 `Items().size()`，直接降级还借用并清 L0/L1。按最新历史补底可能把本笔提前画进去，或擦掉正在用于落定的操作层。**改文：**「`EnsureReady` 使用明确的操作前历史切面，排除本次已登记未落定项及 `PendingL2Item`。恢复不得破坏活跃 L0/L1。焦点 Drop 后的权威整页重放才包含该项。失败块清除后按同一切面重试。」`Draw3.DrawingController.cpp:4942,26174,27543,27679,27732` · `Draw3.ShapeRuntime.inl:47,57` · `Draw3.InkHistoryGpu.cpp:775,781,1509`

3. **阻断｜§3 把 IO、场景准入和完整像素混成一个门。** `whiteboardLoading` 在内部 `SetPage` 消费时清除，另有跨 Clear 读取门。PPT `loadPending` 在消费回执时清除，`presentationLoadUnresolved()` 依赖持久化确认。`workspaceChanged` 退休 Host 场景门，仍受匹配的 PPT UI ACK、白板样式 ACK、快捷键交接约束。该回调还会清恢复状态，业务切换消费 `presentedContentRevision`。ULW 返回 `true` 可能只累计脏区。白板/PPT 保存、UInk 导出和桌面退出/Clear 快照取 CPU 历史，碎裂和可信快照才依赖 L2。**改文：**「保留 IO 和持久化门。按同一场景、内容、输出身份确认首个概览或空白帧真实提交后开放准入，继续校验 UI/样式 ACK、旧接触及快捷键 lease。分别报告首帧可交互、完整清晰与恢复落盘。恢复失败仍由原 owner 发布。」`Draw3.DrawingController.cpp:1413,18878,19035,1779,2295,2384,24769,25018,25066,28379` · `Draw3.Host.cpp:1729,1796,2172,2225,4889,5000` · `Inkeys/IdtState.cpp:728,769` · `Draw3.TransparentPresentation.cpp:1278,1288,2750`

4. **重要｜§4 淡入要定义像素归属和概览失效。** 三种后端可共用脏矩形内的底图合成，再应用 L1/L0。圆、矩形擦除都可用整笔覆盖率做 destination-out。逐图元直接擦会把同一笔重叠处的保留率相乘，现有笔内取 `MIN`。**改文：**「`Missing` 显示半透明概览，过渡块按预乘公式混合，淡入结束只用 L2，透明像素也覆盖旧占位。交互强制就绪块立即去占位。淡入尾帧入脏区。概览按页历史修订及设备代次校验，过期影响区停止取样。橡皮先合并笔内覆盖再擦，或明确接受接缝近似。」`Draw3.DrawingController.cpp:18565,28179,28200` · `Draw3.Renderer.cpp:1093` · `Assets/inkPixelShader.hlsl:576,685` · `Draw3.TransparentPresentation.cpp:2664,2692`

## 推断

5. **阻断｜§2 小数视口会让相邻瓦片清区重叠。** 例如 `viewport.x=0.25` 时，世界边界 256 对应屏幕 255.75，现有 `floor/ceil` 让两块的清区都含第 255 列。迟到清块可能抹掉已就绪像素。**改文：**「按同一像素中心规则为每块确定互斥写域，清除、直接回放、就绪更新和概览遮罩共用。外扩矩形仅用于脏区。覆盖小数视口、负坐标、透明邻块及失败重试。」`Draw3.CanvasNavigation.cpp:21` · `Draw3.InkHistoryGpu.cpp:119,680,713,787`

6. **阻断｜§6 按叶直接写 L2 无法保证逐字节等价。** 以一个通道值 `1/255`、两个 `Retain=0.625` 为例，逐次落 BGRA8 可两次舍入为 `1/255`，先合并 Retain 再写则舍入为 0。首项取代恒等合成、末次直写同格式槽、单子节点取代原 Copy，都有保持量化位置的依据，仍需 A/B。**改文：**「S2 保持树的分组及写入格式。删去逐叶直写 L2 的等价捷径。单子节点借用须持同一物理槽的 pin，并验证父键失效与正常回收。」`Draw3.InkHistoryGpu.cpp:502,636,816,949,1013,1480` · `Draw3.Renderer.cpp:1102` · `Assets/inkPixelShader.hlsl:489`

7. **重要｜§7 候选副本能撞代次，旧预览也能污染热前像。** 树的计数随运行时一起复制。旧预览直接改 L2，提交前仍沿用原 CPU `rasterState`，热前像只校验 token 等键。区间拆分也有第 6 条的量化风险。**改文：**「从候选副本之外分配代次，回滚和下一候选不复用。覆盖旧、新及上一预览区域。预览期间禁止用已污染区域采集或匹配热前像。整块重建从透明开始，失败时回滚或标缺失。用当前树回放作像素对照。」`Draw3.InkHistory.cpp:808,912` · `Draw3.ShapeRuntimeActions.inl:90,113,133,143` · `Draw3.DrawingController.cpp:23659,23683` · `Draw3.InkHistoryGpu.cpp:1299,1444`

## 待实测

8. **阻断｜50 ms、150 ms 与单帧目标缺少同口径验收。** 历史 953 笔页的 worker、足迹、GPU 提交 p50 分别为 22.1、38.0、239.2 ms。足迹移到 worker 仍在同一次冷读的关键路径。现有预算最多 4 ms，向下取整可连续得零。同步补齐、强制 ULW 整帧与末块淡入也会影响结果。**改文：**「保持三项目标，分别报告命令→同身份真实提交并开门、最后清晰提交、淡入结束；另报 CPU 提交、GPU 完成、ULW 更新、最长帧及同步补块。S1 保留追踪至末帧，S4 实测首帧关键路径，S5 验证零预算仍可推进。以同一重页和固定刷新配置复测。」`.trellis/tasks/archive/2026-11/11-24-uink-1-1-adaptation/research/s7b-load-benchmark-20261126.md:53` · `Draw3.CanvasNavigation.cpp:1539` · `Draw3.DrawingController.cpp:19214,26150,28286` · `Draw3.TransparentPresentation.cpp:1288` · `design.md:88`

## 对 C2 设计的影响与风险

9. **重要｜§5 索引跟随运行时区间完整迁移。** Clear 可保存、恢复或重物化旧区间，驱逐用同 GUID 空壳替换原运行时，恢复及 PPT 整 lane 各有安装入口。全页足迹也存在需视口兜底的输入。**改文：**「索引由页运行时区间持有。追加、可见性恢复、Replace、Clear 热/冷互换、崩溃恢复、PPT 活动/保留页、驱逐均同事务更新。查询身份含区间实例，过滤废弃 redo 分支，超界足迹走保守查询。worker 回执带最终几何、足迹与索引，安装不重复遍历。」`Draw3.InkHistory.cpp:691,1103,1165,1177,1218` · `Draw3.DrawingController.cpp:878,2022,2634,2692,2910,24225,24246,24357,24408` · 父任务第 7 步研究 §5.1 `:177`

10. **重要｜§8 缓存复用应由切换结果决定。** 当前纯换页也走统一清理。稳定 SlideID 重排会搬运原历史，冷装则可能用同 GUID 建新树。**改文：**「仅纯换页复用两类缓存。即使保留缓存也退休旧恢复计划、维护队列和快照。重绑、重物化、Clear 区间与设备变化按实例隔离。测试回翻、重排及同 GUID 重装。」`Draw3.DrawingController.cpp:23085,24848,24903,2707,2724,24783,26505` · `Draw3.InkHistoryGpu.cpp:939,1299`

11. **重要｜实施门禁要提前。** **改文：**「S2 移出改变分组的优化。S4 验证生产与 Win7 WARP 保护着色器。S5 加 `ClearView` 能力检查及无该能力的局部清除门禁。S6 用固定缺块验证同身份真实提交、旧 Down 继续隔离、允许新 Down 时仍有缺块，以及空页/分配失败仍可开门。S9 同时由 50 ms 首帧目标触发，超标时先定位 IO、概览提交还是精绘。」`Draw3.Renderer.cpp:1040,1202,3476` · `Draw3.InkHistoryGpu.cpp:720,1121` · `Draw3.HiddenWindowTest.cpp:2190,2205` · `implement.md:23,27,29,31,37`

**已核对且成立**

- `ShapeGeometry()` 读取构造时生成的几何，足迹计算具备后台化基础。`Draw3.InkDocument.cpp:98,126` · `Draw3.InkHistory.cpp:691`
- 冷 Undo 已有按层序拼接排除项两侧的入口。概览留在呈现层、静止块只取 L2 的方向与现有管线相容。`Draw3.InkHistoryGpu.cpp:1441,1479` · `Draw3.DrawingController.cpp:18565`