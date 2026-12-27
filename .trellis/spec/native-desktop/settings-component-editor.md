# 设置组件页：主栏编辑器合同

> 来源任务：`11-20-settings-bar-component-editor`（C1 布局模型见 [configuration-i18n-and-assets.md](configuration-i18n-and-assets.md)「UI3 Bar 分区布局配置合同」；本文覆盖 C2 预览实例、C3 拖放与设置宿主、C4 组件库页面、C5 共享编排与交互）。

## 1. Scope / Trigger

修改设置 → 组件页、`Inkeys.UI.Bar:MainContent`（共享内容编排）、`Inkeys.UI.Bar:ContentInstance`（预览实例与共用绘制）、`Inkeys.UI.UI3.DragSession`、`Setting.ComponentEditor.*`、预览的 ImGui DX11 预乘合成与页面动效，或真实主栏的相应编排、推进、绘制调用时适用。

## 2. Signatures

- `Inkeys::UI::Bar::BarContentInstance`：`SetLayout(model, revision)`、`Lift(Position, revision)`、`Place(accepted, originalGap, revision)`、`PlaceSwap(accepted, target, revision)`、`CancelLift()`、`SetMoreExpanded(bool)`、`Suspend()`、`Advance(PreviewInputs) -> PreviewFrame`、`Draw(FrameTarget&, frame)`、`Plan(structuralChange, textureReplaced) -> PreviewPlan`、`Complete(plan, succeeded)`、`NeedsPresent()`、`Geometry()`、`HitTest(point, includeDragOnly)`、`InsertionGaps(point)`、`NearestGaps(point, segment)`、`DrawGhost(target, source, point, hint, dangerOutline)`、`DrawFollowingHint(...)`。
- 预览输入接口：`Press(hit)`、`SetClosePressed(bool)`、`ReleasePress()`、`Activate(hit)`、`ShouldDismissPanelOnPress(overPreview, point)`、`CollapseMore()`（离页收起 More，开合进度直接落到收起终点）。【2026-12-15】`ShouldDismissMoreOnPress` 已删除。
- 属性面板接口：`SetPanelLayout(values, revision)`、`OpenPanel()` / `ClosePanel()`、`SetPanelHooks(panel, hooks)`、`LiftPanelItem(ref, revision)`、`PlacePanelItem(accepted, target, swap, revision)`、`PanelGaps(point)`、`DrawGhost(target, PanelItemRef, point, hint)`。
- `PreviewHitKind::PanelItem` 携带 `PanelItemRef { list, index }`，其中 `index` 是未移除抓起项及隐藏项的模型下标。`PanelSurface` 表示面板底板，吞留白点击。`PanelControl` 表示不可排序的沙盒控件。`HitTest(point, includeDragOnly = false)` 只在起拖候选和面板落点查询中启用占位项的拖放命中。
- 编排与绘制接口见 §3.1，分别定义于 `Bar.MainContent.cppm`、`Bar.ContentInstance.cppm`，按钮推进使用 `Bar::AdvanceButtonVisual`。
- `Inkeys::UI::UI3::DragSession`：`Press / BeginDragging / Move / Release / Cancel`，`Phase / Payload / Point / Origin / PointerId / Kind`；`ReleaseResult { None, Click, Drop }`。
- `Inkeys::UI::Setting::ComponentEditor`：`Draw(ImGuiWindow* scrollWindow, void(*queueWrite)(), float pageOpacity, bool inputBlocked)`、`BeginLibraryDrag(componentId, screenPoint, touch)`、`DragActive()`、`PreviewPressInput<Instance, Hit>`、纯函数 `ResolveDrop(model, source, catalog, trash, outsidePreview, more, gaps) -> DropTarget`；拖动帧入口 `ResolveDragFrameDrop` 同时处理落点与 More 停留，`TrashBounds(preview, bodyBottom, width, height)` 求胶囊几何。
- ImGui DX11：`ImGui_ImplDX11_PremultipliedBegin / End` 特殊回调值（-18 / -19）。`FinishPreviewBlock(block, list, first, end, pageOpacity)` 结束入场块，并调整 `[first, end)` 的预乘图片顶点色。
- 设置控件：`Design::TabStrip`、`Design::ComponentCard(id, spec, size, bool* dragStarted, bool holdForTouch, bool* holding)`、`Design::DragSourceOverlay(id, min, max, skip, bool holdForTouch, bool* holding)`、`Design::DragSourceTouchHoldSeconds`（0.45 s）。

## 3. Contracts

### 3.1 真实主栏与预览的边界（C2、C5）

- `Inkeys.UI.Bar:MainContent` 共享按钮投影、内容样式、批次、目标写入及悬停提示。真实主栏在原帧阶段调用共享函数，仍负责窗口、主按钮、停靠、换边、属性面板、有限观察器、脏区与命中发布。共享层的输入由宿主提供，主题读取边界与实栏回归门禁见 [rendering-and-ui.md](rendering-and-ui.md#主栏按钮统一状态派生合同)。
- 【2026-12-01 合并】`MainBarPresentationInput` 末尾有两个带默认值的输入：`laserVisible = false` 与 `freezeSupported = true`。真实主栏传 `Bar::LaserVisible()` 与 `Freeze::IsSupported()`：只有激光轨迹也算有可见内容（选择态不折叠、Clean 不禁用，但清空命令仍只看墨迹）；放大 API 不受支持时 Freeze 只置 `Disable`，可见性与 A2 布局仍由 `freezeAvailable` 决定。规则在共享函数内按 `hasContent || laserVisible` 计算，与 Draw3 的 `DrawpadHasVisibleContent` 同口径，但组件模块不引用 Draw3 头文件。预览与离屏测试省略这两项，取默认值。
- 预览每帧使用 `ReadBarLayout()` 发布模型的 `sizeMode`。推进顺序如下。
  1. `Project` 中在样式变化时调用 `ResolveSelectStyle`、`ResolveDrawStyle`、`ResolveEraserStyle`、`ResolveGeometryStyle`、`ResolveWhiteboardStyle`、`ResolvePierceStyle`，再由 `ResolveMainBarPresentation` 投影尺寸、隐藏与状态。共享 `ResolveBarButtonListLayout` 计算布局，宿主用目标包络更新相机。
  2. `ResolveMainBarBatch` → `ApplyMainBarButtonTargets`（含 `AnchorHiddenBarButton`，预览也用它为抓起项补锚点）→ `ApplyMainBarBodyTargets`（`mainButtonWidth = std::nullopt`，居中）→ 推进底板及本体的 `Bar::AdvanceButtonVisual`。底板与按钮沿用同一批次相位。
  3. More 用共享网格计算目标，以 UI3 动画值推进现存项的局部槽位、加入项的透明度、底板宽高和组分隔线。先计算本帧布局，再合成 More 开合进度与透明度，最后推进按钮、X 形状及 `AdvanceSvgVisual`。关闭动画时先同步进度和透明度。随后推进批次时间轴，更新几何与 `UpdateMainBarHoverHint`，提示显示时调用 `PositionMainBarHoverHint`。绘制共用 `DrawContentBody`、`DrawContentMore`、`DrawContentHint`。
- 预览按钮为独立克隆（`state = &localState`、`clickFunc` 为空），自持布局、动画时钟、`UIRendering`、字号与格式缓存、光照及输入。沙盒默认 `IdtPen`／软笔，无画布、白板或放映会话。预览独占工具模式、More、属性面板开合及面板部件。笔型、颜色、粗细、形状页签/分类、橡皮尺寸/自动/手掌点击只改变沙盒。笔型切换后按笔族选粗细列表。【2026-12-01】预览面板只保留选择类点击：绘制面板的调色盘入口（Custom）可选中，选中时以主题强调色作为自定义色显示，不展开颜色选择；小三角（Adjust）只可拖动排序、点击无动作（无粗细滑条）；笔型展开箭头、批注/溢出帮助不响应（只作面板底板）。【2026-12-15】预览不再显示笔型展开入口（三角与分割线）：宿主写 `DrawAttributeTargets::penTypeExtension = false`，共享 `SubmitDrawAttributeTargets` 据此把扩展进度目标置 0，笔型文字按无入口排布，抓起笔型时也不会在原位残留；实栏取默认 `true`，不变。形状面板输入 `GeometryAttributeVisualInput::editorPreview = true`：不显示参数行与样式行，分类区高度与宽度取三个页签中最大的网格，切页时面板尺寸不变，只保留分类、页签与关闭按钮命中。橡皮面板不提供灵敏度菜单，自动粗细的小箭头并入自动粗细按钮的抓起/点击区。预览橡皮光标按出厂默认值初始化，清空在沙盒内为空操作。预览不派发真实画布或主栏动作，不固定形状，不读取实时笔宽/颜色/图形/橡皮偏好，不调用 `GetStateModeSnapshot()`。克隆后的 `ApplyStyle` 首帧直接初始化文字和图标。状态真正变化才用 `TransitionContent` 做淡出淡入。
- 【2026-12-02 第3步 S5b】预览是主栏实例模型里的一个实例：`BarContentInstance` 内部持有一个预览策略的 `BarUISetClass`（`BarInstancePolicy::Preview()`：显示主按钮、自由布局、不可拖动、不可停靠、按页面裁剪、`actionsLive = false`），与桌面实例、白板实例共用同一套内容与面板代码。按钮目录、绘制器、帧目标、光照、More 与属性面板开合归该实例；拖放编辑、沙盒工具值与相机仍由组件页维护。提交端是 `PreviewSink`（`ExternalContextSink` 的派生，负责设置纹理的绘制批次）。
  - `actionsLive = false` 时 `CanExecuteInputAction` 恒为假：预览里的任何动作都不调用产品函数、不操作真实画布。这是实例策略的保证，不依赖某个按钮的 `clickFunc` 是否为空。
  - 预览实例的运行状态（按压、展开、面板、停靠、交互协程与邮箱）与桌面实例互不影响；UI3 主内容输入按 `MainContentKey` 分开注册，见 [ui3-layers.md](ui3-layers.md)。
  - 生存期：实例随组件页的预览状态对象存在，离开页面时沿用原有的暂停行为，不销毁。
- 【2026-12-08 任务 12-06 F】预览是 UI3 表面帧管线上的一个表面（[ui3-layers.md](ui3-layers.md) §7、§7.1），规则不在预览或设置宿主里另写。
  - 实例持有跟踪器、需求决策与管线（能力取默认：无保活像素，调试框由本表面按管线给出的范围用 `StrokeDebugFrames` 描边），成员登记表用与实栏同一套共享入口登记：`RegisterMainContentVisuals`/`PrepareMainContentButtonVisuals`（主栏底、More、关闭键、主栏与 More 按钮）、`RegisterDrawAttributeVisuals`（绘制面板，不含取色器）、`GeometryAttributeVisuals::RegisterVisuals`（带按下项与拖放状态）、`RegisterEraserVisuals`（带抓起项）。采样缩放取本帧预览缩放，映射为恒等（纹理像素）。悬停提示是视觉键，包络用 `ResolveMainBarHoverHintBounds`（与桌面共用）。
  - `Advance` 只推进并报事实（字号 `ObserveFont`、光照变化 `MarkLighting`、提示键）；`Plan` 做登记表准备 → `Classify` → `BeginDamage` → 观察（主光/点光影响圆、提示）→ `ResolveBusiness`/`ResolvePresent`/`ResolveDebugPresent`；`Complete` 成功先 `CompleteAttempt` 再 `Accept` 并发布命中几何，失败 `Reject`。样式变化（`Editor::Style`）与纹理新建（`Texture::Ensure` 报告）由宿主在开帧前作为结构变化报告，整块。
  - 光照用主栏共享入口 `ResolveMainBarFrameLightingInput`（以沙盒工具值，含激光映射与 Shape 取色）与 `ResolveMainBarToolLightAnchors`；悬停/按压只写请求，推进开头用 UI3 对账对象施加（见 §3.2 与 ui3-layers §7.2）。
  - 设置宿主不再自累 `dirty || frame.active || ...` 决定重画：每帧 `Advance` 后调用 `Editor::Present`（`Ensure` → `Plan` → 有光栅才 `PreviewSink::Paint(…, damage, …)` → `Complete`），静止帧不光栅、纹理保留已确认像素。`PreviewSink::Paint` 只在损伤区裁剪清空再以 `FrameTransaction(damage)` 绘制，清空区不与 extent 求交；整块贴图方式不变。唤醒仍归宿主（输入、拖动、垃圾桶、`frame.active`、提示与轮播期限），另加 `NeedsPresent()`。拖放幽灵与跟随提示仍画进 overlay 纹理，不进管线。
- 沙盒的外部只读输入限于以下入口。
  - 设置宿主读取 `ReadBarLayout()`、`ReadPanelLayout()` 与组件目录，跟随已应用的 `sizeMode`，没有预览内换档。【2026-12-01】预览面板固定向上展开，不再读取实栏面板方向（`PreviewInputs::panelBelow` 已删除）。设置宿主把固定底边到正文窗口 `ClipRect` 上沿的距离写入 `PreviewInputs::bottomAnchoredHeight`。该值至少等于 `height`，供帧管线和纹理分配共同使用。
  - 设置宿主调用 `ReadPenWidthContext()` 写入 `PreviewInputs::drawPenContext`，供共享粗细解析做设备、DPI 和像素尺寸换算。它不传笔型、来源、档位或当前笔宽。
  - 显示环境共用主题/透明度、动画开关/速率、图标方向、光影和字号显示设置、选择/穿透模式配置、国际化/字体及渲染设备与资源。设置宿主当前沿用 `whiteboardEnabled`、`freezeAvailable`、`settingsVisible` 的默认 `true`。实栏运行实例、`BarAtomic`、窗口、光照、脏区与命中仍由各自 owner 持有。
- `PreviewPanelHooks` 接入各面板的包络、视觉推进、绘制、按压/抬起、沙盒激活、抓起/放回/取消和幽灵。回调不可重入，仅捕获预览实例自持的状态，参数引用限当次调用。实例先清按压再调用 `release`，回调触发的关闭要等返回后。关闭后仍推进并绘制退场视觉。暂停、目标丢失或设备换代均通过可重复调用的 `discardDeviceCaches` 退役面板本地设备缓存。
- 预览主列表与实栏 `buttonList` 同序：A1（大尺寸 Redo 在 Recall 前；小尺寸按独立 Redo 条目的配置位置）→ 交界线 → B1 → More 入口 → 交界线 → A2（Pierce 在 Freeze 前）。大尺寸预览将 Redo 作为 Recall 的伴随项；小尺寸 Redo 是可在 A1 内独立排序的固定项，拥有单独的编辑槽；Redo 与 Recall 的槽位直接按配置顺序排布。More 面板另有同序列表。用户配置中不可见的条目留在模型；已入运行列表后因投影而隐藏的实例留在列表和批次快照，按锚点收拢淡出；抓起项（及大尺寸撤回的 Redo、定格的穿透等伴随项）直接移出运行列表，其余按钮靠布局动画补位；本体退场项先画，命中与缝隙只使用可见项。布局替换时 `Rebuild` 沿实栏 `Load` 的身份规则：单例按 ID 复用，可重复 ID 在同段仅有一份时可换位复用，多份须数量、位置和可见性逐项相同才整组复用。`Place`/`PlaceSwap`/`CancelLift` 放回抓起项时用 `Fresh(id)` 换新克隆（单例同步替换 `singletons[id]`，伴随项一并换新），在目标位置像组件库新增项一样播放加入动画；`PlaceSwap` 直接交换 `entries` 两项，对方沿用原实例靠布局动画移动（2026-12-01 起组件页不再产生互换，接口保留）。
- 【2026-12-01】三个属性面板的列表语义与主栏预览一致：抓起项离开列表，布局用把抓起项移到本列表末尾（隐藏）的顺序副本求出，其余项收拢；命中与插入线仍报告抓起前的模型下标（收拢位置 j 越过抓起项时换回 j+1）。放下或取消时，放下项直接落在新槽（或原槽）：绘制面板把该项形状（粗细档连同数字）的位置与尺寸直接设到新目标，并从零缩放加入；形状面板把按钮几何直接设到新目标，并与绘制、橡皮面板一样从零缩放加入（【2026-12-15 第三轮】推进前把该项按压倍率 `SetDirect(0)`，同帧 `RetargetButtonInteractionVisual` 按非按下态设回 1；原淡入通道 `returning/returnOpacity` 已删除。加入帧必须推进：预览每次闲置推进后 `SuspendForIdle`，其后首个 `Tick` 返回 0，倍率会停在 0，而 `ButtonDrawTransform` 把 ≤0 的倍率按 1 画，放下项会先以原尺寸闪一帧；因此 `PlacePanelItem` 与 `CancelLift`（面板抓起）对预览时钟 `Rebase(inputs.time)`，并记 `panelJoinPending`（下一次 `Tick` 清除）；`Suspend()` 在取消抓起之后、仅当没有待加入项时才 `SuspendForIdle`（覆盖离页中途取消与同页重建设备时宿主先 `Cancel` 再 `Suspend` 的路径）。位置的实现为向共享 `GeometryAttributeVisuals::AdvanceVisuals` 传 `joining`，该项的位置值 `categoryX_/categoryY_`（页签为 `categoryTabSlots_`）走与“新分类落位”同一 `SetDirect` 分支；按钮几何每帧由位置值经 `Place` 重写，直接改按钮几何无效，旧实现因此从末尾隐藏槽滑入；实栏不传该参数）；橡皮面板把换序起点里该项的几何换成目标槽，按钮类项从零缩放加入。其余项照常靠布局/换序动画让位，放下项不从旧位置移过去。
- 相机按目标栏高和含阴影的目标宽高包络取等比适配，独立于实栏 `configZoom` 与任务栏基准。`IconOrder` 2/3 按固定方向，其余左到右。主栏上方常驻一行 More 的回弹峰值预留（含锚点间隔与阴影）；More 达到两行及以上时随目标网格向下扩展，下方约留一行（垃圾桶位置）。相机目标和 More 网格经 UI3 动画推进。目标包络决定相机终点。可见块、主栏位置和可见缩放按同一帧的网格、相机值计算。`frame.extent.height <= inputs.height`。
- 【2026-12-01 第二轮】相机固定：缩放只由“内容宽度上限”决定，即主栏目标宽、More 包络与三个面板“向上、展开目标、主栏目标位置”的静态包络（`PreviewPanelLayoutContext::target`，含回弹峰值与阴影，与是否展开无关）的最大值；上方预留取 More 预留与面板越界补足的最大值。主栏模型实际变更后按新布局重算宽度与上方预留，沿用当前相机值过渡。删除按钮腾出空间后，预览可在同页恢复倍率。临时抓起保留当前模型的包络；尺寸档变化时重算，进入页面时由 `ResetCamera()` 直接落定。面板、More 和子浮层的开合与面板内换序沿用静态包络；选中橡皮不再为面板预留下方空间。静态包络统一由 UI3 `UiPanelEnvelope`／`UiSurfaceEnvelope` 计算（2026-12-05）：图形／橡皮面板取保守区间 [1−峰值, 峰值]（与旧相位网格相同），绘制面板取目标与“峰值处反向一次”两端，More 取目标与峰值两端；数值与迁移前相同。
- 【2026-12-01 第二轮】越界绘制：属性面板可越出预览块向上覆盖页面标题区（2026-12-14 起预览在页面底部，向上覆盖的是组件列表，层级见 §3.3）。贴底宿主的纹理高按 `bottomAnchoredHeight` 分配，`overflowTop = max(0, floor(bottomAnchoredHeight - extent))` 由本帧块高导出。预览块位于 `frame.bounds = {0, overflowTop, width, overflowTop + extent}`，图像和确认后的命中用同一次贴底映射。直接提供 `overflowTop` 的离屏宿主仍按 `overflowTop + height` 分配纹理。只有最高面板的静态包络会越过 `overflowTop`（碰到标题栏）时才加高上方预留。宿主把纹理 `{0, 0, width, bounds.bottom}` 整块贴出（无面板时上方透明），有展开面板时按压、悬停、面板外收起与面板放下判定把越界区计入预览（`PanelArea`）；主栏项的删除/区外判断仍只看预览块。
- 【2026-12-01 第二轮】预览面板横向限位（实栏不变）：面板不宽于主栏时左右端夹在主栏两端内，宽于主栏时以主栏中心居中（`PreviewPanelShift`）。绘制面板改写展开目标的 `panel.x`；形状面板的工作区横向取主栏两端（宽于主栏时对称扩到面板宽）；橡皮面板经 `EraserAttributeLayoutInput::shiftX` 整体平移，工作区不设限。面板纵向不设限，固定向上。
- 几何仅在 `Complete(plan, true)` 确认本帧像素后发布（光栅成功，或本帧计划无需光栅时同样发布）；悬停与命中共用层级判定（本体与 More 面板重叠时本体优先）。属性面板以已确认底板、控件和可排序项做命中，形状采用实栏同款圆角快照和裁剪。外接矩形角落不产生按钮命中，底板透明角按面板外处理。普通悬停提示仅在小尺寸启用，新的鼠标移动登记来源，沿共享的 500 ms 延时及布局/More 动画门禁。形状类别提示从已确认命中的类别取标签，轮播使用预览时钟。提示和轮播期限随 `PreviewFrame` 发布给设置宿主推进后续帧。

### 3.2 输入与拖放（C3、C5）

- 设置宿主由 `PreviewPressInput` 的单一 `DragSession` 管理按压、捕获、阈值和取消，组件库拖动共用此会话。状态机独立于主栏与 ImGui，只接受当前接触 ID；鼠标阈值 4 DIP，触摸/笔 10 DIP，按宿主像素比换算。资源未就绪禁止起拖。
- 按下记录已呈现的 kind、revision 和 `variant<Position, PanelItemRef>` 身份，立即给按压视觉并停止悬停；与实栏一致以 `StopButtonHoverVisual(button, true, preserveVisual=true)` 保留当前底色交给按压态续接（不清零，否则选中底或悬停底一帧消失，表现为闪黑）。跨过阈值时，`Lift` 在标记抓起前先调用 `ReleasePress`；抓起项移出运行列表与装箱序列，仍保留原 `Position`。`InsertionGaps` 返回移除前的模型缝隙编号，原位放下保留夹在中间的隐藏项顺序。普通抬起只有在预览命中范围内、`DragSession` 判为 `Click` 且同 kind、身份、revision 时才 `Activate`；拖动抬起只处理放下。固定交界线不能抓起，按下短暂提示。
- X 按 `ButtonPointerState` 的捕获语义处理：移出松开视觉，移回且仍按住恢复；同一 revision 内在 X 上抬起关闭，以该次输入的 `presentedHit` 为准。点击未选中的工具先切换沙盒模式。再点已选中的绘制、图形、橡皮工具切换相应面板开合。同一时刻只展开一个属性面板，与 More 互斥。宿主只在预览与裁剪范围内、已确认几何可用时处理面板外左/右键按下，面板内及工具锚点保留原点击归属。其他普通按钮只给按压反馈。
- More 入口点击切换，X 点击收起。【2026-12-15 第三轮】组件页预览的 More 不再随外部按下（组件列表、卡片、空白、标题等）收起，点 More 面板项也不收起（预览不执行功能，不看 `closeMoreAfterAction`），便于连续拖入多个控件；只由 More 入口、X、打开属性面板（与 More 互斥）和离页收起。离页由宿主在 `EndFramePost` 离页钩子里调用 `CollapseMore()`，回到本页首帧即为收起态、不补播收起动画。卡片“+”经 `AutoAdd` 把组件放进 More 时，宿主调 `ComponentEditor::RevealMore()` 记一次请求，同帧预览 `SyncLayout` 之后 `SetMoreExpanded(true)`（已展开或无可见 More 项时为空操作，请求只用一次）。没有可见 More 项时禁止展开，布局替换或放下使其清空时清除展开状态。任意拖动来源在裁框内命中已呈现的 More 入口满 0.5 秒可自动展开，与落点能否收纳独立；每次进入只消费一次，移出 More、离开裁框或取消时重置计时，空 More 不展开也不标脏。
- 设置宿主每帧通过 `SyncLayout` 比较 `ReadBarLayout()`（含已应用尺寸）与 `ReadPanelLayout()`，任一变化即取消按压和拖动、释放捕获、清除按下快照并更新实例 revision，再调用相应的 `SetLayout` 或 `SetPanelLayout`；处理输入后 `Advance`，按需绘制并确认预览纹理（静止时复用），再合成及处理落点。Esc、失焦、页面退场或未再提交、活动项被夺、输入来源变化、鼠标物理主键已松开而 ImGui 仍报告按住连续三帧，以及设备换代、目标或预览/浮层绘制失败，统一走 `Cancel()`，清按压、抓起和捕获。目标失效时下一帧开始前丢弃本地 context 与两张纹理并重建，已排进当帧绘制列表的 SRV 保持有效。
- 【2026-11-26】设置 Pointer 路由把系统取消的触摸/笔接触写成“指针移出窗口后松开”；触摸/笔拖动（`DragSession` 非 Idle 且 kind 非 Mouse）期间 ImGui 指针位置无效即 `Cancel()`，不得按预览区外放下处理（否则可删除项被误删）。鼠标不适用该规则：backend 的 `WM_MOUSELEAVE` 同样写无效坐标，鼠标拖出窗口松开仍按原放下语义。
- 放下时预览区域取整个已呈现 `frame.bounds`（含上下预留），垃圾桶优先，区外不考虑缝隙或 More。区内命中 More 入口优先检查能否追加到 More 末尾，其余缝隙按距离依次用 `CanPlace` 过滤。More 拒收只有一项例外：空 B1 的插入缝锚在 More 边缘，命中范围向按钮内延伸半个 `ButtonGapDip`（按预览缩放换算），因此用户分割线（库来源或已有实例）仍可落合法的 B1 缝隙。More 面板不收分割线，重叠的 A1/A2 缝也不适用此例外。

| 来源 | 位置 | 反馈 | 松手 |
| --- | --- | --- | --- |
| 预览可删除项（组件、用户分割线） | 合法缝隙 / 可收纳的 More 入口 | 插入 / 收纳 | `Insert` / `Store`，移动 |
| 预览可删除项 | 垃圾桶或预览区外 | 会被删除 | `Delete` |
| 预览可删除项 | 预览区内非法位置 | 不能放在这里 | `Invalid`，回位 |
| 预览固定项（A1/A2 默认项、Setting） | A1/A2 各自区内，或 Setting 的 B1/More 合法落点 | 插入 / 收纳 | `Insert` / `Store`，移动 |
| 预览项 | 压在条目上（不在插入缝内） | 插入到该条目所在段按距离最近的合法缝（2026-12-01 起不再互换） | `Insert`，移动 |
| 预览固定项 | 其他位置（含垃圾桶和预览区外） | 预览内：此处不可放置；垃圾桶/预览区外：只能在原区域内调整位置 | `NotAllowed`，回位 |
| 组件库项（含分割线） | 合法缝隙 / 可收纳的 More 入口 | 插入 / 收纳 | `Insert` / `Store`，添加 |
| 组件库项 | 压在条目上（不在插入缝内） | 插入到该条目所在段按距离最近的合法缝 | `Insert`，添加 |
| 组件库项 | 其他位置（含垃圾桶和预览区外） | 预览内：此处不可放置；垃圾桶/预览区外：松手取消添加 | `CancelAdd`，放弃 |

属性面板共用鼠标/触摸/笔阈值、抓起、取消、幽灵和跟随提示。面板抓起期间立即隐藏垃圾桶胶囊并停止其命中。固定分割线没有抓起身份。橡皮小尺寸隐藏的 Clear 保留原槽，插入只重排可见项。橡皮动作组（2026-12-01 起无可移动分割线）为一个整体插入空间。

- 【2026-12-01】面板插入线（`PreviewPanelGap`）的 `start/end` 是零宽或零高的线段，`area` 是该线在本列表中的候选带：单行列表为整行（两端各外扩半格），单列（笔型）为整列，行优先网格（绘制颜色、形状分类）为所在行，橡皮两组为各自整组（不越过固定分割线）。`PanelGaps(point)` 返回包含指针的候选带并按指针到线的法向距离排序（竖线比 x、横线比 y），`ResolvePanelDrop` 取同列表最近的一条，面板内不再有互换。`ResolvePanelFrameDrop` 接受 `PanelItem`、`PanelSurface`、`PanelControl` 命中，是否可放由候选带决定；浮层（菜单、帮助）仍挡住下方。
- 【2026-12-15】单行/单列列表有抓起项时，其余项收拢、末端空出一格（面板尺寸不变）：候选带末端从“末项外扩半格”延伸到“空格外沿再加半个间距”（`BuildPanelLineGaps`），悬停在空格任意处都插到末尾；末尾插入线位置不变，候选带仍裁到面板内。适用于笔型、粗细档与形状页签。
- 【2026-12-15】绘制颜色改为两行行优先（先排满上行），插入线与形状分类共用 `BuildPanelGridGaps`（列数 = (项数 + 1) / 2）：每条线只占所在行，换行处上一行行尾与下一行行首各有一条同下标的线；原列优先专用的 `BuildPanelPairGaps` 已删除。大尺寸主栏双行流同样只画竖线：同列上下叠放的两项之间，线在下格外侧（`dividerReach`）、一行高；跨列时两侧都只有一行高才画一行高（取后一项所在行），任一侧为两行高（2×2 等）则画满高。More 网格与小尺寸单行保持原规则。

| 面板落点 | 动作 | 跟随提示 |
| --- | --- | --- |
| 同一列表的候选带内任意位置（含压在条目上、条目圆角外的格角） | `Insert`，取沿列表方向最近的插入线，按移除前下标换算后插入，显示插入线 | `DragInsert` |
| 跨列表（含另一形状页）、主栏或 More、非排序控件、面板外、裁剪外、垃圾桶位置 | `NotAllowed`，回位 | `DragNotHere` |

- 面板放下由 `ResolvePanelFrameDrop` 读取确认后的命中与插入缝。`CommitPanelDrop` 以按下时的面板快照为 expected 调用 `ApplyPanelLayout(expected, next)`，仅 `Applied` 调用一次 `QueueConfigWrite()` 并放回到新槽。过期、原位或非法放下均回位，渲染回调不写盘。
- `Move` / `Insert` / `Remove` 生成模型后，由 `ApplyBarLayout(expected, next)` 发布。仅 `Applied` 入队 `QueueConfigWrite`，插入或移动时还调用 `Place`；松手后 `Cancel(true)` 再读取已发布布局并 `SetLayout`。拒绝或过期时回位且不入队。拖动中不做边缘自动滚动：预览固定在页面底部（§3.3，2026-12-14 起），拖动目标始终可见，上方滚动视口在拖动期间保持不动。
- 垃圾桶胶囊由 `TrashBounds` 放在主栏下方预留区的中央。默认高 36 DIP、左右各 16 DIP 内边距、16 DIP 图标与 8 DIP 图文间距；可用宽高不足时收进预览块。开始拖动时淡入，正常松手后保留最后配色淡出；只在拖动中命中。危险态沿用设置标题栏危险按钮的 `SystemFillCritical` 底色与 `TextOnAccentPrimary` 前景；固定项呈禁用前景，放下仍回位。
- 幽灵使用当前的大/小尺寸按钮，先绘制主栏同材质圆角底板（含边框、阴影，四周各加 `ButtonGapDip`），再绘按钮；已选中的预览按钮保留选中态；幽灵清掉悬停与按压态，底色不透明度不覆盖，沿用状态目标（未选中 0，与主栏未悬停一致；选中为半透明 `SelectedFill`）。可删除项在删除落点，或库项命中启用的垃圾桶时，用 `LayerParameters1` 合成底板和按钮后将整体降至 0.45 不透明度，危险描边与跟随提示保持清晰。跟随提示按落点显示，大、小尺寸拖动均可用；文案在预览内、非垃圾桶时把 `CancelAdd`/`NotAllowed` 映射为 `DragNotHere`（`ResolveDrop` 动作语义不变）；`Swap` 显示 `DragSwap`（2026-12-01 起组件页不再产生 `Swap`）。
- 提示浮窗（悬停提示与拖动/固定线跟随提示）按宿主的系统 DIP 缩放：`PreviewInputs::hintScale` 由设置宿主传 `Design::Pixels(1)`（0 表示沿用预览缩放），尺寸、指针偏移（右上 `BarHoverHintCursorOffsetDip`）与圆角（`BarHoverHintCornerRadiusDip` 4 DIP）都乘它，不随预览相机缩放或大/小尺寸变化。跟随提示与幽灵叠加，在幽灵之后绘制、位于上层，不为避让幽灵外推。`DrawContentHint` 绘制时临时把渲染器 frame zoom 与字号取整目标切到传入倍率，结束后恢复。

### 3.3 组件页（C4、C5）

- 结构（2026-12-14 起）：`PageHeader` → 内层滚动视口 `##component-library` → 页面底部的预览块（主栏 + 垃圾桶预留）。内层滚动视口内容（快捷方式行（`NavigationRow`，跳 `PageId::Window / Section::WindowLayout`）→ 恢复默认布局（两段式：首次点击变“确认重置”，3 秒内再点执行 `Reset(sizeMode)`，恢复当前尺寸 A1/A2 与共享 B 并清旧开关；同时把 11 个属性面板列表恢复为 `DefaultList`（两尺寸共用，经 `ApplyPanelLayout`，`Applied` 才写盘，预览的面板监视随之取消面板拖动）；离开页面或超时复位）→ “添加组件”分区 → `TabStrip`（全部 / 内置组件 / 桌面操控 / NamePicker / ClassIsland / 各有组件的插件））。
- 布局（2026-12-14 重排，取代原“固定区在上”）：标题后先在页面窗口（`##setting-page-content`，列表与预览共同的父窗口）内调用 `ComponentEditor::ClaimOverlayHover()`，再开内层 child；内层 child 左缘为页面内容左缘、右缘伸到外层 `##setting-content` 窗口右缘（滚动条贴窗口右缘），下缘伸到外层窗口底边（【2026-12-15】取代原“下缘 = 主栏本体顶 − `RowGap`”，与其他页面一致，预览主栏浮在列表之上）；不再画分割线。开 child 前在父级 `PushClipRect` 到外层 `OuterRectClipped`，`EndChild` 后 `PopClipRect`；child 开启后把 `WorkRect`/`ParentWorkRect`/`ContentRegionRect` 右边夹到页面内容宽；内容开头一个零高度 `Dummy`，结尾留白 = 外层底部 `WindowPadding.y` + 被主栏盖住的高度（列表底 −（主栏本体顶 − `RowGap`）），滚到底时最后一项停在与原“列表止于主栏上方”时相同的位置；本体顶由 `BlockBottom()` − `ReservedHeight()` 换算。列表之后调用 `Draw(..., bottom)`：`bottom = BlockBottom(外层 InnerRect.Max.y)`，使垃圾桶胶囊下沿到正文底边恰好一个 `RowGap`（与列表到主栏的间隙一致），块底因此越进底部内边距；输入先使用上一确认帧的块高，首帧按高度上限 `max(80 DIP, 0.5 × InnerClipRect 高)` 估计。绘制及松手命中使用本帧推进后的块高贴底。预览的绘制裁剪与按下/放下判定共用 `hostClip`（上沿为页面可视区上沿，下沿放宽到外层 `OuterRectClipped`）。最后把父级 `DC.CursorMaxPos` 夹回，外层不产生滚动范围。
- 越界与层级（2026-12-14）：`overflowTop` 仍为块上沿到正文 `ClipRect` 上沿的距离（预览在底部时约为整页高，纹理只随窗口尺寸与块高重建）。纹理、垃圾桶胶囊与插入线画进列表之后建立的 `NoInputs | NoBackground` 子窗口 `##component-preview-layer`（【2026-12-15 第三轮】区块 `PageBlockScope` 建在该子窗口内、`EndChild` 之前 `FinishPreviewBlock`：入场透明度 < 1 时 `CommitOpacityGroup` 会把区块所在窗口本帧新建的子窗口并入该窗口列表；区块建在页面窗口时预览被并入页面窗口列表，而页面窗口列表先于组件列表子窗口绘制，入场期间预览被卡片盖住、淡入结束才回到最上层。子窗口内只有绘制命令，收尾前放一个零宽、与子窗口等高的 `Dummy` 撑出区块底，否则块顶贴可视区上沿时区块按不可见跳过入场），子窗口晚于列表绘制，向上展开的属性面板与 More 盖在列表之上。子窗口不接收鼠标：块区悬停落在页面窗口；【2026-12-15】指针落在上一帧已确认的主栏本体矩形内（内边距空白也算），或上一帧呈现命中非空（按钮、展开的面板、More）时，`ClaimOverlayHover` 在列表提交前把 `g.HoveredWindow` 改回该页面窗口（必须是预览判定悬停所用的同一窗口），列表控件不悬停也不受理按下（滚轮仍按 NewFrame 的悬停滚动列表）。预览按下门禁用本帧 `HoveredId`（预览在列表之后提交），不用含上一帧的 `IsAnyItemHovered()`。拖动滚动捕获在帧末执行，面板项按下已取得预览捕获，不会误滚列表。【2026-12-15】惯性接住在帧首（`BeginDragScrolling`）按悬停窗口判定，宿主在它之前调用 `ClaimOverlayHoverBeforeScrolling()`（用上一帧记录的同一页面窗口，仅当上一帧画过组件页），列表快速甩动中触按主栏时按下仍交给预览；离页挂起时清 `previewReady`，重进本页首帧确认前不认领。主栏圆角外的几个像素按本体矩形归预览、窗口缩放或 More 多行展开后一帧认领与预览按下用的原点可能不同，均接受。
- 页面排布读缓存（2026-12-15，修正点击预览时整页闪一帧）：`ReservedHeight()`/`BlockBottom()` 在预览推进之前排布列表与预览块，必须读编辑器缓存的“最近一次已确认帧的主栏本体”（`Present` 成功且几何 `frameId` 非零时更新），不能直接读 `Geometry().body`。实例状态一变（如松手选中工具 `Activate`、`ClosePanel`、`SetLayout`、`Suspend`）就由 `State::Invalidate()` 清空呈现几何，下一帧排布读到全零本体时，保留高度等于整个预览块、块底算到窗外，列表与预览同时闪一帧（开窗日志实证）。命中作废语义不变。
- 预览透明度（2026-12-15 第三轮）：预览不跟随“栏目背景/内容透明度”设置，`State` 构造时对预览渲染器 `SetExternalResidentBackgroundOpacity(0)`（主题默认）与 `SetExternalResidentContentOpacity(1)`；宿主 `Editor::Style` 不再含两项透明度。预览展开的绘制/橡皮/形状属性面板与 More 面板底板取 `ThemeMaterial::DefaultResidentFillOpacity(GetThemeLightWeight())`（Dark 0.80 / Light 0.92，与预览主栏相同）：绘制面板经 `DrawAttributeTargets::surfaceOpacity`，More 经 `PositionContentMore` 末尾参数，橡皮/形状每帧直接写底板 `pct`。实栏（桌面、白板）弹出面板仍为 95%，笔型菜单、粗细预览、帮助浮窗等子浮层不在此列。
- 静止不重复提交（2026-12-15）：预览贴图用预乘回调，设置帧提交缓存按值比较这两个回调；`ComponentEditor::Revision()` 在预览纹理计划光栅、浮层纹理绘制前递增，设置帧写入 `FrameSubmissionKey::previewRevision`。组件页静置时与其他页面一样跳过重复提交（实测 60/60），悬停、动画、拖动时修订号推进照常提交。
- 点外部收起（2026-12-14）：`DismissPanelOnPress(..., pressInsideHost)` 在设置窗口内、预览以外的任意按下（组件列表、空白、标题等）收起已展开的属性面板；预览内仍按 `ShouldDismissPanelOnPress`（面板与锚点工具不收）。只观察按下边沿、不改活动项，同一次按下照常交给卡片起拖、触摸滚动或预览按钮。More 不随外部按下收起（见上文 More 规则）。内层滚动条透明度与外层相同（`PageScrollbarAlpha × pageTransition`）。
- “全部”：不分小节，所有条目按 Tab 顺序（内置组件 → 桌面操控 → NamePicker → ClassIsland → 插件组件）连续排成一个矩形卡片网格（`ComponentCardMinimumWidth` 260 DIP、`ComponentCardHeight` 96 DIP、`ComponentCardGap` 8 DIP）；标题最多两行，精简说明按剩余高度显示一到两行，越界部分裁剪在卡片内（多语言测试直接断言“标题 ≤ 两行且至少留一行说明”，不依赖墨迹检查）；分割线卡片位于网格首位且没有“+”。目录 `group` 与 Tab 下标一致（1 内置组件 … 4 ClassIsland，5 起按已登记组件的插件首次出现顺序追加），“内置组件”Tab 名复用 `BuiltinSection` 文案。专属 Tab（含“内置组件”）：整行条目，完整说明 + 前置条件；ClassIsland Tab 顶部保留 URL 协议提示框。
- **条目图标与主栏同款**（用户 2026-12-15）：卡片与整行条目左侧不再用 Fluent 字形，而是主栏上的按钮图标——内置组件取 `BuiltinComponentIconSvg`（类型 `UI` 的 SVG 资源，名称与 `Bar.Button.cpp` 注册内置组件时一致，文本缓存到进程结束），插件组件取它注册的 SVG / PNG（`BarComponent::icon`）。单色 SVG 的占位色 `rgba(10,0,7,0)` 换成设置页正文色 `Design::TextPrimary`，随深浅色变化；PNG 按原色。卡片图标位 32 DIP、图标占 24 DIP（`ComponentCardSpec::iconTexture`），整行条目图标位 24 DIP、图标占 20 DIP，与原字形视觉大小相近。分割线仍用 Fluent 字形。光栅化与纹理缓存在 `Setting.IconTextures`（插件页的插件图标共用；SVG 用 lunasvg、PNG 用 stb_image 加区域平均缩放；设备重建或释放资源时 `IconTextures::Reset()`）；资源缺失或画不出来时回退到原字形。
- 操作键：主栏（含 More）无该组件 → “+”执行 `AutoAdd`（B1 已有 ≥2 个组件进 More）；有 → 垃圾桶执行 `RemoveAllOf`（分割线为 `RemoveUserDividers`，不影响固定交界线）。`Applied` 后 `QueueConfigWrite()`；新组件进了 More 时 `RevealMore()` 展开预览的 More。
- 拖动源：卡片/条目非操作键区域由 `DragSourceOverlay(holdForTouch = true)` 覆盖；操作键悬停时不提交覆盖层；开始拖动即 `BeginLibraryDrag`，之后由宿主接管。
  - 鼠标：越过 4 DIP 即开始。覆盖层同一按钮此前被触摸按住时留下的 `##content-drag-button` 登记，在鼠标激活时清除，页面拖动滚动不会抢先。
  - 触摸/笔：激活即 `AllowContentDrag()` 登记为内容型按钮；`MouseDownDuration ≥ DragSourceTouchHoldSeconds` 且 `MouseDragMaxDistanceSqr < MouseDragThreshold²` 时开始。抓起前位移越过 ImGui 原生拖动阈值，帧首 `BeginDragScrolling` 把活动项夺给内层滚动宿主，即按页面滚动处理；静止容差与该阈值相同，不存在既不抓起也不滚动的区间。内层没有滚动范围时越阈值后既不滚动也不抓起。
  - 等待期间 `holding` 为真，页面逐帧 `RenderPipeline::Request(Settings)` 推进计时（手指静止不产生输入）；抓起反馈为幽灵按钮出现在指针处。
- `PageBlockScope` 包住预览纹理和块内编辑反馈，入场透明度及上浮位置随页面块。预乘纹理由 `PremultipliedBegin/End` 成对包住 `AddImage`，以 `ONE, INV_SRC_ALPHA` 合成并恢复默认混合。`FinishPreviewBlock` 在块结束后用已乘入场透明度的 alpha 补齐纹理顶点 RGB，使入场系数同乘 RGBA。退场通常经 DX11 离屏组先合成块、再对结果四通道同乘页面透明度；逐顶点退路由 `FinishPreviewBlock` 把退场系数补到图片 RGB，正文随后统一乘顶点 alpha。每个系数对对应通道只乘一次。退场首帧以 `inputBlocked` 阻断输入并取消拖动，前景幽灵与跟随提示不参加淡出。

## 4. Validation & Error Matrix

| 情况 | 行为 |
| --- | --- |
| 布局未就绪（`ReadBarLayout()` 为空） | 预览不绘制，操作键禁用 |
| 预览或设备资源未就绪 | 禁止起拖；预览或浮层当帧失败时取消，不提交放下；失败帧不发布新几何 |
| 设备换代 / `D2DERR_RECREATE_TARGET` | 取消手势并清理本地资源；同代目标失效在下一帧重建 |
| 拖动中外部改布局 / `ApplyBarLayout` 返回 `Stale` | 取消抓起，重读已发布布局，过期编辑不写盘 |
| 拖动面板项时外部换尺寸或改面板顺序 | 生产 watcher 取消手势并更新快照，旧抬起无提交资格，也不排队写盘 |
| `ApplyPanelLayout` 返回 `Stale` / `Unchanged`，或落点为 `NotAllowed` | 恢复抓起项，不写配置 |
| 面板几何未确认 / 形状面板底板透明角 | 未确认时跳过外按，确认后的透明角按面板外关闭 |
| 形状按钮、页签或控件的透明角 / 禁用占位项 | 圆角外无控件命中。占位仅参与同列表拖放，不选中也不提示 |
| 抬起身份或 revision 不同 / X 外抬起 | 清按压，不激活 |
| More 几何未确认 / 无可见 More 项 | 前者跳过外按收起；后者清展开，点击或停留均不打开 |
| 落点越界或被拒 | 按 §3.2 返回删除、回位或取消添加；More 边缘只准用户分割线落合法 B1 缝 |
| 混用输入来源、ImGui 活动项被夺、鼠标捕获失联或页面开始退场 | 走取消路径，不提交放下 |
| DX11 离屏组不可用 | 走逐顶点退路，预乘图片仍按 RGBA 同比例淡出 |

## 5. Tests Required

- 实栏门禁：golden 35 项逐字节一致；`app.exe --tool ui3-trace <dir>` 的 16 个固定步长场景对 `Build/ui3-trace/base` 逐帧逐值一致（大/小尺寸的收起展开、前半程加入、后半程重开、More 正反向、折叠、按压、绘制属性、换边重排）。两道门禁分别覆盖呈现结果与帧间轨迹。`app/bar-host-offscreen`、`app/bar-attribute-dirty`、`app/bar-eraser-offscreen`、`app/bar-geometry-attribute` 继续覆盖第二宿主、属性脏区及工具渲染。
- `Bar.Host.Test.cpp` 的 `preview.replica.<large|compact>.*`：`more-{narrow,roomy}-*` 验证回弹峰值、位姿/裁框/缩放稳定、高度上限及确认前后外按；`more-grow-*` / `more-height-*` 验证多行目标包络与高度受限时逐帧入框；`close-glyph-pixels` 验证 X 像素，`batch-edge-sync` 验证底板与末端按钮同相。
- 同一离屏用例族还覆盖 `press-*`、`lift-releases-press`、`host-close-*`（移出、移回、裁剪、过期与已呈现命中）、`activate-*`、`select-collapse-intermediate`、`select-gaps-exclude-hidden`、`pen-restores`（收拢、隐藏项不占缝、再切绘制恢复）、`place-last-more-closes` / `rebuild-empty-more-clears-expanded`、`trash-in-presented-reserve`、`divider-drop-*` 和 `*-hover-more-half-second`。`preview.color.first-frames-stable.*`（首 24 帧绘制按钮区域逐字节稳定）与 `preview.color.press-continuous.*`（按下首帧整块均值偏移 ≤ 8）守住首帧图标与按下续接。其余预览用例继续验证像素/主题、实例隔离、失败帧不发布几何、原位保序、小尺寸提示的 500 ms 定点与大尺寸禁用、空 More 停留不标脏。
- `preview.surface.<large|compact>.*`（任务 12-06 F）：两份同输入实例，一份走生产呈现（`Plan` → 按损伤 `PreviewSink::Paint` → `Complete`，纹理跨帧保留），一份每帧整块，逐帧逐像素相等（悬停与点光、按压、三个面板开合与面板项悬停、More 开合、抓起与取消）；静止段与收尾段不光栅（`idle-no-raster`）。
- `preview.match.panel.{draw,eraser}.*` 独立呈现面板，逐像素对照第二宿主的上方展开、菜单关闭状态。覆盖大/小尺寸、深浅主题和默认/自定义顺序，并检查两边面板内有实际像素。形状面板改为 `preview.geometry.editor-preview.*` 结构断言：无参数/样式行控件、三个页签切换面板尺寸与缩放不变、面板在主栏上方且不越过主栏两端（或以主栏居中）。
- 面板离屏交互覆盖二次点击、开合互斥、圆角边缘点击/悬停/落点、底板透明角外按、占位项只准排序、预览本地轮播及小尺寸类别提示。断言工具动作保持沙盒隔离，并验证各列表插入（含压在条目后半按偏向插入、不再互换）、抓起收拢与放下项在新槽加入、隐藏槽保留、非法回位、大尺寸清空可在本组放下。`preview.draw.panel-keeps-camera` 与 `preview.{draw,eraser,geometry}.envelope.*` 断言开合全程缩放、裁框、主栏与锚点逐帧不变；`preview.draw.draw-panel-has-no-controls`、`adjust-click-inert`、`color-wheel-selects-without-picker`、`preview.eraser.*.automatic-arrow-inert` 守住交互清理。实栏用例 `real.draw-panel.runtime-order.*` 在打开的绘制面板上运行时改变粗细/颜色/笔型顺序，断言自然帧（生产局部提交）呈现新顺序且等于强制整幅。生产 watcher 用例在拖动中分别外部改面板顺序和已应用尺寸，断言释放捕获且旧抬起不提交。提交用例检查每次接受只排队一次，过期或非法不排队。
- 【2026-12-15】`CheckPreviewDrawInput`：选中硬笔时预览扩展进度为 0（`PreviewTestAccess::DrawExtensionProgress`）；颜色行内与换行插入（换行处两条同下标线都解析到该下标）；笔型与粗细档抓起后在末端空格远端放下插到末尾。`CheckPreviewGeometryInput`：开启动画放下形状，首个绘制帧的放下项矩形（`PreviewTestAccess::GeometryItemBounds`）已等于静止帧。`Bar.AttributeDirty.Test.cpp`：默认顺序下实栏颜色位置与原列优先默认外观一致，自定义顺序按行优先落槽。`preview.match.panel.draw.*` 逐像素比对排除实栏笔型展开入口区域。
- 【2026-12-15 第三轮】More 交互断言改为：More 面板项激活后仍展开（`activate-more-item-keeps-open`）、X 收起、`CollapseMore()` 后开合进度立即为 0（`PreviewTestAccess::MoreProgress`）；形状面板 `drop-joins-at-target` 另断言放下项首帧按压倍率 < 0.5、静止后为 1（`PreviewTestAccess::GeometryItemScale`）。
- `Tests/platform/drag_session.test.cpp`：接触 ID、鼠标/触摸/笔阈值、点击/放下与取消；R5 验证垃圾桶优先、区外删除与区内非法回位、固定项区内重排与区外回位、Setting 不可删除、拒绝 A 区落点且可从 More 移入 B1、库项插入/收纳/放弃、空 B1 的 More 边缘例外（库分割线和已有分割线、拒绝 A2 回退）、预览项与库项压在条目上都就近插入（无缝时不互换、固定项越区拒绝、Setting 压在组件上插入），及胶囊居中和窄区限幅。
- `Tests/setting/home_warp.test.cpp::CheckPreviewBlend`：预乘图片与直接绘制像素一致并恢复混合；入场块与旧页退场叠加时，离屏组和逐顶点退路的图片位移一致，分别以红色通道检查 RGB 淡出、以青色底的 G/B 衰减检查 alpha。`setting_design_tests` 继续覆盖卡片/条目多语言排版。
- `Tests/setting/design.test.cpp::CheckDragSourceTouchHold`（popup-only 与全量 1.0/1.5/1.875 倍）：触摸/笔按住满时长才起拖且不滚动、提前松开不起拖、抓起前越阈值转为页面滚动且不再起拖、触摸按过后鼠标越 4 DIP 仍立即起拖、未启用长按的触摸保持 10 DIP 阈值。
- 实机：鼠标/触摸拖动、跨 child 捕获、触摸长按时长与容差手感、卡片上直接滑动滚动、固定区在 More 多行时的挤压、卡片起拖至放下及 Win7 SP1 + KB2670838 的预览绘制与页面退场。

有效落点示例为同一笔族粗细行内任意位置，按偏向显示插入线与插入提示。原位落下回到原槽。把形状拖到另一页或面板外时显示不可放置并回位。

## 6. Wrong vs Correct

| 错误 | 正确 |
| --- | --- |
| 预览另建布局时间轴，底板边缘与末端按钮错相 | 宿主通过 `ResolveMainBarBatch` 生成同一批次，两边的目标写入共用批次曲线 |
| `Rebuild` 整排新建按钮，编辑后未动的按钮也重新飞入 | 根据 `Load` 的身份规则复用实例与在途动画 |
| 用正在动画的底板宽度或 More 进度适配相机，压掉回弹或挪动裁框 | 用目标包络和回弹峰值确定缩放与预留 |
| 预乘纹理只乘 alpha 导致画面发白，或在图片 tint 和离屏组重复乘退场系数 | `FinishPreviewBlock` 同步入场 RGBA，退场由离屏组或 RGB 补偿加正文 alpha 退路处理 |
| More 拒收即返回，空 B1 的分割线拖不进；或任意相邻缝都回退 | 只对用户分割线检查合法 B1 缝隙，其他来源维持 More 的命中优先级 |
| 预览借用实栏按钮、偏好或交互 worker | 实例独立拥有部件和沙盒，宿主只提供第 3.1 节列出的发布快照与显示输入 |
| 在设置渲染回调直接写盘，或用松手时的新快照提交旧拖动 | 用按下快照调用相应的 `ApplyBarLayout` / `ApplyPanelLayout`，只有 `Applied` 交设置业务队列写盘 |
| 组件页排布在预览推进前直接读 `Geometry().body`，实例状态变化后读到被作废的全零几何，整页闪一帧 | 排布读编辑器缓存的已确认本体；命中几何仍随作废失效 |
| 放下形状时改按钮几何，下一帧被位置值经 `Place` 覆盖，放下项从末尾滑入 | 把放下项交给 `AdvanceVisuals(joining)`，位置值直接落在新槽 |
| 形状放下项只淡入、直接在原位出现，与绘制/橡皮面板和主栏的加入不一致 | 推进前按压倍率 `SetDirect(0)`，从零缩放加入 |
| 拖住不动后放下，加入帧 dt=0，倍率 0 被按原尺寸画出闪一帧 | 放下/取消抓起时 `clock.Rebase(inputs.time)`，加入帧照常推进 |
| 预览区块建在页面窗口，入场期间预览被卡片盖住 | 区块建在预览层子窗口内，`Dummy` 撑出块高 |

## 7. 已知后续

- 静止组件页因预乘回调不能进入设置页稳定帧去重缓存，收到等价重绘请求时会重新提交一帧（审查 P1-4，记为后续）。
- 真实主栏中的拖拽触发方式（下一轮）；去掉 B1 上限后真实主栏超宽时的处理；A 区多支笔。
- More 外按收起只处理设置客户区，原生非客户区（标题栏）按下不收起。
- 组件卡片 `BeginLibraryDrag` → `Draw` 的完整 ImGui 交互由实机验收覆盖。现有离屏用例从 `ResolveDragFrameDrop` 驱动。
- Win7 SP1 + KB2670838 待实机验收危险幽灵 `LayerParameters1` 图层及页面淡出。产品渲染器其他旧重载 `PushLayer(D2D1::LayerParameters(...), nullptr)` 调用（如 `UI3.Renderer.cpp:346`）的 Win7 空图层兼容性未在本任务评估。

## 组件和预设的主栏操作提示

- 主栏下方的 TrashBounds 空闲时提供「交互调整主栏」帮助。鼠标可从胶囊移入说明，轻点固定，×、外部点按或 Esc 收起。关闭时指针仍在胶囊上应等待移出，防止立即重开。命中提示时拦截下层预览和组件列表输入。
- 开始拖动后收起说明，主栏按钮复用删除区的既有可移除判断。属性面板重排不接受删除。帮助本身不写布局，不应让静止预览持续出帧。
