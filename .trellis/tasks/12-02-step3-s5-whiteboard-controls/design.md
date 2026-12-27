# S5 技术设计：主栏实例化与白板控件层

基线 `8bb70ad2`；前提：S3（Draw3 D2D、UI3 工厂来源、层模型、目标输入路由、形状编辑层）、S4（白板窗口、不透明呈现器、切换事务的产品侧）已完成。行号只供定位。现状见本任务 `research/s4-s5-whiteboard-window-controls-current-state.md`（“S5 调查”）与父任务 `research/step3-whiteboard-ui-bar-current-state.md`（“UI 调查”）。2026-12-02 经三轮 Codex 只读审查后整体改写，正文即为定稿。

## 0. 分阶段

S5a 主栏运行状态与场景事实收进实例（桌面行为不变）→ S5b 渲染协调器与宿主接口按实例化、预览迁移 → S5c 输入按实例与动作身份 → S5d 白板宿主：控件层光栅化、D10 布局、翻页与菜单 → S5e 白板输入路由 → S5f 删除位置选项、诊断、规范。S5a–S5c 只改结构、不改桌面行为，各自单独提交；S5d 起白板可用。

## 1. S5a 运行状态与场景事实收进实例

- 盘点：实施开头先 grep 出完整清单写入 `research/bar-globals-inventory.md`（以 S5 调查 §2.2 为起点），每项归类为“实例运行状态”“按环境的场景事实”“进程级共享（D9 工具与笔属性、配置）”。
- **实例运行状态** → 实例成员：`Bar.Interaction.cpp` 的指针／触摸上下文、生产者路由、取消序号、捕获所有权、待处理主输入队列、协程等待上下文、处理器作用域计数；`BarAtomic::wait/sustainFlag/renderOnceFlag`；渲染辅助读全局（`DrawStyle(state)` 读 `barUISet.barStyle` 等）。
- **场景事实按环境发布**：页内容、激光可见、撤回能力、页序号等现经桌面单例发布（`Bar.Main.cpp:551–564`），改为 Draw3 按环境（桌面／PPT、白板）发布带场景修订的快照；每个实例只订阅自己宿主所在环境的快照。只有 D9 的工具与笔属性、共享配置保持进程级。
- `clickFunc` 签名改为接收实例引用，不再写全局 `barUISet`；动作经 §3.2 的身份校验后再调用产品函数。
- 全局 `barUISet` 改为“桌面实例”的命名对象（或由宿主注册表持有）；不能一次改完的文件先用“当前实例”访问器过渡，实施结束时 grep 确认访问器只在桌面宿主内部使用。
- 做法：按文件分批、每批构建并跑主栏相关 headless 与隐藏自检；不批量正则。

## 2. S5b 渲染协调器与宿主接口

- `BarRenderLoopCoordinator` 按实例创建（离屏回调已证明可行，`Bar.RenderLoop.cpp:10245–10257`）。提交端接口 `IBarPresentSink`：
  - `UlwWindowSink`：现桌面实现（GDI 兼容帧目标 + ULW、窗口直移、dock）。
  - `ExternalContextSink`：宿主提供处于 BeginDraw 的 D2D 上下文与代次、块外框（S3 层块），协调器只画内容与调试框，不移动窗口。
  - `PreviewSink`：设置组件页（现 `Setting.ComponentEditor.cpp:173–214` 的外部上下文路径）。
- 帧驱动：桌面实例由 UI3 RenderPipeline 驱动；白板实例由 Draw3 渲染循环的层时钟驱动（S3 §6），传入 Draw3 侧的 `FrameContext`（帧时间、Draw3 D2D 代次）。`FrameResult`（Idle/Continue/Retry/DeviceLost）语义在两个驱动方中一致；白板侧“续帧”转成层的 `nextDue`。
- **白板实例的光栅化只读不可变 CPU 快照**：交互线程（UI3 worker）在实例锁内生成渲染状态快照并发布；Draw3 线程取快照后在锁外光栅化，不在锁内长时间绘制。
- 实例策略 `BarInstancePolicy{ showMainButton, layoutMode(Free|FixedBottomCenter), draggable, dockable, workspaceTrim, actionsLive }`：桌面 `{true, Free, true, true, 按工作区, true}`；白板 `{false, FixedBottomCenter, false, false, Whiteboard, true}`；预览 `{true, Free, false, false, 按页面, false}`。
- 设置预览：`BarContentInstance` 改为预览策略的实例（共享同一套内容与面板代码），保留预览特有的拖放编辑；`actionsLive=false` 时不调用产品函数、不操作真实画布。

## 3. S5c 输入按实例与动作身份

### 3.1 输入
- UI3 `HostInput`：主内容处理器改为按 `(HostId, contentInstance)` 注册多个，同一时刻允许多个活动（现单处理器注册 `UI3.HostInput.cpp:428`、注销 `:443`）；邮箱与截止时间按实例分。
- 交互协程（`BarInteractionSession::Run`）按实例运行在 UI3 交互 worker 上；多实例时同一 worker 轮询多个实例的邮箱。
- 输入信封宿主无关：`Pointer::Sample{source, device, contact, generation}` + 布局空间坐标 + 捕获令牌（抽象 `IBarCapture`：桌面实现为 HWND `SetCapture`；白板实现为“该接触已由 S3 路由认领给本实例”的记录）。现以 Bar HWND 为对象的 `GetGUIThreadInfo`、`WM_CANCELMODE/WM_CAPTURECHANGED` 处理放进桌面宿主。
- 统一命中查询 `HitTestInstance(point) -> {None, Button, Panel, Body}`：由已呈现命中快照（按钮、面板、可见区域表）组成，供白板路由在 Down 时使用；桌面仍靠 ULW 像素 alpha（不变）。
- 白板实例邮箱满足 S3 路由合同：认领 Down 时同时预留 Down 与一个终态槽，预留失败则不认领（该接触拒收至终态）；拥塞时只合并 Move，终态不丢；动作绑定原始接触代次并在执行处复核。

### 3.2 动作身份校验
- 每个动作携带“宿主 ID + 环境 + 场景修订”；执行前校验与当前环境和场景一致，否则丢弃并记 Debug 日志（防止白板邮箱里的迟到动作在回到 PPT 后改动活动页）。
- 实例注销：取消捕获、对已认领接触确认 Cancel（S3 §5.1）、排空旧代动作、唤醒正确的宿主；白板实例在离开白板事务的 T0 冻结、T5 注销或休眠。

## 4. S5d 白板宿主与控件层

- `WhiteboardControlsHost`（Draw3 控制器持有，白板目标存在时有效）包含：白板主栏实例（白板策略）及其弹出面板、左右翻页 `BarPageSurface` 两个实例（从 PageControl 的白板形态迁出；PageControl 只保留 PPT 形态）。**形状编辑**仍是 S3 的独立“形状编辑层”（位于控件层之下，D15 层树：画布视图 → 形状编辑层 → 控件层 → 光标层），不是控件层里的一块；白板宿主只负责把它挂到白板目标并提供避让障碍。
- 光栅化：每个控件对应 S3 控件层的一块（主栏一块，面板按需另块，翻页左右各一块），用 Draw3 D2D 上下文经 `ExternalContextSink` 画入；块容量按内容扩展；按 S3 层时钟与工作单元调度。
- 布局（D10）：
  - 主栏：内容宽 `W`，居中底栏，`x = (screenW - W)/2`；
  - 左翻页贴左下、右翻页贴右下，固定，均不可拖动；
  - 主栏与右翻页重叠：隐藏右翻页；与左翻页仍重叠：主栏 `x = leftPager.right + gap`，允许右侧超出屏幕；
  - 布局在主栏内容宽或屏幕变化时重算，不随画布平移。
- 形状编辑避让：白板中障碍来自同一层树的主栏层块（已提交版本），不读桌面 Bar HWND。
- 白板页快照与主题：现由 `Whiteboard` 模块发布给 PageControl（`PublishPageSnapshot` 等），改为白板宿主在 Draw3 线程直读控制器状态；`Whiteboard` 模块剩余职责收口或删除。
- 更多菜单：关闭 → S4 关闭事务；最小化 → S4 最小化事务（PPT 中也允许，D8）；主题 → 控制器主题命令（同线程）。

## 5. S5e 白板输入路由

- 白板窗口上的 RTS／WM_POINTER／鼠标都进入 Draw3 输入层（S2 输入附着），经 S3 的 `TargetInputRouter`。S5 为白板目标注册命中提供者，按层树从上到下询问：主栏面板 → 主栏 → 左右翻页 → 形状编辑（S3 注册）→ 兜底画布视图。
- 被认领的接触按 S3 §5.1 的“已路由”合同交付（有序 Down/Move/Up|Cancel、Down owner 固定、注销前 Cancel）；**不使用拒收观察通道**。主栏与面板的提供者把事件投递到主栏实例邮箱（§3.1）；翻页在绘制线程同轮直接调用 `PointerDown/Move/Up/Cancel`；未被认领走画布（现有准入、掌触、续接规则不变）。
- 鼠标：`WM_MOUSEMOVE` 悬停经路由送达命中的控件（主栏悬停；边缘光标光需要时在白板窗口注册 Raw Input）；按下同样按命中归属并 `SetCapture(whiteboard)`。
- 光标（D15）：白板绘制态由 S3 光标层显示画布光标（控件上也显示）；移动模式用系统光标（S4 §1.2）。
- 坐标：白板窗口客户区＝主显示器像素；主栏布局坐标＝屏幕 − 显示器原点（白板实例无直移位移）。
- 触控板导航与画布平移手势只在接触归属画布时生效；移动模式下精确触控板拖动保持现状。

## 6. S5f 删除位置选项、诊断、规范

- 删除 `config.UI.Bar.Workspace.Whiteboard.{AutoDockMask, Direction}` 的设置项、读取（`Bar.RenderLoop.cpp:9849–9875` 的白板分支）、默认值与 i18n 键（20 份语言文件）；配置加载忽略旧键；PPT 同类项不动。
- 诊断：主栏日志带 `instance=desktop|whiteboard|preview` 与 `env=`、`tx=`（S2 事务 ID）与场景修订；动作被身份校验丢弃时 Debug 记一次；路由异常（命中快照缺失、实例未就绪）时记一次，不逐包。
- 规范：更新 `settings-component-editor.md`（预览实例）、`ui-pointer-session.md`（白板输入路由、主栏多实例）、`ui3-layers.md`（多实例主内容输入）、`whiteboard.md`（白板控件层与布局）、`configuration-i18n-and-assets.md`（删除的配置项与 i18n）。

## 7. 测试

- headless：三实例并存隔离（按压、展开、面板、停靠互不影响）；两实例交错输入与同号触点；实例策略（白板无主按钮、固定居中、不可拖动；预览动作不生效）；场景事实按环境订阅；动作身份校验与迟到动作丢弃；实例注销时存在待处理动作；D10 布局两级退让（多种屏宽与内容宽）；命中查询；多主内容输入注册。
- 离屏／隐藏自检：主栏在 Draw3 D2D 上下文（HARDWARE、WARP）上的像素与 UI3 设备结果对照；`--draw3-whiteboard-window-test` 扩展控件路由：控件区接触不落墨、画布区接触落墨、主栏按钮动作生效、更多菜单关闭／最小化走事务；颜色、撤回、面板动画与高频书写并发。
- 回归：主栏全部既有 headless 与隐藏自检、设置组件页用例（`setting_design_tests` 导航用例若受影响按记忆先单跑定位）、形状编辑、PPT 翻页控件。

## 8. 风险

- S5a 改动面最大（约 296 处引用与交互协程）：分批提交、每批门禁；桌面行为不变以既有大量主栏用例为证据。
- 白板实例渲染在 Draw3 线程、交互在 UI3 worker：只经不可变快照交接，渲染侧不在锁内长时间光栅化。
- 主栏动画光栅化占用 Draw3 帧预算：S3 §6.3 工作单元与保底调度。
- 主栏依赖 HWND 语义的细节（捕获、取消、全局鼠标 hook 轮询 `PollGlobalMouseInput`）在白板宿主下的对应物需逐项确认，遗漏会表现为卡住的按压状态；以路由取消、失焦、切环境用例覆盖。
