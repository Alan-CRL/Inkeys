# B 设计：层块局部重画与 UI3 收口（损伤、光照、调试框）

基线：A 完成后的树。行号基于 `9088b985`，只用于定位。调查依据：父任务 `research/findings.md` §11.1、§12.1–§12.2、§13.1–§13.2、§13.4。

## 0. A 落地后的实际接口（2026-12-05，A 已提交 `df7ed5dc`；B 以此为准）

- **容量**：`Layers::LayerTile` 新增 `capacityPolicy`（`Fit`／`Dynamic`／`Viewport`）、`capacityReserve`、`capacityAnimating`；容量由 `TransparentPresentation.cpp::ResolveTileCapacities(table, maxExtent)` 调 UI3 `ResolveSurfaceCapacity`（`UI3.SurfaceCapacity.cppm`）。**同一帧会解析多次（预绘与提交），规则必须幂等**；B 若改容量输入，须保持 f(f(x)) == f(x)。idle = `sleep.sleeping || tile.debug.finalFrame`。
- **备用纹理（B2 损伤历史要挂在这里）**：
  - DComp：屏上块是 `DirectCompositionPresenter::upper[layer].tiles[j]`（`DCompLayerTile{visual, surface, capacity, retired, retiredCapacity, spare, spareCapacity}`）。`ApplyLayer` 预绘分支把旧 surface 暂存 `retired`，`SubmitDCompLayers` 受理后 `AcceptRetired()`（容量相同转 `spare`，不同释放），否则 `DropRetired()`。`PrepareWorkUnit` 容量相同则取 `spare` 复用并 `UpdateTile(first=false)`（当前整块清 extent，调试框开启时整个容量），否则新建。`CancelPreparedLayerWork` 把未上屏候选还回空 `spare`。拒收后下一次 Submit 整树重建（`SetLayerTree` 清空 `upper`，备用全丢）。
  - 非预绘路径（画布帧内的光标等）在 `ApplyLayer` 里**就地**更新屏上 surface（DComp 自身保证 Commit 前不可见），不经过备用。
  - 手动合成：屏上 `Impl::manualTiles`，备用 `Impl::manualSpares`（受理后接收被换下的旧纹理；未受理时本轮新画的候选还回空槽；槽位在提交前扩好，受理后不分配）。`PaintManualTile(tile, desired, …, ManualTile* spare, diagnostics)`。
  - 一级轮换：备用纹理停在“上上一次受理”的内容，与 §2 的“按纹理已绘修订合并损伤历史”一致——给 `DCompLayerTile`／`ManualTile` 加“已绘修订 + 坐标映射”即可。
- **末帧与休眠**：`TileChanged` 只在调试框开启时计 `finalFrame`；呈现器 `UpdateLayerSleepFrames` 在更新末帧标记后立即解析容量并 `LayerTable::SettleUnchanged(hidden)`（无块变化的层直接推进休眠）；`Submit` 的 `!any` 与受理后未变化的层也推进（`AdvanceIdleLatch`）。主循环有**两处**“更新末帧 → `HasChanges` → 提交”（主轮与画布限帧期间的上层循环），都只在有变化时提交。
- **白板控件现状（B4 要改的起点）**：`WhiteboardControlsHost::BeginBatch` 每批把三块 `redraw = true`、`capacityPolicy` 翻页 Dynamic／主栏 Viewport，并自己写 `tile.debug = {整块, final, s.debug}`（红框恒为整块；末帧由宿主判断，与层锁存两套）。实机已确认“红框不变、没有绿框”（用户 2026-12-05 裁定交给 B）。
- **主栏宿主**：`RenderExternal` 宿主分支先 `SyncMainBarPanelInheritance(state)`，测量 `bounds`，再 `PredictMainBarAnimationEnvelope(state, frame, zoom, {}, bounds, layout, nullptr)` 得到 `HostedBarFrame::{reserve, animating}`（宿主不裁剪包络）。B3 的观察段拆分沿用同样两段式（先原样搬出，桌面全绿，再接宿主），A 用 `verify_move.py` 比对搬移前后文本，可复用。
- **诊断计数**：`LayerDiagnostics::{surfacesCreated, surfacesReused, scratchCreated}`；`unitCost` 各档之和 = 光栅块数（`MeasureTile`）。

## 1. 表面损伤契约（B8，UI3）

在 `UI3.DirtyRegion.cppm` 增加：

```cpp
export struct SurfaceDamage {
    RECT local{};               // 表面局部坐标（与该表面 bounds 左上角对齐）
    bool full = true;           // 整块重画
    std::uint64_t revision = 0; // 本次损伤对应的表面修订
};
```

约定：宿主在 Prepare 之后读取 → 用 `local`（或整块）开事务 → 提交成功后调用表面的 Commit(revision) → 失败时 Retain（下一次至少重画同一区域；拒收或设备问题时置 full）。

接入：
- `BarPageSurface`：现有 `PendingDamage`／`ConsumeDamage`（`Bar.Scene.cpp:1103`）改为产出 `SurfaceDamage`；白板路径 `AcceptHitLayout(…, true)`（约 1211）不再直接 `ConsumeDamage` 丢弃，改为由宿主在提交成功后 Commit。
- `HostedBarFrame`（`Bar.Main.cppm` 约 995）增加 `SurfaceDamage damage`；坐标换算到块局部时减去平移前 bounds 原点。
- `WhiteboardPages::Prepare`（`PageControl.cpp` 约 3793）返回每块的 `SurfaceDamage`；`WhiteboardPages::Draw`（约 3837）用它做 `BeginFrame` 的裁剪矩形。
- `ShapeEditorSurface`：先固定报 `full = true`（没有脏区登记）。
- Draw3 `LayerTile` 增加 `RECT damage`（块局部；`redraw && IsRectEmpty(damage)` 表示整块）；`debug.damage` 直接取它。

## 2. Draw3 局部更新（B1、B2）

**关键约束（规划审核阻塞项 4）**：“两帧并集”只在纹理严格轮换时成立。预算顺延、只改位置的提交、取消、拒收都会打断轮换，此时纹理错过的损伤不止一帧。

- 每个纹理（DComp surface 或手动块纹理）记录：**已绘到的层块修订号**与绘制时的块坐标映射（bounds 原点与尺寸）。层块保存最近若干次受理的损伤历史（按修订号）。
- 局部更新条件：纹理容量与当前相同、坐标映射一致、且从“纹理已绘修订”到当前修订之间的损伤历史完整可得。满足时更新区域 = 这段历史损伤的并集 ∩ extent；不满足（历史缺失、映射改变、纹理新建、拒收后还回的脏纹理）时整块重画。
- 绘制回调必须收到**实际请求区**（并集），而不只是本帧损伤：上层（主栏、翻页、编辑器）按请求区重画，否则会漏画下层刚清掉的历史损伤。`PaintLayerTile` 的清除与裁剪、`FrameTransaction` 的裁剪都用请求区。
- DComp：复用纹理时 `BeginDraw(&request)`；手动合成：在复用纹理上按请求区裁剪清除与绘制，`DrawManualTiles` 合成按本帧输出损伤。
- 调试框开启时：请求区扩到整个容量（蓝框沿容量画），并包含上一帧红框位置以擦除旧框；手动合成的底图恢复区域同步扩大。
- 红框：按本帧实际重画区域（局部后变小是预期，B6）。
- 必测：缩后再扩、连续两次拒收、顺延一轮后再提交、只移位不重画的提交、开关调试框——读回与整块重画逐像素一致。

## 3. 帧损伤解析与观察段拆分（B3、B9）

- UI3 增加纯函数（`UI3.DirtyRegion.cppm`）：
  ```cpp
  export enum class DamageKind { Partial, Full, None };
  export struct DamageInputs { RECT business; RECT viewport; bool unclassified, forceFull, alphaOnly; };
  export struct DamageResolution { DamageKind kind; RECT business; RECT present; };
  export DamageResolution ResolveFrameDamage(const DamageInputs&) noexcept;
  ```
  涵盖：未分类整窗兜底、整窗替换、空损伤兜底。**1 px 保活不进 UI3**（只服务 ULW 节拍），桌面主栏在调用后自行处理。
- 桌面主栏（`Bar.RenderLoop.cpp` 约 9880–9945）与 PPT 翻页（`PageControl.cpp` 约 1567–1620）改用它；像素基准与调试框自检不变。
- 观察段拆分：`CalculateDirtyAndDrawPresent` 中固定视觉键的 `Observe` 段（约 8155–8990）抽成协调器成员 `ObserveBarVisuals(state, frame, transform)`，桌面原位调用；宿主路径在 `RenderExternal` 宿主分支调用同一函数，再用 `DirtyRegionTracker::ResolveDamage` + `ResolveFrameDamage` 得到损伤，写入 `HostedBarFrame::damage`；`hosted->paint` 的 `FrameTransaction` 用它裁剪（现在用整块 `externalBlock_`，约 7601）。
- 观察段依赖的局部变量较多：先原样搬成函数（参数显式化），桌面全绿后再接宿主（与 A 的包络搬移同样的两段式）。
- 现非宿主外部帧分支（约 7671–7700，生产只有测试调用）：改为同样使用 `ObserveBarVisuals`，或在确认只供测试后删除并改测试走宿主路径——实现时二选一并在报告说明。

## 4. 控件三块各自重画（B4）

**关键约束（规划审核阻塞项 3）**：现在“批次准入”靠 `Prepare` 预先把块标成 `redraw`——只有有脏块时 `PrepareWorkUnit` 才调用 `beginControlsBatch`（`TransparentPresentation.cpp` 约 3173、3234），宿主在里面推进动画、读取损伤。另外 `DrawEnded → CompleteExternal`（`WhiteboardControlsHost.cpp` 约 560、578；`Bar.RenderLoop.cpp` 约 7705）在 GPU 光栅结束时就提交脏区、面板状态和休眠，早于层受理。直接去掉预标会漏推进动画；推进后判定“无需光栅”又没有空批次收尾。

做法：把三件事拆开接线。
1. **准入信号**：宿主有“推进需求”（动画在跑、到期、输入、主题变化）时，即使还不知道要不要光栅，也申请进入批次。`PresentationLayer` 增加 `advanceRequested`，`PrepareWorkUnit` 以它（或脏块）作为调用 `beginControlsBatch` 的条件。
2. **光栅判定**：`BeginBatch` 推进后，按块判定是否重画并给出损伤：
   - 主栏块：外部帧有损伤时重画，`damage` 取 §3 的结果。
   - 翻页块：`bounds` 变化 ‖ 损伤非空 ‖ `AnimationActive` ‖ `LoadingIndicatorAnimationActive` ‖ 样式变化时重画，`damage` 取 §1。
3. **收尾分三种**：有光栅的块在“光栅结束”时只记录结果，不提交 UI 侧状态；**无像素变化的批次**走新的空批次收尾（推进了动画、无需上屏）；**真正受理**（层提交成功）时才调用 UI 侧 Commit（脏区登记表提交、面板状态、休眠、待受理命中）。拒收时保留损伤与待受理命中，下次重试。
- 结果：主栏动画不再连带重画翻页，翻页加载转圈不再连带重画主栏。

## 5. 光照（B10、B11）

### 5.1 统一的光照损伤（UI3.Lighting）

- 保留 `LightingStateMachine`。删除重复：`UIRendering::GetFrame*LightDamageBounds` 与 `SnapshotFrameLighting` 副本（`UI3.Renderer.cpp:443–517`）改为转调状态机或共享函数；`NeedsLightingUpdate` 内的 influence lambda 改用同一函数。
- 新增：
  ```cpp
  export struct LightBorder { RECT outer, inner; bool primary = true, cursor = true; };
  export struct LightDamage { RECT primary{}, cursor{}; bool primaryChanged = false, cursorChanged = false; };
  export RECT ResolveLightInfluence(const UiFrameLightingSnapshot&, bool cursor, double zoom) noexcept;
  export bool SameLighting(const UiFrameLightingSnapshot&, const UiFrameLightingSnapshot&) noexcept;
  export LightDamage ResolveLightDamage(const UiFrameLightingSnapshot& before, const UiFrameLightingSnapshot& after,
      std::span<const LightBorder>, double zoom) noexcept;   // 内部用 ResolveLightBorderDamage
  export class SurfaceLighting {   // 推进 → 应用到渲染器 → 报告损伤；内部保存上一帧快照
  public:
      bool Advance(double dt, POINT origin, const UiFrameLightingInput&, UIRendering&);
      LightDamage Damage(std::span<const LightBorder>) const;
  };
  ```
- 四份“光照是否变化”比较（`UI3.Lighting.cpp:600–624`、`Bar.ShapeEditor.cpp:235`、`Bar.Scene.cpp:756`）统一用 `SameLighting`／`ResolveLightDamage`。
- 迁移：宿主主栏（`lightChanged` 不再只是 bool，改为把主光／点光损伤并入 §3 的业务损伤）、白板与 PPT 翻页（`BarPageSurface::RefreshLighting` 约 756–781，主光变化不再整块）、形状编辑器（不再 `allChanges = true`，注册自己的边框：光照变化**只在影响到编辑器边框时**才唤醒重画；编辑器没有脏区登记，被唤醒时整块重画单块）。桌面主栏现有按键登记不动（已正确）。
- 验收口径：主栏与翻页要求“点光经过只重画受影响区域”；形状编辑器要求“点光不经过编辑器边框时不重画”，经过时允许整块（与 PRD 验收一致，见 PRD 修订）。

### 5.2 三个光照域（用户裁定 U10）

- 共享光照从全局单例改为按域：`enum class LightingDomain { Desktop, Whiteboard }`；`PublishSharedLighting`、`ReadSharedLighting`、`AddSharedLightingSubscriber` 增加 domain 参数（旧签名默认 Desktop 过渡）。组件页预览不走共享光照（自有状态机），无需域。
- 发布：桌面主栏发布 Desktop（现状 `Bar.RenderLoop.cpp:6296`）；白板宿主主栏在 `RenderExternal` 宿主分支发布 Whiteboard——**在宿主平移确定之后**把布局坐标换算到屏幕坐标（布局 → 白板客户区 → 屏幕，`WhiteboardControlsHost.cpp` 约 518 确定平移）。
- 订阅：PPT 翻页、桌面形状编辑器订阅 Desktop；白板翻页（`PageControl.cpp` 约 3823）与白板形状编辑器（`ShapeEditorLayer` 目标为白板窗口时）订阅 Whiteboard。
- 生命周期：读取、发布、订阅、注销都按域迁移；环境退出（白板关闭、切回桌面）时清理白板域的订阅与发布值。形状编辑器现在是静态全局订阅（`Bar.ShapeEditor.cpp` 约 54），改为随所在环境切换订阅的域。
- 主光（第一光源）：
  - 桌面：保持现状（`ResolveMainBarFrameLightingInput`，按工具落在对应按钮，否则主按钮）。
  - 白板：白板主栏**保留了一个隐藏的主按钮作为布局锚点**（规划审核核实），`ReadMainBarLightingInput`（`Bar.Main.cpp:109`）会以它计算锚点。改为：工具按钮锚点按主栏形状直接计算，并检查按钮**真实可见性**；主按钮锚点只在其可见时提供。白板主光 = 当前工具对应且可见的按钮。
  - 组件页预览（`Bar.ContentInstance.cpp` 约 3527–3535）：现在取第一个可见按钮；改为按沙盒当前工具（`ToolMode()`）找对应且可见的按钮。
  - 不需要回退规则（2026-12-04 用户裁定）：画笔、橡皮、选择、形状、穿透这些官方固定按钮在组件页里只能在所属固定段（A1／A2）内调整顺序，不能挪进 More、不能移出主栏（`Bar.LayoutModel.cppm` 约 190–194），所以当前工具总有一个按钮在主栏上并亮着。实现时若遇到锚点不可用（如布局尚未完成的首帧），沿用状态机现有的“无锚点不点亮”行为，不另加规则。
- 点光（第三光源）：三处都跟随各自表面内的鼠标。白板接触抑制按桌面同一套规则：桌面在落笔后进入休眠，要等指针真实离开再进入（或满足 `Bar.Interaction.cpp` 约 9774 的恢复条件）才恢复，**单查 `inContact` 不够**。实现时把桌面的抑制状态机中与 Win32 无关的部分（落笔休眠、离开再进入恢复）提成可复用对象，白板宿主（`UpdateMouseLighting` 调用处，`Draw3.DrawingController.cpp` 约 34158）与预览共用；桌面的 raw input、Grace 计时等 Win32 部分留在 Bar。
- 笔色光（第二光源）：不变。
- 先核实：白板主栏现有主光实际落点（依赖主按钮的读取在白板下的行为）；以测试或日志确认后再改。

## 6. 调试框收口（B12）

- UI3 增加 `DebugOverlayState`（上一帧框／文字／窗口范围、刷新待定、末帧锁存 `DebugFrameSleepLatch`）与 `DrawDebugFrames(dc, frameRect, color, boundary)`（半像素内缩）。
- Bar `DrawBarDebugFrames`（`Bar.RenderLoop.cpp:7052`）、PageControl 内联描边（`PageControl.cpp:1633`，改用 UI3 蓝色常量，不再写死 120/255）、Draw3 `DrawTileDebugFrames`（`TransparentPresentation.cpp:1552`）改用统一描边。Bar 与 PageControl 的框状态改用 `DebugOverlayState`。
- Draw3 的 `LayerSleepLatch` 承担层调度职责，不迁。

## 7. 测试

- 读回比对：白板主栏悬停点光、单按钮动画时局部重画结果与整块重画逐像素一致；缩后再扩、连续拒收、顺延一轮、只移位、开关调试框（旧红框擦除）、手动合成底图恢复，均与整块结果一致。
- 计数：翻页静止时不随主栏重画、主栏不随翻页转圈重画。
- 光照：白板翻页与编辑器的光源来自白板主栏（白板域）；桌面域不受白板鼠标影响；白板与预览主光落在当前工具按钮，切换工具时移动。
- 回归：桌面主栏与 PPT 翻页像素基准、调试框自检、`--page-control-hidden-test`、`--ui3-attribute-dirty-test`、`--ui3-host-offscreen-test` 不变。
- 去重验收：点光影响范围、光照变化比较、调试框描边在代码中各只剩一份。

## 8. 风险

- 观察段拆分（约 840 行）：两段式搬移，桌面门禁把关；迁移时保留桌面吸附映射（`Bar.RenderLoop.cpp` 约 8549）与宿主实际光照损伤的输入。
- 两帧并集遗漏会留残影：改为按纹理已绘修订合并历史（§2），读回比对 + 变异（只用本帧损伤、忽略映射变化）。
- 光照域改签名影响面：旧签名默认 Desktop 过渡，最后清理。
