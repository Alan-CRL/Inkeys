# 调查结论：白板底部控件（宿主主栏）脏区与桌面不一致

日期：2026-12-06。基线 HEAD `ff6bd0a4`（A–C 已提交，D 先行提交 `b518b8df`，D 仍 in_progress）。

## 0. 用户现象

1. 白板底部控件在“没有变化”时更新整个区域；例如鼠标在青色高亮按钮（当前工具按钮）里移动时反而整块。
2. 属性面板（颜色、粗细、笔类型等按钮）每个部分的脏区不生效，悬停时整块；桌面主栏是按部分局部的。

## 1. 实验（离屏宿主，临时埋点，已还原）

- 方法：在 `Bar.RenderLoop.cpp` 宿主分支（`RenderExternal` hosted，约 7651–7675）临时记录每帧的需求来源与解析结果；在 `Bar.Host.Test.cpp` 加临时场景（`INKEYS_EXP_HOSTED_DIRTY=1` 时只跑实验），白板策略 owner、1920×1080 客户区、每帧整块绘制并读回像素。补丁与原始日志：`%TEMP%\inkeys-codex\texture\exp-hosted-dirty.patch`、`exp-hosted-dirty-result.log`（补丁已复制到本目录 `exp-hosted-dirty.patch`）。源码已 `git restore` 并重新构建（Debug ARM64，exit 0）。
- 结果（主栏块 628×103，面板打开后 698×298）：

| 场景 | 结果 |
| --- | --- |
| 静止后重发**内容完全相同**的交互快照，无鼠标 | 4/4 帧 `full=1`：`upd=1 anim=0 light=0 pendBefore=0` → 未分类整块 |
| 同上但不重发快照 | 0 帧光栅（正确） |
| 主栏普通按钮悬停 | 局部（如 `81,6,172,97`），像素变化约 4.8k |
| 当前工具按钮（Select，青色）悬停 | 像素变化 0（选中按钮不显示悬停）——这时只剩快照重发，最容易落入整块 |
| 属性面板打开后重发相同快照 | 3/3 帧整块（698×292） |
| 属性面板色块 / 软笔 / 中粗细悬停 Showing | 首帧整块，之后无任何帧；`anim=0`、登记表无损伤；**读回像素变化 0**（悬停底色根本没画出来） |
| 属性面板色块按下 | 局部 `76,151,127,202`（按压缩放由渲染侧推进，正常） |

## 2. 根因

### R1：宿主路径把“收到新快照”当成重画需求，并按“未登记即整块”兜底

- 交互 worker 每消化一批输入（含每次鼠标移动）就重发快照（`Bar.Interaction.cpp` 约 9429–9444：`inputChanged = n && ...` → `PublishExternalRenderSnapshot`）。
- 宿主 `RenderExternal`：`updated = applied_ != inputs`，`active = updated || sceneChanged || replaced || animated || lightChanged || fontPending`（约 7597），然后 `active && !tracker.HasPendingDamage()` → `unclassifiedDamagePending` → `ForceFullDamage`（约 7664–7667）。
- 桌面没有这一条：桌面需求只来自推进（动画、登记表）、光照、`renderOnceFlag`、`sustainFlag`，登记表确认“推进但像素未变”时只保活（`PrepareLightingAndDemand` 约 6432–6446，`CalculateDirtyAndDrawPresent` 的 `registryOnlyNoDamage`／`keepAliveEligible` 约 9962–9980）。
- 鼠标在普通按钮内移动时，悬停淡出动画每帧都登记损伤，掩盖了问题；在当前工具按钮里没有悬停动画，快照重发的那一批就整块——与“青色按钮里反而整块”吻合。

### R2：属性面板等“独立悬停”的视觉反馈没有桥接到渲染图

- 桌面：worker 的 `StartHover/StopHover`（`Bar.Interaction.cpp` 约 5071–5122）通过 `QueueInteractionVisualFeedback` 在渲染线程对**同一棵**图做 `StartButtonHoverVisual`（pct/fill 动画），登记表按成员得出局部损伤。
- 宿主（routed）：`QueueInteractionVisualFeedback` 直接在 worker 自己的交互树上执行（约 2160–2164），渲染侧是另一棵图（`externalGraph_`），快照只带悬停**阶段**枚举（`BarExternalSnapshot::hoverMembers`、`swatches`、`info`、`toneHover`、`closeHover`），`ApplyExternalFeedback` 只抄阶段值。渲染图里 pct 从未起动画，`UpdateButtonHoverVisual` 见到 Showing 且 pct 静止就转 Fading（`UI3.Button.cpp` 约 123–133），什么都不画。
- 只有主栏/More 按钮在 `RenderExternal` 的 `feedback` lambda（约 7454–7476）里补了“阶段变化 → `StartButtonHoverVisual`/`StopButtonHoverVisual`”，所以主栏按钮局部正常、属性面板不正常。B 的实施记录已提到“属性面板按钮的悬停转发方式不同，未改”。
- 结果：属性面板悬停在白板里只靠 R1 的整块兜底重画（且画出来的像素与之前相同），所以看到的是整块红框；修了 R1 而不修 R2，悬停会彻底不刷新。

### R3（结构性）：主栏帧管线没有封装，宿主各写一份

- 桌面帧：`RenderFrame` → `SubmitTargetsAndLayout` → `AdvanceAnimationsAndDeriveLayout`（含登记表 `PrepareBarPanelVisuals`）→ `PrepareLightingAndDemand`（需求分类）→ `CalculateDirtyAndDrawPresent`（观察段、损伤解析、ULW 呈现）。需求分类与损伤解析嵌在桌面专用函数里，和 HWND、ULW、吸附、视口映射混在一起。
- 宿主帧：`RenderExternal` 复用了推进、登记表和观察段（B3/B4），但需求分类、保活、`renderOnce`/`sustain`、交互视觉反馈都是另写的简化版本（R1、R2 都出在这里）。
- 其他 UI3 表面（组件页预览 `Bar.ContentInstance.cpp`、`PageControl` 翻页、形状编辑器）也各有一套推进与脏区逻辑。用户目标是“任何地方（含插件）都能启动 UI3，并带完整的动画、脏区、光影、交互”，现状达不到。

## 3. 其他观察（不在本轮问题内，记录）

- `RenderExternal` 每次 `updated` 都对所有主栏按钮调用 `SetButtonPressedVisual`，值相同不产生视觉变化，无害。
- worker 的 `frameSignals.renderOnceFlag`（如悬停浮窗固定，`Bar.Interaction.cpp` 约 6641）在宿主路径没有消费；目前被 R1 的整块兜底掩盖，修 R1 时必须一并转发。
- 实验场景里按钮中心取 `inhX` 得到 0（未解析继承坐标），写正式用例时改用命中点或测量包络。
