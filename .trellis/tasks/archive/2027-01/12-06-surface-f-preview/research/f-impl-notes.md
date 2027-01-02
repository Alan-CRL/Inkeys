# F 实施记录

## F-a（F1a）：主栏 / More / 形状 / 橡皮登记抽成共享入口（2026-12-08）

基线快照 `surface-f-base`（`d329f98f`），本步快照 `surface-f-a`（`ba546d52`）。本步只改桌面登记的组织方式，预览尚未调用。

### 改动

- `Bar.ContentInstance.cppm`（模块内、不导出的 `Inkeys::UI::Bar` 段，与 `DrawContentMore` 同处）新增：
  - `MainContentVisualSource`：采样来源。`zoom`、`mapBody`/`mapRigid`、`mainState`/`moreState`（宿主专用组状态）、部件读取回调 `body/morePanel/moreDivider/moreClose/moreCloseSvg`（返回空即不画）、`closePressScale`。
  - `MainContentVisualState`：原 `BarRenderLoopState` 的 `visualMainGroup/visualMoreGroup/visualMainButtons/visualMoreButtons/visualMainLive/visualMoreLive` 收为一个结构（桌面字段改为 `visualMainContent`，原字段只在这两个函数里用）。
  - `RegisterMainContentVisuals(registry, source, visuals, mainExtras)`：主栏组、More 组、`main.bar`、`more.panel`、`more.divider`、`more.close`。`mainExtras(mainGroup)` 在 `main.bar` 之后、More 成员之前调用，桌面用它登记 `main.button`、`main.logo`、`main.background-warning`，登记顺序与原来完全相同。
  - `PrepareMainContentButtonVisuals(registry, source, visuals, mainButtons, moreButtons)`：原 `PrepareBarMainButtonVisuals` 去掉 `state` 依赖后的版本（继承同步、存活集合、懒登记、退休注销）。
- `Bar.RenderLoop.cpp`：两个共享函数的定义留在原位置；新增 `MakeBarMainContentVisualSource(state, context)`，按原读数组装来源（主栏组写 `visualFrameZoom`、底栏纵横映射 14 个值、`pptIdleFade`、`ResidentContentOpacity`；More 组用 `context.mappingState`；Body/Rigid 用 `MapBarVisualBounds`）。`RegisterBarMainVisuals(state, source)` 只剩桌面独有的三项；`PrepareBarMainButtonVisuals` 删除，`PrepareBarPanelVisuals` 每帧组装一次来源后调用共享入口。
- 形状：`GeometryAttributeVisuals::RegisterVisuals(registry, context, pressed, drag)`（受保护，基类）。函数体从 `BarGeometryAttributePanel::RegisterVisuals` 原样搬入，`pressed_` 改为参数；新增 `GeometryVisualDragState{lifted, returning, returnOpacity}`（回调，实栏不传）。`lifted` 项不采样（只对 `index >= 0`，附加分割线为 -1 不受影响）；`returning` 项在 `returnOpacity < 1` 时把透明度写入状态，与 `DrawVisuals` 的 fading 条件一致。实栏 `RegisterVisuals(registry, context)` 转调基类并传 `pressed_`。
- 橡皮：`Inkeys::UI::Bar::RegisterEraserVisuals(parts, registry, context, lifted)`（`Bar.Main.cppm` 声明，与 `PrepareEraserVisuals` 同处）。函数体从 `BarEraserAttributePanel::RegisterVisuals` 搬出（`parts_`→`parts`、捕获 `this`→`&parts`）。`lifted` 的跳过条件与 `DrawEraserVisuals` 一致：按钮 0/4/10、尺寸预览 1–3、自动装饰（Automatic）、抓起固定分割线槽（None）时只采固定分割线。实栏转调且不传 `lifted`，采样结果与原来相同。

### 验证（Debug | ARM64）

- 构建 `build-f-a.log`：0 错误，`EXIT=0`。
- `selftest-surface-f-a`：
  - `--ui3-attribute-dirty-test` exit 0：`steps=89 frames=4190 compared=4169 violations=0 prodViolations=0 purity=0 shadowFrames=10830 natural=149 naturalMismatches=0 naturalMissed=0 hoverEqPasses=4 hoverEqFrames=3688 hoverEqPresented=1431 hoverEqDiffs=0`，与 D 收尾（`selftest-surface-d-fix1`）逐字相同。
  - `--ui3-geometry-attribute-test` exit 0（`checks=1589162 frames=144 failures=0`，pin-badge-hold 本次未抖动）。
  - `--bar-eraser-offscreen-test` exit 0（`[PageControlUI3] failures=0`）。
- `--ui3-golden-dump f-a-golden`：`scenes=37 ok=35 skipped=2 failed=0`；35 个 `.bgra` 逐字节比较：29 个非 shape 与 `base-golden` 一致，6 个 `shape-*` 与 `golden-e-c` 一致，0 差异。
- `--ui3-trace-dump f-a-trace`：16 场景 OK；17 个文件（16 个 `.trace` + `results.log`）与 `base-trace` 逐字节一致。

### 说明

- 没有新增测试；桌面等价由上述现有设施守护。
- `RegisterBarMainVisuals` 里桌面独有三项的 lambda 体保持原缩进，以缩小 diff。
- 预览接入（采样上下文 `zoom = frame.scale`、恒等映射、各面板钩子的绘制变换核对）留到后续步骤。

## F-b（F1b）：绘制属性登记改按共享绘制输入采样（2026-12-08）

本步快照 `surface-f-b`（`dbd361b9`）。只改桌面登记的组织方式，预览尚未调用。

### 改动

- `Bar.DrawAttribute.cppm`（模块内、不导出的 `Inkeys::UI::Bar` 段，文件末尾）新增：
  - `DrawAttributeVisualInput`：采样时由宿主填写。`paint` 就是 `DrawAttributePaint`（`DrawAttributeVisuals` 的绘制输入，采样只读数值字段，`dial` 的回调和 `probe` 不参与）。另有粗细区绘制仍读取、但不在 `DrawAttributePaint` 里的输入：`sliderNormalized/numberInside/sliderCenterDiameter/thumbOpacity/thumbScale`、保持提示四个进度和 `holdProgress`、`rangePhase`（`dial.rangeTransition` 只有布尔，不够）、`viewMode`、8 个拖动/按住/溢出标志；粗细预览弹窗用 `DrawAttributeWidthPopupGeometry popup`（同 `DrawAttributeWidthPopup` 的几何输入，锚点即 `pivot`）加 `popupProgress/popupTarget`。
  - `DrawAttributeVisualHelp{press, progress}`（帮助浮窗，同 `DrawAttributeHelp` 的关闭键缩放和进度）。
  - `DrawAttributeVisualSource`：`parts`、`feedback`（与 `DrawAttributeVisuals` 同一组部件和按压反馈）、`extension`（扩展进度数组）、`color`（主题色）、`origin()`（面板左上，即 `DrawAttributeVisuals` 的 `panelOrigin`；空表示面板不可用）、`read(in)`（采样时填写上面的输入）、`hidden()`（同 `DrawAttributeVisuals` 的 `hidden`，桌面不设）、`help[2]`（[0] 标注、[1] 溢出）、`infoPress[2]`（[0] 标注信息、[1] 溢出信息；空为不缩放）。
  - `RegisterDrawAttributeVisuals(registry, source, context)`：登记面板组和全部成员，取色器不在内。
- `Bar.RenderLoop.cpp`：
  - 共享函数定义在原 `RegisterBarDrawAttributeVisuals` 的位置，函数体逐项替换读数来源：`state.shapeMap/svgMap/wordMap/pngMap` → `source.parts.*`；各按压缩放 → `source.feedback`（色块 `swatches[i]`、自定义色块 `ColorPickerEntry`、笔型 `Laser/Highlight/Brush/SoftPen`、扩展 `PenTypeExtension`、粗细三档与调节 `Thickness*`、自由线 `PenTypeFreeLine`；按下布尔用 `Pressed()`）；扩展进度 → `*source.extension`；`GetThemeColor` → `source.color`；`stateModeSnapshot` 的笔型、激光、激光色和 `barLightMaterial`、粗细区各动画值 → `in.paint.*` 或 `in.*`。写入采样的字段和顺序与原来逐项相同。
  - 继承链改为 `ResolveDrawAttributeVisualChain(source)`：`origin()` 给出面板左上，宽高取 `parts` 里的面板形状（与原 `ResolveBarDrawAttributeChain` 的 `panelW/H` 是同一个形状）。“面板底”原来在检查 `valid` 前就解引用面板，现在先检查再解引用，有效时结果相同。
  - `hidden`：色块、自定义色块、笔型按钮在 `hidden() == 该项` 时不采样（与 `DrawItem` 一致）；粗细组合在设置了 `hidden` 时额外写入被隐藏项。桌面不设 `hidden`，不产生任何额外字节。
  - 只有扩展槽、粗细区、预览弹窗、拇指 4 类采样器调用 `read`（扩展槽在进度早退之后，拇指在透明度早退之后）；其余采样器只读部件、反馈和 `origin`。
  - 新增 `MakeBarDrawAttributeVisualSource(state, owner)`：`parts/feedback` 用 `DrawParts/DrawFeedback`（与绘制调用相同），`color` 用 `DrawStyle(state).color`，`origin` 包装 `ResolveBarDrawAttributeChain`，`read` 按原登记的读数逐项填写（`presetDip` 用 `DrawPresetDip(stateModeSnapshot, i)`，与原表达式相同；弹窗按绘制调用的写法组装），`help/infoPress` 指向原来的 4 个缩放和 2 个进度。
  - `RegisterBarDrawAttributeVisuals(state, owner, context)` 只剩：调用共享入口，再登记取色器（顺序不变，取色器仍是最后一项）。

### 预览接入时的填写（下一步用）

- `parts = Parts()`，`feedback = Feedback()`，`extension = &extension`，`color = style.color`（经 `this` 取当前值），`origin = origin`（初始化且面板存在时），`hidden = lifted`。
- `read`：`in.paint = paint`；`thumbOpacity/thumbScale = thumbOpacity.val/thumbScale.val`，`numberInside = numberInside.val`，`sliderCenterDiameter = BarThicknessSliderThumbCenterDiameter`（预览拇指用的常量），`sliderNormalized = tool.normalized.val`（推断，接入时核对），`popup = widthPopupGeometry`，`popupProgress/popupTarget = widthPopup.val/tar`；预览没有的输入（保持提示、拖动标志、拨盘相位）保留默认值。
- `help = {{&annotationHelp.closeScale, &annotationHelp.progress}, {&overflowHelp.closeScale, &overflowHelp.progress}}`；`infoPress` 不设（预览绘制溢出角标和标注信息时不传缩放）。
- 预览没有取色器，不登记 `draw.color-picker`。
- `joining` 不需要单独处理：加入动画通过部件的动画值进入采样。

### 验证（Debug | ARM64）

- 构建 `build-f-b.log`：0 错误，`EXIT=0`。
- `selftest-surface-f-b`：
  - `--ui3-attribute-dirty-test` exit 0：`steps=89 frames=4190 compared=4169 violations=0 prodViolations=0 purity=0 shadowFrames=10830 natural=149 naturalMismatches=0 naturalMissed=0 hoverEqPasses=4 hoverEqFrames=3688 hoverEqPresented=1431 hoverEqDiffs=0`，与 F-a 逐字相同。
  - `--ui3-host-offscreen-test` exit 0（`checks=1119 failures=0`）。
- `--ui3-golden-dump f-b-golden`：`scenes=37 ok=35 skipped=2 failed=0`；35 个 `.bgra` 逐字节比较：29 个非 shape 与 `base-golden` 一致，6 个 `shape-*` 与 `golden-e-c` 一致，0 差异。
- `--ui3-trace-dump f-b-trace`：16 场景 OK（含 `draw-attribute`、`draw-attribute-compact`）；17 个文件（16 个 `.trace` + `results.log`）与 `base-trace` 逐字节一致。

### 说明

- 没有新增测试。
- 扩展槽的 3 处修改是用 Python 按行号做字节替换完成的（保留 BOM 和 CRLF，事后已检查）；其余修改都用 Edit。
- 采样时每次调用 `read` 都会完整填写输入（含 3 次 `DrawPresetDip`）。每轮采样最多调用 6 次（3 个扩展槽、粗细、弹窗、拇指；扩展槽和拇指在早退之后才读），开销很小，因此没有做缓存，以保持“采样时读取”的原有语义。

## F-c：光照共享入口 + 沙盒图形颜色 + 预览悬停/按下对账（2026-12-08）

本步由实现代理完成编码与自检。代理在写笔记、做快照之前卡住（最后一次模型请求后 7 小时无响应），收尾由主会话接手：核对改动、修正一处回归、比对基线、写本节并做快照。

### 改动

- 光照（Q-F1 选 1），`Bar.Main.cppm/.cpp`：
  - `MainBarLightingTool`：工具快照，含 mode、penMode、laserActive、brush1/highlighter/laser 三色、shapeColor。
  - `ResolveMainBarFrameLightingInput(tool, edgeLighting, dynamicEdgeLighting, readInput)` 是纯规则。规则内统一处理两件事：“Pen 且激光激活 → 按 SoftPen 取激光色”；“Shape → 取 shapeColor”。边缘光关闭时不调用 `readInput`。
  - 两个适配：一个是 `owner + tool`，读全局开关和 `owner->mainLightingInput`；另一个保留旧签名，只做转调。
  - `ResolveMainBarToolLightAnchors`：主光锚点公式，桌面、白板、预览共用。
- `Bar.RenderLoop.cpp`：
  - 桌面 `PrepareLightingAndDemand` 和白板 `RenderExternal` 两处原有的激光映射复制删除，改为传 `MainBarLightingTool`。
  - 帧快照新增 `shapeColor = GetPenColor(stateMode)`。`brush1Color` 改为只存画笔 Brush1，不再在 Shape 模式下赋成图形色。
- 预览（`Bar.ContentInstance.cpp`）：
  - 删除预览自带的主光锚点与笔色光规则，改为以沙盒工具值调用共享规则。
  - 锚点按预览实际可见的工具按钮供值；预览没有主按钮，0 号锚点不可用，同白板。
  - 光标光来源由宿主指针覆盖输入，预览接受触摸和笔。
- Q-F1b：`PreviewPanelSandbox::shapeColor = 5`，即 ColorSelect6 = RGB(255,16,0)，与桌面默认图形色一致。Shape 模式下作为 shapeColor 供给。
- 悬停/按下（F-R4）：
  - 预览的 Press、ReleasePress、SetClosePressed、Suspend 和悬停目标变化，只写各按钮的 `hoverPressRequest` 或 `moreClosePress`。
  - `ReconcileHoverPress()` 在推进开头对全部持有的按钮对账：`PreviewButtonHoverOps` 在 `ButtonHoverOps` 的基础上，另按按下位重设 pressScale。More 的 X 按压倍率由 `moreClosePress` 派生。
  - 悬停目标变化时立即对账一次，与原直接调用同一时刻生效。
  - 绘制属性面板的悬停改用 `HoverTargetReconciler<int>` + `PartsHoverOps`。
  - `PreviewTestAccess::PressTarget` 改读请求派生的目标。
- `Bar.Interaction.cpp`：删除交互协程中 `!policy.actionsLive` 的预览分支，连同 `previewPress`。预览由 `BarContentInstance` 直接驱动，不运行交互协程，生产不可达。

### 主会话修正

- 回归：桌面主按钮 Logo 的颜色在 Shape 模式下取 `frame.brush1Color`（`Bar.RenderLoop.cpp` 主按钮段）。F-c 之前这个值在 Shape 模式下就是图形色；F-c 把它改为只存 Brush1 后，Logo 在 Shape 模式下会错显示为画笔色。现有 golden/trace 场景没有覆盖这个情形。已改为 Brush 槽在 geometry 时取 `frameDrawingState.shapeColor`，恢复原语义。

### 验证（Debug | ARM64）

- 代理：`build-f-c2.log` `EXIT=0`；`--ui3-host-offscreen-test` `checks=1119 failures=0`，含 preview.* 与 preview.match.*；`f-c-golden` 35 个 `.bgra` 与基线逐字节一致（29 个对 base-golden、6 个 shape-* 对 golden-e-c），`f-c-trace` 16 个 `.trace` 与 base-trace 逐字节一致（由主会话复核）。
- 主会话修正后：`build-f-c3.log` `EXIT=0`；`f-c3-golden` `scenes=37 ok=35 skipped=2 failed=0`，35 个 `.bgra` 逐字节一致；`f-c3-trace` 16 场景 OK，16 个 `.trace` 逐字节一致。
- 快照 `surface-f-c`（见 snapshots.txt）。

### 说明

- 预览光照现在完全按桌面主栏规则（Q-F1 选 1）：未打开绘制面板时，主光颜色也随沙盒工具走，不再固定用主题强调色。这是预期的画面变化。preview.match.* 仍通过。
- 代理计划把 `PreviewButtonHoverOps` 改为委托 `UI3::ButtonHoverOps`，这只是写法上的调整，没有做。

## F-d：预览走管线、纹理局部更新、调试框、验收用例、规范（2026-12-08）

本步快照 `surface-f-d`（见 snapshots.txt）。

### 改动

- `Bar.ContentInstance.cppm`：
  - 新增导出的 `PreviewPlan{frameId, revision, raster, damage}`。
  - `BarContentInstance` 删除 `ConfirmFrame`，新增 `Plan(structuralChange, textureReplaced)`、`Complete(plan, succeeded)`、`NeedsPresent()`。
- `Bar.ContentInstance.cpp`：
  - `State` 持有 `DirtyRegionTracker`、`SurfacePresentDecision`、`SurfaceFramePipeline`（caps 默认：无保活像素，`ownsDebugOverlay=false`）和 `VisualDirtyRegistry`。
  - 视觉键：成员 1、主光 2、点光 3、提示 4。
  - `PrepareVisualMembers()`：用 F-a/F-b 的共享入口懒登记一次，然后每帧准备。
    - 主栏内容：`RegisterMainContentVisuals` 和 `PrepareMainContentButtonVisuals`。部件为 `body/panel/divider/close/closeSvg/press`。
    - 绘制面板：`RegisterDrawAttributeVisuals(PreviewDrawPanel::VisualSource())`，在 `initialized` 之后登记。
    - 形状面板：`PreviewGeometryPanel::RegisterPreviewVisuals`，即 `RegisterVisuals(…, pressed, {lifted, returning, returnOpacity})`，加 `PrepareVisuals`。
    - 橡皮面板：`RegisterEraserVisuals(parts, …, lifted)`，加 `PrepareEraserVisuals`。
    - 采样上下文：`zoom = frame.scale`，映射为恒等，`mappingState` 写入 zoom。登记表在 `RegistryFrameScope(FontFrameSerial)` 内 `Prepare`。
  - `VisualSource()` 按 F-b 的填写方案实现。核对过 `sliderNormalized = tool.normalized.val`，它与 `PositionDrawAttributeThumb` 的入参相同。
  - `Advance`：
    - 字号改为在 `BeginFontFrame` 前读取 pending/uncovered，之后调用 `ObserveFont`。`frame.active |= pending` 保留，供宿主唤醒。
    - 提示的包络改由新的共享函数 `ResolveMainBarHoverHintBounds` 计算。显隐或范围变化时 `MarkChanged(提示键)`，同时记推进事实。
    - 光照阶段返回变化时，`MarkLighting(DidFramePrimary/CursorLightChange)`，并记光照事实。
    - 推进事实 `advanceFact |= frame.active`，在光照阶段之前记。多次 `Advance` 之后才开计划时，事实取或。
  - `Plan`：
    1. 样式变化或纹理新建时 `RequireFull`。
    2. 准备登记表；有成员损伤时标记成员键。
    3. `Classify({advanced || registryDamage, false, lighting, false, progressOnly = !registryDamage && !lighting, debug})`。`ShouldPresent()` 为假时返回空计划。
    4. `BeginDamage(纹理范围, 登记表, 候选, false, textureReplaced)`。
    5. 观察主光、点光影响圆（`lightingStateMachine.GetFrame*LightDamageBounds`，同 `CheckMinimalUi3Surface`）和提示。
    6. 依次 `ResolveBusiness`、`ResolvePresent`、`ResolveDebugPresent`，`raster` 等于最终范围非空。
    - 纹理范围为 `{0, 0, width, ceil(overflowTop + height)}`，与宿主建纹理用同一算式。
  - `Complete`：
    - presented 的条件：成功、计划帧仍是当前帧、并且（不光栅，或 `Draw` 已画完本帧）。
    - 有修订号时：presented 为真则先 `CompleteAttempt(成功)`，再 `Accept(revision, 覆盖层{debug, 框, 纹理})`；否则 `Reject`，再 `CompleteAttempt(失败)`。
    - presented 为真时发布命中几何。空计划也发布。
  - `Draw` 末尾在调试开启时用 `StrokeDebugFrames` 画框：红框或绿框画在管线给出的 `overlay.frame`，蓝框画在纹理边界。旧框由管线并入提交范围擦除。
  - `PreviewSink::Paint` 增加 `damage` 参数：在损伤区内用 `PushAxisAlignedClip` 加 `Clear` 清空（不与 extent 求交），再以 `FrameTransaction(damage)` 绘制；外部上下文的脏区裁剪默认开启。
  - `SetPanelHooks`（也覆盖构造时的首帧）、`Suspend`、`ResetCamera` 调用 `RequireFull`。这三处都不靠视觉键：换绘制实现、清设备缓存、进入页面。`Invalidate` 本身不整块。
- `Bar.MainContent.cppm/.cpp`：新增 `ResolveMainBarHoverHintBounds(rect, hintScale)`，函数体取自原桌面算式。桌面 `Bar.RenderLoop.cpp` 提示段改为调用它（§7 不复制包络公式）。
- `Setting.ComponentEditor.cpp`：
  - `Texture::Ensure` 增加 `created` 输出。`Render`（overlay 用）按整块调用新的 `Paint`。
  - 新增 `Editor::Present(epoch, frame, w, h, structuralChange)`：`Ensure` → `Plan(structural, created)` → 有光栅才 `Paint(…, plan.damage, Draw)` → `Complete`。
  - `Draw` 删除自累判定（`dirty || style || frame.active || visible.active || due || pointerChanged || …`）和 `drawnPointer`，改为每帧 `Advance` 后调用 `Present`，`structuralChange = !style || style 变化`。`e.dirty`、`visible`、`style` 的语义不变（成功才更新）。
  - 唤醒条件增加 `NeedsPresent()`。拖动、垃圾桶、`frame.active` 和两个期限仍由宿主负责。
  - `TestPanelLayoutWatcher` 的 paint 改走 `Present`（生产入口）。
- `Bar.Host.Test.cpp`：
  - 夹具 `PaintPreview` 改为 `Plan` → 整块绘制 → `Complete`（幽灵模式不调用）。
  - `failed-frame` 处的过期确认改为 `Complete(PreviewPlan{旧帧号}, true)`。
  - 新增 `CheckPreviewSurfacePartial`，接在 `CheckMinimalUi3Surface` 之后。
- 规范：
  - `settings-component-editor.md`：§2 签名；§3.1 新增“预览是管线上的一个表面”一条（共享登记、光照共享入口、悬停对账、宿主门控删除、唤醒、overlay 不进管线）；几何发布改为 `Complete`；§5 加 `preview.surface.*`。
  - `ui3-layers.md`：§7 迁移进度中预览已迁，全部表面迁完；§7.2 末句改为已迁。

### 验收用例（只加 prd 所需）

`preview.surface.<large|compact>.{script, partial-matches-full, idle-no-raster}`：
- 两份同输入实例共用一个 D2D 上下文。局部实例按生产路径呈现：`Plan` → 按 `plan.damage` 调用 `PreviewSink::Paint`，纹理跨帧保留 → `Complete`。参照实例每帧整块重画。每帧读回逐字节比较。
- 带越界区 `overflowTop = 60`，开启边缘光和动态光。
- 脚本：
  - 静止 90+30 帧；
  - 悬停绘制按钮 40 帧，指针扫过主栏 25 帧（点光），指针移出 40 帧；
  - 绘制、形状、橡皮三个面板各走一遍：选工具、打开、悬停第一个面板项、关闭，每次点击按下 6 帧；
  - More 开合；
  - 抓起橡皮按钮后取消；
  - 收尾 60+30 帧。
- 结果：大尺寸 `frames=893 raster=542 partial=541 idle=0 tail=0`，小尺寸 `frames=893 raster=526 partial=525 idle=0 tail=0`。只有首帧整块，其余全部局部，逐像素一致。静止段和收尾段 0 光栅。

### 验证（Debug | ARM64）

- 构建 `build-f-d1.log`、`build-f-d2.log`：`EXIT=0`，0 错误。
- `selftest-surface-f-d`：
  - `--ui3-host-offscreen-test` exit 0：`checks=1127 failures=0`。含 preview.*、preview.match.*、生产 watcher（`TestPanelLayoutWatcher` 走 `Present`）和新增的 `preview.surface.*`。
  - `--ui3-attribute-dirty-test` exit 0：`steps=89 frames=4190 compared=4169 violations=0 prodViolations=0 purity=0 shadowFrames=10830 natural=149 naturalMismatches=0 naturalMissed=0 hoverEqPasses=4 hoverEqFrames=3688 hoverEqPresented=1431 hoverEqDiffs=0`，与 F-a/F-b 逐字相同。
- `--ui3-golden-dump f-d-golden`：`scenes=37 ok=35 skipped=2 failed=0`。35 个 `.bgra` 逐字节一致：29 个对 `base-golden`，6 个 `shape-*` 对 `golden-e-c`。
- `--ui3-trace-dump f-d-trace`：16 场景 OK。16 个 `.trace` 和 `results.log` 与 `base-trace` 逐字节一致（`runtime-config` 是目录，不参与比较）。
- 检索：
  - `Bar.ContentInstance.cpp` 中没有 `Start/StopButtonHoverVisual` 自写对账（只剩对账对象 `PreviewButtonHoverOps::Enter` 这一处翻译），没有 `UiFrameLightingInput lights;`，也没有 `ForceFullDamage`、`ResolveFrameDamage`、`unclassified`。
  - `Setting.ComponentEditor.cpp` 中只剩唤醒一行带 `frame.active`，没有光栅判定。

### 说明与遗留

- 没有跑组件页以外的开窗自检。`--setting-texture-recovery-test` 测的是设置资源纹理，与预览无关，没有跑。
- 调试框只做了实现，没有新增用例（本步验收清单不含）。用户实机开调试模式时，应看到红框和绿框，以及纹理边界蓝框。
- 光照损伤取影响圆本身，没有与受光面板求交（被跟踪器裁到纹理）。这样像素安全，但局部区域可能偏大。
- 拖放幽灵和跟随提示仍每帧整画进 overlay 纹理，不进管线（合同不变）。
- 实机待验：组件页预览观感、拖放、悬停、光影，以及静止时不重画。

## Codex 复审与修正（2026-12-08，主会话）

- `review-f`（gpt-6.2-sol，high，只读，只报行为缺陷）：3 条，主会话逐条核实均成立。
  1. 绘制面板展开、笔型菜单关闭时，隐藏的自由线行每帧调用 `UpdateButtonHoverVisual(visible=false)`。该函数在不可见或不许悬停时恒返回 true，导致预览永远 `frame.active`，设置页每帧唤醒并开空计划。修正：预览的 `update` 在阶段原本为 None 时不计 `changed`。共享函数不改，因为桌面也在用它。
  2. 调试模式下，只推进、无像素变化的帧会把旧框并入提交区擦掉，却没有新框可画；受理后框记录清空，随后的空闲帧画不出绿框。修正在共享层 `UI3.DirtyRegion.cppm` 的 `ResolveDebugDamage`：本帧框目标为空时沿用上一帧框，条件从“仅最终空闲帧”扩为“最终空闲帧或本帧无调试文字”。桌面主栏调试时每帧有文字，不受影响；翻页、形状编辑器、白板宿主和预览在这类帧上同位置重画旧框；Draw3 两处调用传入的上一帧框为空，不受影响。规范 `rendering-and-ui.md` 调试框条目已同步。
  3. 相机高度小于纹理预留高度时，设置页只贴到 `frame.bounds.bottom`，调试框的底边落在贴图外。修正：`Plan` 新增 `shown`（实际贴出范围）。红/绿框按 `shown` 再裁一次，记录的框范围取原范围 ∪ 新框，保证下一帧擦除覆盖实际描边像素；蓝框按 `shown` 描边；调试开启时若 `shown` 变化则整块一帧，擦掉旧蓝框；调试关闭时清空记录。
- 修正后验证：构建 `build-f-fix1.log` `EXIT=0`；`--ui3-host-offscreen-test` `checks=1127`，全部 OK，preview.surface 统计不变；`--ui3-attribute-dirty-test` 计数与 F-a/F-b 逐字相同；golden 35 张、trace 16 个与基线逐字节一致。快照 `surface-f-fix1`（`718cd844`）。
- 插曲：自检时当前目录误设在 `UI/Bar`，程序把结果写进了源码树下的 `Inkeys/Inkeys/UI/Bar/Build/`（未跟踪）。读出结果后已删除，快照已重做。
- `review-f-fix1`（复核）：第 1、2 条确认已修正，翻页、形状编辑器、白板宿主没有回归。第 3 条遗漏一处半像素边界：预览高度可带半像素，`shown` 底边向上取整时，蓝框底边会越出贴图。已改为向下取整。构建 `build-f-fix2.log` `EXIT=0`，`--ui3-host-offscreen-test` `checks=1127 failures=0`。

## 收尾（2026-12-08）

- F-a、F-b、F-c、F-d 与复审修正已全部完成。桌面 golden、trace 与基线逐字节一致；预览局部累积与整块逐像素一致，静止不光栅。
- 实机待验（汇总进父任务清单）：
  - 组件页预览的观感、拖放、悬停、光影（未打开绘制面板时，主光颜色随沙盒工具走，属预期变化）；
  - 静止时不再重画；
  - 调试模式下红/绿框和蓝框，蓝框贴着实际显示的底边。
- 可选优化（未做）：预览光照损伤与可见面板求交。
