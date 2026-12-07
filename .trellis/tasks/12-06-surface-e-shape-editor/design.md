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
