# E 设计：形状编辑器

## 0. 开工先核实（E0）

- 读 `Bar.ShapeEditor.cpp`：`ShapeEditorSurface` 推进、`presentPending` 全部写入点、光照订阅（约 54–70、1812–1852）、`DrawLayerTile`（约 2294）、离屏事务路径（约 2695–2722）与输入注册（约 4734）；Draw3 编辑器层（`TransparentPresentation.cpp` 约 6530–6580）。
- 列出编辑器可见成员与现有绘制函数，判断哪些能用标准采样器、哪些需按扩展内容合同声明范围。写 `research/e0-editor-members.md`；范围无法声明的专有绘制先问用户（不得为省事整块）。

## 1. 结构

- `EditorSurfaceStages`：推进 = 现有推进；观察 = 编辑器登记表；绘制 = `DrawLayerTile` 按请求区裁剪。
- 呈现：`Draw3TilePresenter`（与白板主栏同一适配器，`deferredAcceptance=true`）。桌面环境若编辑器也走 Draw3 图层（E0 核实），同一适配器；否则补对应适配器，规则不变。

## 2. 测试

- 编辑器离屏：局部累积 = 整块逐像素（手柄悬停/按下、样式栏、点光、拖动、旋转）。
- 变异：登记表漏一个成员、光照恢复整块，各应被抓到。

## 开工前复核裁定（2026-12-07，优先于上文）

Q-E1 选 2：删除测试专用非图层编辑器路径（含 1537、1565–1576、1956–1963、2444、2618、3493 相关分支与用例改造），7 个 golden 场景改走生产图层路径并重做基线（基线由用户实机确认）。编辑器块按 §2.1 光栅确认、`SyncCommitted` 只提交几何；调试框 `ownsDebugOverlay`；光照按 §2.3；E1 先把 Draw 中对视觉对象的写入前移到准备阶段。
权威汇总：`12-06-ui3-hosted-surface-parity/research/prestart-review.md`（§2 统一合同、§5 更正）。
