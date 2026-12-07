# 交接：UI3 表面统一帧管线任务树（父任务 + A–F）

更新：2026-12-07。状态：**A 已提交**（代码 `d4ac80fa`，任务记录见其后的 `chore(task)` 提交），A 保持 in_progress、不归档（等 A+B+C 合并实机）；**下一个是 B**。后续子任务交由其他 agent 实现。

接手阅读顺序：本文件 → 父 `prd.md`（需求总表与用户裁定）→ 规范 `.trellis/spec/native-desktop/ui3-layers.md` §7、§7.1 → 父 `research/tooling.md`（构建、门禁、变异、Codex 复审的完整命令）→ 当前子任务的 `prd.md`、`design.md`、`implement.md`。

## 1. 用户原始诉求

白板底部控件脏区不对：①没有变化时更新整个区域（鼠标在青色高亮的当前工具按钮里移动反而整块）；②属性面板颜色、粗细、笔类型等按钮脏区整块，与桌面主栏不一致。用户要求以后在任何地方（包括插件）都能启动 UI3，并带完整封装的动画、脏区、光影和交互。

## 2. 已确认的事实（证据在 research/）

- R1：白板宿主把“收到新交互快照”算出帧需求，有需求无登记就整块；交互线程每次鼠标移动都重发快照。离屏实验：相同快照重发 4/4 帧整块。（C 修）
- R2：routed 模式下交互线程的悬停动画只作用于交互树，快照只带阶段；属性面板等悬停在白板渲染图里根本不画。只有主栏/More 按钮有桥。完整架构分析见 `research/q1-interaction-architecture.md`。（B 修）
- R3：UI3 原先只有零件，没有表面帧管线。**A 已补上**（`UI3.SurfaceFrame.cppm`），桌面主栏已迁入；其余表面在 C–F 迁入。
- 实验补丁（B、C 正式用例的底稿）：`research/exp-hosted-dirty.patch`（只作参考，不要整体应用；按钮坐标用命中点，`inhX` 会得到 0）。

## 3. 用户裁定（权威，不得推翻）

1. 修复并封装帧管线，**一次全部迁入**六个表面（A–F），严格串行。
2. **禁止自写简化实现**：任何表面只能用 UI3 封装，不得复制一份简化逻辑（规范 `ui3-layers.md` §7、`guides/code-reuse-thinking-guide.md`）。
3. Q1–Q4 全部已答（2026-12-07）：

| 编号 | 裁定 | 影响 |
| --- | --- | --- |
| Q1 | 方案 S 状态对账：交互线程仍是变化的唯一来源，发出“状态变化”（谁悬停、谁按下）；UI3 负责送达，由对账对象在**当前渲染树**上调用现有 `Start/Stop/SetPressed` 视觉函数。桌面也改，必须同帧生效、逐帧读回一致。研究：`research/q1-interaction-architecture.md` | B |
| Q2 | 白板不显示状态指示器。指示器只附着在主按钮上；出现状态但主按钮不存在时（全屏白板）保留，等主按钮出现再出现。C 开工时核实现状是否已如此，用呈现策略声明，不写 `!externalGraph_` 分支 | C |
| Q3 | 需要。形状编辑器直接使用 UI3 封装（帧管线、登记表、光照、交互对账），只是渲染目标是 Draw3 的纹理 | E |
| Q4 | 每个子任务完成后由 Codex 做全局独立复审：`gpt-6.2-sol`、`model_reasoning_effort=high`、`service_tier=default`、只读。**Astra 与 fast 都不可用** | 全部 |

## 4. 任务树与状态

| 顺序 | 目录 | 内容 | 状态 |
| --- | --- | --- | --- |
| 父 | `12-06-ui3-hosted-surface-parity`（父为第3步 `12-02-midterm-step3-whiteboard-window`） | 需求总表、架构、集成与收尾 | in_progress |
| 1 | `12-06-surface-a-pipeline-core` | UI3 `SurfaceFrame` 管线、`AdvanceSurfaceLighting`、调试覆盖层；桌面主栏等价迁入；最小离屏宿主示例 | **已提交** `d4ac80fa`，待合并实机 |
| 2 | `12-06-surface-b-visual-feedback` | UI3 悬停/按压对账对象；旧模式控件全部迁移；快照只带状态与出帧信号 | **下一个**（planning） |
| 3 | `12-06-surface-c-whiteboard-bar` | 白板主栏迁入（修 U1、U2）；删外部帧测试分支；Draw3 独立准入与修订确认链 → **A+B+C 合并实机** | planning |
| 4 | `12-06-surface-d-pagers` | PPT 翻页窗口与白板翻页迁入 | planning |
| 5 | `12-06-surface-e-shape-editor` | 形状编辑器登记表 + 迁入 | planning |
| 6 | `12-06-surface-f-preview` | 组件页预览迁入 | planning |

纹理任务树 A–D 仍为 in_progress（D 有实机问题），本树不改它们的状态。

## 5. A 交付了什么（后续子任务必须用它，不得另写）

- `Inkeys/Inkeys/UI/UI3/UI3.SurfaceFrame.cppm`：
  - `SurfacePresentDecision`：出帧需求与提交结果规则（`BarPresentDecision` 只做失败类别转换）。
  - `SurfaceFramePipeline`：需求分类 `Classify`、未分类整块 `RequireFull`、保活、字号需求 `ObserveFont`、光照键 `MarkLighting`、开帧 `BeginDamage`、业务损伤 `ResolveBusiness`、刷新范围 `ResolvePresent`、调试覆盖层 `ResolveDebugPresent`、受理 `Accept`／`Reject`／`Retain`。
  - `SurfacePresenterCaps`（目前只有 `keepAlivePixel`，ULW 为真）、`SurfaceFullRequest`（两个开关只为桌面既有调用点等价，新宿主用默认值）。
- `UI3.Renderer`：`AdvanceSurfaceLighting`（唯一光照阶段）。
- 每帧调用顺序与事务合同：`ui3-layers.md` §7.1。要点：同步单计划；`BeginDamage` 打开计划窗口并记下开帧时的整块状态，两段解析只看它；开帧后的 `RequireFull` 留到下一帧并持续要求出帧；成功时**先 `CompleteAttempt(成功)` 再 `Accept`**；登记表候选在开帧时绑定，被淘汰则受理整体失败；受理失败自己保留整块并要求重画。
- 参照实现：桌面 `Bar.RenderLoop.cpp`；最小示例：`Bar.Host.Test.cpp` 的 `CheckMinimalUi3Surface`（只用 UI3 公开接口与 RenderPipeline 设备入口）。
- 测试：`InkeysHeadlessTests/present_decision_tests.cpp` 的 `TestSurfaceDemandClassification`（`surface:` 前缀）；变异 32 项，除等价变异 `a-debug-refresh` 外全部被抓到。
- 记录：A 的 `implement.md`（六轮 Codex 复核的问题与修法）、`research/a0-field-ownership.md`。

### A 明确留给后续的事项

- **C**：白板宿主 `CompleteExternal` 仍直接 `dirtyRegionTracker.CommitPresented()` + 登记表 `Commit` + `surface.ClearFull()`，宿主分支里 `RequireFull(0, {false,false})` 与自写分类也还在——C 改走管线后删除。
- **C**：Draw3 光栅与受理分离（多份在途计划、延迟回执）超出 §7.1 同步合同，由 C 扩展合同（C-R4）。
- **D**：PageControl 只迁了调试框状态，帧管线留给 D。

## 6. 下一步：开工 B

1. `python ./.trellis/scripts/task.py start .trellis/tasks/12-06-surface-b-visual-feedback`。
2. 读 B 的 `prd.md`、`design.md`、`implement.md`。**B–F 设计里的行号基于 A 之前的 HEAD `ff6bd0a4`**，A 改了 `Bar.RenderLoop.cpp`（净减 126 行，越靠后偏移越大），请按函数名或注释重新定位。
3. B0 清单写 `research/b0-feedback-inventory.md`；按 `implement.md` 的 B0–B7 推进。B 的方案已按 Q1 = 方案 S 写好，对账对象的具体形态由 B0 清单定稿。
4. 重建工作目录 `%TEMP%\inkeys-codex\surface\`（若已被清理，按 `research/tooling.md` 重建），`00-review.md` 的基线提交改为 B 开工时的 HEAD。

## 7. 每个子任务的流程

1. 开工先做设计第 0 节“开工先核实”，有疑义先问用户。
2. 实现中各阶段存树快照（回滚点见各 `implement.md`）。
3. 门禁全绿（A 门禁 + 子任务追加项）→ 变异（每个关键分支一项，被抓到才算覆盖）→ 实现者逐行通读自己的 diff。
4. Codex 全局独立复审（Q4 设置，只读）；逐条对照代码核实后修复，修复后再复审，直到“可以交付”。
5. Debug 全量门禁 + Release 构建。
6. **请用户授权提交**（未授权不提交）。提交分两次：代码 + 规范一次（`refactor(ui3): …` 一类，正文列要点）；任务记录一次（`chore(task): record …`）。不 push；提交信息不得含任何 AI 署名（Co-Authored-By、Generated with 等）；提交带 SSH 签名，签名失败时停下报告，不得绕过。
7. 更新本文件第 4 节状态。

## 8. 实机

- C 完成后 A+B+C 合并实机：桌面主栏行为与像素不变；白板底部控件红/绿框与桌面一致（U1、U2 消失）；悬停观感不变。实机前提醒用户，且不能在用户用机时擅自跑开窗自检。
- D、E、F 各自实机（见各 `prd.md`）。全部通过后父任务收尾归档。

## 9. 约束与注意事项

- 用户沟通用简体中文；最小修改，不顺手重构；不覆盖或清理用户工作区。
- 源文件 UTF-8 BOM + CRLF；含中文用 Edit；Git Bash `sed -i` 与 heredoc 会破坏 CRLF 和反斜杠（见 `research/tooling.md` §8）。
- 构建中不要改源码；自检运行中不要构建；变异运行中不要启动 Codex；`LNK1000` 删 `.ilk` 重跑。
- 开窗自检会抢前台，成批运行前先问用户；离屏宿主自检把 `results.log` 写到当前目录的 `Build/ui3-host`。
- `Bar.RenderLoop.cpp` 约 1.1 万行：不要让子代理通读，用定向检索或给出行号范围（审计子代理曾因此卡死超时）。
- 自检通过不等于外观正确：白板窗口与预览输出要抓图看。
- 桌面等价是硬要求（父 prd R5）：迁入是等价搬移，若必须变化，先列差异请用户裁定。
