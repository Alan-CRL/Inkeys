# 交接：第3步纹理尺寸任务树（父任务 + A、B、C、D）

更新：2026-12-05（A 已完成、实机基本通过并提交 `df7ed5dc`；下一步开始 B，开始前会压缩对话）。接手时先读本文件，再按第 5 节“开工步骤”走。

## 1. 用户原始诉求

截图（2880×1800，200%）中开调试框观察到：
1. 白板控件（主栏）蓝框右侧一大段多余间隙；
2. 光标右下方远大于光标的间隙，固定大小的光标纹理也大得多（截图里面积擦小触点的圆光标，蓝框约 512×512）；
3. 笔速橡皮纹理偏大，变大后再变小不恢复；
4. 形状编辑层纹理像有最大尺寸限制，还会出现多个纹理；
5. 想知道大纹理会不会造成大脏区、影响性能。

用户要求：一次性解决 A–D 四个子任务；开工前会压缩对话，所以**一切上下文以 trellis 文件为准**。

## 2. 任务树与顺序

| 任务 | 目录 | 内容 | 顺序 |
| --- | --- | --- | --- |
| 父 | `12-04-step3-layer-texture-size`（父为第3步 `12-02-midterm-step3-whiteboard-window`） | 需求总表 U1–U10、R1–R11、任务地图、跨子任务验收；`research/findings.md`（§0–§13 全部调查）、`research/tooling.md`（命令） | 不作为实现目标 |
| A | `12-04-texture-a-capacity-reuse` | 容量策略（Fit／Dynamic／Viewport，UI3）、主栏包络抽到 UI3 并让白板宿主共用、橡皮层容量脱钩烘焙档、形状编辑单块、备用纹理轮换、对齐临时纹理复用、末帧不多提交 | 1 |
| B | `12-04-texture-b-partial-redraw` | 局部重画（两帧损伤并集）、UI3 表面损伤契约与帧损伤解析、主栏观察段拆分给宿主复用、光照损伤统一、三个光照域与主光规则、调试框收口 | 2（依赖 A 的备用纹理） |
| C | `12-04-texture-c-draw-object-cache` | 普通纹理位图随所有者保存（后备缓冲位图在 `ResizeBuffers` 前释放）、DComp 图集缓存先验证再启用、手动块单位图、光标 RTV、状态指示器与调试画刷缓存、`ClearState` 先测量 | 3 |
| D | `12-04-texture-d-ui3-animation` | 7 种包络算法统一、预览相机改用统一包络、面板动效与换边计划入 UI3、活动状态按标签累计、到期唤醒与 settle 统一 | 4 |

每个子任务都有 `prd.md`、`design.md`、`implement.md`、`implement.jsonl`、`check.jsonl`。**严格按 A → B → C → D 执行与合入**（规划审核：B 与 C 都改层位图与调试绘制，C 与 D 都动状态指示器，D 与 B 都改 `Bar.RenderLoop.cpp`），同一工作区不并行写。

## 3. 用户裁定摘要（权威见父任务 prd）

- U1 固定光标与白板控件：与桌面主栏蓝框一样贴合内容、动态调整。
- U2 形状编辑与动态光标：不够才扩（1.25 倍余量、小取整步长），休眠或某边小于一半时收。
- U3 形状编辑单块；U4 对齐临时纹理要处理；不再按 2 的幂取整。
- U5 橡皮精灵纹理（渲染器缓存）不改；U6 预备批次每次新建纹理要处理。
- U7 主栏包络与容量策略抽到 UI3，桌面与白板共用一份；预览相机之后复用（落在 D2）。
- U8 四项只记录，**第三步收尾时提醒用户再评估**：手动合成 `cleanCanvas` 整屏副本；白板最小化不释放交换链与尺寸资源；形状编辑每次选中冷启动；尺寸变化丢弃控件设备资源与 `RebindRenderer` 双分配。
- U9 局部重画顺带把能力收口到 UI3；动画部分另开 D。
- U10 三个独立光照域（桌面、白板、组件页预览）。主光：桌面不变；白板与预览落在当前选中工具按钮。点光：各自跟随表面内鼠标。笔色光不变。

## 4. 已确认事项与中途确认点

1. **分工（2026-12-04 用户确认）**：**Claude 写实现、修复与自审；Codex 只做独立审查**——`gpt-6.2-sol`、high、`service_tier=default`、`--sandbox read-only`。**Astra 不可用。** fast 未说明可用，按不可用处理。构建、测试、变异验证都由 Claude 做（Codex 沙箱通常不能起进程）。每个子任务收尾：Claude 逐行读 diff → Codex 只读审查 → Claude 修复。
2. **主光不需要回退规则（2026-12-04 用户裁定）**：画笔、橡皮、选择、形状、穿透是官方固定按钮，只能在所属固定段内调整顺序，不能挪进 More 或移出主栏（`Bar.LayoutModel.cppm` 约 190–194），当前工具总有一个亮着。
3. 实现中途的确认点：~~A6 一级还是两级延迟~~（已定一级，2026-12-05 已告知用户并实机）、C2b DComp 图集缓存是否启用、D4 包络数值差异表（含状态指示器 `1.12`）、D6 活动清单差异表、C6 `ClearState` 计时结论。

## 5. 开工步骤（B，2026-12-05 起）

1. 读本文件、父任务 `prd.md`、`research/findings.md`（§11–§13）、`research/tooling.md`（含末尾“A 阶段新增的脚本与踩坑”）。
2. 读 B 的 `prd.md` → `design.md`（**先读 §0“A 落地后的实际接口”**）→ `implement.md`。A 的实施细节与偏离见 A 的 `implement.md`“实施记录／独立审查／实机验收”。
3. `python ./.trellis/scripts/task.py start .trellis/tasks/12-04-texture-b-partial-redraw`（A 保持 in_progress 待整棵树收尾时一起归档，C、D 保持 planning）。
4. B0：A 提交后的树（HEAD `df7ed5dc` 之后的 trellis 记录提交）构建 + B 门禁（tooling.md）基线，存快照 `texture-b-base`；核实白板主栏现有主光落点，结论写 B 的 `research/`。
5. 按 B 的 `implement.md` 逐步执行；每步构建、门禁、存快照；B6 变异按 tooling.md 的 `mutate.py` 加条目。
6. B 完成：Claude 逐行读 diff → Codex 只读审查（`run-codex-review.sh`，简报照 `review-a-brief.md`）→ 修复 → 用户实机（白板主栏与翻页红／绿框与桌面一致、无残影、三处光源）→ 用户授权后提交。然后 C、D。
7. 全部完成后在合并树上跑全量门禁（Debug + Release），请用户实机确认，然后按 trellis 收尾（规范更新、归档 A–D 与父任务；提交需用户授权）。

## 6. 当前状态

- **A 完成（2026-12-05）**：代码与规范提交 `df7ed5dc`（feat(draw3): fit upper layer textures to content and reuse them across batches）。Codex 审查 3 阻塞 4 重要已处理；6 个变异全部被抓到；Debug 门禁、headless、Release 构建通过；开窗自检未跑（用户实机替代）。
- **A 实机（用户 2026-12-05）**：效果正确、基本通过。两点裁定：①形状编辑层近乎静止时纹理由大变小（末帧收回贴合），**先不改**（备选“休眠满 300–500 ms 再收”留作以后）；②白板控件红框恒为整块、没有绿框，**交给 B**。
- A6 结论已告知用户：一级轮换（未做两级延迟）；用户实机反馈效果正确，未专门报告闪旧帧问题，B 实机时可顺带留意。
- trellis：A 为 in_progress（不归档，等整棵树收尾）；B、C、D 为 planning；会话当前任务指针为 A，B 开工时 `task.py start` B。
- **B 已提交（2026-12-05）**：B0–B8 与 B10 规范已实现，细节、偏离、变异与已知局限见 B 的 `implement.md`“实施记录”。快照 `texture-b-base`／`texture-b-b1b3-unbuilt`／`texture-b-b6`（`snapshots.txt`）。已完成：全量 B 门禁、Codex 两轮审查（`review-b-report.md`、`review-b-fix-report.md`）及全部修复、Release 构建（快照 `texture-b-fix2`）。实机反馈的白板主栏悬停离开慢淡（宿主跟随快照的旧问题）已修。用户实机通过并授权提交（2026-12-05）；白板开窗自检由实机替代；4 项设计偏离未另行裁定，按现状提交。下一步：C（B 任务与 A 一样暂不归档）。会话任务指针已切到 B（A 仍 in_progress）。
- **C 已提交（2026-12-05）**：C1–C8 已实现，细节、偏离与审查见 C 的 `implement.md`“实施记录”。中途确认点结论：C2b DComp 图集缓存**不启用**（文档禁止缓存 `BeginDraw` 表面，`research/atlas-cache.md`）；C6 `ClearState` **不改**（Release 自检中位数 2.9–11.7 µs，`research/clearstate-timing.md`）。已完成：C 门禁、8/8 变异、Codex 只读审查（“修复后交付”，无阻塞，6 条已处理）、Release 构建、最终 Debug 门禁（快照 `texture-c-final`）。用户实机通过并授权提交（2026-12-05）。下一步：D（C 与 A、B 一样暂不归档）；D 开工时 `task.py start` D。
- **D 进行中（2026-12-05，未提交）**：已 `task.py start` D（A、B、C 仍 in_progress 待整棵树收尾）。用户裁定：D4 包络等值迁移（`×1.06`、`1.12` 保留）、D6 活动累计原样复刻并删除 `geometryAttributeTimeline`（见 D 的 `implement.md`“用户裁定”）。D1–D4、D6、D7（设备丢失去重）已实现，细节与偏离见 D 的 `implement.md`“实施记录”；调研 `research/envelope-diff.md`、`research/activity-lists.md`。D 门禁三个阶段均通过；规范已同步。已完成：变异 6/7 抓到 + 1 个等价、Codex 审查（“修复后交付”，4 条已处理）、最终门禁与 Release（快照 `texture-d-final`）。2026-12-06 用户实机仍有问题，授权先提交（D 保持 in_progress，继续修复）。待办：修复实机问题、再次实机（面板开合、换边、状态指示器、组件页预览相机）、授权后提交；主题明暗权重过渡对象待用户决定。之后整棵树收尾（全量门禁、§11.3 四项提醒、归档）。
- 未提交：无代码改动；本次交接与任务树文件随“chore(task)”提交一并入库。
- 工作目录 `%TEMP%\inkeys-codex\texture\`：`build.ps1`、`selftest.ps1`、`headless.ps1`、`gate.ps1`、`run-codex.sh`、`run-codex-review.sh`、`00-common.md`（规划审核）、`00-review.md`（代码审查）、`review-a-brief.md`、`mutate.py`、`run-mutations.sh`、`verify_move.py`、`withdrawal_dbg.py`、`snapshots.txt`。丢失时按 `research/tooling.md` 重建。

## 7. 规划审核（Codex）

- 2026-12-04，`gpt-6.2-sol` high、`service_tier=default`、只读，约 15 分钟，exit 0，工作区无改动。结论“修改后开工”：5 条阻塞、5 条重要、1 条建议。报告原文 `research/review-plan-codex.md`；采纳情况 `research/findings.md` §14（全部采纳，三条阻塞已由主 Agent 核实代码）。
- 对实现影响最大的四点（开工时务必先读对应 design 小节）：
  1. A §6：备用纹理**受理后**才交换所有权；先写“延迟消费、拒收、画布交错”读回用例，再决定一级还是两级延迟。
  2. A §8：去掉末帧算变化的同时，必须加“无像素变化的休眠推进”，否则层持续唤醒、容量不收。
  3. B §2：局部更新按纹理已绘修订合并损伤历史，历史不完整整块重画；绘制回调收到实际请求区。
  4. B §4：控件批次的准入信号、光栅判定、三种收尾（光栅结束／无像素变化／真正受理）拆开接线。
- 实现完成后的独立审查同样用 Codex 只读（简报写“作者声称的修复”让其逐项判定，效率高）。

## 8. 注意事项（踩过的坑）

- 源文件 UTF-8 BOM + CRLF；含中文的文件用 Edit 改；Bash heredoc 会吃反斜杠；`perl -CSD` 内嵌中文会乱码。
- 构建 `LNK1000` 删 `.ilk` 重跑（脚本已处理）；不要与 Codex 并发构建。
- MSVC 模块 ICE（C1001）：模块接口内联函数里对“带隐藏友元 `= default ==` 的类型”用 `!=` 会在导入方崩；改逐字段比较。
- 开窗自检会抢前台，成批运行前先问用户；锁屏时假失败。
- 窗口合同 `--window-contract-only` 有 5 条已登记的环境相关失败（第3步父任务 prd），不是回归。
- 自检通过不等于外观正确：白板窗口自检输出的 PNG 要逐张看。
- 每阶段做变异验证；变异没被抓到就补断言；新增探针断言连跑 5–10 次查不稳定。
- 第3步的集成待验项（Win7、WARP、兆芯、ULW、x64 等）仍在第3步父任务里，最终集成时提醒用户。
