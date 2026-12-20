# C 设计：绘制小对象缓存

基线：A 完成后的树（备用纹理决定缓存对象的生命周期）。行号基于 `9088b985`。调查依据：父任务 `research/findings.md` §11.2、§12.3。

## 1. D2D 目标位图缓存（C1）

- 现状：`InkRenderer::DrawD2DToSurface`／`DrawD2DToTexture`（`Draw3.Renderer.cpp` 约 478–525）每次 `ClearState` 后 `CreateBitmapFromDxgiSurface`；手动合成每次呈现给后备缓冲新建位图（`TransparentPresentation.cpp` 约 3898）。
- 设计：`InkRenderer` 持有小 LRU（8 项）：键 =（资源身份，D2D 设备代次），值 = `ComPtr<ID2D1Bitmap1>`（`TARGET`）。
  - **资源身份不用裸指针**（释放后地址可能被新纹理复用而误命中）：用 `ID3D11Resource::SetPrivateData` 写入一个递增的资源序号（自定义 GUID），键 =（序号，代次）；或由持有纹理的一方（层块、scratch、后备缓冲）直接持有自己的位图，不进全局 LRU——优先后者，LRU 只用于 DComp 图集。
  - 普通纹理（手动块、A 的 scratch、手动合成后备缓冲）：位图随纹理所有者保存，所有者释放纹理时一并释放。
  - DComp 图集（**规划审核：推测，需实机证明**）：每次都从当前 `BeginDraw` 重新取得底层资源、子资源与偏移；只有在用例证明“同一图集多块、不同偏移、图集重分配”下跨 `EndDraw` 复用派生位图仍正确时，才启用图集缓存；否则 DComp 路径保持每次新建，只缓存普通纹理。
  - 失效：设备代次变化清空。
- 手动合成后备缓冲：**位图必须在 `ResizeBuffers` 之前释放**（DXGI 要求释放对后备缓冲的全部引用；交换链指针在缩放后保持不变，不能用交换链指针判断是否失效）。在 `Draw3.Renderer.cpp` 约 1151、1257 的缩放路径前清空。

## 2. 手动块单位图（C2）

- 现状：`PaintManualTile` 绘制时建一张临时 TARGET 位图，合成用 `ManualTile::BindBitmap` 另建一张 `CANNOT_DRAW` 源位图。
- 设计：创建纹理时建一张 `TARGET`（不带 `CANNOT_DRAW`）位图，存在 `ManualTile` 里，绘制与 `DrawBitmap` 合成共用；随纹理（含 A 的备用纹理）一起存活，设备代次变化时重建。
- 合法性：同一位图先作为块的绘制目标，`EndDraw` 并解绑后，再作为**另一个目标**（后备缓冲）的 `DrawBitmap` 源，这是允许的；不能在它仍是当前目标时作为源。实现时确认块绘制与合成不在同一个 `BeginDraw` 区间内。

## 3. 光标 RTV 缓存（C3）

- 现状：`DrawCursorTile`（`RendererPrimitives.cpp` 约 316）每次 `CreateRenderTargetView`。
- 设计：手动块的 RTV 随 `ManualTile` 保存；A 的对齐 scratch 纹理的 RTV 随 scratch 保存。DComp 图集的 RTV 与 §1 的图集位图同样处理：实机证明跨 `EndDraw` 可复用之前，DComp 路径保持每次新建。

## 4. 状态指示器（C4）

- 现状：`Bar.StatusIndicator.cpp` 约 523–635 每次绘制新建圆角矩形几何、合并路径、渐变停止集合与线性渐变画刷，并对几何遮罩 `PushLayer`。
- 设计：按（尺寸，圆角，缩放，遮罩相对位置，遮挡顺序）缓存几何与合并路径；按（颜色组，停止点位置，设备代次）缓存渐变停止集合；画刷每帧只改起止点（`SetStartPoint`／`SetEndPoint`）；`PushLayer` 使用缓存的几何。设备代次变化时清空。键不全时宁可不缓存该项（像素基准把关）。

## 5. 调试框画刷（C5）

- `DrawTileDebugFrames` 每块每个损伤矩形新建画刷：改为按颜色缓存（若 B 已把描边收口到 UI3 `DrawDebugFrames`，在那里缓存）。

## 6. ClearState（C6）

- 先在 `DrawD2DToSurface`／`DrawD2DToTexture` 加计时（只在层诊断开启时），在 Release 下跑主栏动画、形状拖动、激光三种场景各 10 秒，记录单次耗时分布到本任务 `research/clearstate-timing.md`。
- 判据：中位数 < 20 µs 视为不可观，保持不变；否则改为只解绑实际用到的输出与着色器资源槽（OM 目标、PS SRV 槽 0–15），并补一条“D3D 与 D2D 交替绘制后像素正确”的用例。

## 7. 诊断（C7）

- `LayerDiagnostics` 增加 `d2dBitmapsCreated`、`rtvsCreated`（A 已加 `scratchCreated`）；只在诊断开启时计数。

## 8. 测试（C8）

- 主栏动画、形状拖动、激光连续更新时 `d2dBitmapsCreated`／`rtvsCreated` 不随帧数增长。
- 设备丢失恢复（`--draw3-renderer-commit-failure-test` 等）、环境切换（`--draw3-environment-retarget-test`）通过，没有使用失效缓存。
- 状态指示器显示时连续帧不新建几何与画刷（UI 侧计数或测试探针）。
- 像素：`--draw3-renderer-pixel-test`、`--draw3-layers-test`、主栏像素基准不变。

## 9. 不做

- Win8.1+ 带 D2D 设备的 DComp 设备（`BeginDraw` 直接返回 `ID2D1DeviceContext`）：要改 presenter 创建并保留 Win8.0 回退，本轮不做。
