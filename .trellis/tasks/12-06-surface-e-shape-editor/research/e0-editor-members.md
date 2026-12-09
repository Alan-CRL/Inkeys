# E0 形状编辑器：成员清单与迁入管线的开工前核实

日期：2026-12-07。基线 HEAD `8ac6bcd4`（A 已提交）。只读调查，未改任何源码。
行号均为当前 HEAD。A 没有改动 `Bar.ShapeEditor.cpp`、`Draw3.ShapeEditorLayer.inl`、`Draw3.TransparentPresentation.cpp`（`git diff --stat ff6bd0a4 HEAD` 只列出 Bar.ContentInstance/Host.Test/Main/PresentDecision/RenderLoop 与 UI3.Renderer/SurfaceFrame/UI3.cppm 和工程文件），所以 E 设计里这三个文件的行号与 `ff6bd0a4` 相同；但设计引用的 Draw3 行号指向的是**测试代码**，见 §3 E-R1。

标注：**已核实**＝读码确认；**推断**＝依据代码结构得出，需在实现阶段用测试确认。

## 1 摘要

- 生产环境中，桌面和白板的形状编辑器**都走 Draw3 `LayerKind::ShapeEditor` 图层**：唯一生产实例是 `Draw3.ShapeEditorLayer.inl:279` `ShapeEditorSurface content_{true}`（`canvasLayer = true`）。白板和桌面只差 `TargetPresentationKind`（`OpaqueWindow` 或透明呈现）和光照域。**只需要一个呈现适配器**；父设计里的 `OverlayPresenter（桌面形状编辑器）` 不存在，也不需要。
- 生产中的整块写法在 `Draw3.ShapeEditorLayer.inl:211–217`（`tiles[0].redraw = true`，没有设 `partial`）。E 设计写的 `Draw3.TransparentPresentation.cpp 6539–6574` 是 `--draw3-layers-test` 的测试代码：它把 ShapeEditor 当作一个通用图层来测试局部块的 carry。
- 编辑器的帧事务可以并入 A 的 §7.1 同步合同。原因是 `Stage()` 在有预绘批次时直接返回（`ShapeEditorLayer.inl:150–154`），同一时刻最多只有一份在途计划。受理点在 `SyncCommitted()`，按层修订号判断；拒收点在 `CancelPreparedLayerWork`。具体写法见 §3。Draw3 的“光栅与受理分离”在 C 里扩展；E 只复用 C 定下的 Draw3 适配器，不自己另写一份。
- 可见成员全部可以声明范围：标准按钮和图元直接用采样器；自绘内容（粗细胶囊、色块、取色入口、等腰提示、外框/角标、旋转连接线、胶囊柄、控制点）都能从现有绘制参数算出包络。**没有必须整块的成员，所以没有“无法声明范围”的裁定项**。
- 光照方面有一处与现状**不等价但必须修**：编辑器里的按钮底板、色块和分隔线本身有点光描边（`Bar.ShapeEditor.cpp:768、783、822`），现在的唤醒判定只看面板外框带（`1819–1831`）。改成局部重画后，光照损伤必须覆盖这些描边，否则“局部累积 = 整块”的逐像素用例一定失败。
- 取色器的悬停和按压**目前不是状态对账**：`UI3.ColorPicker.cpp:314–332` 的 `ButtonInput → SetHover` 直接调用 `Start/StopButtonHoverVisual`。B-R2 把取色器列进了范围；只有 B 在 `ColorPicker` 类内部实现，编辑器才会自动被覆盖。E0 要在 B 提交后复查。
- 需要用户裁定的只有 1 项：测试专用的非图层路径（`PresentShapeEditorFrame` / `HostedShapeEditor` / `!canvasLayer` 分支）怎么处理。见 §4。

## 2 现状清单

| 项 | 位置（当前 HEAD） | 说明 | 核实 |
| --- | --- | --- | --- |
| 共享光照订阅（两个域） | `Bar.ShapeEditor.cpp:55–76` | `allChanges = true`，任何光照变化都会经 `RequestShapeEditorRefresh` 唤醒编辑器 | 已核实 |
| 渲染侧状态 `presentPending` 的声明 | `Bar.ShapeEditor.cpp:737` | 初值 `true` | 已核实 |
| `presentPending` 写入点 | `1037`（粗细三档宽度变化）、`1073`（快照/工作区/主栏位置变化）、`1149`（主题透明度/光权重变化）、`1812`（会话完全退场）、`1831`（光照经过面板外框带）、`1852`（`changed \|\| active`）、`2350`（`CommitPresented`：`!enabled`） | 全部列出，没有遗漏（`grep presentPending` 一共 9 处，含声明和 `NeedsPresent` 读取 `2689`） | 已核实 |
| `Configure` | `1023–1133` | 设置快照、工作区和主栏，入场时重置 | 已核实 |
| `Advance`（推进） | `1135–1856` | 动画、布局、手柄、取色器、包络 `bounds`（`1519–1577`）、光照段（`1814–1835`）、面板候选（`1836–1849`） | 已核实 |
| `DrawButton` | `1859–1917` | 粗细、颜色、色块和取色入口用 `options.content` 自绘，**没有声明 `contentExtent`** | 已核实 |
| `Draw` | `1941–2138` | 绘制顺序见 §3 E-R5 | 已核实 |
| `DrawLayerTile` | `2294–2317` | 附着外部上下文，平移后 `BeginFrame(整块)` 再 `Draw` | 已核实 |
| `NotifyLayerDrawEnded` | `2319–2322` | 光栅结束回执 | 已核实 |
| `CommitPresented` | `2340–2351` | 把候选帧复制到已呈现帧（命中），面板和取色器提交命中 | 已核实 |
| `NeedsPresent` | `2687–2690` | 返回 `presentPending` | 已核实 |
| 离屏事务路径 `PresentShapeEditorFrame` | `2693–2729` | ULW 形式的整窗事务，只被 `HostedShapeEditor`（`2734–2753`，测试）和 `RenderShapeEditorGoldenScene`（`2755` 起，golden）使用 | 已核实 |
| `LayerTestShapeEditor`（离屏图层测试宿主） | `2839–2882` | `Present` 每次整块 `Clear + DrawLayerTile` | 已核实 |
| `RunShapeEditorOffscreenTest` | `2885` 起 | 结果写入 `Build/shape-p34-ui/results.log` | 已核实 |
| 输入注册 `RegisterInteractionSurface` | `4734` | **测试夹具**（arc mailbox fixture），不是生产路径 | 已核实 |
| 生产输入 | `Draw3.ShapeEditorLayer.inl:92–145`（`IInputHitProvider`：`HitTest`/`Hover`/`Deliver`/`Cancel`） | 由 Draw3 路由在绘制线程调用 `content_.Pointer/Contact` | 已核实 |
| 生产呈现适配（Draw3） | `Draw3.ShapeEditorLayer.inl`：`Attach 69–81`、`Stage 147–170`、`Update 172–222`、`SyncCommitted 224–238` | 唯一生产宿主 | 已核实 |
| 生产整块写法 | `Draw3.ShapeEditorLayer.inl:211–217` | 单块，`capacityPolicy = Dynamic` | 已核实 |
| 控制器调用点 | `Draw3.DrawingController.cpp:30278–30289`（`stageShapeEditor`）、`36242–36253`（`syncEditorCommit`）、`36073`（`PrepareLayerWork`） | 同一个绘制线程 | 已核实 |
| Draw3 局部块机制 | `Draw3.PresentationLayers.h:25–40`（`LayerTile::partial/damage`）、`Draw3.TransparentPresentation.cpp:1573–1633`（`RasterCarryPending`、`PlanTileRaster`）、`1927–1975`（`BeginDraw(&region)` 局部更新） | 已支持局部、历史合并、取消/拒收 carry 和调试框标实际重画区 | 已核实 |
| Draw3 层调试框 | `Draw3.PresentationLayers.h:255–281`（为所有上层块设 `debug.showCapacity/finalFrame/damage`）、`TransparentPresentation.cpp:1662–1692`（`DrawTileDebugFrames` 对局部块用 `plan.mark`） | 编辑器不需要自己画框 | 已核实 |

## 3 风险点逐条

### E-R1 整块写法的位置写错了

- 现象：E-R3 要删的“`TransparentPresentation.cpp 约 6539–6574` 的整块写法”其实是 `--draw3-layers-test` 的用例。它位于“预备批次双缓冲”测试块 `6534–6590`，里面还有 `editorTile.partial = true` 的 carry 用例 `6553–6578`。
- 证据：`Draw3.TransparentPresentation.cpp:6538–6578`（`table.Ensure(LayerKind::ShapeEditor)` 后由测试手动设置 `redraw/partial/damage`）；生产写法在 `Draw3.ShapeEditorLayer.inl:211–217`。
- 已核实。
- 确定写法：E2 改 `ShapeEditorLayer::Update`（`.inl:172–222`），**不改**这段测试。测试反而是 E 可以直接依赖的 Draw3 局部块保证，作为门禁保留。

### E-R2 呈现路径：桌面和白板是同一种适配

- 现象：父设计假设桌面编辑器可能走 ULW 或 overlay。
- 证据：`ShapeEditorSurface` 的生产实例只有 `ShapeEditorLayer::content_{true}`（`.inl:279`）。`grep` 全工程，其余 `ShapeEditorSurface` 实例都在测试里（`Bar.ShapeEditor.cpp:2734、2839、3493`，`TransparentPresentation.cpp:5913`）。两种环境的差异只有 `.inl:186–199`：`OpaqueWindow` 读白板主栏障碍物和白板光照域；桌面读鼠标采样并取桌面域。
- 已核实。
- 确定写法：只做一个 Draw3 图层适配，复用 C 定稿的 `Draw3TilePresenter`（或 C 实际给出的同等对象）。`SurfacePresenterCaps{ .keepAlivePixel = false }`。删除父设计 §1 中“OverlayPresenter（桌面形状编辑器）”一行（列入 §5 修订建议）。

### E-R3 `presentPending` 改为管线事实（逐条映射）

| 写入点 | 现语义 | 改为 |
| --- | --- | --- |
| `737` 初值 true | 首帧整块 | 不需要写：跟踪器未初始化时 `BeginFrame` 自动整块（`UI3.DirtyRegion.cppm:54`），首帧 `Advance` 的 `advanced = true` |
| `1037` 粗细宽度变化 | 唤醒并整块 | 写进粗细按钮采样器的附加状态（`widths[i]`），并且本帧 `advanced = true`；不 `RequireFull` |
| `1073` 快照/工作区/主栏变化 | 唤醒并整块 | `pendingAdvance_ = true`，下一次 `Advance` 报 `advanced`；像素差异由登记表采样（外框、手柄、面板位姿）得出 |
| `1149` 主题透明度/光权重 | 唤醒并整块 | 写进根组采样器（`appliedSurfaceOpacity/appliedContentOpacity/appliedLightWeight`），先例是桌面主组写 `ResidentContentOpacity`（`Bar.RenderLoop.cpp:1983–1984`） |
| `1812` 会话完全退场 | 唤醒一次 | 候选不可见时由适配器清块（`.inl:201`）；管线 `RequireFull()`，让下一次出现整块 |
| `1831` 光照经过外框带 | 唤醒并整块 | `MarkLighting(primaryChanged, cursorChanged, kPrimary, kCursor)`，观察段按 E-R6 求光照包络 |
| `1852` `changed \|\| active` | 唤醒并整块 | `SurfaceDemandInputs{ .advanced = changed \|\| active \|\| attempt.HasDamage(), .lighting = lightChanged, .progressOnly = (changed \|\| active) && !attempt.HasDamage() && !lightChanged }` |
| `2350` `CommitPresented` 的 `!enabled` | 不可见受理后保持待出帧 | `visible == false`：`Retain()` 并 `RequireFull()`；可见时 `Accept(revision)` |
| `SetLightingDomain`（`2230–2237`） | `lightingValid = false`，下一帧整块 | `RequireFull()` |
| `PrepareDeviceGeneration` 设备换代（`2276–2287`） | 由 Draw3 整块重建 | `Retain()`（设备丢失属于无计划失败，A §7.1） |

- `progressOnly` 的前提是**登记完整**：桌面只在需求全部来自登记表覆盖的面板时才把它置真（`Bar.RenderLoop.cpp:6293–6294`）。编辑器的全部可见成员都要登记（见 E-R5），并且必须通过登记表纯度检查（`VisualPurityReport`）。否则“推进但登记表无损伤”会漏画。

### E-R4 Draw3 受理链与 A §7.1 同步合同的兼容

- 现象：A 的合同是同步单计划；Draw3 的光栅（预绘或直接提交）和受理（层表修订号）是分开的。
- 证据：
  - `Stage` 在 `HasPreparedLayerWork` 时直接返回（`.inl:150–154`），不再推进也不开新帧；只有隐藏或换会话时才 `CancelPreparedLayerWork`。
  - 直接提交路径中，`stageShapeEditor`（`DrawingController.cpp:30278`）先于同一轮的提交和 `syncEditorCommit`（`36242–36253`）。
  - 层修订号只在该层块变化时才递增：`TileChanged` 包含 `redraw`、`mainBarHitVersion`、调试框末帧等（`PresentationLayers.h:132–142、364`）。
  - 拒收时块的 `redraw` 保持不变（`PresentationLayers.h:378–382`）。
- 核实结论：已核实，同一时刻最多一份在途计划。有两个**隐患**：
  1. 层修订号也会因为与计划无关的原因递增，例如只是调试框末帧变化。所以 `SyncCommitted` 不能见到修订号变化就受理。
  2. 计划为空（不光栅）时，命中快照里的非像素字段仍可能变化，例如 `next.buttons[id].enabled` 依赖 `rowStable/toolbarInput`（`1643–1646`）。这时没有层提交，`CommitPresented` 就不会运行，命中会落后。这一点是推断，需要用例确认。
- 确定写法（若 C 定稿的适配器已提供等价能力就直接用；以下是 E 需要的语义）：
  1. `ShapeEditorSurface` 新增公开方法（在 `Bar.Scene.cppm:215` 的类声明中）：
     ```cpp
     struct ShapeEditorPlan { bool raster = false, full = false, hitChanged = false; RECT damageScreen{}; std::uint64_t revision = 0; };
     ShapeEditorPlan PlanFrame();                 // BeginDamage→观察→ResolveBusiness→ResolvePresent；ShouldPresent 为假时 revision=0
     void AcceptFrame(std::uint64_t revision, bool visible); // CompleteAttempt(成功)→Accept(revision)；随后原 CommitPresented 的命中提交
     void RejectFrame(std::uint64_t revision);    // 取消预绘/拒收：Reject(revision)
     ```
     `NeedsPresent()` 改为返回 `decision_.ShouldPresent()`，保留 `Hover()` 唤醒的语义（`.inl:121`）。
  2. `ShapeEditorLayer::Update` 中，`content_.Advance(now)` 之后：
     - `plan = content_.PlanFrame()`；
     - 块局部损伤 `tile.damage = Intersect(Offset(plan.damageScreen, -origin.x - tile.bounds.left, -origin.y - tile.bounds.top), extent)`；
     - `tile.partial = !plan.full`，`tile.redraw = !tile.partial || !IsRectEmpty(&tile.damage)`；
     - 计划为空且 `plan.hitChanged` 时 `++tile.mainBarHitVersion`，借用已有的“只换命中版本也提交”机制（`TileChanged` 第 139 行；用例 `TransparentPresentation.cpp:6561–6563`）；
     - 计划为空且命中没有变化时，立即 `AcceptFrame(plan.revision, true)`（同 `CheckMinimalUi3Surface` 空计划的处理，`Bar.Host.Test.cpp:4276–4287`）；
     - 其余情况记 `submittedPlan_ = plan.revision`。
  3. `SyncCommitted`：修订号变化且 `submittedPlan_ != 0` 时，`AcceptFrame(std::exchange(submittedPlan_, 0), visible)`；修订号变化但没有待受理计划时，只做原来的命中/导航同步。
  4. `Stage` 中 `CancelPreparedLayerWork` 处（`.inl:154`）：`RejectFrame(std::exchange(submittedPlan_, 0))`。
  5. 提交被拒（`SubmitResult::Retry`）时什么都不做：下一次 `Update` 的 `BeginDamage` 会取代旧计划。跟踪器的 `changedKeys_/pendingDamage_` 一直累计到受理（`UI3.DirtyRegion.cppm:120–135、140–186`）；Draw3 端由 carry 兜底（`TransparentPresentation.cpp:1573–1603`；用例 `6328–6335`）。**Draw3 宿主失败时不调用 `CompleteAttempt(失败)`**：它的退避按 `frameSerial` 计数，管线默认参数是 0，退避会卡住（`UI3.SurfaceFrame.cppm:113–118、183–186`）。重试节奏由 Draw3 负责。以上与 C-R4 的约定要一致，C 定稿后以 C 为准。
- 线程：`Stage/Update/SyncCommitted/PrepareLayerWork/DrawLayerTile/Hover/Deliver` 全部在 Draw3 绘制线程（`.inl:1` 注释；`DrawingController.cpp` 同一循环）。窗口线程只读 `CommittedHitTest` 返回的已呈现帧副本（`Bar.ShapeEditor.cpp:2324–2338`，有 `inputMutex` 保护）。管线、跟踪器和登记表都归绘制线程，**不需要新增同步**。已核实。

### E-R5 可见成员全表与登记方式

绘制顺序按 `Draw()` 的 `1941–2138`。坐标统一为**屏幕像素**。登记表的 `map` 把编辑器局部 DIP×`scale` 换成屏幕像素；面板成员还要再套面板位姿 `poses[p]`（缩放 + 平移）。原因：`bounds`（`1519–1577`）在拖动、面板开合时每帧都会变。如果用编辑器局部坐标，已提交包络和当前包络就不在同一坐标系里。用屏幕坐标时，交给 Draw3 前再换成块局部坐标（E-R4 第 2 步）。

| # | 成员 | 绘制位置 | 登记方式 | 能否声明范围 |
| --- | --- | --- | --- | --- |
| 0 | 根组：`appliedContentOpacity`、`appliedLightWeight`、`appliedSurfaceOpacity`、`editOpacity.val`、`scale`、强调色（`MixUiColor` 两主题强调色） | `1952–1960`、`1980`、`1983` | `AddGroup` 状态采样 | 是 |
| 1 | 等腰三角形两腰斜杠（构造提示，`drawingPreview` 时也画） | `1964–1977` | 自写采样器：包络取两腰中点 ±(5.5·scale + 1.5·scale/2 + 抗锯齿)；状态写顶点位置、`constraintVertex`、强调色、不透明度 | 是 |
| 2 | 编辑外框 + 矩形类四角角标 | `1994–2009`（`ResolveEditorFrame`、`BracketGeometry 1919–1939`） | 自写采样器：`ResolveEditorFrame` 的变换和圆角矩形 → 变换后外接矩形，外扩 max(`thickness`, 4·scale)/2 + 抗锯齿；状态写变换、圆角矩形、`thickness`、预设、有无 Scale 柄 | 是 |
| 3 | 旋转连接线 | `2010–2016` | 自写采样器：`handleEdge`→`handleDock` 线段包络 ±1.5·scale | 是 |
| 4 | 胶囊柄（旋转 + 移动） | `drawCapsule 2018–2040` | 自写采样器：`handleDock` ± 20·scale·`v.scale` | 是 |
| 5 | Scale 角标柄 | `2050–2070` | 每个柄一个采样器：外框角点 ±(12·scale + `bracketThickness`·scale) | 是 |
| 6 | 普通圆柄（`DrawSliderThumb`，可带 `glyph`） | `2072–2090` | 每个柄一个采样器：中心 ±10·scale·`v.scale` + `frameThicknessPx`；状态写 `centerDiameter/accent/iconScale/opacity`，有 glyph 时写 `WriteVisualState(glyph)`。滑块柄不受点光（`UI3.Renderer.cpp:2565–2591` 只用 `lightWeight`） | 是 |
| 7 | 工具栏面板底板 `panels[0].DrawFrame(toolbar)` | `2097–2105` | 组 = 面板（位姿、`panels[0].Opacity()`、`fontTargetScales[0]`）+ `MakeVisualSampler(toolbar, poseMap)` | 是（标准图元） |
| 8 | 工具栏按钮（普通） | `2109`、`DrawButton 1859–1917` | `MakeButtonVisualSampler(*buttons[id], poseMap)`；退场成员也要登记（`memberWanted` 两遍绘制） | 是（标准按钮） |
| 9 | 颜色按钮（`Color`，自绘 20×20 取色块） | `1883–1891` | 同 #8，再按 `Bar.GeometryAttribute.cpp:1385–1397` 的先例补自绘可见性和包络，附加状态写 `candidate.pickerColor`、`name.pct`、`appliedContentOpacity` | 是 |
| 10 | 粗细三档（斜向胶囊） | `1872–1881` | 同 #9（几何面板粗细胶囊先例），附加状态写 `widths[i]` | 是 |
| 11 | 三角模式 3 个小圆点 | `2110–2113` | 并进 `TriangleMode+1` 按钮的附加状态（圆点在按钮矩形内）：`constraintVertex`、强调色 | 是 |
| 12 | 分隔线（额外透明度层） | `2114–2118` | `MakeButtonVisualSampler(*dividers[i])`，组状态写 `toolbarWidthValue/HeightValue` 的 `val/tar` | 是 |
| 13 | 边数面板（`Sides…Swatch-1`） | `2121` | 组 = 面板 1 + 标准按钮采样器 | 是 |
| 14 | 色板面板色块 11 个 + `Custom` | `2122`、`1892–1912`（`swatchSurfaces`、`colorWheel` PNG、核心圆） | 按钮采样器，附加：预设色、选中态、`pickerColor`（Custom）、`colorWheel` 状态；包络取按钮 30×30 | 是 |
| 15 | 取色器面板 | `2123`（`colorPicker.Draw`） | `colorPicker.MakeVisualSampler(ctx)`（`UI3.ColorPicker.cpp:334` 起，UI3 标准） | 是（UI3 标准） |
| 16 | 光照（两路） | 面板底板、按钮、色块和分隔线的点光描边 | 跟踪器视觉键 + 观察段包络（E-R6） | 是 |
| — | 输入覆盖层、弹层 1/255 屏障 | `1961–1968` | **生产不画**：只在 `!canvasLayer` 时画，生产永远 `canvasLayer = true`。管线路径里断言 `canvasLayer` | 不适用 |

- 先例与写法：完全照 `BarGeometryAttributePanel::RegisterVisuals`（`Bar.GeometryAttribute.cpp:1340–1440`），即组 → 按钮 → 自绘附加状态。登记在 `Impl` 首次初始化后做一次（`initialized` 之后）；手柄按 `HandleVisual::id` 懒登记、按存活集合退休，方式同 `PrepareBarMainButtonVisuals`（`Bar.RenderLoop.cpp:2092–2141`）。
- 扩展内容合同：自绘内容都在按钮矩形内，绘制侧的 `ButtonDrawOptions::contentExtent`（`UI3.Button.cppm:200–205`）**可以不声明**（属于绘制剔除优化，不影响正确性）；登记表一侧按上表补可见性、包络和附加状态。
- 结论：**没有无法声明范围的成员**，不需要裁定。

### E-R6 光照：从“经过外框就整块”改成光照损伤

- 现象：现在的判定（`1814–1835`）把面板外框向内收 8·scale 当作边框带，判断光照变化是否碰到边框带；碰到就整块。
- 证据：
  - 面板底板 `InitShape` 设 `frameRendering = PointLight`（`Bar.ShapeEditor.cpp:224`）；面板内的色块 `frameCursorLightIntensityScale = .50`（`768`）、按钮 `ButtonCursorLightIntensity`（`783`）、分隔线（`822`）也带点光描边。按钮在面板内部，不一定落在 8·scale 的外框带里。
  - 桌面观察段对面板类成员的做法是“整面板 ∩ 光照影响圆”（形状、橡皮、撤回面板：`Bar.RenderLoop.cpp:8813–8848`），对单个描边图元用 `ResolveLightBorderDamage`（`8469–8487`）。
  - 编辑器订阅的是共享光照，没有自己的状态机，所以不适用 `AdvanceSurfaceLighting`（它是给状态机持有者用的，`UI3.Renderer.cppm:481–484`）。A 也**没有** `SurfaceLighting` 类：E 设计和 E-R2 写的“经 `SurfaceLighting`”在代码里不存在。
- 核实：按钮受点光已核实；“现状在面板内部移动时可能残留旧光”是推断，需用点光扫过的逐像素用例确认。
- 确定写法（放在 `Advance` 的光照段，替换 `1814–1833`）：
  ```cpp
  const auto light = ReadSharedLighting(lightingDomain).lighting;
  const bool primaryChanged = !lightingValid || SharedPrimaryLightChanged(presentedLighting, light);
  const bool cursorChanged  = !lightingValid || SharedCursorLightChanged(presentedLighting, light);
  if (primaryChanged || cursorChanged)
      pipeline.MarkLighting(primaryChanged, cursorChanged, kEditorPrimaryLight, kEditorCursorLight);
  // 观察段（BeginDamage 之后）：
  //   envelope(key) = ∪ panelVisualBounds[i] ∩ ResolveSharedLightInfluence(light, cursor, padding)
  if (tracker.ShouldObserve(kEditorPrimaryLight)) tracker.Observe(kEditorPrimaryLight, envelope(false));
  if (tracker.ShouldObserve(kEditorCursorLight))  tracker.Observe(kEditorCursorLight,  envelope(true));
  presentedLighting = light; lightingValid = true;
  ```
  - 跟踪器会自己把“已提交包络 ∪ 当前包络”合进损伤（`UI3.DirtyRegion.cppm:120–131`），旧光圈的位置自动被覆盖，等价于现在 `ResolveSharedLightBorderDamage(before, after)` 的旧∪新。
  - 选“整面板 ∩ 影响圆”而不是只取边框带：它覆盖面板内带点光描边的按钮和色块，与桌面面板类成员的规则一致。代价是光照经过面板内部时重画区比边框带大，但仍是局部。
  - `edgeLightingEnabled` 切换：光照影响圆从有变为无，旧包络被合进损伤，不需要整块。
- 与 D 的关系：翻页（`Bar.Scene.cpp:750–785` 的 `RefreshLighting`）也是共享光照订阅者，写法相同。D 迁入时如果把“订阅者光照包络”抽成 UI3 的共享函数，E 必须直接用它；如果 D 写在 `Bar.Scene.cpp` 私有处，E 要先把它挪到 UI3（`UI3.Lighting`），再让两处共用，不能复制第二份（§7）。
- “点光不经过编辑器时 0 光栅”：这种情况下两个键都被标记，但观察包络前后都为空，`ResolveBusiness` 为空。登记表没有损伤时 `registryOnlyNoDamage` 为真；`keepAlivePixel = false` 时提交范围为空，本帧不光栅（`UI3.SurfaceFrame.cppm:541–558、580–582`）。已按代码核实。
- 订阅：`allChanges = true`（`63–64`）可以保留（只影响唤醒次数，不影响像素）。可选优化是改为按面板边框订阅；这不属于 E 的硬要求。

### E-R7 Draw3 编辑器块的 `partial` 与单块容量策略

- 证据：现在 `tiles[0].bounds = clip; redraw = true; capacityPolicy = Dynamic`（`.inl:214–217`）。`PlanTileRaster` 在块 `bounds` 变化、调试框开关变化或历史不连续时自动退回整块（`TransparentPresentation.cpp:1604–1622`）。
- 已核实。
- 确定写法：只加 `partial/damage`（E-R4 第 2 步），`capacityPolicy = Dynamic` 和“单块”都不动。
- 与 C 的关系：编辑器块的光栅和受理也是分开的（预绘和直接提交两条路径），但因为 `Stage` 有门控，不需要多份在途计划。C 的扩展如果引入多计划，编辑器只用单计划特例；E 不另写受理逻辑。
- 注意：拖动手柄、旋转、面板开合动画和工具栏位姿动画都会改变 `bounds`（`1519–1577`；`canvasLayer` 下没有“只扩不收”，那段在 `1561–1574`，只对 `!canvasLayer` 生效），块 `bounds` 跟着变，Draw3 会整块光栅。这些场景实机上会看到整块红框，这是 Draw3 现有的规则；逐像素等价不受影响。悬停、按压、样式切换和点光是局部的。

### E-R8 调试框

- 证据：Draw3 层表为所有上层块统一设置调试框（`PresentationLayers.h:255–281`）；局部块的红框画实际重画区 `plan.mark`（`TransparentPresentation.cpp:1589–1594、1670`）；末帧绿框来自层休眠闩锁。
- 已核实。
- 确定写法：编辑器的 `Classify` 传 `debugEnabled = false`，因为 Draw3 负责画调试框；不调用 `ResolveDebugPresent`。这与 C 对白板主栏的处理要一致（以 C 定稿为准）。

### E-R9 取色器在编辑器中的悬停/按压

- 证据：编辑器的 `Pointer`（`2527–2547`）调用 `p.colorPicker.ButtonInput(event, part)` 或 `SetHover(Outside)`；`ColorPicker::ButtonInput → SetHover` 直接 `StartButtonHoverVisual/StopButtonHoverVisual`（`UI3.ColorPicker.cpp:314–332`）。调用线程是 Draw3 绘制线程，与 `Advance` 同线程，没有数据竞争，但属于“输入直接驱动视觉”的旧模式。
- 编辑器自己的按钮对账（`appliedHover`，`1624–1626、1659`）是 B-R3 的 7 处之一。手柄悬停 `hoveredHandle/pressedHandle`（`1769–1774`）每帧按状态重设目标值，已经是状态派生，不属于对账对象的范围，保持不变。
- 已核实。
- 确定写法：E 不自己改 `ColorPicker`。B 提交后，E0 复查 `grep StartButtonHoverVisual UI3/UI3.ColorPicker.cpp`：调用只允许出现在对账（推进）路径里。若 B 只在主栏侧桥接而没改 `ColorPicker` 内部，就停下来请 B 补上（取色器是 UI3 类，主栏和编辑器共用，不能各写一份）。

### E-R10 测试专用的非图层路径

- 证据：`PresentShapeEditorFrame`（`2693–2729`）、`HostedShapeEditor`（`2734–2753`）和 `!canvasLayer` 分支（`1961–1968`、`1537`、`1561–1574`）只在测试或 golden 中可达。
- 已核实。
- 这条路径是每次整块的绘制基线，不包含出帧分类或损伤规则；但字面上属于 §7“只给测试用的另一条帧路径”。见 §4 E-Q1。

## 4 需要用户裁定的事项

### E-Q1 非图层（ULW 形式）的编辑器呈现路径：保留作 golden 基线，还是删除？

- 背景：生产只用图层路径。`PresentShapeEditorFrame` + `HostedShapeEditor` + `!canvasLayer` 分支是原 ULW 编辑器窗口的遗留，现在只服务 golden（`RenderShapeEditorGoldenScene`）和部分离屏用例。它每次整块，不做任何出帧判定，但 §7 禁止“只给测试用的另一条帧路径”。
- 选项：
  1. **保留**，在 `ui3-layers.md` §7 存量分叉表里注明“绘制基线 harness，不含帧规则，不迁入管线”。E 的新用例全部走图层路径。
  2. E 里删掉这条路径，golden 改用 `LayerTestShapeEditor`（图层路径）渲染。golden 的像素会变化（输入覆盖层和屏障不再画，坐标原点改为块原点），需要重新生成基线并由用户确认。
- 推荐：**选项 1**。理由：它不含任何与管线重复的规则；删除会让 E 多出一次 golden 基线重做，而且与 E 的目标（局部重画）无关。

## 5 对 E 的 prd / design / implement 的修订建议（只写建议，不改原文件）

1. prd E-R2：行号改为 `1037`、`1073`、`1149`、`1812`、`1831`、`1852`、`2350`；“光照经 `SurfaceLighting`”改为“共享光照订阅者：`SharedPrimary/CursorLightChanged` → `MarkLighting` → 观察段包络 = 面板 ∩ 影响圆（与 D 共用 UI3 函数）”。
2. prd E-R3：整块写法改为 `Draw3.ShapeEditorLayer.inl:211–217`；`TransparentPresentation.cpp:6534–6590` 是 Draw3 层用例，保留作门禁。
3. design §0：输入注册 `4734` 是测试夹具；生产输入是 `ShapeEditorLayer` 的 `IInputHitProvider`（`.inl:92–145`）。离屏事务路径改为 `2693–2729`。
4. design §1：删掉“桌面环境若编辑器……否则补对应适配器”；改为“桌面和白板都是 Draw3 图层，一个适配器；受理链按 E-R4 的映射（层修订号 + 已提交计划；空计划用命中版本或立即受理）”。补充：`Classify.debugEnabled = false`，调试框由 Draw3 负责。
5. design §1：登记坐标系定为屏幕像素，交给 Draw3 前换成块局部坐标。
6. implement E1：登记先例写明 `BarGeometryAttributePanel::RegisterVisuals`；“纯度检查通过”指 `VisualDirtyRegistry` 的纯度报告为空。
7. implement E3：前置条件加上“D 的订阅者光照包络函数已在 UI3”（否则先抽取）。
8. implement E2 前置：C 的 Draw3 适配器与失败语义（不调用 `CompleteAttempt(失败)`）已定稿；B 已让 `ColorPicker` 内部改为状态对账（E-R9 复查）。
9. 父 design.md §1：删除 `OverlayPresenter（桌面形状编辑器）`。

## 6 测试与门禁清单

### 现有门禁（实际参数，以 `Inkeys/IdtMain.cpp` 为准）

| 参数 | 位置 | 入口 |
| --- | --- | --- |
| `--ui3-shape-editor-test` | `IdtMain.cpp:2221–2226` | `Inkeys::UI::Bar::RunShapeEditorOffscreenTest`（`Bar.ShapeEditor.cpp:2885`，日志 `Build/shape-p34-ui/results.log`） |
| `--draw3-shape-focus-hidden-test` | `IdtMain.cpp:2502–2504` | `RunShapeFocusHiddenTest`（`Draw3.HiddenWindowTest.cpp:8755`），开窗自检，先问用户时间 |
| `--draw3-layers-test` | `IdtMain.cpp:1990` | 含编辑器块局部 carry 用例（`TransparentPresentation.cpp:6534–6590`） |
| `--draw3-hidden-test` | `IdtMain.cpp:2505–2506` | 开窗自检 |
| `--shape-editor-native-input-test` | `IdtMain.cpp:2215–2220` | `RunShapeEditorNativeInputTests` |
| headless `--no-window` | `InkeysHeadlessTests` | 已编进 `UI3.SurfaceFrame/DirtyRegion/VisualDirty`（`InkeysHeadlessTests.vcxproj:123–136`），**没有**编进 Renderer、Lighting、Button、ColorPicker、Bar.ShapeEditor，编辑器无法在 headless 里做单测；只能测纯函数（如屏幕→块局部换算，前提是放在 `UI3.DirtyRegion` 或 `UI3.SurfaceFrame`） |

### 新增用例（都放在 `RunShapeEditorOffscreenTest` 内，走生产接口 `PlanFrame/AcceptFrame`）

- 宿主：在 `LayerTestShapeEditor`（`2839–2882`）旁加 `PartialLayerTestShapeEditor`，或给 `Present` 加一个“按计划局部”模式：`PlanFrame()` → 位图上 `PushAxisAlignedClip(块局部损伤)` → 区内 `Clear` → `DrawLayerTile` → `AcceptFrame`。参考帧由同一场景另一份 `LayerTestShapeEditor` 每帧整块重画，用 `ReadEditorPixels`（`265–285`）逐字节比较。写法同 `CheckMinimalUi3Surface`（`Bar.Host.Test.cpp:4176–4297`）。
- 场景（每个都比“局部累积 = 整块”，并统计光栅帧数和平均损伤面积）：
  1. 手柄悬停进入/离开，手柄按下/抬起；
  2. 样式栏按钮悬停和按压，粗细三档切换（覆盖 #10）；
  3. 色板展开后色块悬停，`Custom` 取色块变色（覆盖 #9 和 #14）；
  4. 点光沿工具栏扫过：用 `PublishSharedLighting(…, LightingDomain::Desktop)` 发布光照序列，覆盖内部按钮描边；
  5. 拖动手柄（`Pointer` 序列）：预期 `bounds` 变化导致整块，只断言像素相等；
  6. 旋转柄拖动；
  7. 构造中的等腰提示（`drawingPreview`）。
- 计数用例：点光在编辑器 `bounds` 之外移动 30 帧，`PlanFrame().raster == false` 的次数为 30（0 光栅）；点光经过工具栏时 `damage ⊂ ∪(面板 ∩ 影响圆)`，并且面积 < `bounds` 面积。
- 命中用例：在空计划但 `hitChanged` 的帧（工具栏入场动画刚结束，`toolbarInput` 变真）之后，`Hit()` 能命中按钮（确认 E-R4 隐患 2）。
- Draw3 端：`--draw3-layers-test` 已有的编辑器局部 carry 用例保持通过。若 E2 用了 `mainBarHitVersion` 承载编辑器命中，再加一条“编辑器块只换命中版本也受理、不光栅”（参照 `6561–6563`）。

### 变异（2 项，锚点）

1. 登记表漏一个成员：删掉 E1 新登记函数里色板 `Custom` 或粗细胶囊的附加状态采样（锚点是 E1 新函数中 #9/#10/#14 的 `extra`）。逐像素用例 3 或 2 应失败。
2. 光照恢复整块：把 E-R6 的 `MarkLighting` 换回“边框带有损伤就 `RequireFull()`”（锚点是 `Advance` 光照段，原 `1814–1833`）。计数用例的面积断言应失败。

### 检索验收

`Bar.ShapeEditor.cpp` 中不再出现 `presentPending`；`ShapeEditorLayer.inl` 不再出现无条件的 `redraw = true`；编辑器代码里没有 `ForceFullDamage`、`ResolveFrameDamage` 或自写的 `changed || active` 出帧判定。

## 复核更正（2026-12-07）

本文已经 Codex 与 Claude 对抗式两路复核。统一合同、更正与待裁定事项以父任务 `12-06-ui3-hosted-surface-parity/research/prestart-review.md` 为准（本文对应 §5 中“e0”一条）；与之冲突处以该文件为准。
