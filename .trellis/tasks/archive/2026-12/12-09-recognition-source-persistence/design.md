# 识别原稿持久化 — 设计

## 1. 边界

只改 Draw3 与 UInk 之间的三处转换和一处续接判断，不改 UInk 格式、编解码、history 的条件可见性规则与存储线程。

```
history（条件项）──R1 CaptureCanvasTail──▶ Draw3UInkCanvasSnapshot ──(已支持) ExportDraw3PageToUInkV11──▶ .uink
.uink ──(已支持) 编解码──▶ UInkCanvas ──R2 ReadCanvasContent/ReadV11Ink──▶ Draw3UInkCanvasSnapshot ──R3 MaterializeCanvasPage──▶ InkCanvas + history
```

## 2. 写（R1）

`CaptureCanvasTail`（`Draw3.DrawingController.cpp:1715`）：

- 遍历条件由 `item.visible` 改为 `item.active`。active 而不 visible 的只有被纠正隐藏的条件项（`RecomputeEffectiveVisibility` 的定义：visible = active 且（非条件或其后没有活动的非条件项））。
- `outputStroke.renderOnlyWhenLatest = item.renderOnlyWhenLatest`（以 history 为准；画布 `InkStroke` 的同名标记与之同步，见 `SolidifyLatestConditionalGroup`）。
- `undoId` 仍按导出序号逐笔递增：每个原稿、每个副本、纠正图形各自一个撤回组，读回后逐一撤回，与会话内一致。
- 所有调用者（白板/桌面/PPT 整页、桌面清空恢复快照、桌面墨迹快照）自动得到原稿。`CaptureStrokeForAppend` 不变：逐笔续接的新笔从不是条件项。

INK-15 与 history 规则等价：文件顺序即活动链顺序；读取器从末尾向前收集的“末尾最新组”就是 history 中最后一个非条件项之后的条件尾组。

## 3. 读（R2）

`uink_draw3_v11.cpp`：

- `ReadV11Ink` 产出的快照笔画写入 `renderOnlyWhenLatest = ink.renderOnlyWhenLatest`；不再 `++counts.latestVisibility`。
- `ReadCanvasContent` 的 Shape 分支写入 `stroke->renderOnlyWhenLatest = shape.renderOnlyWhenLatest`（多部件图形取根块的标记）。
- `latestVisibility` 计数不再使用：保留字段以免改动日志与测试的结构，注释改为“已支持，不再计数”（实施时若无引用则删除，二选一以最小改动为准）。
- Clear 之前的区间进入 `operations`，随快照带标记，`boundaryFallback` 自然保留。

## 4. 装（R3）

`MaterializeCanvasPage`（`Draw3.Environments.cppm:214`）：

- `InkStroke` 构造传入 `sourceStroke.renderOnlyWhenLatest`。
- `runtime.history.AppendStroke(*strokeIndex, *footprint, true, sourceStroke.renderOnlyWhenLatest)`：追加未标记项时 history 自动隐藏前面的条件尾组，结果即 INK-15 的可见性。
- 栅格令牌、undoFloor、预物化接管（`AdoptPreparedCanvasPage`）不变。
- 导入预算（足迹、几何）照常计入隐藏原稿；超预算被跳过的条目与现在一样计数。

## 5. 续接（R4）

入库路径（`Draw3.DrawingController.cpp:6355` 一带）的 `conditionalGroupSolidified` 只表示“固化成功”（没有条件尾组时也为真），不能直接用。改为在调用 `SolidifyLatestConditionalGroup` 之前记下“末尾可见项是条件项”，成功后作为“本次清掉了条件尾组”写进入库结果（`StoredStrokeCpuCommit` 加一个布尔），带到抬笔后的续接决策：

- 清掉了条件尾组时不调用 `submitStrokeAppend`；页修订已因入库递增而未确认，`serviceIdleRecoverySave` 在空闲时补整页（已有机制，每修订一次）。
- 只影响“撤回纠正、原稿显露后又画一笔”这一种情况，频率低。

## 6. 兼容

- 旧文件（无标记）读写结果不变。
- 新文件在忽略该字段的读取器里原稿与纠正图形叠加显示（UInk 1.1 对低等级读取器的既定行为）。
- 文件变大：每个纠正多保存原稿点列。

## 7. 测试

- 纯函数往返：构造带条件项的 history（原稿 + Q；原稿 + Q + 后来一笔；撤回 Q 后的条件尾组；再识别后的原稿 + 副本 + P；带 Clear 前区间），`CaptureCanvasTail` → `ExportDraw3PageToUInkV11` → 编码/解码 → 导入 → `MaterializeCanvasPage`，比对每项的 active/visible/条件标记与撤回一次后的可见集合。
- 导入：外部构造的 UInk（标记的 Ink 与 Shape、中间夹未标记项、Clear）按 INK-15 得到的可见集合。
- 续接：固化发生时不产生 Append 请求。
- 回归：无条件项的页导出内容与改动前一致。

## 8. 回滚

三处转换彼此独立；R1 单独回退即恢复“只存可见项”。R2/R3 单独存在时只影响读带标记的文件。
