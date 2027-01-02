# UI3 封装审计（2026-12-06，只读，无代码改动）

基线 HEAD `ff6bd0a4`。目的：确认“任何宿主（桌面、白板、组件页预览、翻页、形状编辑器、以后的插件）启动 UI3 就能拿到完整的动画、脏区、光影、交互”这一目标的现状，列出所有自写的简化实现。三个并行审计子代理均超时无结果，本报告由主 Agent 用定向检索完成；未逐行通读的结论标“推断”。

## 1. 总结

UI3 现在只提供**零件**，没有**表面（Surface）/帧管线**这一层：

| UI3 已有 | 位置 |
| --- | --- |
| 帧目标与绘制事务 `FrameTarget`／`FrameTransaction`／`FrameCoordinateMapping` | `UI3.Host.cppm` |
| 两种脏区工具：固定视觉键 `DirtyRegionTracker`、成员登记表 `VisualDirtyRegistry` | `UI3.DirtyRegion.cppm`、`UI3.VisualDirty*.cppm` |
| 帧损伤兜底 `ResolveFrameDamage`、`SurfaceDamage`、调试框 `ResolveDebugDamage`／`StrokeDebugFrames`、`DebugFrameSleepLatch` | `UI3.DirtyRegion.cppm` |
| 动画值、包络、面板动效、活动标签、到期唤醒（D 已收口） | `UI3.Animation*`、`UI3.Envelope`、`UI3.PanelMotion`、`UI3.WakeSignal` |
| 光照状态机、共享光照（按域）、光照损伤、点光接触门（B 已收口） | `UI3.Lighting.*` |
| 交互 worker、按 HWND 注册输入表面、主内容输入、按钮指针状态、手势识别 | `UI3.HostInput.*`、`UI3.Interaction.cppm` |
| 容量策略 | `UI3.SurfaceCapacity.cppm` |

缺的是把这些零件按固定顺序串起来的那一层：**推进 → 需求分类 → 损伤解析 → 局部绘制 → 受理／重试 → 休眠与唤醒**，以及**交互线程到渲染图的视觉反馈通道**。结果每个表面各自编排，至少 9 处与主栏参考实现不一致或缩水（§3）。

## 2. 表面 × 能力矩阵

图例：**U** 用 UI3 共享实现；**B** 用主栏完整实现但困在桌面专用函数里；**C** 自写简化/分叉实现；**—** 没有。

| 能力 \ 表面 | 桌面主栏（参考） | 白板宿主主栏 | 组件页预览 | 翻页（PPT/白板） | 形状编辑器 |
| --- | --- | --- | --- | --- | --- |
| 推进（动画、面板、属性面板） | B `AdvanceAnimationsAndDeriveLayout` | B 同函数（经 `RenderExternal` 调用） | C 自己的 `Advance`（`Bar.ContentInstance.cpp:3246`，共享 MainContent 与面板钩子） | C `BarPageSurface`（`Bar.Scene.cpp`） | C 自己推进 |
| 需求分类（何时要帧、保活、renderOnce、未分类兜底、末帧锁存） | B `PrepareLightingAndDemand` 6388–6446 | **C** `RenderExternal` 7597、7664（§3-1） | C `frame.active` 累计 | C `PageControl.cpp` 1565–1580 自己一套 | C `presentPending` |
| 损伤解析 | B `CalculateDirtyAndDrawPresent` 9295–9310、9862–9980 + U `ResolveFrameDamage` | B 观察段 + U 跟踪器，但兜底规则 C | — 整纹理重画 | C `Scene` 登记表 + U `ResolveFrameDamage`（较完整，有逐像素测试） | — 整块（B 设计接受） |
| 局部绘制/受理/重试 | B + U 事务 | U Draw3 `PlanTileRaster`（B6） | U 事务，整块 | U 事务 | U 事务，整块 |
| 光照 | B 状态机 + U 共享发布（桌面域） | B 状态机 + 宿主光标、U 白板域、U 接触门 | C 自己算主光锚点与笔色光（3520–3561，复制 `ResolveMainBarFrameLightingInput`） | U 订阅 | U 订阅 |
| 交互视觉反馈（悬停/按压） | 两种模式并存（§3-2） | 旧模式除主栏/More 按钮外全部丢失 | C 自己的悬停（1193 `UpdateButtonHoverVisual`） | 新模式（`Scene.cpp:794`） | 新模式（`ShapeEditor.cpp:1624`） |
| 输入路由 | U 主内容输入 + Bar worker | Bar 路由输入（`RegisterRoutedInput`）+ 宿主自写分发 | U `DragSession` + 设置宿主自管 | U `RegisterInteractionSurface` | U `RegisterInteractionSurface` |

## 3. 简化实现与分叉清单

1. **宿主需求分类（R1，现有 bug）**：`RenderExternal` 把“收到新快照”算需求，有需求无登记就整块（`Bar.RenderLoop.cpp:7597`、`7664–7667`）。桌面没有这条；桌面“推进但像素未变”只保活。实验证据见 `findings.md` §1。
2. **交互视觉反馈两种模式并存（R2，现有 bug）**：
   - 旧模式“交互线程直接驱动视觉”：主栏/More 按钮悬停、绘制属性面板全部悬停（色块、笔类型、粗细、调节、批注/溢出信息、取色入口）、More 关闭、取色器色调/关闭（`Bar.Interaction.cpp:4897–4959`、`5071–5122` 经 `QueueInteractionVisualFeedback`）。桌面同图可用；白板（routed）只作用于交互树，快照只带阶段枚举，渲染图不动画。仅主栏/More 按钮在 `RenderExternal` 的 `feedback`（7454–7476）补了桥。
   - 新模式“输入只写悬停/按压序号，渲染侧对账派生视觉”：形状面板（`GeometryAttribute.cpp:963`）、橡皮面板（`EraserAttribute.cpp:339`）、撤回面板（`RecallAttribute.cpp:207`）、构造提示（`ConstructionPrompt.cpp:244`）、状态指示器（`StatusIndicator.cpp:203`）、翻页（`Scene.cpp:794`）、形状编辑器（`ShapeEditor.cpp:1624`）。这些跨线程/跨图天然正确，白板里也正常。
3. **“已应用悬停对账”重复 7 份**：上一条新模式的 7 处各自写 `appliedHover_` 比较与 Start/Stop 调用，没有 UI3 共享对象（潜在分叉）。
4. **宿主帧编排复制 `RenderFrame` 但缺项**（潜在 bug，均被 §3-1 的整块兜底掩盖）：
   - 字号：桌面区分“登记表覆盖的字号修正”与“未覆盖的修正（整块）”（11250–11260）；宿主只看 `FontAnimationsActive`，未覆盖修正可能只局部重画留旧字（推断）。
   - 尺寸档切换：桌面 `mainBodyHeight.SetTar` 动画、收起附属面板、`ConsumeLayoutReload`（约 11080–11110）；宿主 `SetDirect` 且不收面板（7440–7448），面板几何锁存的是旧尺寸（推断）。
   - `frameSignals.renderOnceFlag`／`sustainFlag` 宿主不消费（如悬停浮窗固定 `Bar.Interaction.cpp:6641`）。
   - 状态指示器 `!externalGraph_` 时不推进（6172）：白板没有状态指示器，需确认是否设计如此。
5. **非宿主外部帧分支是第三套更简的规则**（`RenderExternal` 7764–7797，只认 `PanelMembers` 键，否则整块），生产不用、只有测试用（`Bar.Host.Test.cpp:4292`、`Bar.MultiTarget.Test.cpp`）：测试验证的是非生产路径。
6. **组件页预览自写帧编排**：自有时钟、推进顺序、光照输入；主光锚点规则和绘制面板笔色光规则是 `ResolveMainBarFrameLightingInput` 的复制（`ContentInstance.cpp:3520–3561`）；无脏区，整纹理重画；悬停用自己的 `UpdateButtonHoverVisual` 路径（1193）。
7. **翻页是第二套完整管线**：`BarPageSurface` 登记表 + `PageControl.cpp:1565–1610` 需求分类，较完整且有局部=整块的测试，但分类规则与主栏是两份，以后改一处另一处不会跟。
8. **形状编辑器无脏区登记**：任何变化整块重画单块（`ShapeEditor.cpp:1818` 注释，Draw3 `TransparentPresentation.cpp:6555–6574`）。
9. **B 留下的封装缺口**（B `implement.md` 已记偏离，用户未裁定）：无 `SurfaceLighting` 类、无 `DebugOverlayState`、无独立准入信号（仍靠 `Prepare` 预标 `redraw`）、`SurfaceDamage::revision` 未进确认链、翻页仍返回 `RECT`。

另：快照里的 `geometryStraightLineHoverStage` 等形状悬停阶段在渲染侧只出现在引用表里，疑似遗留字段（推断）。

## 4. 困在桌面专用函数里、要抽到 UI3 的完整逻辑

| 逻辑 | 位置 | 混在一起的桌面专用依赖 |
| --- | --- | --- |
| 需求分类（renderOnce、sustain、光照、未分类、保活、末帧锁存、调试开关刷新） | `PrepareLightingAndDemand` 6312–6460 | 桌面光照域发布、`directWindowDragTranslation`、`presentDecision`（ULW 失败退避） |
| 损伤解析（开帧、登记表并入、强制整块、`ResolveDamage`、`registryOnlyNoDamage`、`keepAliveEligible`、`ResolveFrameDamage`） | `CalculateDirtyAndDrawPresent` 9295–9310、9862–9980 | 视口/容量、底栏吸附映射、拖动保留表面、ULW 1 px 保活 |
| 字号需求 | `RenderFrame` 11250–11260 | 无（可直接抽） |
| 尺寸档切换 | `RenderFrame` 约 11080–11180 | 显示过渡、吸附 |
| 交互视觉反馈 | `Bar.Interaction.cpp` 4897–5122 + `RenderExternal` 7454–7476 | 交互树与渲染图是否同一棵 |

## 5. 封装方向（草案，细节进 design.md）

1. **UI3 表面帧管线**：一个对象按固定顺序跑“推进 → 需求分类 → 损伤解析 → 局部绘制 → 受理/重试 → 休眠/唤醒”，需求分类与损伤解析只此一份；呈现差异（ULW 窗口、Draw3 图层块、ImGui 纹理、离屏测试）由适配层提供（视口、保活能力、提交方式）。桌面主栏与白板宿主先接，`RenderExternal` 的自写规则删除。
2. **统一交互视觉反馈到“新模式”**：输入侧只写悬停/按压状态（经快照传递），渲染侧用 UI3 共享的悬停/按压对账对象派生视觉；旧模式控件（主栏/More 按钮、绘制属性面板、More 关闭、取色器）迁过去，`feedback` lambda 与 `QueueInteractionVisualFeedback` 的视觉闭包随之删除。§3-3 的 7 份对账也改用这个对象。
3. 宿主缺项（§3-4）随第 1 步自然消失（同一管线）；非宿主外部帧分支删除，测试改走宿主路径。
4. 预览、翻页、形状编辑器按优先级逐个接入同一管线（可拆子任务）。

## 6. 需要用户决定

- 本轮封装覆盖面：只做主栏两种宿主（桌面、白板）+ 交互反馈统一，预览/翻页/形状编辑器列为后续子任务；还是一次全部迁入。
- 交互统一到“渲染侧按状态派生视觉”是否认可（桌面主栏也会改，悬停起动画的时机从“交互闭包投递”变为“下一渲染帧对账”，同一线程、观感应无差别，需实机确认）。
- 白板不推进状态指示器是否设计如此。
- 形状编辑器是否也要接入脏区登记（B 当时接受整块）。
