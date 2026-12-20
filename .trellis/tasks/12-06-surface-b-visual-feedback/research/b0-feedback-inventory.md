# B0 清单：悬停/按压反馈现状与对账对象定稿（开工前调查）

- 日期：2026-12-07；基线：HEAD `8ac6bcd4`（A 已提交 `d4ac80fa`）。
- 性质：只读调查，未改任何源码、工程或任务文件；本文即 B 的 design §0（B0）交付。
- 标注：**已核实** = 读码确认（给出当前 HEAD 行号）；**推断** = 依据代码结构推理、未实跑。
- 行号：B 设计里的行号基于 `ff6bd0a4`。`Bar.Interaction.cpp` 未被 A 改动，行号与设计一致；`Bar.RenderLoop.cpp` 自约 4900 行起前移 13–126 行（对照表见 §2.5）。

## 1. 摘要

1. 旧模式入口全部在 `Bar.Interaction.cpp`：`QueueInteractionVisualFeedback`（2158–2194）承载 5 个视觉函数（`SetButtonPressed` 5062、`StartHover` 5071、`StopHover` 5080、`StartMainBarButtonHover` 5089、`StopMainBarButtonHover` 5099）和 1 个非视觉用途（悬停提示来源 `PublishBarHoverHintSource` 2195–2203）。受影响的控件共 13 类，其中 6 个形状面板旧字段已确认无效（§3.10）。
2. 桌面旧时序（已核实）：闭包在 RenderPipeline 每轮循环**顶部**的 `takeControlRequest` 中执行（`RenderPipeline.cpp:673–701`，调用点 724/731/749），早于帧节拍等待（758–768）和本批 `RenderFrame` 回调（852–880，调用在 872），所以视觉目标在 `AdvanceAnimationsAndDeriveLayout`（`Bar.RenderLoop.cpp:4585`）之前设定，同一帧开始推进。
3. 对账点放在 `RenderFrame` 顶部：`offSignal` 早退（10570）之后，`WhiteboardActive` 停放判断（10573）之前。确定性离屏帧序列下可以逐帧一致。实时调度中，状态写入如果落在 `takeControl` 之后、`RenderFrame` 之前，新路径会比旧路径**早一帧**。这一点需要用户裁定（§4 D1）。
4. 状态语义只用“目标序号”不够。离开有三种方式：淡出、立即、按下续接；旧闭包还按身份合并，同一帧内“离开再进入”最终只执行最后一条。为保证等价，每个控件的请求字打包为 `serial | hovered | leave | pressed`，放在一个 64 位原子字里。渲染侧按序号执行“最后一条操作”（§3.3）。
5. 新模式 7 处的语义差异逐处列出（§3.4）。统一对象 `HoverTargetReconciler` 加上站点给出的离开方式、`Hoverable` 门控和“计划/提交”分步调用，可以不改行为地覆盖全部 7 处，不需要用户裁定。
6. 设计遗漏的问题：
   - UI3 `ColorPicker::SetHover`/`ButtonInput`/`Cancel` 在交互线程直接调用 Start/Stop（`UI3.ColorPicker.cpp:325–333`），主栏取色器和形状编辑器取色器都走这条路径（§3.6）。
   - 白板快照缺少 `forcedOverflow`（§3.7）。
   - 交互逻辑读取渲染视觉字段 `emph`（`Bar.Interaction.cpp:5941`）。
   - `--ui3-input-worker-test` 断言 routed 工作树的 `emph`（2772），B 之后这条断言会失败，需要加入 B 的门禁（§6）。
7. 模块位置：核心对象放进 headless 已编译的独立模块 `Inkeys.UI.UI3.Interaction`（`UI3.Interaction.cppm`），不需要改工程文件。`ButtonClass` 的适配放在 `:Button` 分区。headless 不编译 `UI3.Button` 和 UI3 根模块（`InkeysHeadlessTests.vcxproj:97–178`）。
8. 测试设施：
   - 离屏 harness 直接调用 `RenderFrame`（`Bar.Golden.Test.cpp:330–338`），`PostControl` 闭包在 harness 里执行时序不确定。
   - 桌面等价验证改为同一次运行里比较两组序列：“旧闭包等价调用（按身份合并、帧前执行）”和“请求写入”，逐帧比较读回字节（§3.9）。
   - 白板正式用例放在 `Bar.Host.Test.cpp`，新增 `CheckHostedHoverFeedback`（§3.11）。

## 2. 现状清单

### 2.1 旧模式（交互线程 → 闭包 → 渲染线程直接改视觉）控件表

已核实。状态来源指交互侧决定“谁被悬停/按下”的代码。“现模式”一栏中，桌面和白板分开说明。

| # | 控件 | 状态来源（交互侧） | 视觉部件（渲染树） | 现模式 | 目标模式 | 桌面时序（现） |
| --- | --- | --- | --- | --- | --- | --- |
| 1 | 主栏按钮（`buttonList`） | 命中 `HitPresentedButton`（5047），`HandleCommonHoverAndOcclusion` 6131–6182；按下 6817/7024/9076 | `BarButtonClass` 的 `button.pct/fill/hoverStage`（Bar 包装 `Bar.Button.cpp:1849–1859` 按 Divider 门控），按下写 `state->emph`（`UI3.Button.cpp:151–155`） | 桌面：闭包（身份 = 按钮指针，槽 0 悬停、槽 1 按下）；白板：工作树阶段 + `buttons[]` 快照 + `feedback` 桥（`Bar.RenderLoop.cpp:7389–7411`） | 按钮级请求字 + `HoverPressReconciler`；白板快照只带请求字 | 循环顶部闭包 → 下一帧 `RenderFrame` 前生效 |
| 2 | More 按钮（`explicitMore`） | 同上（6152–6175，6805） | 同上 | 同上（快照 `more[]`） | 同上 | 同上 |
| 3 | More 强制溢出（`forcedOverflow`） | 6175，按下 6805，复位 5851 | 同上 | 桌面：闭包；**白板：快照未抓取**（`Bar.RenderLoop.cpp:433–436`） | 同上，快照补 `overflow[]` | 同上 |
| 4 | 色块 1–11 | 6189–6200 | 形状 `DrawAttributeBar_ColorSelect{n}Feedback` 的 `pct/fill` + `drawAttributeSwatchFeedback[i].hoverStage`（映射 4899–4907） | 闭包；白板抄阶段（`swatches[].hover`） | 独立目标请求字数组 + 帧首对账；按下状态 `pressed` 原样保留 | 同上 |
| 5 | 取色入口 | 6202–6207 | `ColorSelect12Feedback` + `drawAttributeColorPickerEntryHoverStage`（4958–4961） | 同上（`hoverMembers[0]`） | 同上 | 同上 |
| 6 | 批注/溢出信息 | 6185–6188 | `ThicknessAnnotationInfoFeedback`(+0/+1) + `drawAttributeInfoFeedback[i].hoverStage`（4962–4968） | 同上（`info[].hover`） | 同上 | 同上 |
| 7 | 笔/软笔/激光/荧光 | 6355–6376 | `DrawAttributeBar_Brush1/SoftPen/Laser/Highlight1` + 4 个阶段字段（4910–4925） | 同上 | 同上 | 同上 |
| 8 | 笔型扩展、自由线 | 6209–6228 | `PenTypeExtensionHit`、`PenTypeMenuFreeLine` + 阶段（4926–4941） | 同上 | 同上 | 同上 |
| 9 | 三档粗细、调节 | 6318–6343 | `ThicknessFine/Medium/Coarse/Adjust` + 阶段（4942–4957） | 同上 | 同上 | 同上 |
| 10 | 批注/溢出浮窗关闭 | 6290–6305 | `...PopupCloseHit` + 阶段（4969–4982） | 同上 | 同上 | 同上 |
| 11 | 取色器色调/关闭 | 6240–6262 | `colorPicker` 的 `tone_/close_`（`ToneHoverStage`/`CloseHoverStage`，4983–4992） | 两条路径：① 独立悬停闭包；② **UI3 `ColorPicker::ButtonInput/SetHover/Cancel` 在交互线程直接 Start/Stop**（`UI3.ColorPicker.cpp:303–333`；调用点 `Bar.Interaction.cpp:4142、5971、6426–6440`）。白板抄阶段（`toneHover/closeHover`） | ① 同 4；② 改为 `ColorPicker` 内部请求 + 在 `Advance` 中对账（§3.6） | ① 同上；② 交互线程即时生效（有数据竞争） |
| 12 | More 关闭 | 6230–6238 | `MorePanelCloseHit` + `moreCloseHoverStage`（4993–4996） | 同上 | 同上 | 同上 |
| 13 | 形状面板旧控件 ×6 | 6262–6283（命中恒为假） | `GeometryAttributeBar_*` + 6 个阶段字段 | **无效**（§3.10） | 删除 | — |
| — | 悬停提示来源（非按钮视觉） | `PublishBarHoverHintSource` 2195–2203（调用 1983、3653、5838） | 渲染侧 `hoverHintSource`（`Bar.Main.cppm:1253`），由 `Bar.RenderLoop.cpp:6168–6200` 消费 | 闭包；白板经快照 `hint*`（376–378、434、491–496） | **保留**闭包（§3.8） | 同上 |

离开方式（已核实，决定对账时调用 `StopButtonHoverVisual(immediate, preserveVisual)` 的参数）：

- 淡出 `(false,false)`：移入别的目标时（6179、6382）。
- 立即 `(true,false)`：结束交互 5844–5846；指示器遮挡 5929–5935；折叠、不可见或不再允许 6010–6022；各类收起 9098–9136。
- 按下续接 `(true,true)`：主栏/More 按下 6818、7025；独立目标按下 6423、6467、6571、6619、6699、6767、7823、8606、8690、8797、8883、8919、8956、8988。

渲染侧消费（已核实）：

- 固定控件：淡出与可见性统一由 `UpdateHoverAnimation`（`Bar.RenderLoop.cpp:4983–5103`）处理。
- 主栏按钮：在 `AdvanceButton`（约 5105 起）里调用 `AdvanceButtonVisual`。
- 属性面板固定按钮：`RetargetFixedButtonVisual` 读取 `hoverStage` 决定是否把 `pct` 收到 0（`UI3.Button.cpp:183`）。

### 2.2 `QueueInteractionVisualFeedback` 的全部用途

已核实：

| 调用者 | 身份/槽 | 内容 | 视觉？ |
| --- | --- | --- | --- |
| `SetButtonPressed` 5062 | 按钮指针 / 1 | `SetButtonPressedVisual(retained, pressed)` | 是（写 `emph`） |
| `StartHover`/`StopHover` 5071/5080 | `pct` 指针 / 0 | UI3 `Start/StopButtonHoverVisual(pct, fill, stage)` | 是 |
| `StartMainBarButtonHover`/`Stop…` 5089/5099 | 按钮指针 / 0 | Bar 包装 `Start/StopButtonHoverVisual(BarButtonClass&)` | 是 |
| `PublishBarHoverHintSource` 2195 | `&barHoverHintFeedbackIdentity`（399）/ 0 | 写 `hoverHintSource`，按当前布局校验按钮 | 否：属于悬停提示的输入状态，不调用按钮视觉函数 |

routed 时 `apply()` 直接在工作树上执行（2160–2165），这正是白板缺陷的来源（父 `research/q1-interaction-architecture.md` §3）。

### 2.3 新模式 7 处（已核实）

| 站点 | 输入状态与同步 | 对账代码 | 对账时机 | 离开方式 | 按下处理 |
| --- | --- | --- | --- | --- | --- |
| 橡皮面板 | `IdtAtomic<int> hovered_/pressed_`（`Bar.Main.cppm:328`），交互线程在输入锁内写、解锁后 `UpdateRendering`（`Bar.EraserAttribute.cpp:903–918`）；渲染侧在 581 **分别** load；已施加值 `EraserVisualParts::appliedHover_`（`Bar.Main.cppm:234`） | 337–342：`R=ButtonVisual(hovered)`；`A≠R` 时 Stop(A,淡出)、Start(R) | 面板 Prepare 中，先于按钮循环的 Retarget(357) 与 Advance(376) | 恒为淡出 | 每帧 `SetButtonPressedVisual(b, ButtonVisual(pressed)==i)`（355），无状态派生；按下不动悬停 |
| 形状面板 | `IdtAtomic<int>`（`Bar.Main.cppm:679` 一带）；960 读两次（先比较后 load，存在撕裂，推断无害） | 960–966；类别不接收输入时请求置 -1 | 同上，先于按钮循环 | 淡出 | 每帧 `SetButtonPressedVisual(b, available&&wanted&&pressed==i&&!pressCancelled)`（1029） |
| 撤回面板 | `IdtAtomic<int>`（`Bar.Main.cppm:375`）；`appliedHover_`（374） | 207–212：单按钮，序号只有 0 | 先于 Retarget(216) | 淡出 | 每帧 `SetButtonPressedVisual(b, commandEnabled&&pressed_==0)`（214） |
| 构造提示 | `IdtAtomic<int>`（`Bar.Main.cppm:615`）；渲染侧也会写 `hovered_=-1`（113、120） | 243–246、257：`hover=enabled&&wanted&&R==i`；`hidden` 时逐按钮 `Stop(imm)`（244）；`A==i&&!hover` 时 `Stop(b, !enabled[i])`；循环后 `A = R>=0&&enabled[R] ? R : -1`（**不看 wanted**） | 按钮循环内，在 Retarget（235–239）**之后** | 禁用：立即；否则淡出 | 每帧 `SetButtonPressedVisual(b, enabled&&pressed==i)` |
| 状态指示器 | 命令队列（`commandsMutex`，`Bar.StatusIndicator.cpp:60–64`），渲染侧 Advance 取出（135–147），渲染本地 `hovered_/pressed_`（`Bar.Main.cppm:157`，uint64 键）——成对一致 | 198–211：按条目键维护 `entered` 映射；边沿触发 Start/Stop；条目消失后擦除（218） | 条目循环内 | `immediate = pressed`、`preserve=false`（按下时立即清零） | 自有 `pressScale`，不用 `SetButtonPressedVisual`；手动 `UpdateButtonHoverVisual(…, !pressed, 5s)` |
| 翻页 `Scene` | `inputMutex` + `feedbackDirty`（`Bar.Scene.cpp:198–201、925–933`），成对一致 | `UpdateFeedback` 790–799 | `Advance` 中，非 `backgroundOnly` 时先于按钮循环（894） | 淡出；按下目标额外 `Stop(imm,preserve)` | 按下变化：旧的 `SetPressed(false)`，新的 `Stop(imm,preserve)+SetPressed(true)` |
| 形状编辑器 | `inputMutex` 成对快照（`Bar.ShapeEditor.cpp:1175–1178`），输入在 2528–2545 写入 | 1624–1626、1659 | 按钮循环内，在 Retarget（1620–1621）**之后**；跳过 Rotate/Tone/PickerClose | 淡出（按下时 `ButtonPointerState` 把悬停清 0，因此走淡出） | `if(id==P||id==AP) SetPressed(id, id==P)` |

另外，组件页预览 `Bar.ContentInstance.cpp` 也有自写悬停（997–998、2894–2927、3002、3489–3490），属于 F（F-R3），B 不迁移，但 B 的检索验收需要把它排除（§5）。

### 2.4 `BarExternalSnapshot` 悬停/按压相关字段：现形态 → 新形态

已核实（`Bar.RenderLoop.cpp:246–335` 定义，336–441 发布，443–497 抄入，7389–7411 桥）：

| 现字段 | 现语义 | 新形态 |
| --- | --- | --- |
| `hoverMembers[20]` + `hover[20]` | 工作树阶段枚举（含 6 个无效形状字段） | 删除；改为 `std::array<UI3::HoverPressState, BarIndependentHoverCount> independent`（每个独立目标一项） |
| `swatches[11]{pressed,hover}` | 按下状态 + 阶段 | 保留 `pressed`；`hover` 并入 `independent` |
| `info[2]{pressed,hover}` | 同上 | 同上 |
| `toneHover/closeHover` | 取色器按钮阶段 | 删除；独立目标 Tone/Close 并入 `independent`，取色器内部请求另带 `colorPickerHover`（`ColorPickerPart` 请求值） |
| `buttons[]/more[]{id,emphasis,hover}` | 工作树 `emph` 与阶段 | `{id, HoverPressState request}`；新增 `overflow[]`（`forcedOverflow`） |
| `hintMouse/hintMore/hintScreen/hintIndex` | 悬停提示来源 | 不变 |
| `eraserAttributeHover/Press` 等 8 个 int、`pickerEntryPressed`、`colorPicker*Press` | 已是状态 | 不变 |
| 无 | — | 新增 `renderOnceSerial`（`uint64`，序号）、`sustain`（电平，见 §3.8） |

`ApplyExternalFeedback` 的新职责：只把请求值抄进渲染图自身的请求字段，也就是 `independent` 数组、按 (列表, 序号, id) 对齐的按钮请求字、取色器请求。之后桌面和白板调用**同一个**帧首对账函数。删除 `feedback` lambda 和阶段抄写。

### 2.5 行号对照（设计 `ff6bd0a4` → 当前 `8ac6bcd4`）

| 设计所指 | 设计行号 | 当前行号 | 说明 |
| --- | --- | --- | --- |
| `QueueInteractionVisualFeedback` | 2158–2194 | 2158–2194 | Interaction 未变 |
| 悬停提示反馈 | 约 2197 | 2195–2203 | — |
| `GetIndependentHoverVisual` | 4897–4970 | 4897–5035 | 含形状 6 项 |
| Start/Stop/Press 五函数 | 5062–5122 | 5062–5122 | — |
| `UpdateHoverAnimation` | 4996–5120 | 4983–5103 | −13 |
| `RenderExternal` `feedback` | 7454–7476 | 7389–7411 | −65 |
| `BarExternalSnapshot` | 246–441 | 246–441 | — |
| `ApplyExternalFeedback` | — | 443–497 | — |
| `PrepareLightingAndDemand` | 6388–6446 | 6299–6402 | −89 |
| 状态指示器 `!externalGraph_` | 6172 | 6159 | — |
| `RenderFrame` | 约 11140 起 | 10562 | `offSignal` 10570、停放 10573、`ConsumeLayoutReload` 10579 |
| 帧阶段 Submit/Advance/Prepare/Calculate | 11250 一带 | 11145/11168/11181/11184 | — |

## 3. 风险点逐条

### 3.1 对账插入位置（桌面）

- 现象：设计 §3 只写了“下一渲染帧推进时起动画”，没有指定位置。
- 证据：
  - 闭包在调度循环顶部执行（`RenderPipeline.cpp:673–701`，`takeControl` 调用点 724、731、749），之后才有节拍等待（758–768）和回调（872）。
  - 固定控件的 `pct` 在 `AdvanceAnimationsAndDeriveLayout` 的 `shapeMap` 循环里推进（`Bar.RenderLoop.cpp:4871` 起）；`UpdateHoverAnimation` 在 4983，在推进之后；取色器在 4818 推进。
- 核实结论（已核实）：
  - 对账必须早于 4818/4871。如果放在 4983 一带（推进之后），`SetTar` 要到下一帧才推进，晚一帧。更严重的是，本帧登记表看不到变化，`advanced=false`；如果没有其他需求，`Classify` 判为空闲，悬停动画会停摆，直到下一次请求。
  - `RenderFrame` 在推进前还有 5 个早退：停放 10573、退避 10664–10669、窗口直移 10671、`bottomDockFrameTransitionInvalidated` 11171（这一处在推进之后）。旧闭包不受这些早退影响。
- 确定的写法：在 `RenderFrame` 的 `auto& state = *state_;`（10571）之后、停放判断（10573）之前调用 `ReconcileHoverPress(owner_)`。这个位置和闭包一样，在一切早退和推进之前，所以 `Classify` 和损伤键的结果与旧路径一致：视觉变化仍由推进与登记表得出，A 的 §7.1 不需要扩展。白板侧放在 `RenderExternal` 的 `if (updated)` 块内原 `feedback` 位置（7389），也在 `SubmitTargetsAndLayout`（7492）和推进（7499）之前。

### 3.2 桌面时序可能出现的一帧差异

已核实，并按实时调度逐项推演：

| # | 情形 | 旧 | 新 | 影响 |
| --- | --- | --- | --- | --- |
| a | 交互线程在某批 `takeControl`（724）之后、本批回调之前写入（含节拍等待最长约 16 ms） | 本批不执行闭包；如果交互线程同时 `UpdateRendering`，本批照常出帧但不含该悬停，下一批才生效 | 本批 `RenderFrame` 顶部读到，本帧生效 | 新路径**最多早一帧**，不会晚。确定性 harness 中无差异。需要裁定（§4 D1） |
| b | 调度器未运行或 `PostControl` 失败 | 清空队列，视觉丢失（2186–2191） | 状态保留，下一帧生效 | 只在关停和测试中出现；新行为更正确 |
| c | 白板期间桌面栏停放（10573） | 闭包照样作用于停放图 | 对账放在停放判断之前，行为相同 | 无 |
| d | 唤醒来源 | 闭包执行后由渲染线程 `Request(Bar)` | 交互线程写入后 `Request(Bar)`（routed 时不请求，由快照发布负责，与旧 `routed` 判断一致） | 无像素影响 |
| e | 取色器色调/关闭两条通道同帧都变化 | 内部路径在交互线程即时执行，独立悬停闭包随后执行 | 帧首先执行独立目标对账，再在 `ColorPicker::Advance`（4818）中执行内部对账，顺序相反 | 两条通道同帧变化只出现在按下循环的边界，推断罕见；可把内部对账前移到帧首独立对账之前来消除（§3.6） |
| f | `Interaction.cpp:5941` 的松开循环读 `emph` 判断“谁被按下” | 闭包未执行时 `emph` 还是 None，会漏掉复位，按钮可能卡在按下 | 改为读请求字的按下位 | 只在竞态下不同，属于修复 |

### 3.3 状态语义：“每控件最后一条操作”

- 现象：设计 §1 草案用 `requestedHover/requestedPress`（序号）。旧闭包队列按身份合并，最后一条覆盖前面的（2167–2172）。
- 核实结论（已核实 + 推演）：只记录“目标序号”会在以下情形与旧路径不等价：
  1. 离开方式有三种，而且由离开时的业务决定，例如 6818 的按下续接、6013 的立即；渲染侧无法仅从状态推断。例：鼠标悬停 A，再用触摸按下 B，旧路径对 A 执行 `Stop(imm,preserve)`。
  2. 同一帧内 A 离开后又进入：旧路径最后一条是 `Start(A)`，会把正在 5 秒慢淡的背景重新点亮。只比较目标的写法会认为“没变”，不重新点亮。
  3. A 以淡出离开并已开始淡出，同一帧内又以“立即”离开：旧路径最后一条是 `Stop(imm)`，`pct` 直接归零；只看目标会继续淡出。
- 确定的写法：每个控件一个 64 位请求字，字段为 `serial(60) | leave(2) | hovered(1) | pressed(1)`。
  - `Enter()` 和 `Leave(mode)` 从进程级单调计数取新序号，用 CAS 写入，按下位保持不变。
  - `Press(b)` 只改按下位。
  - 渲染侧 `HoverPressReconciler` 记住已施加的序号和按下值：
    - 序号变化时执行“最后一条”：`hovered ? Enter : Leave(leave)`。
    - 按下位变化时执行 `Press(b)`。
  - 这个规则与旧队列“每身份最后一条”逐情形等价：Start/Stop 的任意序列，最后一条由最终的 `hovered` 和最近一次离开方式唯一确定。按下槽只保留最终值。
  - 序号用**进程级**计数，保证工作树和渲染树之间、对象替换前后不会误判“相同”。
- 槽间顺序：旧路径中槽 0（悬停）与槽 1（按下）按首次入队顺序执行。两者分别写 `pct/hoverStage` 和 `emph`，互不读取，顺序无关（已核实 `UI3.Button.cpp:28–98、151–155`）。

### 3.4 新模式 7 处能否由一个对象不改行为地覆盖

逐处差异见 §2.3。结论是**可以**，但需要两种形态和三个可选钩子：

- 形态一 `HoverPressReconciler`（逐控件，§3.3）：用于旧模式 1–12。
- 形态二 `HoverTargetReconciler<Key>`（列表 + 目标）：用于 7 处和取色器内部，后续 F 预览也用它（`Key` 取 `ButtonPtr`）。规则：
  1. 如果 `A≠None` 且 `R≠A` 或 `!Hoverable(A)`，执行 `Leave(A)`。
  2. 如果 `R≠None`、`R≠A` 且 `Hoverable(R)`，执行 `Enter(R)`。
  3. `A=R`。

  `Hoverable` 默认为真时，规则退化为现有的“Stop 旧、Start 新”（橡皮、形状、撤回、`Scene`、形状编辑器、状态指示器）。构造提示传 `R = (hovered>=0 && enabled[hovered]) ? hovered : -1`、`Hoverable(i)=wanted[i]`，可以完整复刻：已施加值不看 `wanted`；不可悬停期间每帧 Stop；重新可见时不补 Start。
- 离开方式由站点的 `ops.Leave(key)` 决定：构造提示用 `!enabled[i]`，状态指示器用 `pressed==key`，其余用淡出。
- 按下用 `ReconcilePress(R, ops)`：只在变化时调用 `ops.Press(old,false)` 和 `ops.PressBegin/Press(new,true)`，`Scene` 在 `PressBegin` 里先调用 `Stop(imm,preserve)`。橡皮、形状、撤回、构造提示的“每帧派生按下”不是对账，**保持原样**（最小差异，且 `SetButtonPressedVisual` 幂等，已核实 151–155）。
- 调用顺序：构造提示和形状编辑器原本在按钮循环内、Retarget**之后**才执行 Start/Stop。`RetargetFixedButtonVisual` 读取 `hoverStage`（`UI3.Button.cpp:183、214–216`）。如果把对账提到循环前，会出现一种差异：已施加按钮的 `hoverStage==None` 且 `pct≠0` 时离开，`pct` 的时长和曲线不同（推断罕见）。因此提供分步接口：
  - `Plan(R, hoverable)` 返回 `{leave, enter}`。
  - 站点在各自循环位置用 `plan.Leaves(i)` 和 `plan.Enters(i)` 执行。
  - 循环后调用 `Commit(plan)`。

  橡皮、形状、撤回、`Scene` 原本就在循环前对账，直接调用 `Reconcile`。
- 状态指示器：条目被移除再以相同键发布时，旧映射已擦除，重新出现时会 Start。站点在 `Plan` 前检查：如果已施加键对应的条目不存在，调用 `Reset()`。之后可以复刻旧行为。
- 同步：对账对象不持锁，输入由站点在现有同步方式下读出：
  - 成对锁：`Scene`、形状编辑器。
  - 命令队列：状态指示器。
  - 原子：其余面板。
  - 一致读取要求：旧模式控件靠 64 位请求字保证同一控件内 `hovered/leave/pressed/serial` 原子一致。跨控件不要求原子：旧队列在两次入队之间也可能被拆到两帧（2167–2181）。

### 3.5 对账对象 API、模块与 headless

- 证据：
  - `UI3.Button.cppm:51–55`：`ButtonHoverStageEnum` 在 `:Button` 分区。
  - `UI3.Button.cppm:130–143`：Start/Stop/Update/SetPressed 签名。
  - headless 工程只含 `UI3.Interaction/Animation/DirtyRegion/VisualDirty/SurfaceFrame…`，不含 `UI3.Button` 和根模块（`InkeysHeadlessTests.vcxproj:97–178`）。
  - `UI3.cppm:34` 已经导出 `Inkeys.UI.UI3.Interaction`。
  - headless 现有 `ui3_gesture_tests.cpp` 导入 `Inkeys.UI.UI3.Interaction`，入口 `RunUi3GestureTests`（176），由 `animation_tests.cpp:1920` 汇总。
- 确定的写法：
  - 核心放进 `UI3.Interaction.cppm`，与输入侧的 `ButtonPointerState` 同模块，无需改两个 vcxproj。
  - 视觉适配放在 `:Button` 分区。
  - Bar 侧负责“独立目标 → 部件”的映射（从 `GetIndependentHoverVisual` 移到 `BarUISetClass` 成员，供渲染图调用）。

```cpp
// UI3.Interaction.cppm（独立模块，headless 可测）
export namespace Inkeys::UI::UI3
{
	// 与 StopButtonHoverVisual(immediate, preserveVisual) 一一对应。
	enum class HoverLeave : std::uint8_t { Fade, Immediate, PressContinue };

	// 单控件请求快照：可平凡复制，进入白板快照。serial==0 表示从未请求。
	struct HoverPressState { std::uint64_t serial = 0; bool hovered = false; HoverLeave leave = HoverLeave::Fade; bool pressed = false; };

	// 输入侧请求字：交互线程写、渲染侧读；一个 64 位原子字。复制即按值快照。
	class HoverPressRequest
	{
	public:
		HoverPressRequest() = default;
		HoverPressRequest(const HoverPressRequest&) noexcept;
		HoverPressRequest& operator=(const HoverPressRequest&) noexcept;
		void Enter() noexcept;                 // 旧 Start*Hover
		void Leave(HoverLeave mode) noexcept;  // 旧 Stop*Hover(immediate, preserve)
		void Press(bool pressed) noexcept;     // 旧 SetButtonPressed（不改序号）
		[[nodiscard]] HoverPressState Read() const noexcept;
		void Assign(const HoverPressState& value) noexcept; // 白板抄入渲染图
	private:
		std::atomic<std::uint64_t> word_{0};   // [serial:60][leave:2][hovered:1][pressed:1]
	};

	// 形态一：逐控件，复刻旧闭包队列“每身份最后一条”。ops：Enter()、Leave(HoverLeave)、Press(bool)。
	class HoverPressReconciler
	{
	public:
		template<class Ops> bool Reconcile(const HoverPressState& request, Ops&& ops);
		void Forget() noexcept;   // 渲染对象被替换：丢弃已施加记录，不调用操作
	private:
		std::uint64_t appliedSerial_ = 0; bool appliedPressed_ = false;
	};

	// 形态二：列表 + 目标（7 处 appliedHover_ 的唯一实现）。
	template<class Key> class HoverTargetReconciler
	{
	public:
		explicit HoverTargetReconciler(Key none = Key{}) noexcept;
		struct Plan { Key leave, enter; bool Leaves(Key k) const noexcept; bool Enters(Key k) const noexcept; };
		template<class Hoverable> Plan Prepare(Key requested, Hoverable&& hoverable) const; // 计划
		void Commit(const Plan&, Key requested) noexcept;                                    // 提交
		template<class Ops> bool Reconcile(Key requested, Ops&& ops);   // ops.Enter(Key)/Leave(Key)[/Hoverable(Key)]
		template<class Ops> bool ReconcilePress(Key requested, Ops&& ops); // ops.Press(Key,bool)[/PressBegin(Key)]
		void Reset(Key applied) noexcept;  [[nodiscard]] Key Applied() const noexcept;
	};
}
// UI3:Button（重型分区）适配：把 HoverLeave 翻译成既有视觉函数。
export namespace Inkeys::UI::UI3
{
	struct HoverVisualParts { UiPctClass* pct; UiColorClass* fill; IdtAtomic<ButtonHoverStageEnum>* stage; };
	bool ApplyHoverLeave(const HoverVisualParts& parts, HoverLeave mode) noexcept;
	bool ApplyHoverLeave(ButtonClass& button, HoverLeave mode, bool separator = false) noexcept;
	struct ButtonHoverOps { ButtonClass& button; bool separator = false; void Enter(); void Leave(HoverLeave); void Press(bool); };
	struct PartsHoverOps  { HoverVisualParts parts; void Enter(); void Leave(HoverLeave); void Press(bool) {} };
}
```

- 字段落点（产品层）：
  - `BarButtonClass` 增加 `UI3::HoverPressRequest hoverPressRequest; UI3::HoverPressReconciler hoverPressApplied;`。拷贝构造按成员列表写（`Bar.Button.cppm:57–69`），新成员不列入即默认初始化，副本从“无请求”开始。
  - `BarUISetClass` 增加 `std::array<HoverPressRequest, N> independentHoverRequests` 和 `std::array<HoverPressReconciler, N> independentHoverApplied`（后者仅渲染线程使用）。`N` 是去掉 6 个形状目标后的独立目标数。
  - 把枚举 `IndependentHoverTargetEnum` 从 `Bar.Interaction.cpp:4238–4276` 移到 `Bar.Main.cppm`，命名为 `BarIndependentHoverTarget`。
- 线程归属：
  - 请求字由交互线程写。
  - 对账对象只由“渲染当前树的线程”调用：桌面为 RenderPipeline 线程，白板为 Draw3 呈现线程（`RenderExternalFrame`），翻页和形状编辑器保持现有调用线程。
  - `ColorPicker` 内部请求写在交互线程，对账在 `Advance`。

### 3.6 取色器内部悬停（设计遗漏）

- 证据：
  - `ColorPicker::SetHover` 自带对账（`hoverPart_`），在调用线程直接执行 Start/Stop（`UI3.ColorPicker.cpp:325–333`）。
  - `ButtonInput`（312–323）和 `Cancel`（302–308）都会调用它。
  - 主栏在交互线程调用：`Bar.Interaction.cpp:4142、5971、6426–6440`；形状编辑器输入路径调用：`Bar.ShapeEditor.cpp:2528–2539`（`inputMutex` 内，与渲染线程 1177 分离）。
- 核实结论：这违反规范 §7 判定条“交互线程直接对渲染图调用 Start/Stop”，B 的检索验收会命中。白板下它作用在工作树上，渲染树看不到。
- 确定的写法：
  - `SetHover(part)` 改为写请求：原子 `ColorPickerPart`，在 `gestureMutex_` 内写。
  - 已施加目标改成渲染侧的 `HoverTargetReconciler<ColorPickerPart>`，在 `ColorPicker::Advance` 开头（`AdvanceButtonVisual` 之前，`UI3.ColorPicker.cpp:193`）对账。
  - 增加 `ColorPicker::RequestedHover()`/`AssignRequestedHover()`，供白板快照抄写。
  - “同目标连续 Move 不重启”的语义由目标对账天然保留。
  - 影响：`--ui3-shape-editor-test` 中 `Bar.ShapeEditor.cpp:2920–2937` 的断言要求 `ButtonInput` 立即改变 `pct`，需要在两次 `ButtonInput` 之间插入 `picker.Advance(...)` 再推进。
  - 如果要把 §3.2-e 的顺序也完全复刻，主栏可以在帧首先调用 `colorPicker.ReconcileHover()`，再对独立目标对账。建议随 D1 一并决定。

### 3.7 主栏按下身份与白板 `forcedOverflow`

- 证据：
  - `SetButtonPressed` 捕获 `shared_ptr`（5062–5068）。
  - `StopMainBarButtonHover` 对不在当前布局的按钮直接返回（5099–5101，`RetainButton` 5037–5046）。
  - 白板桥按 (下标, `id`) 对齐，`id` 不符就跳过（7391–7394）。
  - 快照只抓 `buttonList` 和 `explicitMore`（433–436），但交互侧对 `forcedOverflow` 有悬停和按下（6175、6805、5851）。
  - Divider 允许多实例，`id` 不唯一（`Bar.Button.cpp:781–795`），但不参与悬停和按下（6136–6143）。
- 确定的写法（身份方案）：
  - 桌面：请求字就在按钮对象上，交互和渲染是同一对象，身份即对象本身。对账遍历当前 `buttonList.Snapshot()`、`explicitMore`、`forcedOverflow`。已从布局移除的对象不再遍历，旧路径对它的操作同样没有可见效果，所以等价。
  - 白板：快照带三个列表 `{id, HoverPressState}`。`ApplyExternalFeedback` 按 (列表, 下标) 对齐，`id` 相等才执行 `button->hoverPressRequest.Assign(state)`，否则跳过（与现桥一致）。
  - 渲染树重建按钮（尺寸档、布局变化，`LoadLayoutLocked` 7383–7387）后，新对象的 `hoverPressApplied` 为空，会把请求的最后一条操作重放一次：悬停中则 Start，按下中则 SetPressed。这与现桥行为一致，现桥对“工作树 Showing、渲染树不是 Showing”的按钮会 Start，并在每次快照更新时 SetPressed。
  - 序号是进程级的，不会因对象替换误判相等。
  - 补上 `overflow[]` 属于白板修复（父 R2），按设计意图处理；“白板也会出现 `forcedOverflow`”为推断，需要用 B4 用例确认。

### 3.8 出帧信号与悬停提示

- `renderOnceFlag` 的生产写入者（已核实）：`Bar.Interaction.cpp:6641`（悬停浮窗固定）、`Bar.Zoom.cppm:156、203`。`sustainFlag` 在生产代码中**没有写入者**（只有 `Bar.Atomic.cppm:16` 定义和 `Bar.RenderLoop.cpp:6353、9255` 读取），只有测试写。
- 确定的写法：
  - 工作者 owner 发布快照时执行 `if (frameSignals.renderOnceFlag.exchange(false)) ++renderOnceSerial_`，快照带 `renderOnceSerial`。用序号是因为快照只保留最新一份，布尔值会被覆盖丢失。
  - `sustain` 是电平，快照带当前值。
  - 在 B 中，`RenderExternal` 只计算 `renderOnceRequested = serial != appliedSerial`，并把它并入现有的 `active`。现在每次 `updated` 本来就计入 `active`，所以**像素与损伤不变**。
  - 转成 `SurfaceDemandInputs.renderOnce/sustain` 由 C 在宿主改走管线时接上，这样 B 和 C 的边界清楚，也不需要提前改宿主分类。
- 悬停提示来源：只写 `hoverHintSource`，不调用按钮视觉函数；白板已经由快照的 `hint*` 传递。**保留** `QueueInteractionVisualFeedback`，只剩这一个用途。可改名为 `QueueRenderStateDelivery`；为减少改动，也可只更新注释。

### 3.9 桌面逐帧读回比对的做法

- 证据：
  - Golden 和属性脏区 harness 直接用确定的帧时间调用协调器的 `RenderFrame`（`Bar.Golden.Test.cpp:330–338`），每次 ULW 提交都回调读回字节（`Bar.Main.cppm:2045–2056` 的 `captured`），并有自然帧入口（471–493）。
  - 现有 `--ui3-attribute-dirty-test` 的悬停步骤直接在渲染树上调用视觉函数：`Bar.AttributeDirty.Test.cpp:251–282、551–610、657–681`，入口 `IdtMain.cpp:2255`。
  - 调度器运行时 `PostControl` 是异步的，harness 无法确定闭包在第几帧执行。
- 结论：旧路径的“真实闭包时序”在 harness 中不可复现；可以复现的是它的契约“按身份合并、在帧前执行”。
- 确定的做法（B3）：
  1. 在 `Bar.AttributeDirty.Test.cpp` 增加场景 `hover.equivalence`，脚本化以下序列：
     - 主栏按钮悬停进入、离开；
     - 悬停后按下续接，再松开；
     - 同帧内离开再进入；
     - 淡出后立即离开；
     - 色块、软笔、中粗细、调节、取色入口、More 关闭、取色器色调的进入和离开。
  2. 同一次运行跑两遍：
     - 序列 O：测试内模拟旧队列，按身份合并后在帧前调用 `Start/Stop/SetButtonPressedVisual`，与闭包体逐字相同；
     - 序列 N：调用生产请求入口，即交互侧 `Enter/Leave/Press` 的 Bar 包装。
  3. 每遍开始前用 `renderOnceFlag` 强制整帧静置，并断言两遍起始像素相等。
  4. 逐帧比较 `captured` 字节和 `presentDirty`：
     - 相等记 PASS；
     - 不等时输出帧号、差异矩形，并保存 PNG 到 `Build/ui3-attribute-dirty/hover-eq-*.png`。
  5. 动画开，光照关，以排除点光。另跑一遍动画关。
- 现有悬停步骤改为调用请求入口，改为走生产路径。`--ui3-attribute-dirty-test` 的统计（`naturalMismatches/Missed/Partial` 等）不得回退。
- 可选：在 B0 阶段先在 HEAD 上只加序列 O 跑一次，把每帧 CRC 存到 `%TEMP%\inkeys-codex\surface\b-baseline\`，与 B3 后序列 N 的 CRC 比较，作为跨版本的第二道证据。

### 3.10 遗留形状悬停字段核实

- 已核实（读码 + 现有测试断言）：
  - 6 个字段 `geometry{StraightLine,Rectangle,ThicknessFine,ThicknessMedium,ThicknessCoarse,Close}HoverStage` 只出现在以下位置：
    - 声明：`Bar.Main.cppm:1341–1346`；
    - 引用成员：`Bar.Interaction.cpp:4334–4339、9234–9239`，`Bar.RenderLoop.cpp:740–745、820–829`；
    - 映射：`Bar.Interaction.cpp:4996–5031`；
    - 快照：`Bar.RenderLoop.cpp:263–268`。
  - 渲染侧不推进也不读取这些字段。
  - 交互侧只在 6262–6283 用 `GeometryAttributeBar_*` 形状做命中，但这些形状的命中快照以 `visible=false` 发布（`Bar.Button.cpp:2553–2556`，“新面板独立发布命中，原透明控件不再接受输入”），`PanelForShape` 也不映射它们（2401–2412）。因此命中恒为假，6 个目标永远不会成为当前悬停。
  - `Bar.GeometryAttribute.Test.cpp:1144–1146` 断言“retired geometry subtree owns no transparent hit”。
- 结论：可删除 6 个字段、6 个枚举项、映射分支、`IsIndependentHoverAllowed` 的形状分支（5514–5541）、6262–6283 检测循环和快照 6 项。`GeometryAttributeBar_*` 形状本身仍被初始化、包络等代码使用（`Bar.RenderLoop.cpp:6769–6781` 等），**不在 B-R5 范围内**，不删。

### 3.11 白板离屏正式用例

- 参考：父 `research/exp-hosted-dirty.patch`（结构）、`CheckHostedPartialDamage`（`Bar.Host.Test.cpp:4059–4174`，局部/整块双目标逐像素比较的现成写法），入口 `RunUi3HostOffscreenTest` 在 5054 调用。
- 确定的写法：在 `Bar.Host.Test.cpp` 新增 `CheckHostedHoverFeedback(Report&)`，在 5054 之后注册。
  - 准备：白板 owner（`BarInstancePolicy::Whiteboard()`），展开主栏和属性面板，1920×1080，动画开、光照关。静置 120 帧。
  - 注入方式一（覆盖全部控件，确定性高）：以“交互侧写请求”的同一 Bar 入口对 owner 写入 `Enter/Leave/Press`，然后调用 `PublishExternalRenderSnapshot` 并逐帧推进。覆盖 §2.1 第 1–12 类中当前可见的全部控件；笔型菜单、批注/溢出浮窗、取色器按需打开。
  - 注入方式二（端到端一条）：`RegisterRoutedInput` + `Deliver` + `PumpInteractionWorker`（写法参照 `Bar.Interaction.cpp:2740–2775`），对一个色块投递 `WM_MOUSEMOVE`。坐标**不用** `inhX`（工作树为 0），改为在主栏块内扫描网格，用 `owner->HitTestPresentedShape(*shape, x, y)` 找命中点。
  - 断言（逐控件）：
    1. 进入后 N 帧内，整块读回相对进入前像素有变化（实验基线为 0）。
    2. 首个变化帧之后，`!damage.full` 且局部面积小于块面积的 1/2；局部与整块累积逐像素相等（复用 `Difference`）。
    3. 局部矩形包含变化像素，并落在该按钮渲染图外接矩形加抗锯齿外扩的范围内。
    4. 离开淡出后像素回到进入前。
    5. 主栏按钮按下：读回显示按压缩放，与桌面同操作的 `presentArea` 量级一致（桌面数值来自 `--ui3-attribute-dirty-test` 统计行，只比较宽高，不比较位置）。
  - 本用例不测“重发相同快照”（R1 由 C 修）。逐帧推进时**不重发**快照，避免落入 R1 的整块兜底。
  - 变异“白板快照漏一个控件”会使该控件的断言 1 失败，从而被抓到。

## 4. 需要用户裁定的事项

### D1 桌面悬停起动画时刻：帧首读取，还是保留投递时刻锁存

- 背景：Q1 裁定“桌面同帧生效、逐帧读回一致”。确定性离屏帧序列下，方案 A 和 B 都能逐帧一致。实时调度中有 §3.2-a 的窗口：交互写入发生在调度循环取控制任务之后、本批 `RenderFrame` 之前（最长约一个帧间隔）。
- 选项：
  - **A（推荐）帧首读取**：`RenderFrame` 顶部读请求字对账。实时调度下新路径要么与旧路径同帧，要么早一帧，不会晚；实现最简单，桌面和白板代码相同，也与 7 处新模式现有时机一致。
  - **B 投递时刻锁存**：交互写入后仍经 `RenderPipeline::PostControl` 投一个“锁存”任务（不带视觉闭包，只把请求字复制到渲染侧锁存值），`RenderFrame` 顶部只读锁存值。实时时序与旧路径完全一致，但保留控制任务通道，白板仍走快照，两套送达方式并存；取色器内部顺序（§3.2-e）也要靠锁存保证。
- 推荐 A。理由：
  - 旧路径在这个窗口里本身就依赖竞态：入队时刻相对 `takeControl` 的先后决定生效帧。
  - A 只会更早，没有可见的“迟滞”。
  - 逐帧比较在确定性 harness 中严格成立。
  - 如果选 B，§3.6 的取色器内部对账也要改为在帧首锁存。

（其余差异均可按既有裁定和等价原则处理，不需要裁定：§3.4 的 7 处靠钩子原样覆盖；§3.7 补齐 `forcedOverflow`，以及白板主栏按下改为按下续接、与桌面一致，都是父 R2 的修复方向，在 A+B+C 合并实机时确认观感。）

## 5. 对子任务文档的修订建议（只写建议，不改原文件）

- `design.md` §0：行号按 §2.5 更新；入口清单补上 UI3 `ColorPicker::SetHover/ButtonInput/Cancel`（§3.6）和快照 `forcedOverflow` 缺口（§3.7）。
- `design.md` §1：用 §3.5 的 API 替换草案（两种形态 + `HoverLeave` + 64 位请求字 + 计划/提交）；模块落点写为 `UI3.Interaction.cppm`（核心）和 `:Button`（适配）。
- `design.md` §2：状态语义改为“每控件最后一条操作”（§3.3）；明确离开方式由交互侧在 `Leave(mode)` 时写入；按下续接 = `Leave(PressContinue)` + `Press(true)`。
- `design.md` §3：写明插入点（§3.1）和 §3.2 的差异表；写入 D1 的裁定结果。
- `design.md` §4：桌面等价验证改为同次运行的 O/N 双序列逐帧比较（§3.9）；白板用例按 §3.11。
- `prd.md` B-R4：改为“`renderOnce` 以序号、`sustain` 以电平进入快照；B 并入宿主现有 `active`，转成 `SurfaceDemandInputs` 由 C 完成”（§3.8）。
- `prd.md` 验收“检索”：排除 `Bar.ContentInstance.cpp`（F）和 `Bar.MultiTarget.Test.cpp`（基准测试侧 `appliedFeedback`，435–439，可选迁移）；保留 `QueueInteractionVisualFeedback`，但它只剩悬停提示来源一个用途。
- `implement.md`：
  - B1 加入 `ui3_gesture_tests.cpp` 的单测项（§6）。
  - B2 注明构造提示、形状编辑器用 `Prepare/Commit` 保持循环内顺序，状态指示器条目消失时 `Reset`。
  - B3 加入 `Interaction.cpp:5941` 改读请求位，以及取色器内部改造。
  - B4 加入 `forcedOverflow`。
  - 门禁追加 `--ui3-input-worker-test`。

## 6. 测试与门禁清单

自检参数均已在 `Inkeys/IdtMain.cpp` 逐字核实存在：`--ui3-attribute-dirty-test`（2255）、`--ui3-host-offscreen-test`（2248）、`--page-control-hidden-test`（2497）、`--ui3-input-worker-test`、`--ui3-shape-editor-test`、`--ui3-geometry-attribute-test`、`--bar-eraser-offscreen-test`、`--ui3-golden-dump`。

| 类别 | 内容 | 位置/入口 |
| --- | --- | --- |
| headless 单测（新增） | `HoverPressRequest`：Enter/Leave/Press 的打包与原子读取；序号进程级单调；复制即快照 | `InkeysHeadlessTests/ui3_gesture_tests.cpp`，并入 `RunUi3GestureTests`（176），`--no-window` |
| 同上 | `HoverPressReconciler`：进入、离开（三种方式）、同帧离开再进入（只 Enter）、淡出后立即离开（执行 Immediate）、进入后离开（执行 Leave）、按下切换、`Forget` 后重放 | 用记录操作的假 `Ops`，逐条与“旧队列每身份最后一条”模型对照（测试内实现一个合并队列作为参照） |
| 同上 | `HoverTargetReconciler`：切换、隐藏（`Hoverable=false` 时每帧离开、恢复后不补进入）、`Prepare/Commit` 与 `Reconcile` 等价、`ReconcilePress` 的 `PressBegin` 顺序 | 同上 |
| 产品自检（改） | `--ui3-attribute-dirty-test`：悬停步骤改用请求入口；新增 `hover.equivalence` O/N 逐帧比较 | `Bar.AttributeDirty.Test.cpp` |
| 产品自检（新增） | `--ui3-host-offscreen-test`：`CheckHostedHoverFeedback`（§3.11） | `Bar.Host.Test.cpp`，在 5054 后注册 |
| 产品自检（改） | `--ui3-input-worker-test`：2772 的 `pressed(i)` 改为读 `hoverPressRequest.Read().pressed` | `Bar.Interaction.cpp:2772` |
| 产品自检（改） | `--ui3-shape-editor-test`：取色器悬停断言插入 `Advance` | `Bar.ShapeEditor.cpp:2920–2937` |
| 回归 | `--page-control-hidden-test`（`Scene`）、`--ui3-geometry-attribute-test`、`--bar-eraser-offscreen-test`、`--ui3-shape-editor-test`（7 处） | 现有 |
| 门禁 | A 门禁 + `--ui3-attribute-dirty-test,--page-control-hidden-test,--ui3-shape-editor-test,--ui3-geometry-attribute-test,--bar-eraser-offscreen-test,--ui3-input-worker-test` + headless `--no-window` | 父 `research/tooling.md` §4 |
| 变异（每项须被抓到） | ① 对账不调用 Leave；② `PressContinue` 被当作 `Immediate`（不保留视觉）；③ 同序号判定错误，同帧离开再进入不重放；④ 白板快照漏一个独立目标；⑤ 漏 `forcedOverflow` 列表；⑥ `Hoverable` 门控失效 | ①–③、⑥ 只需构建 headless（沿用 `mutate_a.py` 模板，约 2.6 分钟/项）；④⑤ 需要全量构建并跑 `--ui3-host-offscreen-test`（约 150 秒/项），可选跑 `--ui3-attribute-dirty-test` |
| 检索验收 | 非测试、非 `Bar.ContentInstance.cpp` 的代码中：无 `appliedHover_`；`Start/StopButtonHoverVisual` 只出现在 UI3 适配和对账 `Ops` 内；无 `feedback` lambda；`QueueInteractionVisualFeedback` 只剩 `PublishBarHoverHintSource` 一个调用者 | `grep` 清单写入实施记录 |

开窗自检提醒：本清单中没有开窗自检。白板窗口观感（`--draw3-whiteboard-window-test` 中的悬停淡出探针，`Draw3.WhiteboardControlsHost.cpp:515–524`）留到 A+B+C 合并实机时跑；跑之前要先征得用户同意。

## 复核更正（2026-12-07）

本文已经 Codex 与 Claude 对抗式两路复核。统一合同、更正与待裁定事项以父任务 `12-06-ui3-hosted-surface-parity/research/prestart-review.md` 为准（本文对应 §5 中“b0”一条）；与之冲突处以该文件为准。
