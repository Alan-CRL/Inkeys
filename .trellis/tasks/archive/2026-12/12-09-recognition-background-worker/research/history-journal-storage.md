# 研究：撤回登记、画面前像与存储 —— 再识别的事务怎么做

- 日期：2026-12-09。只读核实，未改代码。行号以 `f8959473` 为准。
- `DC` = `Draw3.DrawingController.cpp`；`H` = `Draw3.InkHistory.cpp`；`G` = `Draw3.InkHistoryGpu.cpp`；`S` = `Draw3.PagedInkStore.cpp`。
- 来源：只读探索代理的报告，未逐行复核；实施时以代码为准。

## 结论

再识别可以用现有的基本操作拼出来，不需要新的历史语义：在运行态的候选副本上撤回到原稿，把后来的笔画作为“带条件标记”的新项追加，再把新图形作为普通项追加。之后撤回一次显示全部原稿，再撤回一次少掉后来的那一笔，旧的纠正图形不可达。

## 1. 撤回与重做登记

- 运行态 `CanvasPageRuntimeState`（`Draw3.Environments.cppm:45-70`）：`history`、`operations`、`appendOperationSequences`、`operationCursor`、`operationFloor`、`operationsInitialized`、`rasterState`、按历史项下标排列的 `beforeStates` / `afterStates`、`undoFloor`，以及清空相关的字段。
- 一条登记是 `CanvasOperation{kind, item, before, after, operationSequence}`，只有 `Append` 与 `Replace` 两种。纠正登记为对替换图形的一次普通 `Append`；橡皮是像素橡皮，也是一次普通追加。
- 登记是惰性建立的（`DC:557-612`）：
  - 未初始化时，`RecordDocumentOperation` 只写 `appendOperationSequences[下标]`。
  - 已初始化时，先 `operations.resize(operationCursor)` 截掉重做尾部，再追加，游标移到末尾。
  - `EnsureOperationJournal` 按“每个**活动**项一条 `Append`”重建，游标等于活动项数。
- 用户撤回（`DC:30797` 起）的关键检查：`operations[cursor-1].item == history.LastVisibleItem()`（`DC:30846`）。
- 撤回一次追加（`ApplyAppendUndo`，`DC:2526-2659`）：找热前像；若“被撤回的是普通项且它前面是活动的条件项”（`UndoRevealsConditionalTail`，`DC:2508`），重新显露的原稿所占的瓦片一律走冷路径，用候选历史做权威重建。然后提交历史、`rasterState = beforeStates[下标]`、游标减一。**撤回不改 `InkCanvas`。**
- 重做（`DC:30925` 起）要求 `operations[cursor].item == history.LastRedoItem()`，且 `rasterState == beforeStates[下标]`。
- 没有任何现成操作会改写更早的登记或把多步合成一条。可借鉴的是“先在候选副本上准备好、再整体换入”的写法：`CommitRuntimeShapeEditCpu`（`DC:696`）、`AppendRuntimeConstructedShapeCpu`（`DC:6403`）。

## 2. 历史对象的行为

- `AppendStroke`（`H:1088`）：新项活动且可见；带条件标记时不隐藏任何东西；不带标记时把它前面连续的条件项链隐藏；**总是清空重做栈**。
- `UndoLastVisible`（`H:1144`）：项置为不活动、压入重做栈；若它不带条件标记，重新显示它前面的条件项链。
- 条件项的可见性：活动，并且它后面没有活动的普通项。不活动的项不在前驱链上。
- `ClearLatestConditionalGroup`（`H:1305`）只清标记，不改可见性。`DiscardRedoBranch` 只清重做栈。项永远不会被移除。

对 `o1..o4（条件、隐藏）→ Q → s5` 的副本依次执行：

| 操作 | 结果 |
|---|---|
| 撤回 s5、撤回 Q | o1..o4 活动、带条件标记、可见；Q、s5 不活动，在重做栈里 |
| 追加 s5′，带条件标记 | 重做栈清空，Q 与 s5 从此不可达；s5′ 可见；o1..o4 仍可见 |
| 追加 P，不带标记 | s5′ 与 o1..o4 被隐藏，只显示 P |
| 之后撤回 P | s5′ 与 o1..o4 重新显示 |
| 再撤回 s5′ | 只少掉 s5′，四笔仍在 |

s5′ 必须带条件标记追加。走普通的笔画提交会先固化条件组（`SolidifyLatestConditionalGroup`，`DC:6098`），o1..o4 就变成永久笔迹了。

## 3. 画面前像

- 前像按 128 像素的撤回瓦片截取当前画面，以 `{画布, 项, 栅格键, 前状态, 后状态}` 为键；查找时要求 `后状态 == runtime.rasterState`。
- **没有前像时撤回仍然正确**：全部可见瓦片走冷路径做权威重建，只是慢一些。撤回一次纠正本来就对显露的原稿用这条路。
- 图形编辑与清空的做法是直接 `DiscardHotPreimages()`。

## 4. 画布

- `strokes_` 只追加，撤回的笔画留在原位，下标稳定。可以在更早的笔画被撤回的情况下继续追加。
- `AppendStroke` 拒绝重复的图形编号。Q 的编号永远占着，所以 P 必须用新编号（`BuildCorrectionStroke` 本来就新建 GUID）。
- 必须保持一致的三件事：每笔的条件标记与历史项的标记（`DC:6117`）；`history.Items().size() == beforeStates.size() == afterStates.size()`；历史项的笔画下标指向 `strokes_` 之内。

## 5. 存储

- `publishCurrentPageContent` 只发布界面状态，不保存。`markPresentationMutation`（`DC:24458`）推进页面修订号，使页面变“脏”。
- 逐笔追加（`submitStrokeAppend`，`DC:29618`）要求盘上已确认的修订号等于追加的基准；否则报 `append_base_mismatch`（`S:1116-1129`）。
- **日志里那 9 条 `append_base_mismatch` 的成因**：纠正（以及撤回、重做）推进了修订号却没有写盘；如果空闲整页保存还没来得及排队，下一笔的追加就以“盘上还没有的修订号”为基准，于是不匹配。完成回调会置 `saveRequestedWhileWriting`，随后补一次整页保存。它是自愈的，不丢数据。
- 整页保存（`CaptureCanvasTail`，`DC:1715`）只写可见项。触发时机：空闲恢复保存（`serviceIdleRecoverySave`，`DC:29562`，每个修订号一次）、离开页面或工作区、退出时。
- 冷页驱逐只在页面已确认、干净、无在途写入时进行；重载后所有笔画都是普通项，历史与原稿不复存在。

**要求“按可见项重写该页”的最小做法**：提交新的历史与画布之后调用 `markPresentationMutation()` 与 `publishCurrentPageContent()`，与撤回、重做、纠正相同；**不要**为 s5′ 或 P 调用逐笔追加。

## 6. 由此得出的再识别事务

前提（任一不满足就放弃这次再识别，什么都不改）：

- 不在平移中，没有图形处于编辑焦点，没有活动接触。
- 从末尾可见项沿前驱链往回，依次正好是：后来的各笔（普通笔迹、可见）、旧的纠正图形 Q（可见），Q 前面是它的原稿（活动、带条件标记、隐藏），且与识别线程给出的对应关系逐一相符。
- 涉及的下标都不低于 `undoFloor`。
- 登记已初始化时，`operations` 在游标之前的最后几条正好对应这些项。

步骤（在运行态的候选副本与画布上准备，成功后整体换入）：

1. 候选历史：按从后到前撤回后来的各笔与 Q。
2. 画布：把后来的各笔按落笔顺序各追加一份副本，置条件标记；候选历史对应地带条件标记追加。
3. 画布追加新图形 P（新编号）；候选历史不带标记追加。
4. `beforeStates` / `afterStates` 为新增的每个下标各补一对：第一份副本的前状态取 Q 的前状态（画面内容相同：只有原稿可见）；之后每一项的前状态等于上一项的后状态；后状态取新令牌。
5. 登记：已初始化时把游标回退“撤回的项数”，再依次登记新增各项（登记函数会从游标处截断，旧的 Q 与后来各笔随之消失）；未初始化时只为新下标写序号。
6. 丢弃全部热前像。不为这次操作截取前像，之后的撤回走冷路径。
7. 受影响的瓦片 = 当前历史与候选历史的可见性差异（旧 Q、旧的后来各笔）并上 P 的合成瓦片；用候选历史做**一次**合成重建。
8. 成功：换入候选历史与各状态，`rasterState` 取 P 的后状态；`markPresentationMutation()`、`publishCurrentPageContent()`；不提交逐笔追加。
9. 失败：用原历史对同一批瓦片重建；画布按相反顺序 `RollbackLastStroke` 掉 P 与各副本；候选丢弃；必要时请求权威恢复（现有做法）。

之后的行为由现有机制给出，不需要新代码：

- 撤回 P：登记目标等于末尾可见项；P 是普通项且前面是活动的条件项，走“显露条件尾部”的冷路径。
- 再撤回一次：撤的是带条件标记的副本，只隐藏它自己。
- 重做：沿用现有的重做路径。

推广到“若干个由原稿代表的项与若干笔新笔画交错”（将来的直线）：撤回到最早涉及的那个代表项之前，把之后的全部原稿按落笔顺序重新追加为带条件标记的副本，再追加新图形。

## 7. 没有核实、实施时要看的

- `beforeStates` / `afterStates` 的令牌在这种取法下，重做检查 `CanRedoFromRasterState` 是否对每一步都成立。
- 候选事务期间 `tileReadiness`、`historyGpuCache` 的其它缓存（合成缓存键）是否要一并失效。
- 桌面批注与放映场景的页面是否与白板走同一套 `markPresentationMutation`（报告说是，三种各有修订号）。
