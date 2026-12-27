# 纹理尺寸问题调查（2026-12-04，基线 9088b985）

## 0. 两个尺寸

每个层块（`Layers::LayerTile`）有两个尺寸：

- `bounds`：内容范围，命中、业务绘制、正常模式下的脏区与 DComp 裁剪都用它。
- `capacity`：实际分配的纹理（DComp surface／手动合成的 D3D 纹理）大小。蓝框画的是 `capacity`（`LayerDisplayBounds`，`Draw3.PresentationLayers.h`），从 `bounds.left/top` 起算，所以多出来的部分总在**右侧和下方**。

## 1. 通用容量规则：每边取 2 的幂、几乎只增不减

`Layers::ResolveLayerCapacity`（`Draw3.PresentationLayers.h:63`），由 `ResolveTileCapacities`（`Draw3.TransparentPresentation.cpp:1514`）对所有层块调用：

- 每边独立向上取到 2 的幂：宽 1025 → 2048，宽 2100 → 4096。
- 结果取 `max(当前, 取整值)`，即只增。
- 只有层在休眠（`sleep.sleeping`）且 `容量面积 > 2 × 需要面积` 且 `浪费 ≥ 256K 像素`（相当于 512×512）时才收缩。光标、翻页按钮这类小块永远达不到 256K 像素的门槛，**实际等于永不收缩**；主栏只有在休眠且浪费很大时才收缩。

对应现象：白板主栏蓝框右侧的大间隙（宽度按 2 的幂取整，高度同理但差得少）；所有光标右下方的间隙。

## 2. 光标层

`CursorLayerFrame::Stage`（`Draw3.DrawingController.cpp:8705`）：

- 块按 overlay 序号复用，只有内容类型或光标形状变了才把 `capacity` 清零；同形状下尺寸变小不会清零。
- 普通光标（箭头、笔图标、圆点等）：`bounds` = 外观尺寸 + 每边 2 px，容量走第 1 节规则——每边最多约 2 倍，且永不收缩（例如圆点光标随笔宽变大后再变小）。
- **橡皮精灵光标**另走 `ResolveEraserCursorLayerCapacity`（`Draw3.PenCursor.cpp:718`）：
  - 需要尺寸不是按当前画出的尺寸算，而是按**烘焙档**算：`烘焙档 × 1.25 + 6`（矩形高再 × 1.5），然后再按 2 的幂取整、`idle=false` 永不收缩。
  - 烘焙档（`ResolveEraserCursorBakeShortSide`，`Draw3.EraserCursor.h:40`）至少是“≥ 基准短边的 2 的幂”，并且继承上一次的档位（同外观同基准同 DPI 时只升不降，这是精灵纹理按规范的升档策略）。
  - 结果：容量 ≈ 基准尺寸的 2.5～5 倍每边，与当前画出的大小无关。面积擦用小触点擦时，画出的光标很小，但基准短边按设置的橡皮尺寸算，容量仍然是 256 或 512。用户截图（2880×1800）中多指小圆光标的蓝框约 512×512，与 `烘焙档 256 → 326 → 512` 吻合。
  - 笔速橡皮变大后：烘焙档升上去不降，光标块容量也不降，所以变小后纹理不恢复。

## 3. 形状编辑层：512 网格切块

`ShapeEditorLayer::Update`（`Draw3.ShapeEditorLayer.inl:203`）：

- 内容包络 = 浮条 + 弹出面板 + 每个手柄（±56 dip）+ 图形外接框（±8 dip）+ 编辑外框四角（`Bar.ShapeEditor.cpp:1527–1565`）。
- 包络与画布裁剪相交后按 **512×512 网格**切块，从包络左上角起算。这就是看到的“最大尺寸”（每块 ≤ 512）与“多个纹理”。边缘块再按 2 的幂取整，又带出间隙。
- 每次更新所有块都 `redraw = true`，整片重画；网格本身并不节省面积，只是把一大块拆成多块。
- 画布层模式下（`canvasLayer = true`）编辑层只画外框描边、手柄、旋转连接线、浮条和面板；图形内部是透明的（图形本身画在画布里）。所以大图形时包络里大部分是空的。

## 4. 白板控件层

`WhiteboardControlsHost` 的 `Stage`（`Draw3.WhiteboardControlsHost.cpp:515–540`）：主栏一块（`s.frame.bounds`，随面板展开动态变化）、左右翻页各一块，每次批次都 `redraw = true`。容量走第 1 节规则。主栏右侧间隙主要来自宽度的 2 的幂取整；`frame.bounds` 本身是否还带留白，需在实现时打日志核对。

## 5. 对性能的影响

正常模式（不开调试框）：

- DComp：`UpdateTile` 只更新 `extent`（= `bounds` 尺寸）区域，visual 的裁剪也是 `extent`（`Draw3.TransparentPresentation.cpp:1725、1867`）；手动合成的脏区用 `bounds`（`AddChangedBounds` → `LayerDisplayBounds`）。所以**光栅与合成开销基本按内容范围算，不按容量算**。
- 容量带来的实际成本：
  1. 显存：例如主栏 4096×256×4 ≈ 4 MiB；每个橡皮触点 512×512×4 = 1 MiB；
  2. 新建纹理的首次绘制必须覆盖整个 surface（`first` 时 `BeginDraw(nullptr)`），所以每次新建（例如多指橡皮每个新触点、主栏扩容）要整面清一次 512² 或 4096×256；
  3. 手动合成路径的纹理同样按容量分配。

开调试框时：`showCapacity` 使更新区域、裁剪和手动合成脏区都按**容量**走（`UpdateTile` 的 `request`、`SetClip`、`LayerDisplayBounds`），所以开着蓝框观察时的开销比实际运行大，属于观察者效应。容量收紧后这一差别也随之变小。

## 6. 与本问题无关但相邻的事项

- 橡皮精灵纹理本身（渲染器缓存，≤1024² 带 mip）按规范只升档不降档，这是另一块纹理，不显示在蓝框里。是否也让它降档由用户决定。
- 父任务记录的 S3 ULW 尺寸回写问题与本任务无关。

## 7. 补充发现

- 形状编辑层每一块都会把**整个编辑场景完整画一遍**：`DrawLayerTile`（`Bar.ShapeEditor.cpp:2273`）只是平移、裁剪后调用 `Draw(dc)`。包络切成 N 块，每次更新就录制 N 遍完整的 D2D 绘制命令（GPU 侧被裁剪，CPU 侧不省）。拖动大图形时每帧如此。
- 桌面主栏（`Bar.RenderLoop.cpp:9685–9717`）的容量是**精确的所需尺寸＋2 px 余量**，动画包络事先算好，不按 2 的幂取整；回收用 `CanShrinkIdleBarBacking`（休眠、>2 倍、浪费 ≥256K 像素）。S3 design §扩容写的是“按 2 次幂档或 256 像素块只扩不缩，借鉴主栏 `CanShrinkIdleBarBacking`”——只借了回收门槛，增长却改成了 2 的幂，这是与桌面主栏不一致的地方。主栏能用大门槛，是因为它的容量本来就贴合；套在 2 的幂取整上，门槛就几乎不会触发。
- 橡皮精灵跨档烘焙耗时（S3 验收实测，Release ARM64）：128→256 约 1.5–3.8 ms，256→512 约 6.6–13 ms，512→1024 约 26–57 ms；≥256 的升档已有后台预烘焙。

## 8. 推荐方案（待用户裁定）

1. 通用容量规则（三类层共用，替换 `ResolveLayerCapacity` 的 2 的幂取整）：
   - 首次分配、休眠时：按内容精确尺寸（向上取到小步长，如 8 或 16 px）。
   - 活动中内容突破容量：按 `所需 × 1.25` 扩，扩容次数随尺寸成对数增长，不逐帧重建。
   - 收缩：层进入休眠时，容量超出贴合尺寸就收回；活动中某边小于容量一半时也收回（与 1.25 倍扩容形成滞回，不会来回抖）。
   - 代价：每次收回都要新建纹理并整面首绘一次（按贴合尺寸，开销与一次正常重画相当），只发生在动画或书写结束时。
2. 光标层：橡皮精灵的层容量按当前 `bounds` 计算，删去按烘焙档推算的 `ResolveEraserCursorLayerCapacity` 下限；其他光标直接用通用规则。
3. 形状编辑层：推荐先改成**单块贴合包络**。光栅面积与现在相同，但场景从画 N 遍变成画 1 遍，同时去掉 512 上限、多纹理和边缘块取整留白；改动只在 `ShapeEditorLayer::Update` 的切块循环。大图形时纹理仍覆盖透明内部（全屏图形约 20 MiB，仅编辑期间存在）；若之后实测大图形拖动仍吃力，再做“按内容精确分块”（浮条、面板、手柄、外框四边各一块，斜边退回外接框）。
4. 橡皮精灵纹理（渲染器缓存）：推荐本任务不改，保持只升档。它不在蓝框里，最多约 5.6 MiB（1024 档带 mip）；降档后再变大要重新烘焙（512→1024 一次 26–57 ms）。如需省显存，更合适的做法是“橡皮工具闲置一段时间后整个释放”，可另开小任务。

## 9. 纹理创建方面的两个问题（12-04 第二轮调查）

### 9.1 预备批次每次重画都新建整块纹理（较大）

- 主循环每一轮有层工作时都调用 `PrepareLayerWork`（`Draw3.DrawingController.cpp:36014`，DComp 与手动合成都走），对需要重画的块调用 `PrepareWorkUnit`（`Draw3.TransparentPresentation.cpp:3197`）。
- 其中 DComp 每个脏块都 `CreateSurface(capacity)` 新建 surface，再以 `first = true` 调 `UpdateTile`：`BeginDraw(nullptr)`，**整块容量清零**后再画（`PaintLayerTile` 清的是 `request` = 容量）。手动合成则 `PaintManualTile` 每次 `CreateTexture2D(capacity)` 新建纹理。随后 `ApplyLayer` 用新 surface 替换 visual 内容，旧的直接释放。
- 白板控件每个批次都把所有块标成 `redraw`，形状编辑每次更新也都标 `redraw`，所以**主栏动画、拖动形状时每帧都新建并整面清一次纹理**。光标在画布帧里由 `Present` 内的 `ApplyLayer` 就地更新（只更新 `extent`），只有纯光标轮次才走预备路径。
- 新建的原因是事务：候选必须与屏上已提交的纹理分开，提交被拒或画布先提交时，屏上旧画面不能被污染（代码注释“独立候选 surface 尚未挂到 visual”“候选只借用未重画的纹理”）。
- 影响：这条路径上**清零面积按容量算**，所以第 5 节“平时开销按内容算”只对就地更新路径成立；对控件和形状编辑，2 的幂容量确实放大了每帧的清零面积，再加上每帧一次分配。
- 推荐：每块保留一块“备用纹理”做双缓冲轮换——提交成功后被换下的旧纹理留作下一次候选，容量相同就直接复用（只清并重画 `extent`），容量变了才新建。事务语义不变：候选仍然不是屏上那块。

### 9.2 像素对齐的光标块每次更新都建临时纹理（较小）

- 位置：`DirectCompositionPresenter::UpdateTile`（`Draw3.TransparentPresentation.cpp:1740–1755`）。
- 条件：光标层中用 D3D 直接绘制、且需要 2×2 像素组对齐的块——激光笔尖，和带框的调试标记（`alignPixelQuads`）。它们的着色器用 `fwidth` 求覆盖率，`fwidth` 按 2×2 像素组求导，所以块原点必须落在偶数像素上，否则抗锯齿结果会和画布不一致（产生抖动）。
- DComp 的 `BeginDraw` 返回的是图集内偏移，偏移是奇数时就不能直接画进去。现在的做法是：每次更新都 `CreateTexture2D` 一张 `request` 大小的临时纹理，在偶数原点画好，再 `CopySubresourceRegion` 拷进 surface，然后丢掉临时纹理。
- 激光笔尖随笔尖亚像素位置每帧变化、每帧重画，所以使用激光笔时，只要图集偏移是奇数，就**每帧分配一张临时纹理**。偏移奇偶由 DComp 决定，可能长期是奇数。
- 推荐：presenter 按设备代次缓存一张可复用的临时纹理，尺寸不够时按新的容量规则扩、闲置时随层一起回收；每次只用其左上 `request` 区域，画完拷贝。行为与像素结果不变。

### 9.3 白板主栏没有动画包络

- 桌面主栏每帧预测动画终点，提前把容量扩到动画包络（`Bar.RenderLoop.cpp:9058–9140` `reserveAnimationEnvelope`），所以动画期间不逐帧扩容；安定后用 `CanShrinkIdleBarBacking` 回收。
- 白板主栏走托管帧路径（`Bar.RenderLoop.cpp:7548–7582`），`hosted->bounds` 只是当前帧各元素的并集，没有预测。要“动画中也和桌面完全一样”，需要把那套包络预测接到托管路径上。

## 10. Q4：白板主栏为什么没有桌面主栏的容量与动画包络（12-04 第三轮）

- 桌面主栏的容量逻辑**不在 UI3 里**。UI3 只提供求外框（`UI3.Envelope.cppm`）、曲线极值（`UI3.Animation.cppm:74`）这类基础件，没有容量、包络概念。
- 纯函数部分在 Bar 的窗口几何模块 `Bar.WindowGeometry.cppm`（文件注释“主栏窗口呈现事务、容量与视口几何策略”）：`ResolveBarWindowAnimationRange`（:66）、`ResolveBarWindowCapacity`（:443）、`BarWindowViewportController`（:506，动画期间只扩、idle 末帧收缩）。
- 把它们组合起来的部分——当前内容外框、哪些动画算“活动”（`reserveAnimationEnvelope`）、预测动画包络、视口、容量与回收——全部内联在桌面专用的 `BarRenderLoopCoordinator::CalculateDirtyAndDrawPresent`（`Bar.RenderLoop.cpp:7782` 起；9039–9718 行）。
- 第3步新增的外部帧入口 `RenderExternal`（7315–7703）只复用了 `SubmitTargetsAndLayout`（7498）和 `AdvanceAnimationsAndDeriveLayout`（7505），然后在宿主分支（7548–7582）把各元素**当前**矩形并成 `hosted->bounds` 就返回，从不调用 `CalculateDirtyAndDrawPresent`。所以包络预测、视口规则、脏区都没跟过来（已核实）。
- 任务文档里没有“有意不做”的裁定：父 prd 要求“与桌面主栏做法相同”，S5 design 只写了“块容量按内容扩展”，S3 design 把容量交给了通用层规则（2 次幂）。属于交接时的简化遗漏。
- 桌面主栏是两层：ULW 视口（蓝框，动画中按“当前内容 ∪ 预测包络”只扩，安定收回到内容 + 2 px）和 GDI 底图（横向预留、>2 倍且 ≥256K 才收）。白板的 DComp 层只有一层，**纹理边界就是蓝框**，对应桌面的**视口**规则。
- 包络预测的输入大多是通用的（各动画时间线、面板进度、主栏与面板的姿态区间）；桌面专用的是底栏吸附、任务栏边缘、显示器锚点、拖动表面等，宿主路径本来就固定为浮动、不拖动，这些分支不会生效。
- 最小接缝（推荐，满足“同一套逻辑”）：把 9081–9600 行的包络预测抽成协调器成员函数（桌面专用输入放可选参数，宿主传空），桌面与宿主共用；宿主在 `HostedBarFrame` 上多给出 `reserve`（bounds ∪ 预测包络）与 `animating`；Draw3 控件层按桌面视口规则定容量：动画中只扩到 `reserve`，末帧收回到 bounds + 2 px。约移动 520 行、新增 40–60 行；风险中等（桌面主栏有像素基准与吸附自检把关）。不推荐只在宿主侧另写一份精简包络（重复逻辑）。
- 翻页控件：PPT／桌面版有自己的只扩底图（`PageControl.cppm:1276 ResolveStableBackingSize`），白板版 `WhiteboardPages::Prepare` 只给当前外框。翻页没有复杂动画包络，按通用规则（动画中 1.25 倍、末帧贴合）即可。
- 未核实：宿主路径预测前图形按钮与图形属性面板的姿态继承是否已同步；粗细预览弹窗预留模式在宿主路径上的更新时机。

## 11. 第三步中的同类问题（12-04 第三轮排查，均已抽查代码）

### 11.1 重画范围过大

- **白板主栏每批整块重画，丢了脏区。** 宿主绘制的 `FrameTransaction` 裁剪就是整个包络 `externalBlock_`（`Bar.RenderLoop.cpp:7601`），非宿主分支才按登记的脏区裁剪（7671–7678，生产中只有测试走）。悬停点光、按钮动画期间每批整幅光栅化。
- **控件三块每批全部标重画。** `WhiteboardControlsHost.cpp:426–430、535–539` 给主栏、左右翻页统一 `redraw = true`；翻页的 damage 在 `Bar.Scene.cpp:1211` 被直接丢弃。主栏任一动画会连带重画两块翻页，反之亦然；翻页加载转圈会带着主栏一起重画。
- **形状编辑层悬停也整片重画**（`ShapeEditorLayer.inl:200–221`，只要 `NeedsPresent` 就全部块重画），与“每块画整场景”叠加。
- **形状编辑层每块都结束一次 UI3 帧**（`shapeDrawEnded` → `NotifyExternalEndDraw` → `NotifyFrameEnded`），导致文字格式缓存被按块清空重建、柔光遮罩的“连续 8 帧”计数凑不满。改为单块后自然消失。
- **活动结束多一次提交。** `UpdateSleepFrames` 设 `finalFrame` 不看调试开关（`PresentationLayers.h:282`），`TileChanged` 却把它算作变化，每段活动结束都多一次层提交（DComp 多一次 Commit；手动合成多合成并呈现一次该区域）。

### 11.2 每次绘制都新建的小对象

- `DrawD2DToSurface`／`DrawD2DToTexture`（`Draw3.Renderer.cpp:478`）每次都 `CreateBitmapFromDxgiSurface` 并 `ClearState`；手动合成每次呈现都给后备缓冲新建一张 D2D 位图（`TransparentPresentation.cpp:3898`）。
- `DrawCursorTile`（`RendererPrimitives.cpp:316`）每次都 `CreateRenderTargetView`；激光尖每帧都画。
- 手动块每张纹理有两张 D2D 位图（绘制用一张临时的，合成用 `BindBitmap` 缓存的一张）。
- 状态指示器每次绘制都新建几何、渐变画刷并 `PushLayer`（`Bar.StatusIndicator.cpp:523–635`）；主栏整块重画时随之每批发生。
- 调试框每块每个损伤矩形都新建画刷（仅调试）。

### 11.3 较大的常驻资源与生命周期（设计层面）

- **手动合成的 `cleanCanvas` 是整张后备缓冲尺寸的副本**（`TransparentPresentation.cpp:3089`），只要有一个小光标可见就分配（4K 约 33 MiB），隐藏后再保留 3 秒；白板手动合成路线下常驻。仅 Win7／无 DComp 路径。
- **白板最小化时**交换链与全部尺寸相关资源（后备缓冲、L0/L1/L2 等）不释放。
- **形状编辑层每次选中都冷启动**：退场后 `shapeLayer.reset()`（`DrawingController.cpp:36201`），下次选中重新解析全部图标 SVG、颜色轮 PNG，新建渲染器、遮罩 DC 与模糊 effect。
- **窗口尺寸变化时丢弃控件设备资源**（`ProcessPendingResize` → `invalidateControls()`），D2D 设备并未变化；`RebindRenderer` 先按旧尺寸建一套尺寸相关资源，再立即 `Resize` 到新尺寸。白板无边框，主要在换显示器、旋转、DPI 变化时触发（待实测是否存在拖动改尺寸）。
- 每个 UI 渲染器（主栏、两块翻页、编辑器）各自懒建一套遮罩 DC、模糊 effect 与遮罩缓存（每个上限约 4 MiB），未共享（未逐行核实）。

### 11.4 核实过没有问题的点

- 设备代次相关的 UI 缓存只在设备代次变化时重建，不会每次附着都重建。
- 光标纯移动只改 DComp 偏移，手动模式下复用纹理。
- 白板背景（点阵、网格）没有逐帧 GPU 分配；环境切换后旧会话会被移除，不常驻。

## 12. 第四轮：桌面是否也受影响、优化方案、包络抽到 UI3（12-04）

### 12.1 重画范围问题在桌面上的情况

- **桌面主栏不受影响**：走自己的 ULW，`CalculateDirtyAndDrawPresent` 用 `DirtyRegionTracker` 按登记的键解析脏区（`Bar.RenderLoop.cpp:9788–9935`），点光变化也按 `PrimaryLight`／`CursorLight` 键登记边框损伤（8490–8515）。只有映射变化、alpha 整窗等少数情况才整窗重画。
- **PPT 翻页不受影响**：桌面版按 `scene.PendingDamage()` 局部重画、无变化时早退（`PageControl.cpp:1568`）。
- **桌面上同样受影响的**：形状编辑层与光标层——S3 起桌面也用 Draw3 的同一套层（SelectionOverlay ULW 已删除），所以 512 分块、每块整场景重画、悬停整片重画、预备批次每次新建纹理、末帧多提交，在桌面形状编辑与光标上同样存在。
- 只在白板受影响的：主栏宿主路径丢脏区、控件三块全部标重画。

### 12.2 重画范围的方案

1. 层块带损伤矩形：`LayerTile` 增加块内 `damage`。`redraw` 为假且 `damage` 为空时不光栅；`damage` 非空时只清并重画这一区域（`BeginDraw(&damage)`、`PaintLayerTile` 按 damage 裁剪）。新建纹理或容量变化时仍整块绘制。
2. 主栏宿主路径复用桌面的脏区解析（同一个 `DirtyRegionTracker::ResolveDamage` 与点光边框损伤），而不是现在外部帧里那段简化判断；`FrameTransaction` 用解析出的脏区裁剪。
3. 翻页块用 `PendingDamage()`（现在在 `Bar.Scene.cpp:1211` 被丢弃），控件三块各自判断要不要重画。
4. 形状编辑器没有脏区登记：改为单块后每次只画一遍，先整块重画；悬停这类小变化的局部重画留作以后（需要给编辑器补登记）。
5. 与备用纹理轮换的配合：备用纹理停在**上上一帧**，局部更新必须覆盖“上一帧 ∪ 这一帧”的损伤（与 flip 交换链做法相同，手动合成已有同样处理）；备用纹理容量不同或内容无效时整块重画。

### 12.3 每次绘制都新建小对象的方案

- **D2D 目标位图缓存**：按（底层 `ID3D11Texture2D`，D2D 设备代次）缓存。DComp 的 `BeginDraw` 返回图集表面，可用 `IDXGISurface2::GetResource` 取到底层图集纹理（光标路径已在用），用图集偏移做变换；子资源不为 0 时退回现在的做法。用小 LRU（约 8 项），设备代次变化或层释放时清空。手动合成的后备缓冲位图同理（flip 交换链 buffer 0 固定）。
- **手动块只留一张位图**：创建时带 `TARGET`、不带 `CANNOT_DRAW`，绘制与合成共用，随纹理（含备用纹理）一起存活。
- **光标 RTV 缓存**：随手动块纹理保存；DComp 图集按（纹理，子资源）放进同一个 LRU。
- **`ClearState`**：先加计时，若可观再改为只解绑实际用到的输出与着色器资源槽；不先改。
- **状态指示器**：几何按（尺寸，圆角，缩放）缓存，渐变画刷按颜色缓存。
- **调试框画刷**：缓存（仅调试）。
- 验证：层诊断计数增加“位图创建／RTV 创建／临时纹理创建”次数，断言连续更新时不随帧数增长。
- 备选（不推荐本轮做）：Win8.1+ 用带 D2D 设备的 DComp 设备，`BeginDraw` 直接返回 `ID2D1DeviceContext`。更干净，但要改 presenter 创建并保留 Win8.0 回退。

### 12.4 包络逻辑抽到 UI3（用户裁定）

- 第三套同类逻辑：组件页主栏预览的“相机”（`Bar.ContentInstance.cpp:3307–3366`）用 `UiGetCurveExtrema(EaseOutBack)` 自行推算 More 与三个面板展开后的峰值范围，宽度与上方预留只增不减——与桌面的包络预测是同类计算，各写各的。
- 分层建议：
  - **UI3（通用）**：动画值区间（当前→目标，按曲线极值）、矩形区间合成、包络构建器；容量／视口策略（动画中只扩、末帧收回到内容 + 余量、回收门槛、小步长与 1.25 倍余量两种模式）。把 `Bar.WindowGeometry.cppm` 里与窗口无关的部分（`ResolveBarWindowAnimationRange`、`ResolveBarWindowAnimatedRect`、`BarWindowViewportController` 的通用部分）移入 UI3。
  - **Bar（场景相关，但只有一份）**：主栏有哪些元素、哪些动画算活动、各面板的展开目标——一个函数，桌面、白板宿主共用；桌面专用的吸附、任务栏、显示器锚点作为可选输入。
  - **Draw3**：控件层用 UI3 的视口策略；形状编辑与动态光标用 UI3 的“1.25 倍扩、休眠或减半收”策略；固定光标贴合。
- 组件页预览：相机的“取峰值包络”可以改为调用同一个 Bar 包络函数的“展开目标”接口。本任务只把接口设计成可复用，迁移留作组件页后续任务（`12-01-component-page-layout-refine` 或另开）。

## 13. 第五轮：还有哪些能力应收口到 UI3（12-04，三路调查，关键点已抽查）

### 13.1 脏区与调试框

- UI3 已有登记器两套：`DirtyRegionTracker`（`UI3.DirtyRegion.cppm:31`）与 `VisualDirtyRegistry`（`UI3.VisualDirty.cppm:139`），以及调试框颜色、`ResolveDebugFrameRect`、`ResolveDebugDamage`（`UI3.DirtyRegion.cppm:353–435`）、`DebugFrameSleepLatch`（`UI3.FramePacing.cppm:277`）。登记器本身不缺。
- **宿主主栏复用不了桌面脏区的真正原因**：桌面固定视觉键的 `Observe` 段（`Bar.RenderLoop.cpp:8155–8990`，约 840 行）写在 `CalculateDirtyAndDrawPresent` 里，宿主路径从不执行，直接调 `ResolveDamage` 得到的范围不完整。面板登记表的 `visualPanels.Prepare()` 在 `SubmitTargetsAndLayout` 里，宿主路径已经会执行。
- 重复：
  - 解析策略（未分类整窗兜底、空 damage 兜底、整窗替换）：桌面主栏约 65 行（9880–9945）、PPT 翻页约 55 行（`PageControl.cpp:1567–1620`）。1 px 保活只为 ULW 节拍服务，不抽。
  - 调试框描边三份：Bar `DrawBarDebugFrames`（7052）、PageControl 内联（1633，蓝色写死 120/255，未用 UI3 常量）、Draw3 `DrawTileDebugFrames`（1552），约 100 行；“上一帧框／文字／窗口范围 + 刷新待定 + 末帧锁存”状态维护两份（Bar、PageControl）。
  - 设备丢失判断逐字相同两份：`IsBarSharedDeviceLost`（`Bar.PresentDecision.cppm:87`）、`IsDeviceLost`（`PageControl.cpp:1463`）。
- 外部宿主没有统一的“本帧损伤”契约：`BarPageSurface` 有 `PendingDamage`，`HostedBarFrame` 只有 bounds，`ShapeEditorSurface` 只有布尔 `presentPending`，Draw3 `LayerTile` 只有 `redraw`。
- 设置窗口本身是 ImGui，不在范围内。

### 13.2 光影

- UI3 已有 `LightingStateMachine`（分别报告主光、点光是否变化）、共享光照发布订阅、`ResolveLightBorderDamage`。
- 重复：点光影响范围公式三份（`UI3.Lighting.cpp:54–82`、`UI3.Renderer.cpp:491–517`、`NeedsLightingUpdate` 内 lambda），且 Renderer 版点光少了一个判断，已经不一致；“光照是否变化”比较四份；推进加应用的胶水两份；鼠标采样三种实现，抑制规则各不相同。
- 光照变化的损伤：只有桌面主栏按主光／点光两个键精确登记；桌面翻页点光精确、主光整块；**白板主栏、白板翻页、形状编辑器在光照变化时都整块重画**；组件页预览不报损伤。
- **正确性问题（已核实代码，需实机确认现象）**：全仓只有桌面主栏发布共享光照（`Bar.RenderLoop.cpp:6296`）。白板翻页与形状编辑器订阅的是这份全局共享光照，所以在白板里它们的点光、主光来自桌面主栏，而不是白板主栏；白板主栏的点光也不随接触抑制（`UpdateMouseLighting` 调用处未判断 `inContact`）。
- 主题明暗权重：主栏按动画过渡，翻页、形状编辑器、预览直接跳变，白板里视觉不一致（整面变化，对局部重画价值低）。
- 遮罩 DC、模糊 effect、遮罩缓存按渲染器实例各一套；涉及多线程 D2D 上下文，不建议共享。

### 13.3 动画计算与预测

- UI3 只有曲线极值、值对象，没有“当前→目标的取值范围”这一层。
- **动画峰值／包络有 7 种各写各的算法**：桌面主栏按段精确计算（`Bar.WindowGeometry.cppm:46–91`）、橡皮弹层相位网格（`Bar.EraserAttributeMotion.cppm:43`，预览也调用）、预览绘制面板 `peak²`、预览 More `reserveFor`、主栏宽度经验系数 ×1.06、状态指示器自带 Back 曲线副本与手写 `EnterPeakScale=1.12`（`Bar.StatusIndicatorModel.cppm:50,90`）、粗细弹窗。同一面板在桌面与预览上算出的包络可能不同。
- **“是否在动”没有统一抽象**：桌面主栏三份平行清单（推进约 130 行、收集约 38 行、预测包络约 35 行），后两份已不一致；属性面板、形状编辑器、翻页各自汇总。主栏的推进入口本身已带属性角色标签，可在推进时按标签累计。
- **面板开合 motion**：Bar 内的 `EraserSurfaceMotion`／`BarAttributePanelMotion` 已被橡皮、撤回、图形属性、白板菜单、形状编辑器共用；UI3 自带的 `Panel` 分区（`UI3.Panel.cppm`，含同类 motion）经 UI3 总模块 `export import :Panel` 再导出（`UI3.cppm:16`），但产品代码没有调用其中的动效接口（更正：最初写成“没有任何地方导入”不准确，规划审核指出）。换边时长与换边状态机在橡皮、撤回中逐字重复（各约 25 行），图形属性是简化版；回弹峰值约束在形状编辑器与图形属性各写一遍。
- **到期与唤醒**：`PageLoadingDeadline` 实际已是通用的一次性 deadline，被主栏悬停提示与 PPT 空闲复用，但名字和模块误导；另有三种手写唤醒，“无”的表示各不相同（`{}`、`max`、`optional`）。settle 上下文构造至少重复 6 处，`dt ≤ 0` 首帧守卫至少 4 处；翻页自算 dt 未用 `FrameAnimationClock`。
- 不应进 UI3：Draw3 的层时钟、工作预算、层休眠锁存（画布调度）；形状编辑器的指针预测与取色器摆放；主栏底部吸附相关的 spring 与业务几何；翻页的位图上限策略。

### 13.4 收口建议与归属

| 能力 | 放进 UI3 的形态 | 迁移对象 | 归属建议 |
| --- | --- | --- | --- |
| 表面损伤契约 | `SurfaceDamage{local, full, revision}` + Prepare／Commit／Retain 约定；`LayerTile.damage` | 宿主主栏、白板翻页、形状编辑器（先报整块） | B |
| 帧损伤解析策略 | `ResolveFrameDamage`（未分类兜底、整窗替换、空兜底） | 桌面主栏、PPT 翻页、宿主主栏；Bar 的 Observe 段拆成独立函数供宿主调用 | B |
| 光照损伤 | `LightDamageResolver`（统一影响范围公式与变化比较）+ `SurfaceLighting`（推进、应用、报损伤） | 宿主主栏、翻页、形状编辑器（去掉“任何光照变化都整块”） | B |
| 光照域 | 按窗口的光照域，白板主栏发布、白板翻页与编辑器订阅；接触抑制 | 白板 | B（先实机确认现象） |
| 调试框 | `DebugOverlayState` + `DrawDebugFrames` | Bar、PageControl、Draw3 描边 | B |
| 取值范围预测 | `UiPredictRange`、`UiCurveSweep`、`UiAnimatedRect` | 桌面与宿主主栏 | A（已定） |
| 面板 motion 与包络 | `UiPanelMotion`、`UiSurfacePose`、`UiSideSwitchPlan`、`UiPanelEnvelope`；删除未用的 UI3 `Panel` motion | 橡皮、撤回、图形属性、白板菜单、形状编辑器、预览、状态指示器 | 新子任务 D |
| 活动累计 | 推进时按属性角色标签累计，替代三份清单 | 桌面主栏 | D |
| 到期与 settle | `UiDeadline`（由 `PageLoadingDeadline` 改名）、统一“无”的表示与 `Min` 汇总、settle 上下文工厂、零 dt 守卫、翻页改用 `FrameAnimationClock` | 主栏、属性面板、形状编辑器、翻页、白板控件宿主 | D |
| 其他小项 | 设备丢失判断去重、指针点光采样器、主题明暗权重过渡对象 | — | D（低优先级） |
| 呈现重试策略 | `PresentRetryPolicy` | Bar、PageControl | 只记录 |

## 14. 规划审核（Codex，2026-12-04）

- 模型：`gpt-6.2-sol`，high，`service_tier=default`，只读；结论“修改后开工”；报告原文见 `research/review-plan-codex.md`。
- 主 Agent 核实了三条阻塞的代码证据（`ApplyLayer` 在 Commit 前换挂 surface；`Submit` 无变化提前返回、锁存不推进；`:Panel` 经 `UI3.cppm` 再导出），全部属实。
- 采纳并已写回各 design：
  - A：备用纹理受理后才交换所有权（A §6，含两级延迟的后备方案与用例）；无像素变化的休眠推进（A §8）；容量两轴独立、idle 不取整、设备上限截断（A §2）；保留共享精灵升档的重画触发（A §3）；宿主测量前同步继承与坐标约定（A §4.2）。
  - B：按纹理已绘修订合并损伤历史、绘制回调收到实际请求区（B §2）；批次准入、光栅判定、三种收尾拆开接线（B §4）；光照域覆盖订阅与环境退出、白板隐藏主按钮要查真实可见性、发布在平移确定后、接触抑制按桌面“离开再进入”规则（B §5.2）；形状编辑器光照验收口径修正（B §5.1 与 PRD）。
  - C：后备缓冲位图在 `ResizeBuffers` 前释放；资源身份不用裸指针；DComp 图集缓存需用例证明后才启用（C §1–§3、C2b）；手动单位图的合法用法；状态指示器缓存键补全。
  - D：UI3 接口用通用几何类型；保留“完整段”与“相位续接”两种极值语义；`1.12` 是布局预留单独评估；补逐帧对照；`Panel` 删除范围（D §1、§3）。
  - 顺序：严格 A → B → C → D 合入（父 prd 任务地图）。
- 不采纳：无。
