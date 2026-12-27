# A 设计：层容量规则、UI3 包络抽离与纹理复用

基线：`9088b985`（refactoring/draw）。行号只用于定位，以当前代码为准。调查依据：父任务 `research/findings.md` §0–§12。

## 1. 现状要点

- 容量：`Layers::ResolveLayerCapacity`（`Draw3.PresentationLayers.h:63`）每边取 2 的幂、只增；仅在休眠且浪费 ≥256K 像素时收。由 `ResolveTileCapacities`（`Draw3.TransparentPresentation.cpp:1514`）对所有块调用。
- 橡皮光标：`ResolveEraserCursorLayerCapacity`（`Draw3.PenCursor.cpp:718`）按烘焙档 ×1.25 + 6 再取 2 的幂、永不缩；`CursorLayerFrame::Stage`（`Draw3.DrawingController.cpp:8705`）只在内容类型或形状变化时清零容量。
- 形状编辑：`ShapeEditorLayer::Update`（`Draw3.ShapeEditorLayer.inl:203`）按 512 网格切块，每块 `DrawLayerTile` 都完整调用一次 `Draw(dc)` 并各自结束一次 UI3 帧。
- 纹理新建：`PrepareWorkUnit`（`TransparentPresentation.cpp:3197`）对每个脏块 `CreateSurface(capacity)` 并整块首绘；`PaintManualTile`（1627）每次 `CreateTexture2D`。`ApplyLayer`（约 1812）用新 surface 替换 visual 内容后旧的直接释放。
- 对齐临时纹理：`DirectCompositionPresenter::UpdateTile`（约 1740）在图集偏移为奇数时每次新建 `request` 大小的临时纹理。
- 末帧：`UpdateSleepFrames`（`PresentationLayers.h` 约 282）设 `debug.finalFrame` 不看调试开关；`TileChanged`（约 146）把它算作变化。
- 主栏包络：桌面逻辑内联在 `CalculateDirtyAndDrawPresent`（`Bar.RenderLoop.cpp:7782` 起；当前内容外框 9039–9044、容量所需外框 9058–9080、活动判定 9101–9135、预测包络 9139–9600、视口 9607–9638、容量 9684–9718）；纯函数在 `Bar.WindowGeometry.cppm`（`ResolveBarWindowAnimationRange` :66、`ResolveBarWindowAnimatedRect` :93、`ResolveBarWindowCapacity` :443、`BarWindowViewportController` :506）；`ValueRange` lambda 在 `Bar.RenderLoop.cpp:7833`。宿主路径 `RenderExternal`（7315–7703）只算当前外框（7548–7582）。

## 2. 容量策略（UI3）

新增 UI3 模块 `UI3.SurfaceCapacity.cppm`（登记 `Inkeys.vcxproj`、`.filters`、`InkeysHeadlessTests.vcxproj`）。UI3 目前全是模块，Draw3 的 `PresentationLayers.h` 是普通头文件不能 import 模块，所以**策略函数放在 UI3 模块，层表头文件只存数据**，由 `TransparentPresentation.cpp` 调用。

```cpp
export enum class SurfaceCapacityPolicy : std::uint8_t { Fit, Dynamic, Viewport };
export struct SurfaceCapacityInput {
    SIZE current{};      // 已分配容量
    SIZE required{};     // 本帧内容尺寸（bounds）
    SIZE reserve{};      // Viewport：动画包络尺寸（为空表示无预测）
    SurfaceCapacityPolicy policy = SurfaceCapacityPolicy::Fit;
    bool idle = false;       // 层已休眠（上次提交为末帧）
    bool animating = false;  // Viewport：本帧仍在动画
    LONG maxExtent = 0;      // 设备允许的最大纹理边长（0 表示不限）
};
export SIZE ResolveSurfaceCapacity(const SurfaceCapacityInput&) noexcept;
export inline constexpr LONG SurfaceCapacityStep = 16;
export inline constexpr double SurfaceCapacityGrowth = 1.25;
```

规则（**宽、高两轴各自独立判定与取整**，再组合；结果至少 1×1，并截断到设备实际的最大纹理边长，极端输入饱和不溢出）：

| 策略 | 用于 | 每轴规则 |
| --- | --- | --- |
| Fit | 固定大小光标（箭头、笔图标、抓手）、激光尖、调试标记 | 容量 = required（不取整）。内容尺寸不变时容量不变。 |
| Dynamic | 形状编辑层、橡皮精灵、圆点光标、翻页块 | 本轴 required > current：本轴 = 向上取到 Step（required × 1.25）。否则若 idle：本轴 = required（**不取整**，保证安定时贴合，满足 R1 的 2 px 口径）。否则若本轴 required × 2 < current：本轴 = 向上取到 Step（required）。否则保持。 |
| Viewport | 白板主栏块 | animating：本轴 = max(current, required, reserve)（只扩，不取整，不乘 1.25）。不 animating（末帧）：本轴 = required。 |

说明：
- 两轴独立是为了避免“另一轴触发收缩、本轴随之重算”造成的抖动（审核举例：高 7、容量高 16，宽在 128↔129 之间变化时，若两轴一起重算，容量宽会在 128↔176 之间反复分配）。单测覆盖这个例子。
- 设备上限：D3D11 FL11 为 16384，FL10 为 8192，FL9_3 为 4096，FL9_1／9_2 为 2048；WARP 按其报告的特性级别。上限从 `Draw3.GraphicsInitialization.cpp`（约 97）已有的特性级别信息取得，作为 `SurfaceCapacityInput::maxExtent` 传入；增长余量被截断时以 required 为准，required 本身超限时沿用现有的失败处理（不在本任务改）。
- Viewport 与桌面主栏 ULW 视口语义一致（动画中按“当前内容 ∪ 预测包络”只扩，安定收回到内容）。桌面视口在内容外再加 2 px 余量（`viewportPadding`）；白板主栏块的 bounds 已含阴影与抗锯齿留白，A 的实现时先核对 `hosted->bounds` 与桌面 `currentContentBounds` 是否同口径，不同则在宿主侧补齐到同一口径，而不是在策略里加常量。
- Dynamic 的 1.25 倍与“减半才收”形成滞回，避免来回重建。
- 删除 `Layers::ResolveLayerCapacity` 与 `ResolveEraserCursorLayerCapacity`，调用点改用 `ResolveSurfaceCapacity`。`EraserCursorBakeShortSide` 等精灵档位逻辑不动（U5）。

## 3. 层块数据

`Layers::LayerTile` 增加（头文件不能 import UI3 模块，所以 Draw3 用同值枚举，由 `TransparentPresentation.cpp` 映射）：

```cpp
enum class CapacityPolicy : std::uint8_t { Fit, Dynamic, Viewport };
CapacityPolicy capacityPolicy = CapacityPolicy::Fit;
SIZE capacityReserve{};   // Viewport 用；块局部尺寸
bool capacityAnimating = false;
```

`ResolveTileCapacities` 把它们映射到 `SurfaceCapacityInput` 调 `ResolveSurfaceCapacity`。`idle` 取 `slot->sleep.sleeping`（与现状同源）。

各生产者设置策略：
- 光标层 `CursorLayerFrame::Stage`：`EraserSprite` 与随笔宽变化的圆点光标用 Dynamic，其余光标、激光尖、调试标记用 Fit。删除“按烘焙档定容量”的分支；保留“类型或形状变化时清零容量”的逻辑；**保留“另一触点升高共享精灵档时，块内尺寸未变也要重画”的触发**（`Draw3.DrawingController.cpp` 约 8765–8770 的 `repaint |= bakedShortSide` 比较）。
- 形状编辑层：Dynamic。
- 白板控件：主栏块 Viewport（reserve 见 §4），左右翻页 Dynamic。

## 4. 主栏动画包络抽离（U7）

### 4.1 UI3 部分（通用）

新增到 `UI3.Animation.cppm`（或新模块 `UI3.AnimationRange.cppm`，实现时二选一，以不引入循环依赖为准）：

- `UiScalarRange { double minimum, maximum; }`
- `UiPredictRange(const UiValueClass&)`：即现 `ValueRange` lambda（`Bar.RenderLoop.cpp:7833`），按段精确计算当前→目标（含中点关键帧）在曲线上的极值。
- 从 `Bar.WindowGeometry.cppm` 移入：`ResolveBarWindowAnimationRange`（改名 `UiResolveAnimationRange`）、`ResolveBarWindowAnimatedRect`（改名 `UiResolveAnimatedRect`），以及 `BarWindowViewportController` 中与窗口无关的“动画期间只扩、末帧收回”状态机（改名 `UiViewportController`）。`Bar.WindowGeometry.cppm` 保留窗口专用部分（`ResolveBarWindowCapacity` 的锚点对称、任务栏裁剪等），原名用 `using` 别名过渡，避免一次改动太多调用点。

### 4.2 Bar 部分（只保留一份主栏元素清单）

把 `CalculateDirtyAndDrawPresent` 中“活动判定 + 预测包络”（约 9081–9600）抽成协调器成员函数：

```cpp
struct BarAnimationEnvelope { bool active = false; RECT predicted{}; POINT anchorMin{}, anchorMax{}; };
struct BarDesktopEnvelopeExtras { /* 吸附目标指示器包络、底栏弹性外扩、fixedDrag/fixedRelease、居中吸底同姿态推导所需输入 */ };
BarAnimationEnvelope PredictMainBarAnimationEnvelope(BarRenderState&, const BarFrameInputs&, double zoom,
    const BarDesktopEnvelopeExtras* desktop);   // 宿主传 nullptr
```

- 桌面路径改为调用它，传入桌面专用输入；**桌面行为与像素必须不变**（以桌面主栏像素基准、底栏吸附与 `--ui3-idle-capacity-test` 等自检把关）。
- 宿主路径在 `RenderExternal` 宿主分支（约 7582 之后）调用它（desktop = nullptr），在 `HostedBarFrame`（`Bar.Main.cppm` 约 995–1015）增加 `RECT reserve`（布局坐标，= bounds ∪ predicted）与 `bool animating`（= active）。
- 预测前置条件：桌面在预测前做了若干姿态继承（主按钮、主栏、标志约 7877–7881；绘制、图形按钮、面板及子视觉约 8097–8110）。宿主路径现在先测量（约 7557）再无此同步。**把同步放到宿主测量与观察之前**，调用与桌面同一个函数，不复制代码。
- 坐标约定：布局坐标 → 白板客户区坐标（加宿主平移）→ 块局部坐标（减块 bounds 原点）。桌面视口保留带原点的矩形；宿主只取预测包络的宽高作为容量预算（DComp 以偏移定位，每帧 bounds 尺寸不超过包络尺寸即可）。
- 验证：首帧向左／向上展开的面板（包络原点在 bounds 左上之外）不被裁；动画结束后蓝框贴合。
- `WhiteboardControlsHost`（`Draw3.WhiteboardControlsHost.cpp` 约 515–523）把 `reserve` 与 bounds 做同样平移，写入主栏块的 `capacityReserve`（取尺寸）与 `capacityAnimating`。
- 接口按组件页预览可复用来设计（D 中迁移预览相机，见 D 的 design）。

## 5. 形状编辑层单块

- `ShapeEditorLayer::Update`：删除 512 网格循环；`clip`（内容包络 ∩ 画布裁剪）非空时只产生一个块，`screenTiles_` 只存一项。
- 结果：每次更新只调用一次 `DrawLayerTile` → 一次 `Draw(dc)`、一次 UI3 帧结束（顺带消除每块清一次文字格式缓存、柔光遮罩计数凑不满的问题）。
- 包络不变（浮条、面板、手柄、外框、图形外接框）；画布层模式下内部透明，大图形时纹理覆盖透明内部——已知取舍，按内容精确分块留作以后。
- 规划审核未发现其他依赖“块 ≤ 512”的地方。单块尺寸不会超过设备上限：包络先与画布裁剪相交（`ShapeEditorLayer.inl` 约 207），而画布后备缓冲本身就必须放进设备最大纹理边长；§2 的 `maxExtent` 只截断 1.25 倍余量。Win7／WARP（FL9_x 最大 2048／4096）补一条临界用例：画布接近上限时形状编辑层大包络能正常分配。

## 6. 备用纹理轮换（U6）

目标：容量不变时不新建纹理；事务合同不变（候选不是屏上那块，拒收或画布先提交时屏上旧画面不受污染）。

**关键约束（规划审核阻塞项 1）**：`ApplyLayer` 在 `Commit` 之前就把新 surface 换上 visual（`SetContent`），拒收时只回退逻辑版本（`TransparentPresentation.cpp` 约 1842、1905、2058、3325、3972、4002）。所以**不能在 `ApplyLayer` 里把旧 surface 交给备用槽**：提交被拒时它仍是屏上那块。所有权必须在**提交受理之后**才交换。

### 6.1 所有权状态

每块的纹理只可能处于三种角色之一：**屏上**（已受理提交所显示的）、**候选**（本轮准备中、未受理）、**备用**（已被受理的提交换下、可写）。

- 受理成功（`Submit` 返回 Accepted 且 `commit()` 成功）：本块旧的屏上纹理 → 备用（若容量与新屏上纹理相同，否则释放）；候选 → 屏上。
- 拒收、取消（`CancelPreparedLayerWork`）、部分块绘制失败、环境退役：候选若取自备用，原样还回备用（内容已脏，下次复用时整块重画 extent，见 §6.3）；屏上纹理不动。
- 容量收缩后：容量不符的备用立即释放（否则蓝框变小但旧大纹理仍驻留）。
- 层块数减少、层清空、设备代次变化、环境退役：备用随块释放。

### 6.2 DComp

- `DCompLayerTile` 增加 `spare`（`ComPtr<IDCompositionSurface>` + 容量）以及候选来源标记（取自备用／新建）。
- `ApplyLayer` 只把候选挂上 visual；旧 surface 暂存在本轮事务记录里，**受理后**再移入 `spare`，拒收则随事务回退恢复原挂载（现有拒收路径已能整批重建，按现有逻辑走）。
- `PrepareWorkUnit` 取候选：`spare` 存在且容量相等 → 复用，`UpdateTile(first=false)`，`BeginDraw(&extent)`；否则 `CreateSurface` + 整块首绘。
- **待验证（推测）**：受理的 `Commit` 返回后，立即对刚换下的 surface 做 `BeginDraw` 是否安全。DComp 文档保证更新经 `EndDraw` 并在后续 `Commit` 才可见，但现有代码只在退役时等待 DWM 处理（`WaitForCommitCompletion`）。实现时先写“延迟消费 + 拒收 + 画布提交交错”的读回用例；若出现撕裂或旧帧，改为两级延迟：被换下的 surface 要再经过一次受理提交后才进入备用（即按块保留两个历史，环形使用）。

### 6.3 复用时的清理范围

- 复用纹理时至少清并重画整个 extent（A 不做局部重画）。extent 比上次大时，新露出的区域也在 extent 内，会被清；extent 之外的残留被 visual 裁剪 `SetClip(extent)` 挡住。
- 开启调试框时裁剪与绘制范围是**整个容量**（蓝框沿容量画），复用纹理时须清整个容量并重画旧框位置，避免旧蓝框残留。

### 6.4 手动合成（Win7／无 DComp）

- `PaintManualTile` 在本块备用纹理容量相等时复用（清并重画 extent），否则新建。
- 区分“复制 `candidate = p.manualTiles` 时与屏上共享的纹理”和“本轮独占写入的纹理”：只有取自备用或新建的纹理可以写；共享的屏上纹理只读。受理后（`p.manualTiles = std::move(candidate)` 处，约 3998）把被替换的旧纹理移入备用；拒收时候选取自备用的还回备用。

### 6.5 不在 A 做

- 局部重画（只画损伤区域）属于 B；A 复用纹理时仍重画整个 extent。

### 6.6 必须的用例

- 拒收一次后屏上像素不变；拒收与画布提交穿插后屏上像素不变；取消（顺延）后再提交正确。
- 缩后再扩：新露区域无残影；开关调试框：无旧蓝框残留。
- 两条呈现路径（DComp、手动合成）分别读回验证。
- 计数区分“双缓冲预热”（前两次受理各新建一次）与稳定帧（不再新建）。

## 7. 对齐临时纹理复用（R5）

- `DirectCompositionPresenter` 增加 `alignedScratch`（`ComPtr<ID3D11Texture2D>` + 尺寸 + 设备代次）。
- `UpdateTile` 奇数偏移分支：scratch 尺寸 ≥ request 时复用，否则按 `ResolveSurfaceCapacity(Dynamic)` 规则扩建；在其左上 `request` 区域绘制，`CopySubresourceRegion` 只拷 `request` 盒（现在拷整张纹理，改为带 `D3D11_BOX`）。
- 光标层清空、设备代次变化时释放。
- 验证：奇数偏移连续更新时创建次数不增长；读回像素与旧实现逐字节一致。

## 8. 末帧不多提交（R10）

**关键约束（规划审核阻塞项 2）**：`LayerTable::Submit` 在无变化时直接返回 `Unchanged`（`PresentationLayers.h` 约 372），休眠锁存只在受理后推进（约 402）；`finalFramePending` 又参与唤醒（`DrawingController.cpp` 约 24135）。只去掉“末帧算变化”会让锁存永远不推进：层持续被唤醒、Dynamic 容量也等不到 idle 收缩。

做法：
- `TileChanged`：`debug.finalFrame` 的变化只在 `showCapacity`（本帧或上一帧）时计入。
- 新增“无像素变化的休眠推进”：`Submit` 判定无变化、且层有 `finalFramePending` 时，不提交，直接把该层锁存推进为 `sleeping`（与受理后同样的规则），并按 idle 重新计算容量（容量变化本身是变化，会走正常提交）。
- 白板控件宿主现在每批 `redraw = true`（`WhiteboardControlsHost.cpp` 约 533），会单独触发末帧重画；这一点由 B 的“各块各自判断重画”解决，A 只保证锁存逻辑正确。
- 断言：关闭调试框时一段活动后没有空提交；之后层停止唤醒；Dynamic 层容量在休眠后收回贴合尺寸。

## 9. 诊断与测试

- `LayerDiagnostics` 增加 `surfacesCreated`、`surfacesReused`、`scratchCreated` 计数（只在诊断开启时计数）。
- 新增 headless 单测（`ResolveSurfaceCapacity` 三种策略、滞回、饱和；`UiPredictRange` 与旧 `ValueRange` 对同一组输入结果一致）。
- `--draw3-hidden-test` / `--draw3-layers-test` 中：
  - 旧容量断言（如 `TransparentPresentation.cpp` 约 5320 行“橡皮块 ≤32、另一块 64”、5752、5814 行）按新规则改期望值，不放宽检查内容。
  - 新增：主栏动画期间容量不逐帧变化；形状编辑层大包络只有 1 块且每次更新 `Draw` 调用一次；容量不变的帧 `surfacesCreated` 不增长；拒收后屏上像素不变（复用现有拒收用例）；关闭调试框时一段活动后的提交次数。
- 桌面主栏：`--ui3-idle-capacity-test`、`--ui3-host-offscreen-test`、`--ui3-bottom-dock-transition-test`、headless `bar_bottom_dock_tests` 不变。

## 10. 风险与回滚

- 风险最高：桌面主栏包络函数搬移（约 520 行捕获变量的语义）。按“先原样搬移、桌面全绿后再接宿主”的顺序做，搬移这一步单独构建、单独跑桌面门禁。
- 备用纹理：拒收与设备丢失路径。依赖现有事务自检与变异（删除“候选取自 spare 时放回”应被抓到）。
- 回滚点：§2+§3（容量）、§4（包络）、§5（单块）、§6–§7（复用）、§8（末帧）各为独立可回退的提交块。
