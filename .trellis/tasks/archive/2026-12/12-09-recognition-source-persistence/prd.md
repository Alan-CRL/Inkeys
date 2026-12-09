# 识别原稿持久化

## Goal

按 UInk 1.1 INK-15 / SAVE-4 保存与回读被纠正隐藏的原稿：页面经过保存再读回（翻页冷读、重启恢复、撤回清空、区间加载）之后，撤回纠正图形仍能找回原稿，与会话内的行为一致。

用户价值：纠正是“可以反悔”的。现在只要页面经过一次存盘再读回，纠正图形就成了唯一的内容，撤回它只会让图形消失（2026-12-09 22:03 实测：桌面清空后撤回清空，再撤回纠正图形，图形消失、原稿不出现）。

## Background（2026-12-09 核查）

- UInk 1.1 规则（`.trellis/tasks/archive/2026-11/11-24-uink-1-1-adaptation/research/uink-v11-spec.md`）：
  - INK-15（:1369）：原稿标记 `renderOnlyWhenLatest=true` 先写，纠正结果不标记后写；读取时从末尾向前，遇 Clear 停，标记的 Ink/Shape 进入末尾最新组，遇第一个未标记的 Ink/Shape 停；末尾最新组与所有未标记内容显示，其余标记内容隐藏。只影响显示，不改 `undoId`。
  - SAVE-4（:672）：仍可通过撤回恢复的内容必须保留，包括被 `renderOnlyWhenLatest` 隐藏的原稿；UInk 不保存重做。SAVE-2：已撤回内容移除。
- 会话内语义已符合 INK-15：原稿是 history 的条件项（`renderOnlyWhenLatest`），追加未标记项时隐藏、撤回后显露（`Draw3.InkHistory.cpp:1088`、`:1144`）；再识别的副本也是条件项。
- UInk 编解码层已支持读写该字段（`inkStrokeModelerTest/draw3/uink_codec.cpp:2197`、`uink_codec_encode.cpp:821`）；Draw3 快照到 UInk 的导出已把 `Draw3UInkStrokeSnapshot::renderOnlyWhenLatest` 写进 Ink 与 Shape（`uink_draw3_v11.cpp:105`、`:224`–`:248`）。
- 缺口一（写）：`CaptureCanvasTail` 只导出 `visible` 项，且不填 `renderOnlyWhenLatest`（`Draw3.DrawingController.cpp:1730`）。它是白板整页、桌面整页（`:3275`）、PPT 整页（`:3594`）、桌面清空恢复快照（`:32605`）与桌面墨迹快照（`:3450`）的共同来源。
- 缺口二（读）：UInk 到 Draw3 快照的导入只把该标记计入回退统计 `latestVisibility`，不写进快照（`uink_draw3_v11.cpp:184`，字段注释 `uink_draw3_v11.cppm:155`）；Shape 同样未带出。
- 缺口三（装）：`MaterializeCanvasPage` 以普通项追加每一笔（`Draw3.Environments.cppm:214`）；worker 预物化（`Draw3.DrawingController.cpp:16056`）与各安装路径都经过它。
- 已有的整页兜底：撤回、重做、图形编辑、纠正等无法逐笔续接的改动，在无接触空闲时补一次整页写入（`Draw3.DrawingController.cpp:29639`，规范 `uink-storage.md:242`）。
- 逐笔续接的隐患：新一笔入库时若固化了末尾条件组（`SolidifyLatestConditionalGroup`，`Draw3.DrawingController.cpp:6103`、`:6355`），盘上的原稿仍带标记；此时若只续接这一笔，读回时按 INK-15 原稿会被这笔隐藏，与会话不符。

## Requirements

- R1 写：整页快照导出全部**未撤回**（active）项，按历史顺序；条件项带 `renderOnlyWhenLatest=true`，其余为 false。已撤回项照旧不导出。
- R2 读：导入把 Ink 与 Shape 的 `renderOnlyWhenLatest` 带进 Draw3 快照；不再计为回退。Clear 之前的区间（`boundaryFallback`）同样保留该标记。
- R3 装：物化时把标记写进 `InkStroke` 与 history 条件项，可见性由 history 现有规则得出，与 INK-15 一致。
- R4 续接：一次入库固化了条件组时，这一笔不走逐笔续接，页保持“脏”，由空闲整页写入落盘。
- R5 覆盖白板、桌面批注、PPT 批注三个场景，以及撤回清空、翻页冷读、重启恢复、区间加载等所有经由快照的路径。
- R6 读到别的程序写的、带该标记的文件，同样按 INK-15 显示与撤回。

## Acceptance Criteria

- [ ] 纠正后存盘再读回：只显示纠正图形；撤回一次显示全部原稿；再撤回逐笔减少。白板、桌面批注、PPT 批注一致。
- [ ] 再识别（四边形 + 第五笔 → P）后存盘再读回：撤回一次显示五笔原稿，Q 不出现。
- [ ] 桌面清空后撤回清空，再撤回纠正图形：原稿出现（22:03 场景）。
- [ ] 撤回纠正图形（原稿显露）后存盘再读回：原稿显示；之后再画一笔并存盘再读回，原稿仍显示。
- [ ] 没有纠正过的页面，保存与读回的内容和现在逐字节一致或语义一致（无标记项）。
- [ ] 往返用例：带条件项的 history → 快照 → UInk → 快照 → history，可见性与撤回顺序相同。
- [ ] 识别测试、存储相关无窗口自检通过。

## Out of Scope

- 读回之后的再识别：识别线程的“被代表的组”只在本次会话内建立，读回后的纠正图形加新笔画不触发再识别。
- 重做栈的持久化（UInk 不保存重做）。
- UInk 格式与编解码层的改动（已支持）。
- 修正图形本身的逐笔续接（仍由空闲整页写入落盘）。

## Risks

- 兼容：新文件被只认标准级、忽略该字段的读取器（含本字段接入前的 Draw3 构建）打开时，原稿与纠正图形会叠在一起显示。这是 UInk 1.1 对低等级读取器的既定行为。
- 文件变大：每个纠正保留原稿点列；冷读预算（足迹、几何）把隐藏原稿计入。
- 纠正后到空闲整页写入完成之间崩溃：恢复出的是纠正前的状态（原稿在、纠正丢失），不会丢原稿。
