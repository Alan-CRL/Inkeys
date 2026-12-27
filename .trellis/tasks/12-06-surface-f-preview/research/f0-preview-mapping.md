# F0 组件页预览：与主栏帧管线的映射（开工前核实）

日期：2026-12-07。基线 HEAD `8ac6bcd4`（A 已提交）。只读调查，未改任何源码。行号均为当前 HEAD。

`Bar.ContentInstance.cpp` 被 A 改过（光照阶段改为调用 `AdvanceSurfaceLighting`，3556 行以后净减 1 行）。`Setting.ComponentEditor.cpp` 没有改动。F 设计中的旧行号对照：`Advance 3246`、`悬停 1193`、`相机 3299–3330` 不变；`Draw 3566→3565`、`ConfirmFrame 3738→3737`、光照复制 `3520–3561→3522–3560`。

标注：**已核实**＝读码确认；**推断**＝依据代码结构得出，需在实现阶段用测试确认。

## 1 摘要

- 预览的输入、推进、绘制和确认全部在**设置页渲染线程**上运行（ImGui 帧构建、`PreviewPressInput`、`BarContentInstance::Advance/Draw/ConfirmFrame` 同一个调用栈，`Setting.ComponentEditor.cpp:372` 起的 `Draw`）。没有跨线程问题。
- `TexturePresenter` 可以做局部更新。预览纹理是 D3D11 渲染目标兼着色器资源，D2D 位图建在它的 DXGI 表面上，跨帧保留内容；只是现在 `PreviewSink::Paint` 每帧整张 `Clear`（`Bar.ContentInstance.cpp:3017–3034`）。改成“只在损伤区裁剪并清空，再画”即可，改动小，**不需要裁定**。
- 最大的问题是**预览没有任何脏区登记**。桌面主栏的登记全部绑在 `BarRenderLoopState` 上：`RegisterBarMainVisuals`（`Bar.RenderLoop.cpp:1967`）、`RegisterBarDrawAttributeVisuals`（`1473`）、`PrepareBarMainButtonVisuals`（`2092`）；形状和橡皮面板的登记写在产品面板类上（`Bar.GeometryAttribute.cpp:1340`、`Bar.EraserAttribute.cpp:723`）。预览用的是自己的部件（`s.body/s.main/s.panel/s.close`、`PreviewDrawPanel`、`PreviewGeometryPanel : GeometryAttributeVisuals`、`PreviewEraserPanel::parts`），所以“预览局部重画”必须先把这些登记抽成**以部件为参数的共享入口**；否则只能自写登记（违反 §7），或者整块（违反 F-R4 与父任务验收）。这会改动桌面登记代码，**需要用户裁定范围**（F-Q2）。
- 主光锚点和笔色光：预览现在的规则与桌面 `ResolveMainBarFrameLightingInput`（`Bar.Main.cpp:146–194`）**不是同一套语义**，至少有 5 处差异（§3 F-R2）。所以“改用共享入口且行为不变”做不到：共享后预览的光影一定会变。**需要用户裁定**（F-Q1）。
- A 没有提供 `NextDue`。设置宿主的唤醒（提示/轮播期限、拖动、垃圾桶淡入淡出）继续由宿主调度，属于 §7 允许的“宿主唤醒入口”；只把“是否光栅/光栅哪里”交给管线。
- 父任务验收要求六个表面的红/绿框都与桌面一致，但预览现在**完全不画调试框**。F 要接上管线的 `ResolveDebugPresent` 并画框；F 的设计里漏了这一项。

## 2 现状清单

| 项 | 位置（当前 HEAD） | 说明 | 核实 |
| --- | --- | --- | --- |
| `BarContentInstance::Advance` | `Bar.ContentInstance.cpp:3246–3564` | 见 §3 逐段对照 | 已核实 |
| `Draw` | `3565–3618` | 面板钩子（前、后、覆盖）→ More → 本体 → 提示 | 已核实 |
| `DrawGhost`（两个重载）、`DrawFollowingHint` | `3623–3706`、`3707–3718`、`3719–3736` | 拖放幽灵和跟随提示，画进**另一张** overlay 纹理 | 已核实 |
| `ConfirmFrame` | `3737–3746` | 绘制成功且 `id == drawn == frameId` 时发布命中几何 | 已核实 |
| `PreviewSink::Paint` | `3017–3034` | `Attach → SetTarget → BeginDraw → 整张 Clear → FrameTransaction(整块) → paint → Submit → EndDraw` | 已核实 |
| 相机 | `3299–3363`（只增不减 `3356–3361`，动画 `3368–3383`） | 预览特有 | 已核实 |
| `overflowTop` | `3358–3359`、`3389–3390`、`3445–3448` | 预览特有 | 已核实 |
| 面板横向限位 | `PreviewDrawPanel::PanelShift 790`、`PreviewGeometryPanel::ApplyWork 1532`、`PreviewEraserPanel::Input 1809`（`shiftX`） | 预览特有 | 已核实 |
| 沙盒 | `State::panelSandbox 2120`；`Activate 2935–2992`；各面板 `Activate`（`1300`、`1698`、`2027`） | 预览特有 | 已核实 |
| 主栏按钮悬停对账（自写） | `3484–3492`（`s.hovered` 与 `Start/StopButtonHoverVisual`） | 渲染侧，`appliedHover` 型的私有拷贝 | 已核实 |
| 按下直接驱动视觉 | `Press 2885–2911`、`SetClosePressed 2912–2919`、`ReleasePress 2920–2934` | 由 `PreviewPressInput` 在同一线程调用，属于“输入直接改视觉” | 已核实 |
| 绘制面板悬停 | `PreviewDrawPanel::UpdateHover 980–1007`（`Start/Stop`）、`1189–1199`（`UpdateButtonHoverVisual` 淡出推进） | 与桌面绘制属性面板同型 | 已核实 |
| 形状面板悬停/按压 | `PreviewGeometryPanel::hovered/pressed 1445`，经 `AdvanceVisuals`（`1654–1655`） | 走 `GeometryAttributeVisuals` 的共享推进 | 已核实 |
| 橡皮面板悬停 | `1999–2021`（推进时按命中求 `hovered`） | 状态派生 | 已核实 |
| 光照输入拼装（复制） | `3522–3555`，阶段调用 `3560` | 见 §3 F-R2 | 已核实 |
| 设置宿主的预览纹理 | `Setting.ComponentEditor.cpp:45–84`（`Texture::Ensure/Image`） | RT + SRV，D2D 目标位图 | 已核实 |
| 设置宿主的光栅门控 | `Setting.ComponentEditor.cpp:543–562` | `dirty \|\| style 变化 \|\| frame.active \|\| visible.active \|\| due \|\| pointerChanged \|\| panelDeadline 变化 \|\| 首帧` → 整张重画 | 已核实 |
| 设置宿主的唤醒 | `Setting.ComponentEditor.cpp:789` | `dirty \|\| dragging \|\| trash \|\| frame.active \|\| hintDeadline \|\| panelDeadline` → `Pipeline::Request(Settings)` | 已核实 |
| `dirty` 写入点 | `Setting.ComponentEditor.cpp:102`（初值）、`143`（`ClearCapture`）、`190`（`Device`）、`369`、`488`、`499`、`510`、`517`、`551`（`!ok`）、`661`、`765` | 全部来自输入、布局、设备或失败 | 已核实 |
| `PreviewPressInput` | `Setting.ComponentEditor.h:53` 起（`Begin 87–94`、`Update 96–`、`Release 112–`、`Cancel 181–188`） | 头文件模板，headless 用例 `drag_session_tests.cpp` 已引用 | 已核实 |
| 交互协程里的预览分支 | `Bar.Interaction.cpp:9059–9077、9147`（`!actionsLive` 时直接 `SetButtonPressed`） | 生产预览不启动交互协程（`BarContentInstance` 没有 worker 注册；`Preview()` 策略实例在交互协程里只出现在测试 `Bar.Interaction.cpp:2691`） | 推断（不可达） |

## 3 风险点逐条

### F-R1 逐段对照：预览 `Advance` 与桌面帧顺序

桌面帧顺序（A 之后）：`RenderFrame`（`Bar.RenderLoop.cpp:10562`）→ 尺寸档与布局 → 字号 `ObserveFont`（`11126–11134`）→ `AdvanceAnimationsAndDeriveLayout`（`4585`，末尾 `PrepareBarPanelVisuals`，`6276`）→ `PrepareLightingAndDemand`（`6299`：光照 → `MarkLighting` → `Classify`）→ `CalculateDirtyAndDrawPresent`（`8867`：`BeginDamage 9233` → `ObserveBarVisuals 9508` → `ResolveBusiness 9802` → `ResolvePresent 9884` → `ResolveDebugPresent 9901` → 绘制 → `Accept 10173`）。

| 预览段（行） | 内容 | 与主栏关系 | F 的处理 |
| --- | --- | --- | --- |
| `3249–3262` | 重建、语言、格式缓存 | 预览特有（克隆实例） | 保留；语言变化 → `RequireFull()` |
| `3271` `Project` | 共享 `ResolveMainBarPresentation` 等 | **已共享**（MainContent） | 保留 |
| `3299–3383` | 相机 | 预览特有 | 保留为推进输入；缩放变化通过采样状态里的 `zoom` 体现，登记表自然给出旧∪新 |
| `3396–3400` | 字号：`frame.active \|= FontAnimationsActive()`；`BeginFontFrame` | **缺项**：桌面区分“登记表覆盖的修正”和“未覆盖的修正” | 改为 `pipeline.ObserveFont(spec.FontAnimationsActive(), spec.UncoveredFontAnimationsActive())`，与桌面 `11126–11134` 同一接口 |
| `3402–3412` | `ResolveMainBarBatch` → `ApplyMainBarButtonTargets` → `ApplyMainBarBodyTargets` → 推进底板 | **已共享** | 保留 |
| `3413–3444` | 按钮、More、X、批次时间轴推进 | **已共享**（`PositionContentMore` 等） | 保留 |
| `3455` `BuildGeometry` | 待发布命中几何 | 预览特有 | 保留 |
| `3456–3482` | 悬停门禁、面板钩子推进 | 面板实现为预览特有，推进函数部分共享 | 保留；悬停改为 B 的对账（F-R4） |
| `3484–3492` | 主栏按钮悬停对账 | 与 B-R3 的 `appliedHover_` 同型的私有拷贝 | 改用 B 的对账对象 |
| `3494–3520` | `UpdateMainBarHoverHint` / `PositionMainBarHoverHint` | **已共享** | 保留；提示框作为跟踪器视觉键（同桌面 `HoverHint` 键：`Bar.RenderLoop.cpp:8824`） |
| `3522–3555` | 光照输入拼装 | **主栏规则复制**（§7 禁止） | F-R2 |
| `3560` | `AdvanceSurfaceLighting` | **已共享**（A） | 保留；返回值 → `MarkLighting` |
| （缺） | 登记表 `Prepare`、`Classify`、`BeginDamage…Accept` | **缺项** | F-R3 |
| `3562` | `SuspendForIdle` | 预览时钟 | 保留 |
| `Setting.ComponentEditor.cpp:543–562` | 自累出帧判定 + 整张重画 | **自写分类**（§7 判定第 1 条） | 删除，改用管线计划 |

有意差异（需要裁定的只有光照语义，见 F-Q1）：预览没有主按钮、没有停靠、没有折叠和换边，策略本身就不同（`settings-component-editor.md` §3.1），不需要裁定。悬停时机：桌面主栏由交互线程投递，预览在推进里对账；B 之后两者都在渲染侧对账，差异消失。

### F-R2 主光锚点与笔色光：能否以沙盒工具值共享？

- 证据（逐项对照）：

| 字段 | 桌面 `ResolveMainBarFrameLightingInput`（`Bar.Main.cpp:146–194`） | 预览（`Bar.ContentInstance.cpp:3522–3555`） |
| --- | --- | --- |
| 边缘光开关 | 全局 `BarUiEdgeLightingEnabled`；动态光 = 开关 && `BarUiDynamicEdgeLightingEnabled`；**关闭时提前返回，不读锚点和光标** | `inputs.edgeLighting/dynamicLighting`（来自 `cfg.EdgeLighting.*`，`Setting.ComponentEditor.cpp:415–416`）；不提前返回 |
| 初始强调色 | 笔色（荧光笔模式取荧光色） | 主题强调色；**只有绘制面板展开时**才改用沙盒笔色 |
| `usesAccentColor` | Pen 或 Shape 模式恒真 | 只在绘制面板展开时为真 |
| Shape 模式 | 强调色取 `brush1Color`，`takeOverAccentColor = true`，颜色源 SoftPen | 不处理（主题强调色） |
| 主光锚点选择 | 按模式选 Draw/Eraser/Geometry/Select/Pierce；不可用时回退主按钮 | 按 `s.mode` 选，default → Select；不回退 |
| 锚点 id 空间 | `BarBorderPrimaryAnchorEnum` | `BarButtonPresetEnum` |
| 锚点坐标 | `left + button.x`、`top + button.y + h/2`（`Bar.Main.cpp:125–133`） | `inhX + w/2`、`inhY + h/2`（按钮中心） |

  预览按钮用 `Inherit(CenterFromTopLeft, body)`（`3424`），桌面观察段也是同一种继承（`Bar.RenderLoop.cpp:8397–8398`、`2103`）。据此推断：桌面锚点的 y 在按钮下沿，预览在按钮中心，相差半个按钮高。这一点需要用读回确认。
- 核实结论：差异已核实（坐标一项是推断）。共享后预览的光影必然变化，F1“行为不变”不可能成立。
- 共享入口的确定写法（把现有函数拆成纯函数和适配器两层）：
  ```cpp
  // Bar.Main.cppm（与 ResolveMainBarFrameLightingInput 同处导出）
  struct MainBarLightingToolInput
  {
      int drawingMode = 0, penMode = 0;
      COLORREF brush1Color = 0, highlighterColor = 0;
      bool edgeLightingEnabled = false, dynamicEdgeLightingEnabled = false;
  };
  // 纯规则：工具值 + 惰性锚点读取（边缘光关闭时不调用 readAnchors，保持原有的读取顺序）
  UiFrameLightingInput ResolveMainBarFrameLightingInput(const MainBarLightingToolInput& tool,
      const std::function<BarUiMainLightingInput()>& readAnchors);
  // 既有签名改为薄适配：tool.edge = BarUiEdgeLightingEnabled，dynamic = edge && BarUiDynamicEdgeLightingEnabled，
  // readAnchors = owner->mainLightingInput
  UiFrameLightingInput ResolveMainBarFrameLightingInput(BarUISetClass* owner,
      int drawingMode, int penMode, COLORREF brush1Color, COLORREF highlighterColor);
  ```
  预览端：`tool = {mode, Pen(sandbox.pen), 沙盒软笔色, 沙盒荧光色, inputs.edgeLighting, inputs.edgeLighting && inputs.dynamicLighting}`。`readAnchors` 返回 `BarUiMainLightingInput`：`anchorAvailable[0] = false`（同白板：`Bar.Main.cpp:117–118`）；1–5 号锚点按 `s.main` 中 Select/Draw/Eraser/Geometry/Pierce 的按钮，用与桌面相同的坐标公式（主栏左上 + `button.x`，上沿 + `button.y + h/2`）；光标取 `inputs.pointer/pointerSerial`。
- 等价性风险：桌面调用点有 `Bar.RenderLoop.cpp:6320`、`7514` 以及测试里的 6 处（`Bar.EraserAttribute.Test.cpp:156、2117、2204、2300`，`Bar.GeometryAttribute.Test.cpp:670、775、929`）。适配层必须逐字段等价，并保持“开关关闭时不读锚点和光标快照”。门禁：golden 35 项、trace-dump 16 场景、`--ui3-attribute-dirty-test`。

### F-R3 预览局部重画需要的登记表

- 现象：预览没有 `DirtyRegionTracker`、`VisualDirtyRegistry`、`SurfaceFramePipeline`。
- 证据：
  - `BarContentInstance` 里检索 `VisualDirty|DirtyRegion|surface` 没有结果，只有 `AdvanceSurfaceLighting`。
  - 桌面登记函数都引用 `state.shapeMap/svgMap/visualFrameZoom`（`Bar.RenderLoop.cpp:1967–2059、1473` 起、`2092–2141`）；形状面板登记写在 `BarGeometryAttributePanel` 上（它**私有**继承 `GeometryAttributeVisuals`，`Bar.Main.cppm:623`）；预览形状面板继承的也是 `GeometryAttributeVisuals`（`Bar.ContentInstance.cpp:1427`）。
  - 橡皮登记只用 `parts_`（`Bar.EraserAttribute.cpp:723–745`），预览橡皮面板也有 `EraserVisualParts parts`（`1801`）。
  - 绘制面板：桌面按 `state.shapeMap` 键登记；预览用 `DrawAttributeParts{shapes, svgs, words, pngs}`，键是同一套枚举（`571–573`、`630`）。
- 核实：结构已核实；“抽出后两边采样序列可以保持完全一致”是推断。
- 确定写法（若 F-Q2 选推荐项）：
  1. `GeometryAttributeVisuals::RegisterVisuals(registry, context)`：把 `Bar.GeometryAttribute.cpp:1340` 的函数体原样移到基类（只用基类成员）。产品面板调用基类版本；预览形状面板直接调用。
  2. `RegisterEraserVisuals(EraserVisualParts&, registry, context)`：从 `Bar.EraserAttribute.cpp:723` 原样搬出。
  3. `RegisterDrawAttributeVisuals(DrawAttributeParts, …, registry, context)`：从 `Bar.RenderLoop.cpp:1473` 抽出，桌面传 `state` 中各 map 的视图，预览传自己的 `Parts()`。
  4. `RegisterMainContentVisuals(registry, MainContentVisualRefs{body, morePanel, moreDivider, closeHit, closeSvg, closePressScale}, context)` 和 `PrepareMainContentButtonVisuals(…)`：从 `1967–2059`、`2092–2141` 抽出。桌面的底栏映射参数经 `context.mappingState` 传入；主按钮、Logo、背景提示这几个桌面独有项留在桌面函数里。
  5. 预览侧采样上下文：`zoom = frame.scale`，`map` 为恒等（预览绘制坐标就是纹理像素；`body.UpInh` 已含 `overflowTop`，`3412`）。**各面板钩子绘制时是否另有变换（`Pixels(…, 1)` 传 1）要逐个核对**（推断），以纯度检查和逐像素用例确认。
  - 搬移方式按父设计 §5 的“两段式等价搬移”：先搬、桌面门禁全绿，再接预览。用 `SetBarVisualShadowTestHook`（`Bar.RenderLoop.cpp:2208`）记录桌面每帧的损伤矩形，比对搬移前后一致。

### F-R4 悬停/按压改为“只写状态 + B 的对账对象”

- 线程：设置页渲染线程。注释 `Setting.ComponentEditor.cpp:440–442` 写明 ImGui 帧在渲染线程，`PreviewPressInput` 在同一个 `Draw` 里调用 `instance.Press/SetClosePressed/ReleasePress`（`Setting.ComponentEditor.h:87–188`）。**同一线程，不需要同步**。已核实。
- B 的范围：B-R2/B-R3 列出的 7 处新模式里**不含预览**（父审计 §3-6 把预览单列给 F）。所以 F 用 B 定稿的对象改以下各处：

| 现位置 | 现写法 | 改为 |
| --- | --- | --- |
| `3484–3492` | `s.hovered != hovered` → `Start/Stop` | 推进里写 `hoverState = 命中按钮身份`，对账对象 `Reconcile(hoverState, pressedState, parts)` |
| `Press 2885–2911` | 直接 `StopButtonHoverVisual(…, true, true)` + `SetButtonPressedVisual(true)` + `RetargetPressScale` | 只写 `s.pressed` 身份（和面板按压序号），返回值语义不变（供 `PreviewPressInput` 判断）；视觉在下一次 `Advance` 由对账对象完成（含 `preserveVisual = true` 续接，对应 `settings-component-editor.md` §3.2） |
| `SetClosePressed 2912–2919` | 直接 `RetargetPressScale(s.press, …)` | 只写 `moreClosePress`；推进里由对账对象或固定按钮按压缩放派生 |
| `ReleasePress 2920–2934` | 直接 `SetButtonPressedVisual(false)` | 只清状态 |
| `PreviewDrawPanel::UpdateHover 980–1007` + `1189–1199` | 面板内 `Start/Stop` + `UpdateButtonHoverVisual` | 用 B 为桌面绘制属性面板定下的同一种写法（二者是同型控件，`DrawAttributeFeedback`） |

- 时序：现在 `Press` 当帧立即改视觉，然后才 `Advance`；改后在同一帧的 `Advance` 里对账。`ComponentEditor` 在 `Begin`（`510`）之后、`Advance`（`543`）之前，所以**同一帧生效**。已按调用顺序核实。
- `Bar.Interaction.cpp:9059–9077` 的预览分支（交互线程直接 `SetButtonPressed`）在生产中不可达（推断）。F 开工时确认后删除，或由 B 一并删除，不迁入对账。

### F-R5 `TexturePresenter` 局部更新

- 证据：
  - 纹理 `D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE`，用 `CreateBitmapFromDxgiSurface` 建成 `D2D1_BITMAP_OPTIONS_TARGET` 位图（`Setting.ComponentEditor.cpp:52–74`），**跨帧保留内容**；只在尺寸或设备变化时重建（`Ensure 52`、`Device 166–189`）。
  - D2D 和 D3D 用同一个设备纪元（`epoch.d2dDevice/d3dDevice`）。ImGui 在同一个 D3D11 即时上下文里贴图，与下一帧的 D2D 写入按提交顺序串行。
  - `FrameTarget` 的外部上下文默认启用脏区裁剪（`UI3.Host.cppm:52、89`；`UI3.Host.cpp:191–201`）。
- 核实：保留内容和外部裁剪已核实；GPU 顺序依据同一个即时上下文推断。
- 确定写法：
  ```cpp
  // PreviewSink（Bar.Main.cppm:991）增加损伤参数；整块时 damage = block
  HRESULT Paint(ID2D1DeviceContext* dc, ID2D1Bitmap1* bitmap, std::uint64_t generation,
      const RECT& block, const RECT& damage, const std::function<HRESULT()>& paint, bool& discardPending);
  // 实现：Attach → SetTarget → BeginDraw → PushAxisAlignedClip(damage, ALIASED) → Clear(透明) → PopAxisAlignedClip
  //      → FrameTransaction(target_, damage)（外部裁剪推入同一区域）→ paint → Submit → EndDraw
  ```
  - 清空区域是**损伤 ∩ 纹理**，不和 `frame.bounds` 求交：成员退出 extent 时旧像素必须在当时就清掉，否则 extent 以后变大时会露出残影。
  - 纹理重建（`Ensure` 真的重建或 `Device` 重置）→ 宿主报告根布局替换：`BeginDamage(…, rootReplaced = true)`，或 `RequireFull()`。所以 `Texture::Ensure` 需要返回“是否新建”。
  - 失败（`EndDraw` 失败或 `D2DERR_RECREATE_TARGET`）→ `Retain()` + `CompleteAttempt(失败)`；成功 → `CompleteAttempt(成功)` 再 `Accept(revision)`（A §7.1）。
  - `caps.keepAlivePixel = false`。
- 结论：可行，**不需要裁定**。

### F-R6 设置宿主的出帧门控改走管线

- 现象：`Setting.ComponentEditor.cpp:545` 的自累条件就是 §7 判定的第 1 条。
- 确定写法：把门控搬进 `BarContentInstance`，使 `Bar.Host.Test` 能走生产路径做测试。新增：
  ```cpp
  struct PreviewPlan { bool raster = false; RECT damage{}; std::uint64_t revision = 0; DebugFrameRect debugFrame{}; };
  PreviewPlan BarContentInstance::Plan(bool structuralChange, bool textureReplaced); // Classify→BeginDamage→观察→Resolve*
  void BarContentInstance::Complete(const PreviewPlan&, bool succeeded);            // CompleteAttempt + Accept/Retain + 原 ConfirmFrame
  ```
  `ComponentEditor` 改为：
  ```cpp
  auto frame = e.instance.Advance(in);
  const auto plan = e.instance.Plan(!e.style || *e.style != style, textureReplaced);
  if (plan.raster) { const bool ok = SUCCEEDED(e.Render(e.preview, …, plan.damage, …)); e.instance.Complete(plan, ok); … }
  else e.instance.Complete(plan, true);   // 空计划：发布几何、确认登记表候选
  ```
- 映射：
  - `style` 变化（尺寸、`overflowTop`、主题、动画开关和速率、语言、字体策略）→ `structuralChange` → `RequireFull()`；
  - `frame.active` 和面板推进 → `advanced = frame.active || attempt.HasDamage()`（同桌面“登记表发现的变化本身就是需求”，`Bar.RenderLoop.cpp:6290–6296`）；
  - `pointerChanged` → 不再单独作为需求，由光照（`MarkLighting`）和悬停对账得出；
  - `e.visible.active` → 由管线末帧闩锁负责；
  - `due`（提示和轮播期限）→ 到期那一帧 `Advance` 改变状态，登记表或提示键给出损伤；
  - 首帧 → 跟踪器未初始化时整块；
  - `e.dirty` → **不再参与光栅判定**，只保留它在取消和重试时的输入语义；失败重试由 `Retain` 负责。
- 唤醒：`789` 改为 `decision.ShouldPresent() || frame.active || frame.hintDeadline || frame.panelDeadline || dragging || trashAmount > 0`。A 没有 `NextDue`，期限唤醒仍是宿主职责，§7 允许。
- 空计划也要发布几何：现在 `ConfirmFrame` 要求 `id == drawn`（`3740`）。空计划时 `Complete(plan, true)` 内部按“已呈现”发布 `pending`，否则只改命中、不改像素的帧（如隐藏占位项）会让命中落后（推断）。

### F-R7 调试框

- 父任务验收：六个表面的红/绿框与桌面一致。预览现在不画（`Draw 3565–3618` 中没有调试框）。
- 确定写法：`Plan` 中按 §7.1 调用 `ResolveDebugPresent`（`debugEnabled = BarUiDebugModeEnabled`，预览没有调试文字，`currentTextBounds = {}`）；`Draw` 末尾用 UI3 的 `StrokeDebugFrames`（`UI3.DirtyRegion.cppm:398`）画 `plan.debugFrame`；受理时 `SurfaceOverlayCommit{debugEnabled, {}, frameBounds, windowBounds}`。纹理会保留旧框，由管线把上一帧框并进提交范围来擦除（`UI3.SurfaceFrame.cppm:564–595`）。

### F-R8 `settings-component-editor.md` §3.1 合同如何保持

| 合同 | 迁入后 |
| --- | --- |
| 相机只增不减、`ResetCamera`、尺寸档重算 | 仍在 `Advance` 推进段（`3320–3361`），只作为输入；不受管线影响 |
| 越界绘制：纹理高 `overflowTop + height`，整块贴出 `{0,0,width,bounds.bottom}` | 贴图方式不变（`Setting.ComponentEditor.cpp:573`）；局部更新只改纹理内容；清空不和 extent 求交（F-R5） |
| 拖放幽灵、跟随提示 | 仍画进 overlay 纹理（`Setting.ComponentEditor.cpp:711–716`；拖动提示 `774`），不进管线，每帧整画（拖动中本来就每帧唤醒）。它与预览共用 `FrameTarget` 和 `spec`，`DrawGhost` 会临时改 `SetFrameZoom`，结束时恢复（`3681`、`3703`）。管线状态不在 `FrameTarget` 上，不受影响（推断） |
| 沙盒隔离、`actionsLive = false` | 不变 |
| 几何只在确认后发布 | `Complete(plan, ok)` 继承 `ConfirmFrame` 的语义，并补上空计划的发布（F-R6） |
| 面板横向限位 | 不变（推进输入） |
| §7 已知后续“静止页面收到等价重绘请求会重新提交一帧” | 迁入后静止帧 `plan.raster == false`，纹理不重画；设置页自身是否提交帧不在本任务范围 |

## 4 需要用户裁定的事项

### F-Q1 预览的主光锚点与笔色光：采用桌面规则，还是保留现在的观感？

- 背景：§7 规定主光锚点和笔色光规则只能有主栏共享入口一份，宿主只提供沙盒工具值。但预览现在的规则与桌面有 5 处语义差异（F-R2 表格），共享后预览的光影会变：
  - Pen 模式下，绘制面板收起时主栏描边也是笔色光；
  - Shape 模式用沙盒软笔色；
  - 主光锚点按桌面公式（推断会落在按钮下沿而不是中心）；
  - 锚点不可用时回退规则改为桌面规则。
- 选项：
  1. **采用桌面规则**，以沙盒工具值为输入。预览观感更接近真实主栏，F1 不再写“行为不变”，改为“光影与真实主栏一致”。现有 `preview.*` 用例多数关闭边缘光，基准基本不受影响；`preview.edge-off` 照常通过。
  2. 保留预览现有观感：给共享函数加“预览模式”参数。这相当于把预览规则写进共享函数，形成两套规则，违反 §7。
  3. 预览不显示主光和笔色光，只保留点光。这会改变观感，而且仍要决定点光规则，不推荐。
- 推荐：**选项 1**。理由：它符合 §7 和 F-R2 的原意（“以沙盒工具值为输入”）；预览本来就是为了展示真实主栏的样子。

### F-Q2 预览局部重画所需的登记：抽出桌面登记作共享入口（会改桌面代码），还是预览暂不做局部？

- 背景：没有登记就没有局部损伤。桌面登记写在桌面专用状态上（F-R3）。
- 选项：
  1. **抽成以部件为参数的共享入口**：主栏组、More、关闭键、主栏/More 按钮、绘制面板、形状面板、橡皮面板。等价搬移，桌面门禁加损伤比对。代价：改动桌面登记代码（R5 风险由门禁守护），F 的工作量明显变大。
  2. 预览的呈现声明“只支持整块”，只迁需求分类（静止不出帧）、光照和交互对账。代价：违反 F-R4 和父任务“预览局部 = 整块”的验收。
  3. 预览自写一套登记。违反 §7，不推荐。
- 推荐：**选项 1**，并把它拆成 F 的第一步（F1a：桌面登记等价抽取，单独门禁和复审），再接预览。理由：这是唯一同时满足 §7 和 F-R4 的选项，抽取后组件页预览和以后的插件都能直接复用。

## 5 对 F 的 prd / design / implement 的修订建议（只写建议，不改原文件）

1. prd F-R1：行号更新（`Advance 3246–3564`、`Draw 3565`、`ConfirmFrame 3737`）；注明光照阶段 A 已改为 `AdvanceSurfaceLighting`（`3560`），剩下的复制是 `3522–3555`。
2. prd F-R2：“行为不变”改为按 F-Q1 的裁定写。共享入口签名见 F-R2（纯规则 + 惰性锚点读取，旧签名保留为适配层）。
3. prd F-R3：补全悬停和按压的改动点：`3484–3492`、`Press/SetClosePressed/ReleasePress 2885–2934`、`PreviewDrawPanel 980–1007/1189–1199`。注明 B 的范围不含预览，由 F 用 B 的对象完成。
4. prd F-R4：明确 `TexturePresenter` 可行（RT 保留内容），写法是 `PreviewSink::Paint` 增加损伤参数；纹理重建算根布局替换；空计划也要发布几何。
5. prd 新增 F-R6：调试框（父任务验收要求）。
6. design §1：“按管线的 `NextDue`”改为“按 `decision.ShouldPresent()` 和计划光栅；期限唤醒仍由宿主（`789`）负责”。门控搬进 `BarContentInstance::Plan/Complete`，使离屏用例走生产路径。
7. design §1：加入 F-Q2 的登记抽取方案（若裁定选 1）。
8. implement：在 F1 前插入 F1a“桌面登记等价抽取”，门禁为 golden、trace-dump、`--ui3-attribute-dirty-test`、桌面损伤比对；F2 注明同一线程、同一帧生效；F3 加调试框。
9. implement 门禁一行改为实际参数（见 §6）。

## 6 测试与门禁清单

### 现有门禁（以 `Inkeys/IdtMain.cpp` 为准）

| 参数 | 位置 | 说明 |
| --- | --- | --- |
| `--ui3-host-offscreen-test` | `IdtMain.cpp:2248–2253` → `RunUi3HostOffscreenTest`（`Bar.Host.Test.cpp:4972`，日志 `Build/ui3-host`） | 含 `preview.match.*`（`674–725`）、`preview.match.panel.eraser.*`（`816–1019`）、`preview.geometry.editor-preview.*`（`1096–1130`）、`preview.edge-off`（`2683`）、`PreviewPressInput` 夹具（`1426`、`1716`、`2081`、`2366`、`2465`、`2757`、`3056`、`3284`、`3492`）、`surface.minimal-host`（`4176`） |
| `--ui3-attribute-dirty-test` | `IdtMain.cpp:2255–2260` | F1a 搬移登记时守护桌面 |
| `--ui3-golden-dump <dir>`、`--ui3-trace-dump <dir>` | `IdtMain.cpp:2233–2246` | 桌面像素和帧间轨迹基准（规范 §5） |
| 组件页相关的生产测试 | `Setting::TestPanelLayoutWatcher`（`Setting.ComponentEditor.cpp:248`，由 `Bar.Host.Test` 调用）；`--setting-texture-recovery-test`（`IdtMain.cpp:1968`）；`--setting-font-lifecycle-test`（`2392`） | `IdtMain` 里**没有**专门的“组件页编辑器自检”参数；组件页的覆盖都在 `--ui3-host-offscreen-test` 和 headless 里 |
| headless `--no-window` | `drag_session_tests.cpp`（含 `Setting.ComponentEditor.h`）、`setting_design_tests.cpp`、`setting_home_warp_tests.cpp::CheckPreviewBlend` | headless 已编进 `UI3.SurfaceFrame/DirtyRegion/VisualDirty/DragSession`（`InkeysHeadlessTests.vcxproj:123–139`），**没有**编进 `Bar.ContentInstance`、Renderer、Lighting、Button。可以写的单测：`PreviewPressInput` 改为“只写状态”后，用假实例验证 `Begin/Update/Release/Cancel` 的状态序列（沿用 `drag_session_tests.cpp` 的写法） |

### 新增用例（`Bar.Host.Test.cpp`，走 `BarContentInstance::Plan/Complete` 生产接口）

- `preview.surface.partial-matches-full.<large|compact>`：两个相同输入的预览实例，一个按计划局部绘制（`PreviewSink::Paint` 带损伤），一个每帧整块，逐帧读回比较（`ReadBitmap/Difference`，同 `CheckMinimalUi3Surface`）。脚本场景：主栏按钮悬停进入/离开；按压和抬起（续接）；More 开合；绘制、形状、橡皮面板开合；面板项悬停和按压；抓起、移动、放下（幽灵不在比对范围）；指针扫过主栏（点光，开边缘光）；提示 500 ms 出现（小尺寸）；相机变化（添加按钮）。
- `preview.surface.idle-no-raster`：静止 60 帧，`plan.raster == false` 的次数 = 60；只有指针在预览外移动时同样为 0 光栅。
- `preview.surface.texture-replaced-full`：改变 `in.width` 后第一帧整块。
- `preview.surface.debug-frames`：调试开启后有红框，末帧变绿，关闭后旧框被擦除（读回检查框像素）。
- `preview.lighting.shared-rule`（F-Q1 选 1 时）：对每个沙盒模式和笔型，预览光照状态机得到的输入等于共享纯函数以同样工具值算出的结果（逐字段比较 `UiFrameLightingInput`）。
- 桌面守护（F1a）：搬移前后，在固定场景用 `SetBarVisualShadowTestHook` 记录每帧损伤矩形，结果逐帧相等；`--ui3-attribute-dirty-test` 通过。

### 变异（2 项，锚点）

1. 预览恢复自写主光锚点和笔色光：把 `Advance` 光照段（现 `3522–3555`，迁入后是调用共享函数处）换回本地拼装。`preview.lighting.shared-rule` 应失败。
2. 恢复 `frame.active` 自累整块：在 `BarContentInstance::Plan` 的光栅条件里加回 `|| frame.active`，并按整块绘制（锚点是新 `Plan` 函数的光栅判定，原 `Setting.ComponentEditor.cpp:545`）。`preview.surface.idle-no-raster`（悬停或光照只局部的面积断言）应失败。

### 检索验收

`Setting.ComponentEditor.cpp` 中没有 `frame.active ||` 之类的光栅判定；`Bar.ContentInstance.cpp` 中没有 `UiFrameLightingInput lights;` 的本地拼装，没有 `Start/StopButtonHoverVisual` 的自写对账，也没有 `Press` 里的直接视觉调用。

## 复核更正（2026-12-07）

本文已经 Codex 与 Claude 对抗式两路复核。统一合同、更正与待裁定事项以父任务 `12-06-ui3-hosted-surface-parity/research/prestart-review.md` 为准（本文对应 §5 中“f0”一条）；与之冲突处以该文件为准。
