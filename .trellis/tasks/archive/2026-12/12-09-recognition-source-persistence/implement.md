# 识别原稿持久化 — 实施计划

## 约束

- 源文件保持 UTF-8 BOM 与 CRLF；任务文档 LF。最小改动，不顺手重构。
- 不开窗。离屏/无窗口自检运行前先确认不创建可见窗口，拿不准就不跑、列入实机确认。
- 全部做完后一次提交，提交前向用户确认（签名需在场）。
- 测试只覆盖行为合同。

## 步骤

1. **写**（design §2）：`CaptureCanvasTail` 按 active 导出并带条件标记。
   - 用例：原稿 + Q；原稿 + Q + 后来一笔；撤回 Q 后的条件尾组；再识别后的原稿 + 副本 + P；无条件项的页导出不变。
2. **读**（design §3）：`ReadV11Ink` 与 Shape 分支带出标记；`latestVisibility` 不再计数。
   - 用例：外部构造的 UInk（标记的 Ink/Shape、中间夹未标记项、Clear 前后）导入后的快照标记。
3. **装**（design §4）：`MaterializeCanvasPage` 写入 `InkStroke` 与 history 条件项。
   - 用例：全链路往返（history → 快照 → UInk 编码/解码 → 快照 → history），比对 active/visible/标记与撤回一次后的可见集合。
4. **续接**（design §5）：入库结果记录“清掉了条件尾组”，此时不续接。
   - 用例：撤回 Q 后再画一笔，不产生 Append 请求、页保持脏。
5. **规范**：`draw3-integration.md` 识别一节把“整页保存按可见项重写，重载只剩 P”改为按 INK-15 保存原稿；`uink-storage.md` 补“条件项随整页保存与回读、固化时不续接”。

## 验证

- `InkeysRepo.sln` `Debug|ARM64`，目标 `Inkeys;InkeysHeadlessTests`，ARM64 原生 MSBuild（`.trellis/.runtime/shape-recognition/build.ps1`）。
- `InkeysHeadlessTests.exe --shape-recognition-only`；新增往返用例所在套件。
- `Inkeys.exe --draw3-shape-core-test`、`--draw3-whiteboard-storage-test`（运行前确认无窗口）。
- 最后一次 `--no-window`。

## 需要用户实机确认

- 白板、桌面批注、PPT 批注：纠正 → 翻页/重启/撤回清空后读回 → 撤回一次见原稿。
- 再识别后读回撤回见五笔原稿。
- 撤回纠正后再画一笔，读回原稿仍在。

## 回滚点

- 步骤 1–3 各自独立；步骤 4 只在步骤 1 之后才有意义。

## 实施记录

### 2026-12-09（Claude 实现）

1. 写：`CaptureCanvasTail` 按 active 导出，`outputStroke.renderOnlyWhenLatest = item.renderOnlyWhenLatest`。
2. 读：`ReadV11Ink` 与 Shape 分支把标记带进快照；`ReadV11Ink` 与 `V11PartStyle`（`shape_uink_v11.inl`）不再计 `latestVisibility`，字段保留、注释改为“已支持”。原有三处测试断言“标记被忽略”（`uink_v11_draw3_tests.cpp`、`uink_v11_draw3_shape_tests.inl`、`paged_ink_store_tests.cpp`），改为断言标记带回、计数为 0。
3. 装：`MaterializeCanvasPage` 把标记写进 `InkStroke` 与 `history.AppendStroke(..., renderOnlyWhenLatest)`。
4. 续接：`StoredStrokeCpuCommit::solidifiedConditionalGroup` 在入库前判定“末尾可见项是条件项”；`CommitRuntimeStoredStrokeCpu` 与 `AppendRuntimeConstructedShapeCpu` 都填写；四处 `submitStrokeAppend` 调用在其为真时跳过。原 `conditionalGroupSolidified` 只表示固化成功，没有用它。
5. 用例（`RunShapeDocumentProductionTest`，`--draw3-shape-core-test`）：原稿 + 修正图形读回后为隐藏条件项、撤回一次全部显露；之后再画一笔读回仍隐藏、撤回两次显露；撤回修正后保存读回为可见条件尾组；此时构造图形入库报告固化、普通入库不报告。
6. 规范：`draw3-integration.md` 加持久化条目、改再识别的重载描述；`uink-storage.md` 改整页导出与续接规则。

验证：`InkeysRepo.sln Debug|ARM64`（Inkeys;InkeysHeadlessTests）构建通过；`--draw3-shape-core-test` 0 失败；`--draw3-whiteboard-storage-test` PASS（WARP 离屏，无窗口）；`--shape-recognition-only` 302 断言通过。`inkStrokeModelerTestTests` 不在解决方案内，单独构建到 `.trellis/.runtime/` 运行：`--uink-v11-draw3-only`、`--paged-ink-store-only`、`--uink-file-only`（夹具按 exe 上溯三级定位，需把 `fixtures` 复制到临时目录对应位置）、`--desktop-ink-snapshots-only` 全部通过；`InkeysHeadlessTests --no-window` 退出码 0。

用户实机验证通过（2026-12-09）：存盘读回后撤回见原稿、桌面撤回清空、再识别后读回、撤回纠正后再画一笔读回。
