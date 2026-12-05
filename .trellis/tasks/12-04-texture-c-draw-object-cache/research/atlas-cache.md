# C2b 结论：DComp 图集缓存不启用

日期：2026-12-05

## 依据

`IDCompositionSurface::BeginDraw` 官方文档（Remarks）原文：

> Because each call to this method might retrieve a different object in the updateObject surface, the application should not cache the retrieved surface pointer. The application should release the retrieved pointer as soon as it finishes drawing.

由此：

- 从图集表面派生的 D2D 目标位图与 RTV 都持有该表面（或其底层图集纹理）的引用。跨 `EndDraw` 保留它们，等于缓存了文档明确禁止缓存的指针。
- 用例在本机读回正确，只能说明当前驱动和 DWM 实现碰巧可行，推翻不了接口约定。换驱动、换系统版本或图集重分配后可能失效，而且这种失效没有错误码可查。
- 所以没有写“同一图集多块、不同偏移、图集重分配”的可行性用例。

## 处理

- DComp 路径（`DCompLayerTree::UpdateTile` 的 `DrawD2DToSurface`，以及原生光标图集分支的 `DrawCursorTile`）保持每次新建，不传缓存。
- 只缓存本程序自己持有的普通纹理：
  - 手动块：单张 `TARGET` 位图加 RTV，随 `ManualTile` 保存；
  - 对齐临时纹理：RTV 随纹理保存；
  - 后备缓冲：位图由渲染器保存，在 `ReleaseSizeDependentResources` 和 `CreateSizeDependentResources` 中释放。
- 影响：桌面 DComp 环境下，主栏、形状编辑、激光的层块每次更新仍会新建 1 张 D2D 位图（光标图集分支是 1 个 RTV）。计数断言只覆盖手动合成（ULW 与手动合成交换链）路径。
- 要彻底消除这部分开销，需要 Win8.1+ 带 D2D 设备的 DComp 设备，让 `BeginDraw` 直接返回 `ID2D1DeviceContext`。这已列为本轮不做（prd Notes）。
