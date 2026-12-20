# Research: 箭头纠正的落地机制（代码事实）

- **Query**: 为“箭头纠正”（上一项可见直线/虚线 + 新画的 “>” 头部 → 预设箭头，一次撤回恢复全部原稿）收集落地、校验、撤回、存储相关的代码事实
- **Scope**: internal（只读，未编译、未运行）
- **Date**: 2026-12-11

下文行号以当前工作树（feature/recognition，HEAD 2db0a4fa）为准。
`DC` = `Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp`，
`SR` = `Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeRecognition.cpp`，
`SRm` = `Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeRecognition.cppm`，
`IH` = `Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistory.cpp`。

## Files Found

| File Path | 相关内容 |
|---|---|
| `SRm:333-562` | `RecognitionProposalSegment`、`RecognitionProposalKind`、`RecognitionGroupKind`、`RecognitionProposal`、`RecognitionWindowGroup`、`RecognitionJob`、`RecognitionLanding`、`RecognitionScheduler` 声明 |
| `SR:532-602` | `BuildLineCorrectionStroke`（匿名命名空间）、`RebuildLineReplacement`、`ReadLineShapeEndpoints` |
| `SR:1893-2231` | `RecognizeJob`：允许起点、仲裁顺序、提案分段 |
| `SR:2233-2456` | 调度器：`Restart`/`Reset`/`AcceptRecord`/`NextJob`/`Settle`/`ApplyLanding`/`CollectFollowers` |
| `DC:31023-31240` | `applyShapeCorrection`（普通纠正：原地标条件 + 追加 R） |
| `DC:33456-33513` | `describeLandingGroup`、`snapLineProposal` |
| `DC:33564-33580` | `recognitionCommitBlocker`（开关位按 `IsLineKind()` 选） |
| `DC:33615-33713` | `submitRecognitionRecord` |
| `DC:33715-34068` | `applyRecognitionTransaction`（再识别/延后落地事务） |
| `DC:34070-34317` | `serviceRecognitionProposal`（校验、分流、普通落地） |
| `DC:37599-37607` | 抬笔提交后只对 `StoredInkType::Pen` 调 `submitRecognitionRecord` |
| `DC:6276-6301` | `SolidifyLatestConditionalGroup` |
| `DC:6455-6601` / `6603-6625` | `CommitRuntimeStoredStrokeCpu` / `AppendRuntimeConstructedShapeCpu` |
| `IH:1088-1327` | `CanvasRuntimeHistory::AppendStroke`/`UndoLastVisible`/`RedoLastUndone`/条件可见性/`SetRenderOnlyWhenLatest`/`ClearLatestConditionalGroup` |
| `Draw3.InkDocument.cpp:192-208` | `InkCanvas::AppendStroke`（拒绝重复 ObjectId）、`SetStrokeRenderOnlyWhenLatest` |
| `Inkeys/Inkeys/CV/LineRecognition.cpp:22-40, 429, 877-881, 1254-1300, 1462` | 单笔/多笔直线分档参数与最短长度 |
| `inkStrokeModelerTest/draw3/shape_core.cpp:95-110` | `PresetKind::Arrow` 构造 |
| `inkStrokeModelerTest/draw3/shape_uink_v11.inl:1345-1390, 1453-1497` | v11 Shape 写出带 `renderOnlyWhenLatest` |
| `inkStrokeModelerTest/draw3/uink_draw3_v11.cpp:213-249, 647` | Draw3 快照 → v11 写出、导入时带回 Shape 的标记 |
| `inkStrokeModelerTest/draw3/uink_codec.cpp:2563,2612` / `uink_codec_encode.cpp:1277-1289` | Shape 块 `renderOnlyWhenLatest` 读写 |

## Q1 手绘纠正的杆：[直线/虚线组, 普通笔...] 的再识别事务

### 1.1 提案如何生成（识别线程）

- 允许起点：普通笔任意；组只允许组首且 `job.reRecognition`（`SR:1911-1918`）。
- 闭合图形的起点另算：虚线组及其之前的位置全部禁止（`SR:1922-1928`）；**直线组允许**作为闭合图形后缀起点。
- 线形分支（`SR:1986-2113`）：从末尾向前取同样式普通笔 `runStart`；若紧挨着前面是一个组且组首允许、组内原稿样式与末尾相同，记为 `leading`（`SR:1989-2004`）。
  - 虚线组 → `dashed_extend`（`SR:2053-2063`）；直线组 → `line_extend`（`SR:2076-2089`）。
- 胜出后分段（`SR:2184-2205`）：`begin = count - strokeCount`，逐条入 `sourceOrigins`；普通笔 → `{group=false, items={entry.item}, origins={origin}}` 并把 `entry.item` 放进 `expectedVisibleItems`；组 → 第一次遇到时压一个 `{group=true, representative=found->representative}` 段，`expectedVisibleItems` 放代表项，组内原稿逐条追加到该段的 `items/origins`。
- 因此箭头若作为结果、`strokeCount = count - groupBegin`，现有分段代码会自动给出：`segments = [组段(代表项+原稿), 头笔1, 头笔2…]`，`expectedVisibleItems = [代表项, 头笔1.item, …]`，`HasGroups()` 为真 → 落地走事务。

### 1.2 落地分流（绘制线程）

- `DC:34216` 先 `snapLineProposal`；`DC:34217` `HasGroups() || !followers.empty()` → `applyRecognitionTransaction`，否则走普通纠正（`DC:34234-34316`）。

### 1.3 事务本体 `applyRecognitionTransaction`（`DC:33722-34068`）

前置校验（全部在候选副本前，`DC:33733-33841`）：
- `proposal.result`、`segments` 非空；无图形编辑焦点、无平移（`DC:33736`，否则 `busy`）。
- 从 `LastVisibleItem` 沿 `stepBack` 往回（`DC:33749-33757`：跳过不活动且不在重做栈里的空档，夹着活动项或重做项则失败）。
- 后来各笔与普通段：`ordinary()`（`DC:33758-33763`）要求 活动、可见、非条件、**`inkType == Pen`**、文档侧非条件。
- 组段（`DC:33794-33811`）：代表项必须活动、可见、非条件、**`inkType == Shape`**；随后的原稿必须活动、**不可见**、带条件标记（history 与文档两侧）。`segment.items` 不能为空且与 `origins` 等长（`DC:33785`，否则 `invalid_segment`）。
- `keepFirstGroup = segments.front().group`（`DC:33766`）：第一段是组时，代表项进 `undoStates`，原稿进 `keptOriginals`（不撤回）。
- `undoFloor`（`DC:33817-33818`）、操作登记（`DC:33821-33831`：游标前最后 N 条必须正好是被撤回各项的 `Append`；任一项做过图形编辑留下 `Replace` 即 `journal_mismatch`）、激光交错（`DC:33833-33841`）。

候选构造（`DC:33850-33950`）：
1. 候选历史按 `undoStates` 顺序 `UndoLastVisible`（`DC:33856-33857`）：后来各笔 → 各头笔 → **组的代表项**（直线图形被撤回，进重做栈）。
2. 保留的首组原稿只并入足迹，不动（`DC:33896`），它们仍是条件项，成为新链的底部；其余参与笔用 `appendCopy(source, true)` 带条件标记重新追加（`DC:33872-33887, 33897-33901`）。
3. 追加 R（`proposal.result->replacement`）为非条件项（`DC:33911-33923`）→ `AppendStroke` 中 `SetTrailingConditionalVisibility(prev, false)` 隐藏整条条件链（`IH:1120`），并 `redoItems_.clear()`（`IH:1122`），旧代表项从此不可重做。
4. 后来各笔非条件复制追加（`DC:33927-33934`）。
5. 登记：游标回退 N 再 `RecordRuntimeAppend` 全部新项（`DC:33937-33938`）；来源记录改名（`DC:33944-33947`）。

提交：受影响瓦片合成（`DC:33989-34000`），失败回滚（`DC:34001-34028`）；成功换入画布与运行态（`DC:34031-34045`），然后构造 `RecognitionLanding`：`representative = correctionId`、`describeLandingGroup`、`origins = sourceOrigins`、`reappended`、`restored`，调 `recognitionScheduler.ApplyLanding`（`DC:34047-34060`）。

### 1.4 撤回恢复什么

- 撤回 R：`UndoLastVisible` 对非条件项调 `SetTrailingConditionalVisibility(prev, true)`（`IH:1164-1165`），链 = 头笔副本 → … → 保留的首组原稿（沿 `previousVisibleIndex`，`IH:1229-1242`）。
- 所以一次撤回显示的是**杆的手绘原稿 + 头部各笔**，不会回到“拉直后的直线”（旧代表项已被撤回并因 R 的追加清出重做栈）。这与现有延伸行为一致（注释 `DC:33715-33721`）。之后逐笔撤回原稿。

### 1.5 替换为 Arrow（Compound）能否原样走这条路径

- 事务本身不检查 R 的种类：只复制 `proposal.result->replacement` 并用 `replacementFootprint`（`DC:33860, 33911-33914`）。`applyShapeCorrection` 也只要求 `inkType == Shape && Shape()`（`DC:31042-31044`）。Compound 图形作为单个 `InkStroke` 单个历史项，事务层面无需改动。
- **但以下按 `kind` 分支的位置会受影响**（提案种类若沿用 Line/DashedLine 或新增 Arrow 都要处理）：
  - `snapLineProposal`（`DC:33470`）：`IsLineKind() && hasLineGeometry` 时会调用 `RebuildLineReplacement`（`SR:557-586`），它用 `MakePresetShape({PresetKind::Line, …})` 重建（`SR:569`）——**会把箭头改回直线**。箭头提案不能满足此条件，或须另外跳过。
  - `recognitionCommitBlocker`（`DC:33566-33570`）与作废检查（`DC:34206-34207`）用 `IsLineKind()` 选开关位：非线形种类会被归到 `kShapeCorrectionBit`（形状纠正开关），而 PRD 要求箭头受 `Drawing.LineStraightening` 控制。
  - `RecognitionProposal::IsLineKind()`（`SRm:396-399`）只认 Line/DashedLine。
  - 诊断 `reportRecognitionOutcome`（`DC:33443-33447`）。
  - `RecognizeJob` 设 `value.kind = lineResult ? lineKind : Shape`（`SR:2163`）。
- **组种类记录**：`describeLandingGroup`（`DC:33456-33464`）把 DashedLine→DashedLine、Line→Line、其他→`RecognitionGroupKind::Shape`；`ApplyLanding` 把它写进 `groups_`（`SR:2400`）。现有枚举只有 Shape/Line/DashedLine（`SRm:350-355`）。
  - 若箭头落地记成 `Shape` 组：它会成为闭合图形后缀的合法起点（`SR:1917, 1922-1928` 只排除虚线组），也就是之后几笔可能把箭头组连同新笔一起再识别成闭合图形；它不会被当成 `leading` 去延伸（`SR:2053, 2076` 只看 Line/DashedLine）。
  - 若记成 `Line`/`DashedLine`：`line_extend`/`dashed_extend` 会把它当直线去延伸，替换回直线。
  - 要让箭头组既不进闭合图形后缀、也不被延伸，需要新的 `RecognitionGroupKind`（例如 Arrow）并在 `SR:1922-1928` 的排除条件里加上它；`RecognitionWindowGroup` 的 `lineStart/lineEnd/lineWidth` 可以照样记杆的两端。
- 相邻拼接只认直线：`ReadLineShapeEndpoints` 排除带 `parts` 的对象（`SR:592`）与非 Line 预设（`SR:595`），箭头不会被下一条线当作邻居拼接。

### 1.6 虚线杆的时序（暂扣）

- 手绘虚线成立后先暂扣（`DC:34115-34129`），窗口里那几节仍是普通笔（组尚未形成）。
- 暂扣期间来了**任何**结果（含无提案）：结算、`RewindCursor` 到虚线末节之后、虚线转入待落地（`DC:34133-34144`）；头笔作为后来各笔按延后落地事务恢复（`DC:33927-33934`），`ApplyLanding` 把游标移回第一笔被恢复的笔（`SR:2412-2413`），头笔随后在 `[虚线组, 头笔…]` 窗口上重新识别。
- 因此箭头识别最终总能在 `leading` 为虚线组的窗口上看到头笔；第一笔头笔第一次被识别时窗口里是普通节（没有组），需要在那时不误判。

## Q2 形状工具画的杆

### 2.1 窗口为什么看不到形状工具的线

- 抬笔入库后只对 `StoredInkType::Pen` 提交识别记录（`DC:37598-37600`）；形状工具提交（`CommitRuntimeStoredStrokeCpu` 中 `runtime.shape.active` 分支，`DC:6521-6532`）与多步构造（`AppendRuntimeConstructedShapeCpu`，`DC:6603-6625`）都不提交记录，也**不调用** `resetRecognition`（`resetRecognition` 的调用点只有 `DC:33558, 33703, 34102, 37606`）。
- 窗口断开发生在下一条笔迹记录进入时：`AcceptRecord` 要求 `lastStamp_ == value.contentStampBefore`，形状提交已改变内容戳，于是 `Restart` 清空窗口与组（`SR:2289-2291`, `SR:2233-2242`）。
- 结论：头笔的任务里，窗口第一条就是第一笔头笔；形状线不在 `job.entries`，识别线程看不到它。这一点在前一轮设计里已写明（`.trellis/tasks/archive/2026-12/12-10-dashed-line-correction/design.md:270`），所以相邻拼接放在绘制线程（`DC:33468-33513`）。
- 形状工具提交后通常进入编辑焦点（`deferToFocusLayer`，`DC:37336-37337, 37521-37528`，并推进阻断交互代次 `DC:37528`）；焦点活动期间事务直接 `busy`（`DC:33736`），`serviceRecognitionProposal` 每帧推进交互（`DC:34075`）。头笔在切回画笔、焦点结束后才入库。焦点结束是否再改动该项的几何/内容戳未核实（`UpdateItemGeometry`、`SetItemBarrier` 都会换内容戳，`IH:1384-1421`）；即便改动也发生在第一笔头笔之前，不影响窗口。

### 2.2 历史层的条件原稿机制

- 条件可见性：`visible = active && (!renderOnlyWhenLatest || 后方没有活动的非条件项)`（`IH:1244-1257`；spec `.trellis/spec/native-desktop/draw3-integration.md:315`）。链 = 从末尾沿 `previousVisibleIndex` 连续的“活动 + 条件”项（`IH:1229-1242`）。
- 追加非条件项隐藏链（`IH:1119-1120`）；撤回非条件项显示链（`IH:1164-1165`）；重做先隐藏链（`IH:1195-1201`）。
- `SetRenderOnlyWhenLatest(items, enabled)`（`IH:1259-1303`）只要求项活动，**不看墨迹类型**；`InkCanvas::SetStrokeRenderOnlyWhenLatest` 同样不看类型（`Draw3.InkDocument.cpp:203-208`）。`SolidifyLatestConditionalGroup`（`DC:6276-6301`）、`ClearLatestConditionalGroup`（`IH:1305-1327`）也与类型无关。
- 现有“把已存在的项原地变成条件原稿”的唯一路径是普通纠正 `applyShapeCorrection`：
  - 来源校验要求 活动、可见、非条件、**`inkType == Pen`**、文档侧非条件（`DC:31068-31075`），且 `LastVisibleItem == sourceItems.back()`（`DC:31053`）。
  - 预演：`historyPreview->SetRenderOnlyWhenLatest(sourceItems, true)` 后追加 R（`DC:31077-31083`）；合成成功后才改文档侧标记（`DC:31194-31204`）、换入历史、`RecordRuntimeAppend(R)`（`DC:31207-31212`）。原地标记不进操作登记，只有 R 一条 Append。
- 事务路径不原地标记，而是“撤回 + 带条件重新追加副本”（`DC:33872-33887`）。**这对 Shape 项不可行**：被撤回的笔画仍留在 `strokes_` 里，`InkCanvas::AppendStroke` 拒绝重复 ObjectId（`Draw3.InkDocument.cpp:195-198`），`appendCopy` 会失败（`copy_append`）。
- 没有找到任何现有路径把“窗口之外的任意已存在可见项”作为纠正的条件原稿；条件原稿目前一律是 Pen（普通纠正的来源）或 Pen 副本（事务）。现有隐藏测试的条件原稿也都是 Pen（`DC:16210-16290` 一带）。

### 2.3 Shape 作为隐藏原稿的 UInk 存储

- UInk 规范允许：Shape 块有 `renderOnlyWhenLatest`（`D:/Project/Inkeys/website/docs/standard/blocks/shape.md:35`，规则同 INK-15）；“末尾最新组”定义包括 Ink 与 Shape（`.../glossary.md:49`，`.../blocks/ink.md:98-107`）。
- 写出：`AppendV11Stroke` 对 Shape 把 `stroke.renderOnlyWhenLatest` 传给 `AppendV11Shape`（`uink_draw3_v11.cpp:222-225, 236-237, 248-249`）；`V11WriteStandardParts` 给**每个部件**都写同一标记（`shape_uink_v11.inl:1373, 1385`）；编码 `uink_codec_encode.cpp:1277-1289`。
- 读入：`uink_codec.cpp:2612-2614` 读字段；`uink_draw3_v11.cpp:647` 取第一个部件的标记写回快照；spec 说明 `MaterializeCanvasPage` 以同一标记写入 `InkStroke` 与历史条件项（`draw3-integration.md:324`）。
- 保存时机：纠正（普通与事务）都不走逐笔续接 `submitStrokeAppend`，只 `publishCurrentPageContent`（`DC:31214`, `DC:34035`），页修订失配后由空闲整页写入落盘（`uink-storage.md:240-242`）。之后新入库若固化了条件组，`solidifiedConditionalGroup` 让该笔不续接（`DC:6445-6451, 6548-6600`；spec `uink-storage.md:242`）。
- 兼容导出到低等级时“删除当前被隐藏的原稿”（`.../compatibility.md:53`）——隐藏的形状线在低等级导出中会被删掉，与 Pen 原稿相同。
- 没有发现“Shape 块不允许带标记”的限制；上述代码路径对 Shape 已经是通的，但没有覆盖 Shape 原稿的测试。

### 2.4 推荐的最小机制（供设计参考）

**捕获锚点（绘制线程）**：识别调度器设计上不读历史（`SRm:510-511`），所以锚点要在绘制线程取。最小做法是在 `submitRecognitionRecord`（`DC:33615-33713`）里，对“窗口将从这一笔重新开始”的记录（`record->contentStampBefore` 接不上调度器末尾时）或直接对每一条记录，沿 `history.Find(committed.renderItem)->previousVisibleIndex` 取前一项；若它活动、可见、非条件、`ReadLineShapeEndpoints` 成立，就把 `{item, strokeIndex, start, end, width, style/linePattern/dash}` 拷进 `RecognitionStroke`。识别线程只在该记录是窗口首条（或首条普通笔）时用它作为杆。

**落地（原地标条件，复用普通纠正）**：
- 提案带一个额外字段（如 `anchorItem`），`sourceOrigins` 只含头笔（窗口里的身份），`expectedVisibleItems = [anchorItem, 头笔…]`。
- `serviceRecognitionProposal` 的末尾核对（`DC:34242-34255`）与 `applyShapeCorrection` 的来源核对（`DC:31068-31075`）对 `expected[0]` 放宽为“`inkType == Shape` 且 `ReadLineShapeEndpoints` 两端与捕获值一致”；其余不变。`SetRenderOnlyWhenLatest([anchor, 头笔…], true)` + 文档侧标记 + 追加箭头 R。
- 效果：一次撤回 R 显示 [形状线, 头笔…]（链连续），再逐笔撤回；重做隐藏链。`CollectFollowers`/`ApplyLanding` 只看 `sourceOrigins`（`SR:2427-2456, 2379-2389`），不包含锚点即可照常工作。
- 有后来各笔（延后落地）时会走事务（`DC:34217`），事务不能复制 Shape 项（见 2.2）。要么在事务里新增“锚点原地标条件”的处理（撤回后来各笔与头笔后，对候选历史与候选画布原地 `SetRenderOnlyWhenLatest(anchor, true)`，再追加头笔副本与 R；锚点不进 `undoStates`，因而不进操作登记检查），要么箭头提案遇到后来各笔时直接作废。

**风险/待确认**：
1. 连续性：普通路径要求 `previousVisibleIndex + 1 == id.index`（`DC:34253`）。形状线与第一笔头笔之间若夹着已废弃的不活动项（例如中间画过一笔又撤回、再落新笔），普通路径会 `sources_not_tail`；事务的 `stepBack` 能跳过（`DC:33749-33757`）。
2. 形状线被编辑过：原地标记不改操作登记，撤回顺序仍是 R → 头笔 → 形状线的 `Replace` → 形状线 `Append`，登记一致；但若走事务并把锚点放进撤回列表，会因 `Replace` 触发 `journal_mismatch`（`DC:33821-33831`）。
3. 撤回 R 后形状线是可见的条件项，可被图形编辑选中（拾取只看 `visible`：`Draw3.ShapeRuntime.inl:87,93`、`Draw3.ShapeRuntimeActions.inl:85,171,227`）；编辑一个条件项的行为没有现成测试。下一次入库会经 `SolidifyLatestConditionalGroup` 固化（类型无关）。
4. `undoFloor`：普通纠正不检查来源是否低于 `undoFloor`（事务检查，`DC:33817-33818`）；若形状线早于清空恢复边界等，原地标记后显示正确但撤回边界语义需确认。
5. 样式来源：形状线的颜色/宽度/线型（形状工具预设虚线 `dashLength = dashGap = 0`，见前轮 design §315 一带）与头笔的画笔样式可能不同；`StylesMatch` 只用于窗口内记录（`SR:1990-1991, 2001-2002`）。
6. 内容戳保护：提案的 `contentStamp` 是最后一条头笔记录的 `contentStampAfter`（`SR:2181`）；形状线在头笔之间或识别后被改动都会换戳 → 窗口重启或 `content_changed` 作废（`DC:34194-34201`）。落地前仍建议像 `snapLineProposal` 那样复核锚点两端（`DC:33490-33492`）。
7. `snapLineProposal` 对箭头必须跳过（见 1.5）。
8. 已有隐藏测试与断言假设条件原稿是 Pen（如 `ordinary()`、`DC:34247`、`DC:31073`）；放宽须限定在锚点这一项。

## Q3 落地前校验：`expectedVisibleItems` 与内容戳

- 内容戳/交互代次（`DC:34194-34202`）：与提案不符时，若期间有阻断交互则 `new_interaction`；否则 `CollectFollowers`（`SR:2427-2456`：窗口有效、`lastStamp_ == currentStamp`、所有来源仍在窗口、之后全是普通笔）成功才转延后落地，否则 `content_changed`。
- 开关（`DC:34206-34207`）按 `IsLineKind()` 选位。
- 普通路径的末尾核对（`DC:34235-34256`）：从 `LastVisibleItem` 倒序逐一匹配 `expected`，每项要求 活动、可见、非条件、`inkType == Pen`、文档侧非条件；相邻两项要求 `previousVisibleIndex + 1 == id.index`；不符即 `sources_not_tail`。容量上限 `CV::kMaximumShapeStrokeCount`（`DC:34237`）。
- 事务路径的核对见 1.3。
- **若第一个预期项是早于窗口的形状工具项**：
  - 普通路径：`inkType == Pen` 不成立 → `discard("sources_not_tail")`（`DC:34247, 34256`）；即使放宽，`applyShapeCorrection` 还会因 `DC:31073` 返回 false（`apply_failed`）。
  - 事务路径：它不是组（没有原稿，`segment.items` 为空 → `invalid_segment`，`DC:33785`），作为普通段则 `ordinary()` 的 Pen 检查失败（`sources_mismatch`，`DC:33788`）。
  - `snapLineProposal` 取 `expectedVisibleItems.front()` 的前驱作为拼接邻居（`DC:33473-33485`），对箭头无意义。
  - 内容戳本身不受影响：戳只来自窗口内记录，形状项早于窗口不参与戳链；但锚点也就不受 `CollectFollowers` 的“来源仍在窗口”保护，需要自带复核（见 2.4 风险 6）。

## Q4 单笔拉直的最短长度与“>”两翼

- 单笔最短长度 `L_min`（`LineRecognition.cpp:36-40` `kTiers[].minimumLength`）：桌面·间接/屏幕笔（`DesktopPen`）120 DIP；桌面·手指（`DesktopTouch`）160 DIP；大屏（`LargeScreen`）120 mm（或虚拟毫米）。分档由 `ResolveUnits(context)` 决定（`LineRecognition.cpp:302-311`）。
- 判定：`chord < p.minimumLength` 且非 `motionPiece` → `TooShort`（`LineRecognition.cpp:429-430`）。短于 `L_min` 的翼不会被单笔拉直；单笔画完的 “>” 即使够长也会因折角被否决（`Corner`）。
- 多笔直线：
  - 原始多笔（`SR:2090-2107`）需 ≥ 2 笔，整体长度 ≥ `L_min`（`LineRecognition.cpp:1462`），每笔与整体方向夹角 ≤ `pieceAngleDegrees`（10°/12°/12°，`LineRecognition.cpp:877-881` 第 5 列），“>”两翼不共线，会 `Direction`/`Polyline`/`Deviation` 否决。
  - 延伸（`SR:2076-2089`，`hasAnchor`）：方向固定为原线，每笔与原线夹角 > 10°/12° 即 `Direction`（`LineRecognition.cpp:1291-1297`）。**例外**：弦长 < `directionMinimum = max(3×笔宽, 3×noise)` 的笔不判方向（`LineRecognition.cpp:1265-1266, 1293`），极短的翼若贴近线端且在偏离容差内、满足新长度规则，理论上可能被当作延伸接受。
  - 虚线：需 ≥ 3 节、方向 ≤ 15°/18°（spec `draw3-integration.md` 线形纠正多笔部分），且 `SR:2064` 的循环从 `runStart` 起至少 3 笔；两翼不会成立。
- 闭合图形：直线组首在 `shapeAllowed` 里是允许的（只排除虚线组，`SR:1922-1928`），所以 `[直线组原稿, 翼1, 翼2]` 会被 `RecognizeShapeGroup` 评估；它在仲裁中排第一（`SR:1933-1941`），胜出就不再看线形。杆 + 一端开口 “>” 不闭合，按现有闭合判定（尾巴/缺口限度，spec `draw3-integration.md:317-318`）应不成立，但没有专门样本验证。虚线组杆不参与闭合图形后缀。
- 第一笔翼单独识别时（只画了一翼）：闭合不成立；虚线需 3 笔；延伸方向否决；原始多笔需 2 笔；单笔太短 → 无提案，任务结算，游标前移（`SR:2356-2362`），这一笔留在窗口里作为普通笔，第二笔翼的任务能看到 `[组, 翼1, 翼2]`。

## Q5 替换图形的构造

- `BuildLineCorrectionStroke(start, end, penStyle, width, pattern, dash, gap)`（`SR:532-554`）：
  1. `CoCreateGuid` 生成新 `ObjectId`；
  2. `ShapeStyle`：`stroke = true, fill = false`，颜色/不透明度取画笔样式的 `fallbackRgb/opacity`，`width`，`linePattern`；虚线且 dash/gap > 0 时 `FitDashedStyle` 写入 `dashLength/dashGap`（线宽单位，`SR:522-528`）；
  3. `MakePresetShape({PresetKind::Line, CreationMode::Drag}, start, end, style, id)`；
  4. 包成 `InkStroke({StoredInkType::Shape, rgb, opacity, 0}, {}, std::nullopt, object)` 并检查 `IsValid()`。
  调用方再 `BuildStrokeTileFootprint` 得到足迹（`SR:1972, 2132`），放进 `ShapeGroupRecognition(strokeCount, winner, stroke, footprint)`（`SR:1977, 2138`）。
- `RebuildLineReplacement(result, start, end)`（`SR:557-586`）：取现替换的 `ShapeObject`，保留 `style`（自定义虚线按原密度重新 `FitDashedStyle`）与 `id`，以 `PresetKind::Line` 重建、重算足迹并替换。只用于相邻拼接。
- 箭头预设（`shape_core.cpp:95-110`）：要求 `style.stroke && !style.fill`；`Kind::Compound`；部件 1 杆 = `Kind::Line`（无自身 style，沿用对象 style，含线型与 `dashLength/dashGap`）；部件 2 头 = `Kind::Polyline`，`tip.style = style` 且强制 `LinePattern::Solid`，头长 `3 × style.width`，顶点在 `end`。因此箭头替换可以照 `BuildLineCorrectionStroke` 的模式构造，只把 `PresetKind::Line` 换成 `PresetKind::Arrow`、让 `end` 落在有头的一端；`FitDashedStyle` 按 start→end 全长铺节（头部覆盖在杆末端之上）。

## Related Specs

- `.trellis/spec/native-desktop/draw3-integration.md:315-324` — 条件可见性规则、线形纠正多笔部分、相邻拼接、持久化（INK-15/SAVE-4）
- `.trellis/spec/native-desktop/uink-storage.md:240-242` — 整页导出带条件原稿、续接与 `solidifiedConditionalGroup`
- `.trellis/spec/native-desktop/shapes.md:43, 60, 535` — 箭头 Compound、头长 3×线宽、相邻拼接只认 Line
- `.trellis/tasks/archive/2026-12/12-10-dashed-line-correction/design.md:262-290` — 相邻拼接放在绘制线程的原因（形状工具线不在窗口）

## Caveats / Not Found

- 未核实：形状工具提交后的编辑焦点在切换到画笔时如何结束、结束时是否改写该项（几何/屏障）。不影响窗口重启这一结论，但影响锚点捕获时机。
- 未找到任何现有路径把窗口之外的已存在项作为纠正原稿；也没有 Shape 条件原稿的测试。
- 闭合图形对 “杆 + >” 的实际判定没有样本，只按规则推断不成立。
- 极短翼（弦长 < max(3×笔宽, 3×noise)）在 `line_extend` 中不判方向，是否可能被误接受为延伸未实测。
