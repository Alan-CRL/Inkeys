# Runtime and Rendering

## Ownership And Flow

`main.cpp` 的初始化顺序是：

1. 创建 `ContactInputCoordinator`
2. `WindowController::Initialize` 创建隐藏窗口，随后把 coordinator 绑定到窗口控制唤醒
3. `InitializeGraphicsDevice`
4. `TransparentPresentationController::Initialize`，内部初始化 `InkRenderer`
5. `RealTimeStylusInput::Initialize` 启用同步 RTS 插件
6. `DrawingController` 创建，先提交透明画布并显示窗口，再进入消息循环

不要交换窗口、设备、交换链和 renderer 的依赖顺序。`TransparentPresentationController` 保存对 `GraphicsDeviceResources` 和 `InkRenderer` 的非拥有指针，调用者必须让这些对象覆盖 presenter 生命周期。

退出时先停止 RTS 并解除 `WindowController` 的 coordinator 指针，再销毁 coordinator。RTS 的 COM 对象只由完成 MTA 初始化的主线程创建、禁用、移除插件并释放。

## Input And Thread Boundary

`WindowController::HandleWindowMessage` 将 resize、FIFO Canvas command、全量呈现、DWM 变化和退出发布给绘制线程。主循环通过 `Consume*` 或 `TryDequeueCanvasCommand` 消费请求。

- 窗口回调不重建 D3D 资源。
- `pendingResizeWidth_/Height_` 先写入，`resizeRequested_` 最后 release 发布。
- `DrawingController::ProcessPendingResize` 在绘制线程依次 resize renderer、resize presenter，两个步骤都成功后才 `CommitSize`。
- RTS 同步回调只完成 packet 解析、contact 状态发布和唤醒，不调用 D3D、presenter 或 stroke modeler。
- 活动 Touch 跟手平移中的 Pen suppression 是跨层生命周期契约：RTS/绘制层不得建笔，窗口层不得发布接触光标或绑定触觉；状态必须锁存到同一 Pen 的 Pointer/RTS 终态，不能只在合成前隐藏像素。
- 控制请求先写 sticky 原子标记，再通过 coordinator 队列唤醒；消费方在阻塞前二次 dequeue，避免清 pending 与入队交错造成丢唤醒。
- 无活动 contact 时使用 blocking dequeue；活动 contact 仍按帧更新停笔预测。
- Down、Up/Cancelled 和控制请求递增 wake generation 并触发 Win7 可用的 event；Move 只更新合并快照，不把 240Hz packet 变成无界帧驱动。RTS/`WM_POINTER` 的 Pen Contact cursor 同样只覆盖最新 mailbox，不逐包发布 render/control wake；Hover、Canvas command 与终态继续按原路径唤醒。
- contact slot 的 `writerLatch_` 只在对象初始化时为 clear，跨 generation 复用不得重置；只有实际取得 latch 的调用可以释放，避免旧 generation Move 与新 writer 形成 ownership ABA。
- 绘制线程使用 `THREAD_PRIORITY_ABOVE_NORMAL`，活动末段按 QPC deadline 核对 wake generation；完全空闲仍阻塞在队列 semaphore，不自旋。

## Tool State

单笔兼容路径在 `WM_LBUTTONDOWN` 时复制工具。多 contact 路径只在空闲批次的首个 Down 读取 1/2/3/4 选择，并把同一工具锁定到该批所有 contact；活动期间的选择只影响下一批。

当前行为：

| Tool | Width | Prediction | Width mode | Live layer |
|---|---:|---|---|---|
| Pen | 5px base; hardware 1–7px | active configured mode | per-device fixed/simulated/hardware | real tail + prediction + taper |
| Highlighter | 6.25×50px fixed vertical nib | enabled from Down | fixed | rectangle sweep primitives, no taper |
| Eraser | fixed 50px; speed 20–200px | disabled | fixed/speed OC | real points directly committed to L1 |
| Laser | 5px solid (1.67px core) + 5px diffuse/side | active configured mode | Pen laser pressure; Mouse/Touch fixed | stable premultiplied color + per-stroke coverage scratch, never L2 |

这是当前实验实现。预测时长、目标帧率、笔宽、live-tip 和几何阈值默认都是实验参数；只有公开接口、持久化格式或明确兼容要求已经依赖某值时，该值才升级为兼容契约。

## Scenario: Speed Eraser OC

### 1. Scope / Trigger

修改 `EraserWidthMode`、`SpeedEraserOcController`、橡皮 Hover/Contact cursor、断触续接或动态 Stored Eraser 宽度时，必须应用本节。

### 2. Signatures

- `EraserWidthMode { Fixed, Speed }`、`WindowController::ActiveEraserWidthMode/ActiveEraserWidthModeRevision`
- `StrokeWidthMode::SpeedEraser`
- `SpeedEraserOcController::{Reset, UpdatePosition, Advance, PauseForReconnect, ResumeFromReconnect, Diameter, TargetDiameter, NeedsAnimation}`
- `SpeedEraserWidthInterval`、`InterpolateSpeedEraserDiameter`
- `IsInterruptedStrokeReconnectIdentitySupported`

### 3. Contracts

- `3` 只选择 Eraser；仅选中 Eraser 时，非自动重复的 `C` 在固定 50px 与笔速模式间切换。每次切换必须递增原子 revision，即使绘制线程只观察到 `Speed→Fixed→Speed` 的最终 Speed，也必须淘汰旧 Hover OC。
- 空闲批次首个 Down 同时锁定工具、Eraser mode 和 mode revision；同批后加入 contact、活动 runtime 与断触候选沿用该快照。Fixed 批次在接触中切换 Speed 后，几何和 contact cursor 都不得读取 Speed Hover lane。
- OC 的运动窗口为最近 64ms 的累计 DIP 路程；原始像素位移先除 `dpiScale`，小于 0.25 DIP 的抖动累计到有效段。`0.75/3/24 DIP` 映射到 `20/50/200px`，输出宽度继续是物理像素。
- 增大按 900px/s；减小目标至少低 4px 才进入候选，但进入后必须能精确释放到目标。新的一致方向运动使用 60–90ms 确认，没有新运动或方向不明使用 110–140ms；回落按 500px/s，大尺寸先到 50px 并稳定 60ms。
- 达到 135°、旧窗口至少 3 DIP 且 110ms 内反向累计 1.5 DIP 才启动转折保护；保护最长 120ms、连续硬上限 160ms，消费后再移动 8 DIP 才能重装。持续短幅往返最终仍须恢复，稳定后 `NeedsAnimation` 必须为 false。
- 每个 Touch runtime 独占从 20px 开始的 OC，并按累计 `0–8/8–20/20–32 DIP` 逐级开放 `20/50/200px` 上限。Mouse、普通 Pen Eraser、倒转 Pen Eraser 使用三条独立 Hover lane；Down 复制匹配 lane，正常 Up 只在 revision 未变化时交回。
- Hover handback 只接受 `sample.qpc >= Up qpc` 且落在有界窗口内的新样本；旧 mailbox 样本不得重新初始化 lane。Hover 静止时只在 OC 尚未收敛期间按帧推进，收敛后必须回到 blocking dequeue。
- Touch 与倒转且实际工具为 Eraser 的 Pen 可进入断触候选；普通 Pen 和 Mouse 不可进入。候选期间 OC 冻结全部时间基准，成功续接时平移 QPC 基准并加入桥接 DIP；NaN/Inf/非法 scale 必须无副作用拒绝。
- Speed Eraser 禁用 prediction、L0 taper 和实时笔锋；每次原始输入间的模型点按模型时间插值 OC 直径，真实点直接提交 L1。逐点半径必须原样进入 Stored Stroke、history footprint、Undo/Redo、页面重放和 cursor 旧/新 dirty bounds，不修改 GPU/HLSL 点格式。

### 4. Validation & Error Matrix

| Condition | Required behavior |
|---|---|
| 非 Eraser 工具按 `C` 或按键自动重复 | no-op，不改变 mode/revision |
| 活动批次中切换 mode | runtime 几何、cursor 与断触身份继续使用 Down 时 revision |
| 64ms 窗口清空且直径残留在 20–24px | 按 500px/s 收敛到 20px，随后 `NeedsAnimation=false` |
| 真实折返满足角度/路程/时限 | 取消本次减小并有界保宽；未重新移动 8 DIP 不得再次保护 |
| Hover handback 收到早于 Up 或晚于 deadline 的样本 | 拒绝继承；后续新样本从 20px 初始化 |
| reconnect bridge 含 NaN/Inf 或 `dpiScale<=0` | OC 暂停态、直径、位置和时间基准均保持不变 |
| 普通 Pen 或 Mouse Up | 立即完成，不进入 reconnect 候选 |
| Touch 点按/短划 | 由累计启动路程限制直径，不得因瞬时高速度直接放大到 200px |

### 5. Good / Base / Bad Cases

- Good：Mouse Hover 已形成 120px OC，Down 首点继承同一尺寸；倒转 Pen 断触 50ms 后桥接并继续原 OC，Stored Stroke 保留逐点宽度。
- Base：Fixed 模式始终为 50px；Touch 点按为 20px；普通 Pen/Mouse 物理 Up 立即完成。
- Bad：用窗口首尾位移估速、在每个转折点直接缩到 20px、多个 contact 共用一个 OC、或 mode 切换后改写活动 runtime。

### 6. Tests Required

- 覆盖不同 DPI 与 60/120/240Hz 的非封顶轨迹、900/500px/s 速率、两类确认窗口、135° 折返、硬上限、8 DIP 重装和非整步长最终恢复到 20px 后零动画。
- 覆盖 Touch 启动上限、双指隔离、三条 Hover lane、快速 mode revision 往返、Up 前旧样本拒绝、Hover→Down 连续和 Fixed 批次 cursor 锁定。
- 覆盖 Touch/倒转 Pen 续接冻结与桥接、普通 Pen/Mouse 拒绝、非有限重连输入，以及动态半径的模型插值、Stored/重放和 dirty bounds。

### 7. Wrong vs Correct

Wrong：`每帧瞬时速度 -> 转折点速度为 0 -> 立即缩小`，或 `C 切换 -> 所有活动/候选 runtime 改用新模式`。

Correct：`64ms DIP 累计路程 -> 非对称确认/释放 + 有界转折保护 -> 每 runtime 独立 OC`；mode/revision 只在批次首个 Down 锁定，Hover lane 只服务匹配的新批次。

## Scenario: Analytic Line And Rounded Rectangle Tools

### 1. Scope / Trigger

修改 `Q/W/E/R` 工具选择、Shape 活动态、解析几何、Stored Shape、dirty bounds、history footprint 或首次 L2 提交时，必须同步应用本节与 [CPU/GPU Contracts](../shaders/cpu-gpu-contracts.md)。

### 2. Signatures

- 当前已集成产品 `Draw3.WindowControl.cppm` 的 `DrawingTool { Pen=0, HardPen=1, Highlighter=2, Eraser=3, Laser=4, SolidLine=5, DashedLine=6, OutlineRectangle=7, FilledRectangle=8 }`。旧独立 demo/早期提交的数值不能用于当前产品；传输和断触身份判断应使用枚举值，不留硬编码整数。
- `StoredInkType { Pen=0, Highlighter=1, Eraser=2, SolidLine=3, DashedLine=4, OutlineRectangle=5, FilledRectangle=6 }`
- `ShapePrimitiveKind { SolidLine=16, DashedLine=17, OutlineRectangle=18, FilledRectangle=19 }`
- `ResolveShapeLiveEndpoint(predictedResults, modeledEndpoint, hasModeledEndpoint, rawEndpoint)`
- `FinalizeStoredShape(primitive, style) -> optional<InkStroke>`
- `DrawShapePrimitives(primitives, kind, color, operatorKind)`
- `RectFromShapePrimitive(primitive, kind, width, height)`
- `BuildStrokeTileFootprint(stroke, visibleBounds)`

`StoredInkType` 是持久化数值协议，`ShapePrimitiveKind` 是 CPU/HLSL 数值合同；这两者的既有值不得重排，shader `0..15` 不复用于 Shape。`DrawingTool` 是当前运行期工具身份，其具体值以产品模块定义为准；不要把它与 UInk 的 `StoredInkType` 混为同一序列化合同。修改其值时须同步核对 Bridge、Host、Controller、断触续接和测试。

### 3. Contracts

- 空闲批次首个 Down 锁定所选工具；`Q/W/E/R` 只影响下一批。四种 Shape 使用 Pen 的 `5px` 基础直径、颜色、圆形 cursor 和触觉，不读取压力、倾角、笔锋或 taper；倒转 Pen 仍可按既有规则覆盖为 Eraser。
- 原始 Down 坐标永久作为起点。活动终点依次选择最后一个有限 prediction、最后建模点、最后原始输入；非有限候选必须回退。原始 Up 坐标强制覆盖最终终点，不能由 modeler/prediction 再修改。
- 每个活动 Shape 只保存固定 primitive、kind、原始/建模末点和少量标志。`modeledResults`、`predictedResults` 仅作预留 scratch，提取末点后清空；不得生成真实路径、可变宽度点列、笔锋或 L1 稳定前缀。
- 活动 Shape 完整绘制在共享 L0。仅当所有活动 L0 内容都是 Shape 且全部末点稳定时才可保留既有 L0；任一 Shape 变化或 Pen/Highlighter live 内容需要刷新时，先把 L0 清为单位操作，再按 kind 批量重放全部活动 Shape。同类 contact 在容量允许时只提交一次 `Draw(6 * count)`。
- Resize、contact 完成和 Cancel 后通过活动层全量重建恢复仍活动 Shape。Cancel 只脏化旧/新 L0 bounds 并丢弃对象；不得追加文档、RenderItem 或 L2 像素。
- 实线是圆头胶囊；虚线由 pixel shader 解析为中心线 `4 * width` 实线段、`6 * width` 空隙和圆头，使圆头侵占后的可见线段与可见空隙接近 `1:1`，不在 CPU 展开短划。矩形先规范化任意方向对角点，使用 `4 DIP * dpiScale` 圆角并钳制到短边一半；Outline 边界居中，Filled 不附加边框。
- 完成 Shape 恰好保存两个同宽 `StoredInkPoint` 和 Pen 颜色/透明度。零长度 Line 合法并重放为圆点；宽或高为零的 Rectangle 非法。首次落定顺序保持 `Finalize -> AppendStroke -> AppendRenderItem -> raster appended Stroke -> capture preimage -> resolve L2`，页面恢复、冷重建和 history tile 也必须调用同一个 `DrawStoredStroke` 入口。
- Line footprint 使用扩宽线段；OutlineRectangle 只遍历四边；FilledRectangle 覆盖完整规范化面积。pixel bounds 与 dirty bounds 都包含半线宽（Filled 除外）、AA padding、裁剪和反向拖动。

### 4. Validation & Error Matrix

| Condition | Required behavior |
|---|---|
| Predict 失败或最后 prediction 为 NaN/Inf | 清空 prediction，回退最后有限建模点；仍不可用时使用原始输入 |
| Model Update 失败 | 保留原始末点；Up 仍能用原始坐标完成有效 Shape |
| 原始 Up | 无条件成为 Stored 第二端点；旧 prediction 不得写入文档 |
| 零长度 Solid/Dashed Line | Stored 有效，shader 输出一枚线宽圆点 |
| Rectangle 宽或高为零 | `FinalizeStoredShape`/`InkStroke::IsValid` 拒绝，不产生 history 项 |
| Cancel | 清除旧 L0 可见区，不追加 Stroke/RenderItem，不 resolve 到 L2 |
| Shape-only 稳定帧 | 不清理、不上传、不重复 draw L0 |
| 稳定 Shape 与移动 Pen/Highlighter 并存 | 共享 L0 重建并重放普通 live 内容及全部活动 Shape |
| renderer Map/Draw 失败 | Stored 文档对象保持真值，栅格失败沿用 history 诊断/恢复路径 |
| 极端但有限坐标 | 文档保留原值；无法精确量化时 history 使用保守可见 footprint |

### 5. Good / Base / Bad Cases

- Good：多支同类 Shape 共享一次上传/Draw，另一支 Pen 移动时仍完整重放 Shape；Up 后撤回、翻页和 resize 都从两个 Stored 点恢复相同解析几何。
- Base：反向拖动的小矩形把 `4 DIP` 圆角钳制到短边一半；零长度虚线显示圆点。
- Bad：把拖动路径保存成点列、把 Shape 稳定前缀提交到 L1、CPU 生成每一段 dash，或为了保留稳定 Shape 而跳过共享 L0 中普通笔的刷新。

### 6. Tests Required

- 静态断言三组 enum 数值、`sizeof(ShapePrimitive)==32`，并核对 HLSL `16..19` 分支和 `Draw(6 * count)`。
- 单元测试 prediction -> modeled -> raw 优先级、NaN/Inf 回退、原始终点强制覆盖、反向矩形、`4 DIP` 圆角钳制、`4:6` 中心线虚线比例和 Shape dirty bounds。
- 文档测试覆盖四种 Stored 类型、严格双端点/同宽/正宽、三点拒绝、零长度 Line 合法和退化 Rectangle 拒绝。
- history 测试覆盖扩宽 Line、四边 Outline、完整 Filled 内部 tile、反向拖动、AA padding 和可见区裁剪。
- `--drawing-perf` 在 scratch/batch 预留后反复清空 modeled/predicted 长度并重建同类批次，断言零分配、容量稳定和有限终点；GPU 批量调用仍以 renderer 静态契约和人工 D3D 验证为准。
- ARM64 Debug/Release 完整 solution 构建与全部测试；人工覆盖 `Q/W/E/R`、prediction、Cancel、撤回、翻页和 resize。未执行 Pen/Touch 或 D3D Debug Layer 时必须明确标记。

### 7. Wrong vs Correct

Wrong：`Move -> append predicted path points -> commit old prefix to L1 -> Up 时继续使用预测末点。`

Correct：`Down 固定起点 -> Update/Predict 只消费末点 scratch -> 全 Shape 留在 L0 -> raw Up 覆盖终点 -> 保存两个点并从 Stored 对象重放。`

## Scenario: Laser Pointer Glow Trail

### 1. Scope / Trigger

修改 `DrawingTool::Laser`、Laser coverage、激光粒子/笔尖、留存计时或其多 contact 主循环时，必须应用本契约。

### 2. Signatures

- `DrawingTool::Laser`，数字键/小键盘 `4`
- `StrokeModelConfiguration::laserParticlesEnabled`、`laserParticleConfig`、`laserHoldDurationSeconds`
- `StrokeModelConfiguration::laserMultiTouchDrawingEnabled`
- `DrawingController::SetLaserParticlesEnabled/GetLaserParticlesEnabled`
- `DrawingController::SetLaserMultiTouchDrawingEnabled/GetLaserMultiTouchDrawingEnabled`
- `DrawingController::SetLaserHoldDurationSeconds/GetLaserHoldDurationSeconds`
- `LaserParticleDirtyTracker::Snapshot`
- `InkRenderer::StepLaserParticles/SimulateLaserParticles/EmitLaserParticles/ResetLaserParticles/DrawLaserParticles`
- `InkRenderer::DrawLaserCoverage/ClearLaserCoverageRect/ResolveLaserStrokeCoverage/ResolveLaserCompositedColor/DrawLaserDots`
- `InkRenderer::ClearLaserLiveCoverageRect/ResolveLaserIncrementalCoverage/EnsureLaserIncrementalCoverageResources`

### 3. Contracts

- Laser 在 Down 时把当前 `ProductVisualStyle`（包括独立的 Laser RGB）锁定到该 contact/layer，支持 Pen、Mouse 和 Touch；Hover 使用最新样式，已 Down 轨迹不得因之后调色而重染。`laserMultiTouchDrawingEnabled` 默认关闭，此时只接受第一根活动 Touch，后续 Touch Down 直接回收且不打断第一根，运行中切换只影响之后开始的 contact。开启后恢复多 Touch；Laser 继续跳过断触 reconnect、倒转笔尾橡皮覆盖和触觉反馈。
- 已完成 Laser 使用独立 `R8G8B8A8_UNORM` 预乘颜色层，任何 Laser 几何都不得进入 L2。单 contact 快路中，`t7` `laserStrokeCoverage` 保存按时间保护边界推进的稳定真实前缀，`t9` `laserLiveCoverage` 保存当前真实尾部和 prediction；两者在 shape `13` 逐通道取 `max` 后只调用一次 `ResolveLaserMaterial`。L1/L0 交界保留一个重叠点，稳定前缀只接受已确认 `realPoints`，所以 prediction 回缩不会污染稳定 coverage。
- `t9` 只由绘制线程在首次观察 `ActiveTool() == Laser` 时按需创建并预热，创建后直到 renderer 释放都保留；资源创建/Resize 失败只记录一次并把当前会话降级为完整重绘。没有选择 Laser 的会话不分配该缓冲。
- 单个有效 Laser layer 且 coverage 可用时使用增量快路；出现第二个 layer、Cancel/状态异常或资源不可用后，当前批次锁定完整重绘直到最后一次 Bake。完整路径继续逐笔清理 `t7`、按 Down 顺序 source-over，不能把不同 contact 放入同一次 MAX。
- 多 contact 完整路径只把稳定 delta 与旧/新 live bounds 加入最终 `frameDirty`；每层只清理 `layer.bounds ∩ frameDirty`，scissor 资源可用时在同一 scissor 内仍上传和绘制完整 layer 几何，再按原 Down 顺序 resolve。scissor 创建失败只失去像素裁剪优化，由矩形 quad 保持相同输出范围；draw 结束必须恢复普通 rasterizer state，不能影响粒子、其他工具或 presenter。
- 96 DPI 默认实体总直径为 5px，白芯直径约 1.67px，实体外壳 RGB 必须等于该 layer 锁定的 Laser 颜色，轮廓外每侧固定扩散 5px，因此完整视觉直径为 15px；漫反射 coverage 在实体边界为 1，使用平方曲线向外单调衰减并在 5px 外缘为 0，外缘高光由同一颜色派生且只混合 RGB，不额外增加 alpha。`LaserDot`、Touch 笔尖和固定宽度轨迹复用同一尺寸/颜色契约。Pen 使用 `0.65 + 0.75 * clamp(p, 0, 1)` 缩放实体、白芯和内侧散射，外部 5px 漫反射只随 DPI 缩放；无效压力保持上一宽度，prediction 继承最后真实实体半径，Mouse/Touch 固定基准宽度。
- 多支 Laser 按 Down 顺序分层，后 Down 的整支轨迹位于上层；较早结束的 contact 保留最终 CPU 几何直到同批最后一支抬起，同一笔自交仍以 coverage 并集避免重复加深。
- 画布粒子（行进、激光飘散、清空飘散）的池、档位、生成与闲时归还合同见 `.trellis/spec/shaders/cpu-gpu-contracts.md` 的“D3D11 Laser Particle Pools and Clear Spawn”一节：行进池固定 8192 槽、飘散池按数量上限档位 32768–1048576 槽（每槽 64 bytes），出生时由 CPU 直写或清空时由 `laserParticleSpawnCS` 一次生成，之后只由 `laserParticleVS` 按出生参数 + 时钟求值；没有每帧计算着色器。
- 出生位置直接取当前 `l0DrawPoints.back()`；切线从 L0 尾部反向查找最后一个非退化段，重复点沿用上一有效切线。真实首次移动前没有方向时不发射，也不累计会在之后补出的 Down 余量。prediction 只影响新粒子的出生位置/切线，不影响密度。
- 发射 `dt <= 1/30s`，速率为 `min(72, 6 + filteredRealInputSpeedDipPerSecond / 2.5)` 粒/秒：静止每 contact 每秒 6 粒，移动约每 `2.5 DIP` 一粒，全局每帧最多 `96` 粒；预算超额和卡顿的整数部分不积压。运行中关闭会在下一帧 reset；重新开启后仍须已有或重新取得有效 L0 切线。
- 每粒以 50/50 概率选择正/负法线，并在对应法线附近均匀偏转 `±25°`。尺寸层级为 `lerp(0.28, 1.15, pow(random, 2.8)) DIP`；出生速度以 70% 独立随机与 30% 反向尺寸层级混合后映射到 `10–17 DIP/s`，寿命独立均匀随机为 `0.7–1.0s`，标称行程为 `3.5–8.5 DIP`。粒子不继承画笔前向速度。
- 每粒只保存屏幕位置、固定速度、年龄/寿命、实际累计/最大行程、出生/当前半径、Alpha、亮度和呼吸状态。实际推进速度与 Alpha 均乘 `1-smoothstep(0,1,age/lifetime)`，运动 `dt <= 1/30s`，年龄使用实际 wall time。前 10% 最大行程保持出生半径，之后按实际累计行程 smoothstep 缩至 20%。
- 粒子出生后不再读取 L0、真实点、prediction 或 contact 状态。Up/Cancel 只停止新发射；prediction 回缩、急弯和最后 Up 均不得修正存量位置/速度。禁止路径追赶、generation/弧长/segment cursor、端点受阻淡出和 prediction correction。
- 出生点可在白芯内沿所选法线随机偏移。基础亮度以 72% 尺寸层级和 28% 独立随机样本混合后映射到 `0.42–1.0`，因此大粒子通常更亮、小粒子通常更暗但范围仍重叠。`0.8–1.4Hz` 随机相位呼吸以 `0.12` 振幅在 `0.2s` 渐入且只改变 RGB；核心 Alpha 只使用生命周期曲线。
- Compute 顺序固定为 `VS t8 unbind -> 一次绑定 CS u0 -> 可选 update -> 按请求原顺序 emit -> 统一 CS unbind`；多 contact request 共享同一个 UAV 绑定周期，但 seed、spawn cursor 和 dispatch 顺序不变。绘制为 shape `10` 的 `DrawInstanced(6, 2048, 0, 0)`，死亡槽生成退化图元。每个 dirty frame 的顺序固定为 `L2 + 普通 L1/L0` 合成、粒子、已烘干 Laser 颜色层、shape `13` 的稳定/live coverage、Laser tip、普通 cursor、Present；粒子因此仍在激光主体下方。VS 令辉光半径为当前核心半径的 `2.0` 倍加 `2 × dpiScale` 地板，并传递出生基础亮度；PS 粒子核心直接复用当前配置的 Laser `borderColor`，只乘生命周期/呼吸亮度，不再向白混合。粒子辉光仍保持 `(1.0, 0.32, 0.40)`、峰值 Alpha `0.18` 和 `pow(1.6)` 衰减，所有输出继续使用预乘 Alpha。
- CPU 把同一帧实际发射请求合成一个未裁剪保守包络，按最大减速弹道、白芯出生偏移、最大粒子半径、辉光和 AA 扩展；每个帧批次在最大寿命 1 秒后独立到期。Tracker 保存原始包络，每帧只执行一次 prune/snapshot，idle、timer、simulation、draw 和 dirty 决策共同复用；包络按当前画布逐帧裁剪，Resize 后不得复用旧画布裁剪结果。snapshot 无存活批次、无刚到期批次且无新请求时不得 Dispatch 或 DrawInstanced；批次刚到期仍提交最后一次 update 清理 GPU alive 槽，并用上一帧 bounds 清除一次旧像素，但不再 DrawInstanced。
- 最后一根 Laser Up 才记录 `lastAllUpQpc`；默认满亮保持 `1.0s`，固定 `0.8s` smooth fade。当前批次实际安排过粒子时，有效 Hold 为 `max(公开设置值, maximumLifetimeSeconds)`，默认下限即 `1.0s`，但 setter/getter 值不变。新 Down 在 Hold/Fade 中把整组 opacity 恢复为 `1` 并重新计时。
- `SetLaserHoldDurationSeconds` 只接受 finite non-negative 值；运行中调整须由 control wake 唤醒并相对最后一次全部 Up 立即重算。粒子 setter 同样发布 control wake；关闭后下一帧 reset GPU 状态并 union 旧保守 bounds。
- Hold 静态期不持续 Present；Fade、接触、prediction 和粒子动画才驱动帧。resize 只保留稳定颜色层左上角交集，`t7/t9` 新建为空；活动 Laser coverage 从 CPU 几何重建，不能复制旧 live coverage。clear 必须同步清理稳定颜色、scratch 和新旧 bounds；Present failure 保留仍有效的 coverage、请求下一帧 full-present，并重新解析旧/新 dirty bounds。粒子或 cursor dirty 与稳定 Laser 相交时，coverage 必须在最终 `frameDirty` 内再次解析。

### 4. Validation & Error Matrix

| Condition | Required behavior |
|---|---|
| Down/Up 多 contact | 只有最后一根 Up 启动 Hold；中间 Up 不改变 opacity |
| 多指开关关闭 | 第一根 Touch 正常绘制；其仍活动时忽略后续 Touch Down，Pen/Mouse 和既有 contact 不受影响 |
| Hold/Fade 新 Down | 旧稳定颜色层全组恢复满亮并重新计时 |
| Laser 调色发生在 Hover / 已 Down 期间 | Hover 下一帧使用新 RGB；已 Down 的每个 layer、Touch tip 和留存轨迹保持各自 Down 时锁定的 RGB |
| 非法 hold seconds | setter 返回 `false`，旧值保持不变且不发布设置 |
| Laser Up | 清除 prediction；同批最后 Up 才有序烘入稳定颜色层，不 reconnect、不 resolve 到 L2 |
| 粒子关闭 | 下一帧 reset GPU 粒子池、清空保守脏区并 union 旧 bounds |
| FL < 11_0 或 CS/SRV/UAV/buffer 创建失败 | 只记录一次诊断并将粒子系统标记不可用；激光主体、瞬态层和 Present 继续 |
| GPU 初始 reset 失败 | 释放粒子资源并降级为无粒子，不得读取未初始化 structured buffer |
| 粒子 update 常量 Map 失败 | 解绑 Compute 状态并释放粒子资源，避免旧 alive 槽在后续发射时重现 |
| 无存活粒子且无新发射 | 无到期事件时不执行 update/emit/draw；若上一批刚到期，执行最后一次 update 并只重建旧 bounds 一帧，不 draw |
| scissor rasterizer state 创建失败 | renderer 继续初始化，Laser 矩形 quad 使用普通 rasterizer state 保持相同输出，仅失去局部像素裁剪优化 |
| `laserLiveCoverage` 创建/Resize 失败 | 只记录一次 `[LaserPerf]`，当前会话禁用增量快路并锁定完整重绘；Pen/Highlighter/Eraser 和粒子池继续 |
| 增量状态异常或 Laser Cancel | 清理 `t7/t9`，脏化旧 live/stable bounds，并将当前批次锁定完整重绘；不把部分 coverage 烘入颜色层 |
| 无首次真实移动/有效 L0 切线 | 不发射、不累计小数余量；不能由 prediction 单独触发 Down 爆发 |
| 卡顿 | 寿命按实际 wall time；屏幕运动最多推进 1/30s，未推进的距离不追赶 |
| Up/Cancel/prediction 回缩 | 停止新请求或改变后续出生源；存量粒子继续原屏幕轨迹 |
| Hold 静止且无存活粒子 | 不产生额外 frame/Present；deadline 或 control/input wake 才恢复 |
| Hold 中仍有存活粒子 | 粒子保守 dirty 驱动帧；最后一粒到期后停止持续 Present |
| resize/clear/Present 失败 | 稳定颜色交集保留或按请求清空，未烘干层重建；粒子未裁剪包络按新画布重裁剪，旧/新 glow bounds 都进入 dirty |

### 5. Good / Base / Bad Cases

- Good：白芯与所选颜色的厚外壳在深色、混合背景可见，粒子辉光在白底可辨；新粒子从笔尖两侧法线喷射，急弯和 prediction 回缩不改变旧粒子。
- Base：默认关闭多指绘图时仅第一根 Touch 生成轨迹和 tip；开启后各活动 Touch 显示独立 tip。GPU 不可用时只有粒子降级，抬笔后已有粒子按自身最长 1 秒寿命继续减速、缩小和淡出。
- Bad：关闭多指后中断已经开始的 Touch、让被忽略的第二根 Touch 在第一根抬起时中途接管，或让粒子绑定/重采样整条路径、用 prediction 位移提高密度、预测回缩后瞬移已有粒子、同时绑定粒子 UAV 与 VS SRV、用 GPU readback 决定 dirty。

### 6. Tests Required

- 断言按键 4/枚举、最后 Up 计时、1.0s Hold、0.8s fade、运行中设置变化和非法输入。
- 断言多指配置默认关闭、setter/getter 往返，以及关闭时第二根 Touch Down 被忽略、开启时进入既有多 contact Laser 路径。
- 断言 Laser 不进入 reconnect/L2，压力 `0/0.5/1` 只缩放实体且 prediction 半径继承正确，coverage bounds 覆盖 15px 基准完整视觉直径、最大压力实体和固定 5px 漫反射；以非红色样式静态核对实体外壳 RGB 精确等于所选颜色、Hover 立即更新、已 Down layer 不重染，以及漫反射 alpha 从实体边界的 1 单调衰减到外缘的 0，resize/clear/Present failure 无残影。
- 增量状态测试必须断言时间保护边界单调推进、L1/L0 共享一个连接点、prediction 回缩不后退稳定游标、自交 dirty union 不丢失、第二 contact 锁定 fallback、稳定 delta 与旧/新 live dirty、Resize/Clear/resource failure 重建，以及 `max(t7,t9)` 与完整 coverage union 的 CPU 等价性；静态核对 t9、shape `13`、矩形 shape 以 `globalColor` 生成 quad、t6-t9 解绑与 scissor 恢复契约。
- 断言默认关闭；开启后覆盖 Down 零爆发、首次真实移动后静止 6/s、移动每 2.5 DIP 密度、72/s 与全局 96 上限且不积压、双侧法线与 `±25°` 偏转、连续偏小尺寸分布、尺寸/亮度正相关、尺寸/射程弱反向相关、`10–17 DIP/s` 速度、`0.7–1.0s` 寿命和不超过 8.5 DIP 的标称行程、速度/Alpha 曲线单调性、按行程缩至 20%、比例辉光和核心色相层级、亮度呼吸不改 Alpha、出生锚点取 L0 前端、Up/prediction 跳变不改变存量运动、1 秒有效 Hold 下限、帧批次 dirty 到期、单次 snapshot、空闲零命令、批量 request 顺序、80-byte CPU/HLSL layout、GPU reset 初始化和 resize 重裁剪。
- Debug/Release ARM64 全解决方案构建、VS/PS/两个 CS 均以 SM5.0 编译并嵌入；人工覆盖慢/快画、急弯、长按、路径追加、多接触、Resize、ULW、开关和 Hold/Fade。

### 7. Wrong vs Correct

Wrong：`每帧 CPU 更新 vector<Particle> -> 上传 InkData -> Draw`，或 CS dispatch 时仍让同一粒子缓冲绑定在 VS `t8`。

Correct：`从当前 L0 笔尖/切线创建发射请求 -> GPU Update/Emit -> 显式解绑 -> DrawInstanced 固定池`；last Up 有序烘干主体，GPU 存量粒子沿各自屏幕速度继续减速、缩小和淡出，只在 Fade、输入或保守粒子 dirty 活动时刷新，L2 保持不变。

Wrong：关闭多指开关后，在第一根 Touch 抬起时把仍按住但 Down 已忽略的第二根 Touch 接成新轨迹。

Correct：关闭时直接回收后续 Touch 的 consumer slot；该手指必须重新 Down 才能在之后开始新轨迹，运行中开关变化不改写既有 contact。

当前源码描述现有行为，阶段说明描述历史设计或计划。两者出现数值或工具语义差异时，应并列记录，不得自动用源码覆盖历史目标，也不得自动让实现恢复为阶段说明。

## Scenario: L0-Frame Transient Drawing Cursor

### 1. Scope / Trigger

修改 RTS range/in-air 坐标、Pointer authority、`WM_SETCURSOR`、工具光标外观、瞬态 backbuffer 绘制或 cursor dirty bounds 时，必须应用本契约。

### 2. Signatures

- `RealTimeStylusInput::Initialize(HWND, ContactInputCoordinator&, DrawingCursorEventSink*)`
- `DrawingCursorEventSink::PublishPenCursorSample/ClearPenCursorSample`
- `WindowController::ConfigureDrawingCursor/ConsumeDrawingCursorRenderRequest`
- `StrokeModelConfiguration::drawingCursorDuringContactEnabled/translucentInkCursorEnabled/mouseUsesSystemCursor`
- `DrawingController::SetDrawingCursorDuringContactEnabled/GetDrawingCursorDuringContactEnabled`
- `DrawingController::SetTranslucentInkCursorEnabled/GetTranslucentInkCursorEnabled`
- `DrawingController::SetMouseUsesSystemCursor/GetMouseUsesSystemCursor`
- `ResolvePrimaryDrawingCursorVisual`、`MakeTouchEraserDrawingCursorVisual`
- `ShouldSuppressMouseButtonUpCursorSample`
- `DrawingCursorVisualBounds`、`InkRenderer::DrawTransientDrawingCursor`

### 3. Contracts

- 自定义 Pen/Highlighter/Eraser 光标属于 L0 帧的最终瞬态视觉：先把 dirty 区域按 `L2 + L1 + L0` 合成到 backbuffer，再逐枚绘制 cursor。禁止把 cursor 写入共享 `layerL0`、L1、L2、ActiveStroke、contact payload、reconnect 或 metrics。
- shader shape type `4/5/6` 分别表示 Cursor Circle、Rectangle、EraserGripCircle；复用两项 `InkPoint`、48 字节全局常量和 resolve dual-source blend，直接输出 premultiplied Add 与 Retain。尺寸变化只能更新常量/primitive，不创建尺寸相关纹理或 `HCURSOR`。
- Pen 直径为 `max(当前基准画笔粗细, 5px * dpiScale)`；Highlighter 为 6.25x50px 固定竖直矩形。二者使用当前 RGB 和 `#B8B8B8` 细内描边，压力不改变 cursor 尺寸。`translucentInkCursorEnabled=false` 时 Pen authority 的整体与填充 Alpha 都为 1；开启后恢复 25% fill Alpha，且 fill Alpha 不得降低 outline Alpha。
- EraserGripCircle 直径复用当前批次或匹配 Hover lane 的画布擦除宽度：Fixed 为 50px，Speed 为 20–200px；不再乘 DPI。主体纯白，圆环宽度为 4%D，两条圆头竖线宽度为 10%D、中心偏移为 12%D、半高为 24%D，结构颜色为 `#CFCFCF`。Pen Hover 默认整体 Alpha 1，半透明开关开启后为 0.5；Contact 始终为 1。Touch Eraser Contact 始终为 1，不受开关影响。
- RTS InAir/Down/Packets 发布 X/Y/QPC、inverted 和 contact；StylusUp 只清除 Pen 样本，不把终态坐标冒充 Hover。后续真实 InAir 包才允许重新显示 Hover。InAir/Packets 只解码批次最后一个包；`Packets` 成功解码后的顺序固定为 `PublishMove -> PublishPenCursor -> diagnostics`，即使 Move 发布失败也继续更新 cursor mailbox。所有 Pen 样本都继续写入 writer latch + sequence mailbox；`inContact=false` 保持 sticky cursor render wake，`inContact=true` 不逐样本请求 render/control wake，由已有活动帧读取最新坐标。RTS 回调不得等待、分配、调用 D3D 或 `SetCursor`。
- Windows 8+ 动态解析 Pointer API，并区分 `Unknown/Pen/Mouse/Touch`；`WM_POINTERENTER/UPDATE` 使用 `GetPointerInfo/GetPointerPenInfo` 继续发布 Pen 坐标，包括 Contact 样本，不能依赖首个 RTS Down。它与 RTS 共用相同 mailbox/wake 规则；禁止为了去重而停止发布 Contact 坐标。`WM_POINTERUP` 同样只清除 Pen 样本，后续 Update 才恢复 Hover。每个有效 RTS Pen 样本都必须明确取得 Pen authority。旧系统由 RTS Pen 样本和非 promoted Mouse 消息回退。Pointer authority 仍为 Pen 且 Pen 样本有效时，低优先级 `WM_MOUSE*` 不得抢占；Pen/Touch authority 下的孤立 Mouse ButtonUp 必须忽略，避免终态兼容消息重新生成 Hover。Mouse 使用 `TrackMouseEvent/WM_MOUSELEAVE` 清理。
- Pen/Touch 离开后应清除其可见样本，但保留最后设备 authority 作为“当前无光标”状态；`WM_POINTERLEAVE` 无法取得 pointer type 时，只要旧 authority 或有效样本表明是 Pen，仍按 Pen 离开处理。禁止将 authority 立即改为 Unknown 而使旧 Mouse 样本复活。只有新的非 promoted `WM_MOUSE*` 才能明确切换到 Mouse 并恢复鼠标。
- `drawingCursorDuringContactEnabled` 默认关闭；setter/getter 使用 DrawingController 原子状态，值实际变化时只发布一次 control wake，不改变 contact packet 的 mailbox-only 规则。
- `translucentInkCursorEnabled` 默认关闭；setter/getter 使用 DrawingController 原子状态，值实际变化时发布一次 control wake，使当前与上一帧 bounds 按新 Alpha 重建。该开关只改变 Pen authority 的 transient appearance，不改工具颜色、尺寸、contact 或持久墨迹。
- `mouseUsesSystemCursor` 默认开启；WindowController 原子状态是普通绘制工具下系统 cursor 与 transient cursor 的单一真值，值变化时同时请求 cursor render 和 `WM_SETCURSOR` 私有刷新。开启时 Mouse authority 在 Pen/Highlighter/Shape 下保留 `IDC_ARROW`；关闭时这些工具改用对应的不透明应用光标。Eraser/Laser 始终使用专用应用光标，不受该开关影响。
- Pointer API 可用时，promoted Pen `WM_MOUSE*` 由消息签名直接过滤；其余非 promoted `WM_MOUSE*` 必须视为真实鼠标并立即取得 Mouse authority，即使旧 Pen mailbox 尚未收到 OutOfRange/Leave 清理。只有 Windows 7 无 Pointer API 回退才允许用有效 Pen 样本抑制低优先级鼠标消息。
- Pen/Highlighter：Pen Hover 显示应用 cursor；Pen Contact 在 Contact 开关关闭时只隐藏系统 cursor，开启时复用对应 Hover 的同一 appearance 和最新 Pen mailbox 坐标。Touch 不显示笔尖 cursor。
- Contact 开关只控制应用内 transient cursor，不修改 `ShouldHideSystemDrawingCursor`。开启后 Pen authority 仍隐藏系统箭头，不能用诊断 probe 的 `IDC_ARROW` 替代应用 cursor。
- Eraser/倒转笔尾：Pen 使用当前 Ink 透明模式，Contact 强制 Alpha 1.0，并隐藏系统 cursor。Mouse 始终显示应用 EraserGripCircle，Hover Alpha 0.5、Contact Alpha 1.0，不受普通画笔光标开关影响。每个活动 Touch eraser contact 独立显示一枚 Alpha 1.0 cursor，不存在 Touch Hover；多指不得互相覆盖状态。
- 活动主指针使用 Down 锁定的有效工具；没有匹配主指针但仍有活动批次时使用批次 `selectedTool`。Touch cursor 直接读取各自 runtime 的一致 `lastModelSnapshot` 和有效 `tool`。
- 当前和上一帧全部 cursor bounds 的并集必须加入 `frameDirty`；隐藏、离开、Up、工具切换、resize、clear、重新暴露和 Present 恢复都沿用该规则。即使 cursor 未变，只要其他几何会触发 Present，也必须把当前 cursor bounds 合入脏区并从 `L2 + L1 + L0` 重建，禁止在上一帧半透明 cursor 像素上再次叠加。静止且几何/状态不变时不得单独重复 Present。
- 窗口线程只允许 `SetCursor(nullptr)` 或非拥有的系统 `IDC_ARROW`；禁止 `CreateIconIndirect`、`SetSystemCursor`、窗口类全局 cursor 和计数式 `ShowCursor`。私有刷新必须先用 `WindowFromPoint` 确认当前 HWND 所有权。
- sink 是非拥有指针；RTS shutdown 必须先禁用并移除插件，再清理 Pen 样本和 sink。disabled、error、tablet removal、out-of-range 同样清理旧 visual。

### 4. Validation & Error Matrix

| Condition | Required behavior |
|---|---|
| Pen Hover + Pen/Highlighter，默认模式 | 隐藏系统 cursor，显示 Alpha 1 的 Circle/Rectangle |
| Pen Hover + Pen/Highlighter，半透明模式 | 隐藏系统 cursor，显示 25% fill Alpha 的 Circle/Rectangle |
| Pen Contact + Pen/Highlighter，开关关闭 | 隐藏系统 cursor，不绘制应用 cursor |
| Pen Contact + Pen/Highlighter，开关开启 | 隐藏系统 cursor，绘制与对应 Hover 完全相同的 Circle/Rectangle |
| RTS/Pointer Pen Contact sample | 继续覆盖 cursor mailbox，但不逐样本调用 `RequestDrawingCursorRender`；活动帧读取最新坐标 |
| Pen Up | 清除应用 cursor；只有后续真实 InAir/Pointer Update 才恢复 Hover |
| Pen Hover、Canvas command、Up/Leave 或首次 authority 变化 | 保持现有 render/control wake、清理和系统 cursor 刷新行为 |
| Pen Hover + Eraser | 隐藏系统 cursor；默认 Alpha 1，半透明模式 Alpha 0.5 |
| Pen Contact + Eraser 或 inverted Pen | 隐藏系统 cursor，绘制 Alpha 1.0 EraserGripCircle |
| Mouse + Pen/Highlighter/Shape，`mouseUsesSystemCursor=true` | 保留 `IDC_ARROW`，不绘制主应用 cursor |
| Mouse + Pen/Highlighter/Shape，`mouseUsesSystemCursor=false` | 隐藏系统 cursor，绘制对应不透明应用光标 |
| Mouse + Eraser/Laser | 始终隐藏系统 cursor并绘制专用应用光标，不受开关影响 |
| 有效旧 Pen 样本 + Pointer API + 非 promoted Mouse Move | 立即接受 Mouse 并切换 authority；工具切换不得重放旧 Pen 坐标 |
| N 个 Touch Eraser Contact | 同时绘制 N 枚 Alpha 1.0 EraserGripCircle |
| Touch Up + 兼容 Mouse ButtonUp | 清除对应 contact visual，并忽略终态 Mouse Up，不在原地生成 Hover |
| Touch 使用 Pen/Highlighter | 不绘制应用 cursor |
| Mouse 使用 Pen/Highlighter | 按 `mouseUsesSystemCursor` 选择 `IDC_ARROW` 或不透明应用 cursor |
| Cursor 消失或移动 | dirty 包含旧 bounds 与新 bounds，正常图层重建后无残影 |
| Contact 完成/L2 resolve | cursor 像素从未进入 operator layer，L2 只接收墨迹 |
| Pointer API 不存在 | authority 为 Unknown，按有效 Pen 优先、Mouse 次之回退 |
| Mouse 已移动后 Pen Enter | 立即用 Pointer 客户区坐标绘制 Pen Hover，不等待 Down |
| Pen 离开且无新 Mouse 消息 | 清除 Pen visual 与系统 cursor，不显示旧 Mouse 位置 |
| Pen 离开后 Mouse 再移动 | 切换 authority 为 Mouse；Pen/Highlighter 恢复箭头，Eraser 显示 Mouse 橡皮 visual |
| Renderer 尚未配置 | 不提前隐藏系统 cursor；应用初始化继续按顶层失败契约处理 |
| RTS disabled/error/removal/shutdown | 清理 Pen 样本、唤醒绘制线程并清除旧 bounds |

### 5. Good / Base / Bad Cases

- Good：两指同时擦除时显示两枚白色不透明抓手圆；其中一指 Up 只清除对应旧区，另一枚继续移动。
- Good：默认不透明模式下 Pen Hover 为实心工具光标；运行时开启半透明后，同一位置立即重建为旧 Alpha 且无残影。
- Good：默认关闭 Contact cursor 时 MPP Pen Down 后应用笔尖消失；开启后 Down 继续显示同一彩色笔尖且系统 cursor 仍隐藏。Up 后立即清除，后续真实 Hover Update/InAir 到达后才在新样本位置恢复。
- Base：Mouse 默认在 Pen/Highlighter 下保持箭头，在 Eraser/Laser 下始终显示专用应用光标；关闭 `mouseUsesSystemCursor` 后 Pen/Highlighter 改用不透明应用光标。Windows 7 路径标记待真机验证。
- Bad：把多枚 cursor 画进共享 L0 后随 contact Up resolve 到 L2，或为每次宽度变化重建 `HCURSOR`/纹理。

### 6. Tests Required

- 自动断言 Contact 与半透明配置默认关闭、鼠标系统光标默认开启；静态核对 setter/getter 与原子状态/窗口委托，值变化时能够触发即时重建。
- 自动断言默认 Pen visual 的 `opacity/fillAlpha` 为 1，开启半透明后恢复配置 appearance；Pen/Highlighter 开启 Contact visual 后与同模式 Hover 的位置、形状、尺寸、颜色、fill/outline/opacity 完全一致。
- 自动断言 appearance 有效性、sample sequence 一致性、Pen/Mouse/Touch authority、Hover/Contact/Inverted 矩阵和系统 cursor 隐藏决策；Mouse、Touch、Laser、Eraser 和倒转笔尾不受 Contact 开关影响。
- 自动断言 Circle/Rectangle/Eraser 参数、Touch 强制 Alpha 1.0、旧/新 bounds、边界裁剪和多 visual 同时存在。
- 自动断言 Pen authority + 无效 Pen 样本 + 陈旧 Mouse 样本不生成 visual；真实 Mouse authority 切换后才恢复 Mouse visual。
- 自动断言 Mouse 在 Eraser/Laser 下始终生成 visual 并隐藏箭头；普通工具按鼠标系统光标开关选择系统箭头或不透明应用光标。
- 自动断言 promoted 消息始终忽略；Pointer API 可用时非 promoted Mouse Move 即使存在有效旧 Pen 样本也不忽略；无 Pointer API 时仍按有效 Pen 样本抑制。
- 自动断言 Pen/Touch authority 抑制孤立 Mouse ButtonUp，Mouse/Unknown 不抑制；静态核对 RTS StylusUp 与 `WM_POINTERUP` 都调用 clear 而非发布终态 Hover。
- 静态核对 `Packets` 为 Move -> Pen cursor -> diagnostics，Move 失败不跳过 cursor；Contact 样本仍写 mailbox 但不逐包请求 render wake，`WM_POINTER` 分支保持发布坐标。
- 静态断言 RTS DataInterest 含 InRange/OutOfRange/InAir，InAir 选择最后 packet；搜索确认无自建 `HCURSOR` API。
- 完整 `Debug|ARM64` 解决方案构建必须重新编译两个 shader 并完成 `.cso` 资源嵌入；运行控制台测试。
- 真机覆盖 Pen、Highlighter、Eraser、笔尾、Mouse、单/多 Touch、窗口边界、SDR/HDR 和白/红/黑背景。

### 7. Wrong vs Correct

Wrong：`Pen leave -> authority=Unknown -> ResolvePrimaryDrawingCursorVisual 回退到旧 Mouse 坐标。`

Correct：`Pen leave -> clear Pen sample + keep Pen authority；新 WM_MOUSEMOVE 才切换 Mouse authority。`

Wrong：`StylusUp/WM_POINTERUP -> publish(valid=true, inContact=false, lastContactPosition)`，随后没有 Hover/Leave 时光标永久停在抬笔点。

Correct：`StylusUp/WM_POINTERUP -> clear Pen sample`；后续真实 InAir/Pointer Update 才发布 Hover，Pen/Touch authority 下的兼容 Mouse ButtonUp 直接忽略。

Wrong：`每个 RTS/WM_POINTER Contact cursor 样本都 SetEvent`，或为避免唤醒而停止发布 `WM_POINTER` Contact 坐标。

Correct：`Contact sample -> latest mailbox only`；已有 120 Hz 活动帧读取坐标，Hover、Canvas command、终态和 authority 变化仍沿用各自离散唤醒。

Wrong：`绘制时显示光标 -> 为 Pen Contact 保留 IDC_ARROW`，导致产品行为依赖系统 cursor 路径且外观与 Hover 不一致。

Correct：`drawingCursorDuringContactEnabled -> ResolvePrimaryDrawingCursorVisual 复用 Hover appearance`；系统 cursor 隐藏矩阵保持不变。

Wrong：分别修改 transient visual 与 `WM_SETCURSOR`，使 Mouse Eraser 同时出现箭头和应用圆，或两者都消失。

Correct：`mouseUsesSystemCursor -> WindowController 原子单一真值 -> 同时请求 backbuffer cursor 重建与系统 cursor 刷新`。

## Stroke Modeling Invariants

主产品新增的弧长/笔身直径约束与停笔重平滑见 [Input and Ink：笔锋长度约束](../native-desktop/input-and-ink.md#scenario-draw3-笔锋长度约束与停笔重平滑)。它保留原有笔锋起点和预测保护窗口；独立 demo 不在此次行为调整范围内，不能以其测试代替主产品生产 probe。

- 输入时间使用单调递增的 logical time，来源是 wall-clock delta。
- 小于 `0.25px` 的原始移动视为抖动。
- 普通笔 `SimulatedPressure` 使用相邻有效原始点的速度，不使用 modeled/predicted velocity。
- RTS 路径先按真实 snapshot 的距离/QPC 计算速度并做一次低通，再交给笔宽估算器；同一批 modeled output 不得被当成多份新的速度采样。
- 第一份有效速度只能从基准宽度渐进追随，禁止回写并瞬间改变已经可见的起笔点。当前直径时间变化上限为每秒 `3 × baseDiameter`，相邻点半径变化上限为 `0.35 × distance`。该稳定限速只作用于 `realPoints` 生成（L0→L1 稳定宽度）。
- 预测点直接继承最后真实宽度，不使用 predicted velocity 或 predicted pressure 改写半径。
- 普通笔 `HardwarePressure` 使用模型插值后的 `[0,1]` pressure 映射基准直径的 `0.2–1.4` 倍；Down 压力缺失时整笔回退 `SimulatedPressure`，后续偶发缺失保持上一真实宽度。
- 普通笔 L0 实时笔锋：`HardwarePressure` 禁用 tip taper；`SimulatedPressure`/`Fixed` 启用。taper 后仅做空间公切线安全投影（斜率 `0.95`、双向），不再套用稳定笔宽时间限速。
- L1 保护窗口仍使用配置 `liveTipDuration + predictionDuration`，与 tip 是否绘制解耦。
- 普通 Pen/HardPen 的停笔冻结必须先满足下文的模型收敛合同，再确认视觉连续三帧稳定；其他工具保持既有三帧视觉门槛。`idleFrozen` 只停止继续生成同点模型/几何，不代表停止活动 contact 的 mailbox 轮询或 Present 调度。

依据：`StrokeWidthEstimator::Append`、`UpdateRawPositionAndDetectMovement`、`UpdateIdleFreezeState`、`RebuildPredictedPoints`。

## Scenario: 长按空档与模型时间轴

修改 `UpdateRuntimeContactModel`、断触接续入模、停留纠正转换、合成收尾，或新增使用 `StrokeModeler` 的画布工具时适用。来源 issue #304。

- **根因约束**：`StrokeModeler::Update` 一次补算整段输入空档，超过 `max_outputs_per_call`（2000）返回错误且不推进自身时钟，此后空档只增不减，本笔永久失败。30/60/120/240 FPS 的阈值是 11.1/8.3/5.6/4.2 秒。不得靠改库或调高上限绕过：普通笔和触摸橡皮的保护读取同一个值。
- **唯一入口**：物理 Move/Up 和断触接续都经 `UpdateRuntimeContactModel` 进入模型，不得直接调用 `modeler.Update`。普通笔空帧试算、停笔恢复、抬笔续写属于既有例外。
- **时间轴**：Pen/HardPen 自由书写（`UsesPenModelClock`）在调用前由 `ResolvePenModelInputTime` 换算，`lastModelInputTime` 是模型时间，本函数原样透传。其他工具及已转成图形的笔，`lastModelInputTime`、`lastAcceptedModelInputTime`、`realPoints[].time` 都是真实时间，模型时间 = 真实时间 − `modelTimeOffset`。
- **压缩**：距上次成功输入的步数 `ceil(float(idle) * min_output_rate)` 大于上限时（与库内判定相同，不得提前），只给模型 `kPenLongStopSeconds`。偏移在 Update 成功后才提交。笔宽估算器的 `lastTime` 同步跳过，否则恢复后第一点粗细突变。
- **输出**：新增结果立即加回偏移；图形只取末点位置，不回写。Predict 结果保持模型时间，由 `RebuildPredictedPoints` 加偏移；断触判据须先把抬笔时刻换到模型时间。
- **切换**：普通笔就地转成图形前调用 `LeavePenModelClock`，已接受时刻取 `latestModeledResult`：`lastModelInputTime` 可能属于失败的尝试，`lastAcceptedModelInputTime` 不含停笔试算推进的时间。换算结果只用于算空档，失败尝试已改变偏移时不等于物理输入时刻。触摸笔速/手掌橡皮重新定锚后 `modelTimeOffset` 清零。
- **光标不是输入证据**：接触中的自绘光标取可见笔迹末端（`liveCursorTip`），模型失败时也会停住，不能据此判断输入断流。
- **测试**：`app/draw3-idle-model-gap` 以“只停 0.25 秒”的同一轨迹为对照，覆盖四档帧率、三种预测、连续两次长按、断触接续、停留纠正、手掌重新定锚、失败不提交，以及未超限时逐值不变。`app/draw3-idle-hold-hidden` 在真实绘制线程上验证荧光笔与橡皮长按、断触接续后仍是一笔。

## Scenario: 普通笔停笔模型收敛与冻结

### 1. Scope / Trigger

修改 Pen/HardPen 的 `StrokeModeler` 输入、prediction、L0 笔锋、idle freeze 或活动 contact 帧循环时，必须应用本合同。中心线收敛与模拟笔锋老化是两个独立条件：停笔后位置追上 raw，笔锋随显示时间消退为基础半径；不能把模型末点到位或重复 prediction 当成完整视觉收敛。

### 2. Signatures

- `IsModeledTipSettled(span<Result>, rawEndpoint, frameIntervalSeconds) -> bool`。
- `ShouldStartEndpointSettling(sampleAgeSeconds, frameIntervalSeconds, holdSeconds = 0) -> bool`、`BeginEndpointAdmission`、`AppendEndpointBoundedModeledPoints`。
- `RecordPenMovementInterval(ActiveStroke&, intervalSeconds)` / `ResolveEndpointSettlingHoldSeconds(const ActiveStroke&, frameIntervalSeconds)`：本笔近期真实移动间隔（固定 16 个样本环）决定停笔保持门槛。
- `FilterSettlingPredictedResults(ActiveStroke&, rawEndpoint)`：收敛/恢复期 prediction 过滤。
- `AppendRecoveryModeledPoints(ActiveStroke&, span<Result>, rawEndpoint, inputSpeed)`：固定 `EndpointAdmissionState::recoveryOrigin`，安全模型后缀解除恢复。
- `BeginPenSettlingPreview(stroke, endpoint, lastModelTime, frameIntervalSeconds)` 在首次同点推进前保存模型。原地变压用 `UpdatePenSettlingStylus(stroke, input)`，输入时间为相对落笔的物理秒数。
- `ResolvePenSettlingPreview(stroke, position, realTime, terminal, lastModelTime&)` 在处理下一份真实移动、终态或转形状前结束试算。仅回滚返回 true，接纳和无试算均返回 false。
- `ResolvePenModelInputTime(stroke, realTime, lastModelTime, const StrokeTimingProfile&)` 只改变模型时间和偏移。真实时间仍用于笔锋、移动采样和速度。`BoundPenModelTime(requested, previous, profile)` 保护空帧和真实输入的单次输出预算。
- `UpdateIdleFreezeState(ActiveStroke&, rawMoved, modelSettled, liveTipDurationSeconds)`。
- `LockPenTerminalState(ActiveStroke&, physicalUpTime, lastRawMove, rawUp)` / `ClearPenTerminalState` / `ResolvePenDisplayTime`；首次物理 Up 保存可选显示时间和 `terminalFirstPoint`，成功续接才解除。
- `AppendTerminalFallbackPoint(ActiveStroke&, finalPoint)`：模型失败回退同样不得替换物理 Up 边界之前的点，精确同位不追加重复点。
- `CapturePenTerminalTrace(ActiveStroke&) noexcept`：仅在隐藏诊断开启时采样有界模型/接纳尾段，不修改几何、半径或输入状态；不代表末钩已被修正。
- 产品隐藏测试通过 `DrawingControllerRuntimeObserver::penDiagnostics` 发布 `PenRuntimeDiagnostics` 到 `HostRuntimeSnapshot::pen`；回调只在 `enableHiddenTestContactInjection` 下安装。
- 每个 `RuntimeStroke` 独立保存 `modelInputThisFrame` 与 `stationaryModelAdvanceBlocked`；产品 Pen 与 HardPen 应用本合同，测试宿主的 Pen 保持同构。

### 3. Contracts

- `StrokeModeler::Predict` 不推进位置和速度。Pen/HardPen 本帧无模型输入、未结束、未等待接续、未冻结且超过保持门槛时，使用最后有效位置和笔状态按需补送同点 `kMove`。模型到位后停止补送，笔锋继续随显示时间老化。
- 每次进入空帧试算只保存一次，同一笔可多次进入。试算使用 `PenSettlingPreview` 的时间、宽度、最新结果、几何和运动采集。模型时间取本帧 QPC 相对时间扣除模型偏移，至少比上次试算晚 1 µs，`inputSpeed=-1`。正式点列、原始尾窗、测速、L1、Stored 和正式模型时钟保持原值。停留纠正可以只读受限试算几何和采集，预测点不得参与识别。
- 同位终态距停点 ≤0.5 px，或距最后真实移动 ≥250 ms 且模型位置误差和下一帧速度位移均 ≤0.05 px，才接纳受限尾段。其余移动及异位终态先 Restore，清掉临时门禁和可见尾段，再处理真实事件。冻结和钉点都不能单独决定接纳。恢复后的第一包走正常运动路径。C2.4 使用同一个 Save 槽，锁定终态和调用它之前必须先结束试算。
- 试算中的真实同位压力、倾角和方向变化立即更新模型与停稳判据。撤回时按原时间只重放真实样本，接纳时只补记原始位置和物理时间，再写模型边界。边界时间不得晚于当前真实事件，以免迟到的 Up 被拒为倒序输入。两个分支都保留原始尾窗的有序和容量限制。切换为禁用预测的普通笔时隔离池中旧预测器快照，避免 Restore 恢复上一笔的预测器。
- 停稳后首包多余静止时间压缩至最多一帧。若画布长时间未出帧，且间隔乘以当前档最低输出率会超过单次预算，限制该次模型间隔为 250 ms，保留实际位置和 QPC。试算不改正式偏移，正式输入修正偏移后下一包沿用实际间隔。
- 空帧的 sample age 不超过 `max(目标帧, 保持门槛)` 时仍是 Tracking：不补同点、不进门禁、Kalman prediction 照常；超过才进入 settling。保持门槛 = `clamp(2.5 × 近期真实移动间隔中位数, 目标帧, 40ms)`，样本不足 4 个时取 `min(2.5 × 目标帧, 40ms)`；只有真实位置变化（非终态）记录间隔，≥50ms 的停顿/冻结/断档不入样本。2026-11-30 C2.3：120Hz 触摸配 120Hz 帧时报点间隔一半以上超过一帧，原一帧门槛会在正常移动中频繁误判停笔（关预测回缩、钉点直线与恢复丢点造成向心 V）。
- 进入 settling 时沿用上一帧运动预测中仍在靠近停点的连续部分，已超前时允许校正到目标。试算模型与 prediction 共用 `AdvanceTowardEndpoint`，不得越过停点平面。预测变短或消失导致可见末端后退或距目标变远时，L0 复用上一帧整段未收尖的 `visibleTail`，再计算本帧笔锋。光标开启预测时跟随实际可见末端。钉点后停用预测。已确认长停的恢复期只显示沿新方向前进的预测。
- `BeginEndpointAdmission` 开始新片段时，在清空 Tracking prediction 前锁存 `settlingTaperReferenceTime = max(lastMovementInputTime, 最后 Tracking prediction 末点时间)`；同一片段内重建门禁不前移它。停住阶段（门禁开启且尚未恢复）的 prediction 点时间夹到该值，`ApplyLiveTipTaper` 在停住阶段固定以它作为笔锋参考时间，并且即使显示年龄仍为 0（参考时间在未来）也按上一帧有效长度封顶，收敛期预测长度变化不得让笔锋变长；恢复期已有真实移动，按正常 Tracking 时间规则。
- InputTrace 的 `[StopSettle]` 保留 tcid、cid、age_ms、hold_ms、samples、settled、pinned、pin_jump_px、recovery_dropped、frames，并记录 `reason=resumed|terminal|failed` 和 `restored=0|1`。仅有 pinned 不能证明钉点写入正式轨迹。取消或接管不保证有日志。stationary/terminal 的 scratch 不累加进常规 modeledResults。
- 试算接近目标、越界或不再接近时，最多在临时几何钉一个精确停点。内部回摆继续用于收敛，不能扩展可见路径。已确认停顿及同位 physical Up 仍逐点检查整批 scratch，正式终态保留 0.05 px 平面容差。
- 仅在接纳停点后，恢复 Move 或 reconnect 才固定旧停点，按新方向过滤残余回摆前缀，接纳安全后缀后解除恢复。空帧沿用恢复状态，反向移动按新方向判断。
- 模拟笔锋只改变显示半径，基础 `realPoints.r` 与压感/真实速度独立。显示时间持续推进，不依赖最后一个几何点的时间；同点模型推进与 kUp 的未来样本不得重置笔锋年龄。停笔恢复基础半径不追加重复点；活动、完成和 Stored 使用相同规则，同位 Up 不重新收尖。
- 上述持续老化仅适用于仍按住的笔。物理 Up 首次锁定真实事件 QPC 对应显示时间；Mouse/Touch/Pen 完成、候选等待和 Stored 均使用此时间，不用帧/超时/模型时间继续养粗。成功续接解除，重新进入实时显示；prediction 仍不持久化，硬件压感不叠加模拟笔锋。
- 抬笔折线的成因已确认（2026-12-01，C2.4）：书写中模型笔尖落后于输入并走弯道内侧；`kUp` 让带着速度的笔尖去追静止的抬笔点，笔尖甩到弯道外侧并停在离抬笔点最近处，再硬接真实抬笔点形成折线。它不是运动阶段的外偏。

#### 普通笔抬笔收尾合同（C2.4，覆盖本节及断触修正一节中关于普通笔/硬笔 `kUp` 的旧表述）

- 范围：`DrawingTool::Pen`、`HardPen` 的非图形书写。荧光笔、橡皮、激光笔、图形仍发 `kUp`，行为不变。
- 普通笔抬笔（含 Cancel、切工具与页边界的合成终态、断触等待到期）一律只向 modeler 发抬笔点的 `kMove`，不发 `kUp`。
- 收尾由 `AppendPenTerminalMovePoints` 判定，结果记在 `ActiveStroke::terminalDecision`：
  - `Settled`：停笔判定已激活且抬笔点与停点相距不超过 0.5px。用同点 `kMove` 原地继续收敛（最多 12 帧，经终点门禁过滤，`Save/Restore` 还原 modeler），再钉一个精确的真实抬笔点。
  - 停笔判定已激活但抬笔点在别处：先清门禁，按运动中抬笔处理。报点间隙也会触发停笔判定，不能据此从落后的笔尖钉长直线。
  - `Continued`（运动中抬笔）：抬笔点 `kMove` 的输出按普通移动并入，不过门禁、不钉点；再补“模型笔尖到抬笔点”的追赶段。预测模式为 Kalman 且 `Predict` 有结果时直接采用预测结果，在“过抬笔点、垂直于运动方向”的终点线处截断；否则（关闭预测、StrokeEnd 模式、预测为空、估计方向不可靠）用三次追赶曲线：起点为模型笔尖并沿用其速度方向，终点为真实抬笔点并对齐抬笔运动方向，两端切向量长度取弦长。
- StrokeEnd 模式不得采用其预测结果收尾：它就是 `ModelEndOfStroke` 的模拟，会重现外甩。
- 追赶段先放 `ActiveStroke::terminalContinuation`，不进 `realPoints`。断触等待期只作为临时尾段显示；确认不会被接续时由 `CommitPenTerminalContinuation` 并入一次；接续成功由 `ClearPenTerminalState` 丢弃。任何时刻 modeler 都不带虚拟输入。
- 笔迹末点不要求等于真实抬笔点：追赶曲线精确到达，预测追赶段允许差一两像素。`terminalRawUp` 仍记录真实抬笔点，但不代表笔迹最后一点。不得新增“末点等于真实 Up”的断言。
- 运动估计取尾段原始输入缓存：同一位置的连续报点取最早时间；速度与方向至少回看 12ms（抬笔包与前一包可能只差不到 1ms，最后一段常是一两像素的抖动）。
- 抬笔回跳：需要掉头（笔尖速度方向与指向抬笔点方向夹角余弦小于 -0.5）且距离不超过基础笔宽时不追，否则末端多出小回钩。
- 收尾没有用户开关（2026-12-01）：原“抬笔笔锋修正”设置项、`Drawing.PenTailCorrectionEnabled` 配置条目、`ActiveStroke::penTailCorrectionEnabled` 与“关闭时停在落后笔尖”的分支均已删除，不得恢复。旧配置文件里残留的该键按未知键处理，不读不写。
- 追赶段各点的显示时间夹到最后一次真实移动时间，笔宽沿用最后真实点，不更新速度估计；笔锋长度不因追赶段变化。
- 完成态 `FinalizeStoredStroke` 不再重算尾段。旧的 `FitCompletedPenGeometry` 与 `terminal_tail_reconstructor` 以“接回真实抬笔点”为目标，与本合同冲突，产品不得调用；源码暂留待清理。
- 调试：`kDebugCompletedTailVisibility` 打开时反色标出追赶段，带标记的笔走整笔重画路径；提交时必须为 `false`。`INKEYS_DRAW3_TAIL_TRACE=1` 的记录含 `decision` 与 `continuation` 行。
- 验证入口：`app/draw3-pen-taper` 含两种预测模式的圆弧抬笔、直线、慢速、停住、停笔判定后远处抬笔、末段抖动、抬笔回跳、接续丢弃、modeler 状态还原用例。控制器接线（延迟抬笔并入、等待期显示、直接收尾）没有自动用例，改动后须实机确认断触接续。
- 已完全收敛的长静止区间不进入后续模型积分时间差；真实 QPC 和显示时间不压缩。恢复输入必须有界、单调且遵守 `max_outputs_per_call`，不能靠 Reset、巨量重复样本或改库预算掩盖。
- modeled tip 只有在末端位置误差不超过 `0.05px`，并且 `|velocity| * targetFrameInterval` 不超过 `0.05px` 时才算收敛；endpoint、frame interval、position、velocity 任一缺失、非有限或非正时间均不得报告收敛。
- 一旦模型收敛，立即停止 stationary `Update`，但继续重算尚未消退的模拟笔锋。只有可见端点到位、笔锋老化完成，且 L0 position/radius 连续三帧稳定后才冻结。L1 保护可变尾部，不能提前提交仍会改变半径的点。禁止用固定额外延迟代替位置/速度证据。
- stationary `Update` 明确失败时按 contact 锁存 `stationaryModelAdvanceBlocked`，只记录一次且不追加点、不伪造 settled/frozen；新 Down 必须重置该锁存，下一份成功真实 model input 或成功 reconnect 才解除。空 prediction 不等于模型失败。
- Highlighter、Eraser、Laser、Shape 不接入 stationary advance，保持原有冻结和工具生命周期。活动 contact 为读取只更新 mailbox 的 Move 仍可按帧轮询；本合同约束的是模型/几何点增长，不承诺停止 Present。

### 4. Validation & Error Matrix

| 条件 | 必需行为 |
|---|---|
| 无新 snapshot，末端仍有位置误差 | 超过保持时间后试算同点推进，不制造速度样本 |
| 位置暂时接近但单帧 velocity 位移超限 | 不报告 settled，不冻结 |
| 位置与 velocity 均收敛、笔锋仍缩细 | 停止模型补送，继续显示老化，不增加几何点 |
| 模型、可见端点、笔锋老化全部收敛 | 三帧 L0 视觉稳定后 frozen |
| prediction disabled 或为空 | 仍以 modeled Result 判定，不能因 prediction 空而提前冻结 |
| stationary `Update` 失败 | 单 contact 锁存并只记录一次；等待成功真实输入恢复 |
| RuntimeStroke 从对象池复用 | 新 Down 清除旧笔的失败锁存和每帧输入状态 |
| 新真实 Move / stylus 状态变化 | 走真实 Update、解除 idle freeze；成功时解除失败锁存 |
| 多 contact 一动一停 | 每个 runtime 独立推进、收敛、冻结和恢复 |
| 试算中钉点或冻结后续画 | 距最后移动 249 ms 时撤回。250 / 251 ms 仍须检查停稳。确认停点后才过滤恢复前缀 |
| 249 ms 同位变压，251 ms 移动 | 同批或隔帧处理分类一致。接纳和撤回均只记一次真实样本 |
| 同位或异位 Up | 同位接纳。短缺口中的异位先撤回，再由 C2.4 决定运动收尾 |
| 长停后同位 Up | 形状/半径与停稳时一致，不重新强制收尖 |
| 长停后 Move / Up | 压缩已收敛的模型时间，保留真实显示/速度时间，输出仍有界 |
| 快速 Up 后断触等待/延迟完成 | 锁定同一物理 Up 显示时间，不能继续消锋变粗 |
| 高速大曲率末端拐动 | 已由普通笔抬笔收尾合同（C2.4）在源头消除：不发 `kUp`，补追赶段；不在完成态做局部曲线补偿 |

### 5. Good / Base / Bad Cases

- Good：低速移动后停住，modeler 在 scratch 中追到 raw endpoint；现有尾点逐帧恢复基础粗细后 frozen；同位 Up 无变化，再移动接回平滑曲线而不是逐 raw 硬钉。
- Base：Highlighter/Eraser/Laser/Shape 继续走原路径；prediction 关闭时普通笔仍可凭 modeled position/velocity 收敛。
- Bad：只重复 `Predict`、只延长 timeout、只比较两帧 L0、用末点时间冻结细尾，或收敛后仍持续向 shader 输入重复点。

### 6. Tests Required

- 用真实 `StrokeModeler` 证明重复 `Predict` 不推进内部结果，而同点 `kMove` 会在有界帧数和输出点预算内收敛。
- 覆盖 30/60/120/240 FPS、低/中/高速及 Kalman/StrokeEnd/Disabled 的 endpoint distance/plane 单调性；内部 settled 必须直接在 `<=200ms` 诊断预算内断言，不能以 visual-pinned 时间替代。
- 必须真正逐帧推进模型/L0/控制器验证十秒及超长 idle 的输出预算；空循环重复断言点数不构成覆盖。断言尾点半径随显示时间恢复基础值，同位 Up/Stored 不重新缩细。
- `app/draw3-pen-taper` 用 1/8/16/33/50/80/120/200 ms 标称报点间隔及抖动，将正式几何、宽度、下一批预测和 Stored 与相同真实输入基线对照。另查首帧预测接管、越界、预测消失、15 秒停帧、变压、同位与异位 Up、同向、直角与反向续画。`app/draw3-parked-desktop-exit` 覆盖池中模型切换为禁用预测后的快照恢复。
- 覆盖真实 Up 时间锁定、晚处理/候选超时/成功续接、三个设备入口、停稳 Up 不重新收尖及原 Move/L1 边界保护；不得用这些测试宣称高速曲率外偏末钩已修复。
- 执行 `inkStrokeModelerTest.sln Debug|ARM64`、模型回归测试、完整 `InkeysRepo.sln Debug|ARM64`、`python Tests/run.py --all` 与 Draw3 hidden 集成测试。

### 7. Wrong vs Correct

~~~cpp
// Wrong：Predict 不推进模型，重复结果稳定不能证明笔尖已追上。
modeler.Predict(predicted);
if (AreL0VisualsClose(current, previous)) stroke.idleFrozen = true;

// Wrong：新 raw 反复重建停止门禁，模型落后时就硬连 raw，导致多边形与不解锁。
BeginEndpointAdmission(stroke, newRaw);
AppendEndpointBoundedModeledPoints(stroke, scratch, inputSpeed, rawTime);

// Correct：更新真实输入前先处理快照。仅已确认停点的续画走旧停点恢复过滤。
ResolvePenSettlingPreview(stroke, newRaw, physicalTime, terminal, lastModelTime);
// 先锁定必要的终态，再按已解析的模型时钟处理这份真实输入。
// 即使没有新增点也推进显示时间；是否继续模型积分由独立收敛条件决定。
stroke.logicalInputTime = frameRealTime;
RebuildL0DrawPoints(stroke, liveTipDuration, shape, width, height);
UpdateIdleFreezeState(stroke, rawMoved, modelSettled, liveTipDuration);
~~~

## Scenario: RTS Interrupted Stroke Reconnect

### 1. Scope / Trigger

修改 RTS 物理 Up、`RuntimeStroke` 生命周期、modeler 终态、活动层重建或 contact handle 回收时，必须应用本契约。

### 2. Signatures

- `StrokeModelConfiguration::interruptedStrokeReconnectEnabled`
- `DrawingController::SetInterruptedStrokeReconnectEnabled/GetInterruptedStrokeReconnectEnabled`
- `TryGetInterruptedStrokeTailDirection`
- `ResolveInterruptedStrokeReconnectMotion`
- `EvaluateInterruptedStrokeReconnect`
- `AreInterruptedStrokeReconnectIdentitiesCompatible`
- `IsInterruptedStrokeReconnectDeviceSupported`
- `IsBetterInterruptedStrokeReconnectMatch`
- `InterruptedStrokeReconnectResult::predictionExtrapolated`
- `InterruptedStrokeReconnectResult::selectedTerminalDirectionCorridor`
- `InterruptedStrokeReconnectResult::selectedInHorizonTerminalDirectionCorridor`
- `kInterruptedStrokeReconnectSimulationEnabled`

### 3. Contracts

- 开关默认开启，外部通过 `DrawingController::SetInterruptedStrokeReconnectEnabled/GetInterruptedStrokeReconnectEnabled` 运行时读写；关闭时发布 control wake，已有候选立即按保存的 Up 完成，并保留原先 Down 出队和立即 `kUp` 顺序。
- 断触修正支持全部 Touch，以及倒转且实际工具为 Eraser 的 Pen。物理 Up 在 80ms 窗口内先作为 `kMove` 输入并冻结 modeler、真实点、prediction、L0/L1 CPU 状态、提交游标、宽度/OC 状态和旧 handle；普通 Pen、Mouse Up 始终立即发送 `kUp`，Cancelled 立即终结。
- 候选和新 Down 必须同为 Touch，或同为倒转 Pen Eraser，并具有有效末速和末端方向；批次选择工具、有效工具、宽度模式、倒转状态和压力屏蔽策略必须完全一致。Up 的 `kMove` 成功后必须在新 Down 出队前冻结匹配专用 prediction，保证同帧 Up→Down 使用最新状态。
- prediction 有有效位置和正时域时，按 Down 间隔在预测时域内插值，超出时域使用最后预测位置；以 `selectedPredictionPosition - modeledPositionAtUp` 得到模型预测位移，再平移到物理 Up 坐标生成预测落点，禁止直接把预测终点瞬时速度方向与整段曲线桥接弦做硬比较。
- prediction 路径要求新 Down 到预测落点的误差不超过 `4px*dpiScale + 0.35*predictedDistance + 0.75*forecastAverageSpeed*beyondHorizon`；桥接距离上限按 `referenceSpeed=max(forecastAverageSpeed,recentFilteredInputSpeed)` 计算为 `clamp(referenceSpeed*gap*1.75 + 4px*dpiScale, 64px*dpiScale, 256px*dpiScale)`，且必须在完成方向与落点诊断后才以该上限拒绝。边界比较额外允许 `0.5px*dpiScale` 数值容差；终点速度只用于诊断。
- 冻结预测端点失败后，先在预测弦可靠、桥接夹角不超过 35°、相对 `referenceSpeed` 的速度比位于 `[0.35, 2.75]` 且 Down 超过预测时域时尝试加速自适应走廊：`adaptedDistance=max(predictedDistance,referenceSpeed*gap)`，桥接向预测弦投影后的纵向误差与横向误差必须分别不超过 `4px*dpiScale + 0.50*adaptedDistance`；禁止再次叠加时域外不确定度。
- 若预测弦走廊失败且预测末端速度方向有效，以相同 35°、速度比、动态距离和纵横误差限制尝试第二方向走廊；该走廊不依赖短预测弦达到 4px，但末端速度方向自身必须有效。禁止通过提高全局角度或扩大圆形落点容差代替第二走廊；命中时设置 `predictionExtrapolated=true`，并以 `selectedTerminalDirectionCorridor=true` 标记所选方向轴；拒绝诊断也使用该字段说明当前纵横误差属于哪条走廊。
- 若冻结端点失败但新 Down 仍在预测时域内，只允许末端速度方向使用严格补救走廊：完整间隔不超过 35ms、末端方向夹角不超过 15°、速度比位于 `[0.5,2.0]`，且继续通过现有动态距离和纵横误差限制。预测弦不得进入该分支；命中时设置 `selectedTerminalDirectionCorridor=true`、`selectedInHorizonTerminalDirectionCorridor=true`，并保持 `predictionExtrapolated=false`。
- prediction 为空、位置/时域无效或工具禁用 prediction 时，回退真实尾方向与模型真实点末端时间窗速度：96 DPI 下方向回看 12px、有效方向至少 4px、绝对距离不超过 32px，沿用 35°、自适应距离和速度比规则；模型时间窗不可用时才使用滤波 RTS 末速，并按当前间隔与绝对上限裁掉无意义尖峰。
- 多候选按归一化预测落点误差、实际选择走廊夹角、距离、较新 Up 的顺序选择；回退候选首排序量仍为实际/预测距离比例误差。命中时旧 handle 回收，新 handle 接管原 runtime，新 Down 以连续时间作为 `kMove`；不得 Reset modeler 或宽度状态。
- 最多保留 8 个候选；超限先以保存的 Up 完成最旧候选。仅剩候选时结束 1ms timer period，并等待新 Down、控制 wake 或最近 deadline。
- 超时后才发送真正 `kUp`，随后沿用同帧有序 Stored Stroke 提交、活动层重建、指标提交、handle 回收和 runtime Reset。resize 重建候选，Canvas command 最多额外等待当前候选剩余窗口。
- RTS 断触注入只用于人工测试：开启时使用固定 32 contact 状态和合成 contact id 随机生成 Up→丢弃 20–70ms Move→新 Down；关闭时必须由 `if constexpr` 选择原始 coordinator 直达分支，空模拟器不得查询频率、生成随机数、加锁或输出日志。
- `kInterruptedStrokeReconnectManualTestModeEnabled` 与 `kInterruptedStrokeReconnectSimulationEnabled` 的正式默认值均为 `false`。人工测试开关关闭时恢复笔尾倒转橡皮，并由 `if constexpr` 移除绿色桥接覆盖和拒绝诊断；模拟开关关闭时不进入任何合成 contact 热路径。

### 4. Validation & Error Matrix

| Condition | Required behavior |
|---|---|
| 普通 Pen/Mouse Up | 立即发送 `kUp`，不得进入候选或匹配断触修正 |
| 倒转 Pen Eraser Up | 与 Touch 使用相同候选窗口；身份或运动不匹配时正常完成 |
| 运行中关闭开关 | 发布 control wake；已有 Touch 候选立即按保存 Up 完成，之后的 Down/Up 使用原队列顺序 |
| Up 无有效末速/方向 | 立即发送 `kUp`，不进入候选 |
| Cancelled | 立即终结，不可续接 |
| 设备、工具或笔状态不一致 | 新 Down 创建独立笔画，旧候选继续等待 |
| prediction 路径超过时间、动态距离上限或预测落点误差 | 拒绝续接；正常模式不输出逐候选日志，人工测试模式只输出最近候选的一行诊断，并带新/候选 contact id 与 generation |
| 冻结预测端点失败但方向/速度连续且输入末速更高 | 尝试一次纵向/横向分离的加速走廊；命中设置 `predictionExtrapolated=true` |
| 预测弦角超过 35°但预测末端速度方向在 35°内 | 使用相同距离、速度比和纵横误差约束尝试末端方向走廊；命中同时设置 `selectedTerminalDirectionCorridor=true` |
| 新 Down 仍在预测时域内且预测端点明显偏短 | 仅在 `≤35ms`、末端方向 `≤15°`、速度比 `[0.5,2.0]` 和纵横误差均通过时使用严格终速走廊 |
| 预测弦和末端速度方向都超过 35°，或末端方向无效 | 不使用第二走廊，保留原拒绝结果 |
| 加速走廊角度超过 35°、速度比越界或方向不可靠 | 不尝试加速走廊，保留原拒绝结果 |
| prediction 为空/位置或时域无效/禁用 | 使用真实尾方向、模型尾部时间窗速度和 32px 保守上限；时间窗速度不可用才回退滤波 RTS 末速 |
| 暂留 `kMove` 失败 | 立即回退真正 `kUp`，不得遗留候选 |
| 续接 `kMove` 失败 | 新 Down 正常建笔，旧候选继续等待至超时 |
| 第 9 个候选进入 | 最旧候选同帧完成，候选数恢复为 8 |
| 80ms 到期 | 用保存 Up 发送 `kUp` 并进入既有完成批处理 |
| 断触注入期间物理 Up | 不生成恢复 Down，已合成 Up 的候选自然超时 |

### 5. Good / Base / Bad Cases

- Good：Touch 沿预测曲线 50ms 后恢复 Down；预测终点切线即使已经转向，只要新 Down 落在预测位移走廊内且桥接不超过当前速度自适应上限，原 qpc origin、modeler、真实点和宽度状态连续。
- Good：预测只覆盖 17ms、实际间隔 70ms，但预测弦与桥接夹角 10°、抬笔前输入速度高于预测平均速度且速度比约 1.0；冻结端点失败后按加速走廊命中。
- Good：圆弧桥接与 19ms 短预测弦偏差 68°，但与预测末端速度方向偏差 30°，速度比和纵横误差均通过；第二方向走廊命中且不提高全局 35°。
- Good：波浪线在 30ms 内恢复，预测仍覆盖该时刻但位移严重偏短；桥接与末端速度方向偏差 1°、速度比 1.75 且纵横误差通过，严格时域内走廊命中。
- Base：未命中的 Touch 普通笔、荧光笔、橡皮和倒转 Pen Eraser 按独立笔画处理，旧候选按 deadline 正常收尾；普通 Pen/Mouse 从不进入续接候选。
- Bad：物理 Up 立即 `kUp` 后尝试 Reset/拼接新模型，或用预测终点瞬时切线对整段曲线桥接弦做 35° 硬拒绝。
- Bad：把 `matchScore` 全局放宽以接纳加速样本，导致 90° 以上的人工重新落笔一起误连；或模拟开关关闭后仍在每个 Move 上查状态和加锁。

### 6. Tests Required

- 精确覆盖 80ms、prediction 位置时域插值/末状态、预测位移与终点切线反向仍命中、预测落点误差与数值容差、时域外不确定度、64–256px 动态预测上限、35°/32px 回退边界、DPI 缩放和 RTS 速度尖峰抑制。
- 覆盖高速直线略超基础上限、慢到快圆弧/波浪线加速走廊命中、预测弦超过 35°但末端速度方向走廊命中、时域内 35ms/15°/[0.5,2.0] 严格终速走廊、对应间隔/角度/速度比越界拒绝，并断言 `predictionExtrapolated`、两个终速走廊标记与横向/纵向误差。
- 分别以模拟开关 true/false 构建；false 的 Release 编译必须选择原始 Down/Move/Up 直接发布分支。
- 覆盖 Touch 与倒转 Pen Eraser 支持、普通 Pen/MouseLeft/MouseRight 拒绝、三类 Touch 工具以及全部身份字段不一致拒绝。
- 覆盖预测距离比例误差/角度/距离/Up 时间的多候选确定性选择、候选上限和超时策略。
- 同一 modeler 依次接收 `Down → Move → 暂留 Up(kMove) → 新 Down(kMove) → Up`；橡皮使用 Disabled predictor。
- 静态检查功能关闭时保留旧队列顺序，仅候选时 timer period 已结束且 deadline 可自行唤醒。
- 实体 Touch 验证续接、主动分笔不误连、快速断触、resize、new-page 和三类工具；实体倒转 Pen 验证 Eraser 续接，普通 Pen/Mouse 验证 Up 立即收尾且不续接，`SendInput` 不能替代 RTS 硬件验证。

### 7. Wrong vs Correct

Wrong：`收到物理 Up 就发送 kUp；新 Down 命中后 Reset 一个模型并手工画直线桥接。`

Correct：`Up 暂作 kMove 并保存快照；命中后把新 Down 作为原模型的连续 kMove，超时才发送保存的 kUp。`

Wrong：`用目标预测状态的瞬时 velocity 方向比较 physicalUp→newDown 的整段弦；曲线跨过拐点时接近反向就拒绝。`

Correct：`Up 的 kMove 后立即冻结 prediction；把 modeledUp→selectedPredictionPosition 的位移平移到 physicalUp，按 newDown 到预测落点的误差判定，prediction 不可用时再回退真实尾和 32px 保守策略。`

Wrong：`预测端点太短时直接把圆形容差整体乘大、继续用固定 64px 提前拒绝高速直线，或无条件沿预测方向外推。`

Correct：`先执行冻结端点判定并完成诊断；仅在方向可靠、夹角≤35°、速度比有效且目标超过预测时域时，用抬笔前输入速度修正纵向距离，并分别限制纵向和横向误差。`

Wrong：`圆弧短预测弦超过 35°后直接拒绝，或把全局角度提高到 50°。`

Correct：`保持预测弦走廊不变；其失败后只在预测末端速度方向有效且仍满足 35°、速度比、动态距离和纵横误差时，尝试第二方向走廊。`

## Scenario: RTS Stylus State And Device Width Modes

### 1. Scope / Trigger

修改 RTS desired packet、tablet property metadata、`ContactSnapshot` 笔状态、Stroke Modeler 输入或普通笔宽度来源时，必须应用本契约。

### 2. Signatures

- `ContactSnapshot::{pressure, tilt, orientation}`
- `InputWidthMode { Fixed, SimulatedPressure }`
- `PenInputWidthMode { Fixed, SimulatedPressure, HardwarePressure }`
- `InputWidthModeSettingsState::Set/Get`
- `DrawingController::SetInputWidthModeSettings/GetInputWidthModeSettings`
- `ResolveStrokeWidthMode`、`HardwarePressureDiameter`

### 3. Contracts

- RTS 必须要求 X/Y；NormalPressure、X/Y Tilt、Azimuth、Altitude 是可选属性，metadata 在慢路径缓存 index 和 `PROPERTY_METRICS` 后一次发布。
- Pen snapshot 使用模型单位：pressure `[0,1]`、tilt `[0,π/2]`、orientation `[0,2π)`；未知为 `-1`。Touch/Mouse 三项保持未知。
- 压力按 `(raw-logicalMin)/(logicalMax-logicalMin)` 归一化，不写死硬件级数。角度优先 Azimuth/Altitude，缺失时由 X/Y Tilt 推导。
- 三类设备设置编码在单个 32 位原子快照中；设置更新只影响之后 Down 的普通笔，活动笔画不切换。默认 Mouse/Touch 模拟、Pen 硬件。
- 非普通笔工具始终固定宽度。Pen 硬件模式 Down 无压力时锁定回退模拟；真实直径为 `base × (0.2 + 1.2 × pressure)`。
- pressure/tilt/orientation 即使在固定或模拟宽度模式也传入模型；坐标未移动但笔状态有效变化时不得被原始移动阈值丢弃。
- 预测点冻结最后真实半径；`SimulatedPressure`/`Fixed` 再应用既有 L0 taper，`HardwarePressure` 不叠加 tip；不得用预测 pressure 改写尾宽。

### 4. Validation & Error Matrix

| Condition | Required behavior |
|---|---|
| 扩展 desired packet 请求失败 | 记录慢路径诊断并重试仅 X/Y |
| 可选属性缺失、单位/分辨率无效 | 对应字段为 `-1`，输入继续工作 |
| `logicalMax <= logicalMin` | pressure 为 `-1`，禁止除零或猜测级数 |
| Pen Hardware Down pressure 无效 | 整笔使用 `SimulatedPressure` |
| Hardware 笔画后续 pressure 暂时无效 | 沿用上一有效值，不中途切换模式 |
| runtime 设置包含无效 enum | setter 返回 false，原子快照保持不变 |
| 仅 pressure/tilt/orientation 变化 | 进入模型但不更新位置速度基准 |

### 5. Good / Base / Bad Cases

- Good：MPP2.0 的 4095 logical max 与更高级数设备都归一化为同一曲线，倾角沿笔画进入模型，运行时切换只影响下一笔。
- Base：无压感 Pen、Mouse 和 Touch 继续通过固定或模拟模式绘制。
- Bad：把 raw pressure 当 4096 分母、在 Move 回调查询 COM，或用三个独立原子发布成组设置。

### 6. Tests Required

- 4095/8191 范围、越界夹取、无效范围；degrees/radians、Azimuth/Altitude、X/Y Tilt 和环绕。
- contact Down/Move/Up/竞争/复用中的三字段一致快照。
- Mouse/Touch/Pen 模式矩阵、无效 setter、Down 缺失回退、后续缺失保持。
- pressure 0/0.5/1 对应 5px base 的 1/4/7px，短点击使用 Down 半径，预测半径等于最后真实半径。
- 实体 Pen 验证轻重压、倾斜/旋转、抬笔；普通鼠标自动输入不能替代硬件结果。

### 7. Wrong vs Correct

Wrong：`pressure = packetValue / 4096.0f；每帧按当前设置重新选择宽度模式。`

Correct：`按当前 tablet PROPERTY_METRICS 归一化；Down 时从单原子设置快照解析并锁定整笔模式。`

## Scenario: RTS Inverted Pen Eraser

### 1. Scope / Trigger

修改 RTS `StylusInfo`、`ContactSnapshot` 倒转状态、笔尾橡皮开关、contact 工具覆盖或倒转 Pen 模型输入时，必须应用本契约。

### 2. Signatures

- `ContactSnapshot::isInvertedCursor`
- `StrokeModelConfiguration::invertedPenEraserEnabled`
- `DrawingController::SetInvertedPenEraserEnabled/GetInvertedPenEraserEnabled`
- `ShouldUseInvertedPenEraser`
- `ResolveStylusPressureForModel`

### 3. Contracts

- RTS Down、Move、Up 从 `StylusInfo::bIsInvertedCursor` 发布倒转状态；只有 `InputDeviceType::Pen` 可置为 `true`，且该字段属于 contact seqlock 一致快照。
- 开关默认开启并由单原子 Set/Get 更新；绘制线程只在 Down 读取，活动 contact 不切换语义。
- 开关开启时，倒转 Pen 只覆盖当前选择为 Pen/Highlighter 的 contact 为 Eraser；已选 Eraser、Mouse、Touch 不受影响。
- 每个 runtime 必须分别保存批次 `selectedTool` 和 contact 有效 `tool`。同批后续 contact 继承前者，禁止从倒转覆盖后的 Eraser 继承。
- 倒转 Pen 无论开关状态都锁定屏蔽 pressure；Down、Move、Up 模型输入为 `-1`，倾角和方位角继续传输。开关关闭后普通笔 HardwarePressure 因 Down 压力未知回退 SimulatedPressure。
- 倒转橡皮复用现有 50px 固定宽度、禁用 prediction、真实点直接提交 L1 的路径；不得提前引入压感橡皮语义。

```cpp
const bool supportsOverride = selectedTool == DrawingTool::Pen ||
    selectedTool == DrawingTool::Highlighter;
effectiveTool = ShouldUseInvertedPenEraser(deviceType, inverted, enabled, supportsOverride)
    ? DrawingTool::Eraser : selectedTool;
modelPressure = ResolveStylusPressureForModel(deviceType, inverted, rawPressure);
```

### 4. Validation & Error Matrix

| Condition | Required behavior |
|---|---|
| Pen + inverted + enabled + Pen/Highlighter | 当前 contact 锁定 Eraser，pressure 为 `-1` |
| Pen + inverted + disabled | 保持选择工具，pressure 仍为 `-1` |
| Pen + inverted + selected Eraser | 保持 Eraser，不产生第二种工具语义 |
| Pen + non-inverted | 保持选择工具和原压力链 |
| Touch/Mouse 即使标志异常为 true | 不触发倒转橡皮或压力屏蔽 |
| Move/Up 标志相对 Down 变化 | 保持 Down 锁定的工具与压力策略 |
| 倒转 contact 后同批正常 contact Down | 继承原 `selectedTool`，不得继承有效 Eraser |

### 5. Good / Base / Bad Cases

- Good：MPP2.0 翻转后直接使用现有橡皮路径，关闭开关后笔尾可用模拟压感书写，同批正常 contact 仍按原工具绘制。
- Base：不支持倒转标志的 Pen、Mouse 和 Touch 保持既有行为。
- Bad：把倒转后的 `tool` 当作批次选择继续传播，或仅在 Down 屏蔽压力而在 Move/Up 恢复硬件压力。

### 6. Tests Required

- 倒转字段在 Down、Move、Up、竞争读取和 slot 复用中的一致性。
- device/inverted/enabled/tool-eligibility 策略矩阵；倒转 pressure 为 `-1`，HardwarePressure 回退 SimulatedPressure。
- ARM64 `Debug|ARM64` 完整解决方案构建与控制台测试。
- MPP2.0 真机覆盖 Pen/Highlighter 翻转擦除、开关关闭后的笔尾书写、抬笔和恢复正常笔尖。

### 7. Wrong vs Correct

Wrong：`runtime.tool = Eraser; nextBatchTool = runtime.tool; model.pressure = snapshot.pressure;`

Correct：`runtime.selectedTool` 保留批次选择，`runtime.tool` 只保存当前 contact 覆盖；倒转 Pen 整笔向模型传 `pressure=-1`。

## Three-Layer Contract

- `L2`：已完成笔画的最终 premultiplied RGBA 画布，背景真透明。
- `L1`：共享临时操作层，合并全部活动 contact 已稳定的前缀操作。
- `L0`：共享临时操作层，合并全部活动 contact 当前帧仍会变化的真实尾部、预测与笔锋；每帧只恢复一次单位操作再重画。

白板底色与点阵/网格不属于上述画布层：2026-12-03 起它们作为页的背景栈由 Draw3 绘制线程在 backbuffer 做 under pass（原 Freeze 窗口用 D2D 重画背景的路径与 `kWhiteboardPatternOwner` 归属开关已删除），仍不进入 L2/L1/L0、历史或快照。归属与合成顺序见 [whiteboard.md](../native-desktop/whiteboard.md) 的“白板背景栈与同帧合成”，着色器合成/裁剪见 [cpu-gpu-contracts.md](../shaders/cpu-gpu-contracts.md#scenario-whiteboard-background-under-pass)。

应用绘制 cursor 虽属于 L0 帧的瞬态视觉层级，但只在 backbuffer 最终合成阶段绘制；它不是 `layerL0` operator 的内容，也不得参与任何 L0→L2 resolve。

临时操作层表示：

```text
Result = Add + Retain * Below
```

`Add` 使用 BGRA8，`Retain` 使用 R16F；新层的单位操作是 `Add=(0,0,0,0)`、`Retain=1`。

绘制过程中，保护窗口之外的真实前缀推进到 L1。普通笔保护时间为：

```text
liveTipDuration + predictionDuration
```

contact 结束时，Pen 用已确认真实点合并稳定前缀和完成态 taper 尾段，连接点只保留一次；Highlighter/Eraser 保存完整真实中心线。Down 后立即 Up、尚未生成建模点时使用初始点生成单点。prediction 和 `time` 不进入 `InkStroke`。每条非取消、非 Laser Stroke 必须先追加到当前 `InkCanvas`，再从刚追加的同一对象重建 operator 几何并独立 resolve 到 L2；同帧只共享最终 backbuffer composite/present，不共享跨 Stroke coverage。全部完成项处理后再从 CPU runtime 重建仍活动 contact 的 L1/L0。

## Scenario: RTS Multi-Contact Input And Rendering

### 1. Scope / Trigger

修改 RTS packet、contact 路由、跨线程队列、活动笔画、resize/Canvas command、临时层合成或呈现时，必须应用本契约。

### 2. Signatures

- `ContactInputCoordinator::PublishDown/PublishMove/PublishUp/PublishCancelled`
- `ContactInputCoordinator::TryDequeue(ContactRecord*&)/WaitDequeue(ContactRecord*&)`
- `ContactInputCoordinator::TryReadSnapshot/Recycle/PublishControlWake`
- `ContactInputCoordinator::CaptureWakeGeneration/WaitForWake`
- `ContactInputCoordinator::DiagnosticsSnapshot`
- `RealTimeStylusInput::Initialize/Shutdown`
- `IStylusSyncPlugin::RealTimeStylusEnabled/RealTimeStylusDisabled/Error`
- `IStylusSyncPlugin::StylusDown/Packets/InAirPackets/StylusUp`
- `DrawingController::Run`

### 3. Contracts

- contact identity 是 `(tabletContextId, contactId, generation)`；route 必须通过 generation 和状态的原子 CAS 防止 ABA，记录内容用单写者 seqlock 发布。
- pool 容量是 `round_up_32(max(32, 2 × (SM_MAXIMUMTOUCHES + 2)))`，RTS 启用前一次性建立；每块 32 个 slot 和一个始终无锁的 `uint32_t freeMask`。CAS 清位取得 slot，record 保存不可变 owner/bit，回收顺序严格为 `ConsumerOwned → Free → release 置位`。
- ingress payload 是原生 `ContactRecord*`：非空只表示 Down，空指针只表示合并的 `ControlWake`。consumer 取到指针后立即读取 generation 并构造线程私有 handle；禁止恢复带 kind 的 command 包装。
- queue 容量是 `max(256, slotCapacity + 1)`。初始化阶段创建 32 个可 CAS 独占的 Down producer token 和 1 个 control token，并以三参数构造器禁止 implicit producer；热路径只能调用 token 版 `try_enqueue`，不得回退到会分配的 `enqueue`。
- contact 查找只遍历 `~freeMask` 的 occupied bits，但 generation/state/tcid/cid 仍是最终路由判据；位图只负责跳过空 slot，不能替代 route 校验。
- Down 成功入队后 consumer 才拥有 handle；Down 入队失败必须先关闭并排空可能已进入的 Move，再回收。Up/Cancelled 是 sticky terminal，成功关闭后后续 Move 不得覆盖。
- packet X/Y 按当前 `tcid` 的 `GetPacketDescriptionData` 返回顺序查找，但所有输入统一使用 `GetAllTabletContextIds` 首 context 的 ink-to-device scale 转为像素，保持与已广泛验证的 `IdtRts.cpp` 一致。禁止改用当前 Pen/Touch context 自己的硬件比例，否则坐标会落到画布外；同步回调不得分配、建模、绘制或记录无界逐包日志。
- RTS 多点启用是三段式契约：第一根手指按下前给 HWND 设置 `MICROSOFT_TABLETPENSERVICE_PROPERTY`，窗口过程对 `WM_TABLET_QUERYSYSTEMGESTURESTATUS` 返回 `TABLET_ENABLE_MULTITOUCHDATA`，并令 `IRealTimeStylus3::MultiTouchEnabled=TRUE`。只完成 COM 属性不能视为多点已启用。
- 同一组窗口标志禁用 press-and-hold、pen feedback 和 flick；可用时同时调用 `IRealTimeStylus2::put_FlicksEnabled(FALSE)`，避免笔事件被系统手势延迟或接管。
- `Disabled`、RTS `Error`、tablet 移除和 shutdown 都把生产中的 contact 发布为 Cancelled；COM 初始化、FTM 聚合、禁用、移除插件与释放全部在完成 MTA 初始化的主线程完成。
- 每个 tablet context 的 packet property、metrics、device type 和 scale 必须在 lifecycle/contact-entry 慢路径编译为固定 immutable decoder。`Packets` 只通过 `(tcid,cid)` binding 解析 decoder，并在成功解码后严格执行 Move publication、Pen cursor mailbox publication、diagnostics；Move 失败仍更新 cursor。`InAirPackets` 只查固定 decoder cache，miss 直接丢弃，二者均不得执行 COM、context 枚举、decoder recovery、分配或 mutex wait。
- `Error` 不是 decoder lifecycle boundary：它只清 cursor、active bindings、断触模拟和 producing contacts，必须保留当前 decoder slots、shared position scale、enabled state 和 lifecycle generation。只有 Enabled pre-reset、Disabled、UpdateMapping、TabletRemoved 和 TabletAdded full-rebuild fallback 才执行完整 decoder lifecycle reset。
- packet/contact callbacks 通常来自 RTS high-priority execution/tablet-data thread；`RealTimeStylusEnabled/Disabled` 可能在修改 `Enabled` 或 plugin collection 的 caller thread 执行，不能假设所有 `IStylusSyncPlugin` callbacks 天然同线程串行。普通 decoder/binding 数组必须由项目自己的 rare-writer/lock-free-reader gate 发布：lifecycle、Down、Up 和 Error 使用 writer mutex + writer bit + reader drain，`Packets/InAirPackets` 只做一次 lock-free CAS，失败立即丢包且不等待。
- state gate 的 happens-before 必须由 C++ atomic memory order 建立：reader acquire-CAS/release decrement，writer acq_rel 发布 writer bit、acquire 等待 reader count 清零、release 清 writer bit；writer bit 发布后禁止新 reader 进入。`put_Enabled(FALSE)` 的 Disabled writer 必须先 drain 已进入的 packet readers，返回后才 Remove plugin 和释放对象。
- 每个活动 contact 拥有独立 CPU runtime，其 GPU 几何共同重建到共享 L1/L0；不得提前进入 L2。完成 contact 按 `active` 稳定顺序逐条 Finalize、Append、从 Stored Stroke 重画并独立 resolve；随后重建仍活动 contact，同帧仍只 composite/present 一次。
- resize 成功后重建活动临时层；`0/5/6/8` Canvas command 在有活动或续接候选 contact 时保持 FIFO，最后一个 contact 完成后才执行撤回、重做或页面恢复。无活动 contact 时阻塞等待；1ms timer period 只在活动区间启用，且每次成功 begin 必须配对 end。
- waitable swapchain resize 必须先 `GetDesc1`，并原样传回 `BufferCount/Format/Flags`；部分驱动在传入零值时第一次 resize 成功、恢复尺寸时失败。
- 运行指标关闭时不创建会话、不启用输入计数、不写文件；开启后原始样本写入忽略的 `TestResults/`，仓库只保存环境、阈值和分位数摘要。
- 开发诊断 HUD 默认关闭；启用时使用独立 owned layered popup，必须点击穿透且不激活，也不进入 backbuffer、L0/L1/L2、Laser coverage、dirty rect、shader 或 presenter。
- HUD 只在帧首尾都有物理 contact 时采样绘制线程已有的 `frameStartMs/workMs/lastPresentDurationMs_/lastPresentSucceeded_`。每帧只做固定次数的计数、求和与平方和累加；禁止排序、字符串格式化、contact 明细构建、Win32 进程查询、DXGI 显存查询、PostMessage、GDI 或 layered-window 更新。
- HUD 快照与窗口呈现最多 10 Hz；只有快照到期时才格式化短文本并通知窗口线程。实际 FPS 来自帧起始间隔，`Estimated Uncapped FPS` 由 `1000 / averageWorkMs` 推算，不得把目标帧等待计入性能余量。
- HUD 关闭时绘制热路径只允许一次轻量 enabled 分支，不持续统计；物理 contact 序列结束时清空当前累加状态并保留最后快照，下一笔不得把空闲时间算入 frame interval 或 FPS。

### 4. Validation & Error Matrix

| Event / failure | Required behavior |
|---|---|
| Down queue enqueue failure | 关闭 route、排空已进入 writer、回收；不得直接写 Free |
| pool exhausted / 32 tokens occupied | 拒绝 Down，禁止扩容、隐式 producer 或分配回退 |
| `ContactRecord* == nullptr` dequeued | 只解释为 `ControlWake` 并清 pending；不得解引用 |
| stale generation / duplicate recycle | route 校验失败且不重复置位，不得回收新一代 contact |
| Concurrent Move and Up/Cancelled | terminal 状态胜出，后续 Move 不覆盖终态 |
| Snapshot read during write | seqlock 重试，只接受前后相同的偶数 sequence |
| `MultiTouchEnabled=TRUE`，但 HWND 未 opt-in | 视为初始化契约不完整；Touch/多指可能完全没有 callback |
| `WM_TABLET_QUERYSYSTEMGESTURESTATUS` | 返回多点 opt-in 与禁用 press-and-hold/flick 的固定标志，不调用外部 COM |
| 第一份或突变的速度样本 | 从当前直径平滑追随，不回写已可见点，不允许单帧直接跳到目标直径 |
| Disabled / Error / tablet removal | 所有 producing contact 以 Cancelled 结束 |
| Error 后继续收到同 context Down | 旧 binding 已清除且旧 contact 为 Cancelled；原 decoder、scale 和 generation 保留，新 Down 无需等待 Enabled/mapping/tablet callback 即可重新 bind 和解码 |
| InAir decoder cache miss | 记录 bounded/non-blocking diagnostics 后丢弃 hover packet；禁止 Resolve/Ensure/Build、`GetAllTabletContextIds` 或其它 COM recovery |
| lifecycle writer 与 packet reader overlap | writer bit 阻止新 packet reader；writer 等既有 reader 退出后修改固定数组，packet callback 不 spin、不 retry、不取得 writer mutex |
| Resize succeeds | 保留 L2 交集并从 CPU runtime 重建全部活动 L1/L0 |
| waitable swapchain second resize | 保留原 swapchain 描述字段；不得用 `ResizeBuffers(..., UNKNOWN, 0)` 丢弃 flags |
| Canvas command with active contact | FIFO 保留并延后到活动集合为空；完成 Stroke 仍写入命令执行前的当前页 |
| Multiple Up in one frame | 按 Canvas 追加顺序逐 Stroke resolve；一次 composite、一次 present |
| Up arrives after a visible prediction | 只保存确认真实点；Pen 烘入 taper 并去重连接点，prediction 不进入 Stored Stroke |
| Present failure | 保持整画布重呈现请求，下一帧恢复 |
| HUD layered/GDI presentation failure | 隐藏 HUD；不得改变主窗口、绘制资源、dirty rect、Present 或输入生命周期 |

### 5. Good / Base / Bad Cases

- Good：32 个同步生产者使用显式 token 并发 Down，slot/pointer 唯一；两支笔交错移动并同帧抬起，终态完整且批量提交。
- Good：Enabled/Disabled caller thread 与 packet thread 交错时，rare writer gate 安全发布 decoder/binding generation；`Packets/InAirPackets` 仍只有一次 non-waiting atomic reader attempt。
- Base：单 contact 的 Down/Move/Up 使用相同 generation、seqlock、pointer ingress 和批量渲染路径；慢速到快速过渡时宽度连续。
- Bad：容量耗尽后调用隐式 `enqueue` 扩容，只设置 `IRealTimeStylus3::MultiTouchEnabled` 却不处理 HWND opt-in，或因 callback 都属于 sync plugin 就假设 decoder/binding 普通数组天然 thread-confined。

### 6. Tests Required

- `Debug|ARM64`、`Release|ARM64` 全解决方案 Rebuild，且两个 shader、C++ Modules、资源嵌入与最终链接成功。
- `Release|x64`、解决方案 `Release|x86`（项目映射 Win32）Rebuild 并运行测试，验证 8/4 字节指针 payload 和 lock-free 静态断言。
- 自动并发覆盖 32 个生产者、32/64/多 block 容量、耗尽/复用、无分配 Down、Move/Up 竞争、stale generation、重复回收、Cancelled/shutdown 和 ControlWake/Down/终态唤醒。
- 静态检查窗口属性、`WM_TABLET_QUERYSYSTEMGESTURESTATUS` 与 `IRealTimeStylus3` 三处多点 opt-in 同时存在。
- 静态验证 generation/state CAS、sticky terminal、seqlock、零自旋阻塞等待、timer begin/end 配对和 Release 无逐帧日志。
- 自动验证 Error active-only reset 后 decoder/scale/generation 仍有效、旧 contact 为 Cancelled，且同 context 可立即重新 bind/decode；静态核对 `Error` 不调用完整 decoder lifecycle reset。
- 自动验证 InAir decoder hit/miss 和 state gate overlap；静态截取 `Packets/InAirPackets` callback body，断言没有 decoder rebuild/COM/writer mutex/allocation 路径。
- 真机验证鼠标宽度连续、Pen/Touch 单 contact、双 Touch 交错、同时抬起、活动时 resize、活动时 new-page、设备禁用/拔出、长时间 idle CPU 和最终点位置。普通 `SendInput` 不能替代 RTS 硬件验证。
- Release 自动基准至少连续三轮：即时工具 Down→Present p99 ≤ 8.33ms，活动帧间隔 p99 ≤ 9.5ms，>16.67ms 比例 <1%，连续空闲至少 4.9 秒且 frame/Present 零增长。
- 快速曲线末端抬笔时，Stored Stroke 无 prediction 残留、回头或重复连接，且首次 L2 绘制与 Stored Stroke 重放一致。

### 7. Wrong vs Correct

Wrong：`收到 Up 就立即 Present；或把同帧多个 Stroke 合到同一 MAX/MIN coverage 后一次 resolve。`

Correct：`route 用 generation+state 精确交接；同帧 terminal contact 按稳定顺序逐条 Append + resolve，最后统一 composite/present 并重建剩余活动层。`

Wrong：`Up 后把上一帧 predictedPoints 复制到 InkStroke，或首次显示仍从 ActiveStroke 的另一套缓存绘制。`

Correct：`只从确认真实点生成最终 InkStroke；先追加，再从刚追加的对象完成首次绘制。`

Wrong：`put_MultiTouchEnabled(TRUE) 成功，所以窗口已经能收到多指。`

Correct：`HWND 属性、WM_TABLET_QUERYSYSTEMGESTURESTATUS 返回值和 IRealTimeStylus3 三处同时 opt-in，再用实体 Touch/Pen 验证 callback。`

Wrong：`IngressCommand{ kind, record } 入队；token try_enqueue 失败后调用普通 enqueue。`

Correct：`非空 ContactRecord* 只表示 Down，nullptr 只表示 ControlWake；全部 producer 在初始化期建 token，热路径只调用 token try_enqueue。`

Wrong：`所有 IStylusSyncPlugin callback 都在同一线程，所以 Error 可以清 decoder，Packets 可以直接读取 lifecycle writer 正在修改的普通数组。`

Correct：`Error 只清 active contact state；decoder/binding 通过 rare-writer/lock-free-reader gate 发布，Packets/InAir cache miss 直接丢包且永不进入 COM recovery。`

### Visual Prediction Is Not Persistent Ink

上面的抬笔规则只描述当前测试程序的瞬时视觉画布：

- prediction 是瞬时视觉结果。
- L2 是当前页已落定的像素缓存，不是文档真值。
- `InkCanvasCollection` 是当前会话的 CPU 文档真值，只从已确认输入生成。
- 未确认预测点不得无条件写入永久笔迹、回放记录或跨版本格式。

当前只保存会话内对象；UInk 编解码、文件生命周期和旧页重放仍需独立任务。

## Scenario: Free Canvas Navigation And Predictive Recovery

### 1. Scope / Trigger

修改 Canvas 坐标变换、白板移动模式的 Selection Down 分流、平移触点与设备互斥、`CanvasPanDynamics` 产品手势/fling 与速度估计、Win32 鼠标兜底的移动模式隔离、Pen 接管、每页视角、composition tile 恢复或可信 L2 快照时，必须同步应用本节与 [CPU/GPU Contracts](../shaders/cpu-gpu-contracts.md)。当前 `scale` 固定为 `1`；本契约接入可信EDID物理距离及设备profile；不包含缩放、旋转、边界阻力/拉伸/回弹、桌面/PPT 平移，以及绘制模式下的任何手势。2026-11-06 起平移只属于"白板工作区 + 移动（Selection）模式"，整体替代此前"普通 Touch 双指 180 ms 窗口 + 不叠加惯性"的契约；任务依据见 `.trellis/tasks/archive/2026-11/11-06-whiteboard-canvas-pan-inertia/`。

### 2. Signatures

- `InkViewport { float x, y, scale }`，`InkCanvas::SetViewport(InkViewport) -> bool`
- `CanvasCommand` 不再携带平移位移：原 `TranslateViewport` 及 `deltaX/deltaY` 已删除（2026-11-29 删除：该命令在产品中无发送方，用户决定画布与白板不接受原有快捷键以外的任何键盘操作，命令与其处理分支、测试一并移除。）
- `ScreenToCanvas(screen, viewport)` / `CanvasToScreen(canvas, viewport)` / `ApplyCanvasContentTranslation(viewport, contentDelta)` / `ApplyCanvasContentTranslationChecked`
- 门禁与路由：`Bridge::MoveModePansCanvas(selectionMode, workspace)`；`RouteSelectionDown(selectionMode, workspace, device, latchedClass) -> SelectionDownRoute{Stroke, Pan, Discard}` 与 `HandleSelectionDown`；`CanvasPanDeviceClass{None, Touch, Mouse, Pen, PenTail}` / `CanvasPanClassOf`；`WindowController::{CanvasPanMode, SetCanvasPanWorkspace}`、`Detail::MouseSelectionIsolates(selectionMode, canvasPanMode)`、`PublishCanvasPanMode`
- 输入侧：`CanvasPanInput::{Register, Step, Stop, Reset, ObserveMoveMode, ApplyToCanvas, OwnerClass, HasContacts, Active, TouchPanHeld, VelocityDip, VelocityPixels}`；`Run()` 内统一终止入口 `stopCanvasNavigation(reason)`；`SelectionReleasesTimerPeriod(selectionMode, canvasPanActive)`；`CanvasPanScaleFromSnapshot`/`ObserveDisplay`
- 动力学（模块 `Inkeys.Drawing.Draw3.canvas_navigation`，纯 CPU，无窗口/D3D 依赖）：`CanvasPanDynamics::{Step, Stop, StopFling, ClearAxis, Phase, Active, ContentVelocity, HeldContactCount}`、`CanvasPanPhase{Idle, Coasting, Locked}`；`CanvasPanFrameInput` 保留 QPC/contacts/penHover/penContact 并增加 `viewportSizeDip`；`CanvasPanFrameOutput` 保留位移/速度/释放诊断，增加 `focus/span/pointerCount/scaleDelta=1`、各指样本数/估速、booster 起滑/当前速度与cutoff、fling累计offset。
- 产品组件：`CanvasPanReleaseVelocityTracker`逐指维护可靠尾段；`CanvasPanGestureDetector::{Down, Move, Up}`仅负责几何/门限/拓扑，Up显式接受可靠释放估计；`CanvasPanFlingBooster`只续接当前残余正投影；`CanvasPanFlingCurve::{Start, Advance, Duration, Distance}`只保留向量摩擦闭式；`CanvasPanFlingController::{Start, Progress, Cancel, StopFling}`负责动画生命周期。2026-11-13收尾移除旧LSQ2、PhysicsBased/Legacy、贝塞尔、未接产品的history seed与曲线选择开关；该次清理参数未变；随后11-13尺度任务改为MotionContext参数化，当前合同见native-desktop/canvas-pan.md。
- 每页视角：`WhiteboardViewportMemory::{Remember, Recall, Restore}`（`Run()` 内与 `whiteboardPages` 并列）
- `PlanCanvasRenderTiles` / `ComputeCanvasRenderBudget` / `ComputeCanvasSnapshotScreenIntersection` / `ComputeCanvasPredictionOffset` / `CanvasPanFallbackBlurDip`
- `CompositionRestoreRequest::{tiles, viewportX, viewportY, canvasWidth, canvasHeight}`
- `ContactInputCoordinator::HasPendingWork()` 与窗口线程 Pen cursor mailbox

### 3. Contracts

#### 3.1 坐标、视口与门禁

- `InkViewport.x/y` 是屏幕左上角对应的 Canvas 世界坐标，固定映射为 `screen = canvas - viewportOrigin`。Pen、Highlighter、Eraser、Shape 和 Laser 在进入模型/文档前都反变换为 Canvas-local；瞬态 L0/L1/Laser/粒子/cursor 在当前视口下重建。Viewport 必须 finite、`scale == 1` 且 `x/y` 在既有画布世界坐标的 `[-1048576, 1048576]` 保护范围；不随物理标尺缩放，触限轴速度立即归零。
- 画布与白板不接受原有快捷键体系（`Ctrl+Z`、`Ctrl+Y`、`Ctrl+Shift+Z`、`Ctrl+Delete`、`Ctrl+Q`、`Ctrl+Alt+X`）以外的任何键盘操作；视口只由白板移动模式的手势改变（2026-11-29 删除无发送方的 `TranslateViewport`）。Viewport 不进入 Undo，也不进入 `InkHistoryRasterKey`；视口变化丢弃依赖屏幕坐标的热前像，但保留 Canvas-local composition cache。
- **门禁**：平移只在 `Bridge::MoveModePansCanvas(selectionMode, workspace)`（`selectionMode && workspace == Whiteboard`）为真时存在。桌面/PPT 的 Selection 仍是穿透的电脑操作，所有 Down 丢弃到终态；任何绘制工具（含白板内的 Pen/Highlighter/Eraser/Laser/Shape）都不识别平移，也没有绘制模式下的双指/长按/手势触发——绘制模式的 Touch 只按工具绘制，或被多指书写开关拒绝。白板"选择"按钮已显示为"移动"，不新增 UI；白板 Selection 的输出仍是 `PrimaryDrawpad`（`SelectionUsesAuxiliaryOutput` 对白板恒为 false），所以 RTS 的触摸/鼠标 Down 照常到达绘制线程。
- **已移除机制（不得恢复）**：临时门禁 `kCanvasNavigationProductIntegrationEnabled`；180 ms 双指窗口及"只有零 Touch 批次可识别平移、超时后整批不可再平移"的批次资格；`CanvasTouchGestureState` 双指 FSM、惯性中的首指候选期（`PanCandidate`）与候选超时加速制动（`InertiaBrakeRequested`）；"绝不叠加旧速度"以及 `releaseVelocityCandidate`/`selectedReleaseVelocity`/拓扑候选等一次性残余速度机制；绘制中 Touch 因第二指到达被取消并转为平移的 handoff（`cancelTouchDrawingForPan`）与旧单指批次退休（`retireEndedTouchBeforeDown`）；`CanvasPanMotionState` 的 24 样本/100 ms 线性拟合、梯形积分、`6000/12000 DIP/s²` 常减速与 `24000 DIP/s` 上限。
- **Selection Down分流**：非Selection继续建笔，非白板/非法设备仍按静态RouteSelectionDown丢弃，白板移动的Touch/MouseLeft/Pen/PenTail登记Pending。native Running历史门禁保留，动态类别/metric只在Dynamics已有有序Down裁决，不能按publication或Pending退休其它候选。Pan不受多指书写/Laser限制。
- **设备互斥**：owner/held/Active只认有序内核已接纳的同类别兼容metric触点，Pending/Suppressed只记物理生命周期，不混focus或提前挡笔。同QPC Down先于Up仍重叠；实际Touch期间拒收Pen直到真实终态，不可凭Move复活。HasContacts包括待终态者以保证Stop/失效回收；它不等于导航owner。
- **Win32 鼠标兜底**：`WindowController::SetCanvasPanWorkspace` 发布已确认工作区，`Detail::MouseSelectionModeState` 由 Selection 与白板位直接派生 `CanvasPan()`/`Isolates()`；白板已确认时切入移动模式的首个 Down 即可接受，不等待下一帧发布。`WindowController::AttachExternal` / `DetachExternal` 都必须调用 `ResetWorkspace()`，新窗口/Host 代次重新确认工作区，防止旧白板门禁泄漏到桌面/PPT。`Detail::MouseSelectionIsolates(selectionMode, canvasPanMode)` 的隔离规则仍为 `selectionMode && !canvasPanMode`。该路径把触摸及笔提升的兼容鼠标消息当单点 `MouseLeft`（该分支既有降级，真实笔设备未验证）；右键保持 `MouseRight`，由控制器丢弃。RTS 的 Pen 隔离不能当作此路径的保证。

#### 3.2 白板产品手势与惯性（2026-11-08 手感修复）

当前产品合同见 [白板可靠输入、释放与诊断](../native-desktop/canvas-pan.md)。统一导航事件历史、逐指真实尾段线性估速、反向失效、30–70ms年龄衰减、向量摩擦与当前残余投影替代阶段1的快照/共享LSQ2/逐轴Physics曲线/历史初速boost。2026-11-13收尾已移除这些旧参考实现与专属黄金值测试；当前只保留产品算法及几何/多指/释放/摩擦/boost回归。允许的真实Down立即停旧动画、首次径向扣本profile slop及多指几何基线保持；本阶段新增笔/笔尾导航，移动模式取消hover急停，五类惯性开关以该规范为准。2026-11-12起PTP双指因DM/RTS同HWND输入委托冲突暂时停用，保留的DM/Bridge实现不代表当前能力。

#### 3.3 终止、计时器与预测

- **终止原因**：`stopCanvasNavigation(reason)`（`CanvasPanInput::Stop` → `CanvasPanDynamics::Stop` + 既有笔/鼠标中断清理）在这些时刻立即清零手势与惯性，翻页/切换后不遗留速度或残余位移：离开移动模式（`ObserveMoveMode` 每帧观察 `SetSelectionMode` 真→假或工作区变化，`leave-move-mode`）、工作区切换（`workspace`）、PPT 目标切换（`presentation-target`）、任一画布命令（`canvas-command`：翻页/`SetPage`/Undo/Redo/Clear 等，命令以固定视口为起点）、窗口 Resize（`resize`）。移动模式允许接管的笔尖/笔尾真实Down取消旧coast并开始新导航，持续inContact不每帧Stop；绘制路径的`drawing-contact`停止仍保持。准入封口（`AdmissionRevision` 变化：页边界、白板冷页加载、最小化与工作区转换挂起等）在 `sealPresentationContacts` 中先 `Stop()` 再 `Reset()`，所以白板加载和最小化走准入路径终止。`Stop` 之后，已登记触点只被跟踪到终态（`Suppressed`），"作废批次"一直保持到所有平移触点终态，期间新 Down 同样只跟踪不平移——离开移动模式后仍按着的手指既不会画线，也不会重新进入平移。
- **计时器与活动帧**：`SelectionReleasesTimerPeriod(selectionMode, canvasPanActive) = selectionMode && !canvasPanActive`；`CanvasPanInput::Active()`包括动力学非`Idle`、原生触控板Running/Inertia或仍有`panManaged && disposition == CanvasTouchDisposition::Pan`触点；`Suppressed` 与只忽略到终态的触点仍须记账回收，但不算导航活动，不得单独维持活动帧或 1 ms 计时器。平移/惯性活动期间必须保持 `timeBeginPeriod(1)` 与活动帧节拍（不得进入阻塞 idle），空闲的 Selection 仍整段释放 1 ms 计时器；否则逐帧平移会在默认计时器分辨率下抖动。
- **tile 预测与快照方向**：`ComputeCanvasPredictionOffset`、覆盖范围与 `PlanCanvasRenderTiles` 读取 `contentVelocity`（换算为像素/秒），预测 `150 ms`、距离不超过 `1.5` 个视口对角线；速度来源为产品逐指尾段/向量摩擦曲线，内部按profile的mm/DIP模长cap，出口恢复为系统DIP/s再换像素；`ComputeCanvasPredictionOffset` 与tile规划公式不变。可信快照的模糊方向与强度读取 `CanvasPanInput::VelocityDip()`（DIP/s）。

#### 3.4 窗口层、光标与 Pen

- Windows Tablet/RTS 在活动多 Touch 批次中不保证交付后来加入的 Pen contact；本机 Windows 11 ARM64 实测双 Touch 均持续收到 RTS Packets，但随后 Pen 没有任何 RTS `StylusDown/Packets/StylusUp`，只有独立 `WM_POINTER` 触觉/光标事件。活动 Touch 跟手平移（`CanvasPanInput::TouchPanHeld()`：持有者为 Touch 且仍有手按住）期间的 Pen contact 因此锁存为 suppressed-until-up：不刹停、不绘制、不发布接触光标、不预启动触觉。白板移动模式的Pen/PenTail Down可导航，合法panManaged Pen不算suppressed，持续mailbox contact不自我Stop；所有来源的运动均不因Pen hover急停，真实允许接管的Down取消旧coast。有手按住时保留来源互斥及吞到真实终态规则。鼠标左键不再是"抢占者"：在移动模式它是平移触点，可以抓住惯性中的画布。
- **Pen仲裁必须按事件时间**：动态权限由唯一有序Down决定，辅助TouchPanHeld只认已接纳事实；Pending或被metric拒收的Touch不能先永久抑制后来合法Pen。真实Touch持有期间拒收的Pen仍锁到终态；后来Touch不追溯抑制，严格晚于Touch Up的新Pen可接手，同QPC仍算重叠。RTS每Down稳定token及窗口配对反馈合同见[平移规范](../native-desktop/canvas-pan.md)。
- Pointer event 类型、持久 cursor owner 与 Touch Pan 状态必须分离：Touch `ENTER/UPDATE/DOWN/UP/LEAVE` 只更新诊断，不得把 owner 固定为 Touch。Touch Pan 开始后、确认真实 Mouse 接管前，系统 cursor 必须始终隐藏；开始时隐藏应用 Pen cursor 并保留 Pen presence，结束时从有效 Pen/Mouse sample 解析 owner、请求应用 cursor 重画并刷新系统 cursor。部分 Pen/Windows 输入栈在活动 Touch Pan 中既不交付 Pen `WM_POINTERDOWN`，又产生缺少 promoted signature 的兼容 `WM_MOUSE*`；窗口层依据不超过 `100ms` 的有效 Pen presence、Mouse contact 和不超过 `8 DIP` 的位置差锁存兼容消息，不依赖当前 owner，并吞到 terminal。普通非 promoted 真实鼠标显式设置本轮 takeover 后恢复正常系统 cursor 策略；该 takeover 在 Pan stop 后仍用于恢复 Mouse owner，只由下一轮 `SetTouchPanActive(true)` 清零，期间的 Touch/Pen 反馈不得反向夺回 owner。
- `SetTouchPanActive` 只在 Touch 持有的平移且仍有手按住时置位；鼠标拖动保持系统箭头光标，不进入 Touch Pan 状态，也不触发笔反馈抑制。移动模式沿用既有光标/触觉：不绘制应用光标，鼠标显示系统箭头，Touch/Pen 隐藏，连续触觉禁用，不新增抓手光标。
- 窗口 Pen mailbox presence可在 `CanvasPanInput::Step` 与viewport恢复前读取，但不能把provisional反馈作为最终准入；核心决策应用后发布权威held/抑制，实际光标/橡皮用组合snapshot读取样本及对应抑制状态。原有读取顺序为（`updateCanvasNavigation` 的顺序：发布移动模式 → 读 Pen mailbox → suppression/刹停 → `Step` → 视口应用）。若 RTS Pen Down 曾到达，轻量 contact 消费 Up/Cancelled 后记录终态 QPC（`suppressedPenTerminalQpc`），并忽略 `sample.qpc <= terminal.qpc` 的陈旧 Pointer contact（`IsPenContactSampleFresh`）；更晚的新 Down 才可刹停。完全没有 RTS Pen contact 的 Pointer-only 情况只能等待 mailbox 变为非 contact 或离屏后解除 suppression，防止旧样本误刹停。
- Mouse mailbox（`WM_MOUSE*` 光标样本）不得作为导航真值，因为系统可能把 Touch 提升为 Mouse；鼠标平移触点只来自 contact coordinator 出队的 `MouseLeft` Down（RTS）或 Win32 兜底发布的 contact。Pen mailbox保留活动Touch中的suppression与绘制路径仲裁；移动模式不作hover刹停或持续接触反复Stop。

#### 3.5 每页视角

- 白板每页保存自己的视角：`WhiteboardViewportMemory` 是 `Run()` 内的会话侧表（按页索引，新页默认 `(0,0)`，不继承上一页），在视口应用块、白板离页前、工作区切换与 PPT 目标切换前 `Remember`；白板冷页被 `EvictWhiteboardPage` 重建为空 `InkPage` 后，冷页加载完成并 `ReplacePage` 成功时立即 `Restore` 到新 canvas，侧表优先于文件内保存的视口，`SetViewport` 拒绝（非有限等）时回退 `(0,0)`。暖页因 canvas 常驻而自然保持。
- 视角只在会话内有效（新进程是新白板），不写 UInk、不推进页 `revision`、不使页变脏、不触发保存，也不改变笔迹或 history；UInk 导出仍带保存时刻的视口。只保存位置，不保存速度。Undo 只改变当前页 RenderItem visibility，不能移动当前 viewport，离屏内容仍按 Canvas-local tile 恢复。

#### 3.6 L2 tile 恢复与可信快照

- L2 是当前 viewport 的清晰稳定层；每次 viewport 变化从 Canvas-local 有符号 `256x256` tile 恢复。规划优先级固定为可见缺失区、运动前缘、150ms 预测扫掠区、后缘维护，预测距离不超过 `1.5` 个视口对角线并带一圈 tile 余量。
- 每帧恢复预算使用目标帧间隔、上一帧工作/Present 耗时和 tile EWMA，预留 `1ms` 且上限 `4ms`；允许预算为零。每个 tile 前检查 `HasPendingWork()` 和 wake generation，输入到达必须让出。可见 tile 失败保留当前游标并重试，不能把 L2 标记为清晰；仅全部可见 tile 清晰后刷新可信快照。
- `CanvasRuntimeHistory` 用可见 composition tile 引用计数维护稀疏索引；Append、Undo 和可见项 geometry update 必须同步加减引用。平移规划先计算当前/预测/后缘带一圈 tile 余量的查询范围，再从索引枚举内容，禁止每帧遍历所有 RenderItem。footprint 是 Canvas-local 真值，窗口 Resize 只更新 raster generation 并恢复当前可见 tile，不重算全页 footprint。
- Stored Pen/Highlighter/Eraser 的 tile restore 只上传与目标 Canvas 区域相交的连续点段；每段保留相邻连接点，胶囊、擦除和荧光 sweep 在 tile 边缘必须连续。Shape 继续使用解析外框筛选并只提交两个端点。
- 可信快照只含最后一次完整清晰 L2。平移时按两个世界视口的真实交集重投影到 backbuffer；低于 `300 DIP/s` 不模糊，之后沿运动方向增加并钳制到 `12 DIP`。清晰 tile 后画并覆盖兜底；超出快照覆盖的区域保持真实透明。兜底像素不得写回 L2、文档、history、热前像或 composition cache。

#### 3.7 诊断与范围外

- `ConsoleOutput.CanvasPan`独立控制生产日志，无旧RTS编译宏依赖；配置与有界异步输出合同见[平移规范](../native-desktop/canvas-pan.md)。
- 可信EDID毫米、分设备profile及无EDID模式回退已接入；重复/逆frame在Drain前no-op保留排队终态，Pending毫米候选也在物理依据变化时取消。范围外：RTS批内硬件时间、缩放旋转、普通滚轮/键盘平移、触控板按压拖动独立分类、绘制模式漫游、边界回弹与存储格式。移动模式Pen/PenTail已进入范围；PTP双指自2026-11-12起因DM/RTS同HWND冲突暂停，保留的owner/epoch/Running历史与最终停止确认只供未来替代前端参考，见[平移规范](../native-desktop/canvas-pan.md)。

### 4. Validation & Error Matrix

| Condition | Required behavior |
|---|---|
| viewport 非有限、scale 不为 1 或越界 | `SetViewport` 返回 false，原 viewport 不变 |
| 内容位移触及单轴保护值 | 应用可表示部分并把该轴速度清零，另一轴继续 |
| 桌面/PPT Selection下Touch/MouseLeft/Pen/PenTail Down | 丢弃到终态（Quarantined），不平移、不建笔；绘制工具下同样不识别平移 |
| 白板Selection下Pen/PenTail Down | 空闲/同类且准入时导航；允许接管的Down停旧coast，持续contact不自我Stop |
| 白板Selection下MouseRight Down | 丢弃到终态，不移动画布 |
| 白板移动模式Touch（任意指数）或MouseLeft Down | 先Pending，有序接纳时取消fling；门限内contentDelta=0，不建笔，不受多指书写/Laser限制 |
| Touch 持有时 `MouseLeft` Down（或反之） | 另一类设备丢弃到终态，位置不混入质心；全部平移触点终态后才可换类 |
| Win32 鼠标兜底 + 白板移动模式 | 白板工作区确认后首个左键 Down 即接受；桌面/PPT Selection 仍隔离；兼容触摸/笔均退化为单点 MouseLeft |
| 惯性中静止按住 | Down立即取消fling、保留booster；不再进入Slipping或继续积分旧速度 |
| 惯性中同向加速滑动 | 可靠新速度叠加当前残余正投影，boost后按本profile cap，50ms按合格滚动续期 |
| 惯性中反向滑动 | Down先停fling；反向ScrollUpdate重置booster，之后按新手势起滑 |
| 旧Slipping/手摩擦 | 已删除，不得按旧耦合规则恢复 |
| 最后一指UP | 取该指可靠尾段速度，30–70ms年龄软衰减，无证据/取消不fling |
| Cancelled / 异常终态 | 已知身份可靠取消闭合，即使坏时间/坐标或异常排序在同key Down前也不留held/拒收屏障，不造速度；不凭迟到事件复活 |
| 触点数量变化 | 重算focus并重置位移基线，不产生拓扑位移；反向POINTER_UP清全部tracker；静止时contentDelta=0且视口不变，focus按质心重算，速度绝对容差<0.01 DIP/s |
| 估速样本不足/非法输入 | 产品至少3点/20ms，异常Move时间/非有限坐标拒绝，坏终态仍闭合，最终模长按profile cap；没有旧LSQ2降阶回退 |
| 无新Move的渲染帧（有手） | 内容位移为0；释放时按真实最后样本年龄衰减 |
| 移动模式任意来源coast遇笔hover | 不急停；持续hover不吞Pen刚释放的惯性 |
| 笔尖/笔尾真实Down | 允许接管时停旧coast并开始新导航；活动Touch/native Running中的后来笔按互斥保护跟踪到终态 |
| 离开移动模式 / 工作区或 PPT 目标切换 / 翻页与其它画布命令 / Resize / 准入封口（加载、最小化） | 立即 `Stop`，速度与残余位移为 `0`；仍按着的手只跟踪终态，不重新平移也不建笔 |
| 平移或惯性活动 | 保持 1 ms 计时器与活动帧；空闲 Selection 释放计时器；阻塞 idle 只在无活动后进入 |
| 翻页再回 / 冷页被驱逐后重载 | 视角恢复；新页 `(0,0)`；不改 `revision`、dirty 与保存 |
| 触点超过 `16` 个 | 超出部分不参与动力学，只跟踪到终态 |
| 无Move轻点排队至稍后的消费帧 | Down取消fling，不凭接触时长恢复旧速度；没有越slop的Move就不产生新的scroll/fling |
| 多触点终态乱序或同 QPC | 适配器稳定按 QPC 排序，同刻 Down 先于 Up；全部旧触点终态后的新按下按下一手势处理 |
| Touch Up 与 Pen contact 同帧到达 | 按 Pen 开始时间裁决是否重叠，重叠则抑制到终态 |
| 仅剩 Suppressed / 忽略到终态触点 | 继续跟踪回收，不单独维持导航活动帧/1 ms 计时器 |
| HWND 控制器附着/解绑 | 重置已确认白板门禁，旧 Host 不影响新工作区 |
| `app/draw3-canvas-pan-feel` | 必须运行当前生产路径并记录退出码；收尾清理还需与清理前全量scenario记录对比，不能只检查历史PASS或末行计数 |
| `app/draw3-hidden` 的 S8 增量 | `CheckCompatibilityMouseWindow` 验证真实 WndProc；`CheckHiddenControllerMousePan` 验证隐藏控制器，保留后端/归属条件导致的 SKIP |
| `app/draw3-whiteboard-window`（2026-12-03 取代原 `app/page-control-hidden` 的 S8 Freeze 跟随增量，该增量已随 Freeze 窗口删除） | 验证拖动、惯性、停稳与翻页中白板网格和墨迹同帧不相滑；检查项见 [whiteboard.md](../native-desktop/whiteboard.md) 的“白板背景栈与同帧合成” |
| 正常模式（未开 CanvasPan diagnostics） | 不输出 `LogCanvasPan` |
| 活动 Touch Pan + 无 promoted 标记的同位置 Pen 兼容 Mouse contact | 依据新鲜 Pen presence 锁存并抑制 Pen 光标/触觉到终态，不依赖 cursor owner；位置或时间不匹配时按真实鼠标处理并显式 takeover |
| 远端有限 viewport 发生小位移 | 按 double 候选值判断未越界，不得因 float 量化差异报告 `viewport-clamp` |
| Mouse mailbox 显示 contact 但没有真实 `MouseLeft` contact 出队 | 不打断也不驱动平移；避免 Touch-to-Mouse 提升污染导航状态 |
| 可见 tile 恢复失败或有新输入 | 不推进失败 tile；保持恢复 pending，下一帧重试 |
| 快照/当前视口无交集 | 不采样、不拉伸边缘，区域保持透明背景 |
| Undo/page/Resize | 快照签名失效；Resize 不重算 Canvas-local footprint；失败的权威恢复继续排队，不能把兜底提交为文档内容 |

### 5. Good / Base / Bad Cases

运动/输入Good、Base、Bad用例见[平移规范](../native-desktop/canvas-pan.md)；页面与渲染仍以Canvas-local文档、会话viewport、清晰tile与backbuffer-only兜底为准。

### 6. Tests Required

- 当前运动/输入/诊断回归与构建命令见[平移规范](../native-desktop/canvas-pan.md)。旧阶段1 PASS/数值黄金值不能替代本轮产品路径验证。
- 保留坐标、每页视角、tile规划、未写入dirty/history的既有测试；原 Freeze 跟随测试已随 Freeze 窗口删除，背景与墨迹的同帧对齐由 `app/draw3-whiteboard-window` 覆盖。
- 隐藏窗口/GUI测试按用户明确授权执行，不因本节存在历史入口就自动启动。

### 7. Wrong vs Correct

Wrong：只对照Chromium公式，仍用单槽/整帧合并向估速器交付残缺轨迹。
Correct：真实发布/消费链保留事件，独立验证方向与释放不变量；无可靠证据时停止，程序性Stop后旧触点不得复活。

Wrong：把screen点直接写入文档，把viewport写入history key，或把模糊兜底写回L2。
Correct：文档保存Canvas-local真值，viewport只影响呈现，可信快照只用于backbuffer视觉兜底。

### 8. Common Mistakes

- 不把物理像素当DIP；不把显示器EDID当间接输入设备物理标尺。
- 不能用Mouse光标mailbox作为导航真值，Touch可能被提升为Mouse。
- 不以参考组件的两点估速/初速累加合同否定当前产品的尾段资格/残余投影。
- 不在Stop/overflow后用旧Move补Down，不跨设备/导航epoch继承速度。
- 不为白板视口变化调用markPresentationMutation或改变页revision。

### 9. 已知限制与未验证项

- RTS仍只解码回调批末包，时间是arrival QPC；本轮修回调间保留和消费顺序，不宣称硬件全样本保真。真实手感待用户实机验收。
- Mouse/RTS拖出窗口、真实contactId及交换鼠标键行为需设备实测；Win32兜底Touch仍降为单点。
- 生产CPU探针不覆盖完整Run渲染/呈现；不能证明重页面tile恢复无卡顿。历史hidden-test曾有负载敏感3s超时，不得将重跑通过掩盖该记录。
- 本轮不自动启动GUI，窗口样式/光标/触觉/Resize与最小化的真机观感需单独授权验证。

## Scenario: Ink Document Persistence

### 1. Scope / Trigger

修改完成态 Stroke、Canvas/Page/Collection、首次 L2 提交、新建页、保存/导出/同步/回放时，必须应用本契约。运行时模型到 UInk 1.1 的映射（笔尖换算、页元数据、图形对象层）、文件布局与读取容错见 [uink-storage.md](../native-desktop/uink-storage.md)。

### 2. Signatures

- `StoredInkPoint { float x, y, width; }`
- `StoredInkStyle { StoredInkType inkType; uint32_t fallbackRgb; float opacity; uint16_t texture; }`
- `InkStroke -> InkCanvas -> InkPage -> InkCanvasCollection`
- `InkCanvas::AppendStroke(InkStroke) -> optional<size_t>`
- `InkPage::FindCanvas/GetOrCreateCanvas(DeviceKey, InkViewport)`
- `InkCanvasCollection::AppendPage(InkGuid|InkPage) -> optional<size_t>`
- `FinalizeStoredStroke(ActiveStroke, StoredInkStyle, taperSeconds, scratch)`
- `CanvasCommand { Undo | NextPage | PreviousPage | Redo }`
- `WindowController::TryDequeueCanvasCommand(CanvasCommand&) -> bool`

### 3. Contracts

- `x/y` 是 Canvas-local 物理像素，可为负数或有限的屏外值；`width` 是完整直径。模型不做 DPI 换算、viewport 变换或画布裁剪。
- Stroke 只保存有序点和 style，不保存 time、压力、速度、倾角、prediction 来源、blend、AA、shader、UUID 或历史状态。首版固定单层；Laser 不持久化。
- Canvas 没有固定宽高，viewport 默认 `{0,0,1}`；Page 用 16-byte canonical GUID，并按 opaque `DeviceKey` 拥有 Canvas；Collection 的 Page vector 位置就是 pageIndex。
- `DrawingController` 绘制线程独占 Collection，不加锁。运行开始创建 Workspace、第一页和默认 Device Canvas；current page index 是运行时状态。
- Pen 复制稳定前缀并用完成态真实 taper 尾段替换连接点；Highlighter/Eraser 保存完整真实中心线；无 modeled point 时保存 `inputStartPoint`。Cancelled 和 Laser 都不 Append。
- 首次提交顺序固定为 `FinalizeStoredStroke -> AppendStroke -> AppendRenderItem -> DrawStoredStroke(appended stroke) -> capture preimage -> per-Stroke L2 resolve`。任何可见 L2 像素必须先有对应 RenderItem；同帧多个完成项按 Canvas 追加顺序逐条执行，不能共享 coverage union。
- 数字键 `0/5/6/8` 发布 FIFO Canvas command 并忽略自动重复；请求等待全部 active/reconnect contact 完成。`0` 优先切换已有下一页，仅在末页追加空白页；`8` 返回上一页；`5` 撤回当前页最后可见项，`6` 重做当前页最近撤回项。只有 GUID、Page 和默认 Canvas 均成功后才切换到新页；启动 `DrawingController::ClearCanvas()` 只初始化透明表面。

### 4. Validation & Error Matrix

| Input/state | Required behavior |
|---|---|
| Confirmed real sample | 原值写入 `x/y`，半径转换为 `width=2r` |
| Unconfirmed prediction / previous L0 snapshot | 省略，不得静默写入 |
| Down 后立即 Up | 以 `inputStartPoint` 保存单点 Pen/Highlighter/Eraser |
| Cancelled / Laser | 不追加 Stroke |
| 非有限坐标、宽度或 opacity / 负 width | `InkStroke::IsValid == false`，Append 不改变 Canvas |
| 零值/重复 Page GUID | AppendPage 失败，Collection 顺序不变 |
| New-page GUID/Page/default Canvas 失败 | current page 和 GPU 画面保持不变 |
| `0` 且已有下一页 | 切换已有页，不追加 Page |
| `0` 且当前为末页 | 追加一个有序空白页并切换过去 |
| `8` 且当前为第一页 | no-op，Page 顺序和画面不变 |
| L2 draw/map failure after Append | CPU Stroke 保留为真值；不得回写 prediction 作为替代 |

### 5. Good / Base / Bad Cases

- Good：两支半透明 Highlighter 同帧抬起，按 Canvas 顺序分别 resolve，交叠效果与之后逐 Stroke 重放一致。
- Base：Pen 单点、屏外有限坐标和 Eraser 都保留原始 float32 数据；viewport 仍不参与显示。
- Bad：先从 ActiveStroke 画完，再另存一个不同的 Stroke；或把同帧多笔 MAX/MIN 合并后只 resolve 一次。

### 6. Tests Required

- 纯 CPU 覆盖 GUID/Page 顺序、Device Canvas 隔离、默认 viewport、非法值拒绝和 Stroke 顺序。
- 覆盖负/远端坐标与 float32 `x/y/width` 原值不被裁剪或换算。
- 覆盖 Pen taper、稳定/尾段连接点去重、prediction/time 排除；Highlighter/Eraser/单点正确生成。
- 静态或集成验证 Cancelled/Laser exclusion、Append 先于 Draw、首次 Draw 使用刚追加对象、同帧逐 Stroke resolve。
- ARM64 Debug/Release 完整解决方案构建并运行测试；允许运行可见窗口时再人工验证基础绘制、prediction、抬笔、活动时页面命令和 resize。

### 7. Wrong vs Correct

Wrong：`L2 已经可见，所以从 realPoints/predictedPoints 另拼一次保存记录，并把同帧多笔一起 resolve。`

Correct：`只用确认真实点生成最终 Stroke；先 Append，再从该对象逐笔 resolve，L2 只是当前页缓存。`

## Scenario: Runtime Undo/Redo Cache And Page Restore

### 1. Scope / Trigger

修改 RenderItem visibility、热前像、合成范围树、history shader pass、`0/5/6/8` 命令、页面切换或 resize 后 L2 恢复时，必须应用本契约。

### 2. Signatures

- `CanvasRuntimeHistory::AppendStroke / LastVisibleItem / UndoLastVisible / LastRedoItem / RedoLastUndone / DiscardRedoBranch / RedoDepth`
- `CanvasPageRuntimeState { history, rasterState, beforeStates, afterStates, undoFloor, intervalOrdinal, intervalLoadPending, previousClearUndoAvailable, clearRedoAvailable, boundaryFallback, clearRedoContinuation }`
- `UInkClear { type=6, contentId, undoId }`（UInk 1.1；读取时 `extra` 只跳过、不进入模型）
- `UndoCachePolicy { byteBudget=64 MiB, maxEntries=20 }`
- `CompositionCachePolicy { byteBudget=192 MiB }`
- `InkHistoryGpuCache::CapturePreimage / RestorePreimage / RestoreComposition`
- `CompositionRestoreRequest { canvas, rasterKey, documentCanvas, history, tiles, rangeEnd, canvasWidth, canvasHeight, clearTargetTiles, excludedItem }`
- `CanvasCommandType` 不含平移命令（`TranslateViewport` 已于 2026-11-29 删除）

### 3. Contracts

- Stored Stroke 不保存 visibility 或缓存；每个 Page/Device Canvas 使用绘制线程独占的 `CanvasRuntimeHistory` sidecar。runtime history 只表示当前 Clear 区间内的 Stroke，成功撤回把隐藏项压入该 Canvas 的 LIFO redo 栈；成功重做恢复 visibility、previous-visible 链、可见 Tile 引用和 composition generation。
- Clear 不是 RenderItem/GPU operator。有效 Clear 先把当前可见 tail 截取为 `boundaryFallback`，再执行 `InkCanvas::ClearStrokes + fresh CanvasRuntimeHistory + 全量透明 GPU/瞬态重置`；空内容不创建边界。白板/PPT 随后追加该页“上一区间 + Type 6 Clear”，Desktop 写被清空区间的快照；写入确认落盘后 controller 才释放 `boundaryFallback`，之后跨 Clear 撤回从文件读回（每页文件最多一个 Clear）。
- `LastVisibleItem()` 表示当前区间最后一条可见 Stroke。`undoFloor` 只密封普通持久化导入根；Clear Undo 恢复的最近画布以 `undoFloor=0、intervalOrdinal=0` 物化，全部 Stroke 可逐笔 Undo，后续持久化将它写成 canonical 新根并截断更早 Clear。`previousClearUndoAvailable` 独立限制跨 Clear：当前区间到 floor 时最多恢复一次最近画布，成功后消费，恢复画布撤空后不得继续进入更早区间。Eraser Stroke 即使视觉为空仍算内容。
- 新 Stored Stroke 一旦成功追加到 `InkCanvas`，必须在 footprint、RenderItem 和 GPU 提交前调用 `DiscardRedoBranch()`；之后任一步失败也不能复活旧分支。同时清 `clearRedoAvailable/clearRedoContinuation` 并取消本页旧 interval load；Desktop迟到恢复还须验请求history revision，新增后再撤空也不能复活旧请求。Laser、Cancelled、翻页、Resize 和 viewport 移动不清空 redo。
- 热前像使用 `128x128 BGRA8` screen-local block。Canvas `128x128` undo tile 只确定受影响屏幕范围；小数 viewport 下一个 Canvas tile 可覆盖 129 个屏幕像素，必须拆成相邻 screen block，不能直接写入单个 slice。默认 `64 MiB / 20 entries` 对应 1024 槽；顺序固定为 `Raster L1 -> Capture unchanged L2 -> Resolve L2 -> Commit ticket`。Capture/restore 要求 page、item、raster state、viewport float 值和窗口尺寸完全一致；viewport 只需有限，不要求整数。Copy 只在绘制线程提交，不 Map/readback/wait。
- 冷路径使用 32 RenderItem 的叶 Block 和 `256x256` operator tile；每槽为 `BGRA8 Add + R16F Retain = 384 KiB`，默认 `192 MiB = 512 slots`。组合固定为 `Later(Earlier(Below))`；CPU topology/generation 永久保留，GPU 节点只作 LRU 可淘汰缓存。
- 撤回路径依次为 `hot_preimage -> composition_cache/composition_rebuild -> ordered_tile_replay`。冷撤回只处理被撤项的 composition tiles，候选画面成功后才提交 visibility；失败时恢复原可见范围。缓存预算为 0 或资源失败只能降低性能，不能删除 CPU history。
- 重做只接受 `rasterState == beforeStates[item.index]`。Stroke 的可信 L2 顺序固定为 `DrawStoredStroke -> CapturePreimage(current L2) -> ApplyOperatorLayers -> RedoLastUndone(expected) -> rasterState=afterStates[index] -> CommitPreimage`。Clear Undo 保存同页有限 `ClearRedoContinuation { InkPage, CanvasPageRuntimeState }` CPU值副本，含隐藏后继Stroke/redo/raster，清嵌套指针避免环，不保存GPU后像。Redo先耗尽旧区间Stroke redo，再重做Clear安装后继空态，随后按原Stroke路径重做到最新；不得把Clear伪装为RenderItem。
- Desktop恢复点保留源 `pageGuid/loadHistoryRevision`，真实Undo与availability须属当前页；安装要求有效pending、Desktop工作区、同页、atFloor与revision匹配。PPT PreviousInterval要求pending、非零ordinal、目标前一区间与atFloor；失败不消费恢复点，成功候选保目标页当前viewport。PPT新根后RedoClear按current ordinal+1安装后继；所有park淘汰入口拒绝forward或stroke redo，相关拓扑页保完整CPU历史。
- `viewportVisibleClear == false` 时，重做前只针对候选 composition tiles 按当前隐藏 history 执行 `composition_cache/composition_rebuild/ordered_tile_replay`，得到权威背景后再直接绘制 Stored Stroke。候选完全屏外时只提交 visibility/state，等待后续视口恢复显示。
- Redo 的 raster/resolve/visibility 任一步失败都取消未提交热前像并保留隐藏项和 redo 候选；若 L2 可能已部分写入，必须按当前隐藏 history 恢复受影响 Tile。回滚失败时把 viewport 标记为不清晰并请求权威刷新。
- GPU history pass 的 array SRV/RTV 必须各自限制为单 slice；所有公开 composition 操作的全部出口解绑 `t0..t13`、`b2` 和 RTV，并恢复全画布 viewport/raster state。没有 `ID3D11DeviceContext1` 时仍可用 transparent scratch copy 清理 L2 tile。
- `0/5/6/8` 在窗口线程只入 FIFO 并发布 control wake；绘制线程仅在 active/reconnect contact 全部结束后消费。页面不保留独立全尺寸 L2；切换和 resize 都从当前可见 RenderItem 恢复。
- Undo 控制台输出 page、item、实际 path、`hot_remaining` 和可选 `history_end=true`；Redo 输出 page、item、背景恢复 `base`、`path=direct_draw`、`hot_rearmed` 和 `redo_remaining`；页面输出 key、action、current/count 和 restore path。

### 4. Validation & Error Matrix

| Condition | Required behavior |
|---|---|
| 热前像 key/state/尺寸匹配 | tile 原样复制回 L2，随后隐藏 RenderItem |
| 前像超预算、淘汰或 generation 不匹配 | 不改变 visibility，转入 composition/ordered replay |
| composition 节点缺失 | 按需重建；资源不足时逐 tile ordered replay |
| 候选冷恢复失败 | visibility 保持原值，并尝试恢复撤回前 tile |
| Redo expected 或 raster state 不匹配 | 不改变 visibility/redo 栈；请求权威刷新处理不可信 L2 |
| Redo raster/resolve/visibility 失败 | 取消未提交热前像，恢复当前隐藏 history；候选仍可重试 |
| Undo 后成功追加新 Stored Stroke | 立即清空该页 redo；后续 RenderItem/GPU 失败也不恢复旧分支 |
| 当前区间 Undo 到 `undoFloor` | 有跨 Clear 资格时，Desktop 消费最近恢复点（内存或快照文件），白板/PPT 依次用 `clearUndoHistory`、`boundaryFallback`、单页 `LoadPreviousInterval`（读该页最后版本中 Clear 之前的部分）最多恢复一次；恢复画布以 floor 0 逐笔撤空 |
| `A -> Clear -> B -> Clear -> C` | 当前只合成 C；撤空 C 后最多加载 B，B 可继续逐笔撤空，但不得加载 A |
| 空内容 Clear | no-op，不写 UInk Clear、不替换 runtime、不改变 raster state 或 revision |
| 翻页、Resize、viewport 移动 | 保留各 Canvas redo 栈；只失效不兼容的显示缓存或热前像 |
| Cache policy 降低 | 先淘汰最旧热项/LRU 节点；提高预算不恢复已淘汰内容 |
| Resize | 丢弃不兼容热前像、更新 raster generation；保留 Canvas-local footprint 和 tile 索引，并从 CPU history 恢复当前页 |
| 首页按 `8` / 空页按 `5` | 明确 no-op，不改变 Page、history 或 L2 |
| 极端但有限 Stored 坐标 | 文档原值不变；sidecar 无法精确量化时使用保守可见 footprint，不得使有效 Stroke 无 RenderItem |

### 5. Good / Base / Bad Cases

- Good：当前区间 Stroke redo 直接局部绘制并重备热前像；到 `undoFloor` 后最多物化最近旧区间并全量 replay，恢复出的 Stroke 可撤空且不再跨 Clear，其他 Page/Slide 不变。
- Base：composition budget 为 0 时仍可按当前隐藏顺序逐 tile 重放；屏外 redo 只恢复运行时 visibility，空白页切换只清空并呈现透明 L2。
- Bad：为 redo 保存全尺寸后像、先弹 redo/恢复 visibility 再尝试 GPU 绘制、把 Clear 当成 runtime RenderItem，或 durable 后仍让全部旧区间常驻 controller 内存。

### 6. Tests Required

- CPU 测试断言 4K 为 510 个 128 tile、默认 1024/20 热预算、512 composition 槽、FIFO/LRU/pin 和 0 禁用。
- 覆盖 Pen/Highlighter/Eraser、单点、负坐标、屏外/极端有限坐标、AA padding 和跨 4K 稀疏对角线 footprint；小数正负 viewport 的 screen block 每边不得超过 128，且边缘 partial block 必须落在窗口内。
- 覆盖稳定 RenderItem 顺序、连续 O(1) 尾撤回、`A/B/C -> Undo C/B -> Redo B/C`、`undoFloor` 截止、Clear 恢复画布逐笔撤空且第二次跨边界被拒绝、空 Clear、错误 expected 不变、隐藏分支后 append 清空 redo、每页隔离、Tile 引用、32 项 Block、范围分解、visibility identity、旧 tile membership 清理和局部 generation 失效。
- 真实隐藏Host验证Desktop/PPT `A1/A2→Clear→B1/B2`：Undo B→Undo Clear→Undo A到空停止，Redo A→Clear→B到最新；覆盖新Stroke取消、跨页、canonical durable clean/dirty park重入和空页availability。CPU probe须共用生产late-load predicates，用真实追加/Undo验证旧revision在再回floor后仍拒绝，恢复点保留且新请求可接受。
- 静态核对首次提交顺序、Redo 的 draw/capture/resolve/visibility/state/commit 顺序、`6`/`VK_NUMPAD6` 自动重复过滤、无 readback/postimage/wait、单 slice SRV、所有 pass 解绑、事务式 cold undo/redo、FIFO Canvas command 和控制台字段。
- Debug/Release ARM64 完整解决方案 Rebuild并运行两套控制台测试；可见窗口和 D3D Debug Layer 未执行时必须明确标记未验证，不能用静态检查替代。

### 7. Wrong vs Correct

Wrong：`Undo -> visible=false -> 尝试全局重绘；失败后留下空白或半恢复画面。`

Correct：`选择最后可见项 -> 热前像命中则复制；否则只在受影响 tile 构建排除该项的候选画面 -> 成功后提交 visibility -> 失败则恢复原范围。`

Wrong：`Redo -> 先恢复 visible/弹栈 -> 尝试绘制或复用后像；失败后历史和 L2 分叉。`

Correct：`校验 beforeState -> 必要时恢复隐藏态背景 -> 直接绘制并捕获前像 -> resolve 成功后提交 visibility/state -> commit 热前像；失败保持候选隐藏并恢复受影响 Tile。`

Wrong：`AppendClear RenderItem -> 透明 operator 覆盖旧像素 -> 全部 Clear 前 Stroke/history 永久驻留 controller。`

Correct：`封存 UInk Type 6 -> fresh runtime + 全量透明 Present -> durable 后释放 fallback -> 到 floor 时按 page/interval 严格加载。`

## Highlighter Geometry

- 画刷固定为画布 Y 轴方向的 `6.25×50px` 矩形，指针位于矩形中心；路径、笔倾角和设备方向都不旋转画刷。
- 连续点距离不超过 `0.25px` 时去重；累计位移超过阈值后再生成新 sweep。
- 单点生成一个居中矩形；每对相邻点生成该矩形沿中心线平移的凸扫掠区域。
- shader 以 X/Y 轴向边界和线段法线边界的半平面交集计算 sweep；零长度退化为矩形 SDF。
- 相邻 sweep 通过 Add/MAX、Retain/MIN coverage union 连接，不生成 round join、cap 或 short mark primitive。
- CPU bounds 与 GPU AABB 都使用 `halfSize=(1.25,25)`，并分别保留现有 `3px` dirty padding 与 `2px` shader quad padding。
- Down 起允许 L0 点击矩形和 prediction；`12px` 不再是可见性、完成态或几何分支。
- L1 只增量缓存活动态稳定 sweep；Up 从最终 Stored Stroke 的真实中心线重建完整 sweep，单点生成一次点击矩形。

上述尺寸和去重值仍属于实验参数。修改任一值时必须同时验证 CPU bounds、HLSL coverage、L0/L1 切片、缓存完成态和单点行为。

## Dirty Rect Contract

- 每个 rect 在资源操作前裁剪到当前画布。
- L0 更新的 dirty rect 是上一帧 L0 与当前 L0 的并集，确保旧预测被清除。
- 第一帧、窗口重新暴露或呈现失败后的恢复使用整画布。
- stroke dirty 同时包含稳定提交和最终 live 几何。
- resize 只保留新旧画布左上角交集，不缩放历史墨迹。

## Transparent Presentation Contract

- 原生绘图窗口不带 `WS_VISIBLE` 创建；完成 presenter 初始化和首个透明画布提交后才显示。窗口类不得配置会在初始化期间暴露实色背景的 GDI 画刷。
- DirectComposition swapchain、visual tree 和 `Commit` 全部成功，不代表驱动一定按 premultiplied alpha 合成；透明正确性必须通过真实桌面背景验证。
- 所有适配器统一按 DirectComposition、DWM extended frame、ULW 的顺序尝试；厂商、架构或 OS 标签本身不能作为提前降级依据。
- 若要增加设备或驱动专用兼容路径，必须记录 OS、VendorId、DeviceId、SubSysId、Revision、UMD driver version 和真实桌面背景视觉结果；首选模式失败时仍按既有清理和回退协议继续。
- ULW 的 `1/255` alpha 只存在于 CPU 输出副本以维持窗口命中，不能写回 L0/L1/L2 或改变墨迹 alpha。

## Scenario: 画布调试背景板与可视化标记（2026-11-05）

### 1. Scope / Trigger
- 触发：设置“画布调试”开启后，Draw3 绘制线程在合成阶段多画一块调试板，并在可视化模式下画触摸标记；会改动合成路径、脏区与 idle 等待。任务：`11-05-canvas-debug-overlay`。

### 2. Signatures
- `Host::SetCanvasDebugOptions({enabled, visual})` → `DrawingController::canvasDebugOptions_`（原子，bit0=enabled，bit1=visual；`==3` 才是可视化探测）。
- 采样/板子/标记 CPU 侧：`Draw3.CanvasDebug.cppm/.cpp`；GPU 侧：`Draw3.RendererDebugOverlay.cpp`（复用 shape-20 pass，“under”混合）。
- 合成：`CompositeLayersToBackBuffer` 与平移回退路径均为 `CopyResource(L2) → ApplyOperatorLayers(L1/L0) → DrawDebugPlateUnder`。

### 3. Contracts
- 板子在**全部笔迹层（L2/L1/L0）之下**，只在板子矩形内用 under 混合；矩形外沿用原 `CopyResource` 快路径。不得把板子画进 L0/L1/L2（否则实时橡皮会擦掉板子）。
- 关闭时合成结果必须与基线逐字节一致；关闭路径只允许一次原子读取/布尔判断，不创建资源、不加脏区、idle 仍走原阻塞 `WaitDequeue`。
- 脏区：板子“旧∪新”、每个标记（含文字）“上一帧∪当前帧”并入 `frameDirty`，最终提交脏区取并集；DPI 变化重建图集前必须先取 `VisibleBounds()` 并入脏区，关闭/设备重建/ClearCanvas 同理清理旧区域。
- 热路径无格式化/分配：文字只在 0.5s 快照或行变化时生成；板子缓存纹理仅在内容变化时重绘。
- 开启时 idle 用带超时（≤0.5s）的 `WaitForWake`，唤醒代数在 `tryConsumeOneIngress` 之前捕获，避免丢唤醒。

### 4. Validation & Error Matrix
- 调试开启且板子可见 → `auxiliaryCleanVerificationPending` 不得触发每轮强制全量 ULW present，否则 Selection 模式空页面会忙循环；条件需包含 `!(overlay && overlay->PlateVisible())`。
- 设备丢失恢复 → `ReleaseResources` 释放调试 GPU 资源，`Ensure…` 报告 `recreated` 后重传并整板置脏。

### 5. Good/Base/Bad Cases
- Good：写字/擦除/翻页经过板子区域，已提交笔迹压在板子上，擦除处露出板子。
- Base：调试关闭，合成与脏区与未引入功能前一致。
- Bad：板子尺寸或 DPI 变化后旧区域残留；Selection 空页面 CPU 满载。

### 6. Tests Required
- `app/draw3-canvas-debug`：关闭时合成 == L2 逐字节；板子矩形外像素与基线一致；透明 L2 处显示板色、不透明 L2 在上、半透明正确混合；局部脏区只改自身像素；擦除处露板。
- `python Tests/run.py --all draw3/canvas-debug`：板子几何/脏区、FPS/无限制 FPS/帧负载、行生命周期、列对齐、DPI 变化旧新脏区。

### 7. Wrong vs Correct
- Wrong：把板子画进 L2 纹理，或每帧 `CopyResource` 整个脏区后再整块重画板。
- Correct：矩形内 under 混合、矩形外原快路径、板子缓存纹理按需重绘。

## Scenario: 可视化探测接触（2026-11-05）

- 可视化模式（`canvasDebugOptions_ == 3`）下，Down 在 `initializeStroke` 前走 `registerCanvasDebugProbe(handle)`：接触照常经 `ContactInputCoordinator` 入队，但**不创建 `RuntimeStroke`**，因此无笔画/擦除/手掌橡皮动作/撤销历史/触感/触摸平移。
- 不复用 `HandleSelectionDown` 的 `Discard` 路径（原 `DiscardSelectionDown`）：被隔离的接触读不到后续 Move/压力/面积。
- 每帧 `pumpCanvasDebugProbes()` 刷新快照，Up/Cancel 回收句柄，`sealPresentationContacts` 清空。
- 手掌橡皮红框实/虚：仅 Touch 接触、手掌橡皮总开关开、`area >= ThresholdAreaPixels()` 且长宽比 ≤ 3.5（同 `PalmEraser::State::Observe`）；cm 文字仅 `DisplayScale.physicalAvailable`。
