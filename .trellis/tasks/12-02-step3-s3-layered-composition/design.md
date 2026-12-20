# S3 技术设计：分层合成与桌面形状编辑／光标层

基线 `refactoring/draw` `8bb70ad2`；S2 完成后的结构（每目标呈现器、切换事务、视图绑定）为前提。行号只供定位。现状见本任务 `research/s3-presentation-layers-current-state.md`（“S3 调查”）与 S5 任务 `research/s4-s5-whiteboard-window-controls-current-state.md`（“S4/S5 调查”）。2026-12-02 经三轮 Codex 只读审查后整体改写，正文即为定稿。

## 0. 分阶段

S3a Draw3 D2D 与 UI3 工厂来源 → S3b 层模型、DComp 子 visual 与命中版本 → S3c 墨迹解析／最终合成边界与手动合成 → S3d 光标层（含 ④⑤③） → S3e 目标输入路由与形状编辑层、删除 SelectionOverlay → S3f 调度、waitable／DWM 相位、休眠、调试框与规范。每阶段单独构建、门禁、Codex 审查、提交。

## 1. S3a Draw3 上的 D2D

- `GraphicsDeviceResources` 增加 `d2dFactory`（`D2D1_FACTORY_TYPE_SINGLE_THREADED`，`ID2D1Factory1`）、`d2dDevice`、`d2dContext`；随设备创建与设备丢失重建，代次随 Draw3 设备代次。
- **不用 UI3 的多线程工厂**：多线程工厂在 D2D 调用期间持工厂锁，UI3 渲染线程（常在 WARP 上）`EndDraw` 时间长，会让墨迹线程等锁。
- **线程独占**：Draw3 线程独占其 D2D 工厂、D2D/D3D 上下文、目标位图与所有 GPU 缓存；UI3 侧只交付 CPU 数据（布局、文本、状态快照）。
- **UI3 工厂来源**：`UIRendering` 的几何、描边样式改为从当前绑定上下文取工厂（`ID2D1DeviceContext::GetFactory` 返回 `ID2D1Factory`，需要 `ID2D1Factory1` 的调用点显式 QI），不再调用 `GetGeometryFactory()`／`SharedD2DFactory()`（`UI3.Renderer.cppm:219`）；缓存的几何（圆头描边 `UI3.Renderer.cpp:737`、超椭圆 `:1989` 起）按“工厂 + 设备代次”区分；审计所有无上下文创建几何的调用点，改为有上下文时创建。DirectWrite 工厂（SHARED，线程安全）与字体集合继续共享。
- **代次命名空间**：Draw3 侧 D2D 代次与 UI3 分开（高位标记），避免 SVG/PNG 位图缓存只比代次数值时误命中；Draw3 侧使用自己的图元实例。
- **每次 D2D 绘制的顺序**：开始前解除与目标纹理冲突的 D3D 绑定；`BeginDraw` → 绘制 → `EndDraw`；处理结果（`D2DERR_RECREATE_TARGET` → 重建 D2D 资源；设备移除 → 走 Draw3 设备恢复）；`SetTarget(nullptr)`（沿用 `Draw3.RendererPattern.cpp:312–313`）；渲染器“状态失效”入口使下一个 D3D pass 完整重绑（着色器、输入布局、混合、光栅、视口、RT、SRV、采样器、常量缓冲）；实施时核对各 pass 是否已完整设置。
- 验证：Draw3 设备（HARDWARE、WARP）上画 UI3 场景，与 UI3 设备结果像素对照，固定 DPI、alpha 模式、文字抗锯齿模式；分别注入 `D2DERR_RECREATE_TARGET` 与设备移除。Win7 SP1 + Platform Update 实测列入最终集成。

## 2. S3b 层模型与 DComp

### 2.1 类型
```text
enum class LayerKind { ShapeEditor, Controls /*S5*/, Cursor };
struct LayerTile {               // 一块独立纹理（光标层每个光标一块；其他层通常一块或按区域分块）
  RECT bounds;                   // 目标客户区像素中的位置
  SIZE capacity;                 // 纹理容量（≥ bounds，按档扩容）
  bool visible, redraw;
  LayerDebugFrames debug;        // 红/绿/蓝框状态
};
struct PresentationLayer {
  LayerKind kind; std::vector<LayerTile> tiles;
  LayerClock clock; LayerSleepLatch sleep;
  uint64_t candidateRevision, committedRevision;   // 命中只用已提交版本（§2.3）
};
```
- 层表属于目标（S2 `PresentationTarget`），随目标建立与释放。完整层树顺序（D13–D15）：**画布视图节点**（本期 1 个；视图内为背景栈 → 墨迹，物理上同一交换链）→ **形状编辑层** → **控件层**（S5）→ **光标层**（最上）。容器允许多个画布视图节点（将来板中板插在主视图之上、上层之下）。

### 2.2 DComp 树与 surface 更新
- 基线为 Win8 V1 树（现有动态加载 `DCompositionCreateDevice`，`TP:1513–1522`）。root visual 下：画布 visual（`SetContent(swapChain)`，现状）→ 形状编辑容器 → 控件容器 → 光标容器；每个块一个子 visual，内容为 `IDCompositionSurface`（`CreateSurface(capacity, B8G8R8A8, PREMULTIPLIED)`）。
- 更新规则：`BeginDraw` 取 `IDXGISurface`，用 Draw3 的 D2D（包装为位图目标）或 D3D 绘制；**首次更新覆盖整个 surface**，之后使用返回偏移，写满请求区域（先清旧像素）；不跨更新缓存返回对象；同一 DComp 设备同一时刻只有一个活动更新（都在绘制线程串行）；`EndDraw` 后才 `Commit`。
- 移动：只改 `SetOffsetX/Y`，内容不变不重画（光标移动即如此）。
- 扩容：按 2 次幂档或 256 像素块只扩不缩；闲置且明显过大时收缩（借鉴主栏 `CanShrinkIdleBarBacking`：现容量像素 > 2× 所需且差额 ≥ 256K 像素）。
- 退休与恢复：上层 surface 纳入 `DirectCompositionPresenter::Reset` 的有界退休与 `RecoverFromRuntimeFailure` 重建；设备丢失时层表全部失效并按当前状态重建；退休超时隔离旧树并计入待退休计数（S2 计量）。
- 平移：DComp 下叠加物不在画布 backbuffer，`CollectPanOverlayBounds` 与收敛循环中的叠加物部分在 DComp 路径不再参与（手动合成路径保留）。

### 2.3 命中版本与提交失败
- 每层维护候选与已提交两个版本：一轮中光栅化完成的块只推进候选。**DComp**：本轮 `Commit` 返回成功后，把参与该批次的层推进为已提交；画布 `Present1` 成功不推进上层版本。`Commit` 失败：丢弃本批候选，下轮按当前状态**重建完整候选批次**（所有上层块的内容、偏移、显隐与树挂接全部重设，而不只是重画内容）；连续失败则退休该 DComp 树、进入呈现器运行期恢复。口径区分“批次受理”（`Commit` 成功，即推进命中）、“合成器处理完成”（热路径不等待 `WaitForCommitCompletion`）、“实际可见”（上层不追踪）。
- **手动合成**：见 §3.3。
- 故障注入：扩容、偏移变化、Resize、选择态切换、设备丢失、`Commit` 失败。

## 3. S3c 墨迹解析／最终合成边界与手动合成

### 3.1 墨迹解析与背景（供 S4 与将来的媒体背景）
- 现状合成先把 L2 拷贝到输出，再应用 L1/L0 的 Add＋Retain×Below 算子（墨迹算子绑定 `Draw3.Renderer.cpp:373`），白板图案在其后以 under pass 画到下面（混合状态 `INV_DEST_ALPHA, ONE`，`Draw3.RendererPattern.cpp:46–49`）。若先画背景再叠墨迹，L2 拷贝会覆盖背景，Retain（橡皮）会乘到背景上。
- 合成分两段：
  1. **墨迹解析**：对脏区在透明底上得到预乘的墨迹结果（L2 拷贝 + 算子 + 激光等画布内容，不变）；
  2. **最终画布合成**：背景栈以 under pass（dest-over）依次画到墨迹之下，顺序从最靠近墨迹的来源开始（将来的媒体 → 纹理 → 底色）；橡皮与 Retain 永远只作用于墨迹。
- DComp 画布交换链与手动合成的 `cleanCanvas` 使用同一合同。验收读回：活动橡皮、半透明荧光笔、冷页占位、滚动条带处的像素。

### 3.2 `cleanCanvas`（“不含上层的画面”）
- 与 backbuffer 同尺寸，内容为最终画布合成结果（背景＋墨迹）。
- 生命周期：**桌面／PPT** 只在有上层可见时分配，上层全部隐藏超过 3 秒、进入桌面选择态或离开环境时释放；**白板**常驻（D16），白板移动模式不释放，离开白板（最小化、关闭）释放，设备重建后重新分配并整帧重建。
- 首次分配（或释放后重新分配）时整帧构建一次再参与合成。内存计入 S2 的按目标计量（4K 约 32 MiB，1080p 约 8 MiB）。
- 断言：选择态、有无上层脏区、白板最小化离场、设备重建四种情况下的分配与释放。

### 3.3 手动合成的提交与命中发布
- 每轮：画布到期则把画布脏区解析并合成进 `cleanCanvas`；损伤区 = 画布脏区 ∪ 各变化块的旧位置 ∪ 新位置；对每个损伤矩形从 `cleanCanvas` 复制到 backbuffer，再按 Z 序叠上与之相交的块（各层**最近一次成功**的纹理），调试框画在块上方；在截止时刻**一次提交**：Win7Dwm 与白板 HWND 链 `Present1`（≤16 矩形，超出则合成外接矩形并完整重画该区域），ULW 逐矩形调用 `UpdateLayeredWindowIndirect`（每次一个 `prcDirty`）或外接矩形。
- 白板 Win8+ HWND `FLIP_SEQUENTIAL` 回退（S4，罕见路径）：**不使用滚动矩形**，平移整帧重画（与 Win7 一致）；backbuffer 损伤处理沿用现有 composition 链（同为 `FLIP_SEQUENTIAL` 2 缓冲）。这样 `cleanCanvas` 不需要随滚动平移，也不需要为 HWND 链另建滚动回执。
- 命中发布：某层块的全部损伤区域都在本轮提交成功后，推进该层已提交版本。**ULW 路径凡本轮有上层块变化，就用一个外接矩形一次提交**（不走多步逐矩形提交），避免“新按钮已显示、命中仍是旧的”的部分成功；多步提交只用于仅有画布脏区的轮次。提交失败时不推进命中，下一轮整块重画。
- 选择态（桌面／PPT）输出切到 DrawpadPresentation 辅助 ULW，上层全部隐藏（编辑器已在选择态失焦、无绘制光标），辅助输出读回不含上层的画面，与现状一致。

## 4. S3d 光标层

- `buildDrawingCursorVisuals` 产出的每个光标映射为光标层的一块；激光笔尖、调试标记同样各为一块。`FrameOverlaySet` 继续作为“本帧叠加物描述”，DComp 路径由层消费，手动合成路径按 §3.3 合成。
- 容量：普通光标固定小块；橡皮精灵按现有 2 次幂档（`ResolveEraserCursorBakeShortSide`）定容量，笔速橡皮直径变化在同档内只改偏移与重画，跨档才扩容；多指时各块独立，不求并集。
- 提交节奏：光标块位置每个显示刷新周期最多提交一次（DComp：并入该轮 `Commit`；手动合成：并入该轮提交），取代悬停无限速提交；接触中光标仍随画布帧。
- **光标呈现策略**（每目标、每模式，D15）：
  - 桌面／PPT 绘制态：光标层画画布光标（现状语义）；桌面选择态：无绘制光标（现状）。
  - 白板绘制态：光标层画画布光标，指针在控件上也显示；白板窗口隐藏系统光标。
  - **白板移动模式**：光标层不画；改用系统光标——鼠标为“抓手”（张开手，拖动中握拳手），笔为系统默认小圆点，触摸无光标。光标资源与 `WM_SETCURSOR` 处理在 S4 的白板窗口；S3 只提供“当前应显示画布光标还是系统光标（及种类）”的策略查询。
  - `WM_SETCURSOR`（S4 实现）：客户区且策略为画布光标时 `SetCursor(nullptr)` 并返回 `TRUE`；策略为系统光标时 `SetCursor(对应光标)` 并返回 `TRUE`。
- ④ 跨档烘焙：先在 Release 构建计时；若单次 > 2 ms：方案 A 在升档阈值前的空闲片段预烘焙下一档；方案 B 改 GPU 生成精灵（按形状 SDF 画入纹理并生成 mip）。按实测选一。
- ⑤ 激光抽动：加帧级诊断（输入点时间、预测是否参与、笔尖位置序列），对比预测开／关；定位后修，否则把数据写入 `research/`。
- ③ 橡皮下方为空的快路径：`cleanCanvas` 落地后测橡皮擦除帧合成开销，收益 < 10% 则不做。

## 5. S3e 目标输入路由与形状编辑层

### 5.1 `TargetInputRouter`（S5 复用）
- 属于目标（D14），只在绘制线程运行。按层树从上到下持有命中提供者 `IInputHitProvider{ HitTest(point, source, committedRevision) -> optional<Claim>; Deliver(ContactEvent); Cancel(ContactId) }`，最后兜底为画布视图（S2 `HitCanvasView`）。S3 注册形状编辑；S5 为白板注册主栏面板、主栏、左右翻页。
- 现有拒收观察通道 `TryReadObservedContact` 只在 `Quarantined` 状态给位置，关闭、释放、复用统一返回 `Ended`（`Draw3.ContactInput.cpp:1044–1057`），**不用于控件输入**，只保留光标观察用途。
- **“已路由”生产者状态**：协调器为被认领的接触保存有序事件：Down、Move（中间点可合并）、Up 或 Cancel；Down 与终态永不合并、不丢弃。若绘制线程消费 Down 之前 Up 已到达，Down 与 Up 成对交付（同轮短点按也各交付一次）。被认领的接触不进入墨迹准入。
- 接触身份冻结：接触 ID + 代次、来源（笔／触摸／鼠标）、目标客户区与世界坐标（S2 `ViewTransform`）、命中时的层已提交版本、捕获票据。Down owner 固定，跨区拖动不改归属。
- 消费方式由提供者决定：同线程直接调用（形状编辑、翻页，在本轮处理）；投递到其他线程的邮箱（S5 主栏实例，交互在 UI3 worker）。**认领时预留票据**：邮箱型提供者在认领 Down 时必须同时预留 Down 与一个终态槽，预留失败则不认领，该接触按“拒收至终态”处理（不落墨、不交付）；拥塞时只合并 Move，终态不丢；动作绑定原始接触代次，由消费方在执行处复核；路由不持锁调用外部线程。
- **唯一按下来源**：RTS 模式下鼠标的按下与抬起只取 RTS 鼠标包，WM_POINTER 模式只取指针消息；`WM_MOUSE*` 只用于悬停，不产生路由的 Down，避免重复投递。
- **触控板导航与控件命中**：WM_POINTER 下 `DM_POINTERHITTEST` 关联 DirectManipulation、RTS 下 Win11 触控板入口，都在接管前查询同一份已提交命中快照；落在控件上的触控板手势不启动画布导航。
- 取消：失焦、失去捕获、环境切换（S2 事务 T0）、提供者注销时，对其已认领接触发 Cancel；邮箱型提供者注销前等待 Cancel 被确认（有界等待，超时记日志后强制回收）。
- 鼠标：RTS 模式下 `WM_MOUSE*` 本就只驱动光标反馈，经同一路由做命中、悬停（hover／press 动画）与按下归属；WM_POINTER 模式同理。
- 用例：同轮 Down/Up、Down 前 Up 已到达、跨区拖动、失焦、失去捕获、切环境、邮箱拥塞、提供者在接触中注销。

### 5.2 形状编辑层
- `ShapeEditorSurface` 实例移到绘制线程，由控制器持有；`Configure`（快照、显示器工作区、避让障碍）、`Advance`（层时钟）、`Draw`（Draw3 D2D 画入形状编辑层块）、`Bounds`、`Hit`、`CommitPresented` 都在绘制线程调用。避让障碍：桌面读主栏窗口矩形；白板由 S5 从同一层树的主栏层块（已提交版本）提供。
- 快照：控制器仍发布 `ShapeUiSnapshot`（主栏读）；编辑器直接读控制器内部同一份快照与 S2 的 `ViewTransform`。
- 动作：`SetActionSink` 接到控制器本地队列（`shapePreviewSlot` 同一入口），同轮生效，不经 Host bridge 与唤醒；`IntentSender()` 产品单例路径保留给其他调用方。
- 光照订阅：回调改为 `PublishControlWake(Layer)`（现写死 `Request(Client::SelectionOverlay)`，`Bar.ShapeEditor.cpp:57–67`）。
- 输入：作为路由的命中提供者（同线程消费）；本地预测 `EditSession` 改在绘制线程同轮运行。
- 删除：`SelectionOverlay.cpp`、窗口角色 `WindowRole::SelectionOverlay`、`Client::SelectionOverlay`、`PlaceSelectionOverlayBelowBar` 与首次显示放到主栏下的分支、相关测试；`Bar::RetryShapeUiIntents`／`ClearShapeUiIntents` 改由控制器生命周期驱动。
- 主栏联动：快照发布回调继续请求主栏重画（构造提示、会话开闭）；完成编辑后的工具恢复（`RestoreToolAfterShapeEditing`）触发点从 SelectionOverlay 的 `Tick` 移到快照发布回调。

## 6. S3f 调度、waitable 与 DWM 相位、休眠、调试框

### 6.1 层时钟
- 每层 `LayerClock{ nextDue, rateHz, active }`：画布按 `target_fps`；控件／编辑层按 UI 刷新率（与 UI3 的 30／60 Hz 设置一致）；光标随指针、每显示刷新周期最多一次。循环频率取活动层中最高者；全部静止 `WaitDequeue` 零唤醒。唤醒增加 `Layer` 种类（现只有 General/Command）。

### 6.2 两条时间线（D17）
- **DComp 路径**（每轮）：
  1. 若画布有工作且 waitable 启用：按现有 `PrepareFrameLatency` 有界等待画布交换链的 waitable——**只约束画布**，防止画布呈现排队、降低延迟；上层与 `Commit` 不等待它。
  2. 消费输入与命令；画布到期则合成并 `Present1`。
  3. 上层工作（§6.3）在剩余预算内进行。
  4. 有上层变化则 `EndDraw` 后 `Commit`；画布与上层都变化时，`Commit` 紧随本轮 `Present1`，以便落在同一次 DWM 合成。
  5. 计算下一个最早到期时刻，按 DWM 合成相位等待（现 `FramePhaseAdjustMs` 基于 `DwmGetCompositionTimingInfo`）。
- **手动合成路径**（Win7Dwm、ULW、白板 HWND 链）：消费输入 → 画布到期则更新 `cleanCanvas` → 上层工作在剩余预算内 → 按 §3.3 合成 → **在相位对齐的截止时刻一次提交** → 发布命中 → 等待。没完成的上层工作顺延，不推迟提交。
- **DWM 相位与 waitable 的适用范围**：waitable **只用于 DComp 画布交换链**且能力可用时（现有创建逻辑只为 DComp 尝试 waitable，`TP:2149` 一带；Win8.0 等不支持时走普通链）；HWND flip 回退与 Win7 `SEQUENTIAL` 链都没有 waitable。相位来源沿用现状：DComp 分支用交换链 `GetFrameStatistics`，Win7Dwm 用 DWM 合成时序（`TP:3123` 一带）；HWND flip 与 Win7 Aero 白板链接入 DWM 合成时序；Win7 Basic 只按帧节拍。等待画布 waitable 仍是现有的有界等待，等待期间到达的输入照常入队，到期的上层工作在等待结束后的同一轮处理。

### 6.3 上层工作的粒度与保底
- 工作单元 = 一个块的一次光栅化；单元不可中断。开始一个单元的条件：本轮剩余预算 ≥ 该块耗时的滑动估计（EMA）。
- 保底：某层被连续顺延超过 50 ms，则在本轮提交**之后**、进入等待之前执行它的一个单元——最多让下一轮画布开始推迟一个单元的时间，不影响本轮墨迹提交。
- 每轮先为画布提交预留时间（按画布合成与提交耗时的 EMA），上层单元只用剩余部分。
- 指标（AC）：实际提交次数；墨迹从输入到提交的延迟与基线对照不回退；上层最长推迟时间（目标 ≤ 100 ms）；单元耗时分布（参考机 p95 目标 ≤ 4 ms，实测后定）；注入“超慢块”时画布提交仍按时。

### 6.4 休眠与调试框
- 每层 `LayerSleepLatch` 复用 `UI3::DebugFrameSleepLatch` 语义：活动结束补一帧（调试时为绿框）后休眠。
- 调试框复用 `UI3::ResolveDebugDamage`／`ResolveDebugFrameRect`／`ResolveDebugFrameColor`（`UI3.DirtyRegion.cppm:16–26, 345–433`）；蓝框 `RGB(0,120,255)` 提到 UI3 公共常量，表示该层块的纹理边界。开关沿用 UI 调试显示（`BarUiDebugModeEnabled`）。DComp 画在块纹理内，手动合成画在块上方；不进入画布内容。

### 6.5 诊断
- 层：创建／扩容／释放、`cleanCanvas` 分配与释放、休眠与唤醒原因计数（现有性能或画布调试开关下汇总，不逐帧写普通日志）。
- 路由与准入（11-30 §8）：区分未收到 Down、穿透、被控件认领、拒绝准入（掌触／拒收）、正常建笔；事件级，带 S2 的事务 ID 与场景身份。

## 7. 测试
- headless：层块容量扩缩；层到期调度（多层不同频率、墨迹优先、保底、全静止零唤醒）；命中版本推进与 `Commit` 失败；手动合成命中发布与 ULW 部分成功；路由合同全部用例；光标呈现策略（含白板移动模式）；调试框几何；UI3 工厂来源改动后的 UI3 现有绘制用例。
- 产品自检：
  - `--draw3-layers-test`（新）：DComp、手动合成（Win7Dwm 不可用时以 ULW 覆盖）三路；光标移动不触发画布重合成；`cleanCanvas` 生命周期四种情况；像素对照；墨迹解析与背景边界的读回。
  - 形状编辑：现有形状编辑自检与 UI 离屏用例改在 Draw3 宿主上运行；编辑层命中的接触不落墨，层外接触落墨。
  - 回归：`--draw3-hidden-test`、`--draw3-pan-scroll-test`、`--draw3-pan-scroll-swapchain-test`、`--draw3-canvas-debug-test`、`--draw3-laser-resources-test`、`--draw3-palm-eraser-test`、形状系列、PPT 系列。
- 测试边界：S3 只用测试目标窗口验证层与 `cleanCanvas` 生命周期（真实白板窗口的最小化离场在 S4 验证）；本机无 Win7Dwm 真路径，手动合成以 ULW 覆盖，Win7Dwm 单列最终集成。
- 实机（最终集成）：Win7 Aero（Win7Dwm）与 Win7 Basic（ULW）下光标与编辑层；DComp 设备上控件开关时是否仍获得 Independent Flip（PresentMon／ETW）；D2D 在 Win7 PU 的 HARDWARE 与 WARP。

## 8. 风险
- D2D 与 Draw3 共用即时上下文的状态干扰：以“D2D 后完整重绑”与像素对照兜底。
- UI3 工厂来源改动面：遗漏会在运行期报 `D2DERR_WRONG_FACTORY`，以离屏多宿主测试覆盖。
- 形状编辑迁移线程：动画、输入、动作原本跨 UI3 渲染线程与 worker，迁移后集中在绘制线程，靠 §6.3 防止占用墨迹帧预算。
- DComp 每轮 `Commit` 增加：只在层变化时提交，并统计次数。
- 选择态与 PPT 交接依赖“主画布一张图”的回执机制；上层不参与回执，选择态下桌面上层全部隐藏。
