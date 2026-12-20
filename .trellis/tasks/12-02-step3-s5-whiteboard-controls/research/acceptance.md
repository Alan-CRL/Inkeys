# S5 验收记录（实施中，2026-12-02 起；在并行通道 worktree `Inkeys-step3-b` 进行，尚未合回主仓库）

实现：S5a-1、S5b 由 Codex `gpt-6.2-astra` High 编写，修复由 `gpt-6.2-sol` High；主 Agent 审查、定位、构建与测试。未提交。

## S5a-1 主栏运行状态收进实例（Bar 侧）—— 通过

- 生成 `bar-globals-inventory.md`（主栏全局状态清单与归类）。交互状态（`BarInteractionState`）、`BarFrameSignals`（原 `BarAtomic` 三个标志）、`BarPointerCancellation` 归实例；按钮动作回调签名改为接收 `BarUISetClass&`；渲染辅助不再读全局；全局 `barUISet` 改为桌面实例 `desktopBar`，经 `DesktopBarInstance()` 访问（外部调用方 `IdtPlug-in.cpp`、`IdtState.cpp`、`Setting.cpp`、`Setting.ComponentEditor.cpp` 只换访问方式）。
- 主 Agent 修正（4 处编译问题）：自检里一处机械替换错误；模块导出类的默认成员初始化器 lambda（`mainLightingInput`）在类外构造函数下触发 MSVC C2440，改为构造函数里赋值；`Setting.ComponentEditor.cpp` 一处 `BarButtons` 构造漏传实例；另删除了 `UI3::ButtonClass` 基类里已无使用方的无参 `clickFunc`（Astra 因所有权限制留待裁定）。
- 门禁（通道 B 构建）：17 项主栏／设置／形状相关自检全部 exit 0（含 `--ui3-shape-editor-test`）；`--no-window` exit 0。
- 未做（按拆分）：场景事实（页内容、激光可见、撤回能力）按环境发布——涉及 Draw3，留到 S2 之后单独派发。

## S5b 协调器与提交端按实例、策略、预览迁移 —— 通过

- `BarRenderLoopCoordinator` 归实例；`IBarPresentSink` 三实现（`UlwWindowSink`／`ExternalContextSink`／`PreviewSink`）；外部帧驱动入口（`RenderExternalFrame`／`CompleteExternalFrame`／`ExternalNextDue`）与不可变 CPU 快照；`BarInstancePolicy` 三套策略及其读取点；设置组件页预览改为预览策略实例。
- 缺陷与修复（Sol 两轮，主 Agent 用临时诊断定位第二个根因后交回）：
  1. 无主按钮的主栏把稳定展开持续识别为收展变化（收起与展开的横向目标都为 0）→ 改按底板透明度目标识别（仅外部无主按钮路径）。
  2. **外部驱动实例永不休眠**：外部提交端不更新“已呈现的停靠模式”（恒为初始的 `BottomDocked`），而外部帧固定为 `Floating`，每帧都触发“脱离停靠”播种，捕获弹簧标志恒为真 → 按策略 `dockable == false` 跳过整段停靠交接与居中根节点派生（居中弹簧、远端捕获、停靠指示器、停靠阶段发布一并受同一判断）。桌面实例 `dockable == true`，原代码逐字节不变。
- 已接受的偏差：
  - 严格快照口径：`UIRendering::Shape` 光栅化时仍直接读进程级的常驻材质透明度（`GetThemeResidentBackgroundOpacityOverride()`）；该值是共享配置而非交互状态，最多造成一帧不一致。**S5d 让白板实例在 Draw3 线程光栅化时，要确认这一读取的线程安全，或改为随快照传入。**
  - 设置预览生存期保持现状（离页暂停、设置上下文关闭时销毁）；预览不单独绘制桌面抓手与 Logo（现状外观）。
- 门禁（通道 B 构建）：`--ui3-host-offscreen-test` 1028 项 0 失败（含 10 项外部帧用例）；`--ui3-bottom-dock-transition-test`、`--ui3-workspace-centering-test`、`--ui3-attribute-dirty-test`、`--ui3-geometry-attribute-test`、`--ui3-shape-editor-test`、设置纹理与字体生命周期等 16 项 exit 0；`--no-window` exit 0（修复前的构建；修复只涉及不可停靠实例的分支）。

## S5c 输入按实例与动作身份 —— 通过（R4 外部实例的命中发布留给 S5d）

- UI3 主内容输入按 `(hostId, contentInstance)` 多注册；交互协程按实例在同一 worker 上轮询（每实例每轮最多续接 32 次）；宿主无关输入信封与 `IBarCapture`（桌面原生捕获／记录型捕获）；实例环形邮箱（认领 Down 时预留 Down＋终态槽、只合并 Move）；动作身份（宿主、环境、工作区修订、页身份、原始接触）校验与迟到丢弃；`Freeze()`／`Unregister()`。
- 主 Agent 修正：两个提示悬停辅助函数被写成静态却访问实例成员（编译错误），改为实例成员。
- **裁定（留给 S5d）**：外部渲染实例的“已呈现命中表”不能在 `EndDraw` 回执时发布（合成提交可能失败）。由白板宿主在 S3 层的已提交版本推进时，按同一帧版本调用发布入口；S5d 实现。
- 场景修订目前取自 `GetWorkspaceSceneSnapshot()` 与 `CaptureProductShortcutContext()`（集中在 `ReadBarSceneIdentity()`），待“场景事实按环境发布”完成后从这一处替换。
- 门禁（通道 B 构建）：`--ui3-host-offscreen-test` 1030 项 0 失败；15 项主栏／设置／形状自检 exit 0（`--ui3-geometry-attribute-test` 在与主仓库长测试并发时出现 4 条长按计时失败，单独重跑通过）；`--no-window` exit 0。

## 合回主仓库（2026-12-02）

S5a-1、S5b、S5c 已用 `git diff --binary laneB-base-s5a1 s5c-built -- . ':!Inkeys/Inkeys/Drawing'` 导出并 `git apply` 进主仓库（44 个文件，无冲突）。主仓库上的集成验证随 S2d 修复后的门禁一起进行。

## S5a-2 场景事实按环境发布 —— 通过（主仓库，Sol）

- Draw3 按环境（桌面／PPT、白板）发布带场景修订的快照（页 GUID、页序号、页数、PPT 场次与 SlideID、内容、激光、撤回能力）；主栏实例订阅自己环境的快照；动作身份改读实例快照（清空首击与构造动作校验完整修订；撤回、重做与清空续击校验环境与原页身份，允许同页操作改变内容修订）。
- 主 Agent 修正：一处聚合初始化的字段顺序错误（编译错误）。
- 已接受的保留：旧白板仍借用桌面 HWND 时，桌面实例读取白板槽的兼容路径（**S5d 接管白板主栏后移除**）；COM 放映边沿与窗口监视器继续由桌面宿主发布。
- 门禁：`--ui3-host-offscreen-test` 1032 项 0 失败（含“桌面内容变化不唤醒白板栏”等新增用例）及 14 项主栏／Draw3 自检 exit 0；`--no-window` exit 0。

## S5f-1 删除“进入白板后主栏位置”选项 —— 通过（通道 B，Sol；已合入主仓库）

- 删除 `config.UI.Bar.Workspace.Whiteboard.{AutoDockMask, Direction}` 的 schema、校验、设置页控件（白板分组标题、说明、复选框、方向下拉）与草稿／保存接线；20 份语言文件删除 `SettingsUI.Position.{WhiteboardSection, WhiteboardAutoDock, WhiteboardAutoDockE}`（`Scripts/i18n.ps1 sync` 后树不变、`check` 全 PASS，1135 键）。旧配置里的两个键加载时作为未知键跳过，保存时移除（同组其它未知键保留）。PPT 同类选项不动。
- 白板入场暂固定为原默认值的行为（`AutoDockMask=1`、`Direction=0`：已展开的底栏转为居中底栏并保留展开方向）；D10 的固定布局由 S5d 的白板实例策略取代该分支。
- 门禁：`--config-boundary-test`、`--ui3-bottom-dock-transition-test`、`--ui3-workspace-centering-test`、`--state-mode-production-test` exit 0；`--no-window` exit 0（含新增“旧白板停靠键读写回归”与设置页“保留 PPT、移除白板”断言）。

## S5f-2a 实例日志前缀与动作丢弃日志 —— 通过（并行通道，Sol；已合入主仓库）

- `FormatBarLogPrefix(instance, workspace)`（`Bar.MainLayoutPolicy.cppm`，无分配的纯函数）产出 `instance=desktop|whiteboard|preview env=desktop|ppt|whiteboard|none`；`BarUISetClass::LogPrefix()`；13 处实例内日志带前缀（等级、时机与其余文字不变）；进程级输入服务与测试运行器的日志不加。动作丢弃、交互续接失败、拖动摘要带 `targetEnv=` 与 `scene=`；这些调用点拿不到 S2 事务 ID，未带 `tx=`。动作丢弃每次计数加一并在 Debug 开启时写一条（动作种类、动作携带的身份、当前身份）。
- 门禁（并行通道构建）：`--ui3-input-worker-test`、`--ui3-host-offscreen-test`、`--ui3-geometry-attribute-test` exit 0；`--no-window` exit 0。

## S5d 白板宿主与控件层 —— 第一轮在矛盾处停下，已裁定并拆成 S5d-1／S5d-2

- 第一轮已落盘并保留的部分（Astra）：桌面实例固定读桌面槽，删除“旧白板借用桌面 HWND 时借读白板槽”的兼容路径与 S5f-1 留下的白板固定入场分支；常驻背景透明度随不可变 CPU 快照传入外部渲染器；D10 布局纯函数（`Bar.SurfaceLayout.cppm`：居中、左右贴边、隐藏右翻页、左侧避让、允许右端越界）；形状编辑层在不透明白板目标上不再强制隐藏，并从同一层树读取已提交主栏块的屏幕边界作为避让障碍；`Whiteboard` 模块删除三个无消费者的导出（`WindowProc`、`PublishActive`、`Active`）；`--draw3-whiteboard-window-test` 的旋转缓冲哨兵等待改为“帧修订一致 + 实际提交计数加一 + 交换链成功回执”；三个 headless 用例（白板实例策略、D10 布局边界、提交失败时旧障碍保留）。
- Astra 指出的四条矛盾与**裁定**：
  1. 现有 `RenderExternalFrame` 每次调用都取最新快照、推进动画并整幅重画，无法分轮按块画同一版本 → 拆成“推进一次并冻结版本 V”（`PrepareExternalBatch`）与“按块绘制 V”（`PaintExternalTile`）两个入口；批次是不可变 CPU 数据，含绘制输入（包括原本在绘制时读取的进程级量）、块列表与命中候选。
  2. 渲染图是独立的 `BarUISetClass`，`PublishPresentedButtonHits()` 只交换接收者自己的候选表，单纯延后调用不能把版本 V 的命中交给交互实例 → 命中随批次持有，层整批受理时经 `AcceptExternalBatch` 交付给交互实例，版本不回退，被拒收或作废的批次不交付。
  3. `BarPageSurface::Render` 先 `Advance` 再从活动状态绘制，不能重放指定版本 → 同样拆成 `Prepare`／`Paint`／`Accept`。
  4. PageControl 登记的是四个 PPT 窗口角色，白板形态复用其中两个底部窗口 → 四个窗口与创建路径保留，白板内容、显隐与输入分支在新宿主接通后删除。
- 拆分：**S5d-1**（主栏与翻页的冻结批次接口，只动 `UI/Bar/**` 等，桌面主栏与设置预览像素不变；简报 `s5d1-brief.md`）→ **S5d-2**（Draw3 里的 `WhiteboardControlsHost`：实例生命周期、`SnapshotTiles` 接线、D10 布局接到产品、页快照／主题／菜单迁到 Draw3 线程、删除 PageControl 的白板分支、产品自检）。

- 第一轮构建（`s5d-r1-built`）的门禁（主 Agent 实跑，Debug|ARM64）：`InkeysHeadlessTests --no-window` 通过（583 s）；`--draw3-whiteboard-window-test`、`--ui3-host-offscreen-test`、`--draw3-shape-focus-hidden-test`、`--shape-editor-native-input-test`、`--page-control-hidden-test`、`--state-mode-production-test`、`--draw3-hidden-test`、`--draw3-layers-test`、`--ui3-input-worker-test`、`--ui3-bottom-dock-transition-test` 通过；**`--ui3-workspace-centering-test` 失败**（`summary failures=8`：四个用例的 `DesktopToWhiteboard` 与 `LeaveWhiteboard` 阶段，`yTravel=35 yMovingFrames=1 firstIdleYJump=35`）。原因是第一轮删掉了桌面实例的白板入场动画，而桌面实例的内容裁剪与底边距仍按白板工作区取值。已作为 S5d-2 的 W7 交回（桌面实例彻底不响应白板工作区，自检的白板阶段按新结构改写，不放宽阈值）。

## S5d-1 命中候选冻结与按版本受理 —— 通过（Astra，只完成了命中部分，像素部分经改判取消）

- 落盘内容：主栏外部帧产出独立的 `BarExternalHitSnapshot`（版本、按钮、面板成员、可见区域、裁剪、坐标映射），`AcceptExternalHits` 在交互实例上按版本发布，迟到的旧版本被忽略；翻页 `FreezeHitLayout`／`AcceptHitLayout` 同理，`HitTest` 与 `SamplePointer` 读已提交布局；内容透明度、粗细标签格式等原本在绘制时读取的进程级量改为随快照传入。兼容入口（`CompleteExternalFrame`）在成功回执后受理、失败时丢弃候选。
- 没有做的部分：`PrepareExternalBatch`／`PaintExternalTile`／`PageSurfaceBatch`（像素的“冻结后分块跨轮重放”）。Astra 报告了四条新矛盾：主栏本体以透明 `COPY` 擦除已画面板，分成两张透明纹理后普通叠加不能复现；翻页的字号修正按实际绘制目标推进，`Prepare` 缺少对应输入；翻页背景模式允许任意 `drawContent` 回调，无法冻结；设置组件页预览走自己的入口。
- **改判（主 Agent，2026-12-03）**：白板主栏与翻页用 **`WholeBatch`**，不做像素的跨轮重放。依据：主栏与翻页的绘制直接读渲染图的可变状态（动画时钟、字号修正、绘制期间的回写回调），按 S3f 的裁定这类层本来就属于 `WholeBatch`；渲染图由 Draw3 绘制线程独占，交互线程只经 S5b 的不可变 CPU 快照提供输入，线程合同成立；改成可跨轮重放需要重写主栏绘制主路径，与“桌面主栏与设置预览像素不变”的要求冲突。随之确定：
  1. 主栏实例一个块（本体、面板、提示、取色器画在同一块，沿用原绘制顺序与 `COPY` 擦除；外框取并集，容量按内容扩展），左、右翻页各一块；
  2. 命中随批次、整层受理时发布——S5d-1 已实现的机制保留；宿主路径用“渲染并返回候选、不自动受理”的入口；
  3. 设置预览保持自己的入口；
  4. 形状编辑的障碍仍取主栏本体范围（随已提交版本发布），不读并集外框；
  5. `Draw3.CompositionClock.h` 的 `SnapshotTileBatches` 目前只有 headless 覆盖、没有生产使用者，是否保留留待收尾时与用户确认。
  这一条取代上面第一轮裁定 1、3 中“拆成 Prepare／Paint”的部分，以及 `s5d-brief.md` 补充里“白板主栏、面板、翻页用 `SnapshotTiles`”一句。**待复核**：`WholeBatch` 下主栏一次光栅化在 Draw3 线程上的耗时（S5d-2 的自检输出分布，Release 下复测）；若超出画布帧预算再考虑按损坏区域裁剪。
- D10 布局的前端调整（主 Agent）：重叠判据由“矩形相交”改为“间距小于 `gap`”，使主栏贴左退让时位置连续、不跳动一个 `gap`；左翻页因含“更多”而宽于右翻页，居中主栏先碰到左侧时直接“隐藏右翻页并贴左”。
- 验证（主 Agent 实跑，`s5d1-built`）：构建通过；`--ui3-host-offscreen-test` `checks=1045 failures=0`（含新增的 `bar.batch.before-accept`、`accept-expanded`、`discard-keeps-presented`、`accept-folded`、`ignore-late` 与 `CheckFrozenPageHitLayout`）；`--page-control-hidden-test`、`--ui3-input-worker-test` 通过。无窗口测试工程不含本次改动的文件，沿用第一轮结果。
- 变异验证（镜像）：把 `AcceptExternalHits` 的版本比较由“大于”改成“不等于”（迟到的旧版本会被接受）后，`--ui3-host-offscreen-test` 报 `checks=1045 failures=1`，变异被抓到；已还原。

## S5d-2 白板控件宿主接通 —— 通过（Astra；修复由 Sol）

- 落盘内容（Astra）：新增 `Draw3.WhiteboardControlsHost.{h,cpp}`；控制器按白板登记期持有独立的白板主栏实例与左右翻页；主栏本体、面板、提示、取色器共用一个块（首块另带 `mainBarBody` 作为形状编辑障碍），左右翻页各一块，全部走 `WholeBatch`、50 ms 保底与红绿蓝调试框；`EndDraw` 只结束设备帧，层提交成功后才受理主栏与翻页命中，提交失败或候选作废时丢弃；D10 布局接到产品（重叠判据为“间距小于 `gap`”）；页状态、主题与“更多”菜单迁到绘制线程，最小化／关闭走非阻塞窗口请求；删除 `Whiteboard.cpp` 与旧白板模块的生命周期、广播与回调转发（`Whiteboard.cppm` 只留纯页状态逻辑），PageControl 四个 PPT 窗口保留、白板形态的内容／显隐／输入／菜单分支移除；桌面实例在白板期间完全停放（W7）。
- `--ui3-workspace-centering-test` 的白板阶段按新结构改写：`DesktopToWhiteboard`、`LeaveWhiteboard`、`PptToWhiteboard`、`WhiteboardToPpt` 各检查 52 帧桌面实例几何与提交序号不变、ULW 尝试为零；`Rapid*` 白板阶段逐帧检查；桌面 ↔ PPT 阶段的断言与阈值未动。实跑 `summary failures=0`。
- 主 Agent 首轮实跑（Debug|ARM64）：一次构建通过；`--draw3-whiteboard-window-test` 失败 1 条（`committed More/Close destroys only the whiteboard window`）。临时加诊断定位：点“最小化”时菜单在逻辑上已关闭，但控件层随即冻结，已提交块停在收起动画的第一帧；还原事务提交时控件层仍是这张旧块——**还原后会看到最小化前的菜单残影**，是产品缺口而不只是夹具时序。
- 修复（Sol，`s5d2-fix1`）：T5b 撤下已提交的控件块并清空宿主命中；解冻时在途动画直接落到终值；还原时 T2／T3 控件层为空，T5b 后首批按“状态变化”立即提交然后休眠。新增四条断言（最小化撤下、还原首批为关闭态且只有一个批次、还原全过程不合成冻结版本、离开回滚后首批稳定）。
- 门禁（主 Agent 实跑，修复后）：`--draw3-whiteboard-window-test`、`--page-control-hidden-test`、`--draw3-layers-test`、`--ui3-host-offscreen-test`、`--ui3-workspace-centering-test`、`--ui3-bottom-dock-transition-test`、`--draw3-hidden-test`、`--bar-eraser-offscreen-test`、`--draw3-shape-focus-hidden-test`、`--state-mode-production-test` 退出码 0；修复前的构建上 `--ui3-geometry-attribute-test`、`--ui3-shape-editor-test`、`--ui3-attribute-dirty-test`、`--shape-editor-native-input-test`、`--ui3-input-worker-test` 与 `InkeysHeadlessTests --no-window`（542 s）通过。
- 变异验证（主仓库，均已还原并核对树哈希）：
  1. 提交失败（需重建）时仍受理命中 → `rejected commit preserves hits and the retry advances a fresh batch` 失败，抓到；
  2. 形状编辑障碍改读并集外框 → `expanded toolbar avoids only the committed body and returns to sleep` 失败，抓到；
  3. 删掉 T5b 的 `controlsHost->Withdraw()` → **自检仍全部通过，未抓到**。`More/Minimize withdraws committed controls and hits at T5b` 没有检查实例级命中被清空。已写入 S5e 简报，由 S5e 补“原按钮位置实例级命中查询返回未命中”的断言并保证该变异失败。
- 性能观测（Debug，仅量级）：面板展开期间控件批次耗时分布 `<=8 ms` 5 次、`>8 ms` 7 次，画布提交 81 帧、最大间隔 40 ms（自检上界 100 ms）。Release（镜像，S5d-2 完成态，1600×640 客户区、150% 缩放、画笔面板展开动画期间，5 次运行）：单批耗时多数落在 `<=8 ms` 与 `>8 ms` 两档（例如 12／13、1／10、7／4、7／10、5／10），`<=4 ms` 至多 1 次；画布最大帧间隔 37.5–43.6 ms。**单批约 4–12 ms，高于 120 Hz 的帧间隔**：书写与面板动画并发时控件批次只能靠 50 ms 保底推进，并会让当帧墨迹延后一个批次的时间。是否按损坏区域裁剪或拆分块，待用户评估（最终汇报列出）。
- 与设计的出入（记录，供用户知悉）：还原白板时控件比画布晚出现（T3 显示画布，T5b 之后控件首批提交）；首次进入时控件在候选窗口上先画好、命中随 T5b 开放。

## S5e 白板输入路由 —— 已落盘，修复中（Astra）

- 落盘内容（Astra）：白板目标在 `TargetInputRouter` 上注册控件提供者（同一实例内先面板后本体，再左右翻页、形状编辑、画布）；主栏认领时同时预留 Down 与终态槽，邮箱消息携带入队时已提交的几何与坐标映射；翻页由绘制线程同轮交付并在执行前复核代次与页号；白板根窗口管理原生鼠标捕获，失捕／`WM_CANCELMODE`／失活转成所属控件的 Cancel；归画布的 Down 才进入平移判定；已路由 Touch 的位置接给光标层。五个 headless 用例与一条主栏隐藏自检断言；`--draw3-whiteboard-window-test` 扩展了真实输入注入。
- 主 Agent 实跑（Debug|ARM64）：修了两处编译错误（`Bar.Interaction.cpp` 三目运算类型歧义）；14 项自检与 `InkeysHeadlessTests --no-window`（509 s）通过；**`--draw3-whiteboard-window-test` 3 次都失败在 `drawing cursor remains visible above a committed toolbar button`**，其后的 S5e 用例尚未被执行过。
- **S5d-2 的偶发问题（主 Agent 在镜像上重复运行发现）**：注入一次提交被拒之后，控件层有时连续光栅化 200 多个批次直到等待超时（11 次运行失败 5 次，其中一次系统空闲 47 秒，排除真实鼠标干扰）。推断是层表自身的重建重试与控制器里“`NeedsRebuild()` 就丢弃并重新准备”相互竞争。已交回修复并要求确定性用例。
- **用户反馈（2026-12-03，用户亲眼看到自检窗口）**：文字没有显示、配色不对（应为浅色）、高度与贴底间隙不对，并要求验证小尺寸模式（翻页控件也应为小尺寸，与 PPT 小尺寸一致），“最终状态必须没有这些问题”。主 Agent 抓取测试窗口画面并核对源码后的结论：
  1. 文字：自检入口早于产品的 `I18n::load`，翻译文字为空（夹具缺口）。已在自检初始化里加载语言包，文字出现。
  2. 配色：自检没有发布主题配置也没有绑定进程主题来源——主栏表面按实例默认走深色，图标、文字与翻页按未绑定的来源走浅色。**同时确认一处产品缺陷**：白板实例只从桌面实例同步深浅色与尺寸，常驻背景／内容透明度没有同步；桌面实例在白板期间停放后，进程主题来源里的“已应用值”不再更新，在白板里切换主题或透明度会出现同样的错配。
  3. 贴底间隙：主 Agent 独立核对旧代码（`ResolveBarBottomDockLine`：白板下底栏线＝屏幕底边上移 5 DIP，主栏可见下沿对齐该线；翻页窗口可见下沿同样距底边 5 DIP），旧版两者底边对齐；现在主栏可见下沿比翻页高约 10 px（150% 缩放），是回归。
  4. 小尺寸：尚未验证。
  5. 现有的白板设备像素对照（`--ui3-host-offscreen-test`）没有发现配色问题，因为对照两侧处于同一错误状态。
- fix1（Astra，编写中，`s5e-fix1-brief.md`）：外观四项（文字、统一的已应用主题／透明度／尺寸来源、与旧版逐项一致的位置与尺寸、小尺寸）、浅色／深色 × 常规／小尺寸的外观断言与整窗 PNG 输出、提交被拒后的收敛、光标断言。主 Agent 之后逐张查看截图并做变异验证（含删掉 T5b `Withdraw()` 的那一条）。

## S5e 修复第 2–4 轮（Astra）—— 进行中

- fix2：橡皮等属性面板在白板里打不开（白板渲染快照重新读取已提交工作区的工具，与按钮执行时的当前工具不一致，渲染侧工具门禁把刚打开的面板收起）——产品缺陷，已修；补全每一处提前返回的失败诊断。
- fix3：工具栏撤回等待条件用错修订号、取色器长按期间 worker 空截止也发布快照导致批次被取消（产品）、悬停提示的坐标换算不一致（产品）、深色小尺寸外沿取到在途批次（夹具）。修后外观阶段与这些用例在 10 次运行里不再失败。
- fix4：“更多 → 最小化”阶段的滑轨取点竞态与菜单等待条件（夹具）。修后首次出现完整通过。
- 稳定性（S5e-fix4 落盘状态）：连续运行至第 18 次时因影响用户使用电脑而中止——18 次中 11 次通过；失败为 `accepted appearance reaches final frame with matching hit layout`（小尺寸悬停提示一步，5 次）与 `routed mouse Down captures the whiteboard and presses the slider`（1 次）。**尚未达到连续 20 次通过的目标。**
- 注意：`--draw3-whiteboard-window-test` 会显示真实的白板窗口并尝试前台激活，不能在用户使用电脑时循环运行；后续重复验收需与用户约定时间。
- fix5（Astra，只静态写码）：小尺寸悬停提示——布局时间轴仍在走但当帧无属性变化时白板层停帧，提示计时永远开不了头（产品，已改为在门禁解除前续帧，并在交付前读取最新鼠标样本）；第 4081 行那步实为笔宽溢出弹窗，取点早于窗口尺寸恢复（夹具）；鼠标按滑轨取点未等新布局（夹具）。悬停链路加了四项自检计数（`hoverSamples`／`hoverTimerStarts`／`hoverDeadlineWakes`／`hoverSnapshots`），失败行会打印。另报告一次旧第 3989 行几何面板超时，未处理。构建通过，`InkeysHeadlessTests --no-window` 通过；开窗验收未跑（快照 `s5e-fix5-built 4a5dfbfa`）。
- 用户实测反馈：小尺寸下白板“更多”面板偏小。原因是 fix1 给弹层整体乘了小尺寸缩放比；已删去，大小尺寸都用标准尺寸（1×4、2×2 按钮），小尺寸只随“更多”按钮水平平移（主 Agent 修改 `Bar.Scene.cpp`）。待开窗抓图核对。

## S5f-2b 路由异常与故障按实例记录（Sol High）

- 三种路由异常（命中快照缺失、实例未就绪、邮箱预留失败）各自维护边沿状态：首次一条 Warn、持续不重复、恢复一条 Info，带实例前缀、`tx=` 与场景修订；只在实际 Down、状态切换与批次受理处观察，不在每帧、每包或命中查询路径上。白板窗口目标的呈现初始化、图层提交、运行期设备故障、控件光栅化失败与路由取消超时都带 `instance=whiteboard env=whiteboard` 前缀，桌面目标仍走原写法。
- 主 Agent 审查：路由、命中、批次与等待逻辑未变（`TryReserve`、`Resume` 返回语义不变）。构建通过，新增 headless 用例 `TestWhiteboardRouteLogEdges`、`TestWhiteboardPresentationFaultLog`。
- 未处理（报告列出）：既有 `[Draw3Diag][present]` 的 `target` 字段在白板路径仍可能写 `Drawpad`，靠新前缀辨认。

## 开窗验收（2026-12-04 午，用户同意运行）

- 抓图：给 `light-regular-theme`、`dark-compact-more`、`dark-compact-theme` 三步加 PNG 输出名；断言 “compact pager popup is smaller than the regular popup”（fix1 依旧要求加的）改为 “compact pager popup keeps the regular popup size”（高度差 ≤ 1 DIP）。主 Agent 逐张查看：小尺寸“更多”面板（约 150×118）与主题面板和大尺寸同尺寸，文字、配色、贴底间隙正确，水平随小尺寸“更多”按钮。
- `--draw3-whiteboard-window-test` 连续 20 次（快照 `s5e-fix6-base 6ade4500`）：**15 次通过**。失败：小尺寸悬停提示 2 次（新计数显示提示已画出 39–94 批，随后消失，`hoverSamples` 多于注入次数）；设备恢复后取点仍用旧布局（客户区 192×128，点在 (310,57)）2 次；设置窗口在白板 → PPT 切换后位置变化 1 次（S4 用例）。前两类交 S5e-fix6（Astra），第三类待观察。

- 变异验证（通道 B，基线 `6ade4500`，均已还原并逐文件核对哈希；`mutate-s5final.py`）：
  1. 删 T5b `controlsHost->Withdraw()` → `restore shows an empty controls layer at T3 and never composes a frozen control version` 失败，**抓到**（S5d 时未抓到的那条，已补齐）；
  2. 小尺寸“更多”弹层变矮 → `compact pager popup keeps the regular popup size` 失败，抓到；
  3. 形状编辑障碍改读并集外框 → 连续两次都在 `a rejected controls batch retries exactly once in either synchronization order` 一步取不到按钮点（line 4521，`click` 辅助），稳定失败，抓到（比 S5d 时的障碍断言更早暴露）；
  4. 白板控件拒收全部按下 → `select eraser for appearance` 失败，抓到。
  - 原 S5d 变异 1（重建时仍受理命中）对应代码已在 S5e 重构，改由夹具 `retryOrder` 两种同步顺序覆盖，不再单列。

## S5e 修复第 6–9 轮（开窗验收期间）

- fix6（Astra）：白板实例每收到一份相同的输入快照都会重新点亮按钮悬停高亮（本应 5 秒淡出），控件层因此持续出帧（产品，已修，只作用于白板实例）；悬停一步屏蔽非测试鼠标样本（夹具）；所有取点改为等准入、核对命中版本／休眠／点在窗内。主 Agent 修正一处重名编译错误（`eraser` → `eraserPoint`）。
- fix7（Sol）：窄窗 192×128 时左翻页比窗口宽、“更多”在窗外，双指手势改在设备恢复后放宽到“左翻页放得下、右翻页仍撤下”的宽度再做，并加前置断言（夹具，主 Agent 裁定）。主 Agent 修正 `ButtonGapDip` 未限定命名空间。fix6 + fix7：**20 次 19 次通过**。
- fix8（Astra）：外观阶段偶发窗口被恢复成显示器尺寸——产品只在 `WM_DISPLAYCHANGE`／`WM_DPICHANGED` 时铺满主显示器（正常行为）；夹具在外观阶段子类化白板窗口，只把这两种消息内恰为主显示器尺寸的定位钉回 1600×640，并记录每次尺寸请求来源与调用地址。
- fix9（Astra）：`ContactInputCoordinator::PublishMove` 写入期间同代接触被认领时回执 false（产品竞态，已修为回执成功并唤醒；规范 `input-and-ink.md` 已补）；`sendContact` 失败时打印接触的路由／认领／终态与拒收原因。

## 收尾验收（2026-12-04 午后）

- fix9 状态（通道 B，与主仓库最终树 `step3-final-candidate f660c9a3` 代码逐文件一致）：`--draw3-whiteboard-window-test` **连续 20 次全部通过**；`InkeysHeadlessTests --no-window` exit 0（683 s，无 FAIL）。主仓库完整构建 EXIT=0。
- 收尾全量自检 61 项（清单 `%TEMP%\inkeys-codex\step3\final-gate-tests.txt`，排除基准、崩溃子进程、改桌面快捷方式与手动转储类）：60 项 exit 0；`--draw3-whiteboard-window-test` 在 S4 旋转缓冲用例报 `sentinel remained occluded`。同时 `--window-contract-only` 6 条置顶类失败（与此前环境相关的那组不完全相同）。**核实当时电脑已锁屏（`LogonUI` 在运行）**，窗口不可见导致 DXGI 遮挡与置顶判定失败，这两项待解锁后重跑确认。

- 实跑日志核对（fix9 20 次之一）：`[WhiteboardControls][route]` 每个失败恰配一个恢复；白板故障前缀实际输出如 `instance=whiteboard env=whiteboard Draw3 presenter runtime failed. HRESULT=0x887A0005`（设备丢失注入）、`... DirectComposition layer submission failed. HRESULT=0x80004005`（提交拒收注入）。发现每次正常进入白板都打一对 `instance-not-ready failed/recovered`（解冻时 worker 尚未发布首份快照，属正常过渡），主 Agent 改为解冻时只记恢复（`Draw3.WhiteboardControlsHost.cpp` `Resume`），规范同步；主仓库重建 EXIT=0（快照 `step3-final-built 2d14611b`）。

## 待做

- 无。解锁后（14:15）用主仓库最终程序重跑：`--draw3-whiteboard-window-test` exit 0，且正常运行不再出现 `[WhiteboardControls][route]` 日志；`--window-contract-only` 失败 5 条，与此前登记的环境相关基线完全相同（S1 四条设置窗口置顶断言 + `leave T5a keeps visible drawpad-owned setting above both canvases`）。
