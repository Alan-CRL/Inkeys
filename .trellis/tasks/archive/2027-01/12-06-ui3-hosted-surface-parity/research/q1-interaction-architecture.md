# Q1 研究：主栏（桌面）、主栏（白板宿主）与“状态对账”表面的 UI3 使用架构

基线：工作区（HEAD `ff6bd0a4` + 子任务 A 未提交改动，A 不涉及交互路径）。目的：回答用户对 Q1 的疑问——UI3 原设计是“渲染线程只做计算、动效与渲染，变化由交互线程发出”，主栏一直这样用得很好，白板自有界面树也跑全套逻辑；问题是否在 UI3 封装本身。

## 1. UI3 现在封装了什么、没封装什么

| 层 | UI3 封装 | 位置 |
| --- | --- | --- |
| 交互线程（输入 owner） | 有：表面注册、输入邮箱、worker 泵、手势协程、主内容处理器 | `UI3.HostInput.cppm`、`UI3.Interaction.cppm` |
| 视觉对象 | 有：动画值（`UiPct`/`UiColor`…）、按钮悬停/按压视觉函数 `StartButtonHoverVisual`/`StopButtonHoverVisual`/`UpdateButtonHoverVisual`/`SetButtonPressedVisual` | `UI3.Button.cpp:28–155` |
| 渲染线程 | 有：动画推进、光照、成员登记表、帧管线（A） | `UI3.Animation`、`UI3.Lighting`、`UI3.VisualDirty`、`UI3.SurfaceFrame` |
| **交互线程 → 渲染树的“视觉变化”传递** | **没有**。由 Bar 自己实现两条路：桌面的闭包队列、白板的状态快照 | `Bar.Interaction.cpp:2158–2194`、`Bar.RenderLoop.cpp:246–497、7389–7412` |

结论先行：UI3“变化由交互线程发出、渲染线程只做计算动效渲染”的分工本身成立；缺的是第四行——变化怎样送到“正在渲染的那棵树”。这一段不在 UI3 里，而 Bar 的桌面实现隐含了“交互树就是渲染树”的前提。

## 2. 桌面主栏：一棵树，两个线程

- 只有一个 `BarUISetClass`。交互线程（UI3 worker）做命中、手势，写逻辑状态（`barState`、工具、悬停目标）。
- 视觉变化：交互线程调用 `StartHover`/`StopHover`/`SetButtonPressed`（`Bar.Interaction.cpp:5062–5108`），它们不直接改视觉，而是 `QueueInteractionVisualFeedback(身份, 槽, 闭包)`：
  - 闭包按“对象指针 + 槽”合并（高频移动只保留最新一条），经 `RenderPipeline::PostControl` 投到渲染线程，在下一帧前执行，然后 `Request(Bar)` 出帧（2166–2188）。
  - 闭包内容是 `StartButtonHoverVisual(pct, fill, stage)` 之类——**捕获的是这棵树里动画值的指针**。
- 渲染线程每帧 `UpdateButtonHoverVisual`（`Bar.RenderLoop.cpp` 约 4985–5030）推进淡出收尾。
- 所以桌面实际是“交互线程发出**命令**，渲染线程在同一棵树上执行”。这条路成立的前提：闭包里的指针指向的就是被渲染的对象。

## 3. 白板主栏：两棵树，两个线程

- 交互树：`WhiteboardControlsHost::State::owner`（`Draw3.WhiteboardControlsHost.cpp:52`，策略 `Whiteboard`），由 routed 输入的 worker 驱动。
- 渲染树：`RenderExternalFrame` 第一次被 Draw3 呈现批次调用时新建的另一个 `BarUISetClass`（`FrameTargetKind::ExternalContext`，`Bar.RenderLoop.cpp:7200–7213`），由 `BarRenderLoopCoordinator` 持有，在 Draw3 呈现线程上推进、绘制。它确实跑全套逻辑（动画、布局、光照、绘制）。
- 两树之间唯一的通道：`PublishExternalRenderSnapshot` 发布 `BarExternalSnapshot`（`Bar.RenderLoop.cpp:246–441`）。注释写明“只复制逻辑值和配置，不能把 UI3 图元、闭包或缓存传给设备线程”——闭包捕获的是交互树的指针，送过去也用不了。
- 视觉变化在白板上的实际路径：
  1. `QueueInteractionVisualFeedback` 在 routed 时直接 `apply()`（2160–2164）：`StartButtonHoverVisual` 作用在**交互树**上。交互树不渲染，它的 `pct` 动画没人推进也没人画。
  2. 快照只抄走“悬停阶段”枚举（`hoverMembers` 20 个、`swatches` 11 个、`info`、`toneHover`/`closeHover`）。
  3. 渲染树 `ApplyExternalFeedback`（443–497）把阶段值直接赋给自己的字段，**没有调用 `StartButtonHoverVisual`**，渲染树的 `pct` 从未起动画。
  4. 渲染侧 `UpdateButtonHoverVisual` 看到“Showing 且 pct 静止”就转 Fading（`UI3.Button.cpp:123–133`），什么也没画。——属性面板色块、笔类型、粗细、调节、信息、取色入口、More 关闭、取色器在白板里没有悬停反馈、没有局部损伤，根因在此。
- 例外：主栏按钮与 More 按钮在 `RenderExternal` 里有一段桥（`Bar.RenderLoop.cpp:7389–7411`）：比较本次与上次快照的阶段，变成 Showing 就在渲染树上 `StartButtonHoverVisual`，离开就 `StopButtonHoverVisual`。这段桥本质就是“按状态对账”，所以主栏按钮在白板里正常。

## 4. 已用“状态对账”的表面

- 形状面板、橡皮面板、撤回面板、构造提示、翻页 `Scene`、形状编辑器（检索 `appliedHover`：`Bar.GeometryAttribute.cpp`、`Bar.EraserAttribute.cpp`、`Bar.RecallAttribute.cpp`、`Bar.ConstructionPrompt.cpp`、`Bar.Scene.cpp`、`Bar.ShapeEditor.cpp`），以及审计列出的状态指示器。
- 做法（以橡皮面板为例，`Bar.EraserAttribute.cpp:337–341、904–924`）：交互线程只写 `hovered_`/`pressed_`（整数序号）；渲染侧准备面板时比较 `appliedHover_` 与请求值，不同就在**自己正在渲染的树**上 `Stop`旧的、`Start`新的。
- 这类表面在桌面和白板都正常，因为它们传的是状态，谁渲染谁对账。缺点是每处各写一份对账（7 份），不是 UI3 封装。

## 5. 对用户判断的核对

- “UI3 原设计：渲染线程只做计算动效渲染，变化由交互线程发出”——代码里成立，两种做法都没有违反：变化的**来源**始终是交互线程；区别只在交互线程发出的是“命令闭包”还是“状态”。
- “白板自有界面树，照样是全套逻辑”——成立，渲染树确实完整推进与绘制。
- “UI3 的封装有问题”——成立，但问题具体在第 1 节表格第四行：**交互 → 渲染树的视觉变化传递没有 UI3 封装**。Bar 用闭包队列实现了桌面版本，它依赖“交互树 = 渲染树”；白板打破这个前提后只剩快照（只能传状态），而 Bar 只给主栏/More 按钮补了对账桥，属性面板等没补。

所以 Q1 真正要决定的是：**UI3 封装的“变化通道”里，交互线程发出什么、由谁在渲染侧应用**。

## 6. 可选方案

### 方案 S：UI3 状态通道 + 对账对象（原 B 方案）

- 交互线程照旧是变化的唯一来源，发出“状态变化”（某控件悬停/按下/离开）。
- UI3 提供对账对象：渲染侧每帧（或收到状态时）对照“请求状态 vs 已施加视觉”，在当前渲染树上调用现有 `Start/Stop/SetPressed`；曲线、时长、按下续接（`preserveVisual`）不变。
- 桌面：时机上，现状是闭包在下一帧前由 `PostControl` 执行；改后是状态写入 + `Request` 后在下一帧开头对账——同一帧生效，用户看不到差别（验收要求逐帧读回一致）。
- 白板/插件/任意树：天然正确；渲染树重建（设备丢失、白板重进、尺寸档切换重建按钮）时按当前状态一次对齐，不依赖历史命令。
- 删除：闭包视觉队列、`feedback` 桥、7 份手写对账。

### 方案 C：UI3 命令通道（保留“发命令”的形态）

- 把 `QueueInteractionVisualFeedback` 升级为 UI3 封装：命令按**稳定身份**（控件 id，而非对象指针）寻址，按身份合并，交付给“当前渲染该内容的树”在渲染线程执行。
- 优点：最贴近桌面现状的形态，桌面时序完全不变。
- 必须额外解决：
  1. 白板快照是“最新值覆盖”，命令必须另走有序队列随批次交付，否则快速进出会丢 Start 或 Stop；
  2. 渲染树重建时没有命令可重放，仍需要一份状态做全量同步——最终还是要“状态 + 对账”，命令只是增量优化；
  3. 每个控件都要有能在任意树中解析的 id。
- 实际是方案 S 再叠一层命令，复杂度更高，收益只是“桌面形态不变”（时序本就同帧）。

### 方案 P：只给白板补桥（不推荐）

- 把 7389–7411 的桥扩展到属性面板等。桌面不动。
- 违反“禁止自己写简化实现”：两套机制继续并存，插件宿主还要再补一次。

## 7. 建议

方案 S。表述为“交互线程发出状态变化，UI3 负责送达并在渲染侧应用”，与“变化由交互线程发出、渲染线程只做计算动效渲染”的原设计一致；桌面同帧生效、像素逐帧比对。若用户更看重保留“命令”形态，选方案 C，但需接受第 6 节列出的三项额外工作。由用户决策。
