# E 实施记录

## E-a 成员登记 + Draw 写入前移（2026-12-08，快照 `surface-e-a`）

范围：只改 `Inkeys/Inkeys/UI/Bar/Bar.ShapeEditor.cpp`。出帧判定（`presentPending`）与 Draw3 适配（`ShapeEditorLayer.inl`）未动。

### Draw 写入前移（Draw 现在只写 D2D 缓存：`bracketGeometry`、`geometryFactory`）

新增 `Impl::PrepareVisualMembers()`，在 `Advance` 两处出口调用：正常末尾（`candidate = std::move(next)` 之后）和会话完全退场分支。生产路径中 `Update` 总是先 `Configure` 再 `Advance`，然后才 `DrawLayerTile`，所以 Draw 读到的仍是同一帧的值。

前移清单（原位置 → 准备阶段）：

1. `DrawButton` 色板自绘内容：`swatchSurfaces[i]` 的 `PlaceShape`（按钮继承坐标 30×30）、`frame` 设为 SwatchFrame、`fill` 的 emplace/SetDirect（预设色）；`Custom` 为 `fill.reset()`，`rw/rh = 15`。原代码对 `Custom` 先写 `pickerColor` 再 reset，净效果就是无填充，结果不变。
2. `drawCapsule`：`buttons[Rotate]->button` 的 `PlaceShape`；旋转柄和移动柄图标（`buttons[Rotate]->icon` / `h->glyph`）的 `w/h/pct/color1/color2` 与 `UpInh`。Draw 改为 `renderer.Svg(dc, icon, UiInheritClass(icon.inhX, icon.inhY))`，传入的数值与原来相同。
3. UI3 共用函数中的写入，没有改 UI3，只按同一公式预写同样的值，使绘制时的重写不改变状态：
   - `DrawButtonVisual → PrepareButtonVisualInheritance`：对 Draw 会画的按钮（`!hide`）和全部分隔线预先调用一次，做法同 `GeometryAttributeVisuals::PrepareVisuals`；
   - `DrawSliderThumb` 对移动类圆柄（Center/Focus，以及无胶囊时的 Move）图标的写入：`w/h = 16.0*(iconScale*scale)`、`pct = 1`、颜色 `MixUiColor(MixUiColor(darkFill, 白, ClampWeight(lightWeight)), accent, ClampWeight(accent))`、`UpInh(centerPx/zoom - d/2)`。条件与 Draw 相同（`opacity > 1e-6`、`outer > 0`、`appliedContentOpacity*opacity > 0`）。
   - 不处理：`DrawButtonBadge` 写角标 SVG（采样器只采样角标输入）、`ColorPicker::Draw` 写自身按钮继承坐标（采样器只采样局部状态），这两处本来就不进入采样。

### 登记表（`Impl::visualRegistry`，绘制线程私有，包络统一为屏幕像素）

- 首次 `PrepareVisualMembers` 时调用 `RegisterVisuals()` 登记一次。手柄用 `handleVisualEntries`（id → VisualId）在每次准备时按 id 懒登记，不在 `handles` 中就 `Remove`。采样器按 id 在 `handles` 中查找，不持有指针，所以 `Configure` 进入新会话时 `handles.clear()` 不会留下悬空指针。
- 组结构：根组（`candidate.visible && snapshot && object`；状态包括 scale、三项 applied、editOpacity、强调色、TextPrimary/SwatchFrame 主题色、边缘光开关、canvasLayer）→ 等腰提示直接挂在根组下 → `visualChrome`（`!drawingPreview`）→ 外框、连接线、胶囊、各手柄、四个面板组。面板组状态：面板透明度、`pose.scale`、屏幕原点 `bounds+pose*scale`、`fontTargetScales[p]`。
- 面板成员 `map = MapPanelVisual(p)`：先把局部像素套上面板位姿，再加 `bounds` 得到屏幕坐标，四边各外扩 1 px。手柄、外框、连接线、胶囊和等腰提示直接用 `canvasOrigin + 位置` 计算屏幕坐标，再外扩抗锯齿余量。外框和 Scale 角标的变换用 `ResolveEditorFrame(*snapshot, RECT{}, scale)` 求得（零原点，变换中的平移就是屏幕坐标）。
- 按钮：集合与 Draw 一致（`ToolbarItems`、`Sides..Swatch-1`、`Swatch..Tone-1`、`Custom`），使用 `MakeButtonVisualSampler`，`hide` 时不采样。自绘内容按 GeometryAttribute 粗细胶囊的先例补充：取底板几何的包络，并采样它的输入（粗细 `widths[i]`、Color/Custom 的 `pickerColor`、色块 surface 与 `colorWheel`）。三角模式圆点在按钮绘制之外画，不受 `hide` 影响，按 `memberWanted && construction` 判断，并采样 apex。另外采样 `memberWanted[id]`（它决定退场成员先画还是后画）。
- 分隔线：`pct > 1e-6` 时用按钮采样器；样式栏宽高裁剪写入附加状态，包络不裁剪（偏保守）。
- 取色器使用 `colorPicker.MakeVisualSampler(context(3))`，map 套用 `poses[3]`。
- 非图层路径（`!canvasLayer` 时的输入覆盖层和 1/255 屏障）没有登记：生产中不可达，按 Q-E1 会在后续步骤删除。
- 光照（点光位置）不在本步处理，留给 E3。

### 纯度断言

在 `RunShapeEditorOffscreenTest` 主矩阵的 `present` 中加一条：`EnsureDeviceResources` 之后先 `Prepare()`，`Present` 之后 `VerifyPurity()`，不一致时写出 `PURITY <名称>` 并 expect `Pure()`。没有新增夹具，也没有新增测试接口。

### 验证

- 构建 Debug|ARM64 `EXIT=0`（`build-e-a.log`）。
- `--ui3-shape-editor-test` exit=0（517 s）：`scenes=551 commits=8102 checks=339355 failures=0`，没有 `PURITY` 行。
- `--ui3-golden-dump`：`scenes=37 ok=35 skipped=2 failed=0`。`manifest.txt` 与 `base-golden` 完全相同，6 个 shape-* 场景哈希逐一相同。第 7 个 `shape-color-picker-compact-light` 是既有的永久 SKIP（开合瞬态），基线中本来就没有。
- 未运行：开窗自检（`--draw3-shape-focus-hidden-test` 等），按约束不跑。

## E-b 编辑器走管线 + 订阅者光照 + Draw3 局部块与光栅确认（2026-12-08，快照 `surface-e-b`）

范围：`Bar.ShapeEditor.cpp`、`Bar.Scene.cppm`（`ShapeEditorFramePlan` 与 `PlanFrame` 声明）、`Draw3.ShapeEditorLayer.inl`。非图层路径（`PresentShapeEditorFrame`/`HostedShapeEditor`/golden）本步未动。

### 管线（`ShapeEditorSurface::Impl`）

- 新成员：`SurfacePresenterCaps{keepAlivePixel=false, ownsDebugOverlay=true}`、`DirtyRegionTracker`（屏幕像素，与登记表同坐标）、`SurfacePresentDecision`、`SurfaceFramePipeline`；`preparedAttempt`、`advanceFact`、`lightingFact`、`plannedRevision`、`planRastered`、`deviceChanged`。
- `presentPending` 全部删除，按 e0 E-R3 映射：
  - 粗细宽度、`Configure` 快照/工作区/主栏变化、主题三项变化 → `advanceFact`（像素差异由登记表采样）；
  - 会话完全退场、`SetLightingDomain` 换域（另 `subscribedLighting.Invalidate()`）、`CommitPresented(false)` → `RequireFull`；
  - `changed || active` → `ClassifyFrame(advanced)`。
- `ClassifyFrame`（`Advance` 正常出口、`PrepareVisualMembers` 之后）：`visualRegistry.Prepare()` → `ResetKeepAlive` → 有成员损伤时 `MarkChanged(MembersDirtyKey)`（只作标记，同 D）→ `Classify({advanced = advanceFact || changed||active || 登记表损伤 || tracker 待定损伤, lighting, progressOnly = canvasLayer && 无登记表损伤 && 无光照, debug = DebugModeEnabled()})`。`progressOnly` 只在图层路径为真（非图层路径另画未登记的输入覆盖层与屏障）。
- `NeedsPresent()` = `decision.ShouldPresent()`；`Hover` 唤醒语义不变。
- `PlanFrame(surfaceScreen, blockMoved)`（新公开接口）：取代未光栅的旧计划（不拒收，损伤仍在跟踪器/登记表累计）→ 设备换代 `Retain()`、块坐标变化 `RequireFull()`（都在开计划之前）→ `!ShouldPresent` 返回空 → `BeginDamage(surface, 登记表, 候选)` → `ResolveBusiness` → `ResolvePresent` → `ResolveDebugPresent` → `full = ResolvedFullDamage || fallback`。无像素计划在此立即 `CompleteAttempt(成功)+Accept`，并给出 `hitChanged`（`HitLayoutChanged` 比较候选与已提交帧中不带像素的部分：快照指针、可见/可交互、取色器可交互、三层开关、手柄数、包络、按钮可见/可用/范围、面板可见）。
- 光栅确认（prestart §2.1）：`DrawLayerTile` 在计划打开时置 `planRastered`（在 Attach 之前，Attach 失败也算光栅失败）；`NotifyLayerDrawEnded`：无打开计划或未光栅时无副作用；失败 → `CompleteAttempt({true,false})`（失败类别 0，不进退避）+ `Reject`；成功 → `CompleteAttempt({true,true})` + `Accept`。`PrepareDeviceGeneration` 只记 `deviceChanged`（非首次），下一次开计划前交给管线。
- `CommitPresented` 只提交命中/面板/取色器几何；`!enabled` 时 `RequireFull`。

### 订阅者光照

- `Advance` 光照段改用 UI3 `AdvanceSubscribedSurfaceLighting(subscribedLighting, renderer, domain, mapping = bounds, lit = 可见面板 panelVisualBounds（换成表面局部）, BarUiEdgeLightingEnabled)`：`full` → `RequireFull`；否则损伤换回屏幕像素 `tracker.IncludeDamage` 并置 `lightingFact`。删除 `lightingValid/presentedLighting` 与“经过外框带就整块”。未复制订阅者算法。
- 唤醒目标：删除 `allChanges=true`；新增静态 `shapeLightingWake`（声明在订阅登记之前，保证先构造后析构），`CommitPresented` 写入已提交可见面板的屏幕范围与外扩（`pointLightDiffuseExtraWidth*scale + dirtyAntialiasPadding`），订阅目标按 `{outer, inner, whole=true}` 给出，即“面板 ∩ 影响圆”。

### Draw3（`ShapeEditorLayer::Update`）

- 删除 `NeedsPresent` 早退与无条件 `redraw = true`。顺序：`Advance` → 不可见/屏幕外清块 → `moved = 块为空 || 画布原点变化 || 块范围变化` → `PlanFrame(块屏幕范围, moved)` → 未移动且无像素且命中未变时直接返回。
- 有像素：`partial = !full`，`damage` = 屏幕计划减块屏幕原点并裁到块范围，`redraw = !partial || !damage 为空 || 原 redraw`（不清掉未提交的旧请求）。
- 无像素但 `hitChanged`：`++tile.mainBarHitVersion`（已有机制：`TileChanged` 只换命中版本也提交、不光栅，`SyncCommitted` 随之 `CommitPresented`）。
- `SyncCommitted` 未改（只提交几何）；`Stage` 的 `CancelPreparedLayerWork` 未加拒收。`DrawLayerTile` 的请求区裁剪与清区由 Draw3 `PaintLayerTile` 完成（已核实 `Draw3.TransparentPresentation.cpp` `PaintLayerTile`）。

### 测试

- `LayerTestShapeEditor::Present` 在绘制前调用 `PlanFrame(Bounds(), false)`（与生产同序；仍整块重画），使既有的 `NeedsPresent` 断言走生产受理语义。
- 新增一个用例（`RunShapeEditorOffscreenTest` 末尾）：块固定为工作区 1200×800，`PlanFrame` → 按计划区（Draw3 同序：裁剪、清区、`DrawLayerTile`）光栅到累积位图 → `NotifyLayerDrawEnded`；同帧整块重画参考位图逐字节比较（不一致写 `PARTIAL <场景> x= y=`）。场景：入场、手柄悬停/按下/拖动/抬起、样式栏按钮悬停/按下/移出抬起、点光开启/外部移动/扫过工具栏/复原。断言：手柄悬停与按钮悬停有局部光栅帧；点光在编辑器外 30 帧 0 光栅；扫过工具栏时每个光栅帧非整块、损伤 ⊂ ∪(面板 ∩ 旧/新影响圆，外扩 1 px) 且面积 < 包络；结束时复原共享光照。未做变异，未加夹具或测试接口。

### 验证

- 构建 Debug|ARM64 `EXIT=0`（`build-e-b.log`；首次因 `for (const auto* s : {&const, &nonconst})` 推导失败，改为 `std::array` 后通过）。
- `--ui3-shape-editor-test` exit=0（658 s）：`scenes=552 commits=8102 checks=339804 failures=0`，无 `PARTIAL`/`PURITY` 行。
- `--draw3-layers-test` exit=0（`PASS DComp`）；`--ui3-host-offscreen-test` exit=0（`checks=1119 failures=0`）。
- `--ui3-golden-dump`：`scenes=37 ok=35 skipped=2 failed=0`，`manifest.txt` 与 `base-golden` 完全相同（6 个 shape-* 哈希一致；第 7 个为既有永久 SKIP）。
- 未运行：开窗自检（`--draw3-shape-focus-hidden-test` 等），按约束不跑；实机红/绿框局部未验证。

### 遗留

- 非图层路径（Q-E1 选 2 删除、golden 改走图层并重做基线）留给后续步骤；本步 `HostedShapeEditor` 每帧仍会 `Classify`（无计划，需求累积不影响整块绘制）。
- `HitLayoutChanged` 是“非像素命中字段”的显式比较；若命中快照新增不带像素的字段需同步。e0 的“空计划但 hitChanged 后 `Hit()` 能命中按钮”用例未加（不在本步清单）。
- 拖动、面板开合等包络变化帧按映射变化与块范围变化整块（与 Draw3 规则一致，e0 E-R7）。

## E-c 删除测试专用非图层路径、golden 改走图层路径、规范（2026-12-08，快照 `surface-e-c`）

范围：`Bar.ShapeEditor.cpp`、`Bar.Scene.cppm`、`Draw3.ShapeEditorLayer.inl`、`Draw3.TransparentPresentation.cpp`（后两者各 1 行构造调用）；规范 `shapes.md`、`ui3-layers.md`。

### 删除（Q-E1 选 2）

- `Impl::canvasLayer` 成员与构造参数：`ShapeEditorSurface(bool canvasLayer = false)` 改为 `ShapeEditorSurface()`，构造时总是绑定 `layerTarget`。调用点：`ShapeEditorLayer.inl` 的 `content_{true}` → `content_`，`TransparentPresentation.cpp` 的 `editor(true)` → `editor`，`LayerTestShapeEditor` 不再传 `true`。
- `!canvasLayer` 分支：弹层期间把工作区并入 `bounds` 的屏障范围、拖动期间按 256 px 块只扩不收的尺寸滞后规则、`Draw` 中的输入覆盖层和 1/255 弹层屏障。
- `ClassifyFrame` 中 `progressOnly` 去掉 `canvasLayer &&`（现在所有可见成员都已登记）；根组状态采样去掉 `s.Bool(canvasLayer)`。
- 两处 `p.canvasLayer ? p.sourceSnapshot : ProductShapeUiSnapshot()` 改为 `p.sourceSnapshot`（`ProductShapeUiSnapshot` 仍由意图发送器使用）。
- `PresentShapeEditorFrame`（定义与 `Bar.Scene.cppm` 中的声明）、`HostedShapeEditor`。
- 只为非图层路径服务的 `DrawEditorInputCoverage`，以及专测它的离屏用例（“overlapping hit areas outside Thumb stay alpha <= 1”，循环 36 次 × 3 个 expect = 108 checks；这个循环原来会改 `style`，后面的循环会重设 `darkStyle`，且有显式的 `backgroundOpacity=0/contentOpacity=100` 复位，所以对后续用例没有影响）。
- `reopened`（默认构造的实例）不用改代码：默认构造现在就是图层路径，用例只 `Configure`/`Advance`，测试意图不变。
- 保留：`ShapeEditorSurface::BindFrameTarget`/`Draw` 公开接口（构造与 `DrawLayerTile` 内部仍使用，没有顺手收窄接口）。

### golden 改走图层路径

- `LayerTestShapeEditor` 的定义从 `RunShapeEditorOffscreenTest` 前面上移到 `RenderShapeEditorGoldenScene` 之前，内容不变。
- `RenderShapeEditorGoldenScene`：用 `RenderPipeline::GetDeviceEpoch()` 的 `d2dDevice` 新建一个 D2D 上下文，填入 `GraphicsDeviceResources{d2dDevice, d2dContext, d2dGeneration=epoch.generation}`，再交给 `LayerTestShapeEditor`。推进和收敛流程不变；`Present` 走 `PlanFrame`→`DrawLayerTile`→`NotifyLayerDrawEnded`，整块光栅，用 `ReadEditorPixels` 读回块像素，写入 32 位 DIB 后按原来的 ULW 参数形态交给捕获端（`pptDst` 为块屏幕原点，`pptSrc` 为 0）。面板内部的取样检查保持原样。`Bar.Golden.Test.cpp` 未改。
- 仓库里没有 golden 基线文件（`git ls-files | grep -i golden` 只有 `Bar.Golden.Test.cpp`），也没有基线清单。基线只在 `C:\Users\alan-\AppData\Local\Temp\inkeys-codex\surface\base-golden`，本步没有覆盖它。

### golden 对比（新：`C:\Users\alan-\AppData\Local\Temp\inkeys-codex\surface\golden-e-c`，旧：`…\surface\base-golden`）

`scenes=37 ok=35 skipped=2 failed=0`。SKIP 集合不变（`bar-recall-attr-light-100`、`shape-color-picker-compact-light`）。非 shape 的 29 个 OK 场景，`.png` 和 `.bgra` 都与基线逐字节一致；`results.log` 去掉 shape 行后也一致。只有 6 个 shape 场景发生变化（第 7 个 `shape-color-picker-compact-light` 是既有的永久 SKIP）：

| 场景 | 旧 尺寸 / 哈希 | 新 尺寸 / 哈希 | 新块在旧图中的偏移 | 不同像素（其中任一侧 alpha>2） | alpha>2 处最大通道差 |
| --- | --- | --- | --- | --- | --- |
| shape-toolbar-light | 415×482 `6a545d30e8029768` | 415×482 `a873e240f4ee78b1` | (0,0) | 85013（437） | 1 |
| shape-toolbar-dark | 415×482 `d6581cd0aa93f387` | 415×482 `d33aabc0ecb8c87e` | (0,0) | 85013（437） | 1 |
| shape-palette-light | 1600×1000 `85b3bda3f23c8e99` | 501×565 `4244d862739d8c9f` | (294,223) | 231794（8546） | 1 |
| shape-sides-light | 1600×1000 `d71e13e428b22dd3` | 490×607 `55531a295e5f1e05` | (305,223) | 239526（8488） | 1 |
| shape-color-picker-light | 1600×1000 `a6a3e00e69495e2b` | 540×699 `2f6d2dfeb5bfae97` | (294,223) | 264385（13835） | 2 |
| shape-color-picker-dark | 1600×1000 `bd233d11d1bb0dbf` | 540×699 `2da939d7723aeff2` | (294,223) | 266096（6625） | 21 |

png 路径：`golden-e-c\<场景>.png`（旧图在 `base-golden\<场景>.png`）。对比脚本：`…\surface\scripts\gcmp.py`、`gloc.py`、`gmax.py`。

- 差异原因：输入覆盖层和 1/255 屏障不再绘制，所以绝大多数差异是 alpha ≤ 2 的像素；块原点由工作区原点改为块原点，所以三种弹层场景的尺寸缩小了。旧图中新块范围以外的像素，alpha 都 ≤ 1，也就是只有屏障，没有内容丢失。alpha>2 处 1–2 的通道差，来自下层 1/255 覆盖层不再参与混合。
- `shape-color-picker-dark` 中通道差大于 3 的 426 个像素，全部集中在取色器面板的右下角边框（新块坐标 x 380–532、y 600–690）：新图的边框略亮（例如 (52,52,52,158) → (73,73,73,168)）。对照放大图 `…\surface\golden-e-c-picker-dark-corner.png`（左旧右新）。推断原因是：golden 中没有共享光源，光照锚点落在表面局部坐标上，表面原点从 (0,0) 改为块原点后，边缘高光的位置随之变化。亮色主题的边缘高光很弱，差异 ≤ 2。这一点未逐行核实，留给用户确认新基线时一并判断。
- 抓图核对（Read 新 png）：外框、旋转/移动柄、中心点与半径点、工具栏（样式、线型、粗细、边数、辅助、旋转、完成）、色板（含取色块对勾）、边数面板 3–14（5 选中）、亮/暗取色器（色条、色谱、RGB 与透明度文字）都显示正常。暗色工具栏配色正常。

### 规范

- `shapes.md`：在“P3 审查与离屏验证防回归”下，把 fixture 条目里的“核 ULW receipt”改为核块像素尺寸与读回范围（fixture 走 `LayerTestShapeEditor` 图层路径）；新增一节“编辑器帧管线与局部重画”，内容包括：只走图层块、`PlanFrame` 与光栅确认、`SyncCommitted` 只提交几何、设备代次与块坐标变化、`ownsDebugOverlay`、登记表与 Draw 写入前移、订阅者光照、整块帧、非图层路径已删除、golden 走图层。
- `ui3-layers.md` §7：迁移进度改为“形状编辑器（E）已迁”，并写明删除内容；§7.1 的五条合同改为“E 形状编辑器块已落地”。

### 验证

- 构建 Debug|ARM64 `EXIT=0`（`build-e-c.log`）。
- `--ui3-shape-editor-test` exit=0（688 s）：`scenes=552 commits=8102 checks=339696 failures=0`，没有 `FAIL`/`PARTIAL`/`PURITY` 行。checks 比 E-b 少 108，正好是删除的覆盖层用例。
- `--draw3-layers-test` exit=0（`PASS DComp`）；`--ui3-host-offscreen-test` exit=0（`checks=1119 failures=0`）；`--shape-editor-native-input-test` exit=0（各组 `failures=0`）。
- `--ui3-golden-dump` 结果见上。
- 未运行：开窗自检（`--draw3-shape-focus-hidden-test`、`--draw3-hidden-test`），按约束不跑。

### 遗留

- 新 golden 基线（6 个 shape 场景）需要用户确认，尤其是暗色取色器右下角边框变亮。确认后再把 `golden-e-c` 中的这 6 个场景作为新基线；本步没有改动任何基线。
- E 的检索验收（`presentPending`、无条件 `redraw = true`、`canvasLayer` 都已不存在）可以在收尾审查时再复核一次。


## 修复轮 1 与收尾（主 Agent，2026-12-08）

- Codex 复审（review-e-report.md）阻塞 1：光栅前失败（候选 surface 创建失败等）时 `NotifyLayerDrawEnded` 因未光栅直接返回，计划未收尾。修法：没有打开计划或“未光栅且成功”才无副作用；失败回调一律 `CompleteAttempt(失败)` + `Reject`。验证：构建 EXIT=0，`--ui3-shape-editor-test`、`--draw3-layers-test` exit=0。
- 阻塞 2（第 7 个 golden 场景仍 SKIP）：`shape-color-picker-compact-light` 是既有永久 SKIP（开合瞬态无法静止），与渲染路径无关，记录。阻塞 3：F 未做，属预期。重要 4：测试覆盖类，按用户要求不处理。
- golden：6 个 shape-* 场景新基线在 `%TEMP%\inkeys-codex\surface\golden-e-c`（取色器暗色右下角边框略亮，放大对比 golden-e-c-picker-dark-corner.png，肉眼几乎不可辨），需用户确认。
- 状态：E 完成（未提交）。
