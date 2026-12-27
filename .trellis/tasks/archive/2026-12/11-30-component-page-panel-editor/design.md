# 技术设计：组件页属性面板编辑

路径相对 `Inkeys/Inkeys/`。背景见 prd.md。

## 1. 总体边界（More 面板模式）

每个属性面板拆成三层，真实主栏与预览共用前两层：

| 层 | 内容 | 真实主栏 | 预览 |
| --- | --- | --- | --- |
| 布局 | 纯函数：输入锚点矩形、主栏矩形、尺寸档、上下侧、反向、面板列表、沙盒/真实工具状态、zoom/DPI；输出各部件目标矩形与分割线 | 调用 | 调用 |
| 视觉 | 部件结构（Panel、shape/svg/word/png 引用或自有实例）+ 推进函数（按布局写目标、选中/禁用/悬停/按压视觉、开合与换序动画）+ 绘制函数（`UIRendering&` + device context） | 用现有全局部件（引用） | 自持部件实例 |
| 输入与动作 | 命中、按压、点击执行 | 现有路径不变（真实动作） | 沙盒：只改预览状态；拖动走组件页编辑 |

- 抽取以“行为不变”为第一约束：真实面板改为调用共享函数后，golden 35 场景逐字节、trace 16 场景、`--bar-eraser-offscreen-test`、`--ui3-geometry-attribute-test`、`--ui3-attribute-dirty-test` 必须与抽取前一致。
- 共享函数不得读写 `BarUISetClass` owner、全局 `state`、`barState`、配置或执行业务动作；所需输入全部显式传入。真实面板的 owner 适配（关闭面板写 `barState`、命中表发布、脏区、直拖锁存、工作区）留在真实面板一侧。
- 预览对 owner 依赖的替代：工作区 = 预览 `frame.bounds`，origin = 0，无直拖，面板居中策略按“居中底栏”（预览没有主按钮），尺寸档 = `published->sizeMode`，测字与字体使用预览自己的 `UIRendering`，面板列表 = `ReadPanelLayout()`。

## 2. 各面板

### 2.1 橡皮
- 布局已是纯函数（`ResolveEraserAttributeLayout`、`Bar.EraserAttributeMotion.cppm`）。导出 `InterpolateEraserOrder`、`OffsetEraserOrderLayout` 与 key→item 映射。
- 抽出视觉部件结构与 `Configure/AdvanceVisual/Draw` 共享函数（来源 `Initialize`、`Advance` 视觉段、`Draw`），真实 `BarEraserAttributePanel` 改为调用。灵敏度菜单同样共享。
- 遗留修复：①同侧拖动松手后动画期间保持重定基后的目标（或恢复实时摆放时从当前几何重新定目标），保证松手后连续零时间帧菜单与命中不动；②在业务派发边界把“换序开始”和“动作受理”串行化：受理时校验面板未处于换序运动且换序代次与按下时一致，否则不执行。

### 2.2 绘制
- 新建 `Bar.DrawAttribute.cppm/.cpp`（模块名按现有 Bar 模块命名）：
  - 纯布局：面板 370×185 位置（附着间距、居中/限位）、颜色 12 槽、笔型 5 槽、粗细 3/4 槽与小三角、粗细区/分割线/曲线区域、笔型扩展箭头与菜单位置；输入含 `Panels.Draw.*` 列表、当前笔型/笔族、上下侧、尺寸档。
  - 视觉部件结构：引用或持有 `DrawAttributeBar_*` 对应的 shape/svg/word/png 与按压/悬停/缩放值；推进与绘制从 `Bar.RenderLoop.cpp:3731-4800`（目标写入）与 `7715-8100`（绘制，含 `DrawFeedbackButton` 逻辑）搬出，曲线预览通过传入的 `BarPenPreviewRenderer`（预览持有自己的实例）。
- 真实主栏：RenderLoop 原位置改为构造“引用全局 map 的部件视图”并调用共享函数；交互（`Bar.Interaction.cpp`）不变，仍读部件矩形。

### 2.3 形状
- 抽出纯布局 `ResolveGeometryAttributeLayout`：面板矩形、页签槽、分类网格（`ResolveBarButtonListLayout(GeometryGrid)` 仍由调用方用按钮列表求出后传入或在函数内基于描述求出）、参数行、样式行、关闭按钮；输入含页序与页内列表、当前页、当前工具规格（参数行依赖）、尺寸档、上下侧、测字回调（由调用方提供 `UIRendering` 测字）。
- 抽出视觉推进与绘制共享函数；`UpdateCarousel` 唤醒、长按固定、关闭写 `barState`、友元读取布局留在真实面板一侧（预览侧不调用）。
- 预览持有自己的分类按钮克隆（图标 `ShapeToolIconResource`、标签 `ShapeCategoryLabel`）与沙盒形状工具状态。

## 3. 预览（`Bar.ContentInstance`）

- 状态：`openPanel ∈ {None, Draw, Geometry, Eraser}`、沙盒笔型/颜色/粗细选中、沙盒形状工具与当前页、沙盒橡皮档位/自动/手掌/灵敏度菜单开关；各面板的部件实例与动画值。
- `Activate`：工具未选中 → 选中（现状）；已选中 → 切换对应面板开合；打开时收起 More 与其他面板。面板内点击走沙盒处理（R3）。点面板外（预览内）收起；`ShouldDismissMoreOnPress` 同类逻辑扩展到面板。
- `Advance`：主栏推进后，按 `openPanel` 调用共享布局与视觉推进；锚点 = 预览中对应工具按钮的矩形。相机包络加入展开面板的目标外接矩形（含阴影与回弹峰值），沿现有 `EaseOutCubic` 过渡；面板在主栏上方或下方按预览可用空间选择（与真实主栏上下侧规则一致：默认按真实主栏当前的 primaryBar 侧）。
- `Draw`：按层级绘制（面板在主栏之上，与真实一致），调用共享绘制函数。
- 命中：新增 `PreviewHitKind::PanelItem`，携带 `PanelItemRef { PanelListId list; size_t index; }` 与矩形；面板底板为 `PanelSurface`（吞点击）；非排序控件（页签以外的形状参数行、粗细曲线区等）为 `PanelControl`（只给沙盒点击）。几何仍只在 `ConfirmFrame(id,true)` 后发布。
- 缝隙：`PanelGaps(point)` 按列表空间排列返回本列表的插入缝（颜色列优先两行网格、笔型单列、粗细单行、橡皮两组各自单行、形状网格按行、页签单行）。
- 抓起/放下：`LiftPanelItem(ref, revision)`、`PlacePanelItem(...)`、`CancelLift()` 复用面板自己的换序动画（与真实面板实时换序同一插值）。

## 4. 设置宿主（`Setting.ComponentEditor`）

- `PreviewPressInput` 泛化：按下记录的身份从 `Position` 扩展为 `variant<Position, PanelItemRef>`（比较、抓起、点击判定按身份类型分派）；阈值、长按、取消规则不变。
- 新纯函数 `ResolvePanelDrop(values, source, target)`：同列表缝隙 → `Insert`（`Move`），压在同列表条目上 → `Swap`（在 `PanelLayoutModel` 增加 `Swap`），其他 → `NotAllowed`（显示 `DragNotHere`，垃圾桶/预览外同样回位）。垃圾桶在面板拖动时不显示危险态（面板项不可删除）。
- 提交：`ApplyPanelLayout(snapshotAtPress, next)`，`Applied` → `queueWrite()` + 预览放下动画；`Stale/Unchanged` → 回位。每帧比较 `ReadPanelLayout()` 与上次发布，变化即取消拖动并刷新预览。
- 幽灵：`DrawGhost` 扩展面板项来源，用对应部件的当前视觉绘制（色块、笔型行、粗细按钮、橡皮圆/动作按钮、形状按钮/页签），叠加跟随提示。

## 5. 测试

- 抽取回归：golden 35 逐字节、trace 16、三个面板离屏测试、属性脏区测试。
- 新增 `preview.match.panel.*`：预览面板与真实第二宿主在同等状态（尺寸档、上下侧、深浅色、默认与非默认列表）下像素一致。
- 预览交互：二次点击展开/收起、互斥、面板外收起、沙盒点击不改全局状态、笔型切换粗细列表。
- 拖放：每类列表插入与互换、跨列表/面板外/垃圾桶回位、固定分割线不可抓起、小尺寸隐藏清空保位、外部变化取消。
- headless：`ResolvePanelDrop`、`PanelLayoutModel::Swap`。
- 橡皮遗留两项回归。

## 6. spec

- `settings-component-editor.md`：预览面板展开、沙盒交互、命中种类、相机预留、面板拖放表、提交与同步。
- `eraser-attributes.md`、`shapes.md`、`rendering-and-ui.md`（绘制面板段）：共享函数边界与遗留修复。
- `ui3-layers.md`：新增模块登记。

## 7. 回滚

按 implement.md 阶段提交；每阶段独立可回退。抽取阶段若 golden/trace 有任何差异，先定位差异再继续，不以更新基线代替。

## 8. 实机反馈修正（2026-12-01，对应 prd F1–F8）

路径相对 `Inkeys/Inkeys/UI/`。

### 8.1 F1 相机与面板同时
- 现状：`Bar/Bar.ContentInstance.cpp` 中 `cameraReady`（相机三值落定）作为三个面板 `Advance` 的开合门禁（绘制 `open && (wasOpen || cameraReady)`、菜单/滑条/帮助同类条件、形状 `motion_.Visible()`、橡皮 `panelMotion_.Visible()`）。
- 改法：相机目标仍由目标包络（含展开面板）决定、照旧 `EaseOutCubic` 过渡；去掉面板与子浮层对 `cameraReady` 的开合门禁（`PreviewPanelLayoutContext::cameraReady` 字段若无其他用途一并删除）。面板几何为主栏世界坐标、经 `frame.scale` 统一缩放，锚点每帧取主栏按钮当前位置，因此相机变化只体现为整体缩放与平移，不改变面板自身的插值曲线。
- 验证点：换边（`panelBelow` 变化）同样即时开始；关闭期间的退场包络锁定（`panelExitExtents`）保持不变。
- 实施结论（2026-12-01）：仅去掉门禁会让面板的 `EaseOutBack` 领先相机的 `EaseOutCubic`，展开初期被裁框截掉；有展开面板时相机过渡时长改为默认时长的一半，`EaseOutCubic` 全程覆盖面板（包络已含回弹峰值）。同时发现预览绘制面板首次展开整幅弹出：图元首轮推进默认 `forceReplace` 直接落到目标，原实现首帧即为展开目标；改为首次展开在同一帧内先以收起态推进一遍（`priming`），再从紧凑态展开。包络测试的逐帧位移上限由 24 px 放宽到 48 px（面板自身首帧位移已超过 24 px，只拦截跳变）。

### 8.2 F2 重置
- `Setting/Setting.cpp` 组件页重置分支：在 `applyLayout(Reset(...), true)` 之外，读取 `ReadPanelLayout()`，构造 11 个 `DefaultList` 的 `PanelLayoutValues`，不同才 `ApplyPanelLayout(current, defaults)`；两次提交任一 `Applied` 只调用一次 `QueueConfigWrite()`。设置宿主的面板监视（`SyncLayout`）会自然取消进行中的面板拖动并刷新预览。

### 8.3 F3/F4 插入判定与插入线
- 统一的“插入线”描述：每条线带列表下标（抓起前下标）、所在行范围（`rowTop/rowBottom`）与沿排列轴的坐标。判定：
  1. 先确认指针在该列表的“列表区域”（列表各项外接矩形向外扩半个 1×1 按钮，并与面板底板相交）内，否则不可放置；
  2. 两行网格按 y 取所在行（上半/下半），只考虑覆盖该行的线；单行/单列直接取全部线；
  3. 沿排列轴取最近的一条线（横排比 x，竖列比 y），即“偏向哪侧插哪侧”。
- 面板不再产生 `DropAction::Swap`：`ResolvePanelFrameDrop` 不传 `over`；`ResolvePanelDrop` 的 Swap 分支删除（`PanelLayoutModel::Swap` 保留给既有测试与模型，不再被面板拖动使用）。
- 颜色网格（列优先，两行）：对插入下标 i，线画在“新项将落入的格子”左侧：目标格 = 收拢后列表中第 i 格（i == 数量时为下一个空格）；x 取左邻列与该列的中缝（首列取左缘外半缝），y 范围为该格所在行；若左右两侧相邻项（列表中 i−1 与 i）任一为两行高则画满高。颜色项都是 1×1，故颜色网格只有半高线。
- 大尺寸主栏双行流（`State::BuildGeometry`）：同列上下叠放时不再产生横缝，改为上述竖线规则；2×2 与相邻项之间满高；跨列时线高取两侧最大高度（两侧都为一行高才半高）。命中区同样先按行再按 x 最近；主栏预览的 Swap 一并取消（用户批准时补充）：同段内压在条目上按最近插入线插入，`PlaceSwap` 不再被组件页调用。小尺寸单行、More 网格与空 B1 锚点不变。
- 其余面板列表：笔型（竖列，比 y）、粗细（横排）、形状页签（横排）、形状网格（行优先多行：按 y 定行后比 x，线高一行）、橡皮两组（横排，边缘缝仍不越过固定分割线）。

### 8.4 F5 粗细换序
- 先在宿主测试中复现：对真实第二宿主 `ApplyPanelLayout` 改变 `DrawThicknessBrush`/`Highlighter` 顺序（含移动 `Adjust`），比较打开中与重开后的 `DrawAttributeBar_Thickness*` 形状目标与像素。
- 已核对 `ResolveDrawAttributeLayout` 与 `SubmitDrawAttributeTargets` 按列表求 `thicknessX`，怀疑点：曲线预览区/分割线/滑条与 `Adjust` 位置的耦合（`CalculateBarThicknessPreviewGeometry`）、实栏布局刷新条件或命中路径仍用固定位置。按复现结果修复真实主栏，再确认预览与实栏一致（`preview.match.panel.draw.*` 加非默认粗细顺序）。
- 实施结论（2026-12-01）：新增 `real.draw-panel.runtime-order.*`（打开的实栏绘制面板上运行时 `ApplyPanelLayout` 改变粗细/颜色/笔型顺序，大小尺寸），自然帧（生产局部提交）呈现新顺序且等于强制整幅，全部通过；实栏没有复现缺陷，未改实栏。粗细列表按笔族分开（软/硬笔、荧光笔、激光笔），预览沙盒默认软笔，只排软/硬笔的列表；实栏若停在荧光笔或激光笔，看到的是另一张列表，最可能是用户所见“没有变化”的原因，交实机确认。

### 8.5 F6 清空拖放
- 先写失败用例：大尺寸抓起 `Clear`，在原位与各缝放下。按结果定位（候选：`Clear` 抓起后橡皮布局/列表区域变化导致命中不再落在 `PanelItem/PanelSurface`、缝隙下标映射、`ApplyPanelDropOrder` 对 `Clear` 的处理）。新的“列表区域 + 最近线”判定落地后一并验证。
- 实施结论（2026-12-01）：未在旧实现上单独复现到“处处不可放”。推断：抓起清空后同组其余项向其中心收拢，原位留出约半个按钮宽的空白，而旧插入区只有组首外侧一个间距宽，原位附近基本落不到插入缝。改为整组候选带 + 最近线后，组内任意位置都能插入（含原位）；`ResolvePanelFrameDrop` 同时接受 `PanelControl` 命中（自动档展开箭头位于组内）。用例 `clear-drop-home-allowed`、`clear-insert-tail` 通过。

### 8.6 F7 列表语义同主栏
- 主栏预览语义：`Lift` 后该项离开列表、其余收拢；`Place` 时其余项按布局动画让位，放下项换新实例在新位置播放加入动画；`CancelLift` 在原位加入。
- 面板改法（三面板共用约定）：
  - 抓起：布局输入使用“去掉抓起项”的列表（其余项按新槽收拢；`ResolveDrawAttributeLayout` 对缺失 key 的槽号落在末尾且隐藏，形状网格与橡皮同理用去掉后的列表求布局），插入线仍报告抓起前下标（同主栏 `originalGap` 的映射）。
  - 放下：以 `accepted` 顺序求布局，其余项从收拢位置动画让位；放下项的位置目标直接设到新槽（`SetDirect`），透明度/缩放从 0 播放与主栏按钮加入相同的曲线与时长。
  - 取消：同放下，落到原槽。
- 橡皮已在抓起时走 `BeginEraserReorder`；按上述约定核对其放下项是否仍从原位移动，若是则同样改为新槽直接出现 + 加入动画。
- 真实主栏面板的“打开中换序动画”（外部改变布局时）不变。

### 8.7 测试与 spec
- 宿主离屏测试：FA1–FA7 对应用例；更新现有依赖 Swap 或横缝的断言（面板 Swap 用例改为插入；主栏双行横缝用例改为半高竖线）。
- headless：`ResolvePanelDrop` 去掉 Swap 后的用例；插入线最近判定的纯函数（若抽出）。
- spec：`settings-component-editor.md`（相机同时、面板无互换与最近线判定、双行插入线、列表语义、重置含面板）；如 F5 改实栏，更新绘制面板相关 spec。

## 9. 第二轮实机反馈（2026-12-01 晚，对应 prd G1–G10）

路径相对 `Inkeys/Inkeys/UI/`。

### 9.1 相机：固定缩放与高度（G1、G2、G5）
- 现状：`Bar/Bar.ContentInstance.cpp` `Advance` 的相机把展开面板的 `hooks.extent`（含退场锁定 `panelExitExtents`、橡皮选中即预留两侧 `reserveEraser`）并入 `envelope/topTarget/bottomReserve`，并在有面板时用半时长过渡（§8.1）。这是“视角来回变”和“橡皮下方空隙”的来源。
- 改法：
  - 相机只由“内容宽度上限 `contentWidth`（DIP）”与“上方预留 `topReserve`（DIP）”决定。每帧求当前值：`contentWidth = max(主栏目标宽, More 包络宽, 三个面板静态宽度) + 2×阴影`，`topReserve = max(More 预留, 面板越界补足)`；与实例里保存的上限取最大（只增不减）。`bottomReserve` 固定为一行 More 预留（垃圾桶位置）。
  - 新增 `BarContentInstance::ResetCamera()`：清零上限；设置宿主在组件页每次进入时调用；实例内尺寸档变化时自动重置。窗口宽度变化不重置（缩放按 `width / contentWidth` 自然跟随）。
  - 面板静态宽度：每个面板以“向上、展开目标”求一次面板宽度（绘制面板固定 370；形状面板按 §9.4 的预览固定尺寸；橡皮面板按当前列表），与是否展开无关。
  - 面板越界补足：宿主新增输入 `PreviewInputs::overflowTop`（预览原点到正文窗口 `ClipRect` 上沿的像素，即标题区高度）。三个面板以“向上、展开目标、含 `EaseOutBack` 峰值与阴影”求最高的上沿 `panelTop`（DIP，相对主栏上沿）；若 `panelTop × zoom > topReserve × zoom + overflowTop`，则 `topReserve` 增加差值。注意 zoom 与 topReserve 互相依赖：先按宽度与目标栏高求 zoom，再求补足，最后用 `inputs.height` 上限统一夹取（夹取后若仍放不下，面板被正文裁剪，属极小窗口的退化情况）。
  - 删除：面板 extent 参与相机、`panelExitExtents`、`reserveEraser`、面板展开时半时长。`editWidth` 拖动保宽逻辑由上限天然覆盖，可删除。
- 越界绘制：预览纹理高度改为 `overflowTop + in.height`，`frame` 新增 `overflow`（像素）描述块上方可绘区域；主栏与块内内容整体下移 `overflow`；`frame.bounds` 仍描述预览块（供 `Dummy`、垃圾桶、放下判断）。宿主绘制时把纹理从块上沿再向上 `overflow` 一并贴出（`Image` 子矩形扩到 `[bounds.top − overflow, bounds.bottom]`），位于页面标题文字之上；正文窗口 `ClipRect` 天然挡住标题栏。只在有面板视觉越界时才贴出越界部分，其余时间与现状相同。
- 命中：`HitTest` 与按压位置判定允许块上方的越界区（仅当该处有已确认的面板几何）；面板外按下收起逻辑同样覆盖越界区。标题文字本身无交互，被面板覆盖时由预览接收输入。

### 9.2 面板水平限位与固定向上（G3、G4）
- 预览统一传 `below = false`，并锁定方向（橡皮 `lockPanelSide`、形状 `lockSide`、绘制按向上求布局），不再读 `ReadPublishedPanelSide()`（`PreviewInputs::panelBelow` 若无其他用途则删除；`preview.match` 下方用例同步删除）。
- 工作区：横向 = 主栏目标左右端；若面板宽于主栏，则横向工作区以主栏中心对称扩到面板宽度（于是面板以主栏居中）。纵向不限（越界交给 §9.1）。三面板分别经各自的现有参数传入：橡皮 `input.work`；形状 `input.work`（`centered = true`）；绘制 `DrawAttributeLimit`。真实面板调用路径不变。

### 9.3 橡皮可移动分割线移除（G6）
- `Bar/Bar.PanelLayoutModel.cppm`：`DefaultList(EraserActions) = {Clear, Automatic, Palm}`；`Normalize` 对 `EraserActions` 先去掉所有 `"Divider"` 再做排列校验（保留其余顺序；其他列表规则不变）。
- `Bar/Bar.EraserAttributeLayout.cppm`：动作组不再含 `Item::None`；`fixedDividerIndex` 与 `dividers[2]` 收敛为只剩固定分割线（第二条宽度恒为 0 或删去，按改动最小者实施）；`ResolveEraserAttributeLayout`、`InterpolateEraserOrder`、`EraserItemForKey` 去掉 `"Divider"` 分支。`Setting/Setting.ComponentEditor.h:292` 的可抓起判定去掉 Divider 分支。预览 `ItemRect/JoinAt/BuildItems` 去掉 `Item::None` 分支。
- 实栏橡皮面板宽度随之变窄（少一条分割线及其两侧间距）。golden 中橡皮相关场景更新基线，逐帧比对差异只出现在橡皮面板区域；`Bar.EraserAttribute.Test.cpp` 中依赖 Divider 的顺序用例改写，并新增“旧配置含 Divider 读后剥离”用例（headless 也加 `Normalize` 用例）。

### 9.4 预览面板交互清理（G7–G9）
- 共同原则：只在预览一侧改（沙盒 `Activate`、命中构建、预览输入标志），共享布局/视觉函数需要的开关以显式输入字段传入，实栏传默认值，行为不变。
- 绘制（`PreviewDrawPanel`）：
  - `Activate`：删除 `Adjust` 切换 `drawSlider`、`PenTypeExtensionHit`、`PenTypeMenuFreeLine`、`Annotation/Overflow/CloseHelp` 分支；`Custom`（`Swatch(11)`）改为选中（`sandbox.drawColors[family] = 11`）。
  - 命中：笔型展开箭头、曲线区/滑条（`ThicknessSliderHit`、`Action::Curve`）、帮助入口不再生成 `PanelControl`（按 `PanelSurface` 吞点击）；`Adjust` 仍是可排序 `PanelItem`，保留与其他可排序项相同的按压缩放（作为抓起起手反馈），点击无动作。悬停只作用于有动作的项。
  - Custom 选中外圈：给 `DrawAttributeFeedback`/`SubmitDrawAttributeSwatchTargets` 的 Custom 外圈颜色加可选覆盖（预览传主题色 `ThemeColorEnum` 强调色，实栏不传）；未选中时外观与实栏一致。
  - `drawMenuOpen/drawSlider/drawHelp` 沙盒字段恒为默认，相关 extent/推进分支随之不再触发（保留代码路径给实栏共用部分，不另删共享函数）。
- 形状（`PreviewGeometryPanel` + `GeometryAttributeVisualInput`）：
  - 新增输入字段 `editorPreview`（默认 false）：为 true 时 `ResolveGeometryRows` 视为无参数行（`parameterHeight = 0`、不显示圆形方式/边数/约束/辅助）且无样式行（`fixedHeight` 去掉样式行高度与其分割线），对应按钮与分割线隐藏、不进命中；分类视口高度固定为三行（`3 × 按钮边长 + 2 × 间隙`，页内不足三行时下方留空，超过三行时沿用现有滚动）。
  - 宽度：同一目的（切页不跳变），`editorPreview` 下面板宽度取三个页签分类网格中最宽者，切页时宽度也不变（用户未明确要求，随规划一并请用户确认）。
  - `Activate` 只保留分类选中与页签切换；其余控件已不在命中中。
- 橡皮（`PreviewEraserPanel`）：自动粗细的小箭头区（`items[5]`）不再作为 `PanelControl`，并入自动粗细按钮的抓起区（从箭头处按下拖动即拖动自动粗细，点击仍切换自动）；灵敏度菜单（`items[6..9]`、`sensitivityMenuOpen`）不再出现；`Extent` 去掉菜单包络。

### 9.5 测试与 spec
- 宿主离屏（`Bar/Bar.Host.Test.cpp`）：GA1–GA8 新用例；删除或改写 §8.1 相机同帧/半时长、`reserveEraser`、面板向下、`preview.match.panel.*` 中与新预览不再相同的部分：
  - 绘制与橡皮的 `preview.match.panel.*` 保留“向上、主栏足够宽（限位不生效）、默认未选中 Custom、无滑条”状态下与第二宿主的像素对比；向下用例删除。
  - 形状 `preview.match.panel.geometry.*` 改为结构断言（无参数/样式行、三行固定高、页签切换尺寸不变）并对页签与分类网格区域做局部像素对比（若两边分类网格位置因面板尺寸不同而不可对齐，则仅保留结构断言）。
- 橡皮：`Bar/Bar.EraserAttribute.Test.cpp` 分割线相关用例；golden 橡皮场景基线更新。
- headless：`Normalize` 剥离 Divider；`ResolvePanelDrop` 橡皮列表下标。
- spec：`settings-component-editor.md`（相机固定规则与越界绘制、预览固定向上与水平限位、预览面板交互清理、形状预览三行）；`eraser-attributes.md`（可移动分割线移除、旧配置剥离）；其他引用 `"Divider"` 的 spec 同步。
