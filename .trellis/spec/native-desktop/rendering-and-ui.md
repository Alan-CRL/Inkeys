# Rendering and UI

本页区分 `【直接确认】`、`【合理推断】`、`【待确认】` 和 `【历史/兼容】`。图形实现是按窗口分流的；“仓库用了 D3D11”不等于所有窗口或 ImGui 都使用 D3D11。

## UI 路由与后端分工

| 区域 | 当前选择关系 | 图形/呈现链 | 直接证据 |
| --- | --- | --- | --- |
| `Inkeys.UI.Bar` | `【直接确认】` `IdtMain.cpp::wWinMain` 无条件启动 UI3；不存在 UI2/UI3 运行时分支 | `Inkeys.UI.RenderPipeline` 的共享 D3D11 WARP epoch 提供 DXGI/D2D device；Bar 是独立客户端，经自己的 device context、GDI interop 和 `UpdateLayeredWindowIndirect` 呈现 | `IdtMain.cpp`、`Inkeys/Inkeys/UI/RenderPipeline/RenderPipeline.*`、`Bar.RenderLoop.cpp` |
| 传统 `IdtFloating` | `【历史/兼容】` 源码暂存但在 `Inkeys.vcxproj` 中为 `None`，生产代码不得 include | 不参与产品编译 | `Inkeys.vcxproj`、`Inkeys.vcxproj.filters` |
| 设置窗口 | `【直接确认】` 当前主工程编译的唯一 ImGui renderer 是 DX11 | Dear ImGui Win32 + ImFluent 生成标准 `ImDrawData`，复用共享 WARP D3D11 device/immediate context；Setting 常驻 ImGui context、backend、字体和图片 SRV，仅在可见时持有独占 discard swap chain/RTV | `Setting.Base.cppm::CreateDeviceD3D`、`Setting.cpp` 中 `RenderSettingFrame`、`Inkeys.vcxproj` |
| 主画板 | `【直接确认】` Draw3 已接管 Window Service 的主 Drawpad；选择态使用同一 Host 的 presentation-only 辅助表面 | Draw3 独立 D3D11.1 device、单一 swap chain/final backbuffer，以及主 DComp/DWM/ULW + 辅助 ULW target | `Draw3.Host.*`、`Draw3.TransparentPresentation.*`、`draw3-integration.md` |
| PPT / Whiteboard 分页控件 | `【直接确认】` `Inkeys.UI.PageControl` 独占四个 owned layered HWND；`PptBottomLeft/PptBottomRight` 在 PPT 与 Whiteboard 间连续切换布局（2026-12-03 起进入白板时这四个 HWND 随桌面覆盖层组隐藏，白板控件在 S5 才进入白板窗口，见 whiteboard.md） | 与 Bar/Setting 共享 D3D11 epoch；PageControl 独占四套 BarPageSurface/device context/target/GDI interop，PPT 与 Whiteboard 只发布状态和业务回调 | `Inkeys/Inkeys/UI/PageControl/PageControl.*`、`Inkeys/Inkeys/UI/Ppt/Ppt.*`、`Inkeys/Inkeys/UI/Whiteboard/Whiteboard.*` |
| 独立白板窗口 | `【直接确认】` 第一次进入白板时由 Window Service 按需创建（`WindowRole::Whiteboard`），关闭白板时销毁；与桌面／PPT 覆盖层互斥显示 | Draw3 的不透明呈现会话：composition `FLIP_SEQUENTIAL`、HWND flip 或 Win7 `SEQUENTIAL`，背景与墨迹同帧（见 whiteboard.md 选路表） | `Window.Whiteboard.inl`、`Draw3.TransparentPresentation.*`、`Draw3.Background.cppm` |
| 定格（放大镜） | `【直接确认】` Window Service 统一创建放大镜宿主与子窗，定格画面由放大镜窗口显示；原冻结帧窗口与 `IdtFreezeFrame.cpp` 已于 2026-12-03 删除 | Magnification API | `IdtMagnification.cpp` |

`Experimental.Inkeys3.UI3` 名下的 Animation、EdgeLighting 和 Debug 仍是 UI3 功能配置，不是路由开关。旧路由 JSON key 只能清理，不能恢复读取或写入。

## D3D11 WARP、D2D 与 DWrite

`【直接确认】` `Inkeys/IdtMain.cpp::wWinMain` 调用 `Inkeys::UI::RenderPipeline::Initialize()`。`Inkeys.UI.RenderPipeline` 依次：

1. 创建 multithreaded `ID2D1Factory1`；
2. 创建 shared `IDWriteFactory`；
3. 默认以 `D3D_DRIVER_TYPE_WARP`、`D3D11_CREATE_DEVICE_BGRA_SUPPORT` 和 feature level 11.1/11.0 创建 D3D11 device；Windows 7 运行时以 `E_INVALIDARG` 拒绝包含 11.1 的列表时仅重试 11.0；
4. 取得 `IDXGIDevice`；
5. 由 D2D factory 创建 `ID2D1Device`。

共享对象使用 `Microsoft::WRL::ComPtr`。默认 epoch 为 WARP；`PrepareBackend`/`CommitPreparedBackend` 为以后显式选择 Hardware 提供帧边界切换入口。只有唯一渲染线程可以发布新 epoch；初始化失败路径逆序 reset 已创建对象。

`【直接确认】` 消费者并不相同：

- `DeviceEpoch` 由 Bar、PageControl 四个分页客户端和 Setting 共用；每个客户端仍持有自己的 D2D device context、target bitmap 和 GDI interop，共享底部 HWND 只有 PageControl 一个呈现所有者；
- `SharedAssets` 中的 D2D 1.1 factory、DWrite factory/font collection 被 Bar/PPT 文字资源使用；
- Setting 借用同一 D3D11 device/immediate context；ImGui context、Win32/DX11 backend、字体和图片资源从 `Initialize()` 到 `Shutdown()` 常驻，discard swap chain/RTV 仅在窗口可见时存在；
- 主画板不是 D2D target。

`【直接确认】` `IdtD2DPreparation.*`、旧图形全局和 `Inkeys.UI.RenderScheduler` 已从产品工程移除。新增 Bar/PPT/Setting/Whiteboard UI 图形资产必须沿用 RenderPipeline 的共享生命周期；Draw2 不因本合同自动迁移；白板背景由 Draw3 在画布交换链里绘制，不是 RenderPipeline 客户端。

## `Inkeys.UI.Bar`

`【直接确认】` `Inkeys/Inkeys/UI/Bar/` 是悬浮栏产品层：`Bar.State`、`Bar.Atomic`、`Bar.Theme`（产品主题来源）、`Bar.Button`（产品按钮元数据与主栏缺省值包装）、`Bar.Layout`、`Bar.RenderLoop`、`Bar.Interaction`、`Bar.Initialization`、`Bar.Main`、`Bar.Zoom`、`Bar.Scene`（翻页与形状编辑场景）等文件组织主栏状态、内容与业务动作。通用的动画值、图元、主题状态、文字格式、内容绘制器、标准按钮、列表、面板、光照、取色器、帧目标/帧事务与输入接入已迁到 `Inkeys/Inkeys/UI/UI3/`（模块 `Inkeys.UI.UI3`），分层与宿主合同见 [ui3-layers.md](ui3-layers.md)。

`Bar.RenderLoop.cpp::BarUISetClass::Rendering` 把 Bar 注册为共享 UI3 调度器客户端。Bar 持有一个 GDI 兼容形态的 `UI3::FrameTarget`（从共享 D2D device 创建 device context 和 BGRA premultiplied target bitmap）；单帧入口经 `UI3::FrameTransaction` 完成 `GetDC` → `UpdateLayeredWindowIndirect` → `ReleaseDC` → `EndDraw` 并提交计算出的脏区，idle 等待与最多 60 FPS 节拍由共享调度器统一负责。主栏内容绘制集中在 `BarRenderLoopCoordinator::DrawMainBarContent`，它只依赖传入的绘制器、设备上下文与 `FrameCoordinateMapping`。

### 公共按钮、固定面板与多目标事务

- 主栏 Main/MainMore 与分页分别持有 `BarButtonListClass`；通过稳定 `Snapshot`、`ResolveBarButtonListLayout`（Main/GroupedGrid/SingleRow）、`ConfigureButtonVisualTargets`、`AdvanceButtonVisual` 和 `DrawButtonVisual` 消费同一套生产能力。固定属性保留字段/数组，使用 `ButtonVisualParts` 和固定按钮 helper；不引入通用节点树。
- `BarAttributePanelMotion`、`ResolveBarAttributePanelFrame`（现为 UI3 `UiPanelMotion`、`UiResolvePanelFrame`，Bar 保留类型别名）管理既有属性与白板两个面板的目标、回弹及父级继承；同批次使用 `FrameContext::frameTime`，同一按钮每帧只推进一次。Idle 后首帧 dt=0，后续沿共享 `FrameAnimationClock` 推进。同布局的页码/主题更新只处理对应字段、缓存测量与脏区，不重新设置其余按钮或重置进行中的布局目标；同透明度目标保持幂等，显式零时长仍可完成未结束的运动。
- `UIRenderingServices` 显式提供字体与必要状态，分页 renderer 不构造伪 `BarUISetClass`。每个目标保留独立 context/bitmap/SVG/字体缓存，共享设备 epoch。固定面板透明度使用有界 `PushPanelOpacity`，不为每个子按钮叠整幅透明层。
- `FrameTransaction` 构造时在 Clear/绘制前设置 dirty clip；`FinishDrawCommands` 在 GetDC 前退出裁剪；GetDC、ULW、ReleaseDC、EndDraw（`FrameTransactionResult::PixelsCommitted()`）及必要 HWND 几何交接全部成功后才消费 damage、发布命中和映射。资源/容量重建必须完整重画当前 viewport，不能沿旧局部脏区向空位图提交全窗。
- 公共 Shape/Word/标准按钮可以在当前设备脏区之外保守跳过绘制；范围必须包含当前变换、缩放、按压及光效边缘。未知自定义内容、无效范围和需要完整 SVG 验证的路径保留原调用。真实部分/完整 BGRA 对照与生产 cull 计数必须同时证明正确性和实际生效。
- backing capacity 可以保留历史峰值；菜单关闭后 drawClip、清理和提交按当前实际区域裁剪。稳定帧不持续唤醒，不重复创建 SVG/字体/圆角资源。光照通知只唤醒受到旧/新光源影响的目标，订阅者销毁与通知采样必须共用生命周期保护。
- 既有主栏交互 worker 统一消费主栏及分页有界 FIFO。Move 可相邻合并，Down/Up/Cancel 保序；捕获身份含窗口/指针/按钮。手势等待为可续接状态，不运行嵌套阻塞泵。输入只发布反馈，动画由 render owner 应用；COM、文件和确认对话框走业务续接。
- 原生 Down 必须在标准化入队前建立捕获并冻结唯一票据；逻辑手势按已准入的 Down 处理，属性 Start 不因原生 Up 提前到达而拒绝快速点击，也不重新夺取捕获。延迟 Stop/取消/释放只能携带本手势票据，由 owner 核对释放。原生已处理的取消只清逻辑状态，不再次投递捕获释放。
- 队列溢出保留各注册目标最后准入的精确捕获元数据，取消屏障完成前拒绝新事件；被拒的 Down 由 owner 立即释放自己的票据。尚未被 worker 消费的 Down、卸载注册、异常回调及 Cancel 后新接触均需回归；不能用通配释放清理后来取得的捕获。
- 共享输入业务队列有界且有序，阻塞组件由单一 STA drain 执行；退出先请求可取消对话框的 `std::stop_token`，再排空已接受的保存，取消尚未启动的外部动作。可取消对话框按隐藏、恢复 owner、join 清理；不得用分离线程或丢弃请求来绕过退出屏障，可取消请求失败不能转为无法取消的系统 fallback。
- 命中只读取最近成功呈现的不可变快照。主栏按钮/固定形状与底栏映射纳入同一 serial 提交；分页命中与 workspace/session/page 门禁同批发布。退场菜单保持绘制但禁用按钮，已呈现快照区分主体与 popup 背景；PPT 背景拖动只接受主体，仍可见的 popup 继续阻挡墨迹。业务身份变化但视觉没有变化时，仍通过现有 forceFullPresentation 完成真实且可重试的提交；不能无提交便确认新身份，也不从 render 额外安排冗余 wake。失败帧保留旧快照和待绘制 dirty，不得提前允许新页交互。

### 定格状态机合同

`Inkeys.UI.Freeze` 是定格业务状态的唯一所有者。普通绘制、选择和工具按钮切换不清除或恢复定格；独立ClickThrough与Freeze互斥，进入穿透关闭定格；再次点击穿透按钮保留墨迹并恢复记住的Pen/Shape/Eraser，定格继续关闭。穿透时点定格则恢复记忆工具后开启定格，不恢复旧定格状态。PPT或Whiteboard进入时关闭并标记不可用；不可用定格按钮从主栏隐藏，退出工作区只恢复可用性，不恢复进入前状态。放大 API 支持是独立能力位 `Freeze::IsSupported()`（2026-11-21 阶段 A2）：默认假，`IdtMain` 在放大镜窗口组创建结果确定后（主栏初始化前）按 `magnificationCreateReady` 发布，`ShutdownMagnifierWindow` 清除；不支持时按钮照常显示、A2 布局不变，状态固定 `Disable`，`Toggle()` 拒绝进入（已激活仍可关闭），按钮与快捷键入口直接拒绝且不改变任何模式。`Magnification.dll` 在全部配置均为延迟导入（WinPE/Wine 可能没有），`PrepareMagnifierWindow` 只从 System32 加载并在进程生命周期内保留该模块。合并式/分离式的尺寸与显隐见[选择与穿透合同](configuration-i18n-and-assets.md#选择与穿透操作模式合同)。主栏Clear空页且已Selection时使用同一 `Disable` 和 `ButtonDisabledContentOpacity`，不参与悬停/按压/点击；空页仍在绘制或穿透工具时保持可点击以进入Selection。

以下仅是对现有 Bar 的 `【合理推断】` 修改约束，不适用于所有窗口：

- 保持 target/current 动画状态与最终绘制值的现有分工；
- 状态变化需要触发现有渲染唤醒/脏区路径，静止时避免无意义刷新；
- 维持 premultiplied alpha 语义；
- `GetDC/ReleaseDC`、`BeginDraw/EndDraw` 在成功与失败路径成对；
- 不在没有线程安全依据时跨线程传递 device context/target。

### 主栏按钮统一状态派生合同

- 范围为主栏A1/B/A2与运行时Pierce/More/Divider。配置/注册基础尺寸、用户可见性、成员顺序是输入；运行时有效size/hide/业务Selected/Disable与相关内容由StateUpdate单一计算/应用入口给出。不同业务事件不能直接覆盖有效字段，组件Load后所有特殊/普通按钮均一致化，不能只修Freeze或只补Recall。
- 工具、内容、Whiteboard/PPT/Freeze可用性、RecallView、fold/More状态按同组快照计算。内容缓存只抑制重复内容动画，不抑制尺寸/显隐重投影；重复同状态不重启内容或几何动画。 Recall的view与所选锚点可见性在网格锁内捕获到帧对象，主栏颜色和历史属性Advance显式使用同份帧值，不在解锁后重新读全局view或有效hide拼接旧目标。
- Recall保持3秒steady_clock保护、接受命令前事实、灰色点击延期及popup身份；灰色表观不能以通用Disable拦截所有点击而丢弃延期资格。事件持Recall锁只更新state/deadline，锁外请求；不能在该锁或Draw3回调内盲目同步整套UI更新。
- 列表重建与投影使用短而明确的同一串行边界。不得持该锁跨D2D呈现、Window Service/SetWindowPos/owner等待；UpdateRendering(false)轻请求与timer不能等待可能同步等待owner的渲染锁。面板Close归位等可重入副作用与纯投影分开，避免锁内Close重新取得Recall/更新锁。
- 主栏布局失效必须比较稳定成员身份/顺序、有效size/IsVisible以及隐藏成员锚点语义，不能只比较总宽度。等宽的两枚2×1与单枚2×2、成员替换/顺序变化仍进入现有统一批次；扩张曲线继续由实际宽度决定。Selected/Disable、文字/颜色、hover/emph/pressScale/动画val不属于几何指纹。
- Freeze 在 PPT/Whiteboard 不可用时仅设置 hide，保留同一 List 身份/顺序；收窄时复用 `AnchorHiddenBarButton` 按本帧前一可见成员的目标加入现有布局批次，不保留旧右侧坐标或另写动画。退场成员先绘制，可见成员随后覆盖，使用表现锁内取得的本帧显隐指纹决定 Z 序，不能在两次绘制遍历之间重新读取实时 hide。
- `Inkeys.UI.Bar:MainContent` 是真实主栏与设置预览共用的内容编排层，负责投影、内容样式、批次（含 CanJoin 与后半程重开）、按钮/底板/More 目标写入、隐藏锚点和悬停提示策略。它由宿主显式传入数据、动画状态与服务，除主题读取外不得依赖 `BarUISetClass`、`BarRenderLoopState` 或全局主栏状态。实栏继续在原帧阶段调用并持有命中、脏区、主按钮、停靠、换边与属性面板。统一业务入口不得 SetDirect 跳过动画。改动涉及实栏内容编排时在共享层实现，运行 `app.exe --tool ui3-trace <dir>` 并对 `Build/ui3-trace/base` 逐帧逐值比较，连同 golden 逐字节门禁一起验证。预览合同见 [settings-component-editor.md](settings-component-editor.md)。
- 真实Bar无窗口回归须调用RegisterBuiltInComponents/SyncLegacyExtensionButtons/Load/UpdateRendering与生产timer/state入口：相同业务styleKey下Separate绘制增删组件仍为Pierce上2×1/Freeze下2×1；覆盖0/1/2/3+组件及overflow、模式/内容/PPT/Whiteboard、历史期限与精简态、等宽转换/动画中途/重复刷新。源码合同只作补充，不以复制逻辑或字符串替代真实生产调用；未启动Draw3 Host/HWND时不能声称验证Accepted命令或系统WM_TIMER投递。
- 悬停/按压只经对账（2026-12-08，任务 12-06 B）：交互侧只写请求（按钮对象上的 `hoverPressRequest`、独立目标请求数组、取色器内部请求、悬停提示请求），在 `BarUISetClass` 的同一把请求锁内写；渲染当前树的线程在帧首 `ReconcileHoverPress()`（桌面 `RenderFrame` 顶部、停放与一切早退之前；白板 `RenderExternal` 的 `updated` 块内）锁内一次读出全部请求快照、锁外经 UI3 对账对象派生视觉，顺序为悬停提示 → 取色器内部 → 独立目标 → 全部可复用按钮（`GetReusableButtons()`，含已移出布局的复用对象）。禁止交互线程直接调用 `Start/StopButtonHoverVisual`/`SetButtonPressedVisual`，禁止新增闭包式视觉投递或各自的 `appliedHover_` 对账。交互逻辑判断“谁被按下”读请求按下位，不读渲染视觉字段 `emph`。

### Undo/Redo 属性与 3 秒布局保护合同

#### 1. Scope / Trigger

修改 UI3 主栏 Recall/Redo、属性弹窗命令身份、Draw3 历史可用性显示或相关布局/颜色动画时适用。

#### 2. Signatures

`Inkeys.UI.Bar.RecallChrome` 提供生产纯策略：

~~~cpp
RecallChromeState ApplyRecallChromeCommandResult(RecallChromeState state,
    bool redo, RecallHistoryAvailability clickAvailability, bool accepted) noexcept;
bool RecallChromeNeedsIdleRestart(RecallChromeState before, RecallChromeState after) noexcept;
RecallChromeView ResolveRecallChrome(RecallChromeState state, bool compactSelection = false) noexcept;
// 历史按钮复用 RetargetButtonInteractionVisual 的主题与统一禁用透明度。
~~~

`BarUISetClass` 的 `NoteRecallHistoryAvailability`、`PollRecallChromeIdleTimer`、`AdvanceRecallChromeIdle` 和既有 `ArmRecallChromeIdleDeadline/Timer` 负责发布与唤醒；`RetargetButtonInteractionVisual` 可接收 `std::optional<COLORREF>` 最终内容颜色，省略时保留原主题行为。

#### 3. Contracts

- Draw3 真实 `canUndo/canRedo` 只控制即时可用性与颜色。当前 `layout` 独立锁存，静止目标为两者可用时上 Redo/下 Undo 的 2×1、仅 Redo 可用时 2×2 Redo、Redo 不可用时 2×2 Undo。
- Recall业务事件/计时器只更新历史状态、期限与通知；Undo/Redo最终有效size/hide由主栏统一状态派生入口应用，不得在Load、事件、idle或PresetHoming中另套第二投影。主栏 2×2 Redo 点击没有新增按钮，应保持原单列宽度。该入口使用同组工具/内容/工作区与RecallView，非白板空页Selection精简门禁优先隐藏两按钮，不能被3秒保护、待调整或timer重新显示；不清除历史保护。到期结算与唯一投影必须在该帧目标宽度/布局批次扫描前，不能动画末尾再改变有效尺寸。
- 主栏 2×1 点击进入所点命令的 2×2 交互及相反命令弹窗。已有展开交互内的命令点击保持主栏/弹窗身份，并延长最后一次点击后的 3 秒保护。
- 属性面板的同一 `RecallChromeView` 快照须选择当前 2×2 主栏 Redo/Recall；所选按钮同时用于 `IsVisible()` 关闭门禁、几何继承和弹窗锚点。隐藏的另一命令不能触发 `Close`。
- 点击前在原互斥边界取可用性快照；发布命令后只在 `CommandResult::Accepted` 时确认展开。异步执行末步导致可用性耗尽，不能反过来拒绝本次已接受点击的反馈。
- `Dismiss/ReturnToDesktop/SuppressPopup` 只关闭面板，保留布局与期限。没有点击的可用性变化也保存 `pendingLayout`，从目标变化起等待 3 秒；同目标逐帧读取不得重启期限。目标回到当前布局时可取消无点击等待。
- 期限使用 `steady_clock`，主栏 idle 时以既有 `WM_TIMER` 唤醒；有 hold 和无 hold pending 都须被唤醒。不得累加会在 idle 停止的动画 dt 来判定 3 秒。
- 禁用或发布失败不发送成功点击反馈；若已有待调整布局，点击仍延长保护，保持关闭面板的关闭状态。无 pending 时无效点击不启动新交互。
- 主栏 Redo 时属性按钮必须为 Undo，反向对称；属性按钮不在主栏注册表，必须自行推进 icon/name 的 `AdvanceContentTransition` 并保持续帧。身份切换以已有 `InitializationFromResource`（SVG val/tar 同步、取消旧内容动画、缓存失效）和 `SetStringImmediate` 同帧提交显示及 preset，避免旧内容与新动作混配。同身份普通内容更新继续使用原动画。
- 主栏 Undo/Redo 与弹窗历史按钮的不可用效果统一使用主题 `TextPrimary` 和 主题禁用透明度（Dark `ButtonDisabledContentOpacity=0.30`、Light `0.45`，经 `GetThemeDisabledContentOpacity()` 解析），与 Clear/Freeze 相同；可用性仅从当前透明度双向过渡，保护时序、点击决策与布局不变。各尺寸分支与交互 helper 每帧提交同一最终目标，不能先回到完整透明度再降低。

#### 4. Validation & Error Matrix

| 场景 | 必须行为 |
| --- | --- |
| 最后一次 2×1 Redo 在 Publish 后耗尽 | 仍为 2×2 Redo + 弹窗 Undo，Redo 变灰，3 秒空闲后才调整 |
| 展开的主栏/弹窗连续交替点击 | 单步命令，位置身份保持，计时从最后点击开始 |
| 灰色按钮继续连点 | 不发布禁用命令，仅延期已有保护，不新开弹窗 |
| 无 hold 的历史可用性变化 | 即时变色，保存待调整目标并等待 3 秒 |
| 其他属性/绘制/工作区切换 | 可立即收面板，不能立即更换受保护几何；键盘操作已移除（2026-11-15 第十一轮，仅保留全局快捷键与 PPT 转发） |
| 相同透明度目标逐帧重复设置 | 动画正常收敛，反向从当前显示透明度开始 |
| 空页Selection且主栏收窄，历史仍有hold/pending | Undo/Redo隐藏且不可命中；计时器到期不重新显示，退出精简态仍沿原历史布局 |

#### 5. Good / Base / Bad Cases

Good：末步前快照认可已接受点击，后续耗尽只改颜色；Base：灰色 2×2 Undo 在无待调整目标时点击无新交互；Bad：关闭面板直接清 hold，或 `Resolve` 从实时 availability 推导几何，或同帧正常色/灰色反复 retarget。

#### 6. Tests Required

`python Tests/run.py --all` 中既有 Recall 测试须覆盖 2.99/3 秒、异步末步事件顺序、popup 身份、连续/灰色点击延期、无 hold pending 的重定向与取消、关闭/绘制/工作区保护；透明度须使用统一禁用常量和真实动画，断言中间帧、反向连续与终态，并确认弹窗接入公共视觉 helper。既有测试另检查 `RecallAttribute::Advance` 生产源码的单快照、当前主栏锚点门禁及几何接线，需从仓库源码可访问的位置运行。完整 `InkeysRepo.sln Debug|ARM64` 验证生产入口与 helper 编译接线；纯策略、源级断言与编译均不替代实际 D2D/HWND 定时唤醒及交互视觉验收。

#### 7. Wrong vs Correct

Wrong：`Publish(Redo) -> Close/Refresh -> 读取已耗尽 canRedo 拒绝展开`；Correct：保存点击前可用性，发布成功后用该快照确认交互，再以最新事实更新颜色。Wrong：一帧先正常色、后禁用色；Correct：先解析最终目标，所有调用路径提交同一目标。

### UI3 idle 唤醒动画时钟合同

#### 1. Scope / Trigger

修改 Bar 渲染线程的 idle wait、唤醒、失败退避或动画 `dt` 计算时适用。该合同防止把真实休眠时长计入唤醒后的第一帧动画。

#### 2. Signatures

~~~cpp
class FrameAnimationClock
{
public:
	double Tick(Clock::time_point now = Clock::now()) noexcept;
	void Rebase(Clock::time_point now = Clock::now()) noexcept;
	void SuspendForIdle(Clock::time_point now = Clock::now()) noexcept;
};
~~~

#### 3. Contracts

- 动画时钟使用单调时钟；`Tick()` 对非有限值或负值返回 `0`，并将活动帧 `dt` 限制到 `[0, 0.05]` 秒。
- Bar 回调确认无可见工作并返回 `Idle` 前调用 `SuspendForIdle()`；下次实际回调的 `Tick()` 先记录原始间隔用于诊断，但动画 `dt=0`，再下一帧按实际间隔推进。共享 Scheduler 统一等待，不能把其他客户端的回调当成 Bar 动画帧。
- `UiAdvanceAnimation` 对合法活动 Value/Color/Pct 的 `dt=0` 保留当前值、目标和活动状态；显式 `forceReplace`、Once、无效数据及关闭动画的即时替换仍优先。SVG/Word 内容关键帧在动画开启且 `dt=0` 时保留目标，在动画关闭时即使 `dt=0` 也要同帧提交目标，不能留一帧旧内容。
- present/device 失败的 `WaitUntilGenerationChange()` 退避、普通 60 FPS pacing 和连续动画帧不得 rebase，否则会冻结或缩短仍需推进的动画。

#### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 长时间 idle 后收到 UI 请求 | 首次回调 `dt=0` 且目标保持活动；第二次回调正常推进，不把休眠计入动画 |
| idle wait 因退出信号结束 | 直接停止，不再推进动画 |
| present/device 失败退避结束 | 不 rebase；保留失败等待期间的动画时间语义 |
| 时钟差为负或非有限 | 本帧 `dt=0` |
| 活动线程异常停顿超过 50 ms | 本帧 `dt` 上限为 50 ms |

#### 5. Good / Base / Bad Cases

- Good：静置数小时后点击按钮，动画从接近起点开始，不会首帧直接跳过约 50 ms。
- Base：连续 60 FPS 动画仍按相邻活动帧间隔推进。
- Bad：只依赖 `clamp(dt, 0, 0.05)`；长时间 idle 后首帧仍会固定跳过 50 ms。

#### 6. Tests Required

- headless 用可注入时间点模拟活动帧、长时间 idle、`SuspendForIdle()` 和唤醒后两帧；Value/Color/Pct 分别断言 `dt=0` 不完成，关闭动画时仍即时完成。
- 完整构建 `InkeysRepo.sln` 的 `Debug | ARM64`；手工检查长时间静置后的首次展开、属性面板和粗细预览动画。

#### 7. Wrong vs Correct

~~~cpp
// Wrong：报告 Idle 时只重基准，下一次回调仍把休眠限幅成 50 ms。
clock.Rebase();
return FrameResult::Idle;

// Correct：记录 Idle 边界，让首次真正回调消耗休眠时间而不推进动画。
clock.SuspendForIdle();
return FrameResult::Idle;
~~~

### UI3 共享串行调度器合同

#### 1. Scope / Trigger

新增或修改 Bar、启动预览、PageControl 四个分页 HWND、Settings、请求唤醒、动画续帧、target/device 失败恢复或渲染线程退出时适用。当前固定顺序为 Bar、启动预览、PPT 底部左、PPT 底部右、中部左、中部右、Settings；原 Whiteboard Freeze 客户端已于 2026-12-03 删除。

#### 2. Signatures

~~~cpp
enum class Client : std::uint8_t {
	Bar, StartupPreview, PptBottomLeft, PptBottomRight, PptMiddleLeft,
	PptMiddleRight, Settings, Count
};

enum class FrameResult : std::uint8_t {
	Idle, Continue, Retry, DeviceLost, Stop
};

bool Scheduler::Start(ContextProvider, DeviceRecoveryCallback, ControlCallback);
void Scheduler::Stop() noexcept;
bool Scheduler::Register(Client, RenderCallback);
void Scheduler::Unregister(Client) noexcept;
void Scheduler::Request(Client) noexcept;
void Scheduler::Request(ClientMask) noexcept;
bool Scheduler::PostControl(ControlTask);
// 复用独立FramePacing模块的非自旋timer能力；false由Scheduler按原deadline回退。
bool Inkeys::UI::Bar::TryWaitForRemainingFrameTime(double requestedWaitMs) noexcept;
~~~

#### 3. Contracts

- 每个客户端占一个原子请求位；`Request(mask)` 使用 `fetch_or` 合并并设置唯一 manual-reset event。idle 边界必须遵循 `ResetEvent -> TakeRequested -> 重查 stop -> wait`，不能丢失发生在 reset 前后的请求。
- 每帧只回调请求位、上一帧 `Continue` 或 `Retry` 的客户端。固定顺序不得依赖注册顺序；帧截止时间以 `steady_clock` 控制到最多 60 FPS，pacing 期间追加的请求可并入下一批但不能提前越过期限。
- 活动帧等待复用 `TryWaitForRemainingFrameTime` 的线程私有高分辨率/兼容waitable timer，剩余时间非正/非有限返回false；timer创建/设置/等待失败只按原deadline回退 `sleep_until`，不重等整段。正常路径无自旋尾段，不新增全局 `timeBeginPeriod`，不能依赖Draw3绘制态的timer period；idle仍沿唯一event无限等待。deadline继续基于batch起点，过期直接工作，Stop/join与线程私有timer生命周期一致。
- `Idle` 不自动续帧；`Continue` 只续当前客户端；`Retry` 只重试当前客户端；`DeviceLost` 调用进程级恢复回调并请求全部已注册槽；`Stop` 只用于显式进程级管线退出。普通客户端观察到 `offSignal` 时返回 `Idle` 并等待主线程同步注销，不得抢先停止共享线程。
- `Unregister` 返回前必须等待该客户端正在执行的回调退出。不得从客户端自己的回调内注销自身；释放 per-window target/context 前必须先同步注销。
- 单窗 `D2DERR_RECREATE_TARGET`、ULW 或资源创建失败返回 `Retry` 并仅丢弃该窗 target。`DXGI_ERROR_DEVICE_REMOVED/RESET/DRIVER_INTERNAL_ERROR` 返回 `DeviceLost`，共享 device epoch 只能由唯一调度线程切换。
- 设备恢复失败时保留 recovery pending 状态，后续 16,666,667 ns 节拍只重试恢复；恢复成功前禁止调用任何客户端或向旧 epoch 提交。`Stop()` 后清空请求位、控制位和 event 状态，Scheduler 重启不得回放旧请求。
- `PostControl` 用于必须在渲染线程执行的会话销毁等生命周期任务；FIFO 控制任务在每轮设备恢复重试前执行，因此 recovery pending 不得阻塞 Setting teardown。停止接收任务后投递必须失败，调用者不得无限等待未入队任务。
- 所有客户端共享 D3D11/D2D device，但各自持有 device context、target bitmap、GDI interop 和 ULW 状态。COM、配置写盘、模态确认或其他可能阻塞的业务回调必须投递到业务线程，不能在调度回调内直接执行。客户端也不得调用 `HighPrecisionWait`、`Sleep` 或条件变量做本地帧等待；最多 60 FPS 的节拍只由共享调度器负责。
- `PptPageMask()` 固定只包含四个 PageControl 槽；`WhiteboardMask()` 包含两个底部 PageControl 槽。结束放映是 Bar A2 的业务按钮，不得重新增加独立 RenderPipeline client。
- 主按钮直拖激活时，Bar 仍须推进并呈现已有动画；Window Service 直移与 ULW 共用 try-only `SurfacePresentationLease`，原有本地几何锁继续保护成功映射；输入只发布候选，拿不到锁或租约即让出，不能等待慢提交。拖动累计屏幕位移必须同时叠加到 ULW `pptDst`，允许动画帧改变 viewport 大小而不把窗口拉回；松手后由渲染线程把位移吸收到主按钮布局并重基准脏区快照，吸收前后的屏幕到布局转换继续扣除尚未接管的位移，保证快速下一段拖动命中和坐标连续。

#### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 同一窗口并发多次请求 | 位合并且至少执行一次，不为请求次数重复计算 |
| 多窗口同帧请求 | 按稳定客户端顺序串行执行，每窗只计算一次 |
| 回调返回 `Continue` / `Retry` | 只在下一帧保留该客户端，并继续受 60 FPS 限制 |
| 单窗 target/ULW 失败 | 仅该窗重试；其他客户端可进入 idle |
| 共享 device 丢失 | 唯一线程恢复 device epoch，随后所有已注册客户端重建自己的 target |
| 共享 device 首次恢复失败 | 后续节拍继续恢复，成功前客户端回调计数不增加 |
| 客户端因租约或局部条件暂不能提交 | 返回 `Continue` / `Retry`，不得在回调内等待下一帧期限 |
| 请求落在 idle reset/wait 边界 | event 或二次 `TakeRequested` 至少有一路保留请求 |
| 没有Draw3或处于Selection、旧系统不支持高分flag、timer操作失败 | 正常使用独立timer；旧系统走既有兼容timer，失败只等原deadline；不忙等、不额外申请全局period |
| 注销时回调仍在执行 | `Unregister` 阻塞到回调退出，再允许释放资源 |
| Scheduler 停止后重启 | 旧请求/control/event 不得触发回调；新请求仍可唤醒 |
| `offSignal` 在 Setting 可见时生效 | Bar 返回 `Idle`；主线程先 drain/unregister Setting，再 join Bar/PPT 并停止管线 |
| Bar HWND 直移 | Bar 动画和 resize 继续；交互线程不等待慢 ULW，PPT 请求继续处理，松手位移由下一帧无跳变接管 |

#### 5. Good / Base / Bad Cases

- Good：Settings 可见时独自连续返回 `Continue`，未变化的 Bar/PPT 不进入回调；隐藏后全部 idle，唯一事件无限等待。
- Base：页码变化只请求四个分页窗；A2 结束放映按钮随 Bar 状态刷新，不占独立客户端。
- Bad：Bar 观察到进程退出就返回 `Stop`，导致渲染线程先退出而 Setting shutdown 永久等待 session drain。

#### 6. Tests Required

- Headless 断言请求位合并、固定顺序、并发请求不丢失、Settings 独自 60 FPS/隐藏 idle、`Continue/Retry` 局部续帧、`DeviceLost` 全槽请求、恢复失败重试、同步注销、restart 清理和相邻帧不少于约 16 ms。新增无自旋入口覆盖0/负数/非有限拒绝与真实timer完成；转场原始batch测量需分开绘制超预算和deadline超时，不能用仅回调耗时代表成功提交节拍。
- 窗口测试断言 Bar/四个 PageControl HWND 生命周期、共享底部角色和 Z 序；完整 Solution `Debug|ARM64` 构建验证 module/project 登记。
- 手工验证静止休眠、Bar 直移期间 PPT 更新、设备/DPI 切换、PowerPoint/WPS 长按与拖动；自动测试不能替代真实 Office/WPS 和显示器切换。

#### 7. Wrong vs Correct

~~~cpp
// Wrong：一次状态变化唤醒后计算所有 UI3 窗口。
Request(AllClientMask);

// Correct：生产者只标记确实受影响的客户端。
Request(Mask(Client::PptBottomLeft) | Mask(Client::PptBottomRight));

// Wrong：客户端回调自行等待帧期限，会推迟同一批次后续 PPT 回调。
HighPrecisionWait(elapsedMilliseconds, 60.0);
return FrameResult::Retry;

// Correct：立即交还控制权，由共享调度器完成统一 pacing。
return FrameResult::Retry;

// Wrong：释放 target 后再异步等待旧回调结束。
target.Reset();
scheduler.Unregister(client);

// Correct：同步 drain 后才能释放回调使用的资源。
scheduler.Unregister(client);
target.Reset();

// Wrong：单个客户端提前终止共享线程，其他客户端无法同步清理。
if (offSignal) return FrameResult::Stop;

// Correct：客户端退出只停止自身续帧，由主线程统一注销并 Shutdown。
if (offSignal) return FrameResult::Idle;
~~~

### UI3 PageControl 与 Bar 按钮单一来源合同

#### 1. Scope / Trigger

修改 Main Bar 按钮、PPT/Whiteboard 共享分页窗口、PPT 页状态发布、分页背景、PageControl 输入/动画/碰撞或相关 headless 测试时适用。这里的“复用 Bar”表示 Main Bar 与 PageControl 调用同一行为实现；共享数值、底层 Shape/SVG/Word 或复制状态机均不满足合同。

#### 2. Signatures

`【直接确认】` Bar 层提供 Main Bar 与 PageControl 共同消费的边界：

~~~cpp
ButtonVisualMetrics ResolveButtonVisualMetrics(
    ButtonVisualLayoutKind) noexcept;
ButtonVisualPoint ResolveButtonChildTopLeft(
    double parentX, double parentY,
    double parentWidth, double parentHeight,
    double childOffsetX, double childOffsetY,
    double childWidth, double childHeight) noexcept;
ButtonVisualInheritance PrepareButtonVisualInheritance(
    BarButtonClass&, const UiInheritClass&,
    UiWordClass* secondary = nullptr) noexcept;
bool StartButtonHoverVisual(BarButtonClass&) noexcept;
bool StopButtonHoverVisual(
    BarButtonClass&, bool immediate, bool preserveVisual = false) noexcept;
bool UpdateButtonHoverVisual(
    BarButtonClass&, bool visible, bool hoverAllowed,
    double fadeDurationSeconds) noexcept;
void SetButtonPressedVisual(BarButtonClass&, bool pressed) noexcept;
void RetargetButtonInteractionVisual(
    BarButtonClass&, bool visible, bool enabled, bool selected,
    double durationSeconds) noexcept;
bool DrawButtonVisual(
    UIRendering&, ID2D1DeviceContext*, BarButtonClass&,
    const UiInheritClass&, const ButtonDrawOptions& = {});
bool DrawBackgroundVisual(
    UIRendering&, ID2D1DeviceContext*, UiShapeClass&,
    const UiInheritClass&, RECT* targetRect = nullptr, bool clip = false);
bool UiRoundedRectContainsPoint(
    int mx, int my, double zoom, double leftDip, double topDip,
    double widthDip, double heightDip, double radiusXDip,
    double radiusYDip, double epsilon = 1e-6) noexcept;

void NotifyBorderCursorSurfacePointerEntered() noexcept;
void NotifyBorderCursorSurfacePointerLeft() noexcept;
void PublishBorderCursorSurfaceBounds(
    unsigned int index, const RECT&, bool visible) noexcept;

WorkspaceMode ResolveWorkspaceMode(
    Surface, const PptState&, const WhiteboardState&) noexcept;
WorkspaceInputPolicy ResolveWorkspaceInputPolicy(WorkspaceMode) noexcept;
bool IsPptEndPage(int currentPage, int totalPage) noexcept;
DirectionContentPolicy ResolveDirectionContentPolicy(
    WorkspaceMode, bool next, bool nextIsAdd,
    bool nextIsEndShow = false) noexcept;
double ResolveDirectionIconAngle(
    Surface, WorkspaceMode, bool next, bool nextIsAdd,
    bool nextIsEndShow = false) noexcept;
PptState ResolveRuntimePageControlLayout(
    const RECT& monitor, float dpiScale, PptState) noexcept;
ResolvedSurfaceLayout ResolveSurfaceLayout(
    Surface, const RECT& monitor, float dpiScale,
    const PptState&, const WhiteboardState&) noexcept;
PptDragPresentationTarget ResolvePptDragPresentationTarget(
    const ResolvedSurfaceLayout& previous,
    const ResolvedSurfaceLayout& candidate,
    LONG presentationOutsetPixels) noexcept;
bool IsPageControlFrameRevisionCurrent(
    uint64_t frameRevision, uint64_t currentRevision) noexcept;

struct PptKeyboardRepeatTiming {
    std::chrono::milliseconds initialDelay;
    std::chrono::milliseconds repeatInterval;
};
PptKeyboardRepeatTiming ResolvePptKeyboardRepeatTiming(
    unsigned int keyboardDelay, unsigned int keyboardSpeed) noexcept;
bool ShouldTriggerPptLongPressRepeat(
    bool repeatEnabled, std::chrono::steady_clock::duration held,
    bool hasRepeated, std::chrono::steady_clock::duration sinceLastRepeat,
    const PptKeyboardRepeatTiming& timing) noexcept;
std::chrono::steady_clock::time_point ResolvePptLongPressRepeatAnchor(
    std::chrono::steady_clock::time_point lastRepeat,
    std::chrono::steady_clock::time_point now, bool hasRepeated,
    const PptKeyboardRepeatTiming& timing) noexcept;

inline constexpr std::uint32_t PageControlTabletGestureStatusFlags =
    0x00000001 | 0x00000008 | 0x00000100 |
    0x00000200 | 0x00010000;

struct PageControlTouchLockState {
    std::uint32_t id;
    bool active;
    bool primary;
};
enum class PageControlTouchMessage : std::uint8_t {
    None, Down, Move, Up
};
struct PageControlTouchDecision {
    PageControlTouchLockState state;
    PageControlTouchMessage message;
    bool cancelPrevious;
    bool fallbackLocked;
};
PageControlTouchDecision ResolvePageControlTouchSample(
    PageControlTouchLockState current, std::uint32_t id,
    bool down, bool move, bool up, bool primary,
    bool batchHasPrimary, bool fallbackLocked) noexcept;

bool ShouldContinuePageControlFrame(
    bool targetVisible, bool transitionDeadlineActive,
    bool boundsAnimationActive, bool sceneAnimationActive,
    bool longPressActive) noexcept;
~~~

EndShow 生产状态补齐后的 `Inkeys.UI.Ppt` 实施合同为：

~~~cpp
struct PageStatePublication {
    int currentPage = -1;
    int totalPage = -1;
};
constexpr PageStatePublication ResolvePageStateForPublication(
    int readyCurrentPage, int readyTotalPage,
    int observedCurrentPage, int observedTotalPage) noexcept;
enum class PptDirectionAction : std::uint8_t {
    PreviousPage, NextPage, EndShow
};
constexpr PptDirectionAction ResolvePptDirectionAction(
    bool next, int currentPage, int totalPage) noexcept;
constexpr bool IsPptDirectionActionRepeatable(
    PptDirectionAction action) noexcept;
~~~

`ResolveRuntimePageControlLayout` 不得接收 Bar/MainButton 障碍或 Whiteboard 位置状态。PageControl 可以提供 surface 内控件拓扑和锚点，但标准按钮内部几何、交互、动画、绘制和 damage 只能来自上述 Bar 边界。

#### 3. Contracts

- Main Bar 必须先迁移到共享 Bar 按钮入口，随后 PageControl 才能接入。若 Main Bar 仍使用 RenderLoop/Interaction 局部算法而 PageControl 单独使用新 helper，仍是两套实现。
- 每个分页 HWND 独立持有 D2D target/`UIRendering`、Previous/Page/Next `BarButtonClass` 和输入状态；独立资源是正确边界，不允许复制按钮行为。Bottom 的 Previous/Page/Next/More 实例及列表成员跨 `PptCompact/WhiteboardExpanded` 稳定，More 使用共享隐藏布局与绘制层级收拢到 Next 下方并渐隐，不能清空目标矩形；退场不命中且反向重入续接当前呈现值。Middle 只切 `Hidden/PptCompact`。
- `BarPageSurface` 只保存每窗分页列表、固定属性数组、PPT-only DragHandle 和公共指针状态的路由；不得保留动态 Widget 构建或独立视觉算法。标准按钮内部位置、hover/press、内容转换、draw、圆角 hit 和动画值调用上述 Bar 入口，适配器只把共享结果映射到本窗 damage/present。
- 分页标准按钮的 SVG/PNG 位图与 renderer 字体/遮罩缓存按目标及设备代次持有，不构造完整主栏 owner。显式 `ReleaseDeviceResources()` 与成功的 epoch/target 隐式重建须清理相应设备资源；创建失败保留旧资源和待绘制 damage。只有内容、尺寸、颜色或设备域变化才重建对应资源，普通帧不得反复失效。
- PPT 横纵分页默认统一使用白板同源的 `70x70 DIP` `2x2` 按钮：Bottom主体 `240x80 DIP`，Middle主体 `80x240 DIP`，保留 `10 DIP` Drag slot及 `5 DIP` 外边距/按钮间距。标准按钮尺寸与槽位来自共享 Bar 尺寸源；当前可见项及 Drag 槽的列表布局共同决定按钮目标和背景目标宽度，背景与按钮使用同一布局批次推进。分页仅在拓扑/尺寸目标变化时重算列表并缓存隐藏优先顺序；PageControl 通过非分配几何读取跟随背景当前尺寸，不维护独立宽高动画；原 `BarPptCompactPaginationEnabled` 开关与 32.5 DIP 硬编码分支已删除，小尺寸改走标准布局（见「UI3 界面尺寸模式」合同）。Drag 是 divider lane，与相邻 Arrow 直接相接、不增加第三个间距。Whiteboard 主体左侧 `305x80 DIP`（Previous/Page/Next/More）、右侧 `230x80 DIP`（Previous/Page/Next）；左侧菜单另按当前动画向上扩展同一 HWND 包络。
- 分页背景的主题、圆角、边框、第一/第三光源、draw 与 dirty 直接复用 Main Bar 背景实现；PageControl 只提供子控件联合外框目标。外框必须读取 `BarMainBarCornerRadiusDip`，按钮必须读取 `ButtonCornerRadiusDip`，边框和内边距也读取主栏单一来源（当前为 `8/4/1/5 DIP`）；禁止 PageControl 镜像常量。分页外框和 Main Bar 外框都保持背景 Shape 默认 `frameCursorLightIntensityScale = 1.0`，不得误用按钮的 `ButtonCursorLightIntensity`。第三光源必须消费 Main Bar 发布的同一屏幕坐标、半径、强度和可见性快照；Surface 不得从本地 `WM_MOUSEMOVE` 创建淡入/淡出状态。
- `DrawButtonVisual` 的显式 `inherit` 是按钮父坐标唯一真值。入口必须先同步 `button.inhX/inhY`，再通过 `ResolveButtonChildTopLeft` 解析 SVG、主文字和次文字；Main Bar dirty 与最终 draw 调用同一继承准备入口。禁止读取默认或上一帧父缓存后再把显式 `inherit` 只用于背景 Shape。
- 四个 PageControl HWND 与 Bar HWND 共同构成第三光源的实际消息接收窗口集合。真实鼠标进入分页 HWND 时只通知 Main Bar 激活既有状态机；离开时由 Main Bar 根据 `WindowFromPoint` 决定 `Inside/Grace`。Raw Input 和 5 秒 timer 始终以 Bar HWND 为 owner；分页只发布成功呈现的屏幕边界用于 240px 邻域裁剪，隐藏或提交失败不得发布假边界。
- Page 在三种形态中是同一实例。PPT横纵分页与Whiteboard默认均使用 `PageTwoTwo` 标准 `2x2` 双行槽；原紧凑横向整体测量及竖向页码分支保留，由同一紧凑开关禁用。PPT 当前页或总页为负数时显示 `-`/`/-`，Bottom/Middle 分别限制显示到 `9999/999`。禁止分页专用绝对 offset。`BarPageSurfaceContent::kind` 显式区分普通数字与状态，不能按本地化文案猜测。只有旧、新内容均为数字时才使用公共即时更新，取消旧文字 transition 并同帧替换主/次字符串；PPT失败类 recovery 与 Whiteboard `switching` 是状态内容（Recovering进行中保留Numeric和页码角标），后者主槽显示本地化 `Loading`、次槽复用 `Wait`。数字与状态之间及不同状态之间，主/次文字都调用共享 `TransitionToString`，支持中点前后打断、同目标幂等和禁用动画同帧提交；后续数字→数字更新必须取消旧中点回写。初次 Configure 仍直接初始化。PPT/WB 模式变化中的文字槽、字号与按钮几何仍按共享动画从当前值连续重定向，不能因替换字符串而跳到终态。PPT Page 在系统拖动阈值内短按并仍命中时调用既有 `ViewShow` 打开预览，Whiteboard Page 保持 no-op；两者都使用标准 hover/press。Arrow/Add SVG 与语义标签继续使用共享内容转换，不得因即时数字策略被关闭动画。
- 共享 `ButtonPointerState` 在带屏幕坐标的 Up 后清除 pressed/hover 并记录抑制锚点；同屏幕坐标或无坐标的后续 Move 不恢复 hover，真实坐标变化后按当前命中重算。Down、Leave、Cancel、Reset 清除旧抑制；PageControl 的生产 Down/Move/Up 只传入事件屏幕点，PPT 长按、拖动、场次/页面身份与业务回调仍由 PageControl 所有。pressed 的 `pressScale` 释放继续经 `UpdateFeedback` 与共享交互视觉推进，不另设分页视觉状态。
- 普通 Previous/Next 始终保留同一 `barMore` SVG 对象，只动画尺寸/位置/角度及标准按钮标签；不得为同资源启动替换。`barMore` 的 `0°` 基准朝上，`MiddleLeft/MiddleRight` 必须统一使用 Previous `0°`（向上）、Next `180°`（向下），不得按左右侧镜像；Bottom PPT/Whiteboard 继续使用 Previous `-90°`、Next `90°`，Whiteboard Add 使用 `0°`。只有 Whiteboard Next 的 Arrow/Add 语义真实变化时，才用共享内容转换切换 `barMore`/`barAdd` 与“右翻页”/“加页”，并与几何同批并行推进。
- EndShow A2 与 PageControl 必须共用主栏 `UI/barEndShow` SVG；深色主题由 `TextPrimary` 着色为白色，资源本身遵循 [Bar 图标设计语言](bar-icons.md)（`24x24` 单色实心剪影 + 镂空），不得继续用固定黑色 `ppt3` PNG。PageControl 仅在 UI 发布态 `totalPage > 0 && currentPage < 0` 时视为结束放映页：Bottom/Middle 的稳定 Next 实例通过现有 Animated 中点内容转换把 `barMore` 切为正向 `0°` 的 `barEndShow`，状态离开结束页后反向切回各 surface 的箭头角度；未知 `-1/-1` 不得误判。同一快照必须让 `ResolvePptDirectionAction` 把结束页 Next 解析为 `EndShow`，并通过 `PptCallbacks::endShow` 直接向 PPT 业务线程退出队列投递，不经过主栏确认 dispatcher；仅主栏 EndShow 点击确认。有效页仍解析为 `NextPage`。会话身份/失败/输入门禁见 [PPT 当前合同](../ppt-interop/native-session-ui3.md)。
- DragHandle 是 PageControl 自有且仅 PptCompact 存在的 shape/hit region，不属于 Bar 按钮，无 hover/press/click/selected/content 视觉。PPT 成对拖动可从 DragHandle、Page 和未被 Previous/Next 占用的真实圆角背景开始；透明 presentation margin、圆角外像素和 diffuse 光晕继续 `HTTRANSPARENT`，不能把整个矩形 HWND 当作背景。Previous/Next 永远是纯按钮。Page 按下先产生标准 press，超过 `SM_CXDRAG/SM_CYDRAG` 对应系统阈值后取消 press 并转为拖动，阈值内且仍命中 Page 时抬起调用 `ViewShow`，不写位置。Up 必须先验证来源归属，再使用该事件的完整屏幕点按同一阈值采纳最终候选；只有 Up 才越阈值的 Page/background 也按最终拖动处理，不能误触预览。Whiteboard 不创建 DragHandle 或 drag candidate。
- Bar 与 PageControl 的原生 Down/Move/Up 均按值进入唯一交互 worker；HWND owner 固化采样时间、来源与精确捕获票据，PageControl 只读取成功呈现快照完成准入，业务由 worker 推进。只有连续/拖动路径准备私有 Raw 补充，原生 Up 与 Raw Up 按同一归属去重；Raw 不可用不能阻断普通点击，未过阈值的 Raw Up 不能点击。来源/失败/时序合同见 [ui-pointer-session.md](ui-pointer-session.md)。
- PPT 普通 Arrow 的 Pointer Down 立即投递一次 Previous/Next，并在该次 Down 边界通过 `SPI_GETKEYBOARDDELAY` / `SPI_GETKEYBOARDSPEED` 快照系统键盘重复设置；一次按压中途不得重新读取或改变节奏。`keyboardDelay` 先限制到 `0..3`，首次重复延迟为 `250ms * (delay + 1)`；`keyboardSpeed` 先限制到 `0..31`，按 Windows 文档给出的 `2.5..30 次/秒` 线性换算并取最近毫秒作为后续重复间隔。任一 SPI 查询失败时仅该字段回退到 `delay=1` / `speed=31`，按压仍可继续。只有 PPT 快照发布的 `longPressEnabled=true`、指针仍命中同一 Arrow 且所属指针会话有效时才重复。首次实际重复以当前帧锚定，保证第二次至少等待完整 interval；第二次起以计划 deadline 推进 repeat anchor，避免 60 FPS 把 `34ms` 等间隔量化成固定 `50ms`。若实际帧已落后计划 deadline 至少一个完整 interval，则只触发一次并以当前时刻重新锚定，不追赶积压。既有 COM outstanding gate 继续合并未完成普通页命令。结束页 Next 在 Down 时只调用一次 EndShow dispatcher，不建立 repeat timing；普通 Next 按住期间若 UI 状态进入结束页，则下一次合法 repeat 改投一次 EndShow 并立即清除 tracking。移出 Arrow、Pointer Up、会话/capture cancel 或 workspace 切换立即停止。Whiteboard 不继承 long-press；键盘 Hook 与 wheel 不得合成 Arrow pressed 闪按，真实 Pointer 的标准 hover/press 保留。
- 每个有效 PPT Pointer Down 都调用非阻塞 `RequestPromotePptWindow(surfaceRole)`，请求绑定 HWND/generation，并沿独立事件队列保留提升意图而不被普通像素候选合并丢失；由 owner 把目标窗一次放到 Bar 正下方，不激活窗口；纯平移继续使用 `SWP_NOZORDER`。
- Enter 开始即 cancel capture、关闭 DragHandle hit；Window Service 撤销必须广播 Drawpad、四个 PageControl HWND 与 Bar。PageControl 的 `WM_CANCELMODE` 在 `renderTransactionMutex` 内清 pointer/drag/touch 状态，释放该锁后才调用可能重入 `WM_CAPTURECHANGED` 的 `ReleaseCapture`。Down 的 `SetCapture` 同样必须在该非递归锁外：先完成旧 capture 的同步取消，再在短锁内复核本次 gesture/session/epoch/mode 与命中并建立新 tracking；长按依赖的 `GetCapture` 判断位于捕获完成之后，不能用递归锁掩盖旧 Cancel 覆盖新 tracker。背景、三枚按钮、Drag slot/opacity、SVG/文字和 HWND bounds 使用同一批次从当前成功呈现值重定向。PPT 底栏可见时重定向到 Whiteboard 可见描边外沿距屏幕底边 `5 屏幕 DIP` 的固定角落并形变；同屏默认位置和局部倍率为 1 时保持底部 Y；不可见时直接用最终几何渐显。Exit 反向返回 PPT 最新运行时位置，稳定 PptCompact 成功呈现后才恢复 DragHandle hit。
- Surface 首次在 Hidden 配置时必须把当前/目标透明度直接提交为 `0`，不能只留下尚未推进的零时长 target；随后显示必须形成真实 `0 -> 1` 渐显。可见或退场 Surface 的续帧由 Scene/bounds 实际动画和待绘制 damage 决定，不增加截止时间锁存；`inputLocked` 逐帧消费实际布局动画及工作区切换事实。布局结束帧自行解除布局锁，各动画与 damage 收敛后进入 Idle，不得依赖 Bar 鼠标、共享光源或其他客户端消息再次唤醒。
- 四个 PageControl HWND 创建时继续统一执行 `RegisterTouchWindow(hwnd, 0)` 与 `DisableEdgeGestures(hwnd, true)`；WndProc 还必须对 `WM_TABLET_QUERYSYSTEMGESTURESTATUS` 返回与 Bar 一致的 press-and-hold、pen tap feedback、Touch UI 和 flick 禁用标志。`WM_TOUCH` 每批优先锁定带 `TOUCHEVENTF_PRIMARY` 的触点；整批没有 primary 标志时锁定第一个 DOWN 作为 fallback。同批处理必须先保序消费 primary、再消费 non-primary，防止旧 fallback 的 Up 在新 primary 替换 cancel 前触发 click。活动触点的 id、是否 primary 和最后 client 坐标必须锁存；新合格 DOWN 替换旧 id 时先取消旧 press/capture（等价于 cancel up，且不得触发 click），再建立新 Down。只有锁定 id 的 Move/Up 可转译，Up/cancel/workspace 切换必须清空锁存；系统生成的兼容 mouse 副本仍由现有来源签名过滤。
- PPT 碰撞只包含 bottom/middle pair 与屏幕越界。手动拖动不推动另一 pair；自动纠偏 bottom 优先、middle 最近位置/极端运行时缩放回退，且不写保存配置。Bar HWND、MainButton、主栏移动和 Whiteboard 均不参与求解或唤醒。
- 同一 PPT publication/direct-move/display/device 代的四个 PageControl surface 必须消费同一保守呈现预算：已启用 surface 的最大真实 Scene outset 与最小 bitmap limit。各自旧 Scene scale/context/backing 不能让同一 pair 得出不同最终倍率；旧 backing 超出当前设备上限应缩到上限，若目标完整包络仍超限则拒绝该帧并保留重试，不能静默裁掉左/右控件。合法 Side 屏外入场起点只在动画结束后检查最终主体是否入屏；自动适配不写用户位置/倍率偏好。
- `ConfigureSurface` 的 Scene 配置、内容更新和 bounds 均成功后才推进 observed revision；ULW/资源/GetDC/ReleaseDC/EndDraw 失败在原调用点保存 HRESULT/`GetLastError`，同阶段重复失败限频并有界退避，恢复无需新的鼠标输入。PPT Window Service 的 Show/Hide/SetBounds 成功必须读回真实可见性/RECT；任一必需 surface 未完成呈现与窗口提交，PageControl UI-ready mask 不能提前确认半对。`INKEYS_PAGECONTROL_PRESENT_TRACE=1` 仅在排障时开启同代四窗阶段与 HWND 日志，默认关闭。
- PageControl 继续拥有 stable backing、logical/presentation 映射、direct-move revision、ULW/Window 提交与调试框描边（框的范围与时机由帧管线给出）。共享 Bar 运行时返回 animation/damage，不直接调用 Window Service；隐藏生命周期不得被光源动画无限延长。渲染回调不得跨 Window owner 同步等待；窗口策略通过固定 candidate/receipt 交接，owner WndProc 也不得等待呈现锁。每次拖动采样必须先按原始 drag 起点计算并发布 latest-wins 绝对候选；发布本身不得请求 pair。直移目标必须分别解析上一 feasible layout 与当前 candidate layout，确认尺寸、scale、mode 仅发生平移，再由 candidate logical bounds 加减当前不变的 presentation outset 得到绝对 HWND 目标；不得依赖上一候选已成功提交，也不得为取得目标调用 `ApplySceneBounds`。
- 帧管线（任务 12-06 D，`ui3-layers.md` §7.1）：PPT 翻页窗口与白板翻页块共用 `BarPageSurface` 场景内置的 UI3 表面帧管线（跟踪器、需求决策与管线在场景 `Impl` 内，每帧经 `Frame()`／`PresentDecision()` 重新取，不缓存）。PageControl 不写出帧需求分类、不直接调用 `ResolveFrameDamage`／`ForceFullDamage`、不保存调试框状态；场景不再有自己的损伤账本（`PendingDamage`／`ConsumeDamage` 已删除）。PPT 窗口每帧经 `PresentPageFrame`（生产 `RenderSurface` 与离屏回调共用，回调只替换提交端）：开帧前推进与 `Render` 用同一 `frameTime`，开帧期间只允许 `RequireFull`；整窗替换（尺寸、底图、设备代次、`forceFullPresentation`）在这里统一判定；场景声明保活像素（ULW）。翻页特有推进（闲置淡化、加载转圈、中键吸附）只作为推进事实输入，不写分类。
  - 像素受理（Q-D1）：GetDC → ULW → ReleaseDC → EndDraw 四步成功即 `CompleteAttempt(成功)` + `Accept(修订)`；窗口回执只确认命中、面板、窗口修订／句柄／代次、拖动与页 ACK。回执身份失效、候选不再当前、回执拒收或候选提交失败时整窗重画（`forceFullPresentation` + `RequireFull`）。
  - 失败退避分工（Q-D2）：提交阶段（资源、上下文、GetDC、ULW、ReleaseDC、EndDraw）走 UI3 帧计数退避（最长 60 帧；退避期内的帧报 deferred，不计失败、不写时间退避）；布局阶段（配置、backing／scene／target 上限）与 `window-receipt`、`invalid-presentation` 保留宿主时间退避（0、0、100、200、400 ms）。
  - 白板翻页块按光栅确认（`WhiteboardPages::Plan`／`DrawEnded`），层表受理只提交命中与面板，末帧各块独立，见 [whiteboard.md](whiteboard.md) 白板控件层 §3.1。
- 输入只发布 latest-wins 二成员窗口候选；Window owner 取得 pair 呈现租约并复核像素版本后，依次对两个 HWND 调用 `SetWindowPos`；第一窗失败直接保留 pending，第二窗失败必须把第一窗回滚到 original，并记录 first/second/rollback 阶段及 Win32 error。只有完整 mask=3 的当前原生回执确认两窗成功后，UI 才对两个 `SurfaceState.bounds` 调用 `SetBoundsDirect`、提交 mailbox/direct-move revision，并发布两个 cursor-light 接收边界；mailbox/layout/bounds payload 必须先完整写入，再以 release store 发布单调且由 `dragCommitMutex` 串行的 revision。普通完整直移热路径不得调用 `ApplySceneBounds` 或制造 Scene damage；必要的回执消费续帧不能变成重复 D2D 绘制。吸附动画的中间直移只推进 direct-move 过期帧屏障，不确认最终 pair，并显式请求 pair 续帧。普通拖动仅在锁/租约争用、非纯平移、失效像素版本或窗口移动失败时走 pair render fallback。较新的候选可以覆盖旧候选，但 fallback 必须保留最新候选，不能依赖另一条可能被合并的 `WM_MOUSEMOVE`。渲染帧以 acquire 读取 revision，取得 `renderTransactionMutex` 后、`ConfigureSurface/PresentScene` 前必须复核，窗口提交后继续第二次复核；任一过期帧均返回 `Retry`，不得先以旧 ULW 拉回 HWND。松手在合法终点采样后只 `RequestAll` 一次让 Scene/layout 吸收最终位置，并且不得在最新候选成功提交或明确回滚前清除 pending 所有权。正在拖动及 released pending 的同 pair 非吸附纯位置 fallback 必须直接落定，包含同组未设 `dragging` 的另一面；目标相同也必须结束旧位置缓动。只有明确的中轴吸附 Y 修正允许有界短动画，不能恢复普通拖动的旧位置缓动。render 只有实际 logical/presentation 像素几何与本帧拟合目标一致才推进该面 commit，不能以动画中间帧凑满两面 mask；正常显隐、倍率和工作区形变仍沿用原动画。采集 pair ownership 与快照时保持 `dragCommitMutex -> snapshotMutex`，禁止新增反向锁序。
- 中间竖向 pair 的主体中心吸附屏幕水平中线；`middlePairHeight=0` 即居中，不另加边距/阴影补偿。复用 `BarBottomDockThresholdDip` 的20屏幕DIP，同时要求 `abs(middlePairHeight)` 与 `middlePairWidth` 均不超过阈值，含等号；后者已是主体距对应屏幕侧边扣除既有缩放间隙后的额外距离，不读取阴影/outset，也不强制 X 归零。阈值仅乘同一布局屏幕的归一化DPI，不乘控件倍率。先裁剪原候选，再尝试中心候选；中心碰撞保留可行原候选，否则上一 feasible。仅吸附 Y 修正复用现有 UI3 PageControl 曲线/RenderPipeline 做140ms过渡，两面共享起点时刻和单调采样进度，owner采样已推进后不得被较早的RenderPipeline批次frameTime回退；X及时跟随；重复 Move、页码发布和 Up 不重启，同目标完成后不重播，released pending等两面真实几何到位才提交。过渡不新增 inputLocked，离开任一阈值、真正Cancel、新gesture/session/epoch及模式/显示布局失效可打断；Up后无活动pointer的capture取消不能清掉刚释放的pending吸附。只在用户拖动/合法Up采样吸附，普通页码发布不得重写已存偏移。
- 当前 COM→Draw3→页码提交→输入开放、session/target revision、采样/唤醒、位置持久化及有效缩放合同见 [native-session-ui3.md](../ppt-interop/native-session-ui3.md)。Ppt 生命周期不得再由 presentationVisible 派生；2026-12-03 起 PPT 放映中允许最小化白板，白板最小化按钮不再因放映而禁用，保持正常像素与 hover/press/click；仍不能把白板期间隐藏分页当作放映结束，活动会话变化须请求分页刷新；成功呈现前不发布 ready，成功页码提交前不开放新页输入。

#### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| Main Bar 与 PageControl 对相同 button request/state/time 结果不同 | 测试失败；修共享实现，禁止在 PageControl 加补偿常量 |
| PPT Arrow 进入 Whiteboard Arrow | 保留同一 `barMore` SVG与标准2×2按钮，从当前尺度/位置连续重定向，标签不重建按钮 |
| Whiteboard Next Arrow↔Add | 同一按钮在同一批次转换 SVG、标签与几何；语义未变不重启 |
| raw COM 为 `-1/有效总页数`、ready buffer 为 `-1/-1` | UI 解析为 `-1/有效总页数`；四个 surface 的 Next 动画切为 `barEndShow`/`0°`，动作解析为单次 EndShow，buffer 不变 |
| raw COM 恢复有效、Draw3 尚未 ready | UI 先离开 EndShow 语义并切回各 surface 的 `barMore` 角度；页码保持未知直到 ready |
| raw COM/发布态为 `-1/-1` 或 `0/有效总页数` | 不进入 EndShow 语义；不得沿用上一次 EndShow 目标 |
| Enter 时 DragHandle 正在 capture | 立即 cancel、关闭 hit；slot/opacity 从当前值收拢 |
| Exit/Enter 中途反向 | 背景、按钮、内容、DragHandle 和 HWND bounds 从当前插值值重定向 |
| Whiteboard 收到 drag/wheel/long-press | 不捕获、不持久化、不投递对应业务；普通 click/tap 保留 |
| 用户拖动 pair 接近另一 pair | 命中 pair 停在最近可行位置；另一 pair 不移动 |
| 显示空间不足 | bottom 保留；middle 先找位置、再仅降低运行时 scale；保存状态不变 |
| 同一发布代左右旧 Scene outset/context/backing 不同 | 四窗从同一 group budget 求解，左右最终倍率与主体位置镜像一致；合法 Side 入场中间帧不作终态错误 |
| 一侧 ULW/资源/SetBounds/Show 暂时失败 | 该侧不提交 UI mask；记录原始阶段/错误并有界重试，解除故障后无需用户输入自行完成，另一侧成功不冒充整对成功 |
| Main Bar 移动或尺寸变化 | 不请求 PageControl 碰撞重算，不改变分页位置 |
| PPT 当前页或总页未知/超出显示上限 | 使用 `-`/`/-`；Bottom/Middle 分别限制到 `9999/999`，不改变业务页码 |
| PPT 页码按钮点击 | 产生标准 press，并在阈值内且仍命中时调用 `ViewShow`；不写位置 |
| Whiteboard 页码按钮点击 | 只产生标准 press，业务 no-op |
| Page 按下后在系统阈值内抬起 | PPT 调用预览，Whiteboard no-op；两者都不写位置 |
| PPT 普通 Arrow 按下并持续 | Down 立即一次；配置开启时按该次 Down 快照的系统键盘 delay/rate 重复；移出/Up/cancel 后停止，不补发迟到节拍 |
| 结束页 Next 按下或普通 Next hold 后进入结束页 | 直接投递带会话的退出业务，不弹主栏确认；Down 单次且不 repeat，hold 转态下一次合法 repeat 投递一次后停止 |
| SPI 返回失败或越界键盘值 | 失败字段分别回退 `delay=1` / `speed=31`，输入值限制到 Windows 合法范围；不得恢复 `400ms + 15ms` 固定节拍 |
| Page 或非箭头背景移动超过系统阈值 | 取消 Page press 并开始成对拖动；Previous/Next 永不转换 |
| 指针位于透明 margin 或背景圆角外 | 返回 `HTTRANSPARENT`；不得启动背景拖动或截获下层窗口输入 |
| 纯平移且呈现锁与两窗直移均成功 | 两窗顺序直移；只更新 bounds/mailbox/revision/接收边界，不调用 `ApplySceneBounds`、不产生 damage、不请求 pair |
| UI 或 owner 正持有对应呈现租约 | 另一方立即让出；保留最新绝对候选，租约释放后即使没有新的 `WM_MOUSEMOVE` 也必须收敛，UI 不跨 owner 等待 |
| 第一窗移动失败 | 保留 pending 并请求 pair；日志包含 first 阶段和 Win32 error |
| 第二窗移动失败 | 第一窗回滚 original，保留 pending 并请求 pair；日志包含 second/rollback 阶段及两个 error |
| COM 页状态已变化、Draw3 尚未到达 | 请求绝对页并等待 runtime revision；PageControl 继续显示上一 buffer 页码 |
| Draw3 到达目标页 | runtime revision 唤醒状态线程，同轮推进 buffer 并发布即时数字文本 |
| render 已取 frame revision、随后 owner 完成直移 | 取得 render transaction 锁后、`ConfigureSurface/PresentScene` 前即 `Retry`；窗口提交后的第二次 revision gate 仍保留 |
| 目标隐藏但光源仍动画 | 固定退场后隐藏 HWND，不能由光源延长生命周期 |
| 启动时 Hidden Surface 随后首次显示 | 透明度从真实 `0` 渐显；transition deadline 内持续续帧并锁输入，到期后无外部 Bar 消息也自行解锁 |
| `WM_TOUCH` 批次没有 primary 标志 | 只锁定第一个 DOWN，后续非锁定触点不产生 mouse 消息 |
| 新 primary DOWN 替换活动 id | 同批先处理 primary；旧 press/capture 先 cancel 且不触发 click，再对新 id 发送一次 Down；迟到的旧 fallback Up 被忽略，后续使用新触点最后坐标；无 primary 时的额外 fallback DOWN 继续忽略 |
| 分页按钮位于非零 Surface 原点 | 按钮背景、SVG、主文字和次文字从同一显式父坐标解析，不得回落到 `(0,0)` 或上一帧缓存 |
| 鼠标从分页 HWND 移到画布 | 进入同一个 `Grace`，区域外坐标继续由 Bar Raw Input 发布；绝对 5 秒截止不被移动重置，随后从当前强度淡出 |

#### 5. Good / Base / Bad Cases

- Good：Main Bar 与 PageControl 各自拥有按钮实例/target，却共同调用一套 layout/interaction/advance/draw/hit/damage；PPT→Whiteboard 只改变稳定实例目标。
- Good：连续纯平移只顺序移动两个 HWND 并发布一条候选日志；Scene 不产生整窗 damage，松手时才由一次 `RequestAll` 吸收最终布局。
- Good：唯一一条 `WM_MOUSEMOVE` 到达时呈现锁正被占用；WndProc 保存最新绝对候选并唤醒 pair，锁释放后无需第二条移动消息也能完成直移。
- Good：用户键盘设置为 delay 1/speed 31 时，触摸或鼠标长按在约 `500ms` 后首次重复，后续约 `33ms` 一次；轻微帧量化保留计划相位，渲染或 COM 严重迟到只跳过该次机会，不追赶积压。
- Good：最后一页进入真实 EndScreen 时先为同文稿附加页取得独立 target/ready，成功 Present 后才发布 `-1/12`；PageControl 的稳定 Next 转为 EndShow，并直接投递原有非确认退出业务。主栏 EndShow 点击才进入 A2 确认。返回真实页同样等待对应画布 ready 再发布数字和开放输入。
- Base：PPT横纵使用三枚标准 `2x2` 按钮及原拖动槽；Whiteboard左侧四枚、右侧三枚 `2x2`，两工作区分页UI均跟随主栏全局尺度。普通Arrow复用同一图标，Add/EndShow语义变化才转换内容。
- Bad：`BarSurfaceScene` 继续维护 local hover/pressed，PageControl 设置 `18 DIP` icon 或 `±13 DIP` text offset，或者复制主栏曲线后声称“复用”。
- Bad：把 Whiteboard 拖动条叠在 Page 上、让 Whiteboard 继承 PPT wheel/long-press/persist，或把 Bar HWND 传入碰撞求解。
- Bad：`presentationMutex.try_lock()` 失败后直接丢弃本次候选，并假定下一条 `WM_MOUSEMOVE` 一定会补偿；消息合并或松手会让控件保持原位。
- Bad：每个 candidate 先 `SetBoundsDirect + ApplySceneBounds` 再求 HWND 位置，或直移成功后固定请求 pair；两者都会把纯平移放大成整窗 damage 与约 60 FPS render fallback。
- Bad：Scene 动画提前报告 inactive 后返回 Idle，但 `inputLocked` 仍等未来 deadline；只有 Bar 下一次鼠标消息碰巧唤醒 PageControl 才恢复输入。

#### 6. Tests Required

- 共享 Bar 等价测试必须让 Main Bar 与 PageControl 直接调用同一导出入口，逐项断言 `oneOne/twoOne/twoTwo` 外框、内容槽、hover/press 时间样本、press transform、hit 和 damage；禁止在测试中复制产品公式。
- `ppt_ui_tests` 必须直接调用生产 `ResolvePageStateForPublication`，覆盖有效 ready 页、结束页、未知态、非法零页、结束页恢复但 Draw3 未 ready、恢复 ready；PageControl headless 再覆盖稳定实例 ID、横/竖页码测量、背景合同、普通 Arrow SVG 身份不变、Arrow/Add 与 Arrow/EndShow 同批中点转换目标及四 surface 资源/角度矩阵、`PreviousPage/NextPage/EndShow` 动作解析、EndShow 不可重复、DragHandle 时序、首次渐显、反向重入和有限退场。
- 输入矩阵覆盖 PPT DragHandle/Page/非箭头背景 drag、Arrow 拒绝 drag、系统阈值、Page 预览、long-press/wheel/persist，以及 Whiteboard 对 drag/wheel/long-press/persist 的负向断言和普通 click/tap 正向断言。长按测试必须覆盖 delay `0..3`、speed `0/31` 和越界限制、默认回退 `500ms/约33ms`、Down 立即一次、首次 deadline 前无重复、deadline 到达后一次、后续 interval、`34ms` 在 60 FPS 下保留计划相位、落后一个 interval 时跳过积压、配置关闭与移出/Up/cancel 停止；静态确认每次有效 Arrow Down 只快照一次 SPI、不存在 keyboard/wheel 合成 press，并确认有效 PPT Down 调用非阻塞 `RequestPromotePptWindow`。触摸纯测试覆盖 primary、无 primary fallback、多指忽略、活动 id 替换 cancel、新 id Move/Up、替换后旧 fallback Up 被忽略和 cancel 清理；静态确认同批先保序处理 primary、四窗注册触摸、禁用边缘/Tablet 手势且兼容 mouse 副本仍被过滤。拖动提交仲裁必须断言 publication 不自动请求 pair、纯平移由 candidate logical bounds 与稳定 outset 生成绝对 target，并可注入一次呈现锁竞争，确认 fallback 显式请求 pair且只保存最新候选；还要覆盖两窗 commit、第二窗失败的第一窗回滚、松手 ownership，以及进入 `ConfigureSurface/PresentScene` 前和窗口提交后的两道 stale revision gate。
- 生命周期 headless 必须让 Hidden→Visible 在没有任何 Bar/光源外部请求时推进到 deadline 后一帧，断言 deadline 活跃期间续帧且输入锁定、到期自行 Idle/解锁；源码审查初始 Hidden 使用直接透明度 `0` 而不是未消费的零时长动画 target。
- Animation headless 通过生产共用 `ApplyImmediateContentUpdate` 覆盖旧 content transition 取消、current/target/pending 同事务替换及取消后不发生旧关键帧回写；实际离屏回归确认模式切换同一时间戳页码 glyph 区域不跳变，后续几何连续推进，Arrow/Add 仍走公共内容转换。
- Draw3 headless 通过 Host 实际持有的 `HostRuntimeRevisionSignal` 覆盖 current page/page count 变化推进 revision、唤醒 waiter、稳定值不唤醒及 stop 释放等待；源码审查两个 document observer 都调用该入口。放映期 native 有界 16ms 观测缓存状态、旧 DLL 兼容路径 50ms；正常页及独立 EndScreen 都等待 Draw3 成功 Present 和同目标 UI 回执，`-1` 仅是显示哨兵。
- PageControl 输入测试覆盖圆角背景门禁策略；背景命中必须读取最近成功呈现的不可变快照，并区分主体与退场 popup。Window Service capture 撤销包含四个 PageControl 角色，原生释放由窗口 owner 按精确票据执行，不在呈现锁内释放。
- 碰撞覆盖手动 pair 最近可行位置、bottom 优先/middle 回退、极小屏运行时 scale、输入/保存快照不变，并静态断言无 Bar obstacle 参数/查询/通知。
- Headless 直接断言非零父原点下的标准按钮子内容坐标，以及屏幕光源点到 Surface presentation 点的映射；静态审查分页不再调用本地 cursor-light prepare/reset，且四个 HWND 的进入/离开与成功呈现边界只通知 Main Bar 全局状态机。
- 回归 EndShow/A2、四窗口生命周期、owner/Z 序、旧 JSON、COM/WPS、`PptInfoStateBuffer` 与页级墨迹；执行完整 `Debug|ARM64` Solution 构建和 ARM64 `--no-window` 测试。
- 大倍率四窗回归须用独立屏外 HWND 入口执行生产 `RenderSurface→ULW→Window Service`，在 DPI 96/144/192/240、bottom-only/side-only/both、倍率大→小→大、白板覆盖/返回下检查最终主体像素/命中/真实 HWND bounds；单侧注入失败时验证未 ack、撤销故障后自行恢复。无 HWND Scene 离屏与同一公式纯函数测试不能替代该事务。

#### 7. Wrong vs Correct

~~~cpp
// Wrong：PageControl 复制一份主栏按钮行为，并用专用数值修视觉差异。
widget.hover = hit;
widget.button.pct.SetTar(widget.hover ? 0.18 : 0.0, 0.24);
widget.icon.SetWH(18.0, 18.0);
ppt = ResolveRuntimePageControlLayout(monitor, dpi, ppt, whiteboard, &barBounds);

// Correct：surface 只给目标/事件，Main Bar 与 PageControl 调用同一 Bar 运行时。
const auto metrics = ResolveButtonVisualMetrics(layoutKind);
StartButtonHoverVisual(button);
SetButtonPressedVisual(button, pressed);
RetargetButtonInteractionVisual(
    button, visible, enabled, selected, durationSeconds);
DrawButtonVisual(renderer, context, button, inherit, drawOptions);
ppt = ResolveRuntimePageControlLayout(monitor, dpi, ppt);

// Wrong：Surface 从本地鼠标消息创建第三光源，离窗后失去全局坐标和 5 秒期限。
renderer.PrepareSurfaceCursorLight(dt, localCursor, hoveredButton);

// Correct：分页只登记接收窗口和呈现边界，绘制消费 Main Bar 的最终共享光源快照。
NotifyBorderCursorSurfacePointerEntered();
PublishBorderCursorSurfaceBounds(index, presentedBounds, true);
scene.SetSharedLightingSubscribed(true);

// Wrong：非阻塞抢锁失败后丢弃唯一一次移动采样。
std::unique_lock lock(presentationMutex, std::try_to_lock);
if (!lock.owns_lock()) return;

// Correct：保留 latest-wins 绝对候选；入队不提交成功状态。
pendingDrag.Publish(candidateLayout, dragRevision);
const auto nativeRevision = service.PublishCandidate(pairCandidate);
RequestPair(pair); // 消费回执/必要 fallback，不等于重复绘制。
// 后续在当前角色租约内，完整身份、pixel revision 与实际双窗 geometry 匹配才提交。
if (auto receipt = service.TryReadCandidateReceipt(firstRole, nativeRevision);
    receipt && receipt->phase == CommandPhase::Committed && receipt->completedMask == 3) {
    CommitMatchingPairReceipt(*receipt);
}

// Wrong：把旧 UI2 的 COM 后等待间隔当成用户可见重复速度。
if (held >= 400ms && sinceLastRepeat >= 15ms) InvokeDirection();

// Correct：Down 时快照系统键盘设置，一次按压只消费该 timing。
const auto timing = ResolvePptKeyboardRepeatTiming(delay, speed);
if (ShouldTriggerPptLongPressRepeat(
        enabled, held, hasRepeated, sinceLastRepeat, timing)) InvokeDirection();

// Wrong：Scene 动画提前结束便休眠，deadline 到期后无人重算输入门禁。
return scene.AnimationActive() ? FrameResult::Continue : FrameResult::Idle;

// Correct：transition deadline 本身就是本客户端的续帧理由。
return ShouldContinuePageControlFrame(visible, now < transitionUntil,
    bounds.active, scene.AnimationActive(), longPressActive)
        ? FrameResult::Continue : FrameResult::Idle;

// Wrong：仅凭 COM EndScreen 状态就发布 -1/N，而画布仍是最后一张真实页。
PublishPageState(-1, observedTotalPage, 0);

// Correct：独立 EndScreen target 已成功 Present 后，才带该 target revision 发布显示哨兵。
if (ready.presentationReady == ReadyIdentityFor(endTarget))
    PublishPageState(-1, endTarget.totalPages, endTarget.targetRevision);

// Wrong：图标切为 EndShow，点击仍固定进入会丢弃 currentPage == -1 的 Next。
callback = pptCallbacks.nextPage;

// Correct：同一发布快照同时决定视觉与业务动作，并复用 A2 dispatcher。
switch (ResolvePptDirectionAction(next, ppt.currentPage, ppt.totalPage)) {
case PptDirectionAction::NextPage: callback = pptCallbacks.nextPage; break;
case PptDirectionAction::EndShow: callback = pptCallbacks.endShow; break;
default: callback = pptCallbacks.previousPage; break;
}
~~~

### UI3 基于变化的脏区事务合同

#### 1. Scope / Trigger

修改 UI3 Bar 的动画推进、动态 HWND、输入坐标、自绘控件、动态光、调试覆盖层、D2D dirty clip 或 `UpdateLayeredWindowIndirect` 提交时适用。Bar 的 D2D target 是可复用资源容量，真实 HWND 只覆盖当前 viewport；两者不得重新合并为显示器尺寸的单一状态。

#### 2. Signatures

~~~cpp
using DirtyVisualKey = std::uint64_t;

class DirtyRegionTracker
{
public:
	void BeginFrame(const RECT& windowBounds);
	void Observe(DirtyVisualKey key, const RECT& currentBounds);
	void MarkChanged(DirtyVisualKey key);
	bool ShouldObserve(DirtyVisualKey key) const noexcept;
	bool HasOnlyChangedKeys(DirtyVisualKey first,
		DirtyVisualKey second) const noexcept;
	RECT ResolveDamage(bool requireFallback);
	void CommitPresented();
	void RetainForRetry(bool forceFullDamage);
};

RECT ResolveLightBorderDamage(
	const RECT& outerBounds,
	const RECT& contentBounds,
	const RECT& lightInfluenceBounds) noexcept;

RECT ResolveScaledDirtyBounds(
	double left, double top, double right, double bottom,
	double pivotX, double pivotY, double scale, double zoom,
	LONG padding) noexcept;

DebugDamageResolution ResolveDebugDamage(
	const RECT& businessDamage,
	const RECT& previousTextBounds,
	const RECT& previousFrameBounds,
	const RECT& currentTextBounds,
	bool debugEnabled,
	bool finalIdleFrame = false,
	const RECT& clip = {}) noexcept;   // 返回 frameTarget、frame（实际画出的框）、presentDamage

DebugFrameRect ResolveDebugFrameRect(   // 裁到 clip；任一边 < DebugFrameMinimumSide(8px) 时以中心外扩并平移回 clip
	const RECT& target, const RECT& clip,
	FLOAT inset = DebugDirtyFrameInset) noexcept;

BarWindowCapacityDecision ResolveBarWindowCapacity(
	SIZE currentSize,
	POINT anchor,
	const RECT& currentContentBounds,
	const RECT& layoutBounds,
	LONG padding, const RECT& requiredViewport = {}) noexcept;
bool IsBarWindowSourceContained(POINT source, SIZE size, SIZE target) noexcept;

BarWindowViewportDecision BarWindowViewportController::Resolve(
	const RECT& currentContentBounds,
	const RECT& predictedEnvelope,
	const RECT& layoutBounds,
	LONG padding,
	bool settleToCurrent,
	POINT committedTranslation = {}) noexcept;

struct FrameRateAverages
{
	double actualFramesPerSecond;
	double unlimitedFramesPerSecond;
	bool updated;
};

class OneSecondFrameRate
{
public:
	FrameRateAverages Tick(
		Clock::duration activeFrameTime,
		Clock::time_point now = Clock::now()) noexcept;
	void Reset(Clock::time_point now = Clock::now()) noexcept;
};

class DebugFrameSleepLatch
{
public:
	bool Update(bool enabled, bool hasActiveRendering) noexcept;
	bool IsPending() const noexcept;
	bool IsPresented() const noexcept;
	bool CommitPresented() noexcept;
};

struct BarPresentMappingTuple
{
	POINT source;
	SIZE windowSize;
	SIZE targetCapacity;
	std::uint64_t deviceGeneration;
};

BarPresentMappingMode BarPresentMappingTracker::Resolve(
	const BarPresentMappingTuple& candidate) const noexcept;
void BarPresentMappingTracker::CommitPresented(
	const BarPresentMappingTuple& candidate) noexcept;
bool ShouldForceBarFullWindowReplacement(
	bool viewportMappingChanged,
	BarPresentMappingMode presentMappingMode,
	bool rootLayoutChanged = false) noexcept;

class BarWindowPresentationTransaction
{
public:
	BarWindowPresentationTransaction(std::mutex& mutex, bool& boundsReady);
	void WindowUpdated() noexcept; // ULW 成功后使直移缓存失效
	void Commit() noexcept; // 完整成功快照发布后恢复直移资格
};

class BarPresentDecision
{
public:
	constexpr void RequireVisualRetry() noexcept;
};

void SetDebugOptions(bool enable, bool showFrameRate);
~~~

#### 3. Contracts

- 主栏底、主按钮、Logo、More、主栏/More 按钮、绘制属性（含取色器）、形状/橡皮/撤回属性面板与翻页控件的业务 damage 由「UI3 自动脏区登记表合同」（下节）按对象/绘制块比较本帧绘制状态与已确认呈现状态得出，并以 `IncludeDamage` 并入 tracker。`DirtyRegionTracker` 只保留主光/鼠标光键、状态指示器与底栏吸附指示的组件整体键（布局在呈现阶段才确定）、整栏直接拖动的功能组键、旧几何条键与「已由登记表处理」的分类键 `PanelMembers`。变化项的 damage 是上次成功呈现边界与本帧边界的并集，覆盖移动、缩放、出现和消失；所有 damage 最终合并、裁剪为一个 `RECT`。
- 每帧顺序固定为：推进动画（登记表负责的对象只登记分类键）→ 全部推进（含 PPT 闲置淡化）之后准备登记表 → 呈现分类 → `BeginFrame` 后 `IncludeDamage` 并入登记表 damage → 完成继承布局并 `Observe` 光影与组件键当前边界 → 完整预测 viewport → 最终 capacity → `ResolveDamage` → 加入调试文字和红/绿/蓝框旧新边界 → 用同一 `presentDamage` 约束 D2D clip/Clear 与稳定映射帧的 `UPDATELAYEREDWINDOWINFO::prcDirty`。首次呈现，或 `pptSrc`、`psize`、target capacity、device generation 任一字段相对上次成功 tuple 改变时，必须清除完整候选 HWND 范围并令 `prcDirty=nullptr` 执行整窗替换；viewport 相对 committed anchor 的解释变化必须与 present-mapping tracker 合并为同一个 `forceFullWindowReplacement`，同一布尔值控制业务/调试 damage、`presentDirty` 和 `prcDirty`。只有两类映射都稳定的帧允许局部 dirty。呈现失败后必须重画完整候选窗口；映射稳定时可以提交覆盖整窗的 client dirty，映射变化时仍必须 `prcDirty=nullptr`。居中重排改变主按钮根节点时，capacityOrigin 与 viewport 可以同向平移而保持 source/size 数值不变；该类真实布局移动仍必须整窗替换，清除被新缓冲区原点重新解释的旧右端像素。纯直移吸收继续沿用既有成功快照重基准并复用容量；用本帧稳定居中根节点实际派生变化标识触发此项整窗替换，不能把普通直拖误判为居中重排。
- `UiAdvanceAnimation` 的 `changed || active` 必须登记分类：登记表负责的对象登记 `PanelMembers`（像素范围由登记表给出），其余组件登记各自键。登记表采样即覆盖直接写值、保持环、色板/粗细自绘等绕过标准动画的变化；登记表准备后有成员变化即构成呈现需求。存在非调试呈现请求却没有分类 damage 时必须回退全窗口；需求已分类而登记表确认像素未变时只提交 1 像素保活脏区。
- 【2026-12-06，任务 12-06 A】上一条的需求分类、未分类整块（原 `unclassifiedDamagePending`）、保活（含保活像素判定）、字号需求、开帧/业务解析/刷新范围解析、调试覆盖层并入、同步受理（`Accept`/`Reject`）与调试覆盖层状态的唯一实现是 UI3 `SurfaceFramePipeline`（`UI3.SurfaceFrame.cppm`，调用顺序见 `ui3-layers.md` §7.1）；主栏经 `state.surface` 调用。`BarPresentDecision` 是 `UI3::SurfacePresentDecision` 的薄适配（只换算 ULW 四步结果）。任何表面不得在自己代码里复写这些判定。
- 主光和鼠标光必须独立报告变化，静止的一路不得因另一路移动而被标脏。每路先计算包含径向半径、`pointLightDiffuseExtraWidth * zoom` Gaussian 外扩和抗锯齿余量的影响矩形，再只与实际可见 `PointLight` 边框的上/下/左/右影响带求交；光圈内部没有边框像素贡献的区域不得进入 damage。关闭光影时当前边界为空，旧边界仍参与清除。
- 空 presentDirty 的整窗清绘兜底只扩大绘制/提交范围，不得在选择性 Observe 结束后补设 tracker 全脏；否则 CommitPresented 会遗失未观察对象的成功边界，下一局部帧无法清旧。真正的全观察校准须在观察前请求 full，失败重试沿既有 RetainForRetry(true) 处理。
- Tracker 为稳定视觉键复用记录，并复用变化键/观察键容器；普通帧只通过 `ShouldObserve()` 采集变化项、所需功能组和光源的边界，成功后只推进本帧实际观察记录。全可见内容边界只在首帧、DPI/容量纪元、顶层外框动画、整栏拖动和最终 idle 帧重算，普通 hover/按压/光影帧复用缓存。禁止逐帧清空并重建哈希节点、复制完整快照，或为动态缩窗在普通高频帧遍历全部 SVG/PNG/Word 内容。
- D2D target 容量以主按钮为稳定锚点，启动、DPI/显示器纪元或真实内容突破容量才重建；固定 held 段按下述底栏合同冻结存储映射；其余整栏拖动只平移 `capacityOrigin` 和 viewport，同尺寸不重建 target。容量突破要保守对称扩容并强制全脏，不得为追求立即缩小而频繁重建。
- 容量以实际可见/在途内容和完整current/稳定预测viewport为依据，不为未打开的全部属性和More面板预留整套最大高度。横向保留既有对称安全预约及边距，但其主栏Back宽度上界须来自整段实际曲线极值，不能把已过冲的current再乘启发系数逐帧追扩。纵向结合完整viewport与真实displayCenterY驱动段的未来锚点reach，不能只读已SetDirect的当前root。先独立求所需容量，再按displayCapacityZoom/frameZoom预留目标倍率并max历史容量，禁止对历史容量重复乘倍率。仅独立planned高度真实突破历史时，可一次加两侧viewportPadding作为分数像素取整/边缘余量；不能逐帧对历史容量再加padding。fixed drag/release映射、实际source包含及整窗替换不变。
- 已知居中root布局改变时，在任何Observe前请求全观察；晚期才确定的纯target容量/source映射改变只扩大实际paint/ULW到完整viewport，不晚置tracker全量校准而清掉未Observe稳定对象的成功bounds。资源或呈现失败仍保留RequireFullDirtyRetry，下一帧在观察前进入全量恢复；完整新bitmap不能只画旧局部dirty。
- 除主栏固定手势的一次 Down 预留外，只有可改变顶层外框的动画批次才在首帧扩展 viewport 并保留保守扫掠包络；批次内不缩放，最终 idle 帧只收缩一次。普通 hover、按压、帧率文字和光影不得将 HWND 扩到整个容量。完整 predicted envelope 与既有 committed viewport 先参与候选 viewport，再将该完整范围传给 `ResolveBarWindowCapacity(..., requiredViewport)`，最后 `EnsureDeviceResources` 并按最终 origin 重算 source。GetDC 前以 `IsBarWindowSourceContained` 校验 source 非负、size 为正、source+size 位于实际 bitmap 内，使用宽整数避免加法溢出；无效时保留全脏及成功快照并沿既有资源失败退避重算，禁止钳 source 后提交裁剪帧。提示的 Back/描边/Gaussian/AA 完整包络同时须包含于 viewport。
- 居中吸底的预测包络（V10 实机：居中展开绘制面板时窗口约多 340 px）：主栏偏移与宽由布局同一次 `SetTar`、同时长同曲线推进，主栏变宽时根节点反向移动、主栏中心几乎不动。不能把根、偏移、宽度当独立区间求极值再相加。同相时（无中点关键帧，正在推进的 `mainButton->w/ft`、`mainBar->x/w/ft` 的 `activeCurve/progress/dur/timelineStartProgress/continueTimelinePhase` 全同，描边非负，且本帧推进阶段实际按居中摆放了根节点 `bottomDockCenteredRootApplied`），用 `ResolveBarBottomDockCenteredPoseRange` 在共同进度 f∈[min(0,曲线最小), max(1,曲线最大)] 上逐姿态求根、主栏中心、主栏左缘的精确极值（端点 + 左右缘 min/max 切换点），覆盖 `mainButtonX/mainBarX/mainBarLeft`；否则保留 `ResolveBarBottomDockCenteredRootRange` 的独立区间。More 面板锚在栏端的 More 按钮，收紧后其父范围要补半个宽度变化量。Wrong：`AddRanges(rootRange, offsetRange)` 再 `SubtractHalfRange(center, widthRange)`（极值不可能同时出现）。测试：Headless `bar_bottom_dock_tests` 覆盖同相展开主栏中心不变、偏移穿过主按钮（切换点）带过冲与逐点采样一致、反向 f 范围无效。
- 粗细 Slider/FineDial 连续手势的完整交互域必须复用 `GetBarThicknessSliderRange(currentPenMode, dpiZoom).max`，在按下/捕获首帧按最大端滑块位置计算完整 Preview Popup。包络同时覆盖 DPI 换算后的最大圆、数字从圆外迁入圆内的最宽 Surface、Slider/FineDial 两个目标位置、Popup Back 极值，以及实际可见描边、PointLight `pointLightDiffuseExtraWidth` 和抗锯齿外扩；捕获、拖动与 FineDial 物理期间保持该预约，候选粗细逐帧增长不得再次 resize。
- Popup 已可见时，粗细快捷按钮或切换笔型产生的程序化动画必须在首个变化帧按 `drawAttributePenThickness.tar`、滑块归一化目标和 FineDial 目标位置预留紧致包络，并覆盖当前到目标的动画段、数字内外迁移与 Popup 回弹；不得等动画结束后才按实际内容追扩，也不得因此退化为预留当前笔型完整量程。
- 绘制使用布局坐标，D2D 帧 transform 统一平移 `-capacityOrigin`；ULW 在同一次调用中提交 `pptDst/psize/pptSrc/prcDirty`。Bar 原生鼠标消息必须在窗口线程入队时就用当次 Win32 消息的屏幕位置固化为 monitor-local layout 坐标，然后丢弃 HiMsg 默认 client 副本；触摸/原生消息必须保留采样时的完整屏幕位置；Raw Input 私有样本和计时器重新命中通过统一入口转换到同一 layout 空间。禁止在交互线程出队时再读取新 viewport 解释旧 client 坐标，否则 resize 恰好夹在入队/出队之间时会出现一次命中跳变。
- 保持单次 GDI interop 链：`GetDC(D2D1_DC_INITIALIZE_MODE_COPY) → UpdateLayeredWindowIndirect → ReleaseDC`。不得在没有端到端数据的情况下加入 CPU staging bitmap、DIB Section、`CopyFromBitmap`、`Map` 或脏行 `memcpy`；这些会引入额外拷贝和更复杂的持久像素一致性。
- 装饰租约跳帧只延迟提交，不能清除变化键或累计 damage。设备 generation 变化、资源重建失败或呈现事务任一阶段失败都强制下一次全窗口恢复。
- 只有 `GetDC → UpdateLayeredWindowIndirect → ReleaseDC → EndDraw` 全部成功才可推进业务 damage、viewport controller、mapping tuple、交互命中边界和调试覆盖快照；失败时保留请求并强制下一帧全脏。ULW 已成功但后续阶段失败时，真实 HWND 已经改变，但任何内部呈现快照仍不推进，下帧继续按旧成功 tuple 判定整窗替换并重新对齐。输入消息已在窗口线程入队时固化为 layout 坐标，不依赖异步 viewport 快照发布。`directWindowDragMutex` 必须覆盖 ULW、EndDraw 到成功窗口边界、direct translation 与底栏快照发布；交互侧不能在 resize 已发生但缓存仍旧时使用旧边界 `SetWindowPos`。ULW 成功而后续阶段失败时，旧成功快照保留，但其窗口位置不可用于直移，直至完整恢复呈现成功。
- `Experimental.Inkeys3.UI3.Debug.Enable` 同时控制脏区框和 HWND 框；活动帧 damage 用红框，idle 前最后一帧将上一帧红框原位改为绿框，本次候选 HWND 包络用蓝框；蓝框属于位图内容，不能代替真实 `GetWindowRect` 证据。`Debug.ShowFrameRate` 只在前者开启时控制主栏帧率文字与刷新指示点（居中于主栏，见 `configuration-i18n-and-assets.md`「UI3 脏区调试与帧率显示配置合同」）；文字不得显示“休眠”，也不得单独形成持续呈现需求或维持 60 FPS。
- FPS 文字与指示点只随真实 UI、光影、一次性刷新和失败重试帧进入 damage（每个成功呈现的帧都重绘，包络并入调试 damage 与红框）。真实活动结束后由 `DebugFrameSleepLatch` 请求唯一最终帧，用于收缩 viewport、把旧红框重绘为绿框，并把帧率文字与指示点改为绿色；完整呈现事务成功后关闭锁存，失败或租约跳帧继续保留，直至下一次真实活动重新武装。两项帧率均为逐帧实时值（`InstantFrameRate`，不再按 1 秒桶平均）：实际值 = 1 / 相邻两次成功呈现的帧尾间隔，idle 后恢复真实活动时丢弃上一帧时刻（首帧显示 `--`），禁止把 idle 等待算作一帧间隔；无限制值 = 1 / 该帧进入 60 FPS pacing 等待前的工作时长。指示点按成功呈现序号轮转隐藏一个，重试帧不推进，用于判断界面是否仍在刷新。
- 红/绿框在**本帧最终业务刷新范围**确定后生成：整窗替换、1px 保活、空 damage 整窗兜底、alpha-only 整窗都先定下 `framePresent`，红框标记它（∪ 帧率文字）——每次 ULW 都有红框或绿框，且框反映本帧真正重画的范围，而不是兜底之前的业务脏区。框按 candidate viewport/窗口裁剪并保证最小可见边长 8px（保活像素、细条也可见），实际画出的 `frame.bounds` 并入本帧提交区并记为“上一帧框”，下一帧并入提交区擦除。调试关闭时提交区与业务 damage 行为不变。蓝框跟随 candidate viewport。绿框使用上次成功呈现的框边界（最终空闲帧无新范围时不保活、不整窗兜底，只重涂旧框），不重新扩大 damage。没有调试文字的表面（翻页、形状编辑器、白板宿主、组件页预览）在只推进、无像素变化的帧上同样沿用上一帧框（同位置重画），否则旧框被擦掉而无新框可画、受理后框记录清空，随后的空闲帧也画不出绿框（`ResolveDebugDamage`，任务 12-06 F 复审）；有调试文字的桌面主栏不受影响。翻页宿主在调试开启且最终绿框尚未成功提交前不得走“无 damage 早退”，否则最后一帧红框会留在屏幕上。脏区调试开关在设置页运行时切换必须同时通知主栏（`Bar::SetDebugOptions`）与翻页控件（`Ppt::SetDebugEnabled`），与启动路径一致。开关切换（含开启）时两宿主都登记一次整窗覆盖层刷新并重新武装最终帧锁存：静止时这次刷新帧就是绿色最终帧，快速关开不会停在红框；整窗替换与刷新帧的框标记整窗。翻页窗口的刷新标记、末帧锁存与上一帧框由场景内的 UI3 表面帧管线在 ULW 四步成功受理时一并确认（只有切换后才开的计划能清刷新标记；窗口回执不参与，任务 12-06 D Q-D1），在途旧计划的受理过期作废，不能吞掉切换后的刷新；直移确认快路在刷新未完成或绿帧未提交时不得直接休眠。调试模式下主栏还有两条只诊断、不改行为的边沿日志：`[ViewportOversize]`（窗口任一边越出可见内容 ∪ 吸附提示包络 240 DIP 以上）与 `[FullWindowPresent]`（成功提交的帧从局部转为整窗时，记整窗原因位、未分类来源位、各阶段范围、已标记键与登记表变化项；边沿只随成功提交推进）。已知限制：窗口任一边 ≤5px 时框不可见；固定手势表面越屏时保活框可能落在屏外。蓝框的旧新边界只在 viewport 或调试开关变化时进入 damage，稳定帧不得因蓝框而每帧全窗刷新。关闭任一覆盖层时，用成功呈现的旧快照清除遗留像素。
- 使用显式 D2D pivot/scale 变换绘制的内容，damage 必须用同一变换解析实际呈现边界；仅在绘制阶段调用 `Inherit` 的子视觉必须在 dirty 采集前同步同一继承关系。功能组不能只依赖根面板兜底：凡是动画中可能越过根边界的子视觉，都要在 `ResolveDamage()` 前按实际绘制层级同步；Main/More 注册按钮固定为 `button ← MainBar`、`icon/name ← button`。登记表采样不得读取绘制阶段才更新的继承位置：沿继承链纯计算（绘制属性、Logo、背景提示），或在准备时以绘制同算法先写入（主栏/More/翻页按钮 `PrepareButtonVisualInheritance`、绘制属性反馈底板几何、翻页拖柄矩形），绘制时以相同输入重写同值。禁止直接读取未参与本帧绘制的默认或上一帧 `inhX/inhY`；绘制后的 `state.current` 更新也不能补救已经用于 Clear/D2D/ULW 的本帧 dirty。

#### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 首次呈现或 device generation 改变 | 全窗口 damage；成功后才建立快照 |
| target 尺寸改变或内容突破容量 | 重建容量并按新 HWND 全脏；失败保留旧资源语义并重试 |
| 顶层外框动画 | 批次开始最多扩窗一次，批次中不收缩，idle 最终帧收缩一次 |
| 粗细 Slider/FineDial 按下后拖到当前笔型最大值 | 按下首帧即包含最大 Preview Popup；候选值增长和 FineDial 惯性不触发第二次扩窗 |
| 整栏拖动 | 平移 HWND 与容量原点；尺寸不变时不重建 target |
| 首次呈现，或 viewport/source/window size/target capacity/device generation 改变 | 清除完整候选 HWND，`pptDst/psize/pptSrc` 同次提交且 `prcDirty=nullptr`；`pptSrc + psize` 不得越出 target |
| 成功 tuple 稳定且没有真实根布局重排 | 允许以同一 damage 约束 D2D clip/Clear 和非空 `prcDirty` |
| 单控件移动/缩放 | 提交旧边界与新边界的并集 |
| 控件出现或消失 | 空边界与非空边界按同一变化键解析 |
| 更多/绘制属性快速交替后主栏立即收缩 | Main/More 组先同步本帧按钮组合坐标，再把成功呈现的旧组边界与当前新组边界合并；最左旧像素不得漏算 |
| 装饰帧租约跳过 | 保留变化键与累计 damage，后续继续提交 |
| 任一 GetDC/ULW/ReleaseDC/EndDraw 失败 | 保留请求并强制全窗口重试 |
| 未分类的非调试呈现请求 | 安全回退全窗口，不允许空提交 |
| 调试模式关闭 | 并入上次文字、红/绿框与蓝框边界完成清除，不绘制新覆盖层 |
| 脏区调试开启、显示帧率关闭 | 活动帧绘制红色 damage 框和蓝色 HWND 框；idle 最终帧把旧红框改为绿色后进入 wait |
| 显示帧率开启但没有真实呈现需求 | 最终帧文字与指示点改为绿色（数值为上一帧实时值，指示点按序号前进一格）、绿框标记旧 damage，成功后进入 wait；不显示“休眠” |
| idle 后出现真实呈现需求 | 恢复红色 damage 框与红色文字/指示点；丢弃 idle 前的帧尾时刻，首帧实际帧率显示 `--`，idle 时长不得进入实际帧率 |
| 一秒统计桶尚未结束 | 真实呈现帧继续绘制已锁存文字，`updated=false`，显示值不变化 |
| 一秒统计桶结束 | 同时发布实际/无限制平均值并开始新桶；无限制分母不包含 pacing 等待 |
| 仅鼠标光位置变化 | 只标记鼠标光键；按其旧/新实际受光边框合并，不并入静止主光 |
| 光源影响矩形完全位于控件内部且未触及边框 | 该控件不贡献光源 damage，不得用整个光圈矩形代替 |
| 显式缩放文字或延迟继承的色轮子视觉 | 按实际 pivot/scale 或父子 Inherit 解析当前边界；隐藏/无效变换返回空矩形 |

#### 5. Good / Base / Bad Cases

- Good：顶层展开动画前一次扩展 HWND，批次内不再 resize，idle 最终帧一次贴合内容；活动 damage 是红框，最后一帧原位变绿，真实 HWND 始终是蓝框。
- Base：普通 hover/光影不扩窗；静止后没有呈现请求；首次帧、target/设备切换和失败恢复帧允许按当前 HWND 全脏。
- Bad：将 HWND 与 target 每帧缩到当前 damage，或者为每次缩窗重建 target；前者会跳变并频繁 resize，后者把节省的覆盖成本换成资源重建成本。
- Bad：每帧把所有可见内容边界并入 damage，或 ULW 成功但 `EndDraw` 失败后仍推进快照；前者丢失优化，后者会在重试时漏掉旧像素。
- Bad：粗细预览数字用显式变换绘制，却仍以从未更新的 `word.inhX/inhY` 采集边界；结果是脏区无故从 `(0,0)` 开始。
- Bad：先用上一帧的按钮继承坐标提交功能组，再在绘制阶段更新 `state.current`；当前帧清除和 ULW 已经使用较窄 dirty，旧边缘仍会暂留。

#### 6. Tests Required

- Headless 覆盖首次全脏、单键变化、旧/新并集、出现/消失、多键合并、窗口裁剪、提交后推进、跳帧保留、失败全脏、未分类回退、调试文字/红/绿框关闭清除、调试框最小可见尺寸（保活像素贴窗口角、细条只扩短边、越窗裁剪、窗口外不画、提交区覆盖实际画出的框、绿框沿用上一帧框），以及光圈位于内部无边框交集、单边/拐角交集和稳定记录复用。
- Headless 覆盖 client/layout/surface 坐标往返、动画批次扩展/中间帧不 resize/idle 一次收缩、普通 hover 不预留整容量、整栏拖动保持尺寸、容量突破扩容，以及 `pptSrc + psize` 始终位于 target 内。另覆盖居中根移动但 source/size 不变时完整擦除旧缓冲区尾部、纯直移吸收排除重复清除，以及 ULW 成功/后续失败时的直移门禁；呈现锁到成功快照发布的完整范围由源码审查和构建验证。
- Headless 覆盖首次 tuple、viewport、source、window size、target capacity 和 device generation 变化均选择整窗替换，稳定 tuple 选择局部 dirty；失败候选不得推进成功 tuple，成功重试后才允许局部 dirty。
- Headless 覆盖显式 pivot/scale 变换后的实际矩形和隐藏 `scale=0` 空边界，断言结果不回落到默认原点。
- Headless 覆盖功能组在中间帧未提交时继续保留最外层 pending damage，成功提交后只推进最终观察边界；RenderLoop 的继承顺序另由静态审查和完整构建约束。
- Headless 覆盖完整一秒前不发布、桶结束同时发布两个平均值、一秒内保持锁存、无限制分母排除 pacing 等待、Reset 和非单调时间重建统计桶；另覆盖最终 idle 帧单次请求、失败保留、成功关闭和真实活动重新武装。
- 运行 `python Tests/run.py`。
- 手工覆盖悬停/按压、属性栏与更多面板、换边、粗细/色板弹窗、整栏拖动、主光/鼠标光、动画开关、调试开关、DPI/zoom 和设备资源重建；不允许残影或漏刷。

#### 7. Wrong vs Correct

~~~cpp
// Wrong：所有可见内容每帧都成为脏区，并在 ULW 后提前推进快照。
dirty = Union(lastPresentedBounds, visibleContentBounds);
UpdateLayeredWindowIndirect(hwnd, &ulwi);
tracker.CommitPresented();
EndDraw();

// Correct：只解析变化项；完整事务成功后再提交快照。
tracker.MarkChanged(controlKey);
tracker.Observe(controlKey, currentBounds);
RECT dirty = tracker.ResolveDamage(unclassifiedDemand);
auto result = PresentThroughGdiInterop(dirty);
if (result.GetDcOk && result.UlwOk && result.ReleaseDcOk && result.EndDrawOk)
	tracker.CommitPresented();
else
	tracker.RetainForRetry(true);
~~~

~~~cpp
// Wrong：文字并未通过 Inherit 绘制，默认坐标会污染脏区。
dirty = GetWeigetRect(previewNumber); // inhX/inhY 仍为 0

// Correct：复用实际绘制的 pivot/scale 解析呈现边界。
dirty = ResolveScaledDirtyBounds(
	left, top, right, bottom, pivotX, pivotY, scale, zoom, padding);
~~~

~~~cpp
// Wrong：组边界先读取上一帧继承坐标，绘制时同步已经太晚。
tracker.Observe(mainGroupKey, CollectRegisteredButtonBounds());
DrawMainBar(); // 此处才执行 button/icon/name.Inherit(...)

// Correct：复用绘制层级先同步，再观察并解析本帧 damage。
SyncRegisteredButtonPresentedBounds();
tracker.Observe(mainGroupKey, CollectRegisteredButtonBounds());
RECT dirty = tracker.ResolveDamage(false);
DrawMainBar();
~~~

~~~cpp
// Wrong：业务 damage 已因 viewport 解释变化全脏，但 ULW 仍按另一布尔值提交局部 dirty。
businessDirty = candidateViewport;
ulwi.prcDirty = mappingTrackerChanged ? nullptr : &localDirty;

// Correct：viewport 与呈现 tuple 共用唯一整窗替换决策。
const bool forceFullWindowReplacement =
	ShouldForceBarFullWindowReplacement(viewportMappingChanged, mappingMode);
businessDirty = forceFullWindowReplacement ? candidateViewport : businessDirty;
ulwi.prcDirty = forceFullWindowReplacement ? nullptr : &localDirty;
~~~

~~~cpp
// Wrong：每帧改动显示值，并用含 60 FPS 等待的墙钟时长推算“无限制”值。
actualFps = rolling.Tick(now);
unlimitedFps = actualFps;

// Correct：完整一秒才发布；无限制分母只累计 pacing 前的工作时长。
const auto averages = frameRate.Tick(frameWorkEnd - frameWorkStart, frameEnd);
if (averages.updated)
	UpdateDebugText(averages.actualFramesPerSecond,
		averages.unlimitedFramesPerSecond);
~~~

### UI3 自动脏区登记表合同

#### 1. Scope / Trigger

新增或修改主栏、More、绘制属性（含取色器）、形状/橡皮/撤回属性面板、翻页控件中任何会被绘制的对象、自绘内容或其采样输入时适用；新增一种绘制块时必须同时登记，否则其像素变化不会进入 damage。

#### 2. Signatures

~~~cpp
// Inkeys.UI.UI3.VisualDirty（独立模块）
struct VisualSample { bool visible; RECT bounds; VisualStateWriter state; };
struct VisualGroupSample { bool visible; VisualStateWriter state; };
using VisualSampler = std::function<void(VisualSample&)>;
using VisualGroupSampler = std::function<void(VisualGroupSample&)>;
struct VisualAttempt
{
	std::uint64_t serial; RECT damage; std::size_t changedCount;
	std::vector<std::string> changedNames; // 仅 SetRecordChanged(true)
	bool changedSincePrevious;              // 与上一次准备（无未确认候选时与已提交快照）相比
	bool HasDamage() const noexcept;
};
class VisualDirtyRegistry
{
public:
	VisualGroupId AddGroup(VisualGroupSampler sampler, VisualGroupId parent = {});
	VisualId Add(VisualGroupId group, VisualSampler sampler, std::string debugName = {});
	void Remove(VisualId id);              // 墓碑：已提交与已送出候选的旧包络
	void RemoveGroup(VisualGroupId id);
	VisualAttempt Prepare();               // 采样全部组与对象，旧∪新 damage
	VisualPurityReport VerifyPurity();     // 绘制后重新采样，检查绘制期写入
	bool Commit(std::uint64_t serial);     // 成功呈现/回执确认后推进已提交快照
	void TranslateCommitted(LONG dx, LONG dy);
	void InvalidateCommitted();
};
// Inkeys.UI.UI3:VisualDirtySampler（L2 分区）
bool IsVisuallyDrawn(const UiShapeClass&/UiSuperellipseClass&/UiSVGClass&/UiPNGClass&/UiWordClass&) noexcept;
void WriteVisualState(VisualStateWriter&, const <图元>&, bool position = true);
VisualSampler MakeButtonVisualSampler(ButtonClass&, VisualSamplerContext, const UiWordClass* secondary = nullptr);
VisualSampler MakeFixedButtonVisualSampler(const ButtonVisualParts&, VisualSamplerContext);
VisualSampler ColorPicker::MakeVisualSampler(VisualSamplerContext) const;
~~~

#### 3. Contracts

- 登记单位是**一个绘制块**：包络 = 该块全部像素的外接范围（含边框、点光外扩、抗锯齿、按压回弹 `GrowForPress`、文字 `contentScale>1` 放大）；状态 = 该块全部绘制输入（几何、颜色、透明度、内容版本 `ValRevision()`/`contentRevision`、按压、部件显隐、自绘参数）。按共享载体在绘制循环里逐槽改写的内容（扩展箭头、三档数字）按输入采样，不能按对象登记。
- 组表达实际绘制作用域：位姿、透明度层、裁剪、映射类别（主栏 Body/Grip/Rigid、翻页姿态与 presentation 原点）、常驻淡化/内容透明度。组状态变化使组内全部成员变化；组不可见时成员按不可见处理（与绘制门槛一致）。
- 采样只读、可重复：不得写对象；绘制阶段才写入的派生值须在准备时以同一公式先写入，或在采样器内纯计算。测试打开时 `VerifyPurity()` 必须为 0。
- 主栏：登记表在 `AdvanceAnimationsAndDeriveLayout` 全部推进之后、`PrepareLightingAndDemand` 之前准备；有 damage 时登记 `PanelMembers` 并构成呈现需求；`BeginFrame` 之后 `IncludeDamage`；成功呈现后 `Commit(attempt.serial)`；`TranslateCommitted` 与 tracker 重基准同步。失败恢复（`RetainForRetry(true)`、整窗替换、容量/设备变化）不由登记表负责，摘要相等不能取消这些重画。
- 主栏字号修正（V10 实机：按下按钮瞬间整窗）：按钮按压会以按压目标缩放作为字号修正目标（`ButtonDrawTransform` 的 `FontTargetScope`），标签的 `UiFontCorrectionClass` 随按压播放。宿主只在 `UIRendering::UncoveredFontAnimationsActive()` 为真时整幅兜底（未分类 + `RequireVisualRetry`）；只有已登记修正在进行时只 `AddDemand({true,false,false})`，脏区由登记表比较修正值得出。「已登记」的合同：主栏在 `state.visualPanels.Prepare()` 外包 `UiFontCorrectionClass::RegistryFrameScope(state.spec.FontFrameSerial())`，`WriteVisualState(word)` 在作用域内记下本字号帧序号；`RegistryCovered(frame)` 要求本字号帧被登记**且**本字号帧确实推进了修正值——零步长帧、同序号重入时修正未动，仍按未登记整幅，避免外层按钮裁剪后修正停在中途。作用域外的采样（纯度检查、翻页准备、测试）写 0，不登记；`Reset()` 清除。`FontAnimationsActive()` 语义不变（任一修正进行中），翻页仍按它整幅。Wrong：字号修正进行中一律整幅（按压期间每帧整窗）。Wrong：采样即永久置位、绘制时消费（过期记号会让别处或未登记的修正逃过兜底）。测试：属性脏区测试的开动画自然帧步骤 `n.anim.*`（主栏按钮、几何面板指针 Down/Up）必须零未分类帧且收敛后逐字节对照，否则返回 9；离屏关闭动画的步骤测不到这条路径。
- 翻页：每个 `BarPageSurface` 一个登记表，坐标为该场景 presentation 客户区像素。准备放在 `Advance` 末尾与同时间戳短路路径、`ConfigurePagination`、`SetBounds` 之后；`Render()` 内的推进不再准备（裁剪已按此前的准备确定）。登记表 damage（相对已确认快照）由场景内表面帧管线在开帧时并入（准备时有损伤先 `MarkChanged(翻页成员键)`，否则分类会把有登记的动画帧判为未分类整块），受理时只确认开帧时记下的那份候选（PPT 在 ULW 四步成功时、白板翻页块在光栅成功时）；`changedSincePrevious` 为真时递增 `damageRevision`，等待窗口回执的旧候选因此不再当前。`CapturePresentationCandidate`／`CommitPresentationCandidate(serial, inputEnabled)` 与 `CommitPresented` 只提交命中与面板，不推进登记表快照。字号修正系数在绘制时才推进（被裁剪拒绘的按钮不推进），修正动画进行中仍整幅（`ObserveFont` 按未登记处理），待字号解析前移到裁剪之前再交给登记表。布局、缩放、原点、字号策略、常驻透明度、背景模式、设备与生命周期、presentation 变化仍走整幅；订阅光照按 UI3 订阅者光照阶段（可见面板 ∩ 光照影响圆，旧 ∪ 新）。
- 候选：未确认候选最多 4 个；与最近一个未确认候选完全相同的准备复用其序号、不占新槽；被淘汰候选的包络累计保留。被淘汰的候选之后才确认时作废已提交快照，并把已提交、未确认与被淘汰候选的包络全部转为墓碑（屏幕可能停在其中任一状态），下一次准备按「全部旧包络 ∪ 当前可见包络」重画，移走或消失的对象也能擦除。
- 光影脏区算法与输入不变；登记表只负责业务 damage。窗口尺寸/容量继续使用原范围与预测策略，不以登记表 damage 代替。

#### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 对象状态或包络变化 | damage 含已提交包络 ∪ 本帧包络 |
| 状态未变（重复写同值） | 无 damage；主栏需求已分类时 1 像素保活 |
| 出现 / 消失（含组隐藏） | 本帧包络 / 已提交包络 |
| 注销（含已送出未确认的候选） | 墓碑擦除已提交与已送出包络，直到成功呈现 |
| 呈现失败 | 不 Commit；下一次准备继续与旧已提交快照比较 |
| 旧回执、重复回执 | 拒绝；不推进快照 |
| 候选被淘汰后才确认 | 作废已提交快照，全部旧包络转墓碑，下一次准备擦除旧包络并重画全部可见对象 |
| 已确认 A、候选 B 待回执时回到 A | 旧候选失效（`damageRevision` 递增）；像素按管线受理的候选比较，回到 A 的范围照常重画 |
| 隐藏或无像素候选的回执 | 只确认窗口与输入，不推进登记表快照 |
| 绘制阶段写入已采样字段 | 纯度检查报告对应对象名（测试硬失败） |
| 等待回执期间同一包络内又有变化 | `changedSincePrevious` 为真，翻页递增修订号并重画 |

#### 5. Good / Base / Bad Cases

- Good：悬停橡皮/形状面板按钮只刷新该按钮（原为整块面板）；取色器 Tone 切换只刷新取色器面板；翻页按钮悬停只刷新该按钮。
- Base：面板开合、主栏移动、底栏果冻形变时登记表给出组内全部成员的旧∪新，与整组刷新范围相当。
- Bad：在绘制代码里才 `Inherit` 子视觉，采样器读取 `inhX`——采到上一帧位置，纯度检查报告，移动时漏刷旧位置。
- Bad：新增绘制块只画不登记——像素变化不进入 damage，局部帧保留旧像素（终审实例：笔型登记少了激光按钮；粗细保持环进度由交互线程写入而未入采样）。
- Bad：组合登记（一个登记项覆盖多个子按钮/自绘块）只采样了底板、分隔线等「外框」部件，漏了子按钮自身的悬停/选中底板（`pct`/`fill`/`frame`）、子图标颜色与绘制时直接读取的输入——只改这些字段的悬停没有 damage、根本不呈现（V10 实机：粗细三档预设悬停无效果、无红框；后续又补激光外壳色、拨盘激活锚点与大圆高对比数字的实时预设值）。组合登记必须逐项对照绘制代码读取的每个字段；绘制时回写的值（数字内容/颜色、拨盘实时宽度）不采样，改为采样其输入或在准备时锁存。
- Bad：采样读取由其他线程随时写入、绘制时再读一次的值——准备与绘制看到不同的值。应在准备时锁存本帧值（粗细保持环进度、精调拨盘候选标志与有效值），采样与绘制共用；绘制若还要回写共享值，回写前再确认实时状态，不覆盖交互线程的写入。

#### 6. Tests Required

- Headless `ui3/visual-dirty`（`Tests/ui3/visual_dirty.test.cpp`）：直接写值/移动/同值、出现/消失、失败重试、延迟与陈旧回执、组传播、墓碑、重基准、纯度与易变字节、规范化与作废、`changedSincePrevious` 与候选去重。
- `app/bar-attribute-dirty`：动画阶段逐帧整幅读回，像素变化 ⊆ 生产 damage（登记表 ∪ 光影，返回 7）、纯度为 0（返回 8）；自然帧阶段（动画关闭）每个交互的局部保留画面逐字节等于整幅重画、变化必须触发呈现（返回 6），覆盖橡皮（含菜单）、形状、绘制属性（色块、笔型、取色器）、主栏按钮、More 浮层按钮与关闭键。
- 翻页内置检查（`app/bar-eraser-offscreen` 中的 `[PageControlUI3]`）：加载环四面 × 三倍率 × 两方向、逐按钮悬停/按下/取消/离开的局部 = 整幅对照；旧回执、捕获后失效保留。
- golden 35 场景逐字节一致；第二宿主、橡皮、图形属性、底栏吸附与基线一致。

#### 7. Wrong vs Correct

~~~cpp
// Wrong：推进时手写对象键或整组键，绘制块的包络/输入靠宿主记忆，漏写即漏刷或整块刷新。
ChangeValue(state.drawAttributeThicknessSliderNormalized, false, drawAttributeGroupKey);
tracker.Observe(drawAttributeGroupKey, wholePanelBounds);

// Correct：绘制块登记一次，每帧采样输入与包络；推进只登记分类键。
registry.Add(group, [&](VisualSample& out) {
	out.visible = IsVisuallyDrawn(region);
	out.bounds = Map(GrowForPress(RegionEnvelope(), press));
	out.state.Real(sliderNormalized); /* …该块全部输入… */
}, "draw.thickness");
ChangeValue(state.drawAttributeThicknessSliderNormalized, false, registryDirtyKey);
~~~

~~~cpp
// Wrong：翻页回执确认时重新采样或提交最新准备，捕获后的变化被当作已呈现。
surface.CommitPresentationCandidate(serial); visuals.Commit(visuals.Prepare().serial);

// Correct：开帧时记下本次准备的候选，提交成功（PPT 四步、白板块光栅）时由表面帧管线只确认这一份；回执只提交命中。
pipeline.BeginDamage(surface, &visuals, &preparedAttempt, false, false); // BeginFramePlan
decision.CompleteAttempt(succeeded); pipeline.Accept(plan.revision, overlay); // 内部 visuals.Commit(开帧时的序号)
~~~

### UI3 共享鼠标光照通知贡献合同

修改 `BarPageSurface::PublishSharedLighting`、光照到局部 damage 的映射或分页订阅时适用。目标是光源与窗口无交集时不唤醒窗口，同时保留擦除旧光的必要帧。

- `SetSharedLightingSubscribed(bool)` 管理目标订阅；`PublishSharedLighting(const SurfaceSharedLighting&, LightingDomain = Desktop)` 保存该域最新值与 revision。注册、移动、Reset 和销毁使用同一注册表锁，锁外只调用复制的 hooks，不能保留裸 impl 指针。
- **光照域**：共享光照按域独立——桌面（桌面主栏发布；PPT 翻页、桌面形状编辑器订阅）与白板（白板主栏发布；白板翻页、白板形状编辑器订阅，见 [whiteboard.md](whiteboard.md) 3.1a）。每域一份注册表，订阅令牌跨域唯一；`ReadSharedLighting(domain)`、`AddSharedLightingSubscriber(query, domain)` 默认桌面。`BarPageSurface::SetSharedLightingDomain` 换域时改订并按映射变化整块。组件页预览用自有状态机，不经共享光照。
- **主光（第一光源）**：桌面不变（按当前工具落在对应按钮，没有对应工具时落在主按钮）；主按钮锚点只在实例策略 `showMainButton` 为真时提供，白板不借隐藏主按钮。组件页预览按沙盒当前工具（`ToolMode()`）找对应且可见的按钮，不再取第一个可见按钮。工具按钮恒在主栏固定段内，不设回退；锚点暂不可用（如首帧）时沿用“无锚点不点亮”。
- **光照损伤只此一份**：点光影响范围 `ResolvePointLightInfluence(x, y, radius, padding)`（状态机、绘制器、共享订阅共用）、`ResolveSharedLightInfluence`；“光照是否变化”用 `SameSharedLighting`、`SharedPrimaryLightChanged`、`SharedCursorLightChanged`；两次光照间受影响的边框带 `ResolveSharedLightBorderDamage`。翻页主光变化不再整块：主光、点光各自只并入受影响面板边框带（旧 ∪ 新），映射或光影总开关变化才整块。形状编辑器（无脏区登记）只在光照经过其面板边框时才重画整块单块。
- `Impl::NeedsLightingUpdate(before, after)` 使用最近成功呈现的可见面板和倍率，检测旧/新 primary/cursor 范围与真实边缘 damage 的交集；已有业务 dirty 不属于本次光照贡献。只有相关变化才收集 hooks，不因其他目标动画唤醒远处目标。
- Render owner 在共享帧 Advance 中应用最新光照。primary 与 cursor damage 各取旧/新贡献并集；移出、隐藏或强度归零仍擦旧光。mapping 或总开关变化整块重绘，同时更新两路历史范围。
- 布局、业务、动画 Continue、设备重建和失败 Retry 保持各自请求；光照过滤不提前消费失败 damage。无 damage 的稳定回调不执行 GetDC/提交。
- 实际 `app/bar-eraser-offscreen` 覆盖远处光移动不唤醒、进入/离开窗口唤醒、Reset 退订与真实呈现事务；多目标基准验证稳定后不持续回调。headless 纯数学测试不能替代这些集成检查。

| 情况 | 必须行为 |
| --- | --- |
| cursor 旧、新范围都不影响本目标 | 更新全局快照，不发该目标 wake |
| cursor 从目标内移到外部 | 旧光贡献进入 damage，安排擦除 |
| 同一区域亮度变化、已有业务 dirty | 有效光变化仍通知；无效变化不借旧 dirty 唤醒 |
| primary 与 cursor 同时变化 | 按公共规则重绘，同时推进 cursor 历史范围 |
| 布局/epoch/显隐、动画或失败重试 | 独立请求与成功呈现合同保持 |
| 订阅目标同时 Reset/移动/销毁 | 注册表保护生命周期，锁外不解引用已移走的 impl |

### UI3 Bar 底栏二维吸附事务合同

#### 1. Scope / Trigger

修改 UI3 Bar 的底栏捕获、主按钮直拖、水平居中、弹性映射、成功呈现快照或吸附提示时适用。水平居中是竖向 `Floating / BottomDocked` 的正交状态，不得把两轴合并成互斥枚举。

#### 2. Signatures

~~~cpp
enum class BarBottomDockCenterMode : std::uint8_t { Free, Centered };

struct BarBottomDockHorizontalMapping;
struct BarBottomDockPresentedSnapshot;
bool ShouldDeferBarBottomDockReleaseHandoff(
	bool dragActive, bool directDragStillOwnsWindow,
	bool directTranslationPending) noexcept;
POINT ResolveBarBottomDockFrameTranslation(
	unsigned long long frameTransitionSerial,
	unsigned long long observedSerialBefore,
	unsigned long long observedSerialAfter,
	POINT latestTranslation, POINT presentedTranslation) noexcept;
BarBottomDockSpringResult AdvanceBarBottomDockSpring(
	BarBottomDockSpringState& state, double targetDip, double dtSeconds,
	bool animationsEnabled = true, bool preservePresentedOffset = false) noexcept;
struct BarBottomDockFramePresentationDecision
{
	POINT translation;
	bool deferred;
};
BarBottomDockFramePresentationDecision ResolveBarBottomDockFramePresentation(
	unsigned long long frameTransitionSerial, POINT frameTranslation,
	unsigned long long observedSerialBefore, unsigned long long observedSerialAfter,
	unsigned long long deferredTransitionSerial, unsigned long long presentedTransitionSerial,
	POINT latestTranslation, POINT presentedTranslation) noexcept;
void BeginBarBottomDockTransition(std::atomic<unsigned long long>& serial) noexcept;
bool TryBeginBarBottomDockFrameTransition(
	std::atomic<unsigned long long>& serial,
	unsigned long long consumedSerial, bool dragActive) noexcept;
unsigned long long FinishBarBottomDockTransition(
	std::atomic<unsigned long long>& serial,
	std::atomic<unsigned long long>& deferredSerial, bool deferWindowMove) noexcept;
bool SeedBarBottomDockCaptureBottom(
	BarBottomDockSpringState& spring,
	BarBottomDockMode presentedMode, BarBottomDockMode nextMode,
	double presentedBottomScreenY, double nextBaseBottomScreenY,
	double zoom, bool animationsEnabled) noexcept;
bool SeedBarBottomDockDetach(
	BarBottomDockSpringState& spring, BarBottomDockSpringState& captureBottom,
	BarBottomDockMode presentedMode, BarBottomDockMode nextMode,
	double presentedBaseTopScreenY, double presentedTopScreenY, double presentedBottomScreenY,
	double nextBaseTopScreenY, double nextBaseBottomScreenY,
	double zoom, bool animationsEnabled) noexcept;
// 调用方持有 directWindowDragMutex；layoutTranslation 是被吸收的布局像素。
void BarUISetClass::RebaseBottomDockPresentedWindow(
	POINT directTranslation, POINT screenDelta = {}, POINT layoutTranslation = {}) noexcept;
BarBottomDockVerticalMapping ResolveBarBottomDockVerticalMapping(
	double baseTopDip, double baseBottomDip, double elasticOffsetDip,
	double captureBottomOffsetDip = 0.0, bool preserveCaptureBottomOffset = false) noexcept;
BarBottomDockVerticalMapping ResolveBarBottomDockRecoveringVerticalMapping(
	double baseTopDip, double baseBottomDip, double elasticOffsetDip,
	double captureBottomOffsetDip = 0.0, bool preserveCaptureBottomOffset = false,
	bool preserveElasticOffset = false) noexcept;
BarBottomDockGrabAnchor ResolveBarBottomDockGrabAnchor(
	const BarBottomDockVerticalMapping& mapping,
	double rootYDip, double actualHeightDip, double pointerScreenY,
	double screenOriginY, double translationY, double zoom) noexcept;
BarBottomDockShiftedShape ResolveBarBottomDockShiftedShape(
	const BarBottomDockVerticalMapping& presented,
	double presentedOriginY, double presentedTranslationY, double presentedZoom,
	double nextOriginY, double nextTranslationY, double nextZoom,
	double nextTopScreenY) noexcept;
BarBottomDockAnchoredVerticalMappingResult ResolveBarBottomDockAnchoredVerticalMapping(
	double baseTopDip, double baseBottomDip,
	double desiredTopDip, double desiredBottomDip, bool pinBottom) noexcept;
bool ShouldDeferBarDirectWindowMove(
	unsigned long long awaitedTransitionSerial,
	unsigned long long candidateTransitionSerial,
	unsigned long long observedSerialBefore,
	unsigned long long observedSerialAfter,
	unsigned long long deferredTransitionSerial,
	unsigned long long presentedTransitionSerial) noexcept;
RECT ResolveBarFixedDragEnvelope(
    const RECT& currentContentBounds, const RECT& predictedEnvelope,
    const RECT& presentedContentBounds, double zoom,
    double horizontalMarginDip, double verticalMarginDip, LONG paddingPx = 0) noexcept;
RECT ResolveBarBottomDockCapacityEnvelope(
	const RECT& elasticBaseBounds, double zoom,
	double horizontalOutsetDip = BarBottomDockVisualLimitDip,
	double verticalOutsetDip = BarBottomDockVisualLimitDip) noexcept;
~~~

#### 3. Contracts

- 水平捕获目标是当前显示器 `monitorBounds` 的水平中点；参与居中的几何只包含主按钮、主栏及可见描边的联合外框。扩展面板不参与中心计算或拉伸，只按其按钮锚点的二维映射差值刚性跟随。
- 水平捕获只在竖向已 `BottomDocked`、主栏展开且联合外框中心进入 `BarBottomDockCenterThresholdDip = 40 DIP` 时生效；边界值允许捕获，严格越界立即脱离。竖向继续使用 `BarBottomDockThresholdDip = 20 DIP`；折叠或竖向脱离必须结束水平捕获。
- Down：`ResolveBarFixedDragEnvelope` 一次覆盖当前内容、同环境最后成功的真实 content seed、两轴捕获/恢复及提示光影预测；旧透明 viewport 不作为 padding 输入，否则每个新 session 都会累计扩窗。`lastPresentedContentBounds` 与 `committedAnchor` 只在完整成功后同步保存，吸收时不单独平移，按 anchor 差提供保守 seed；实际成功形状交接/当前内容/预测仍负责完整包含。四 API 成功后 `BarFixedDragSurface::Freeze` 冻结本 session/display/zoom 的 viewport、capacityOrigin/size、source 和 HWND size，并退休上次释放表面；准备失败不能提前退休。透明 HWND 允许越屏，不扩大 UI 自身可见边界；held 包络溢出须取消手势，不能追扩。
- Held：native translation 从 Down 成功值加连续有效输入差生成，clamp 坐标不随吸附 mode 改变，抓手/顶边与 T 同 tuple 发布。底端/居中远端误差相对稳定世界目标恢复，再用 `ResolveBarBottomDockWorldTargetDip` 扣同帧 monitor origin、T 与 zoom；不能让世界目标随 HWND 平移，稳定映射继续保留 partial dirty。
- Up/Cancel：若最后正常输入 pendingT 尚未等于 presentedT，先在同一成功 held session/环境的固定表面提交它：只按 pendingT−presentedT 移动 W，S/size/target 不变，真实指针仍已释放；失败不吸收、不推进成功。稳定 tuple 与最终 ULW 屏障都确认 session/serial；该次末笔在最终几何锁内CAS取得phase并RAII持有至四API/成功snapshot发布，防止新Down预发布窗口读旧抓点。workspace/minimize延后到此步成功，下一帧才进入释放交接；零T也须等原phase交接。含 T=0 的正式释放都从最后完整成功 shape 恢复规范 root，首候选只播种不积分。几何锁内保存成功 HWND 绝对矩形 W、source S 和 capacity size；释放后的 layout viewport V=W−monitorOrigin−frameT、capacityOrigin C=V−S，窗口位置/source/size 保持，只让内部 UI 恢复。Up 恢复期间暂时保留该基准；恢复结束的最后 idle 帧必须解除释放表面保留，重新走原有 ViewportController 与屏幕包含规则收缩 HWND，允许此时原点/source 改变。不得用长期保留大窗口规避闪烁，以免增加下层绘制负担。失败不推进冻结基准，同一释放 session 只捕获一次；最后 idle 帧收窗或下次 Down 成功时退休。display/zoom、workspace/minimize 或内容超出保留表面时显式失效并重准备，不能以已结束手势的 Cancel 形成无限重试。
- 释放末笔补帧的例外：真实 Up 后，点击展开等布局变化可能超出旧 held 表面。`bottomDockReleaseInputFlush` 几何校验失败须撤销 `fixedDragSurface` 和释放表面，保留 pendingT、presentedT 与成功快照并要求 visual retry；下一帧按普通 Up 吸收尾输入及重准备，不能对 inactive 手势请求 Cancel 或反复尝试同一旧表面。真正 held 的溢出仍按原取消合同处理。
- 横纵 mode、phase、elastic offset、直接窗口位移和显示环境共用 `bottomDockTransitionSerial` 的同一发布事务。交互线程必须先计算完整两轴候选，再发布偶数稳定 serial；渲染线程不得提交只包含一轴新状态的帧。 deferred barrier 必须在偶数 serial 发布前写入；屏幕抓手 X/Y、top 和 T 整组发布。显示屏障只标记 barrier 或发布整组载荷，不能半组改写抓手；首次抓取与普通采样也不能在稳定 serial 之外补写其中一轴或 barrier。
- 输入、折叠和白板请求的写者必须先通过 `BeginBarBottomDockTransition` CAS 独占奇数 serial，禁止多个 `fetch_add` 写者重叠形成伪稳定偶数。渲染自动写回必须用 `TryBeginBarBottomDockFrameTransition` 同时满足未抓取且 serial 仍等于本帧已消费版本；资格失效就丢弃候选并保留 dirty 重试，不得替旧位图升级到更新输入的 serial。在 PrepareLightingAndDemand 之前作废候选时，必须调用 `BarPresentDecision::RequireVisualRetry()` 同时补 visual demand 和 full dirty；仅 RetainForRetry/RequireFullDirtyRetry 不会令 ShouldPresent 为真，不能保证静止后的正确帧上屏。写事务仅包含短暂本地/原子更新，不跨 D2D 呈现或外部锁。
- 这两组偶数/奇数版本快照（期望 `bottomDockTransitionSerial` 与已呈现 `bottomDockPresentedMappingSerial`）的写者在领取奇数后、写 relaxed 载荷前设置 release fence，写完后以 release 发布偶数。读者先 acquire 读偶数，读取全部 relaxed 载荷后设置 acquire fence，再重读版本并仅在相等时接受。新增读取点或写者必须保持这个配对；只靠末尾 acquire load 不能保证载荷先于校验。运行期形态变化仍用原有 deferred barrier 处理，不能把未来 barrier 当成成功呈现。
- 按住时 Free/Dragging 阶段由输入 tracker 拥有，渲染不得强制写成 Stable 或程序化居中；不一致的折叠/居中候选需等完整新 tuple。显示位置的拖动所有权也读取同帧 `bottomDockDragActive`，不另读实时 direct phase 拼接帧状态。
- 松手发布 `bottomDockDragActive=false` 后，`directWindowDragPhase` 仍可能短暂为 `Dragging`。只要仍有待吸收直移或上一成功帧仍为 held（包括 T=0），渲染线程在取得稳定 release tuple 后必须返回 Retry；phase 空闲后先完成上述末笔正常位移提交，再把 phase 原子切到 `Absorbing`，在 `directWindowDragMutex` 内吸收 translation、重基准成功快照并执行 `PositionUpdate()`，然后才允许释放态布局和既有换向动画。
- 交互重基准、直接 `SetWindowPos` 失败回滚和下一手势起点只读取最后成功呈现快照。水平 tracker 的输入必须是指针驱动、未形变的主体中心；形态呈现 barrier 只能确认窗口位移已提交，不得用视觉主体中心改写抓取偏移或 tracker 基准。显示环境重基准也不能用当前 pointer 减已限位/滞后的呈现中心重抓；抓取偏移保持原逻辑点，仅通过 `ScaleBarDragGrabOffsetForZoom` 随实际呈现 zoom 比例缩放。水平捕获与脱离首帧必须从已显示像素播入恢复平移，不能把逻辑锚点切换表现为 HWND 跳变。
- D2D 几何计算完成后到 ULW 之间，交互线程仍可发布采样。最终目的地必须在 `directWindowDragMutex` 内读取同一稳定偶数 serial 下的目标/实际 translation、最新 deferred barrier 和成功呈现 serial：当前帧已包含尚未上屏的 barrier 时，位图必须与帧内 translation 成对提交，后续普通采样不能迫使首次吸附饥饿；若更新的形态/显示 barrier 晚于当前帧，或提交前读到发布中/不一致 tuple，则放弃 ULW、配对 EndDraw 并保留完整重试，不推进成功快照或伪报 ULW 失败。held Docked/Centered 的像素始终配对 frame translation，不能在绘制后换用旧实际 T；只有纯 Floating 的普通过期帧继续使用实际已呈现 translation，避免拉回已直移 HWND。
- 交互侧发布原生直移候选前必须调用 `ShouldDeferBarDirectWindowMove`，同时满足本地 `awaitedTransitionSerial == 0`、全局 `deferredTransitionSerial <= presentedTransitionSerial` 和 candidate/前后 serial 为同一稳定偶数，不能用本地 awaited 代替全局屏障。屏障未呈现时只能让完整渲染接管；纯 Floating 在屏障解除且 tuple 稳定时必须允许合法直移；Docked/Centered 禁止先搬旧位图，必须由 ULW 同帧提交位置和抵消后的新像素。不能用禁用全部直移或每输入清 `committedWindowScreenBoundsReady` 伪造通过。测试 sink 仅在 `INKEYS_ENABLE_UI3_PRESENTATION_HARNESS` 下保留离屏轨迹适配；生产由 Window owner 执行 `SetWindowPos` 并返回完整回执，不能将测试 sink 的同步成功当成入队成功的合同。
- 主按钮及 Logo 使用水平刚性抓手映射并保留既有竖向果冻；主栏背景、普通按钮、图标和文字使用独立二维主体映射。主栏近端随抓手移动，远端吸附稳定居中边界：右向展开从中心左侧进入时拉伸、越过中心后压缩，左向展开镜像；捕获、脱离和恢复中重新捕获的远端都必须从上一成功像素按新旧 HWND 位移反推。绘制、dirty、viewport/capacity、PointLight 逆映射、第三光源接受区和命中必须按刚性抓手/主体映射分类；竖向普通抓手输入保留 24 DIP 视觉保护；水平 40 DIP 捕获带内的刚性抓手偏移以及从成功像素反推的远端初值必须精确保留，不能按 24 DIP 截断而造成捕获或脱离跳帧。水平弹簧须允许连续从超出常规保护范围的有效初值恢复，保持原频率、阻尼与动画开关语义。水平捕获带、实际抓手/远端恢复范围、Gaussian 外扩和抗锯齿余量都进入保守包络。
- 水平果冻只属于手势：从上一成功像素播种近端/远端弹簧（`gestureHorizontalHandoff`）仅在按住、刚松手或 drag session 改变时发生；缩放倍率、显示快照（DPI/`uiBaseScale`/显示器/工作区）与场景接管引起的 zoom/serial/centerMode 变化不播种，弹簧保留 DIP 值继续推进，屏幕连续由显示过渡/放置动画负责；场景接管清零弹簧后置 `bottomDockProgrammaticHandoff`，在最后成功帧追上（交接元组一致）或新手势按下前，旧按住快照不能再触发播种。交接元组不一致的帧（`bottomDockHorizontalHandoffPending`）必须重收集内容外框，不得沿用旧倍率缓存。根 X 由 `workspaceEntryRootTween` 或 `displayTransitionActive` 持有且本帧未派生居中（`bottomDockCenteredRootApplied == false`）时，远端随根刚性移动（与 Free 相同），不能钉在最终居中边界。Centered 远端目标取居中姿态下主栏自身远端 `baseFar + placement.mainCenterDip - mainButton.x`，不取主按钮与主栏联合外框远端：稳定展开时二者相等，换向过渡中联合远端会落在主按钮边上而拉伸/压缩主栏。`app/bar-workspace-centering` 的进入矩阵与 `ProgrammaticRigidity`（缩放步进/逐帧滑动、非拖动 DPI 变化）逐成功帧断言 `horizontalMapping.scaleX == 1`。
- 程序性、无活跃指针的纵向捕获只由最后成功呈现的 Floating -> BottomDocked 识别，继续以旧 `monitorOrigin + visualBottomDip * zoom + directTranslation` 和新基准底边反推 capture-bottom 初值；不得按上一候选 mode 消费捕获。首次成功捕获帧不推进该弹簧，跳帧或失败需从同一旧成功像素重新播入。20 DIP 输入阈值不能约束上一画面距 dock 的距离，故捕获底端初值可超出 24 DIP；生产 Docked/Recovering 映射须启用 `preserveCaptureBottomOffset`，弹簧用 `preservePresentedOffset` 连续恢复，并把实际捕获范围与原抓手范围纳入 capacity/viewport。
- 手动 Down 通过同一最后成功 mapping 的逆映射和实际按钮可见高度计算交互阈值用的归一化抓点；顶边屏幕目标从该成功 `visualTopDip` 初始化，之后只累计有效指针增量。顶边目标、drag session、top-anchor-valid、两轴 mode/phase 和 translation 必须同一 seqlock 发布；渲染不再消费抓点比例。DPI/显示交接保留顶边屏幕目标，直移/布局吸收也不得再给它叠加一次位移。原生两轴位移分别以成功抓手/顶边减成功 T 为本地基准，目标 T 由连续有效抓手/顶边减该基准计算，不能在 mode 边界归零；显示环境确认时同源重基准，不能用未形变raw root中心放大再次起拖的首次位移。Down发现pending translation不同于成功值时须沿既有回滚分支对齐。MainButton/Logo/MainBar 共用实际竖向仿射，命中仍逆映射成功图像。
- 手动模式/session/显示环境交接用 `ResolveBarBottomDockShiftedShape` 计算 `D = targetTopScreenY - presentedTopScreenY`，完整搬运成功顶/底端点，首张成功候选不积分弹簧；失败/跳过候选仍从同一成功形状重算。`ResolveBarBottomDockAnchoredVerticalMapping` 显式接受顶边和底边，禁止由固定抓点与底边反推高度或顶边。按住时顶边只随正常输入整体平移；底端弹簧独立恢复，形变后的实际抓点允许随该形变移动。
- 手动恢复统一使用顶边偏移弹簧与独立形状弹簧：held Docked 的形状误差相对稳定世界底端目标，释放后重基到规范 baseBottom；Floating 是高度相对 baseHeight 偏移，不依抓点位置分支。正高度保护只推开底端并返回 `constrained`，重基形状弹簧及其速度，不能上推顶边。Floating 顶边偏移非零时 rigidGrip、rigidOverlay、绘制/dirty/光源/命中也使用该偏移，不能仍沿旧固定 baseTop 的零刚性偏移。成功快照 `dragActive` 只记录真实成功帧；Up/取消与其不同即先原样接住成功形状，两弹簧速度清零，下一成功帧后才恢复，失败重试不消费该交接。
- 纵向脱离仅由最后成功的 BottomDocked -> Floating 触发 `SeedBarBottomDockDetach`，按成功屏幕顶/底和候选 base 反推普通/底端弹簧位置，保留当前指针正常平移后的完整高度。首个脱离候选不积分任一弹簧，失败/跳帧仍从同一成功形状重新播种；Recovering 的成功初值可用 `preserveElasticOffset` 超过 24 DIP，既有频率/阻尼及普通输入保护不变，真实范围进入容量预测。
- 释放吸收将布局移动 A 像素、实际 residual translation 减去 A，成功快照必须同步移动两轴 base/visual/grip 绝对 DIP 端点 A/其成功 zoom。indicatorBounds 是布局像素，按钮/shape hit bounds 是绝对 DIP，二者随吸收平移；scale 和相对弹性/刚性 offset 不平移。吸收不改变屏幕中心；真实 `screenDelta` 才移动 main/raw/body/visual center。保持既有奇偶 serial 和几何锁到命中发布的事务，不用真实 HWND 移动补偿内部坐标。
- 场景入口由渲染线程的 `BarWorkspaceSceneState` 统一处理：首次布局完成后，Desktop 首次进入 PPT/Whiteboard 才捕获位置、显示器、两种展开方向、fold、dock 和 center 基线。进入前主栏状态（底栏含居中底栏 / 底栏折叠 / 悬浮 / 悬浮折叠）由“通用 → 位置”的场景策略（`UI.Bar.Workspace.{Ppt,Whiteboard}.AutoDockMask` bit0..3，默认仅底栏）决定：命中则变为居中底栏、水平居中于目标屏、底沿距屏底 `5 DIP`，折叠态同时展开，`Direction`（0 不改变/1 向右展开/2 向左展开）改写展开方向并同步 `mainBarLayoutSide`；未命中沿用旧行为（仅已展开 BottomDocked 贴底并保留 Centered/Free，浮动或折叠不改变形态）。策略只在 Desktop→PPT/Whiteboard 的 Enter 边沿评估，PPT↔白板互切与 Leave 不重新套用，桌面基线先于接管捕获，退出整体还原。接管前若不是“展开的居中底栏”（折叠/悬浮/普通底栏）或展开方向被翻转，渲染线程置 `workspaceEntryRootTween`：根 X 只由 0.4 秒放置动画持有，期间暂停按当前宽度实时居中（`ShouldDeriveBarBottomDockCenteredRoot` 两处调用都以其作 farEdge 门禁），动画结束或下次场景边沿清除，否则展开宽度动画与放置动画每帧互相覆盖导致根 X 往返、主栏偏离中心。`app/bar-workspace-centering` 的进入矩阵断言进入动画期间根 X 无往返。纯函数 `ShouldTakeOverBarWorkspaceEntry` / `ResolveBarWorkspaceEntrySide` 位于 `Bar.BottomDock.h`。PPT↔Whiteboard 不覆盖桌面基线，最终离开恢复基线；Y 从最后成功屏幕位置沿既有 0.4 秒动画返回，关闭动画则当帧归位。返回期间复用场景动画所有权，禁止普通底栏归位截断 Y；返回尚未完成又进入工作区时不能把中间位置覆盖为新的桌面基线。原屏幕消失时按显示快照回退并钳制可见目标。此合同替代旧 PPT 进入/退出强制居中以及白板强制展开/退出折叠策略，用户拖动的水平捕获规则不变。
- 启动时已有的展开中置底栏发布为稳定居中。折叠时退出居中但不移动主按钮；底栏重新展开时只在最终展开联合外框仍位于 40 DIP 阈值内时无提示捕获。桌面首次放置必须在首次方向分类前初始化为向右展开（主按钮居左），白板入口保持既有方向。稳定居中展开时保持渲染线程当前布局方向，不得因动态 HWND 包络重新换边；离开居中后普通换向仍按既有关键帧执行。
- 底栏 `PositionUpdate()` 只能把最后成功呈现的水平模式作为方向分类门禁：`Centered` 时保持当前布局方向；非居中时遵守 `UI.Bar.ExpandDirectionAdjustment`，中轴线模式只有有限且大于零的显示参考宽度才可按中轴分类，空间不足模式在完整稳定目标宽度可用后由主栏布局策略判定。首帧零宽、无效宽度或动态 HWND 包络都不得自行产生新方向。
- `BottomDocked + Centered + Stable + Expanded` 且无拖拽、水平弹簧或普通显示环境切换时，主按钮 X 是稳定居中的唯一根位置。渲染线程必须在主栏、主按钮和按钮动画值推进后，同时在 Popup、颜色面板、粗细面板等下游绝对几何派生前，以主按钮、主栏及两者当前可见描边的联合外框反推 `mainButton.x`，同步 `displayCenterX`，再重新执行 `MainBar.Inherit(Center, MainButton)`；整个既有继承树必须在同一帧消费新根节点。主栏动画不得因每帧居中派生而重启，属性面板、More、Popup 和提示框不得参与中心计算。实际新的主栏布局批次必须同步重定向在途子按钮的位置动画，即使该子按钮目标未变，也不能继续旧批次的进度或曲线而与新父布局叠加成往返；独立按压、悬停与内容动画仍保持各自所有权。PPT/Whiteboard Enter/Switch/Leave 的竖直过渡由既有 `whiteboardDockAnimationActive` 识别，只把 Y 留给 `displayCenterY`；X 继续按当前联合几何反推。实际根反推和 viewport 根范围共用 `ShouldDeriveBarBottomDockCenteredRoot(..., displayTransitionActive, workspacePlacementActive)` 的完整门禁。捕获、拖拽、脱离、恢复、Free、浮动、折叠和普通显示切换继续由原状态机持有根位置；最终 Leave 保留既有独立恢复路径。
- 稳定居中不得再维护逐帧 layout correction、补偿平移、pending/in-flight rebase、方向锁存或遗留换向清理状态。viewport 预测必须从主栏 `x/w` 和描边的完整动画 range 保守反推根节点 X range，并把该 range 传播给主按钮、主栏及继承子视觉；禁止用全局 correction outset 扩张包络来代替真实父几何范围。
- 一次二维主体命中必须先捕获一个成功呈现快照，再由同一 tuple 同时逆映射 X/Y；禁止两个轴分别读取 `BottomDockPresentedSnapshot()`，否则并发发布可能组合出从未成功呈现的映射。普通主栏按钮使用主体 X/Y，More 等刚性覆盖层继续使用原始刚性坐标，不能为复用而原地改写消息。
- 提示资格在手势内锁存，Desktop/PPT/Whiteboard 共用且不按白板场景抑制：浮动主栏真实进入底栏，或 `Free / Centered` 发生任意双向切换时建立；底栏内起拖但未发生转换时不显示。资格建立后，Free 阶段显示“底栏模式”，Centered 阶段显示“底栏模式 · 居中”；只有松手、折叠、取消或竖向脱离时清除，同一手势重新进入底栏可以再次建立。文案变宽必须先完成外框扩宽再交换文字，变窄必须先完成文字交换再缩窄外框；命中仍只发布成功呈现的实际外框。首次激活帧即使缩放仍为零，也必须把上次成功外框、当前外框和覆盖 Back 峰值、描边、第一/第三光源、Gaussian 与抗锯齿的完整包络并入 damage；失败呈现保留该 damage。
- 指示器的锚点是底栏二维映射的下游几何。映射变化时，只要指示器正在显示、退场或仍有上次成功边界，就必须标记其稳定视觉键并观察同源完整光影包络；不得因指示器自身文字、样式和显隐进度未变而跳过旧新边界 damage。
- 点击后的悬停抑制以物理屏幕坐标为准：窗口重基准产生的同坐标相对消息不得重新悬停；同一识别区域内只要收到一次真实屏幕坐标变化的 `WM_MOUSEMOVE` 就必须解除抑制，点击不是恢复条件。

#### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 同一采样同时进入竖向和水平捕获带 | 两轴与窗口位移一次发布，首个成功帧连续 |
| release tuple 已稳定，但直移 phase 仍为 `Dragging` 且有 pending T 或上一成功帧为 held | 当前帧 Retry；下一帧吸收并归位规范 root 后才执行释放布局，零 T 不跳过交接 |
| 浮动旧帧后夹入新捕获/按下/释放，再尝试渲染自动写回 | CAS 失败，旧帧不得确认新 barrier；后续微小 X 移动不能把未形变旧位图直移到 dock |
| 持续抓取的 Free/Dragging 帧 | 保留 tracker 阶段，不能逐帧 Stable 写回或自动居中 |
| 脱离候选失败后重试 | 首次成功前从相同旧屏幕形状重新播种，两弹簧都不提前积分 |
| 释放吸收后、完整重试前立即再按下 | 绝对映射与命中已重基准，屏幕端点及中心不变 |
| 非固定 held 段的完整 predicted viewport 超出旧 capacity | 先覆盖候选 viewport 再分配；source 必须落在实际 target 内 |
| 同 session/display/zoom 的固定 held 内容超出 Down 包络 | 取消手势并从成功 shape 退出；不能增大窗口、改 source 或提交裁剪候选 |
| 静止 Up、立即 Up 与恢复期 | 暂保留成功 W/source/size/target；立即 Up 先呈现末笔正常输入 |
| 恢复动画结束的最后 idle 帧 | 解除释放保留，由原viewport控制器按当前内容收窗；不可长期保留拖动透明预留，允许原点/source改变 |
| 连续新 Down/Up、环境相同且内容稳定 | fresh 内容包络不递归旧透明余量；重复同一手势尺寸不逐次增长 |
| 关闭动画，折叠底栏 Down 后微移 1px，未渲染即 Up 并点击展开 | 旧表面补帧失败不消费输入或发布快照；撤销旧表面后正常释放并展开，最终清空 pending、收窗并回 Idle |
| 保留的释放表面不再包含当前内容 | 清除保留状态，保留 full dirty 并要求 visual retry；同 session 不重捕获旧表面 |
| 首次捕获候选未上屏或上一成功底边在 24 DIP 外 | 按成功像素重新播入精确底端；首帧不提前积分或裁短初值 |
| 手动重捕获旧底边 1773、基准 1824、zoom=2、有效指针已前进 47 | 成功形状先随有效抓点平移，首帧底边 1820；不得冻结在 1773，`c=e=-2` 仅是本例结果 |
| 指针静止且底边果冻继续，或抓在底边/取整邻域 | 顶边保持同一屏幕目标，底端独立收敛；不要求形变后实际抓点仍等于指针，不再有抓点奇点特判 |
| 本地 awaited=0 且全局 deferred>presented | 禁止旧位图直移；barrier 呈现后纯 Floating 至少允许一次合法直移，事件顺序可追踪 |
| 当前帧已包含未上屏 barrier，后续普通采样推进 serial | 位图与 frame translation 成对提交，保持首次形变连续 |
| 最新 barrier 晚于当前帧，或提交时 tuple 仍在发布 | 跳过 ULW，配对 EndDraw 并保留完整重试；不推进成功快照 |
| barrier 已成功呈现后的纯 Floating 普通过期帧 | 使用锁内实际 HWND translation，不回退帧内旧位移 |
| held Docked/Centered 候选间夹入普通新采样 | 使用与已绘像素配对的 frame T，不能用旧 presented T 或先直移旧位图 |
| 居中拖动严格超过 40 DIP | 水平进入 Free/Detaching，竖向底栏可保持 |
| 竖向脱离或主栏折叠 | 水平停止捕获并连续恢复，不保留不可见约束 |
| 底栏起始手势 `Free → Centered → Free → Centered` | 提示矩形持续可见，文案在普通/居中之间按防裁切时序双向切换 |
| 呈现或直接移动失败 | 两轴成功快照都不推进，下帧从旧 tuple 完整恢复 |
| 稳定居中主栏 `x/w` 正在变化 | 每帧从当前值反推主按钮根节点，联合可见中心保持显示器中点 |
| 捕获、拖拽、弹簧或显示切换 | 禁止根节点反推，原位置所有者继续工作 |
| 水平 24..40 DIP 捕获以及 39 -> 41 DIP 脱离 | 主按钮保持抓取点；远端从上一成功像素连续恢复，不能截断初值 |
| 新主栏布局批次遇到目标不变的在途隐藏按钮 | 子位置动画加入同一新批次；父子位移抵消时不能出现额外往返 |
| 居中态或窗口宽度为 0/非有限 | `PositionUpdate()` 保持当前布局方向，不创建换向批次 |
| 呈现快照在一次 hover 换算期间更新 | 本次 X/Y 仍全部使用已捕获的旧成功 tuple；下一消息再使用新 tuple |
| ULW/EndDraw 失败 | 现有 dirty/present 事务保留重试；不存在额外居中 rebase 状态 |

#### 5. Good / Base / Bad Cases

- Good：在 40 DIP 水平捕获边缘主按钮仍随正常拖动，远端从上次成功位置弹到居中边界；同目标隐藏按钮与新布局共享进度。竖直重捕获按顶边目标搬运完整成功形状，后续底端恢复不反推顶边；barrier 解除后纯 Floating 仍允许合法直移。
- Base：竖向弹簧继续使用默认 24 DIP 保护；稳定居中只派生根节点，普通直移沿用成功快照吸收。
- Bad：水平抓取偏移或远端初值按 24 DIP 截断；只验证主栏联合中心而不检查子按钮屏幕轨迹。另一个错误是给旧浮动画面补写新 serial，使输入误以为捕获已经显示。手动捕获冻结旧绝对底边、只测 height-only、或每个输入前清 `committedWindowScreenBoundsReady` 来绕过直移，都会形成测试自证，不能作为位置连续性验收。

#### 6. Tests Required

- Headless 覆盖水平 `-40/0/+40 DIP` 边界、严格越界、高速跨带、横纵同帧捕获、折叠门禁、展开自动捕获、左右展开联合外框和 100%/150% DPI；竖向 20 DIP 边界另行保持。
- Headless 覆盖稳定居中根节点所有权矩阵、左右展开、可见描边、无效几何、Draw → Selection 宽度单调与逐帧联合中心不变量、桌面/白板初始方向、零宽/非有限宽度方向保持、主体 X/Y 非恒等映射往返、扩展面板锚点、首次显现完整光影包络、失败快照、release handoff 门禁、当前/过期/发布中帧的实际 HWND translation 解析，以及浮动进入/底栏双向切换/未切换手势的提示资格。
- 固定手势回归通过真实 Seek/RenderLoop 检查 Down 成功后 source/size/capacity/viewport 不变、跨带 T 连续、Docked/Centered 无旧图直移、partial dirty 保留，以及零 T Up/Cancel、失败重试与包络溢出取消。Up 首帧保持成功表面，随后125帧恢复尾段必须观察到 HWND 相对 held 预留严格缩小（含动画关闭）；同 owner 先3次真实手势warmup，再连续6次立即/静止释放覆盖 Docked/Centered/Floating，不重新 Initialize；严格验证末笔正常位移、每次最终收窗及重复同一稳定手势无尺寸递增。真实短重放每次重新核对 PID/Logo 命中并区分 endpoint cursor ack 与成功画面；离屏 PASS 不等于肉眼跳变已修复。
- 折叠点击释放回归关闭动画，通过真实 Seek 的 `allowClick` 执行展开；微移与 Up 之间不得插入渲染。断言尾输入确实未提交、旧表面溢出帧不丢输入或推进成功快照，随后有真实释放提交，展开宽度超过旧预留，pending 归零且最终回 Idle。
- 几何验收覆盖 `r=0、33/81、38/81、0.5、1` 的 Down 逆映射和成功形状交接；固定输入时底端从1820到1824 px，顶边须始终为1658 px，而非旧求解器的1654.465116 px。输入再前进4 px时顶边只前进4 px；跨 zoom/origin/base/translation、正高度冲突、松手/失败重试分别保持同一端点合同。按住时不要求恢复基准高度，松手后才恢复布局；真实可见边框仍需人工验证。
- `app/bar-workspace-centering` 运行真实 RenderLoop/离屏 ULW，覆盖 Enter/Switch/Leave、快速反向、左右展开、合成 DPI/负原点以及有内容桌面→空 PPT 的 Freeze 成员（主栏定格按钮，非已删除的 Freeze 窗口）/隐藏锚点/渐隐。`app/bar-bottom-dock-transition` 用真实 mailbox/Pump/Seek 和同一 RenderLoop 覆盖成功形状交接、真实抓点与位置、失败重试、释放吸收与命中往返、PPT/Whiteboard 动画中拖动、提示及动画关闭；仅替换最终 ULW 与生产直移 sink，其余生产路径不变，并记录 SetWindowPos/ULW 顺序。两个入口在 harness 关闭时初始化产品窗口前返回 2。场景返回还须验证 dt=0 首帧不跳、多个成功 Y 移动帧、逐帧联合居中、返回中再次进入不污染桌面目标，以及动画关闭时首帧到位；仅终点有位移或宽度仍在动画不能证明 Y 动画存在。软件通过不代表真实 ULW/DWM、Office、最小化/恢复或手感已验收。
- 完整构建 `InkeysRepo.sln` 的 `Debug | ARM64`，并完成完整 `python Tests/run.py --all`；达到超时上限、只有选择集或缺少最终 PASS 都不能记为全量通过。手工检查横纵果冻叠加、脏区调试、动画关闭和多显示器切换。

#### 7. Wrong vs Correct

~~~cpp
// Wrong：旧窗口已经有透明预留，下一次又给它加边会跨手势累计增长。
ResolveBarFixedDragEnvelope(current, prediction, oldViewport, zoom, marginX, marginY);
// Correct：seed只含同环境最后成功内容；Up恢复期暂保留，最后idle必须收窗，下一Down重新预留。
ResolveBarFixedDragEnvelope(current, prediction, successfulContentSeed, zoom, marginX, marginY);
~~~

~~~cpp
// Wrong：分别发布横纵模式，渲染线程可能观察到半个吸附转换。
bottomDockMode.store(nextVertical);
bottomDockCenterMode.store(nextHorizontal);

// Correct：先 CAS 独占写者，再发布完整两轴 tuple；渲染写回还须验证已消费 serial。
BeginBottomDockTransition();
PublishBottomDockAxes(nextVertical, nextHorizontal, translation);
FinishBottomDockTransition(true);
~~~

~~~cpp
// Wrong：先平移视觉映射补偿中心，再等待未来成功帧把补偿吸收进根节点。
mapping = Translate(mapping, center - VisualBodyCenter(mapping));
QueueCenteredLayoutRebase(mapping.translation);

// Correct：主栏动画先正常推进，稳定居中态直接从当前子几何反推根节点。
const auto placement = ResolveCenteredRoot(
	monitorCenter, buttonVisibleWidth, mainBar.x.val, mainBarVisibleWidth);
mainButton.x.SetDirect(placement.mainCenterDip);
mainBar.Inherit(Center, mainButton);

// 二维命中仍必须从一次成功快照同时逆映射两轴。
const auto presented = BottomDockPresentedSnapshot();
const POINT body = UnmapBodyPoint(msg.x, msg.y, presented);
~~~

~~~cpp
// Wrong：release tuple 先进入布局，或过期帧用自己的旧位移覆盖实际 HWND。
LayoutReleasedState();
const POINT destination = frameTranslation;

// Correct：release 先等待直移接管；首张形态位图再与其帧内位移配对。
if (ShouldDeferBarBottomDockReleaseHandoff(
	frame.dragActive, directPhase == Dragging, translationPending))
	return FrameResult::Retry;
const auto presentation = ResolveBarBottomDockFramePresentation(
	frame.serial, frame.translation, serialBefore, serialAfter,
	deferredSerial, presentedSerial, latestTranslation, presentedTranslation);
// deferred 时不调用 ULW；仍配对 EndDraw、保留完整重试，不能推进成功快照。
const POINT destination = presentation.translation;
~~~

~~~cpp
// Wrong：手动捕获冻结旧绝对底边，并只看本地 awaited 就直移旧位图。
captureBottom = (presentedBottom - nextBaseBottom) / zoom;
if (awaitedTransitionSerial == 0) SetWindowPos(...);

// Correct：以独立顶边目标搬运成功形状；底端恢复不反推顶边，直移仍检查全局屏障。
const auto shifted = ResolveBarBottomDockShiftedShape(
	presentedMapping, presentedOrigin, presentedTranslation, presentedZoom,
	nextOrigin, nextTranslation, nextZoom, targetTopScreenY);
const auto anchored = ResolveBarBottomDockAnchoredVerticalMapping(
	nextBaseTop, nextBaseBottom, desiredTop, desiredBottom, pinBottom);
if (!ShouldDeferBarDirectWindowMove(awaitedTransitionSerial,
	candidateSerial, serialBefore, serialAfter, deferredSerial, presentedSerial))
	SetWindowPos(...);
~~~

~~~cpp
// Wrong：吸收后只减 residual translation，旧绝对端点会伪造屏幕位移。
RebaseBottomDockPresentedWindow(presentedAfterAbsorb);
// Correct：同锁重基准成功映射、布局命中与 residual；真实屏幕位置保持。
RebaseBottomDockPresentedWindow(presentedAfterAbsorb, {}, absorbedLayoutPixels);
~~~

### UI3 界面尺寸模式（大尺寸 / 小尺寸）合同

**范围**：`Experimental.Inkeys3.UI3.SizeMode`（0 = 大尺寸，默认；1 = 小尺寸），由设置 → 窗口和显示器 → 窗口 → 缩放分区首项“界面尺寸”切换。影响主栏、属性窗、状态指示器、翻页控件（PPT 与白板）、悬停提示和启动预览。

**单一尺寸源**

- `BarSizeMode` / `BarSizeMetrics` / `ResolveBarSizeMetrics(mode)`（`Bar.Metrics.cppm`）是唯一尺寸来源。
- 大尺寸 `BarLargeSizeMetrics` 必须逐项等于原常量；以 `app.exe --tool ui3-golden` 35 场景逐字节一致为回归门禁。
- 小尺寸 `BarCompactSizeMetrics` 取值（2026-11-20 实机反馈修正 1 由 35 DIP 网格改为 42.5 DIP 网格）：
  - 主栏高 42.5，圆角 8（与大尺寸一致）。
  - 1×1 按钮 32.5，四周与相邻间距 5（与大尺寸相同），两格跨度 70。
  - 主按钮 42.5×42.5，主按钮到主栏 5，附属面板间距 5，分割线高 28.5（32.5−4）。
  - 吸附形变上限 12.75（24×42.5/80），任务栏基础量 48（与大尺寸统一）。
  - 主按钮展开态超椭圆指数 5.14（大尺寸 10），使两档主按钮等效圆角均约 9.15 DIP（按对角线顶点与圆角矩形一致换算）；折叠态两档均为 3。
- 小尺寸主栏分割线与大尺寸同语义：画在两按钮之间间隙正中，不额外占宽（单行布局中 `columnBoundary` 项不推进行宽）；橡皮属性面板的小尺寸分割线同样落在组间间隙正中。
- 按钮预设不变：投影阶段把非分割线尺寸映射为 1×1（`IsCompactSizeBar`），列表布局以 `BarSizeMode` 求值。
- 禁止在新代码里重新引入独立的 compact 常量或开关；旧 `BarPptCompactPaginationEnabled` 与 32.5 硬编码分支已删除。

**落地与热切换**

- 设置线程只写 `requestedSizeMode`（同时写回配置）。
- 渲染线程在帧首把它落地为 `appliedSizeMode`；主栏拖动或直拖期间延后到松手。
- 投影、输入与 PageControl 一律读 `AppliedSizeMode()`，不能读配置或 requested 值。
- 落地帧依次执行：
  - 关闭附属属性窗、More，以及白板菜单（`RequestWhiteboardMenuDismiss`）。
  - 结算撤回外观，重新发布显示快照，通知 PageControl。
- 主体高度 `mainBodyHeight` 走 UiValue 动画。倍率倒数与主体高度按同一进度线性插值，混合期间暂停任务栏重定向；动画中开始拖动时直接落到终值。

**缩放基准**

- “任务栏基础量”成为所有设备的默认值：两档统一为 48 DIP（大尺寸倍率 48/80，小尺寸倍率 48/42.5）。
- “任务栏真实量”使主栏高度始终等于任务栏厚度：大尺寸倍率为厚度 ÷ 80，小尺寸为厚度 ÷ 42.5。
- 入口：`ResolveUiScaleBase(..., baseHeightDip, basicQuantityDip)`。

**小尺寸各部件**

- **主栏**：单行，撤回/重做常驻主栏，不可用时置灰；精简选择态（选择且无墨迹）与大尺寸一致，两者都隐藏；小尺寸没有撤回弹窗（`ResolveRecallChrome(..., compactSize)`）。底栏模式提示、形状步骤栏与主栏分离，间距同附属面板。
- **橡皮属性**：高 42.5，没有清空按钮；左侧是尺寸，右侧是“自动粗细”与“手掌橡皮”开关；尺寸预览超出面板时被裁剪；菜单宽度保持标准。
- **形状/More**：1×1 网格。形状类别固定一整行列数（大尺寸 6 个 2×2、小尺寸 12 个 1×1，宽均为 445），图形不足一行时靠左，面板至少一整行宽，顶栏（类别分段 + 关闭）铺满面板内宽；类别绘制裁剪在命中裁剪外放宽一个间距以容纳角标。More 列数为 `min(10, ceil(sqrt(n)×1.5))`，且不超过单行实际项数（两组分行时取较多的一组）。
- **1×1 角标**：1×1 按钮的角标中心落在按钮右上（倒转时右下）角点，可略微越出按钮；2×1 及以上保持内收 4 DIP，中间尺寸按最大边长线性过渡（`ResolveButtonBadgeGeometry`）。
- **属性窗水平限位**：非居中底栏时，两档的绘制属性、形状属性和 More 面板，以及小尺寸橡皮属性不越过主按钮外侧边——主栏向右展开时面板左边不小于主按钮左边，向左展开时面板右边不大于主按钮右边；未越过时保持以入口居中，工作区夹取在限位之后执行。统一入口 `ClampBarAttributePanelLeft`，居中底栏判定 `IsCenteredBottomDock()`；主按钮矩形按静止边长计算，绘制属性按目标布局计算偏移，避免随按压或展开动画抖动。大尺寸橡皮属性以 Clear 对齐橡皮入口为优先，仍按工作区裁剪。撤回弹窗以撤回按钮为中心且窄于主栏间距，天然不越界，未接入。
- **状态指示器**：没有胶囊。
  - 主按钮在绘制时向远离主栏一侧加宽并显示文字，节点几何不变；主图标位于加宽主按钮的外侧端（相对原中心偏移完整变宽量），文字位于图标与主栏之间。
  - 方向在开始加宽时锁定，折叠态或主栏方向变化后重新判定；居中吸底时保持居中。
  - 停靠方块与大尺寸同一逻辑：竖直中心落在主按钮超椭圆边框上、靠右端，可越出主按钮边框，但夹入窗口范围。
  - 点击加宽区收起状态，扇形按 42.5×42.5 主按钮计算。
- **翻页**：
  - PPT 控件 160×42.5，竖向转置。箭头、加页、更多为 1×1，页码横向 2×1、竖向 1×2；拖动 lane 5，间距 5。
  - 白板控件 155×42.5 / 192.5×42.5。
  - 命中合同与 Scene 共用同一几何源（`ResolveBarPptStandardPaginationGeometry(..., mode)`）。
  - 页码封顶 999；不显示状态词；页码一律立即换字。
  - 小尺寸根外框按 `lround` 取整，与 `ResolveSurfaceLayout` 同源。否则长边为非整数 DIP（如白板 192.5）时呈现外框多 1 px，拖动到位判定与保存永远不成立。
  - 拖动直移要求最后一次成功提交像素的档位与候选一致，且该档布局已落定（`committedCompact` / `committedCompactSettled`）。换档时置位 `compactTransitionPending`，采集到场景与外框都没有动画的帧才清除；不满足时走重绘。

**悬停提示**（仅小尺寸，仅未按键的真实鼠标）

- **输入线程**：每条轮询消息调用 `PublishHoverHintPointer()`，经交互反馈队列（固定身份去重）把“真实光标屏幕采样 + 主栏/More 命中按钮（带 More 标记）”投递到渲染线程的 `hoverHintSource`。
  - 命中包含选中和禁用按钮，排除分割线与颜色块。
  - 以下情况发布 `mouse=false`：按键、触摸及其他非鼠标移动消息；`WM_MOUSELEAVE`（小尺寸下未按键移动时注册 `TME_LEAVE`）；取消与捕获丢失。
  - 渲染端门禁不成立时作废来源，门禁解除后须等新的鼠标命中。
- **渲染线程**：文字依次取橡皮面板、形状面板、主栏按钮的 `HoverHintText()` / `name.content`，多行标签合并为单行。
  - 计时：500 ms 后显示，到点前经 `PublishBarHoverHintDeadline` 由交互 worker 唤醒一帧；已显示时在按钮间切换直接换字。
  - 定位：坐标按当帧原点（`monitorOrigin + bottomDockFrameTransitionTranslation`）换算。`ResolveBarHoverHintRect` 默认放在光标右上，放不下时翻到左侧或下方；可用区小于提示时先限尺寸，再夹进“工作区 ∩ 视口”。
  - 缩放：提示画在主栏自身的分层窗口内（不是独立窗口），尺寸、内边距、指针偏移与圆角（`BarHoverHintCornerRadiusDip` = 4 DIP）只按目标显示器有效 DPI 缩放（`ResolveBarHoverHintScale(activeDisplayDpi)` = dpi/96），不随主栏缩放、大/小尺寸档位或任务栏缩放基准变化；定位、阴影脏区外扩、绘制与下文小尺寸容量预留使用同一倍率。
  - 绘制与脏区：固定脏区键 `HoverHint`；包络并入窗口内容（不进入可见内容缓存）；小尺寸以加入提示前的包络为基准常驻预留容量。
- 以下期间不显示：折叠、拖动、主栏布局动画、形状面板时间线、More 开合、橡皮或形状面板开合动画、主栏隐藏。
- 翻页控件、构造提示栏、绘制属性的笔型扩展与 More 关闭键不提示。

**启动预览**

- Mini 读取 `SizeMode`。小尺寸预览高度与折叠外形为 42.5、圆角 8，缩放基准按档位计算。
- 两种尺寸分别缓存展开宽度：`CachedStartupBarWidthDip`（默认 470）和 `CachedStartupBarWidthDipCompact`（默认 352.5 = 42.5 + 5 + 8 键单行 305，分割线不占宽）。
- 首帧通知同批发布宽度与档位，主线程按发布的档位写回对应字段；主按钮到主栏间距按档位取 10 或 5。
- 大尺寸缓存仍拒绝小于 80 的宽度。

**测试要求**

- 大尺寸 golden 35 场景逐字节一致。
- headless 覆盖：
  - 尺寸度量与归一化、设置行，以及 `ResolveBarButtonListLayout` 小尺寸行。
  - 底栏分离间距，橡皮、撤回小尺寸布局，状态指示器小尺寸文字、停靠与扇形。
  - 翻页小尺寸合同、启动预览小尺寸尺寸与缓存、悬停提示定位。
- GUI 实机验收由用户执行。

### UI3 共享设备、串行帧与光影缓存契约

#### 1. Scope / Trigger

新增或修改 Bar、PPT、Setting 图形客户端，或修改 WARP/Hardware 选择、Bar 光影、脏区与分层窗口提交时，必须遵守本节。该契约不把暂存的 `IdtFloating`、Draw2 `DibSurface`、白板或定格自动迁入共享设备。

#### 2. Signatures

~~~cpp
enum class Backend : std::uint8_t { Warp, Hardware };
DeviceEpoch GetDeviceEpoch();
SharedAssets GetSharedAssets();
HRESULT PrepareBackend(Backend backend);
bool CommitPreparedBackend() noexcept;
void UIRendering::SetFrameDiffuseMaskGeometryScale(double scale);
~~~

每个 epoch 至少发布 `backend`、单调递增的 `generation`、实际 `featureLevel`、`ID3D11Device`、可选 `ID3D11Device1`、immediate context、DXGI factory/device 与 `ID2D1Device`。

#### 3. Contracts

- 启动默认创建 WARP epoch，请求 FL11.1/11.0；仅在 `E_INVALIDARG` 时用 FL11.0 重试。Hardware 只能显式准备；失败时不得破坏当前 WARP。
- 只有 RenderPipeline 线程能发布新 epoch 并串行调用客户端。客户端从本次 `FrameContext` 读取 epoch，在 `generation` 变化时于 `BeginDraw` 前重建自己的 context、target、GDI interop、RTV/SRV、brush/effect/mask 等设备相关资源。
- 共享 D3D11 device/immediate context、DXGI/D2D device 和 factories，不共享 Bar/PPT 的 D2D context/target 或 Setting 的 swap chain/RTV/SRV。每个回调覆盖该客户端完整绘制和呈现区间，禁止另起渲染线程或跨回调缓存 `FrameContext*`。
- Bar 主帧只保留一组 `BeginDraw/EndDraw`，`GetDC` 已承担必要提交，前面不得再调用显式 `Flush`。Windows 7 Platform Update 路径在 `GetDC` 前必须弹出所有 clip/layer。
- Bar/PageControl 在 DC 只作 ULW 的 `hdcSrc` 且没有 GDI 绘制时，`ReleaseDC` 传入空 `RECT`，准确描述源 DC 未被 GDI 修改。保留 `GetDC(COPY)`；不得以 D2D 或 ULW 的 dirty 代替 GDI 修改范围，也不得据此承诺特定驱动上的拷贝耗时。
- 动态光只长期缓存颜色停靠点/画刷和几何的 A8 预模糊遮罩；画刷位置、半径和透明度每帧更新。禁止缓存快速变化的最终光影帧或冻结布局状态。
- A8 遮罩按几何参数量化且有容量上限。生成时使用同一 D2D device 上的专用 device context，先用一组 `BeginDraw/EndDraw` 写 source target，再把 source 作为 Gaussian 输入，用第二组 `BeginDraw/EndDraw` 写 output；禁止在同一 draw span 中把仍绑定为 target 的 bitmap 当作输入。
- PointLight 圆角矩形正在等比动画时，必须通过 `SetFrameDiffuseMaskGeometryScale()` 把缓存查询归一到完整尺寸；实际动画几何继续使用稳定遮罩的分段落点，Gaussian 外扩宽度不得随圆角段一起压缩。禁止通过动画期间关闭第三光源 diffuse 来规避缓存创建，这会造成亮度变化和动画结束时的单帧创建卡顿。
- 稳态帧不得创建 Gaussian effect、command list、渐变停靠点、solid brush 或重新生成已有遮罩。`FillOpacityMask` 前临时切为 `D2D1_ANTIALIAS_MODE_ALIASED`，结束后恢复。
- 光源与控件扩展边界不相交时必须裁剪该光源的 diffuse/hard-light 绘制；D2D 全局 dirty clip 和 layered-window dirty rect 必须使用旧边界与新边界的并集。

#### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| Windows 7 运行时以 `E_INVALIDARG` 拒绝 feature level 11.1 列表 | 只用 11.0 重试；仍失败则保留初始化失败语义 |
| Hardware 准备失败 | 当前 WARP epoch 和全部客户端资源保持可用；不得发布半成品 |
| `generation` 变化后客户端资源重建失败 | 跳过该帧；同一 generation 错误限频，不能用旧 device 的资源向新 epoch 提交 |
| 客户端本帧无变化 | 返回 `Idle`；不得为探测状态扫描其他窗口 |
| A8、Effect 或遮罩专用 context 失败 | 本设备会话停用 diffuse mask；保留基础灰边和硬光，不得退回逐帧实时 Gaussian 或逐帧重试 |
| PointLight 等比几何动画中 | 查询归一化后的稳定 diffuse mask；第一、第三光源、基础边框和硬光全程保持，不得在动画终点集中创建遮罩 |
| 主 `EndDraw` 返回 `D2DERR_RECREATE_TARGET` | 丢弃客户端设备资源并在下一帧按当前 epoch 重建 |
| 主 `EndDraw` 暴露刚创建遮罩的延迟错误 | 清空遮罩缓存并将本设备会话标为不可用，避免错误循环 |

#### 5. Good / Base / Bad Cases

- Good：WARP 中展开属性栏或弹性提示浮窗时始终绘制相同亮度的第三光源，圆角和描边按完整尺寸归一后复用同一 A8 mask；浮窗文字复用完整字号格式并通过 D2D 变换缩放，Bar 主上下文每帧仅一次提交。
- Base：后台准备 Hardware 成功，渲染线程控制点发布新 generation；Bar/PPT/Setting 下一帧先重建各自资源，再开始绘制。
- Bad：切换全局 device 指针后让旧 Bar context 继续一帧，或为避免重建而跨 device 复用 bitmap/brush；这会造成设备域错配、空白帧或设备丢失错误。

#### 6. Tests Required

- 完整构建 `InkeysRepo.sln` 的 `Debug | ARM64`，必须使用 ARM64 host MSBuild。
- 在 WARP 上分别测光影关、仅主光、主光+动态光：属性栏展开/收起、主栏状态切换、鼠标第三光和长时间静止；记录 CPU、帧时间、遮罩 cache miss 和提交次数。
- 反复展开/收起绘制属性和两个提示浮窗；同一完整几何变体在动画期间最多产生一次遮罩 cache miss，动画终点不得新增 miss；第三光源 diffuse 亮度必须连续，第一光源全程保持原效果。
- Windows 7 SP1 + KB2670838 需单独实机验证 feature level 回退、A8 target、Gaussian、`FillOpacityMask`、传统 discard swap chain 和 layered-window 脏区；仅完成静态审计时必须明确未做此项。
- 在支持设备上循环执行 WARP → Hardware → WARP 帧边界切换，覆盖动画中、资源重建失败与 Hardware 准备失败；断言旧 epoch 在发布前始终可用。
- 后续每接入一个共享设备客户端，都要并发触发其交互与 Bar 帧，断言帧串行、交互优先、无自旋和跨 device 资源复用。
- 视觉对比基础灰边、硬光、圆角九宫格遮罩接缝和超椭圆量化伸缩；允许经产品确认的轻微 diffuse 像素差异，不允许边缘断裂或残影。

#### 7. Wrong vs Correct

~~~cpp
// Wrong：客户端另起线程读取全局 epoch 并并行使用 immediate context。
auto epoch = GetDeviceEpoch();
std::thread([epoch] { DrawWith(epoch); }).detach();

// Correct：只在管线回调中读取 FrameContext，并在 BeginDraw 前处理 generation。
if (context.epoch.generation != localGeneration)
    RecreateClientResources(context.epoch);
BeginDrawAndPresent();
~~~

~~~cpp
// Wrong：刚把 bitmap 设为 target，就在同一 BeginDraw 中作为 effect input。
context->SetTarget(source);
context->BeginDraw();
DrawSource();
effect->SetInput(0, source);
context->DrawImage(effect);

// Correct：先结束 source 提交，再在独立 draw span 中生成 output。
maskContext->SetTarget(source);
maskContext->BeginDraw();
DrawSource();
maskContext->EndDraw();
maskContext->SetTarget(nullptr);
effect->SetInput(0, source);
maskContext->SetTarget(output);
maskContext->BeginDraw();
maskContext->DrawImage(effect);
maskContext->EndDraw();
~~~

~~~cpp
// Wrong：动画中关闭第三光源 diffuse，结束后再创建稳定遮罩。
lighting.SetCursorDiffuseSuppressed(geometryTimeline.IsActive());
DrawAnimatedPointLightFrame();

// Correct：全程绘制光影，仅把缓存键归一到完整几何尺寸。
lighting.SetFrameDiffuseMaskGeometryScale(1.0 / geometryScale);
DrawAnimatedPointLightFrame();
lighting.SetFrameDiffuseMaskGeometryScale(1.0);
~~~

### UI3 第三鼠标光休眠契约

#### 1. Scope / Trigger

当修改 UI3 Bar 的第三鼠标光、全局鼠标跟踪或画布落笔通知时，必须保持 `Dormant → Inside → Grace` 状态机；传统 `IdtFloating` 不属于该契约。Draw2 与 Draw3 的鼠标、笔和触摸都必须在各自统一的绘制活动边界复用同一通知接口。

#### 2. Signatures

~~~cpp
namespace Inkeys::UI::Bar
{
	export void NotifyCanvasDrawingStarted();
	export void NotifyCanvasDrawingEnded();
	export void NotifyBorderCursorSurfacePointerEntered() noexcept;
	export void NotifyBorderCursorSurfacePointerLeft() noexcept;
	export void PublishBorderCursorSurfaceBounds(
		unsigned int index, const RECT& bounds, bool visible) noexcept;
}
~~~

画布只能成对调用通知接口，不得从画布线程直接修改 Bar、D2D 或 Raw Input 状态。Draw2 在每个真实笔迹线程入口建立 RAII guard；Draw3 以全部 physical contact 的聚合状态发布 `0→1` Started 与 `1→0` Ended。所有正常、提前返回、Host stop 和异常退出路径都必须保证最终补齐 `Ended`。

#### 3. Contracts

- `Dormant`：第三光源目标透明度为 0，停止光效观察/渲染唤醒；交互所需 Raw Input 注册继续保留；仅 Bar 或四个 PageControl HWND 自然收到真实 `WM_MOUSEMOVE` 才能进入 `Inside`。触摸/笔生成的兼容 mouse 不得激活。
- `Inside`：复用唯一 Bar HWND 的共享鼠标 `RIDEV_INPUTSINK` 注册并启用光效观察；首次离开 Bar 与四个 PageControl 的实际接收消息区域集合时进入 `Grace`，并记录 `GetTickCount64() + 5000` 的绝对截止时间。PageControl 不得注册第二份 Raw Input 或第三光源 timer；活动输入会话的取消/取队列计时器不属于光源生命周期。
- `Grace`：区域外移动不得重置截止时间。第三光源使用独立的 `240 × barStyle.zoom` 径向渐变；已发布 UI 外框只用于判断光圈是否可能命中 UI，从而裁剪渲染唤醒，不得作为全局亮度乘数。
- 同一控件的同一边框像素上，第三光源贡献只由光标到该像素的距离、生命周期强度和控件固定比例决定；光标是否位于接受消息区域、主栏或其他可见区域内不得改变该贡献。第一光源可独立影响最终合成结果，不属于该一致性契约。
- `Grace → Inside`：重新进入实际接收消息区域时取消定时器；仅回到 240px 邻域不能从 `Dormant` 唤醒。
- `Grace → Dormant`：绝对截止时间到达，或画布开始真实绘制时，停止光效观察并从当前强度平滑淡出，不注销交互注册。落笔时若光标仍在 UI3 接收区，区域内后续移动不得重新激活；必须先收到离开，再由下一次自然进入激活。
- 5 秒等待使用窗口定时器，不得新增轮询线程或靠持续渲染计时。
- Main Bar 每个实际光源帧以屏幕物理像素发布第三光源位置、`240 × barStyle.zoom` 半径、当前生命周期强度和可见性；PageControl 只映射到各自 presentation target。分页本地 hover 与第三光源是两条状态：hover 可快速退出，不能据此清零或重新创建第三光源。
- 第三光源输入的屏幕物理像素点是跨坐标重基准的唯一位置来源。`PrepareFrameLighting` 必须用当前帧布局屏幕原点（同帧 `monitorOrigin + bottomDockFrameTransitionTranslation`）重新换算局部物理像素点；该 translation 来自布局已捕获的同一稳定偶数 tuple，不另读 live/最后成功呈现位移，也不额外除以 zoom。松手吸收直移、取消/回滚或显示原点改变时，即使 screenPoint 和输入 serial 不变也必须正确换算；不能直接沿用输入线程缓存的旧 layoutPoint、逐帧轮询光标或在吸收分支竞争写回输入缓存。生命周期、共享屏幕快照、主体/刚性逆映射与旧新光源 damage 继续由原入口持有。
- PageControl 只有在完整 present 与 `SetBounds/Show` 成功后才发布该 HWND 的屏幕边界；成功隐藏发布空边界。该列表只参与 Grace 邻域唤醒裁剪，不能改变亮度、截止时间或 `WindowFromPoint` 的实际接收判断。
- 并发笔迹由原子 activity count 合并：`0 → 1` 时先递增 `BarCanvasDrawingStartSerial` 再向 Bar 窗口线程发送 Started；窗口线程只比较已处理序号，不得用当前 count 判断过期（Draw3 同帧即可回落到 0，会丢失短笔画）。Draw3 controller 必须对聚合 bool 去重，多 contact 不重复发送；Host stop/异常时若仍 active 必须补 false。Ended 只负责把 activity count 安全归零，不维持绘图静默状态。
- Bar 窗口线程收到有效 Started 时必须无条件让第三光源进入 `Dormant` 并停止光效观察，保留交互 Raw Input 注册。若系统光标仍位于 Bar 或 PageControl 实际接收 HWND，必须建立 wait-for-leave 门禁：区域内后续移动不能重新激活，真实离开后才允许下一次自然进入。后续绘制过程和抬笔不再持续控制光影。
- 首次 Started 复用 Bar 的辅助界面收起路径，关闭绘制/几何属性、更多、笔型、粗细、颜色与提示浮层；不得改变主栏 `fold` 或隐藏 PageControl。多 contact 与后续 Started 不重复执行可见状态转换。
- 落笔通知不得参与 `BarUiEdgeLightingEnabled`、第一光源、光色过渡或普通 UI 动画门禁；画布线程仍只能通过通知接口请求第三光源休眠，不得直接写 UI、D2D 或 Raw Input 状态。

#### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| `RegisterRawInputDevices` 注册失败 | 第三光源保持隐藏；错误至多记录一次；触摸、主光及原生/HiMsg 普通点击保持原路径；拖动补充不可用，不回退到按键轮询 |
| `RIDEV_REMOVE` 注销失败 | 逻辑状态仍进入 `Dormant`，迟到的 `WM_INPUT` 必须被忽略 |
| 窗口定时器创建失败 | 立即进入 `Dormant`，不得无限保留全局跟踪 |
| 动画关闭 | 立即隐藏第三光源并请求休眠 |
| 触摸模拟鼠标消息 | 不得激活第三光源；画布休眠仅由 Draw2/Draw3 统一绘制活动边界通知，不由模拟鼠标消息重复通知 |
| 鼠标从 PageControl 移到画布 | 由 Bar HWND 的同一 timer 进入 Grace；Raw Input 继续发布屏幕点，5 秒后淡出 |
| PageControl HWND 移动、隐藏或提交失败 | 只发布最后成功可见边界；失败候选不得进入邻域列表 |
| 笔迹在取得 Canvas 前提前返回 | RAII guard 仍必须发送 Ended，activity count 最终回到 0 |
| 多指笔迹交错结束 | activity count 最终回到 0；不得因任一笔仍活动而持续压制第一光源或 UI 动画 |
| Started 窗口消息迟到（含点按/短划在消息到达前已结束） | 窗口线程按落笔序号消费：序号相对上次处理值变化就执行休眠与收起，不以当前 count 复核；同一序号的重复消息忽略 |
| Started 时光标仍在 Bar/PageControl 内 | 立即进入 Dormant 并 wait-for-leave；区域内移动不得重新激活 |
| Draw3 多 contact 或 Host active 状态停止/异常 | 聚合只发布一次 Start/End；停止/异常补 End，activity count 不泄漏 |

#### 5. Good / Base / Bad Cases

- Good：无论光标是否仍在 UI 接收区，落笔都让第三光源一次性休眠；区内落笔等待真实离开，第一光源、光色过渡与普通 UI 动画在整笔期间继续正常工作。
- Base：宽限期内返回 UI，取消休眠并从当前透明度继续淡入。
- Bad：把 activity count 或绘图静默状态乘到总光影开关上；这会让第一光源和第三光源在整笔期间一起消失。

#### 6. Tests Required

- 完整构建 `InkeysRepo.sln` 的 `Debug | ARM64`。
- 手工验证 UI 外启动、进入 UI、离开后 5 秒内返回、超过 240px、5 秒超时、休眠后仅靠近 240px、Draw2/Draw3 鼠标/笔/触摸落笔、落笔时仍位于接收区和动画关闭。
- 对同一边框像素分别从接受消息区域内外取等距离光标位置，隔离第一光源后确认第三光源贡献一致。
- 性能验证至少比较 `Dormant` 与持续全局移动时的 CPU；`Dormant` 中不得出现由第三光源导致的持续渲染唤醒。
- 分别在 UI 接收区外和 Bar/PageControl 接收区内落笔，确认第三光源立即休眠；区内落笔还必须验证区域内移动不能重新激活、真实离开后下一次自然进入才可激活。整笔持续期间移动并抬笔，第一光源、光色过渡和普通 UI 动画始终不受影响。
- Headless 覆盖 Draw3 聚合状态 `false→true→true→false` 只发送一次 Start/End、多 contact 去重，以及 Host stop/异常 active 清理补 End；多指和快速连续短笔迹下 activity count 最终归零且不存在绘图静默门禁。
- Headless 覆盖屏幕点到 PageControl presentation 点的坐标映射；生产静态审查四窗只调用通知/边界发布接口，且不存在 Surface 本地 cursor-light prepare/reset。
- 无窗口 Bar 离屏回归必须调用真实 `PrepareFrameLighting`：保持屏幕点与 serial 静止，切换非零直移、吸收后的零位移及实际残差原点，断言局部点加同帧原点恒等于屏幕点，光源半径/强度/可见性与分页共享快照不跳变。覆盖正负两轴、负显示器原点、实际 zoom、连续静止帧与原有光照门禁；坐标改变沿既有 lightChanged/damage 链生效。修复前应能确认缓存旧局部点导致失败，修复后通过；不得用手工设置最终光照快照代替真实 Prepare 入口证明修复。

#### 7. Wrong vs Correct

~~~cpp
// Wrong：区域外每次移动都会把休眠延后 5 秒。
deadline = GetTickCount64() + 5000;

// Correct：只在 Inside → Grace 的首次转换设置绝对截止时间。
if (state == TrackingState::Inside)
{
	state = TrackingState::Grace;
	deadline = GetTickCount64() + 5000;
}
~~~

~~~cpp
// Wrong：任意 UI 的最近距离会同时改变所有边框的第三光源亮度。
cursorIntensity = lifecycleIntensity * nearestVisibleRegionIntensity;

// Correct：区域距离只裁剪唤醒；第三光源贡献由自身 240px 径向画刷决定。
cursorIntensity = lifecycleIntensity * controlIntensityScale;
cursorRadius = 240.0 * zoom;
~~~

~~~cpp
// Wrong：PageControl 用本地 hover 位置创建另一束鼠标光，离开 HWND 后即失去全局更新。
surfaceRenderer.PrepareSurfaceCursorLight(dt, localCursor, hoveredButton);

// Correct：分页只通知唯一状态机，并消费 Main Bar 发布的最终屏幕光源快照。
NotifyBorderCursorSurfacePointerEntered();
PublishBorderCursorSurfaceBounds(index, presentedBounds, true);
scene.SetSharedLightingSubscribed(true);
~~~

~~~cpp
// Wrong：把整段绘图活动当成总光影静默，连第一光源也一起关闭。
edgeLightingEnabled = BarUiEdgeLightingEnabled && !canvasDrawingQuiet;

// Correct：Started 无条件休眠第三光源；光标仍在接收区时等待真实离开。
CanvasDrawingActivityGuard guard;
RunStroke();
if (started)
	SuspendBorderCursorTracking(hWnd, true);
~~~

### UI3 边缘光影实验开关契约

#### 1. Scope / Trigger

修改 UI3 边缘点光、第三鼠标光的设置或 Inkeys3 配置时，必须同时核对 Setting、`Inkeys.Other.Config` schema、Bar 运行时门禁与启动同步；传统 `IdtFloating` 不在该契约内。

#### 2. Signatures

~~~cpp
namespace Inkeys::UI::Bar
{
	export void SetEdgeLightingOptions(bool enable, bool dynamic);
}
~~~

持久化路径为：

~~~text
Experimental.Inkeys3.UI3.EdgeLighting.Enable  : bool = true
Experimental.Inkeys3.UI3.EdgeLighting.Dynamic : bool = true
~~~

#### 3. Contracts

- `Enable=false`：第一主光、第三鼠标光和 Gaussian 柔光均不绘制；基础灰边继续绘制；停止仅服务于光影的动画推进，并请求第三光源进入 Dormant、停止光效观察；保留共享交互注册。
- `Enable=true, Dynamic=false`：第一主光和 Gaussian 柔光保持；只有第三鼠标光关闭，禁止由 Raw Input 推进该光源；共享交互输入仍继续处理。切换关闭时可以沿既有 300ms 淡出收尾。
- `Enable=true, Dynamic=true`：保持第三光源 `Dormant / Inside / Grace` 状态机；重新开启不主动全局取鼠标，等待自然进入 UI3。
- Setting 只在 UI3 开启时显示总开关，只在总开关开启时显示动态开关；隐藏动态项不得覆盖其持久化值。
- schema 是字段声明、默认值和 JSON 读写的唯一来源；不得在 `Other.Config.cpp` 为两个 bool 添加特判。

#### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 旧配置缺少新字段 | schema 默认值均为 `true`，升级后视觉保持不变 |
| 关闭任一动态门禁 | 立即阻止新的激活/位置处理，并向 Bar 窗口投递既有休眠消息 |
| 配置写入失败 | 本次运行时状态仍即时生效；不得直接从 Setting 线程修改 D2D 或 Raw Input |
| 总开关关闭期间工具或颜色变化 | 不因第一光源位置、颜色或过渡继续产生光影专用渲染帧 |

#### 5. Good / Base / Bad Cases

- Good：关闭动态开关后主光仍可见，第三光源完成收尾后不再因 Raw Input 唤醒渲染，交互注册继续保留。
- Base：关闭总开关后只剩基础灰边；重新开启后恢复主光，并保留此前动态开关选择。
- Bad：把动态开关乘到全部光影或基础灰边上，导致关闭第三光源时第一主光也消失。

#### 6. Tests Required

- 完整构建 `InkeysRepo.sln` 的 `Debug | ARM64`。
- 手工验证四种组合：总开关关、总开关开且动态关、两者全开、动态关后重启。
- 检查 `main.json` 两个路径、旧配置缺失字段默认值、设置卡片条件显示与容器高度。
- 在动态关闭和总开关关闭时观察光效停止唤醒但共享 Raw Input 注册保留，以及静止/移动 CPU，确认第三光源不再唤醒渲染。

#### 7. Wrong vs Correct

~~~cpp
// Wrong：动态开关错误地关闭所有边缘光影。
drawPrimaryLight = edgeLightingEnabled && dynamicEdgeLightingEnabled;

// Correct：动态开关只进入第三光源的激活与可见性条件。
drawPrimaryLight = edgeLightingEnabled;
desiredCursorLightVisible = edgeLightingEnabled && dynamicEdgeLightingEnabled
	&& cursorInputAvailable;
~~~

### UI3 按钮边框光影约定

按钮未选中时通常保持背景透明，但仍可能需要显示鼠标第三光源。此时不得复用按钮本体 `pct` 作为边框光影透明度；应使用 `UiShapeClass::frameLightPct` 独立控制光影，保持 `framePct = 0`，并配置：

~~~cpp
shape.frameRendering = UiFrameRenderingEnum::PointLight;
shape.framePrimaryLightEnabled = false;
shape.frameCursorLightIntensityScale = buttonIntensity;
~~~

按钮的 `buttonIntensity` 应由颜色边框的第三光源强度按产品要求折算；本项目当前按钮使用色块边框强度的一半。按下时同时缩放按钮和 PointLight 边框，并降低 `frameLightPct`；PointLight 的 Gaussian 漫反射继续由 `RenderingAttribute::pointLightDiffuseExtraWidth` 覆盖脏区。

错误做法是把 `frameLightPct` 绑定到按钮本体 `pct`，这会让未选中按钮的透明背景同时隐藏其光影；正确做法是让 `Shape()` 在本体 `pct == 0` 且 `frameLightPct > 0` 时仅绘制 PointLight 边框。

### UI3 按钮悬停与按压衔接约定

主栏按钮的 `5s` 表示指针仍停留时，悬停背景完成快速显现后自然淡出的时长；它不是鼠标移出的退出时长。鼠标移出继续使用 `BarButtonHoverExitDur` 快速退出，避免残留多个按钮背景或在布局更新中出现长时间闪烁。

复用主栏悬停状态机的独立控件必须同时遵守：

- `Showing` 完成后才进入 `5s` 的 `Fading`，同一次进入不得反复重启计时；
- 鼠标移出调用普通非立即 `StopHover`，不得为独立控件另传 `5s`；
- 鼠标按下先建立按压状态，再以 `preserveVisual=true` 结束悬停，使透明度和填充色从当前值连续过渡到按下态；禁止先 `SetDirect(0)` 再升到按下透明度；
- 隐藏、失效或选择状态不再允许悬停时仍可立即清零，不能误用按下的保留视觉路径；
- 属性栏批次同步不得覆盖标记为 `animateWhenDisabled` 的悬停时长。

手工验证至少覆盖：指针驻留至自然淡出、淡出中移出、显现中按下、淡出中按下、拖出取消，以及抬起后未移动指针时不重新触发悬停。

### UI3 复合视觉切换状态机合同

#### 1. Scope / Trigger

修改 Bar 的笔型、粗细预览、Laser 外套/内芯、粗细快捷按钮或笔型扩展入口时适用。一次工具切换可能同时改变几何、颜色、内容语义和交互资格，这些维度必须从同一组当前动画值派生。

#### 2. Signatures

~~~cpp
BarThicknessPreviewMorphSample ResolveBarThicknessPreviewMorph(double progress) noexcept;
BarThicknessPresetVisualKind ResolveBarThicknessPresetVisualKind(
	BarThicknessPreviewVisualKind penKind) noexcept;
BarThicknessPresetOpacitySample ResolveBarThicknessPresetOpacity(
	double numberProgress) noexcept;
BarPenTypeExtensionPresentation ResolveBarPenTypeExtensionPresentation(
	bool targetInteractive, double visualProgress, double contentOpacity) noexcept;
BarLaserPreviewPhase ResolveBarLaserPreviewPhase(
	BarLaserPreviewPhase phase, bool targetLaser,
	bool coreAtLaserEndpoint, bool coreAtNonLaserEndpoint,
	bool shellHidden, bool shellExpanded) noexcept;
BarLaserPreviewTargetPolicy ResolveBarLaserPreviewTargetPolicy(
	BarLaserPreviewPhase phase) noexcept;
double ResolveBarLaserPreviewEnvelopeThickness(
	double coreThickness, double outerThickness,
	double shellProgress) noexcept;
BarLaserPreviewLayerGeometry ResolveBarLaserPreviewLayerGeometry(
	double layerThickness, double animatedOuterDiameter,
	double sliderProgress, double sliderTrackThickness) noexcept;
~~~

#### 3. Contracts

- 绘制属性布局由 `Inkeys.UI.Bar:DrawAttribute` 的 `ResolveDrawAttributeLayout` 从显式传入的面板列表、笔族、栏高、间距、展开侧和水平限位解析。实栏引用现有部件，设置预览自持部件，两边共享 `DrawAttributeParts` 视图、`InitializeDrawAttribute`、`SubmitDrawAttributeTargets` / `SyncDrawAttributeTargets` 及主面板、笔型菜单、曲线和提示的绘制函数。绘制通过调用方的 `UIRendering` 和 `BarPenPreviewRenderer` 完成。
- 实栏的帧阶段、兼容态、指针与取色器派发、脏区及窗口工作区由原 owner 管理。设置预览根据沙盒笔型、颜色、粗细和菜单状态生成视觉输入。切笔型后用对应笔族的粗细列表，选色或选档仅更新本地视觉。宿主只传笔宽换算上下文，不借用实栏的偏好、画布或命中表。设置预览的像素对照和拖放协议见 [设置组件页](settings-component-editor.md)。
- 绘制属性使用已提交的 `UI.Bar.Panels.Draw` 顺序。`ColorRows[k]` 占颜色网格第 k 槽（【2026-12-15】两行行优先：列 `k % 6`、行 `k / 6`，x = 5 + 35 × 列，`primaryBar` 为 true 时 y 取 5/40，否则取 115/150；色块身份由 `DrawColorKeys()` 给出——第 i 项对应 `ColorSelect(i+1)`，与默认顺序无关；未提供面板顺序时按默认顺序排布）；`PenTypes[i]` 占 y = 5 + 35 × i 的笔型槽，扩展箭头跟随选中笔型。
- 粗细按笔族取 `ThicknessBrush`（硬笔和软笔共用）、`ThicknessHighlighter` 或 `ThicknessLaser`。前两者的四槽 x = 110/145/180/215，Adjust 小三角随其槽位移动；Laser 的三槽 x = 145/180/215。档位数值、选中与点击按 Fine/Medium/Coarse 的语义，命中采用对应按钮的布局矩形。坐标在应用面板倍率前取值。

- Laser 预览固定使用 `NonLaserStable -> EnteringCore -> EnteringShell -> LaserStable -> LeavingShell -> LeavingCore`。进入时芯宽、颜色、曲率/圆角和荧光渐变先在 `0.4s` 内连续到达白色芯端点，随后彩色外壳再用 `0.4s` 从芯宽展开；退出时先收外壳，再改变 semantic core。
- `EnteringShell` 与 `LeavingShell` 对 core thickness、outer thickness、morph 和 white mix 使用 `Hold` 目标策略，不得用已经切换的逻辑笔宽重新提交 target。只有彩色外壳完全隐藏并进入 `LeavingCore` 后，才允许芯层转向非 Laser 目标；反向切换继续使用锁存的 Laser target。
- 彩色外壳先绘制、semantic core 后绘制。外壳 RGB 必须直接读取 `stateMode.Pen.Laser.color`，默认红色；Laser 模式下预设色或自定义颜色提交后，下一帧预览使用新 RGB。切换到其他笔时，正在退场的外壳仍读取 Laser 独立颜色，不能改用新工具颜色。预览包络使用 `max(coreThickness, currentShellThickness)` 约束曲线振幅和裁剪，但 semantic core 的实际绘制宽度仍只读取 core thickness，不能被外壳宽度替代。
- 白芯与彩色外壳的曲线/胶囊两端圆心必须共享阶段化 outer thickness。曲线路径以 `outer / 2` 计算端点，圆角矩形按 `(outer - layerThickness) / 2` 水平收进；因此壳进度为零时外壳层被白芯完全覆盖，壳展开时只改变 stroke width，不移动两端圆心。Slider 展开时 endpoint diameter、core thickness 和当前 shell thickness 必须一起连续趋向 track thickness。
- `GetFrameSolidColorBrush` 返回帧内复用的可变 solid brush；后续调用会原地改色。不得跨另一处 `GetFrameSolidColorBrush` 调用保留画刷颜色假设；彩色外壳绘制后必须紧邻 semantic core 绘制重新提交 `previewColor`，否则白芯会继承外壳颜色。
- 颜色、曲率、圆角矩形进度、外套宽度和内芯宽度均从当前值续接，中途反向不得回到任一端点；Laser 稳态的 `3/5/7 DIP` 切换同时 retarget 芯宽和外宽。
- Circle/Number 切换时锁存 outgoing 内容：Circle -> Number 先保持旧圆直径并淡出，再显示已锁存的新数字；Number -> Circle 先保持旧数字并淡出，再显示圆。Circle -> Circle 才允许直径连续 retarget；切换中点旧新内容透明度均为零。
- 工具失去扩展资格时，命中区和按压状态立即失效，arrow/divider 的视觉则按 current progress 退场；其几何锚点和颜色必须派生 selected button 的当前 `x/y/frame`，不能读取新目标位置或首帧直接改 Accent。
- 重新进入 Pen 面板时按当前工具直接初始化稳定 Circle/Number 语义；不得从离开前工具制造一次假的内容切换。动画中的状态不得仅按 `laserActive`、`ModeSelect` 等目标布尔量选择互斥绘制分支。

#### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| Highlighter -> Laser | 渐变、圆角、颜色和芯宽先连续到白芯端点，之后所选颜色的外壳才出现 |
| Laser -> Highlighter | 彩色外壳完全隐藏前 core/outer/morph/white target 保持 Laser 端点；之后才连续恢复渐变矩形 |
| Pen <-> Laser 中途反向 | `EnteringCore <-> LeavingCore` 从当前芯值反向；`EnteringShell <-> LeavingShell` 只反向 shell progress，并保留锁存 target |
| Laser 稳态切换粗细 | core 与 outer 同时连续 retarget，shell 保持完全展开 |
| 细笔/粗笔 -> Laser | outer 的当前动画值分别增大/减小，白芯水平 span 连续收窄/拓宽；彩色外壳与白芯端点圆心始终一致 |
| Laser 预览 -> Slider | endpoint diameter、core 和当前 shell 同步 morph 到 track thickness，不在交接帧改变端点 |
| 彩色外壳与白芯同帧绘制 | 外壳以 `Pen.Laser.color` 先画；其后重新以 `previewColor` 配置帧内 solid brush，再画白芯或渐变失败 fallback |
| Circle <-> Number 中途反向 | 从当前透明度继续；outgoing 内容和尺寸保持锁存 |
| Laser 使扩展入口失效 | 命中立即归零；arrow/divider 平滑退场且不残留 |
| 离开 Pen 后以 Highlighter 重进 | 首帧直接为稳定数字，不出现圆形过渡 |

#### 5. Good / Base / Bad Cases

- Good：阶段 helper 决定 `Hold/Laser/NonLaser`，`LeavingShell` 只提交 shell target；彩色外壳隐藏的交接帧进入 `LeavingCore` 后才提交新笔型语义。
- Base：稳态 SoftPen/HardPen/Laser 为 Circle，Highlighter 为 Number；超出按钮内框的 Circle 仍按既有规则显示真实数字。
- Bad：目标工具一改变就在 `LeavingShell` 使用新 `penThickness` 计算芯壳目标，或在彩色外壳改色前缓存共享 solid brush 并用于后绘白芯；前者造成跳宽，后者使白芯继承外壳颜色。

#### 6. Tests Required

- Headless 覆盖 0/25/50/75/100% 正反切换、六阶段首帧/中间帧/交接帧/终点、`Hold/Laser/NonLaser` 目标策略、锁存 target、芯/壳包络、共享端点圆心、细笔/粗笔切入 span 和 Slider endpoint morph、颜色端点/反向、Circle/Number 锁存、Circle -> Circle 直径、四种工具初始化语义和扩展入口资格/当前锚点/当前颜色。帧内 D2D brush 身份由绘制顺序静态审查和完整构建验证。
- 完整构建 `InkeysRepo.sln` 的 `Debug | ARM64` 与 `Release | ARM64`；受限环境只运行 `python Tests/run.py --all`，不得启动 GUI。

#### 7. Wrong vs Correct

~~~cpp
// Wrong：LeavingShell 读取新工具宽度，彩色外壳退场期间白芯提前改变。
core.SetTar(penThickness / 3.0, duration);
outer.SetTar(penThickness, duration);

// Correct：Hold 阶段只改变 shell；LeavingCore 才提交非 Laser 语义。
auto policy = ResolveBarLaserPreviewTargetPolicy(phase);
if (policy.core != BarLaserPreviewSemanticTarget::Hold)
	SubmitCoreTarget(policy.core);
shell.SetTar(policy.shellExpanded ? 1.0 : 0.0, duration);

// Wrong：保存芯层 brush 后，外壳调用把同一帧内 brush 原地改成所选颜色。
auto coreBrush = GetFrameSolidColorBrush(previewColor, opacity);
DrawLaserShell();
DrawCore(coreBrush);

// Correct：彩色外壳画完后紧邻芯层重新配置共享 brush。
DrawLaserShell();
auto coreBrush = GetFrameSolidColorBrush(previewColor, opacity);
DrawCore(coreBrush);
~~~

### UI3 展开按钮点击合并合同

- `BarToggleClickCoalescer::TryBegin(channel, now)` 对每个 `BarToggleChannel` 独立记录最近一次成功 toggle；第一击立即通过，距上次同通道操作小于 300ms 时返回 `false`，达到 300ms 边界后重新通过。该窗口用于覆盖触摸误双击，不跟随可能过长的系统双击时间。
- 门控只能放在业务代码已经确定本次操作是展开/收起之后。绘制和几何按钮不在目标工具状态时，第一击只切换工具且不得写入门控；已经处于目标工具时，再由 DrawAttribute / GeometryAttribute 通道决定是否 toggle 属性面板。
- `ResolveBarDrawButtonToggleDecision(drawAttributeOpen)` 只在 DrawAttribute 门控成功后执行。面板打开和关闭都只能改变自身显隐，不得改写 Laser、软笔、硬笔或荧光笔记忆；离开 Pen 到选择、橡皮或图形后再返回绘制，也必须恢复离开前笔型。门控拒绝的点击不得提前改变任何面板状态。
- 主按钮、更多、粗细调节三角和笔属性三角分别使用独立通道；普通命令、粗细预设、FineDial 提交、显式关闭、浮层外点击关闭以及 Win32/HiMsg 原始消息不进入门控。
- Headless 测试必须覆盖首次立即执行、299ms 合并、300ms 边界通过、不同通道互不阻塞、DrawAttribute 开/关不改变笔型，以及“记忆 Laser + Pen/非 Pen 顶层模式”的激活矩阵；按钮调用点另以静态审查和完整 Solution 构建确认面板 toggle 不包含笔型副作用。
- Geometry 在 Desktop、Presentation、Whiteboard 的稳定工作区内都允许展开；`PresetHoming` 只能在非 Shape、主栏 fold 或 Geometry 主按钮不可见时统一收起，不得按 Whiteboard 每帧永久清零。workspace 转换仍由 `CollapseAuxiliaryPanels` 一次性收起，稳定后必须允许重新打开。回归测试须经过真实 `UpdateRendering → PrepareMainPanels`，同时覆盖三态展开保持和上述三类收起负例，不能只断言点击回调写入的瞬时状态。

错误做法是在 `WM_LBUTTONDOWN` / HiMsg 队列层全局丢弃第二击，这会破坏“选择状态双击绘制：第一击切换工具、第二击展开属性”。正确做法是保留两次输入，仅合并第二次真正重复的展开/收起动作。

### UI3 动画批次加入与关键帧中点

`【直接确认；设计约定】` `UiTimelineClass::CanJoin(double maxProgress = 0.5)` 是主栏布局变化和绘制属性加入主栏批次的统一判断入口；无效参数同样回退到 `0.5`，边界判断为 `GetProgress() <= maxProgress`。

| 线性时间轴进度 | 契约 |
| --- | --- |
| `progress <= 0.5` | 新目标可以复用当前批次的剩余时长，并继续共享原截止时间。 |
| `progress > 0.5` | 新目标必须创建完整的新批次；旧的单中间关键帧不再继承。 |

该边界与现有唯一中间关键帧的 `0.5` 时刻一致。若重新把加入阈值设到中点之后，会产生“关键帧已经过去、但新目标仍沿用旧批次语义”的区间，可能表现为重复收拢或后半程被过度压缩。修改批次阈值时应搜索全部 `CanJoin()` 调用，并手工覆盖中点前、中点附近和中点后的目标变化。

### UI3 复合面板收起与换边关键帧

计算 UI 的循环会每帧重复提交布局目标。一个动画属性必须先在局部变量中算出包含方向、行距和边距的最终值，再调用一次 `SetTar()`；禁止先提交基础坐标，随后通过 `value.tar + offset` 再次提交。同一帧的不同目标会反复执行 `startV = val` 和 `progress = 0`，导致宽高继续缩放而位置停在展开值。

颜色块 ColorSelect1..11 的 `ft` 同样遵守此约束：选中状态分支只处理勾号，描边宽度由末尾几何循环按展开/紧凑比例提交。禁止先 `ft.SetTar(1)` 再 `ft.SetTar(compactScale)`；即使随后同步批次剩余时长，Back 也会重复采样初段，使归一描边变粗并污染柔光遮罩键。保留批次同步及可见性/换边的一次性重建，不用逐帧 `SetDirect` 取消正常缩放。

收起终点和换边中点的根面板均以锚点为中心，并限制为固定紧凑尺寸。直属 Shape 的隐藏 `x/y`、宽高、圆角和边框必须由最终展开目标乘固定展开到紧凑倍率；嵌套 SVG/Word 的局部坐标和尺寸也使用同一倍率。根面板负责对齐锚点，内部控件保留完整布局的等比微缩关系。隐藏中点不得使用运行中的子对象 `val` 乘“紧凑宽度 / 当前面板宽度”，因为位置动画被打断或重启时，两者不再保持同一比例，会放大旧的展开坐标。

直接绘制、没有独立 Shape 承载的几何也必须加入同一动画契约。若其布局依赖上下方向，不得在换边开始时直接读取已经切换的方向布尔值；应从正在动画的承载 Shape 推导连续位置，或为该几何提交同批次关键帧，否则它会在其他控件收缩前瞬间跳到新布局。

粗细墨迹预览必须从动画中的粗细区域和调节按钮当前位置推导当前预览侧，不能直接读取已经倒转的 `primaryBar` 目标。硬笔振幅、真实设备像素粗细和避让中心偏移都要限制在当前预览高度内；提示徽标换边时，中心偏移使用同一连续方向量反转。最终绘制还必须裁剪到粗细区域边框内侧，作为动画中断、超限粗细和浮点误差的兜底，不能只依赖稳态几何计算保证不越框。

由面板当前几何派生的徽标、提示图标等控件，显隐和透明度必须读取承载内容的当前动画值（`val`），不能直接读取 `fold`、`drawAttribute` 等目标状态后立即置零；交互门禁可以立即关闭，但视觉应继续等比收拢到动画终点。

可关闭浮窗在点击关闭后可以立即撤销固定态和交互命中，但叉号等随浮窗收起的子视觉必须锁存到浮窗当前进度归零，再随浮窗的当前透明度与几何一起消失。禁止用 `pinned ? opacity : 0` 直接控制叉号，否则目标状态切换会让子视觉先于承载浮窗瞬间消失；正确做法是让 `pinned` 只开启锁存，收起进度到达终点后才清除。

手工验证至少覆盖面板在主栏上方和下方的展开/收起，以及上到下、下到上的换边。检查颜色块、区域背景、按钮 Shape 及其 SVG/Word；不允许出现尺寸已缩小但局部 `y` 仍停留在展开值，或隐藏点落在 `60×30` 面板之外。

## 设置窗口与 ImGui

`【直接确认】`：

- `Setting.Base.cppm::CreateDeviceD3D` 借用 `FrameContext::epoch` 的共享 WARP device/immediate context，并通过传统 `IDXGIFactory::CreateSwapChain` 创建 Setting 独占的 discard swap chain 和 RTV；
- `Setting.cpp` 的持久协程 session 在渲染线程建立 ImGui context、Win32/DX11 backend、字体图集和图片 SRV；`WM_SIZE` 只排队宽高，渲染线程释放 RTV、`ResizeBuffers` 后重建，遮挡时用 `DXGI_PRESENT_TEST`；
- 设置图片使用 `ID3D11ShaderResourceView*` 作为 `ImTextureID`；`DibSurface` 的 BGRA 字节上传为 `DXGI_FORMAT_B8G8R8A8_UNORM` immutable texture/SRV；
- `Inkeys/Inkeys.vcxproj` 编译 `additional/imgui/imgui_impl_win32.cpp` 与 `imgui_impl_dx11.cpp`，仓库不再随附 ImGui DX9 backend；
- DX11 backend 不在运行时调用 `D3DCompile`：`IDR_SHADERS2` 是 VS、`IDR_SHADERS1` 是 PS，两个预编译 CSO 位于 `UI/RenderPipeline/Assets/ImGui` 并由 `Inkeys.rc` 嵌入 EXE。
- 普通 ImGui PS 仅采样纹理并乘顶点颜色，不包含演示模式分支或 PS 常量缓冲；橡皮演示单独使用 `IDR_SETTING_ERASER_DEMO_PS=309` / `imgui_eraser_demo_ps.cso`，继续共用 `IDR_SHADERS2` 的 VS。三份 shader 均由 FxCompile 预编译为 SM4.0；演示独占并恢复 PS b1，普通 backend 不触碰该槽位，隐藏/静止播放继续复用缓存。

`【合理推断】` 设置 UI 的局部改动应复用 `Setting.Widgets`、`Setting.Wrap` 及现有字体/纹理路径；普通设置功能不得顺带更换 device、swap-chain、shader 或 SRV 所有权。

### Setting 动画速率与条件卡片约定

- “动画速率”位于实验选项页，沿用 `Experimental.Inkeys3.UI3.Animation.SpeedRate` 与原 i18n 键；范围 0.1–5.0、按 0.1 取整，实时同步 Bar，松手、离页或隐藏时保存。动画总开关仍在常规外观页。
- “动画速率”只在 `Experimental.Inkeys3.UI3.Animation.Enable=true` 时显示；“动态边缘光影”只在 `Experimental.Inkeys3.UI3.EdgeLighting.Enable=true` 时显示。隐藏只影响布局，不得覆盖 `SpeedRate` 或 `EdgeLighting.Dynamic` 的持久化值。
- 条件设置行的渲染门禁必须读取所在页面本帧的设置快照；Fluent Design 按实际行内容自然累计高度，不恢复旧固定坐标容器的 `4 + 条件项` 高度预算。隐藏仅改变布局，不覆盖保存值，避免同一帧混用切换前后的 bool。
- 用户可见标题走 i18n；改标题时保持不可见 ImGui ID 稳定，避免无必要地重置控件身份。

### Setting 统一渲染与业务队列合同

#### 1. Scope / Trigger

修改 Setting 显隐、WndProc、ImGui session、swap chain/RTV/SRV、配置持久化、模态动作或退出顺序时适用。

#### 2. Signatures

~~~cpp
bool Setting::Initialize();
void Setting::Shutdown() noexcept;
void Setting::Show();
void Setting::Hide();
void Setting::Toggle();
bool Setting::IsVisible() noexcept;
WNDPROC Setting::WindowProc() noexcept;
FrameResult RenderSettingFrame(const FrameContext&);
BackdropMode ResolveBackdropMode(bool acrylic) noexcept;
WindowFrameHit HitTestWindowFrame(const WindowFrameRect& outer, const WindowFrameRect& client,
    int x, int y, bool maximized, int topResizePixels = 0,
    bool protectClientControl = false, bool insideResize = true) noexcept;
WindowFrameInsets ResolveVisibleWindowFrameInsets(WindowFrameInsets sizingFrame, bool maximized,
    bool compositionEnabled, int visibleBorderPixels, bool useThinTopBorder = true,
    bool outsideResizeOnly = false) noexcept;
WindowResizeBorderGeometry ResolveWindowResizeBorderGeometry(
    const WindowFrameRect& window, const WindowFrameInsets& thickness, int cornerRadius) noexcept;
WindowFrameHit HitTestWindowResizeBorder(const WindowResizeBorderGeometry&, int x, int y) noexcept;
bool Window::UsesSettingOutsideResize() noexcept;
~~~

#### 3. Contracts

- HWND 所属线程只处理 capture/cursor/IME、生命周期和 `ImGui_ImplWin32_WndProcHandlerEx`；只有 Win32 backend 实际处理的输入、焦点、IME、设备变化消息才取得专用 recursive mutex 串行访问 ImGui IO；非客户区 `WM_SETCURSOR`、移动/尺寸/位置及系统生命周期消息不得无条件等待该锁。Win32 backend 的 `SetCapture`/`ReleaseCapture`/IME 调用可能同步重入同一 WndProc。ImGui context、DX11 backend、NewFrame/draw/Present 只由 RenderPipeline 线程使用。实际 DXGI Present 期间必须完整释放输入锁，返回或抛异常后先重新取得锁，再读取 DrawData、完成入场帧和确认呈现；否则 Present 等待窗口消息线程时可能与焦点消息互等。协程只在当前 Resume 的动态作用域借用外层 unique_lock，挂起/返回后不得保留该引用。
- `Initialize()` 注册 Settings 客户端后，必须同步等待渲染线程建立 ImGui context、Win32/DX11 backend、内嵌字体图集、解码图片缓存和全部图片 SRV；任一步失败都按相反顺序回滚并返回 `false`，不得留下已初始化 backend、device lease 或半套 SRV。
- Setting 可见且可呈现时返回 `Continue`，因此独自按统一 16,666,667 ns 上限连续绘制；`Hide()` 只停止连续绘制并释放 swap chain/RTV，context、backend、字体、解码图片和 SRV 保持常驻。`Show()` 恢复窗口和呈现资源；只有 `Shutdown()` 才逆序释放全部常驻资源并调用 `ImFluent::ResetContext()`。
- device epoch 改变时立即撤销旧 DX11 device objects/lease，针对新 epoch 重建 DX11 backend device objects 和图片 SRV；隐藏时不得顺带创建 swap chain/RTV。重建失败必须释放本次半成品；健康设备上的普通资源失败返回 `Retry`，已移除设备返回 `DeviceLost`，后续重试不能对未初始化 backend 重复 `Shutdown`。
- 动态字体纹理必须按 texture→SRV 事务创建，仅两阶段成功后发布 `TexID`、`BackendUserData` 和 `Status_OK`。任一步实际 HRESULT 失败须撤销半成品、保留可重试请求并停止该帧绘制/Present；销毁支持空或部分 COM 资源及重复清理，不能靠断言处理运行时资源失败。项目定制 DX11 后端保留原 void API，`ImGui_ImplDX11_GetLastResult()` 按已发布的当前 ImGui context 提供创建/提交结果；兼容的 `Init(..., long*)` 重载在尚未发布 backend owner 时也向调用方保留实际初始化 HRESULT，不能用无 owner 时的通用 E_FAIL 冒充具体 factory 错误。
- 初始化、字体/设备重建、纹理/缓冲上传、Present/probe/resize 失败时，在释放 device lease 前读取 `GetDeviceRemovedReason()`，与原资源 HRESULT 分别记录；FAILED 的移除原因（含 HUNG/INVALID_CALL）必须交给唯一共享管线恢复 epoch，不能反复重试旧设备。诊断按 stage/code/reason/epoch 去重；VB Map 成功后 IB Map 失败也必须 Unmap VB。
- `effectiveScale = systemDpiScale * settingUserScale`，其中用户倍率限制为 `[1.0, 2.0]`。系统 DPI 或用户倍率改变才请求字体图集重建；普通 resize 只调整 presentation buffers 和响应式布局。WinUI 3 设置壳层按客户区逻辑 DIP 判定：`>=900` 使用宽窗偏好（默认展开），`<900` 显示紧凑轨道并以覆盖方式展开。`Setting.Layout.h` 的旧三档 helper 暂留历史调用/测试；产品新壳层以 `Setting.Design.h::NavigationState` 为准。
- Setting 主题由 `ResolveThemeMode(bool settingDarkMode)` 解析独立偏好；默认 Light，显式 true 使用 Dark。系统主题消息可唤醒样式刷新，但不覆盖用户选择；配置和帧边界换色合同见下文“Setting 实时浅深主题合同”。
- Setting 背景只有两种状态：Acrylic（动态解析 `SetWindowCompositionAttribute` 的 accent policy 动态背景模糊，实时反映下层窗口）与 Solid。Win10 RS4/1803（build 17134）及以后与 Win11 使用同一 accent 路径；Win7、Win8/8.1 与更早 Win10 一律 Solid，不提供 `DwmEnableBlurBehindWindow` 等 Aero 回退，也不能把函数可动态解析等同于支持内部 Acrylic 状态。不设置 `DWMWA_SYSTEMBACKDROP_TYPE`/`DWMSBT_*` 或旧 Mica attribute 1029：系统 backdrop 与壁纸静态合成，且在本窗口不可见。每次应用先撤销旧状态；DWM composition 关闭、API 缺失或调用失败都无错误回到 Solid，不能让可选视觉效果阻断 Initialize/Show。高对比度开启时保持 Solid，不改变用户设置配色。不读取系统“透明效果”开关；用户档位 `UI.Setting.BackdropBlur`（2026-12-14 起为 int：0 关闭、1 透明度标准（默认）、2 透明度高；旧 bool false→0、true→1，非法值回 1；外观·样式页“设置窗口背景动态模糊”下拉）为 0 时 `ApplySettingBackdrop` 视为不合格而保持 Solid；1/2 只改变半透明 `AppBase` alpha（标准 230、高 204，`ApplyPalette(..., highTransparency)`），切换后经 `settingThemeSerial` 走主题重应用路径即时生效。
- 只有实际启用 Acrylic 后，才把 ImFluent `SolidBgBase` 与 D3D clear alpha 设为透明；ImGui `WindowBg` 保留半透明 `AppBase`，作为标题栏、侧栏与正文唯一的一层底色（WinUI 3 NavigationView 样式）：半透明下标题栏不再单独铺不透明底色，正文 child 不铺 `PageSurface`，平铺侧栏 pane 不自铺底色，仅窄窗覆盖正文时用不透明主题 appBase；侧栏 pane 为直角且嵌套 child 不继承 `ChildBg`。根窗口 `WindowRounding` 跟随系统窗口外形：仅 Win11（`roundedCorners`）恢复态保留圆角，Win7/8/8.1/10 与最大化为直角；根描边只在零侧边 frame 的 accent 平台（`acrylic`，Win10 RS4+/Win11）绘制，Win7/8/8.1 由系统 sizing frame 作边界，不再自绘一圈。Solid 必须使用当前主题的不透明背景，标题栏仍单独填充不透明 appBase；正文 child 同样不铺 `PageSurface`，与侧栏同为根窗口 `AppBase`，只有卡片保留填充与描边。accent 在静止、move/size 与主题重应用时统一使用 `ACCENT_ENABLE_BLURBEHIND`（`ResolveSettingAccentState(enabled)`），交互状态只记录不重设 DWM，避免 Acrylic/Blur 切换造成底色跳变；着色由 `AppBase` 一层负责（旧 Acrylic `0xCC` tint 再叠 80% `AppBase` 只剩约 4% 透出，实测 Win11 静止近纯色）。开屏保留原不透明主题色遮罩与截图复用；半透明下标题栏在开屏期间按同一 `pose.opacity` 铺不透明主题 appBase，与遮罩同色，不透出遮罩下的帧，遮罩淡出后回到根窗口半透明底色。`WM_DWMCOMPOSITIONCHANGED` 与主题消息触发重新探测，允许 enabled -> Solid 回退。Setting session 退出时必须在 HWND 最终销毁前撤销 accent 与透明状态并发布 Solid；frame margin 属于框架几何，撤销材质时不清除。不逐条 WM_MOVE 重设材质，不直接关闭透明合成后留下发黑的缓存 RGB。不得静态链接 Win10 专有 `SetWindowCompositionAttribute`，也不得为此引入 DirectComposition 或修改 ImFluent vendor。
- accent 模糊覆盖整个 HWND 矩形，因此 accent 平台（`Window::UsesSettingOutsideResize()`：`acrylic` 能力为 true 且 composition 开启，只看平台能力，不看 accent 是否成功或高对比度）恢复态的 `QuerySettingClientFrameInsets` 左/右/下为 0，顶部维持现状（Win10 为 0，Win11 为 DWM 可见描边），使 HWND 矩形即可见内容；最大化与非 accent 平台的 frame 不变，Setting 创建与 `WM_GETMINMAXINFO` 复用同一函数。Setting 自身 `WM_NCHITTEST` 仅在外部边框 HWND 存在、可见且几何非空时关闭窗口内缩放（`insideResize=false`，含原 caption 顶部内侧带）；边框创建、区域设置或显示失败时，使用完整 `QuerySettingFrameThickness` 内缩的命中 client 恢复四边/四角缩放，不能复用零侧边的可见 client。正常外侧模式下标题栏拖动、按钮和客户区不变；缩放热区全部在窗外，由 Setting HWND 线程在 `ImGuiWndProc` 内创建的透明 resize 边框窗口承担。它是 `WS_POPUP` + `WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE`，owner 为 Setting，常量 alpha 为 1（alpha 0 的分层窗口不参与命中），不创建 swap chain、不绘制、不进入 `Window::Service`；`Service` 的 z-order 快照按 owner 链容许其穿插。矩形为 Setting 窗口四周各扩展 `QuerySettingFrameThickness`，区域用 `ResolveWindowResizeBorderGeometry` 挖掉 Setting 矩形（即可见内容）；Win11（build 22000+，`roundedCorners` 能力）按 8 DIP 圆角挖空，切掉的角像素归边框窗口并返回对应角命中，半径待实机确认。
- 零侧边 frame 需非零 frame margin 才保留 DWM 阴影：accent 平台恢复态以 `DwmExtendFrameIntoClientArea` 只扩展顶部 1 px，最大化与非 accent 平台为 0。margin 由框架几何在 HWND 线程维护：材质应用/撤销后、`WM_DWMCOMPOSITIONCHANGED` 时强制重设，`WM_WINDOWPOSCHANGED`（最大化/还原）按缓存确认；`DisableSettingBackdrop` 不清除它。
- 边框窗口的 `WM_NCHITTEST` 使用最近一次同步的几何调用 `HitTestWindowResizeBorder`：四边返回对应边命中，角区沿边延伸一个 sizing frame 宽度（不小于圆角半径）；Setting 最大化、最小化或被模态禁用时返回 `HTNOWHERE`。`WM_NCLBUTTONDOWN` 再次确认 Setting 未被模态禁用（`HT*` 与 `WMSZ_*` 同序，由 `static_assert` 锁定偏移映射），先把 Setting 设为前台，再向 Setting 同步发送 `WM_SYSCOMMAND(SC_SIZE | WMSZ_*)`，系统 size loop 与 `InteractiveWindowOperation::Size`/轻量模糊切换仍在 Setting 上执行；`WM_SETCURSOR` 按方向设置缩放光标。Setting 的 `WM_WINDOWPOSCHANGED`、`WM_DPICHANGED` 与系统度量消息同步位置、尺寸和区域（仅尺寸/DPI/圆角变化重建区域）；隐藏、最小化、最大化时隐藏它，并忽略 Setting 还原时系统发来的 `SW_PARENTOPENING`，显隐只由同步函数决定；`WM_DESTROY` 销毁它。圆角挖空用 `CreateRoundRectRgn` 时右/下各补 1 px（该 API 比 `CreateRectRgn` 少一列一行），否则边框窗口会盖住 Setting 最右列与最下行并吞掉点击。Win7/8/8.1 与早期 Win10 从不创建。
- Setting HWND 与主栏观感一致，不出现系统触摸长按右键与触摸/笔视觉反馈（2026-11-26，`11-26-setting-touch-feedback`）：`ImGuiWndProc` 对 `WM_TABLET_QUERYSYSTEMGESTURESTATUS` 返回 `TABLET_DISABLE_PRESSANDHOLD | TABLET_DISABLE_PENTAPFEEDBACK | TABLET_DISABLE_PENBARRELFEEDBACK | TABLET_DISABLE_FLICKS`（Win7 起生效，不含多点与 Touch UI 位）；`WM_CREATE` 经 `ConfigureNativeTouchFeedback` 以 `GetProcAddress` 动态取 `SetWindowFeedbackSetting`（Win8+，缺失即跳过、单项失败忽略），关闭触摸接触圆点、点击、双击、长按、右击，笔桶键、点击、双击、长按、右击与按住点击手势反馈。两层只作用于 Setting HWND，不影响标题栏拖动/按钮/缩放边框；不得静态链接 `SetWindowFeedbackSetting`（Win7 无此导出）。后续设置 Pointer 路由消费接触消息后仍保留两层，作为 Win7/查询失败回退与视觉反馈的唯一关闭手段。
- Setting 新壳层由 `Setting.Design.h` 统一计算 pane/content 几何，`Setting.Shell.cpp` 组合 ImGui child 与 ImFluent `NavItemEx`；页面和底部动作共用同一图标/文字轴。自有壳层用于准确的宽窗/覆盖语义，不代表另建控件库或渲染后端；所有设置入口保留同一 PageId 路由。旧 NavigationView/SplitView 组合是此前迁移方案，不再作为新壳层的强制调用合同。
- 业务输入控件继续使用 ImFluent。全部实际设置页使用 `Setting.Controls` 的显式测量/排列/行框和 ImFluent 输入控件；Home/General 使用 `Setting.Pages` 的事件接口，其余页面在原 `Setting.cpp` coroutine/FIFO 宏域接业务。`Setting.Widgets` 仅余原chrome/颜色/DIP/样式辅助，不再提供页面或固定比例设置行。标题栏复用同一主题并提供实时切换按钮；更新状态和检查操作仍只在版本页呈现。
- 文件写盘、Shell、模态确认、重启和 DDB 操作进入单一 FIFO。配置命令在生产者线程先改 `Inkeys::config`，worker 执行时统一调用 `Inkeys::config.Write()` 写出最新完整配置（唯一保存入口，不复制快照）；DDB 交换文件内容仍在入队时冻结；绘图状态同步命令在执行时读取最新运行时状态。停止时禁止新命令，并按 FIFO 排空已接收命令。
- 自动更新是既有长期网络服务；FIFO 只串行化其启动命令，不把长期下载循环占用为业务 worker 本体。
- 退出顺序固定为：停止显隐/输入生产者，隐藏并请求 Settings，渲染线程 drain session，`Unregister(Settings)`，排空业务 FIFO，join Bar/PPT，停止 Window Service，最后 `RenderPipeline::Shutdown()`。

#### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| `Present` / `ResizeBuffers` 返回 device removed/reset/internal error | 返回 `DeviceLost`，由唯一管线线程恢复 epoch |
| 普通 Present/resize 失败且 device reason 为 S_OK | 只返回 `Retry` 并重建 Setting presentation resources，不销毁常驻 ImGui/backend/font/SRV，也不影响 Bar/PPT |
| 动态 atlas texture 或 SRV 创建失败 | 不发布 OK/部分 backend 数据，释放本次资源并中止绘制/Present；按原 HRESULT 和 device reason 仲裁 Retry/DeviceLost |
| 初始化/重建返回泛化 E_FAIL/OOM 但 device reason 已失败 | 先保存两种错误再清理，返回 DeviceLost 供共享 epoch 恢复 |
| `DXGI_STATUS_OCCLUDED` | 后续帧用 `DXGI_PRESENT_TEST` 探测，成功后恢复绘制 |
| Hide | 释放 swap chain/RTV 并返回 `Idle`；常驻资源继续有效且不提交帧 |
| 隐藏时 generation 变化 | 立即重建 backend device objects 和图片 SRV；保持无 swap chain/RTV |
| 可见时 generation 变化 | 重建 backend device objects、图片 SRV、swap chain 和 RTV；失败路径不遗留半成品 |
| DPI 或用户倍率变化 | 消费 font rebuild serial 并重建图集；用户倍率先限制到 `[1.0, 2.0]` |
| Windows 明暗或高对比状态变化 | 可重应用 resident style，保持 SettingDarkMode 的显式偏好 |
| Win10 build >= 17134 或 Win11，accent 成功 | 发布 Acrylic，启用透明根背景与 clear；不设置系统 backdrop/Mica |
| Win7/8/8.1 或 Win10 < 17134 | 直接 Solid，不尝试 Aero blur-behind，不创建 resize 边框窗口，frame 几何不变 |
| accent 平台开启高对比度 | Solid；resize 边框窗口仍按平台能力存在，热区几何不变 |
| DWM 关闭、API 缺失或 accent 失败 | 撤销 accent 和透明状态，继续使用 Solid；不得返回初始化/呈现错误 |
| `WM_DWMCOMPOSITIONCHANGED` | 重新应用；若能力消失，从透明背景恢复不透明 Solid |
| accent 平台恢复态鼠标位于 HWND 外侧一个 sizing frame 宽度内 | 边框窗口返回对应边/角命中，按下后在 Setting 上启动系统 size loop；双击上/下边框转发给 Setting 由系统纵向最大化，其余方向双击无操作；HWND 内不返回缩放命中 |
| accent 平台最大化/还原 | 最大化时完整内缩、margin 0、边框窗口隐藏；还原后零侧边、顶部 1 px margin、边框窗口重新显示 |
| 最大化、最小化或隐藏 | 边框窗口隐藏，且命中不返回外侧缩放 |
| 业务命令完成 | 发布不可变 completion snapshot 并只请求 Settings |
| 退出时 FIFO 尚有配置写盘 | 排空后 join，不得 request_stop 后清空未执行命令 |
| Bar 在 Setting drain 前观察到 `offSignal` | Bar 返回 `Idle`，不得以 `Stop` 提前结束共享线程 |

#### 5. Good / Base / Bad Cases

- Good：Setting 连续绘制时 Bar/PPT 保持 idle；隐藏后仅呈现资源释放且管线无限等待，再次显示不加载图片或重建字体。
- Base：show→resize→occluded→visible→hide→epoch change→show；隐藏期间完成 device-dependent 常驻资源恢复，显示时只补 presentation resources。
- Bad：Hide 时销毁 ImGui context/backend/font/SRV，或 epoch 重建失败后保留新 lease/半初始化 backend；前者造成再次显示卡顿，后者使重试进入双重初始化/释放。

#### 6. Tests Required

- Headless 覆盖初始化隐藏常驻、Show 创建 presentation、Hide 仅释放 presentation、隐藏/显示 epoch 重建、失败回滚、Shutdown 全释放、resize/font serial、倍率边界、DPI 乘积、导航断点，以及显式 false/true 分别解析为 Light/Dark；WARP 初始化断言 FL11.0+、context、DXGI/D2D/DWrite 资产有效。
- Headless 覆盖 `ResolveBackdropMode` 只区分 Acrylic/Solid、平台能力的 Win10 17134 与 Win11 22000 边界、`ResolveVisibleWindowFrameInsets` 的 accent 零侧边与最大化/非 accent 不变、主窗口 `insideResize=false` 不返回缩放命中而旧内侧热区不变、`HitTestWindowResizeBorder` 外侧八方向与角区延伸，以及边框几何（挖空即 HWND 矩形、圆角、钳制）与“边框像素都是缩放命中、HWND 像素都不是”。`CheckSettingBackdropSourceContract` 源级审计 accent 入口只能动态解析，Setting 活动路径不出现 `DWMWA_SYSTEMBACKDROP_TYPE`、`DWMSBT_`、attribute 1029 与 `DwmEnableBlurBehindWindow`，边框窗口不进入 `Window::Service`，`DisableSettingBackdrop` 不清 frame margin，`WM_WINDOWPOSCHANGED` 继续交给 `DefWindowProc`，圆角区域补偿右/下像素；透明 clear 必须由已发布的非 Solid 状态门控。真实模糊对齐、圆角、阴影、缩放手感与 Snap 只能 GUI 实机验收。
- 动态 atlas 故障回归复用生产 DX11 后端与无 HWND FL11.0 WARP：真实非法纹理尺寸失败、两阶段 OOM/移除错误的明确故障注入、截图式 NULL/部分资源重复清理、Map 失败撤销及 backend 重建后的真实像素恢复。注入的 HRESULT 不能冒充实际 WARP device removal，独立离屏设备通过不能替代共享 native 窗口现场验证。
- 完整 Solution `Debug|ARM64` 构建，静态审计旧 hardware device、24 FPS、`SettingMain`、`test.select`、运行时 `D3DCompile` 和 flip/DirectComposition 均不存在于活动路径。
- Setting 页面样式迁移需静态审计导航/content、SplitView、Card/SettingsCard、ScrollView/WrapPanel/StackPanel 的 Begin/End 配对；产品路径不得重新引入 `imgui_toggle`、页面级原生 ImGui Button/Combo/Slider/Toggle 或 `ImFluent::ShowDemoWindow()`。
- GUI 受限任务只运行 `python Tests/run.py --all`。Win7 SP1 + KB2670838 只可声明传统 CreateSwapChain/discard/FL11.0 fallback 的静态兼容，未经实机不得声称已验证。

#### 7. Wrong vs Correct

~~~cpp
// Wrong：渲染线程同步写盘；或入队时复制 Config 快照，稍后写盘把其他入口的新值回退。
Inkeys::config.Write();
command.configSnapshot = std::make_shared<Inkeys::Config>(Inkeys::config);

// Correct：渲染线程只改值并入队，worker 执行时写出最新完整配置。
Inkeys::config.UI.TopSleepTime = value;
QueueConfigWrite(); // worker: Inkeys::config.Write()

// Wrong：普通 Hide 销毁常驻资源，下一次 Show 再读盘和建图集。
DestroyImguiContextAndDeviceResources();

// Correct：Hide 只撤销呈现状态；常驻资源留到 Shutdown。
sessionState.SetVisible(false);
ReleasePresentation();
~~~

~~~cpp
// Wrong：先透明清屏，再设置 Win11 系统 backdrop；它与壁纸静态合成，失败时旧系统还会显示黑色背景。
SetTransparentClear(true);
DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &type, sizeof(type));

// Correct：Win10/11 只尝试 accent 动态模糊，成功发布非 Solid 后才透明清屏。
const BackdropMode mode = ApplySettingBackdrop(hwnd);
settingBackdropMode.store(mode);
SetTransparentClear(mode != BackdropMode::Solid);
~~~

## Whiteboard 分页与 workspace 生命周期合同

> 2026-10-15 初版扩展以 [whiteboard.md](whiteboard.md) 为准：左栏含 More 为 305×80 DIP，右栏仍为 230×80 DIP；页面主题和存储独立，退出恢复桌面基线而非强制折叠。以下共享 HWND 与呈现事务合同继续适用于控件自身。
>
> 2026-12-03 起（任务 `12-02-step3-s4-whiteboard-window`）白板画布在独立白板窗口里，进入、离开、还原白板走环境切换事务。本节里白板窗口组、Freeze 锚点与激活样式的旧条文已按现行结构改写，窗口合同见 [whiteboard.md](whiteboard.md) 的“独立白板窗口与环境切换”和本页“独立白板窗口下的窗口层级与设置 owner”。S4 完成时白板窗口里没有控件，分页与菜单的承载窗口待 S5 更新；下文关于共享底部 HWND 在 PPT 与白板之间连续形变的条文描述的是控件行为，S4 之后进入白板时桌面覆盖层组整体隐藏，这段形变不再可见。

### 1. Scope / Trigger

修改 PageControl 的 Whiteboard 布局、页码发布、Draw3 workspace 切换、辅助面板收起或退出恢复时适用；任务栏、激活与白板窗口本身见 whiteboard.md。该功能横跨 `IdtState`、Draw3、Bar、PageControl 与 Window Service，任何一层都不得自行推导另一层尚未确认的稳定状态。

### 2. Signatures

~~~cpp
PageStateTransaction::Publish(int currentPage, int totalPage, bool switching)
    -> PageState;
Whiteboard::PublishPageState(int currentPage, int totalPage, bool switching)
    -> void;
Whiteboard::PublishExpandedLayoutTarget(bool expanded) -> void;
PageControl::PublishWhiteboardState(const WhiteboardState&) -> void;
PageControl::ResolveWorkspaceMode(Surface, const PptState&,
    const WhiteboardState&) -> WorkspaceMode;
Bar::CollapseAuxiliaryPanels(bool cancelCapture = true) -> void;
RequestWhiteboardActive(bool active) noexcept -> void;
RequestWhiteboardWindowView(bool minimized) noexcept -> bool;
~~~

### 3. Contracts

- 白板左侧分页主体为 `305x80 DIP`，在 Next 右侧增加 More；右侧仍为 `230x80 DIP`。Previous/Page/Next 跨工作区保持稳定实例，左侧 More 和菜单按钮也使用共享 Bar `twoTwo`/菜单视觉行为。按钮布局、SVG、颜色、光效、交互、动画和 visual damage 来自共享 Bar 运行时；PageControl 拥有拓扑、独立资源与 ULW present 映射。页码按钮保持标准交互视觉，业务 no-op。
- `PptBottomLeft/PptBottomRight` 是 Presentation 与 Whiteboard 共用的唯一左右底部分页 HWND；不得恢复 `WhiteboardLeft/WhiteboardRight` 窗口角色、窗口规格或句柄。`Inkeys.UI.PageControl` 是两种工作区唯一的 surface host、输入路由和呈现所有者，PPT/Whiteboard 只发布状态与业务回调；Whiteboard 不创建 DragHandle，也不继承 PPT 的拖动、滚轮、长按、缩放或位置持久化。
- PageControl 的稳定态为 `Hidden / PptCompact / WhiteboardExpanded`。Bottom 的放映布局资格使用 `presentationActive && showBottomPair`，Middle 仍使用 `presentationVisible && showMiddlePair`，Fit/Clamp/组碰撞预算使用同源资格；白板最小化继续单独覆盖为 Hidden。进入/退出白板的分步发布不能使原本应连续可见的 Bottom 经 Hidden、整栏淡出和重新入场；业务输入继续沿原可见性、事务与会话门禁。`WhiteboardState::expandedLayoutTarget` 对底部 surface 的优先级高于 PPT 布局资格，并隐藏两侧；`active` 不再对应任何背景窗口（Freeze 已删除）。两者不一致时 PageControl 必须锁定输入，不再使用 Presentation/Whiteboard 双 renderer owner 或 `TransitionHidden` 中间 owner。
- PageControl 的 render/present 事务锁只保护 D2D、GDI interop、共享 Bar visual state 与 present 快照；原生显隐/几何只发布固定 Window candidate，非阻塞消费回执；即使释放该锁也不得在 render callback 中同步 `Hide/SetBounds/Show`。由于只有一个呈现所有者，迟到帧必须消费最新快照后重新定向，不能靠调用方抢先隐藏共享 HWND 仲裁。
- Enter 先撤销 capture、关闭 PPT DragHandle 命中并发起进入白板的环境切换事务；PPT 可见状态保持当前 COM 事实。随后发布 expanded 目标，使已显示 PPT 底栏从当前实际位置重定向到可见描边外沿距屏幕底边 `5 屏幕 DIP` 的 Whiteboard 角落、收拢 Drag slot 并连续形变；同屏默认偏移/局部倍率时主体和箭头的 Y 保持不变；原本未显示时直接使用左 `305x80 DIP`、右 `230x80 DIP` 的最终主体位置/几何渐显。Whiteboard active 仍须等待 Draw3 Whiteboard 首帧就绪。Exit 先发布 compact 目标并关闭 active，反向回到 PPT 最新运行时位置；不得在交接前后显式隐藏两个共享底部 HWND。Exiting 期间反向重入从当前背景、按钮、内容、DragHandle 与 HWND 插值值重新定向，再等待 Draw3 readiness，期间保持输入锁定。
- `totalPage` 至少为 1，`currentPage` 限制到 `[1, totalPage]`。首次发布若直接为 `switching=true`，稳定基线必须来自该次真实输入。
- 进入翻页事务时锁存上一稳定帧的 Previous enabled 与 Add/Arrow；事务中锁定分页和菜单交互，未变化的 SVG 和文字不得重启动画。普通 Arrow 跨工作区保留同一 `barMore` 对象并只缩放；追加页事务全程保持 Add，只有稳定语义真实发生 Arrow/Add 变化时才运行一次同批 SVG/文字转换。Host 接受白板 Next/Previous 后立即关闭新输入并复用 PPT contact 封口，不等待物理 Up；一次只运行一个页面事务，暖页/冷页真实 Present 后才重开。第一页 Previous 与失败回原页也必须补真实 ready，不能遗留分页或画布输入锁。
- `Inactive / Entering / Active / Exiting` 的每次 workspace 转换都先调用 `CollapseAuxiliaryPanels(true)` 并撤销 Whiteboard capture。进入稳定白板时绘制属性、几何属性、更多、笔菜单和粗细预览均保持关闭。
- More 在左下同一 HWND 向上展开关闭白板、最小化白板、主题样式；主题内联展开六色与空白/点阵/网格预览。左/底主体锚点固定，窗口大小、命中、阴影及 damage 使用同帧几何；不得新增 popup HWND。菜单外点击、翻页、最小化和工作区切换关闭菜单。键盘操作已移除（2026-11-15 第十一轮，仅保留全局快捷键与 PPT 转发）。Hook 只异步投递收起请求，排除左侧控件本身，原画布点击继续正常处理。
- 白板主栏 A2 按钮恢复；有效放映存在时为“返回放映”，否则为“关闭白板”，后台 PPT 结束会同步文案；白板最小化时主栏优先显示 `barWhiteboard` 和“返回白板”/`Resume`，点击发起还原（重新进入白板的环境切换事务），最小化/还原边沿立即刷新图标和文字；主栏非最小化关闭与菜单关闭共用 `RequestWhiteboardActive(false)`。
- 每页主题及笔迹/历史自动保存到进程会话下的多页 `.uink`，不受桌面自动保存开关影响。新页继承当前主题，主题修改不进墨迹撤销栈。色板、纹理、冷页加载和页级内存合同见 [whiteboard.md](whiteboard.md) 与 [draw3-integration.md](draw3-integration.md#whiteboard-页级-uink-与编辑历史合同)。本次替代此前无保存、固定墨绿的初始范围；2026-11-06 起白板"移动（Selection）"模式支持画布平移与每页视角（会话内，不改页 revision、不使页变脏，合同见 [whiteboard.md](whiteboard.md#移动模式的画布平移与每页视角2026-11-06) 与 [runtime-and-rendering.md](../native/runtime-and-rendering.md#scenario-free-canvas-navigation-and-predictive-recovery)），仍不支持缩放、旋转和历史浏览。白板底色与点阵/网格由 Draw3 背景栈与墨迹同帧绘制，合同见 [whiteboard.md](whiteboard.md#场景白板背景栈与同帧合成2026-12-03)。
- 独立白板窗口是白板环境唯一的 `WS_EX_APPWINDOW`、任务栏按钮和可激活窗口；Drawpad、DrawpadPresentation 与其余辅助窗口始终是 `WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW`，不进入任务栏。白板窗口无 owner、非 TOPMOST；白板显示期间不对桌面根做置顶调用。进入白板要等事务确认真实上屏后才提交；显示时尝试一次前台激活，失败不阻止进入，不周期抢焦点。白板被切到后台仍是白板；只有最小化和关闭离开白板。
- 退出白板时有有效 PPT 则返回放映，没有则回桌面；最终回桌面恢复首次进入前的主栏基线，不再强制 `fold=true`。窗口交接由离开白板的环境切换事务完成：先改挂设置窗口，最小化或隐藏白板窗口后紧接着显示桌面覆盖层组，确认上屏后按目的环境核定设置 owner、抬桌面根，提交后在关闭的情形下销毁白板窗口。它不经过工作区政策的 Prepare/Complete。

### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| `3/3 -> 3/4 -> 4/4` 且 switching | Next 始终为 Add；分页及菜单按钮锁输入，保留既有内容语义 |
| 普通翻页进入末页 | 事务中保持 Arrow，稳定后才转 Add |
| 首次发布即 switching | Previous/Add 基线来自真实页码，不从内部 `1/1` 泄漏 |
| Enter/Exit 中途反向请求 | 白板窗口的新意图在当前事务结算后按最新意图处理，关闭优先；控件层的反向重定向沿原合同，active 不提前发布 |
| 进入白板的事务失败 | 按回滚 A／B／C 恢复 T0 的窗口快照（含四个分页窗的显隐）与设置 owner，留在原环境并发布失败通知 |
| PageControl present 与 `PublishActive(false)` 交错 | present 先结算 D2D 事务；下一帧按最新快照反向重定向，且不在 Scene 锁内同步调用 Window Service |
| 白板最小化/还原 | 最小化：桌面覆盖层组按快照显示，白板窗口最小化并留在任务栏，全屏标记清除；还原：发起进入白板事务，T3 才还原显示并重新标记全屏 |
| 前台分配失败或 Setting 保持前台 | 上屏确认后仍提交白板；激活失败只记日志，不阻塞状态线程 |
| 窗口命令失败 | 事务回滚，phase 不发布假稳定态；提交之后的窗口结算失败按退避重试 |

### 5. Good / Base / Bad Cases

- Good：追加页时只改变真实变化的当前页/总页数，Add 和未变化文字不闪回 Arrow 或重启动画。
- Base：第一页 Previous 禁用，离开第一页的事务结束后变为启用。
- Bad：把 `switching` 映射到 `enabled=false` 或依据每个中间 snapshot 重算 Add/Arrow，导致文字、图标和尺寸反复切换。

### 6. Tests Required

- Headless 覆盖页码归一化、追加页、到末页、离开第一页、首次 switching、按钮 no-op、稳定实例、普通 Arrow SVG 身份、Arrow/Add 同批转换、PPT/Whiteboard 双向位置/布局、DragHandle 门禁、Whiteboard drag/wheel/long-press/persist 负向断言、反向重入、首次渐显、输入门禁与白板窗口状态机；静态审查 workspace 交接不显式隐藏共享底部 HWND。
- 使用 ARM64 MSBuild 完整构建 `InkeysRepo.sln` 的 `Debug|ARM64`，并执行 ARM64 `python Tests/run.py --all`。
- GUI 环境另行执行连续 50 次 Enter/Exit、任务栏最小化/恢复、桌面首次点击穿透和辅助面板默认关闭验收；无窗口测试不得冒充这些结果。

### 7. Wrong vs Correct

~~~cpp
// Wrong：翻页中间快照改变稳定视觉语义。
state.nextIsAdd = currentPage >= totalPage;
state.nextEnabled = !switching;

// Correct：事务只关闭输入，边界视觉来自上一稳定帧。
state = transaction.Publish(currentPage, totalPage, switching);
// state.nextInteractive == false while switching
~~~

~~~cpp
// Wrong：双 renderer 交接靠隐藏共享 HWND 仲裁，连续布局必然断帧。
ppt.PublishVisible(false);
service.Hide(WindowRole::PptBottomLeft);

// Correct：单一 PageControl 根据两份快照从当前帧重定向布局。
pageControl.PublishWhiteboardState({
    .expandedLayoutTarget = true,
    .active = false, // Draw3 尚未就绪，输入继续锁定。
});
~~~

## Win32 Window、DibSurface 与 HiMsg 合同

### 1. Scope / Trigger

创建或操作 Mag、Drawpad/DrawpadPresentation、独立白板窗口、四个 UI3 PageControl 窗口、UI3 Bar、Setting、DisplayObserver，或迁移 Draw2 图像/消息路径时适用。HiEasyX/EasyX 已从源码、工程和链接中删除，不得重新引入。

### 2. Signatures

~~~cpp
Window::Service::Start(std::vector<WindowSpec>) -> bool;
Window::Service::SetBounds(WindowRole, RECT) -> bool;
Window::Service::SetDrawpadSurfaceVisibility(DrawpadSurfaceVisibility) -> bool;
Window::Service::SetClickThrough(WindowRole, bool) -> bool;
Window::Service::EnsureWhiteboardWindow(WhiteboardWindowOptions = {})
    -> std::optional<WhiteboardWindowIdentity>;
Window::Service::RequestWhiteboardTransition(WhiteboardWindowIdentity,
    std::uint64_t transaction, WhiteboardTransitionAction) -> CommandReceipt;
Window::Service::RequestDesktopGroupVisibility(
    std::shared_ptr<EnvironmentWindowSnapshot>, bool hide) -> CommandReceipt;
Window::Service::RequestSettingOwner(SettingOwnerIntent) -> CommandReceipt;
Window::Service::RequestTopmostRefresh(RootRaiseTrigger,
    DWORD timeoutMilliseconds = 1500) -> bool;
Window::Service::SetOverlayTopmost(bool) -> bool;
Window::Service::SetOverlayFullscreen(bool) -> bool;
Window::Service::SetSettingOwnedByDrawpad(bool enabled) -> bool;
Window::Service::PromotePptWindow(WindowRole) -> bool;
Window::Service::Enqueue(WindowRole, Message::Message) -> bool;
Window::Service::StopAndJoin() noexcept;
SIZE Window::QuerySettingFrameThickness(UINT dpi = 0) noexcept;
RECT Window::QuerySettingClientFrameInsets(HWND hwnd = nullptr, bool maximized = false, UINT dpi = 0) noexcept;
WindowFrameRect InsetWindowFrameRect(const WindowFrameRect&, const WindowFrameInsets&) noexcept;
WindowFrameHit HitTestWindowFrame(const WindowFrameRect& outer, const WindowFrameRect& client,
    int x, int y, bool maximized, int topResizePixels = 0,
    bool protectClientControl = false, bool insideResize = true) noexcept;
WindowFrameRect ResolveWindowFrameCreationCorrection(const WindowFrameRect& requestedClient,
    const WindowFrameRect& actualOuter, const WindowFrameSize& actualClient,
    const WindowFrameRect& workArea) noexcept;
template<class MinMaxInfo> void ApplyWindowFrameMinimumTrack(
    MinMaxInfo&, const WindowFrameSize& minimum) noexcept;
UI::Setting::Toggle() -> void;
UI::Freeze::StateSnapshot { uint64_t revision; bool active; bool available; };
UI::Freeze::Snapshot() noexcept -> StateSnapshot;
UI::Freeze::SetStateObserver(StateObserver) noexcept -> void;
UI::Freeze::DeactivateIfRevision(uint64_t revision) noexcept -> bool;
UI::Freeze::Toggle() -> void;
StopMagnifierCoordinator() noexcept -> void;

Graphics::DibSurface(int width, int height);
Graphics::DibSurface::dc() -> HDC;
Graphics::DibSurface::pixels() -> std::span<std::uint32_t>;
~~~

### 3. Contracts

- Window Service 的受管线程拥有 Mag host/child、DrawpadPresentation、Drawpad、四个 PageControl HWND、Bar、Setting、DisplayObserver，以及按需创建的独立白板窗口（`WindowRole::Whiteboard`，在 overlay 线程）；白板分页的控件实现仍在两个 `PptBottom*` HWND 上，不创建独立左右窗口，S5 起控件进入白板窗口。创建结果通过 promise/future 返回，stop callback 用事件唤醒 `MsgWaitForMultipleObjectsEx`。Setting 仍是普通 app window，但不再自带绘制线程。
- style、owner、显隐、bounds、click-through、HiMsg bind/unbind 和销毁必须投递到 HWND 所属线程。`UpdateLayeredWindowIndirect`、D3D present 和明确要求 HWND 的外部 API 是受控跨线程例外。
- 四个分页 HWND 的业务显隐只由 PageControl 提交：`Acquire()` 注册客户端后以 `RequestAll()` 唤醒，成功像素提交后发布带 frame/workspace/HWND generation 的候选，Hidden 目标发布 Hide 候选，真实 owner 回执匹配后才提交内部成功状态。`TopWindow()` 不得无条件显示分页窗；`IdtWindowsIsVisible.pptWindow` 只表示客户端注册就绪，否则尚未布局的 `(0,0)` 初始矩形可能滞留左上角并干扰新接触。
- 基础 overlay owner 链在创建和重建时建立：`Mag -> DrawpadPresentation -> Drawpad -> PPT/Bar`；Mag 缺失时 DrawpadPresentation 没有 owner 并成为根。Drawpad 是 DrawpadPresentation 的顶层 owned popup，不是 `WS_CHILD`；该传递链必须保证 Bar/PPT 高于两套画布表面。overlay 在所有环境下都保持 `WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW`，不再有白板激活样式。独立白板窗口不在这条链里：它无 owner，是白板环境唯一的 `WS_EX_APPWINDOW`、可激活窗口和任务栏按钮，非 TOPMOST。初次显示 PPT 分页窗时相对 Bar 放置。`PromotePptWindow` 只对目标 PPT 做一次相对 Bar 的放置。置顶刷新只对链根调用 `HWND_TOPMOST` 或 `HWND_NOTOPMOST`；独立白板显示期间不对桌面根调用，结果为 `EnvironmentInactive`。Win32 会把根的 topmost band 变化传播给 owned popup；刷新后非根出现 `WS_EX_TOPMOST` 不能证明代码对它执行了独立置顶，必须审查 `SetWindowPos` 调用点。根刷新不校验整组 Z 序、兄弟顺序或带区读回。`ITaskbarList2::MarkFullscreenWindow` 只针对独立白板窗口：显示且非最小化时为 TRUE，隐藏、最小化和销毁时为 FALSE，被激活或任务栏重建时由独立 worker 重申。不得将 Setting、Drawpad 或桌面根标记全屏，也不得把 Setting 独立置顶（改挂命令内部的同层切换除外）。详见本页“独立白板窗口下的窗口层级与设置 owner”。
- PPT 可见性 `false -> true` 发布完成后立即请求一次根置顶刷新；成功后连续可见状态去重，失败时保留 pending 并由既有 500ms 发布节拍重试，离开放映取消 pending。PageControl 的 present 成功不代表 HWND 提交完成：`SetBounds/Show/Hide` 任一步失败都返回 RenderPipeline `Retry`。Draw3 surface 切换失败同样保留 reconciliation pending，由既有 250ms 状态节拍重试；只有窗口提交成功后才更新 drawpad ready 事实。
- 主栏定格按钮在 `Freeze::Toggle()` 前后比较 `IsActive()`；只有 `false -> true` 转换立即显式调用一次 `RequestTopmostRefreshAsync()`。`true -> false` 和 PPT/白板导致的不可用点击不提交。Bar 入口不得持有 HWND 或直接调用 `SetWindowPos`；立即刷新失败不回滚定格状态，由既有周期性根刷新继续收敛。
- `Inkeys.UI.Freeze` 把业务 flags 与单调 `revision` 放在同一原子状态字中，每次真实 Toggle 或 PPT/Whiteboard 工作区切换发布完整 `StateSnapshot`。observer 只能把 `{revision, active}` 投递到 latest-wins mailbox 并唤醒 `MagnifierThread`，不得直接操作 HWND；迟到通知按 revision 丢弃，失败回退只能调用 `DeactivateIfRevision(request.revision)`，禁止无条件 `Toggle()`。
- `MagnifierThread` 是桌面定格唯一的 Magnifier 更新/显示协调入口。一次有效 active revision 依次校验 Window Service 当前 Host/Child、保持 Host 透明并显示 Host/Child、从当前角色 HWND 重建并提交排除列表、提交一次 source、invalidate/redraw，最后再校验 revision 与当前句柄后揭开 Host；Reveal 后仍需复查，过期结果必须立即 conceal 且不得提交 applied/visible。过滤、source 或必要显示步骤任一失败都停止成功链、条件撤销对应 Freeze revision，并允许后续新 revision 重试。inactive、工作区切换、停止和退出只透明并隐藏 Magnifier Host/Child，不隐藏 Bar/Drawpad，不改变 owner/topmost/focus/taskbar。原 `FreezeFrameWindow` 线程已随 Freeze 窗口删除，定格画面只由放大镜窗口显示。
- 桌面定格不得调用 `SetOverlayFullscreen`：Magnifier 继续使用显示器高度减 1 像素，Shell fullscreen 标记只属于独立白板窗口。Window Service 重建 Magnifier 生命周期时先停止旧 coordinator，再在新 `PrepareMagnifierWindow` 生命周期 reset；每次事务重新读取当前 Host/Child 和完整排除集合，不能缓存旧 HWND。
- 桌面／PPT 环境下，Setting 创建时及 `IdtSelection`/`IdtClickThrough` 透传操作状态的 owner 必须为 null；绘制状态通过 `SetSettingOwnedByDrawpad(true)` 把 Drawpad 设为 owner，回到透传操作状态通过 `SetSettingOwnedByDrawpad(false)` 清除 owner 并以 `HWND_NOTOPMOST` 退出画布置顶链。owner 修改必须投递到 Setting 所属线程，重复请求幂等；目标 HWND 缺失、Win32 调用失败或最终 `GW_OWNER` 不符合请求时返回 false，部分修改必须回滚原 owner。`SyncDraw3State()` 只发布工具意图并轻量唤醒；`StateMonitoring()` 在没有待处理的工作区交接时按当前环境解析意图，并向 Setting 线程提交 `RequestSettingOwner`。只有 Setting 线程的 Committed 回执才更新已应用记录，失败或取消后在下一个 250ms 节拍重试；提交与已应用记录的写回在同一把协调锁内串行，避免旧命令覆盖新模式或产生假收敛。2026-12-03 起 owner 意图为三态（`None | Drawpad | Whiteboard`，带环境与目标代次），白板环境下 owner 是白板窗口，且只在环境切换事务的 T5a 改挂，见本页“独立白板窗口下的窗口层级与设置 owner”。该动态 owner 是 Setting 唯一受控例外，不得直接从工具按钮、快捷键或渲染线程修改。
- Setting 改挂 Drawpad 或已挂 Drawpad 的 Setting 即将显示时，由业务／状态协调线程请求一次根置顶。`PrepareSettingZOrder` 只核验 Setting 与 owner 身份，根刷新结果不影响准备。重复改挂同一 owner 时无需再次刷新。Setting owner 线程不等待 Overlay 命令。用户打开 Setting 时保留 `ShowWindow`、owned 窗口的 `HWND_TOP` 与前台激活。
- 主栏设置按钮调用统一 `UI::Setting::Toggle()`：隐藏时显示并激活；已显示但真实 Setting HWND 不是前台线程的焦点窗口时，只重新提交 Setting `Show` 命令以 restore/foreground/active/focus；仅在已显示且前台窗口与真实焦点 HWND 都是 Setting 时隐藏。Bar 保持 `WS_EX_NOACTIVATE`，只读取焦点状态，不得从 Bar 输入线程直接调用 `ShowWindow`、`SetForegroundWindow`、`SetActiveWindow` 或 `SetFocus`。
- Setting 创建时 owner 为 null，运行时 owner 遵守发布分支的受控切换；style 固定为 `WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN`；保留 caption/sizing/system menu 的标准桌面窗口语义，自绘内容替换原生标题区域。ex-style 包含 `WS_EX_APPWINDOW` 且排除 topmost/layered/noactivate/toolwindow。窗口保留箭头光标、大小图标和任务栏按钮，普通关闭映射 Hide，只有进程退出时销毁 HWND。WindowSpec 宽高表示客户区，创建时只外扩真实 sizing frame，不重复加入原生 caption 高度，outer rect 夹紧到工作区。
- Setting 的 sizing frame 仍由 QuerySettingFrameThickness 按系统 DPI 查询，不乘用户 UI 倍率；创建/NCCALCSIZE 用 QuerySettingClientFrameInsets 决定客户区内缩。DWM 合成判断复用不依赖 manifest 的真实版本能力：Win8 起始终开启，Win7 才查询实际开关；不能因缺少 supportedOS 清单得到的兼容 FALSE 走错外框分支。DWM 开启且恢复态时，只有 top 使用 DWMWA_VISIBLE_FRAME_BORDER_THICKNESS 的实际可见描边；左右/下在 accent 平台（Win10 RS4+/Win11）为 0，其余现代 DWM 仍保留完整系统 sizing frame；最大化或 composition 关闭时四边都保持完整 frame。现代 DWM 的可见边框属性不可用时，恢复态 top 回退为 0；Win10 不能以 SM_CYBORDER 的 1px 代替可见顶部，否则 DWM 会在自绘窗口外额外画出完整系统标题栏。Win7 仍走原四边 sizing frame，不改变其他窗口角色。DWM 顶部没有左右/下边那段不可见外扩，不能把完整 sizing 高度画成标题栏上方宽带。composition 改变后立即 FRAMECHANGED。自绘标题栏/图标/caption cell/glyph 仍为 32/16/46/10 DIP。
- 创建前尚无 HWND，现代 DWM 的顶部估算为 0，可能与创建后的实际 DWM 描边不同。只在 Setting 的首次 FRAMECHANGED 后读取实际 outer/client 差，用 ResolveWindowFrameCreationCorrection 恢复请求的客户区尺寸；对应创建校正必须显式由 IsSetting 门控，不能因 Setting 与白板窗口共用图标初始化块而对白板窗口发 FRAMECHANGED 或套用设置尺寸校正，并按原请求中心和当前工作区夹紧；仅尺寸确有差异时校正一次。不用猜测分数 DPI 下 DWM 的取整，不修改其他窗口角色或最大化字段。
- WM_NCPAINT/WM_NCACTIVATE 保持默认处理。NCHITTEST 使用实际 screen-space outer/client：只有空白 HTCAPTION 的最上方允许补足系统 sizing 高度，外侧顶角同样保持完整可操作高度；先保护 close/max/min、主题、Debug、版本和系统菜单的整个客户区矩形，其余 client（特别是右侧 scrollbar）不增加 resize 区。左右/下的 resize 仍完全位于 client 外；最大化不返回 resize，outer 外返回 HTNOWHERE。accent 平台恢复态 HWND 内不返回任何 resize（含顶部补足带），四边与四角热区由窗外透明 resize 边框窗口承担，见 Setting 会话合同。caption button 仍投递标准 WM_SYSCOMMAND，关闭映射 Hide。
- 系统 modal loop 使用原子 `None/Move/Size` 状态：`WM_NCLBUTTONDOWN` 根据 `HTCAPTION`/八方向 hit 分类，`WM_SYSCOMMAND` 补充 `SC_MOVE/SC_SIZE` 键盘路径，未知 `WM_ENTERSIZEMOVE` 默认为 Size。只有 Move 允许 Settings 回调在 swap-chain 操作与 Present 前返回 `Idle`；Size 中的每个非最小化 `WM_SIZE` 都覆盖 latest resize 并 `Request(Settings)`，渲染线程按自身节拍执行 `ResizeBuffers -> Render -> Present`。`WM_EXITSIZEMOVE`、Hide/Shutdown 清除状态并保证最终请求。Setting Hide/HideAll 入队及 Stop 还需投递原生交互取消唤醒，不能只设置仅外层消息泵读取的事件；owner 校验当前 HWND/线程/代际及实际 move/size 状态后才取消，不在 WndProc 重入 Drain。仅 Setting 外层泵在每次 DispatchMessage 退栈后处理已置位的命令事件，避免唤醒先于 modal 入口时丢责任；唤醒不等于 Hide 已成功，不取消其他 HWND 的捕获。
- RightHeader 显示真实 editionVersion 并路由到 tab6，其右侧依次为 32 DIP 主题、问题反馈、Debug Bug 按钮，再接 caption cells。反馈路由到 Feedback=15 专用页并提供本地化悬停提示，Debug 路由到现有调试页；两入口在 IDT_RELEASE 始终可见，主题/Debug 保留无提示行为，交互和选中使用 subtle fill。新增反馈槽只让版本/主题向左让位，caption 位置保持。空间不足先隐藏版本并让标题文字让位；正常 720-DIP 最小窗保留至少 96 DIP 拖拽区，工作区小于最小尺寸时保留三入口和原 caption、拖动区以剩余物理预算为限（360 DIP 示例剩余 62 DIP）。版本、相邻主题/反馈/Debug/caption glyph 使用同一 TextPrimary，active=1.0/inactive=0.55 保持；关闭 hover/pressed 为 critical red，其余为 Fluent subtle fill。
- 默认客户区约 960×700 DIP；WM_GETMINMAXINFO 只经 ApplyWindowFrameMinimumTrack 修改约 720×520 DIP client 加一次系统 frame 的最小 track size，工作区过小时限制到可用尺寸。USER32 预填的 ptMaxPosition/ptMaxSize/ptMaxTrackSize 保持不变：它们使用 primary-monitor 协议，系统会向实际显示器补偿，不能直接回填目标 workarea 尺寸导致二次放大。标准 overlapped style 的默认最大化保留任务栏；WM_DPICHANGED 接受建议矩形并保留该 HWND 最新客户区 DPI；缺 GetDpiForWindow 的 Win8.1 必须优先使用这份消息 DPI，再回退 Display 对应监视器/系统 DPI，不能让全系统 LOGPIXELSX 覆盖跨屏后的最小客户区及标题栏比例。旧 PMv1 的原生非客户区 sizing frame 仍由旧系统度量查询，不手动乘客户区 DPI。Hide/Show 在进程内保留 bounds/最大化状态。
- `DibSurface` 是 top-down 32-bit BGRA DIB Section。HDC、HBITMAP、旧选入对象和像素地址由 RAII 管理；复制为深拷贝，移动为 `noexcept`，resize 先成功创建新资源再交换。
- HiMsg 成功 `Get/TryGet` 即消费；合成输入通过 `Enqueue` 原样进入同一队列。触摸转单指的 mouse message、坐标、按键状态和 marker 字段不得丢失或重新解释。
- HiMsg 默认接受 Win32 系统生成的触摸兼容 mouse；这是公共库行为。只有已经自行处理 `WM_TOUCH` 并合成单指输入的 Inkeys Bar/PPT binding 才设置 `WindowSpec::messageCallback`，在 HiMsg subclass 自动入队前对 `IsTouchGeneratedMouseMessage(message, GetMessageExtraInfo())` 返回 `Action::Discard`。该 callback 仍继续原 WndProc；真实鼠标和不带 touch flag 的笔兼容 mouse 必须保留。
- 所有使用 HWND 的渲染/交互 `jthread` 必须先 stop/join，最后才调用 Window Service `StopAndJoin()` 逆序销毁窗口。

### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| `beforeCreate`、注册类、CreateWindow、HiMsg bind 或 `created` 失败 | 回滚 HWND、channel、class、thread id 和已激活 lifecycle；optional role 不拖垮同组 |
| 动态重建窗口 | 当前 `activeSpec` 决定 cleanup；不得调用旧 spec 的 `destroyed` |
| Mag 创建失败 | 跳过 Mag child，DrawpadPresentation 没有 owner 并成为 overlay root |
| Setting 传入旧 popup 或 overlay style | Service 强制归一化为 WS_OVERLAPPEDWINDOW 普通 app window |
| 指针位于 Setting 边角/边缘 | 恢复态返回对应 resize；仅顶部空白 caption 可补足 sizing 高度，标题控件优先保护；最大化不返回 resize。accent 平台改由窗外边框窗口返回，HWND 内无 resize |
| 指针位于右侧 scrollbar 整个轨道 | 始终 client，不被 resize 热区截走 |
| 指针位于 Setting 最大化格 | 返回 `HTMAXBUTTON`，由 `DefWindowProcW` 保留最大化/还原和 Windows 11 Snap Layout |
| 指针位于版本 RightHeader / 主题 / 反馈 / Debug按钮 | 返回 HTCLIENT，分别进入 tab6 / 请求换色 / Feedback 页 / 调试页，不触发窗口拖动 |
| DWM composition 可用 | 系统管理真实 sizing frame、阴影与圆角；应用设置与当前浅深主题一致的中性边框色 |
| DWM composition 不可用或属性不受支持 | 默认 non-client paint 继续处理保留的 frame，自绘当前主题 caption 不变 |
| `WM_NCMOUSEMOVE` 的 hit 为 `HTCAPTION` | 直接进入系统 move loop，不请求 Settings 渲染帧；只有 caption button hover/leave 需要刷新 |
| Interactive Move | 在 swap-chain create/probe/resize 与 Resume/Present 前返回 `Idle`，退出 modal loop 后显式请求最终帧 |
| Interactive Size | 高频 `WM_SIZE` 只保留 latest serial 但每次唤醒 Settings，渲染线程持续 `ResizeBuffers/Render/Present` |
| Setting 最大化或还原 | 保留 Windows 默认 maximize geometry，不自定义 `ptMaxPosition/ptMaxSize` |
| Setting 普通关闭 | 调用 `Hide()`，保留 HWND、窗口状态和常驻 ImGui 资源 |
| 静态或动态创建双画布 | `GW_OWNER(DrawpadPresentation)=MagnifierHost`（缺失时无 owner），`GW_OWNER(Drawpad)=DrawpadPresentation`；两者仍为顶层 popup |
| 进入或离开白板的事务失败 | 按 T0 快照回滚窗口显隐与设置 owner，不发布稳定 workspace 状态 |
| 白板窗口收到最小化/还原/关闭 | 解码为用户意图交给产品事务；窗口先保持当前交接阶段应有的显隐，事务推进后才变化；不激活辅助窗 |
| 白板环境下的 Setting | owner 为白板窗口并回到普通窗口带；只在事务 T5a 改挂，由 Setting 线程确认 |
| Setting 创建规格传入 overlay ex-style 或 owner | Service 强制归一化为普通 app window 且初始 owner=null；运行时 owner 只能由 `SetSettingOwnedByDrawpad` 修改 |
| `SetSettingOwnedByDrawpad(true)` 缺少 Setting 或 Drawpad HWND | 返回 false，不改变现有 owner/style/Z 序 |
| Setting owner 写入失败或最终 `GW_OWNER` 不匹配 | 回滚调用前 owner 并沿用 Window Service 命令失败日志 |
| Setting owner 同步提交失败 | 保留 desired/applied 版本差异，按 250ms 状态节拍重试直至最新模式生效；失败日志由 Window Service 去重 |
| owner 提交等待期间发布了新模式 | 旧请求持锁后若已过期则不提交；若调用期间才过期，记录实际应用的旧版本，使下一轮继续收敛到新版本 |
| `SetSettingOwnedByDrawpad(false)` 成功 | owner=null，执行 `HWND_NOTOPMOST`；窗口仍保留 `WS_EX_APPWINDOW`、激活能力与图标 |
| 新改挂 Drawpad 或显示 owned Setting | 准备阶段请求一次根置顶。显示沿用正常激活，层级读回和补抬已移除 |
| Draw3 Host 启动前刷新、首帧后刷新 | 启动前只以窗口身份为门槛。Host 初始化失败使用 `0xD201`。首帧刷新失败记录日志并继续，设置补报标记后由首次成功刷新的观察者补报一次 `InitialTopmostRefresh`，该里程碑权重为 0 |
| 主栏设置按钮：Setting 隐藏 | 提交 `Show(Setting)`，显示并激活 |
| 主栏设置按钮：Setting 可见但未拥有前台焦点 | 再次提交 `Show(Setting)` 恢复并聚焦，不隐藏 |
| 主栏设置按钮：Setting 可见且拥有前台焦点 | 提交 Hide，关闭设置窗口 |
| Bar/PPT 收到系统触摸兼容 mouse | HiMsg callback 不入队但继续 WndProc；业务 WndProc 同样返回 0，自定义 `WM_TOUCH -> Enqueue` 是唯一单指来源 |
| PPT hide 后重新 show 或交互前置 | owner 仍为 Drawpad，目标一次放到 Bar 正下方，前台和焦点保持 |
| PPT 进入放映时根刷新失败 | 保留一次 refresh pending；后续状态发布继续请求根刷新，成功或离开放映后清除 |
| 定格按钮从 inactive 切换为 active | 在按钮入口立即非阻塞提交一次 `RequestTopmostRefreshAsync()`；不等待定格线程轮询 |
| 定格按钮从 active 切换为 inactive，或 Toggle 因工作区不可用而 no-op | 不提交立即置顶刷新 |
| 定格立即置顶请求失败 | 保留已切换的定格状态，由后续周期性根刷新收敛；不得用 fullscreen 标记补偿层级 |
| 同一 active revision 被接受执行 | 完整排除列表和 source 各提交一次；成功完成必要重绘、Reveal 与末次版本/句柄检查后才发布 applied/visible |
| 排除列表提交失败 | 本 revision 不调用 source、不 Reveal、不提交 applied；仅在 revision 仍匹配时清除 Freeze active，下一次有效 revision 可重试 |
| source、invalidate、redraw、show 或 alpha 失败 | 停止成功链并 conceal；内部 visible/applied 只在实际窗口操作成功后更新，不能把 API 提交称为像素或 GPU 首帧已验证 |
| active 执行期间发布关闭、PPT/白板切换或更新版本 | 旧事务在下一阶段门禁或 Reveal 后复查时失效并 conceal；旧结果不得覆盖新请求 |
| 进程停止或 Magnifier 生命周期重建 | stop 唤醒协调线程并使旧请求失效；窗口销毁前完成 conceal/join，新生命周期 reset 后只使用 Window Service 当前 HWND |
| PageControl 的 bounds/show/hide 失败 | 当前 surface 返回 `FrameResult::Retry`，不回滚目标可见性或改用节点级 `HWND_TOPMOST` |
| Drawpad surface 显隐提交失败 | 不发布假完成的 ready 事实；即使 Draw3 runtime revision 不变也按 250ms 节拍继续收敛 |
| 未配置上述 callback 的其他 HiMsg binding | 保持库默认行为，系统触摸兼容 mouse 正常入队 |
| 队列满或 shutdown | `Enqueue` 返回 false；队列满增加 dropped count，shutdown 不再接收 |
| DIB 创建或 resize 失败 | 原 surface 保持有效，临时 GDI 资源全部释放 |

### 5. Good / Base / Bad Cases

- Good：Setting 移动时复用最后一帧，拖动 native border 时 ImGui 与 swap chain 按渲染管线节拍连续跟随；最大化/还原使用系统 geometry。
- Base：Bar/PPT 合成触摸按 `WM_LBUTTONDOWN/MOVE/UP` 投递，消费者按 Mouse filter 取回完全相同字段；普通 HiMsg consumer 不配置 callback 时仍可接收系统转译。
- Bad：用一个 move/size bool 导致 sizing loop 整段停帧；把 client 内的滚动条当作 resize 区；或直接把目标副屏尺寸写入 primary-based ptMaxSize。
- Good：Draw3 绘制线程只向已请求且就绪的 target present；双窗尺寸与互斥显隐通过 Window Service；Drawpad 以顶层 owned popup 挂到 DrawpadPresentation，根刷新只调用根窗口（带切换或 Setting 改挂时对根补一次，见 canvas-freeze-boundaries.md“Overlay 根窗口置顶”），由 Win32 传播；桌面定格激活发布一次立即的 service refresh，并由唯一 Magnifier coordinator 对该 revision 提交一次减 1 像素 source，不向 Shell 声明全屏。
- Base：隐藏根也能通过 `RequestTopmostRefresh(RootRaiseTrigger::Diagnostic)` 越过同桌面的外部 topmost HWND；绘制态 Setting 作为 Drawpad owned window 随链位于画布之上，选择/穿透态清除 owner 后回到普通窗口层级；owner 提交短暂失败时保持最新期望并周期重试；两种状态下标题栏拖动与主栏按钮的失焦恢复行为一致。Win32 传播后的非根 topmost style 是 owner 树状态，不是节点级调用证据。
- Bad：把 DrawpadPresentation 和 Drawpad 都直接挂到同一个 owner（MagnifierHost），会让 Bar 与 selection-only 表面缺少可传递的 Owner 层级保证；定格按钮直接对某个窗口 `SetWindowPos(..., HWND_TOPMOST, ...)` 或把置顶延迟到定格画面准备完成，会分裂链根置顶所有权或让用户误以为定格加载很慢。

### 6. Tests Required

- ARM64 host MSBuild 完整构建 `InkeysRepo.sln` 的 `Debug|ARM64 /m:1`。
- Headless 覆盖 Surface 创建/复制/移动/resize/合成/加载保存/失败路径和 GDI handle 压力；HiMsg 覆盖过滤、clear、capacity、dropped、shutdown、并发及合成触摸字段往返。
- Message 测试需覆盖 touch signature + touch flag、真实鼠标、笔兼容 mouse、wheel/hwheel 和 XButton；Window 测试需覆盖线程 ID、owner/style（包括 Setting resizable/system styles）、动态创建失败回滚与 stop 后无 HWND/jthread。Setting 纯 helper 测试覆盖 caption/RightHeader/主题/Debug/拖拽互斥、窄宽版本隐藏、八方向 frame 与整个 scrollbar client 区、不同 DPI 的最小尺寸、创建估计/实际边框差一像素时的客户区校正与工作区夹紧、真实 MINMAXINFO 的 max 字段保留，以及 DPI 建议矩形与响应式断点。禁止创建 HWND 的环境使用 `python Tests/run.py --all`，真实拖动/Snap/系统菜单仍需 GUI 验收。
- 静态审查必须确认仅 Move guard 位于 swap-chain create/probe/resize 与 coroutine resume/Present 之前；Size 不经过该 guard，`WM_SIZE` 仍 `QueueResize + Request`。真实 resize 流畅度、Snap Layout、active/accent border 和多显示器 DPI 仍只能在允许 GUI 的阶段人工验收。
- 手工 Z 序、Setting 任务栏/激活、Draw2/PPT/定格/Mag/DPI 回归必须在允许 GUI 的独立阶段执行，不能用静态构建冒充。
- 根置顶无窗口测试调用生产策略，覆盖 band、flags、日志边沿和启动身份判定。回滚保留窗口代次约束，纯层级路径只恢复相关策略。详见 [Overlay 根窗口置顶](canvas-freeze-boundaries.md#overlay-根窗口置顶2026-12-02)。
- Window 测试还需覆盖持久 `SetOverlayTopmost`、独立白板窗口的样式与生命周期，以及 Shell 全屏标记单目标（没有白板时没有 TRUE 目标，白板显示且非最小化时为 TRUE，最小化或隐藏时同一 HWND 发布 FALSE）；fullscreen 不得自行改变 topmost 位。静态审查需确认桌面定格路径不调用 `SetOverlayFullscreen`。
- Window 测试必须分别断言静态与动态创建的 `MagnifierHost -> DrawpadPresentation -> Drawpad -> Bar/PPT` Owner 链（含放大镜宿主缺失时 DrawpadPresentation 为根），并在 Presentation/Primary 互斥显隐切换后断言 Bar 保持可见且 Z 序高于两个 Drawpad HWND。
- 若主栏定格点击建立稳定测试接缝，必须通过 topmost refresh observer 断言 inactive->active 立即发布一次，active->inactive 和 unavailable no-op 发布零次；在当前 Bar 生产文件未进入 headless target 且无注入边界时，以生产分支静态审查和完整 Solution 构建验证，不得只为计数测试扩大公共 API。
- Magnifier coordinator headless 测试必须复用生产事务边界，覆盖单次 source、filter/source/invalidate/redraw/reveal 失败阻断、失败后新 revision 恢复、开启→关闭→开启、准备中取消、Reveal 后迟到取消、PPT/Whiteboard 状态切换、停止/重建生命周期以及 conceal 失败不产生假 visible/applied。排除列表测试需覆盖 null、销毁、跨进程、`WS_CHILD`、重复 HWND、可选 Setting 缺失和下一请求读取新 HWND。
- Window 测试还需覆盖 Setting 初始 owner=null、attach/detach 与重复请求幂等、缺失 HWND 安全失败、独立窗口线程不变、style/ex-style/icon 不变；detach 后断言 owner=null、退出 topmost 链并落到独立 topmost 竞争窗之下。
- Setting owner 状态同步需覆盖失败后 desired/applied 不相等并由 250ms 状态节拍重试，以及“旧请求等待/执行期间发布新模式”最终仍以最新模式为准；若没有稳定失败注入边界，必须以并发路径静态审查、Window Service 失败测试和完整集成构建共同验证，不得扩大公共 API 只为测试内部 token。
- Setting session-state 测试需覆盖主栏按钮三态决策：隐藏状态不受残留 focus 标记影响且总是 ShowAndActivate；可见未聚焦为 Activate；可见已聚焦为 Hide。窗口集成审查需确认两种显示动作都复用 owner-thread `Show(Setting)`。
- 允许创建隐藏 HWND 时，Window 测试需创建一个 ownerless 外部 topmost 竞争窗：验证刷新后根处于期望带区、根越过竞争窗且各 owned 窗保持在其 owner 上方。独立竞争窗穿插时刷新不因排序失败。另验证根保持隐藏、PPT 局部放置和前台／焦点保持。禁止用“刷新后非根没有 `WS_EX_TOPMOST`”判断独立置顶，因为该位可由 Win32 owner 传播。
- RenderPipeline 测试需保留 `Retry` 会再次调度的合同；若没有稳定的 Win32 失败注入边界，PageControl/Draw3 的失败映射通过生产分支静态审查和完整集成构建验证，不得为单测扩大 module 公共 API。
- 手工 Z 序、Setting 任务栏/激活、Draw2/PPT/定格/Mag/DPI 回归必须在允许 GUI 的独立阶段执行，不能用静态构建冒充。白板全屏必须确认任务栏按普通全屏窗让出，且已展开底栏及白板分页栏底边距屏幕底边 `5 DIP`；浮动和折叠主栏保持进入前形态。

### 7. Wrong vs Correct

~~~cpp
// Wrong：逐节点进入 topmost band，并把传播后的 ex-style 当成调用证据。
SetWindowPos(bar, HWND_TOPMOST, 0, 0, 0, 0, flags);
assert((GetWindowLongPtrW(drawpad, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0);

// Correct：根刷新与 PPT 局部提升各有单独入口。
service.RequestTopmostRefresh(RootRaiseTrigger::Diagnostic);
service.RequestPromotePptWindow(pptRole);
~~~

~~~cpp
// Wrong：双画布互为同一 owner 的兄弟，Bar 只能保证高于主 Drawpad。
CreateOwnedPopup(drawpadPresentation, magnifierHost);
CreateOwnedPopup(drawpad, magnifierHost);

// Correct：Drawpad 仍为顶层 popup，但通过 Owner 传递使 Bar 高于两个表面。
CreateOwnedPopup(drawpadPresentation, magnifierHost); // 放大镜宿主缺失时为 nullptr
CreateOwnedPopup(drawpad, drawpadPresentation);
~~~

~~~cpp
// Wrong：业务入口直接操作根 HWND，且定格关闭也重复置顶。
Freeze::Toggle();
SetWindowPos(root, HWND_TOPMOST, 0, 0, 0, 0, flags);

// Correct：只在 inactive->active 后立即提交链根刷新。
const bool wasActive = Freeze::IsActive();
Freeze::Toggle();
if (!wasActive && Freeze::IsActive())
    (void)Window::GetService().RequestTopmostRefreshAsync();
~~~

~~~cpp
// Wrong：桌面定格表面刻意少 1 像素，却仍通知 Shell 它是全屏窗口。
service.SetOverlayFullscreen(true);

// Correct：桌面定格只提交画面和统一根置顶；只有独立白板窗口带 fullscreen 标记。
// Bar 的 inactive -> active 入口：
service.RequestTopmostRefreshAsync();
// MagnifierThread 唯一入口：
coordinator.Publish({ snapshot.revision, snapshot.active });
~~~

~~~cpp
// Wrong：MagnifierThread 之外的线程也抓取并无条件揭开 Host。
UpdateMagWindow();
SetLayeredWindowAttributes(host, 0, 255, LWA_ALPHA);
RequestUpdateMagWindow = 1;

// Correct：业务状态只发布版本；唯一 coordinator 执行并贯穿检查结果。
Freeze::SetStateObserver(PublishFreezeState);
const auto result = ExecutePresent(coordinator, request, operations);
if (result.stage == Stage::Applied)
    coordinator.CommitApplied(request);
else
    Freeze::DeactivateIfRevision(request.revision);
~~~

~~~cpp
// Wrong：从 Drawpad 渲染线程直接修改所属线程状态。
SetWindowLongPtrW(drawpad, GWL_EXSTYLE, style | WS_EX_TRANSPARENT);

// Correct：主 Drawpad 样式不变；目标内容就绪后由 Window Service 互斥切换 surface。
Inkeys::Window::GetService().SetDrawpadSurfaceVisibility(
    Inkeys::Window::DrawpadSurfaceVisibility::Presentation);
~~~

~~~cpp
// Wrong：在各工具入口直接改 owner，或忽略统一同步点的一次提交失败。
SetWindowLongPtrW(setting, GWLP_HWNDPARENT,
    reinterpret_cast<LONG_PTR>(drawpad));

// Correct：统一发布工具意图；状态线程按当前环境解析并提交，直到 Setting 线程回执确认。
PublishSettingOwnerDesiredState(
    !IsComputerInteractionMode(stateMode.StateModeSelect));
// StateMonitoring：没有待处理的工作区交接时
ReconcileSettingOwnerDesiredState();
~~~

~~~cpp
// Wrong：先交给 ImGui，再碰运气处理系统标题栏命中。
if (ImGui_ImplWin32_WndProcHandlerEx(hwnd, msg, wParam, lParam, io)) return true;
if (msg == WM_NCHITTEST) return HTCAPTION;

// Correct：系统拖窗命中先于 ImGui；关闭按钮和正文仍返回 HTCLIENT。
if (msg == WM_NCHITTEST)
    return InSettingTitleBarDragRegion(point) ? HTCAPTION : HTCLIENT;
~~~

~~~cpp
// Wrong：窗口可见就关闭，用户无法从其他窗口把 Setting 召回前台。
if (Setting::IsVisible()) Setting::Hide();
else Setting::Show();

// Correct：只有真实 Setting HWND 已拥有前台焦点时才关闭。
switch (ResolveBarButtonClickAction(visible, focused)) {
case Hide: Setting::Hide(); break;
case Activate:
case ShowAndActivate: Setting::Show(); break;
}
~~~

~~~cpp
// Wrong：目标副屏尺寸可能再次被 USER32 按 primary->target 差额补偿。
limits.ptMaxSize = targetWorkAreaSize;
// Correct：保留系统最大化协议，只写应用自己的最小尺寸。
ApplyWindowFrameMinimumTrack(limits, minimum);

// Wrong：Move 和 Size 共用停帧 bool。
if (interactiveMoveSize.load()) return FrameResult::Idle;

// Correct：仅 Move 复用 compositor 缓存，Size 继续呈现。
if (interactiveOperation.load() == InteractiveWindowOperation::Move)
    return FrameResult::Idle;
~~~

~~~cpp
// Wrong：在 HiMsg 公共实现中全局丢弃系统触摸转译，其他 consumer 会失去默认输入。
if (IsTouchGeneratedMouseMessage(message, GetMessageExtraInfo())) return;

// Correct：仅在自行转译 WM_TOUCH 的 Bar/PPT binding 上选择丢弃系统副本。
spec.messageCallback = [](HWND, UINT message, WPARAM, LPARAM) {
    return IsTouchGeneratedMouseMessage(message, GetMessageExtraInfo())
        ? Message::Reply{ Message::Action::Discard, 0 }
        : Message::Reply{};
};
~~~

低级鼠标 Hook 必须在创建 Hook 的受管 `std::jthread` 中卸载。停止端设置事件，Hook 线程用 `MsgWaitForMultipleObjectsEx` 同时等待事件和消息，不得使用 detached thread 或只依赖 `PostThreadMessage(WM_QUIT)`。

`UiSVGClass` 的原始尺寸 `rW/rH` 必须默认初始化为 `0.0`。默认构造或资源解析失败后，单边 `SetWH` 应稳定返回失败，不能读取未初始化尺寸来推导宽高。

Bar、PPT 与 Setting 共享 RenderPipeline device epoch 和调度线程；Bar/PPT 不得共享 per-window device context/target/ULW，Setting 仍独占 ImGui DX11 swap-chain/RTV/SRV。Draw2 的 `DibSurface` 仍是独立生命周期，不能套用共享 D2D target 规则。

## 独立白板窗口下的窗口层级与设置 owner（2026-12-03）

来源：任务 `12-02-step3-s4-whiteboard-window`（S4c、S4d），父任务决定 D5、D7、D8。白板窗口本身的合同见 [whiteboard.md](whiteboard.md) 的“独立白板窗口与环境切换”，根置顶原语见 [canvas-freeze-boundaries.md](canvas-freeze-boundaries.md#overlay-根窗口置顶2026-12-02)。本节取代此前“白板借用 Freeze／Drawpad 样式切换、白板窗口组最小化与还原、白板 NOTOPMOST band”的条文。

### 1. Scope / Trigger

修改 overlay owner 链、根置顶的环境判定、Shell 全屏标记、设置窗口 owner 的解析与改挂，或桌面覆盖层组的整组显隐时适用。

### 2. Signatures

~~~cpp
enum class SettingOwnerTarget { None, Drawpad, Whiteboard };
struct SettingOwnerIntent { SettingOwnerTarget target; std::uint64_t generation; };
enum class SettingOwnerEnvironment { Desktop, Presentation, Whiteboard };
struct SettingOwnerScene { SettingOwnerEnvironment environment; std::uint64_t generation; };

class SettingOwnerPolicy {
    void PublishTool(bool drawing) noexcept;
    SettingOwnerIntent Resolve(SettingOwnerScene scene) const noexcept;
    bool Begin(std::uint64_t id, SettingOwnerScene destination, SettingOwnerIntent previous) noexcept;
    void PresentationEnded(std::uint64_t id) noexcept;
    std::optional<SettingOwnerIntent> Requested(std::uint64_t id, bool rollback) const noexcept;
    void Finish(std::uint64_t id, bool committed) noexcept;
};

Window::Service::RequestSettingOwner(SettingOwnerIntent) -> CommandReceipt;
Window::Service::RequestDesktopGroupVisibility(
    std::shared_ptr<EnvironmentWindowSnapshot>, bool hide) -> CommandReceipt;
Window::Service::RequestWorkspaceRootRaise(bool presentation, std::uint64_t transaction) -> CommandReceipt;
Window::Service::OverlayRoot() const noexcept -> HWND;
Window::Service::WhiteboardWindowMode() const noexcept -> bool;
Detail::ShellFullscreenState::WhiteboardTarget(Target, bool shown, bool visible, bool iconic) -> Target;
~~~

### 3. Contracts

- **owner 链**：`MagnifierHost → DrawpadPresentation → Drawpad → Bar／四个分页窗`；放大镜宿主缺失时 `DrawpadPresentation` 没有 owner 并成为根。`OverlayRoot()` 按 MagnifierHost、DrawpadPresentation、Drawpad、Bar 的顺序取第一个存在的窗口。独立白板窗口无 owner，不在这条链里。
- **根置顶**：独立白板显示期间（包括事务里已经应用显示的阶段）环境判定为白板，任何来源的根刷新都不对桌面根调用 `SetWindowPos`，结果为 `EnvironmentInactive`，按成功返回。`RootRaiseBand` 对白板环境和不活动环境返回空，不操作。白板失去前台也不抬桌面根。离开白板时由事务在 T5a 以明确的目的环境抬根一次，这是尽力操作。
- **窗口层级强制规则**：层级操作只对根调用，不逐窗调整，不读回 Z 序。带切换或设置窗口刚改挂时对根补一次相同调用（`RootRaiseNeedsSettle`），仍只作用于根。这条规则适用于白板相关的全部改挂路径：进入白板、离开白板、白板窗口重建时的设置窗口改挂。不得为了让设置窗口位于画布之上而读取 Drawpad 或白板窗口的前驱，再把设置窗口插到相邻位置。
- **进入白板时抬一次白板**：修改 owner 不会重排已有顺序，选择态设置窗口原本没有 owner，改挂后仍在刚显示的白板之下。T5a 改挂得到确认后，在白板窗口线程对白板这个根调用一次 `HWND_TOP`（`SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE`，不能带 `SWP_NOOWNERZORDER`），由系统把设置窗口带到上面；白板重建在候选 `PrepareCommit` 中同样处理。调用失败只记警告。它不激活窗口，用户已切到其他程序时白板不会越过去。由 `app/setting-owner-whiteboard-selection-*` 覆盖。
- **Shell 全屏标记**：只标独立白板窗口。显示且非最小化时为 TRUE，隐藏、最小化、销毁时为 FALSE；T3 显示后即发布，不等 T5b。白板窗口被激活或任务栏重建时重申当前状态。桌面根、Drawpad、设置窗口和其余窗口一律不标记，桌面定格也不标记。标记首次失败记 Warn，恢复记 Info。
- **设置窗口 owner 三态**：意图为 `Whiteboard | Drawpad | None`，带环境与目标代次。解析规则：白板环境为白板窗口；桌面／PPT 的绘制态为 Drawpad；桌面／PPT 的选择或穿透态没有 owner。
  - 工具切换只发布工具意图（`PublishTool`），由状态线程按当前已提交的环境解析并提交。环境切换事务进行中不提交工具引起的改挂，工具切换不得覆盖事务结果。
  - 事务在 T2 前登记意图（目的环境、目标代次、T0 的实际 owner），只在 T5a 应用，并等到 Settings 线程的回执确认后才退下旧组；回滚时改挂回 T0 的 owner。事务提交则记为已应用，回滚则清空已应用记录，由下一次工具协调重新核对。
  - 改挂命令在 Settings 线程执行，按 owner 角色的 HWND 与代次核对身份，过时代次的请求被拒绝；白板窗口重建期间可以按候选代次指向候选窗口。写入失败或读回的 `GW_OWNER` 不符时恢复原 owner 与原置顶状态。
  - 命令完成时设置窗口的置顶状态必须与新 owner 一致：挂到置顶画布时进入置顶带，挂到白板窗口或清除 owner 时回到普通带。两者不一致时先解绑、再切换、最后改挂，见 [canvas-freeze-boundaries.md](canvas-freeze-boundaries.md#overlay-根窗口置顶2026-12-02)。
  - 放映在事务中途结束时，目的环境由 PPT 改为桌面，owner 按桌面工具重新解析，回滚用的 owner 不变。
- **层级保证的范围**：“设置窗口高于两个桌面画布”的合同只适用于 Drawpad-owned（绘制态）分支。选择态的无 owner 分支沿用既有合同：回到普通带，位于竞争置顶窗之下，不加层级保证。白板环境下设置窗口是白板窗口的 owned 窗口，随 owner 处于普通带。
- **桌面覆盖层组整体隐藏**：进入白板的 T5a 把 MagnifierHost、DrawpadPresentation、Drawpad、四个分页窗和 Bar 逐个隐藏，不隐藏外部 PowerPoint，也不隐藏设置窗口；离开白板的 T3 按快照恢复。隐藏期间 `Service::WhiteboardWindowMode()` 为真，这些角色的 `Show`、非隐藏的画布显隐切换、显示型窗口候选和工作区 Prepare 被拒绝。
- **已删除的旧机制**：`EnterWhiteboardWindowMode`／`LeaveWhiteboardWindowMode`、`ApplyWhiteboardActivationStyle`、白板 NOTOPMOST band、`MinimizeWhiteboardWindowGroup`／`RestoreWhiteboardWindowGroup`、`whiteboardGroupMinimized_`、Shell 全屏的多目标解析、Freeze 窗口及其上的白板消息分派。

### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 白板显示期间的周期刷新或 Setting 触发的刷新 | 不调用根 API，结果为 `EnvironmentInactive`；设置窗口不因此进入置顶带 |
| 没有白板窗口 | Shell 没有 TRUE 目标 |
| 白板最小化或隐藏 | 同一白板 HWND 发布 FALSE，补偿迟到的旧 TRUE |
| 进入白板的 T5a | 设置窗口 owner 为白板窗口，保持可见、位置不变，位于白板之上（`enter T5a keeps visible setting above whiteboard`） |
| 还原白板 | 白板不越过可见的设置窗口（`restored whiteboard stays below visible setting`） |
| 离开白板的 T5a，绘制态 | owner 为 Drawpad，设置窗口高于两个桌面画布（`leave T5a keeps visible drawpad-owned setting above both canvases`，环境敏感，见 whiteboard.md“S4 已知事项与未验证项”） |
| 离开白板，选择态 | owner 为空，普通带，不加层级保证 |
| 事务进行中切换工具 | 不提交改挂，事务结果保留 |
| 过时代次的改挂请求 | 拒绝，owner 不变 |
| T5a 改挂失败 | 事务回滚 C，owner 恢复为 T0 值 |
| 放大镜宿主缺失 | `DrawpadPresentation` 无 owner 并且是根（`absent magnifier leaves presentation ownerless and makes it the overlay root`） |

### 5. Good / Base / Bad Cases

- Good：设置窗口打开时进入白板，它先改挂到白板窗口并得到确认，桌面组才隐藏；全程可见、位置不变、不抢焦点。
- Base：没有打开过白板时，窗口结构与根置顶行为同桌面／PPT 合同，Shell 没有全屏目标。
- Bad：改挂后读取 Drawpad 的前驱并把设置窗口插到相邻位置（逐窗调整并读回层级，该做法已被裁定撤回）；白板显示期间继续周期抬桌面根；对 Drawpad 或桌面根标记全屏；让工具切换在事务中途覆盖 T5a 的改挂。

### 6. Tests Required

- `python Tests/run.py --all`：`CheckWhiteboardWindowState` 里的设置 owner 三态、工具重发、事务回滚与代次变化；Shell 全屏单目标断言组；根置顶策略的 `EnvironmentInactive` 分支。
- `platform/window`：白板显示时桌面根不执行抬升；逐个检查桌面组成员的显隐；可见设置窗口的 owner；上表的命名断言；有、无放大镜宿主两组 owner 链。
- `app/draw3-whiteboard-window`、`app/bar-state-mode`。
- 设置窗口在切换环境时保持可见、位置不变且在新画布之上，需要实机确认，尤其是装有常驻置顶程序的机器。

### 7. Wrong vs Correct

~~~cpp
// Wrong：改挂后逐窗摆放，并依赖读回的层级。
HWND above = GetWindow(drawpad, GW_HWNDPREV);
SetWindowPos(setting, above, 0, 0, 0, 0, flags);

// Correct：改挂由 Settings 线程确认；需要规整时只对根请求，白板环境下不请求。
auto receipt = service.RequestSettingOwner(intent);
// 桌面／PPT 绘制态，设置窗口刚挂到 Drawpad：
(void)service.RequestTopmostRefreshAsync(RootRaiseTrigger::Setting);
~~~

## Win32、DPI 与坐标

`【直接确认】` `Inkeys.Window` 统一维护窗口线程、owner、style、消息与置顶状态；旧 `IdtWindow.cpp/.h` 仅暂存不编译。`IdtMain.cpp`、`IdtDisplayManagement.cpp` 仍初始化系统版本、DPI 和显示器状态。

`【合理推断】` 修改尺寸、命中或窗口显示行为时，应追踪目标窗口实际使用的逻辑/物理坐标、显示器原点、DPI 缩放、分层窗口脏区及 mouse/touch/RTS 坐标转换；不要仅在创建点修改 style 后假设维护线程不会覆盖它。

## 建议验证范围

以下是由当前多后端结构推导的建议，不代表仓库已有正式测试政策：

- 目标窗口创建、显示/隐藏、缩放、透明边缘和退出；
- Bar 的脏区、静止 CPU 与 D2D 失败路径；
- 设置窗口的 DX11 resize/遮挡、hide/show/stop 资源清理，以及 SRV 图片颜色/透明度；
- 画板的基础层、活动笔画、撤销/恢复和 PPT 换页合成；
- UI3 Bar 是唯一悬浮栏路径；不得把 UI2 源码重新加入产品回归矩阵。


### Setting WinUI 3 全页设计与字体合同

#### 1. Scope / Trigger

修改任何设置页面、导航、SettingsRow、控制文本、滚动条或 ImFluent 本地图标扩展时适用。全量实际页面统一设计；HWND/DWM 边界另遵守窗口合同，不新增触摸/动态脏区。设置导航及正文动画复用软件现有动画开关和速率，不新增持久化字段或调度线程。

#### 2. Signatures

```cpp
namespace Inkeys::UI::Setting::Design {
struct NavigationState; // desktopCompact / narrow / overlayOpen
ShellGeometry ResolveShellGeometry(float widthDip, float heightDip, const NavigationState&);
RowMeasure MeasureRow(float width, float actionWidth, float actionHeight, bool hasIcon = true);
RowGeometry ResolveRowLayout(const RowMeasure&, float textHeight);
MultilineRowGeometry ResolveMultilineRowLayout(const RowMeasure&, float titleHeight,
    float descriptionHeight, float inlineDescriptionHeight, float reveal);
void ConfigureRowAnimations(float delta, bool enabled, float rate);
ImFontConfig HarmonyFontConfig(float rasterizerDensity);
float TextHeight(const char*, float widthPixels, ImFluentTextStyle);
void TextAt(const char*, ImVec2, float widthPixels, ImFluentTextStyle, ImU32);
HomeAction RenderHome(const HomeContent&);
void RenderEdidCard(const char* text);
void BeginDragScrolling(const NavigationState&); // NewFrame 后、任何窗口首次 Begin 前一次
void ApplyDragScrolling(const NavigationState&); // 本帧 UI 提交后仅捕获/释放
GeneralEvents RenderGeneral(GeneralDraft&);
}
```

#### 3. Contracts

- 【2026-11-15 已由 [settings-navigation.md](settings-navigation.md) 取代：侧栏改为十一个根入口，通用只保留基本/外观与动画/状态指示器/桌面快捷方式，其余子页迁至窗口与显示器、按键与快捷键、日志与配置；以下为历史描述】NavigationState 的宽窗偏好与窄窗 overlay 分开；Resize 不覆盖 desktopCompact，窄窗展开不改 content rectangle。248/48 DIP pane、900 DIP 阈值和 x=24 图标轴保持；普通行36 DIP、图标16 DIP、menu/footer inset 4。顶部汉堡/主页/语言固定；汉堡默认透明无边框，局部将Fluent Button hover/held填充映射为当前palette的subtleHover/subtlePressed，保留真实按钮颜色动画、ID、键盘焦点与开合逻辑，不改全局普通按钮色。中段六个根入口按通用/绘制/插件/组件/实验/版本独立child滚动；通用包含基本/外观与动画/行为与安全/存储与配置/快捷键五个子页；展开树与紧凑浮层的数量、完整高度、命中和滚动均取同一 GeneralSectionCount，子项缩进24 DIP，底部社区/普通蓝字赞助/重启/红色关闭固定。三处1 DIP细线替代分组标题；Debug使用标题栏Bug图标入口，Feedback使用其左侧反馈图标；二者均不在侧栏绘制/预留行，进入时立即清除旧侧栏选中条。ResolveNavigationPaneGeometry先测固定行/分割带，再分配中段；超短pane不得顶部/底部重叠，fits=false时超出区域受窗口裁剪，实际可达性边界另记。
- RowMeasure/RowGeometry 使用 DIP，TextHeight/TextAt 接收物理像素宽；最终绘制统一乘 FontScaleDpi。设置卡片默认标题＋完整多行说明，action 按实际宽度靠右。按当前内容宽度及 action 自然宽度动态判断文字预算：说明区不足280 DIP时采用标题/action在上、说明下方通栏，返回行内保留16 DIP余量；标题区不足160 DIP时沿用极窄控件换行。以上是项目预算，不是WinUI官方断点，不以控件数量/固定单行判断代替测量，不缩小字号、截断或默认折叠完整说明。长文行高由实际字体测量而来；测量不运行 action，一帧只在实际控件绘制时产生事件。
- 多行说明布局的补间使用当前ImGui窗口与稳定行ID的StateStorage，随context释放；复用NavigationTween、160ms/已有动画速率和设置帧时钟。先使说明下移避开操作，再扩宽；反向先收窄再上移。首次出现按当前预算直接到位，缺席/隐藏后首帧不累计休眠时间，关闭动画即时到位。卡片及下一行的真实ItemSize包含当前换行包络；说明行数随真实宽度离散变化，不靠裁切换取高度平滑，不绘制两套可交互控件或增加配置/线程。置顶间隔完整说明常驻同一卡片，不另设“详细说明”展开块。
- 新字面按内嵌 HarmonyOS 1213/1000 度量校准，字号与行高分别管理（12/16、14/20、28/36）。基线补偿必须通过实际 glyph/DrawData 验证；不能把 ExtraSizeScale 当行高。TextHeight/TextAt 共用相同换行与行距逻辑。
- 旧 ImFontMain/Strong 保留给标题栏边界；校准 regular/strong 和独立 icon face 常驻同一 atlas/session，全部内容页和导航使用统一文字角色，离开内容区后恢复原角色。禁止重新引入按页面分支选择旧字体。正文/说明/标题保持14/20、12/16、28/36，字面按1.213×TextOpticalScale（当前0.97）校准；控件文字单独使用ControlText（当前13/20）。
- 所有普通控件通过 Design 的13 DIP字体wrapper；ButtonWidth与默认Button/AccentButton使用同一天然宽公式，显式尺寸仍由调用者决定。ButtonGroupRow先测各按钮自然宽，再按可用预算换行且每行靠右；Action只在实际绘制时执行。赞助复用普通NavItemEx背景与输入，文字和图标均用与选中条相同的AccentFillDefault亮蓝主题色，选中条统一处理，关闭只覆盖浅深主题criticalText语义色，保持普通背景交互。
- 调试页“控制台输出”完整迁入TouchArea/PptCOM/Draw3/Haptics/Cursor五项，原国际化/稳定ID/字段/FIFO保存保持，IDT_RELEASE不隐藏入口或五项；实验页其余条目及其他诊断宏保持。下方RenderEdidCard接收同一Display快照生成的完整诊断文本，保留拓扑和所有监视器字段及不可用原因；按实际内宽、字体换行和padding确定完整高度，不被父可见区域限制成内部滚动框。卡片与当前主题一致，内部ScrollMax为0，超屏由整页滚动承载；宽度/倍率/文本变化重新测量，快照不可用在卡片内提示。
- Page/Section/SettingRow/Details/Card/Notice/NavigationRow共用文本行框和尾部占位，旧34%操作列禁止恢复。PPT两组缩放等独特内容可专用组合，但仍使用公共控件和真实action测量；缩放按发布行为即时应用、松手保存，同步方向只由本帧真实编辑或加入同步事件决定，不以尚未保存的 Record 值推断。插件详情各自用稳定子页ID保存滚动/展开状态。
- 滚动条由ApplyScrollbars集中设置：8 DIP完整命中轨道、2 DIPpadding、透明背景和低对比灰thumb，hover/drag增强；每次从DIP重算，不能反复ScaleAllSizes。SetAccentColor后再覆写项目token。设置全部实际竖直滚动宿主共用本地Begin部署，导航、可滚Card/Details/flyout/Combo的原生ScrollbarSize和thumb三态alpha按window Storage显隐进度过渡；正文stableBodyLayout使用完整轨道并由既有gutter补偿，thumb独立按页面入场时序渐显，见[setting-motion.md](setting-motion.md)，真实溢出决定目标，复用160ms/现有动画开关与速度。正文、导航中段、可滚Card/Details/flyout/Combo必须在items提交前获得同一可用宽和裁剪；固定顶部/底部不变。侧栏native右padding已有4 DIP，不能再叠加RowGap；导航中段出现滚动条时，行右缘距滑块（轨道内缩ScrollbarPadding）留4 DIP，与左侧距窗口边一致，按钮、父项箭头和内联子项的真实绘制/命中都不进入轨道。展开宽度由 `UpdateNavigationOpenWidth` 按当前语言实测标签取 248–320 DIP，展开侧栏与折叠浮层共用；开合动画中行宽不足以把父项箭头放在 40 DIP 图标区右侧时不画箭头也不缩窄父项，其后 40 DIP 内淡入。消失尾帧保留渐退宽与无输入装饰，最终零留白；反向从当前值续接，关闭动画立即归位，不强制常驻条、不重复扣轨道、不产生横条。native child装饰可写parent DrawList，不能靠事后改全页顶点或只读child DrawList实现显隐；退出thumb只做必要常数几何处理，避免全顶点扫描。本地Begin只备份/恢复ScrollbarSize、ScrollbarPadding和三态颜色实际字段，不夹用跨Card/Details vendor Begin/End的Push/Pop栈；Details scope须在content回调前恢复，防止嵌套条进度相乘。
- 设置内容拖动由BeginDragScrolling/ApplyDragScrolling分阶段接入当前ImGui1.92.7：首次按下在控件提交后确定唯一实际可滚宿主；已取得overlay捕获后于NewFrame后、宿主首次Begin前投递ScrollTarget，使用上一帧有效态与稳定ID校验，让正常Begin同帧更新Scroll/cursor/clip/items/DrawData及蓝条。不能在帧末才投递持续位移或Render后挪顶点；无输入快速返回，持续捕获不重复ButtonBehavior/FocusWindow或全窗口遍历，不引入Win32触摸适配、默认惯性或额外滚动补间。父子只消费一次物理MouseDelta，边界/低速累计/外部scroll目标与反向重基准须验证。主页真实features/common链接Card与长列表Selectable可登记稳定item/host作为内容拖动候选，使用ImGui原有拖动阈值，轻点保留动作、超过阈值转移capture并取消该次点击；Slider/InputText及native scrollbar保持控制权。storage键以稳定window seed计算，不随当前PushID栈变化。固定NoScrollWithMouse、NoMouseInputs、tooltip、隐藏/未提交及关闭Popup排除，精确PopupId和导航关闭/释放/正文门禁保持；整个ImGui外未归属Down移入不强制捕获。状态随context释放，不保留跨session裸window指针。旧ScrollWhenDraggingOnVoid仅为已提交历史基线，本轮用户已授权优化，不能用其ChildWindows fallback与不可改正文限制替代完整主页回归。
- 【2026-11-26，`11-26-setting-scroll-inertia`】拖动滚动实现与 `##drag-scroll-*`/`##scrolldraggingoverlay`/`##content-drag-button` 键协议集中在 `Setting.Scroll.{h,cpp}`（`Design::BeginDragScrolling/ApplyDragScrolling/AllowContentDrag` 签名与调用点不变；`ScrollbarStyleScope` 经 `Scroll::ConsumePendingScroll`、`BeginScrollChild(resetToTop)` 经 `Scroll::ResetWindow`）。鼠标（`io.MouseSource==Mouse`）不再按住内容拖动滚动，只用滚轮与滚动条；触摸/笔抓取规则不变。触摸/笔松手按 100 ms 窗口一阶最小二乘估速（优先设置 Pointer 轨迹的输入时间戳，按按下位置与设备绑定接触；无轨迹回退帧采样），停住超过 80 ms 再松手不起惯性；惯性为 WinUI3 `PositionInertiaDecayRate=0.95` 的指数衰减，按 `ImGui::GetTime()` 解析计算，位置与回弹存入窗口状态、由宿主本帧 Begin 时投递；滚轮、他人原生目标、滚动条、宿主未提交、帧间隔超过 250 ms、会话输入重置（`Scroll::Cancel`）即停。惯性速度高于 120 DIP/s 时的按下由滚动覆盖层接住，不激活下方控件（触摸/笔可继续拖动，鼠标只停住），弹层外按下仍走原生关闭。内容在边界硬停，越界量×0.5 封顶 30 物理像素（`UpdatePanningFeedback` 文档上限）作为整窗位移：渲染线程 `Scroll::TakePanningFeedback` → 邮箱 + `WM_APP+0x533` → 设置窗口线程按系统目录加载 uxtheme `Begin/Update/EndPanningFeedback`；惯性撞边界一次回弹；API 缺失或 Begin 失败时不累计越界量。反馈期间与回位动画期间（最长 1 秒，或到达原位/用户开始移动缩放为止）`WM_MOVE` 只记录反馈前的原位；隐藏/销毁/取消/DPI 变化直接回位。参数见 `Setting.Scroll.h` 常量。
- SetIconFont/DrawIcon 与 NavItemEx 是有 UPSTREAM 记录的 ImFluent 小扩展；图标在固定槽内按实际墨迹居中并取整到像素，不混入正文基线。Fluent System Icons 的 glyf 头把 xMin/yMin 写成 0，stb_truetype 的 ImFontGlyph X0/Y0 因此比墨迹多出左下留白，不能用它居中；统一用 `ImFluent::GetGlyphInkBounds`（读字图集像素并缓存）取墨迹范围，标题栏按钮的尺寸适配同样以墨迹为准。
- ImFluent共享颜色动画在RGB插值时按两端alpha加权，最终仍返回普通RGBA供现有绘制混合；不能把透明黑/白端点的无效RGB直接参与可见色插值，也不能靠关闭动画或改浅目标色规避。持久化起点/目标与累计时间，不能将每帧取整后的U32反复反馈作为下一步起点；必须有限到达准确端点，防止30–240Hz下残留叠色。保持原时长/状态/目标，UPSTREAM记录本地补丁；回归须用真实控件连续帧DrawData合成取样，覆盖导航/按钮/Combo主体和选项、进出/按下/弹层重开/主题切换。
- Setting用户倍率松手应用后只投递私有ensure-minimum消息；HWND所属线程用最新倍率、既有720×520逻辑minimum及实际outer/client差值，只必要时扩展普通窗并夹紧workarea，不改公开接口、owner/style、最大化几何及原DPI建议路径。最大化/最小化时仅由HWND线程保留pending，恢复普通窗后一次投递重试。工作区小于逻辑最小尺寸时存在物理容纳限制，不能把无窗口几何通过当作全部固定项实机可见。
- SettingRow 必须用真正 item（Dummy/ItemSize）登记完整卡片和尾部 gap；仅 SetCursorScreenPos 到下一行会在 ImGui 1.92 的末项 End/EndChild 时触发边界断言。最终 cursor 必须与 ImGui ItemSize 使用一致的物理像素取整，避免 1.875 等分数倍率下半像素越过 CursorMaxPos。
- 分层导航使用稳定复合目的地，旧Configuration/HotKeys分别映射通用Storage/Interaction，PageId编号不变。新会话子列表默认折叠（groupReveal同步为0）；父行点击在开合间切换，展开时进入最近子页（首次Basic），收起只保留当前正文/最近子页且不重启正文淡入；窄窗父行展开保留overlay，真正选择叶页才关闭overlay。箭头只切展开；紧凑父项首次进入、再次弹出子项；Hide/Show不清空已选择的展开偏好。浮层优先下方、夹紧客户区，关闭点击和鼠标释放期间保持输入屏障，焦点回父项；固定区不随中段滚动。无窗口菜单外点击测试必须确认真实点击点在浮层之外，并断言业务值、目的地、最近子页和导航次数都不变，不能只看菜单关闭。
- 导航/子列表/浮层/正文/选中条由设置渲染线程推进；动画进度按dt/duration累计，速率中途变化不得回跳，反向从当前可见值开始。同一选中锚点的滚动/布局位移必须同步平移标记坐标与正在运行的补间，不重置进度；真正选中锚点切换才重定向过渡。Debug选中时不绘制侧栏蓝条，并清除旧item/window锚点、停止X/Y补间；返回普通页的首个锚点直接Reset归位，之后普通页之间继续既有切项动画。标题栏点击Debug复用导航流程并关闭overlay/flyout，重复点击不重启切页；Debug页后续可重新展开导航，不能在每帧同步目的地时强制关闭浮层。选中条保持3×16 DIP，用上下半宽圆弧形成完整圆头；ImGui PathRect会将窄条圆角钳制到半宽减1px，不能只设置半宽radius；圆角几何和浅深主题赞助图标/文字颜色用实际DrawData验证。隐藏/跳过绘制后的首帧时钟重基准，低帧率仍按限幅dt推进。子列表动画按实际裁剪与几何命中，正文只运行一套控件并对实际顶点alpha淡入，不混改RGB。
- 设置滚动宿主在 Begin 前恢复状态时，所有窗口级 storage/capture 键必须以 `ImHashStr(label, 0, window->ID)` 派生；离页闲置后 ImGui GC 会清空 IDStack，不能提前调用 `window->GetID`。无窗口回归需让真实主页/基本页经历 native memory compaction，再分别验证普通返回和 resetToTop 返回。Combo 已展开时允许点击自身入口及箭头收起，但仍按真实 HoveredWindow 隔离被浮层覆盖的控件；弹层外按下不能先被内容滚动捕获，应留给 ImGui 原生关闭及焦点流程。
- 通用各子页仅处理可见控件事件，隐藏字段不从缓存写回。路由切换完成已有滑块待提交值，沿用实时预览/松手保存/FIFO。各子页和插件详情分别用稳定ID保留滚动。
- GeneralDraft 是 UI 副本，事件由 Setting.cpp 原 coroutine/FIFO 宏域处理。主栏倍率实时通知并松手保存；设置倍率松手才重建字体；置顶/安全模式仍保存原索引并发原运行时通知。页文件不得直接照抄被宏重定向的 ShellExecuteW/WriteSetting/RestartProgram 名称。
- 【2026-11-15 已由 [settings-navigation.md](settings-navigation.md) 取代：侧栏改为十一个根入口，通用只保留基本/外观与动画/状态指示器/桌面快捷方式，其余子页迁至窗口与显示器、按键与快捷键、日志与配置；以下为历史描述】通用/基本按操作模式、图标排列、启动排序；选择/穿透的完整说明使用现有浅深主题蓝色信息卡，选项行独立；图标顺序和展开方向同属图标排列。外观与动画按动画、光源、缩放分区，启动加载动画保持独立并仅影响下次启动，不随一般动画开关隐藏；主栏倍率使用 `Zoom2`。行为与安全按自动收起、窗口行为、安全与恢复排序，自动收起公共规则置于分区顶部。快捷键为第五个独立子页，按全局操作、批注编辑、辅助操作分组；旧 PageId::HotKeys 必须重定向到 GeneralSection::Shortcuts。GeneralDraft/GeneralEvents 统一传递页面数据与一次交互事件，业务通知及冻结写盘仍留在 `Setting.cpp` 的 FIFO 宏域。绘制页和实验页的设置归属不变。
- Home 所有入口连接真实路由/原外链；非简中 Community 的主页 GitHub discussions 与 footer en.inkeys.top/community.html 差异保留。教程展开使用既有图像纹理；不虚构教程 URL。

#### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 宽窗手动收起 → 窄窗 → 宽窗 | 恢复手动收起，不被自动模式覆盖 |
| 窄窗打开/关闭 overlay | 正文位置和宽度不变，点击遮罩/Esc/选项可关闭 |
| 长说明 / 英文按钮组 / 小内容预算 | 动态采用行内、下方通栏说明或极窄控件换行，完整文案和 action 不重叠且 action 右对齐 |
| 说明切换 / 扩宽中反向 / 关闭动画 / 缺席恢复 | 从当前值续接，文字完整可见且不覆盖操作；下一行占位跟随当前文字包络，动作每帧一次 |
| 校准字形超过原名义 FontSize | 使用明确行框；旧页继续原 face，不把新校准全局套进旧 TextWrapped |
| 最后一张 SettingRow 后直接 EndChild | 无 SetCursor 扩边断言，滚动范围包含整卡与尾 gap |
| expander 标题过长或 body 被裁剪 | 标题不占用 chevron，完整标题可获知，Begin/End 栈匹配 |
| 页面重排但无交互 | 不写盘、不发送业务事件 |
| 普通页 → Debug → 普通页，含动画中途切换 | Debug无侧栏蓝条；返回蓝条首帧直接归位，随后正常切页动画保留 |
| EDID卡片文本超过视口 | 卡片容纳完整换行文本且内部无滚动；整页可滚动，宽度/字体/数量变化重新测量 |
| 侧栏中段溢出/折叠/resize | 自动条与当帧真实按钮命中留间距，普通/父箭头/子项一起避让；轨道有实际滚动且不路由，紧凑glyph/focus与固定区正确 |
| 鼠标/触摸来源按住内容拖动 | 真实Home/Card/Combo轻点与拖动仲裁正确，稳定capture单宿主；持续输入同帧实际Scroll/items/顶点同步，低速/反向/边界/释放及Popup门禁正确 |
| 竖直条显隐/快速反向/动画关闭 | 实际width和thumb alpha连续过渡，4DIP间距及真实hit/clip正确，退出无输入且最终无留白；全部竖直宿主与动画速率变化覆盖 |

#### 5. Good / Base / Bad Cases

- Good：320 DIP 内容预算中长文自动增高，按钮组在下一行靠右；鼠标拖动倍率只实时更新对应 UI，松手保存。
- Base：960×700 默认窗的全部实际设置页使用统一行和控件；PPT复合缩放、版本与长详情等特殊布局保留业务逻辑。
- Bad：只放大字体再为每张卡移动 cursor，或在独立页面编译单元直接调用原宏同名的写盘/Shell 函数。

#### 6. Tests Required

`RunSettingDesignTests` 复用实际 Design/Typography/Controls 和 ImGui/ImFluent CPU core，无 HWND、无 DX11 backend。多行说明回归用实际简/繁/英资源、浅深主题和六倍率连续帧，包含真实滑动条、按钮加下拉框、较高自然宽换行组及下一张卡片。说明顶点在action回调入口截取；Combo箭头也使用TextSecondary，不能在整卡结束后仅按颜色采样冒充说明字形。覆盖导航往返与 overlay、真实中英文测量、action 右锚/重排、SC/TC regular/bold 字形与多行 TextAt 顶点、NavItemEx 图标轴、真实控件 DrawData、末项 SettingRow 后 End。动态 atlas 纹理仅在 CPU 测试中模拟完成，不将测试纹理 ID 传入产品。EDID卡片回归须验证首次帧、文本/宽度变化及超视口完整高度、内部ScrollMax为0和整页滚动；字形采样同时限定实际TextPrimary颜色与字体纹理，纹理化抗锯齿卡片边框不能仅按非whiteUV当作字形。完整 Solution Debug|ARM64 后运行 `python Tests/run.py --all`，仍不声称验证了实际 DX11 呈现或窗口交互。

新增内容拖动/竖直条回归使用生产BeginDragScrolling/ApplyDragScrolling、RenderHome、RenderNavigationPane及本地滚动Begin/Combo/Details，观察真实ScrollbarRect、ItemBounds、thumb DrawData、Scroll/ScrollTarget、ActiveId/key owner和输入队列。Mouse/TouchScreen经既有ImGui输入队列，不声称实机触屏已验收。覆盖三pane模式/浅深/倍率/动态显隐与边缘稳定性、轨道及gap不路由、正文AutoResize与双range/fixed child、flyout/长Combo/已关闭Popup/释放屏障、主页header/hero/features/common/author跨child拖动和真实轻点业务、低速位移/上下界/快速反向/离窗/释放、Slider/Input/native轨道所有权，以及生产root flags。动画必须取实际DrawData alpha和item可用宽全过程，不能只查style值；性能用真实基线与当前输入到绘制帧对照及准确CPU采样，绝对耗时不作脆弱门槛，不因测到ScrollTarget就声称视觉已更新。不得在headless添加产品没有的NoMove或复制算法替身声称通过。

#### 7. Wrong vs Correct

```cpp
// Wrong：只移动 cursor，末项后结束 child 会触发 ImGui 1.92 扩边检查。
ImGui::SetCursorScreenPos({origin.x, bottom + gap});
// Correct：先登记真实占位，测量和滚动边界都包含整行，再排放内容。
ImGui::Dummy({width, rowHeight + gap});
```


### 全页视觉验收授权边界

默认遵守当前任务最新的窗口操作授权。2026-09-07 的 Computer Use 许可已被 2026-10-11 用户“不要 Computer Use、可以启动窗口测试”的要求覆盖；本轮仅允许命令行原生窗口测试，不扩大到登录/解锁或无关系统操作。使用记录 PID、可执行路径和启动时间的独立测试副本保留原用户配置，输入及截图前检查 owner、桌面解锁和遮挡；锁屏时请求用户解锁，不绕过锁屏。构建和 CPU 测试通过不能代替整页 D3D 视觉验收。

设置入场/资源呈现测试必须经正常 Bar Setting::Toggle→Show 业务入口；裸 Win32 ShowWindow 只改变 HWND 可见性，不推进会话 ShowSerial，不能代替正常打开。Bar 普通鼠标位置取 GetMessagePos，单独 PostMessage 的 client lParam 不等价真实鼠标点击；DX11 的 PrintWindow 空白也不能单独证明产品白屏。日志无错误且 epoch 稳定仅证明本次正常路径未复现失效，不等于实际 DeviceRemoved 恢复或 Win7 实机通过。

### Setting 实时浅深主题合同

#### 1. Scope / Trigger

修改 Setting 主题按钮、颜色、标题栏主题接线或主题偏好持久化时适用。用户于 2026-09-07 批准本范围；该偏好只影响设置窗口，不跟随或修改 Windows/Bar 的主题。

#### 2. Signatures

```cpp
ThemeMode ResolveThemeMode(bool settingDarkMode) noexcept;
const Design::Palette& Design::PaletteForTheme(bool darkMode) noexcept;
const Design::Palette& Design::GetPalette() noexcept;
bool Design::IsDarkMode() noexcept;
void Design::ApplyPalette(bool darkMode);
// main.json：UI.Setting.DarkMode
IdtAtomic<bool> Inkeys::config.UI.Setting.DarkMode{ false };
```

#### 3. Contracts

- 设置主题保存在 `main.json` 的 `UI.Setting.DarkMode`，严格接收 JSON bool，缺项或非 bool 回退 false。
- 标题栏主题按钮占独立 32 DIP client 区；实际点击时切换偏好、经 `QueueConfigWrite()` 冻结配置并入 FIFO、递增 theme serial 请求 Settings 帧。空闲绘制不写盘；主题变更不递增字体重建 serial。
- 渲染线程在帧边界、PushFluentStyle 前应用 palette：先 ImFluent preset、再 SetAccentColor、最后项目颜色和滚动条。字体绑定、DPI/main 倍率、atlas/纹理/设备保持不变；不调用 ScaleAllSizes 累乘。
- AppBase/Card/Text 等旧具名 token 引用稳定的 activePalette 成员，控件默认参数在调用时读当前颜色。Notice 四种状态、弹层、选区、表格、滚动条和主页插画均用共享 palette；原教程/赞助图片不重着色。
- 渲染线程以 PostMessage 发送不可变明暗/颜色值；HWND 线程设置 DWM caption/text/border/dark 属性和可选 backdrop。材质能力变化只发布 backdrop 状态并请求样式帧；不得在持有 ImGui IO mutex 时同步跨线程调用窗口样式消息。
- 初始应用前读取 theme serial 快照，应用后只消费该快照，避免窗口线程期间发布的 backdrop 变更被吞掉。自绘标题栏填充永远不透明，根背景透明仅由实际 backdrop 成功状态门控。

#### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 旧配置无字段 / null / 数字 / 字符串 | false，保持旧版浅色默认 |
| 明确 bool true / false | 下次启动分别为深色 / 浅色 |
| 用户点击主题按钮 | 下一帧全页换色，只入队一次配置快照 |
| Windows 主题消息 / 普通 resize | 保持用户主题，不重建字体 |
| DWM 属性或 backdrop 失败 | 继续自绘当前主题；材质失败使用不透明 Solid |
| 配置写入失败 | 当前进程主题仍生效，下次启动按磁盘结果恢复 |

#### 5. Good / Base / Bad Cases

- Good：同一常驻 ImGui session 浅→深→浅，按钮、说明、弹层、标题栏和首页同步换色，文本度量不变。
- Base：新安装或无该键时初次打开仍浅色，窄窗口保留标题栏主题入口。
- Bad：只换页面底色，或从 Windows 主题消息覆盖用户偏好；用重建 atlas/device 实现换色。

#### 6. Tests Required

RunSettingDesignTests 在六倍率中执行浅→深→浅，检查真实 Header/Button/TextBox/Combo/Notice 的顶点颜色、滚动条透明轨道、字体绑定/文本测量/atlas 地址与数量保持；RunSettingSessionStateTests 覆盖 bool 解析及主题按钮与拖拽/caption 的互斥。配置真实读写入口须静态审计，不能在测试中复制解析式冒充集成验证。实机另验按钮点击、弹出层、重启偏好和 DWM 状态，未执行必须明确记录。

#### 7. Wrong vs Correct

```cpp
// Wrong：强调色调用重建 preset，覆盖刚设置的项目颜色。
style.Colors[ImFluentCol_CardBgDefault] = card;
ImFluent::SetAccentColor(accent);
// Correct：统一入口按 preset -> accent -> 项目 token -> scrollbar 应用。
Design::ApplyPalette(Inkeys::config.UI.Setting.DarkMode);
```

### Setting 首页品牌、版权与开源动效合同

#### 1. Scope / Trigger

修改 RenderHome 的品牌横幅、版权许可、开源入口与品牌动效时适用。横幅整合字标、标语、分割线及居中开源操作；版权紧随其后，下方依次为推荐设置、常用设置与作者区域；问题反馈已迁独立页，页脚不再显示版本链接。主页书写调整/教程入口及其展开区已移除。

#### 2. Signatures

```cpp
HomeAction RenderHome(const HomeContent& content, HomeMotionState* motion = nullptr);
bool BeginScrollChild(const char* id, const ImVec2& size, ImGuiChildFlags childFlags = 0,
    ImGuiWindowFlags flags = 0, bool resetToTop = false, bool settleScrollbarLayout = false);
void ConfigureHomeMotion(HomeMotionState& state, bool home, uint64_t showSerial,
    float delta, bool enabled, float rate, bool pointerAllowed = true);
// SessionState::ShowSerial()/HideSerial() 分别只在 false -> true / true -> false 时递增。
void ConfigureHomeEntryViewport(HomeMotionState& state, ImVec4 clientContent, ImVec4 contentClip);
HomeEntryPose ResolveHomeEntryPose(const HomeMotionState& state);
void RenderHomeEntryOverlay(const HomeMotionState& state);
// 完整页有限预热与不透明快路径使用当前帧的值键及提交结果。
bool BeginHomeEntryFrame(HomeMotionState& state, const HomeEntryFrameKey& key, bool allowFreeze = true);
// 在完整正文子树已提交、outer EndChild之前检查当帧真实 native 尺寸。
void CompleteHomeEntryLayout(HomeMotionState& state);
void CompleteHomeEntryFrame(HomeMotionState& state, bool submitted, bool texturesReady, bool captured = false);
bool HomeEntryTexturesReady(const ImDrawData* data);
bool CanOmitHomeEntryRootBackground(const HomeMotionState& state, bool solidBackdrop,
    float styleAlpha, ImVec4 windowBackground) noexcept;
void FilterHomeEntryDrawData(const HomeMotionState& state, ImDrawData* data,
    ImDrawList* root, ImDrawList* titlebar, ImDrawList* foreground);
// 精确重复提交仅保存有界值字节，不保存跨帧 DrawList 指针。
bool RequiresHomeEntrySubmission(const HomeMotionState& state) noexcept;
bool FrameSubmissionCache::CanSkip(const ImDrawData* data,
    const FrameSubmissionKey& current, bool force = false) const noexcept;
void FrameSubmissionCache::ConfirmPresented(const ImDrawData* data, const FrameSubmissionKey& current) noexcept;
void FrameSubmissionCache::Reset() noexcept;
bool HomeEntryPageCache::NeedsCopy(const HomeMotionState& state, float styleAlpha,
    const ImDrawData* data = nullptr) noexcept;
bool CancelHomeEntryOnInput(HomeMotionState& state);
bool ConsumeSettingHomeReset(uint64_t resetSerial, uint64_t& consumed,
    NavigationDestination& destination, NavigationState& navigation, HomeMotionState& motion);
// License / GitCode 追加在既有 HomeAction 末尾；GitHub / Support 复用现有动作。
```

#### 3. Contracts

- 手写字标来自网站 NewHome3 曲线与弧长彩虹色，完整包含连笔和 y 下伸。本地一次缓存曲线轮廓与归一化位置；由原 ImDrawList 管线提交透明抗锯齿网格。真端头用定向半圆共用笔画截面顶点，该端头接合的 AA 仅在外轮廓；首尾重合的回折笔画统一接合宽度和截面方向，沿短弧长平滑过渡并避免重复端头，不能把完整圆盘的透明外环叠到笔画内部。禁止逐帧采样贝塞尔或新增 shader/设备/线程/定时器/额外帧请求；开屏允许同设备单份临时页面纹理，仅通过GPU copy复用真实页面像素。
- 横幅局部浅蓝/薄荷/淡紫与深色对应色不改变全局控件。700 DIP 宽窄分界，左右 28/20、顶部 56/40、底部 28 DIP；字标宽为可用内宽 80%、上限 520 DIP，预留变换包络、保持 8 DIP 圆角及完整下伸。
- 字标下 32 DIP 的标语统一 14 DIP 正文、字重与颜色。用同一真实字体测量两个语义段及本地化 HeroJoin，能容纳全文时一行，不能时优先语义两行并允许段内自然换行；中文连接符为空，英文为空格，不缩字号。分割线与开源标题/说明/按钮全居中，标题 16/22 DIP，说明 12 DIP；按钮等宽 36 DIP 高、最小 156 DIP，放不下时上下排列。版权字号保持，横幅后 16 DIP、段间 4/2 DIP。
- 版权和代码托管说明是三语言真实文本；完整许可证名以及 GitHub/GitCode 分别具备独立链接语义。换行片段需要稳定 ID 和完整可点击覆盖；只有相应名称是链接，前后说明保持普通文字，不烘焙到图片。
- HomeMotionState 由常驻设置会话持有，仅 ShowSerial 的真实隐藏→显示触发入场；内部导航返回主页不重播。时序统一由HomeEntryTiming定义：速率1时先稳定240ms、六笔并行写出1060ms、完整字标原地停留600ms，再同时启动背景渐退与540ms三次Bezier空间曲线归位、220ms小幅落定，共2.66s逻辑动画时间；有限准备帧另计且不消耗书写时间。书写/停留期间客户内容区覆盖层alpha=1，标题栏排除在外；前景只绘制一份字标，横幅字标保留布局但不提交。全局动画禁用/离页/实际输入直接稳定终态，取消帧仍阻断输入，不能点穿不可见操作。重复Show/激活/主页点击、resize、主题/字体/设备重建、滚动与鼠标靠近均不重播；缺省空上下文静态绘制。旧反光/水波不再播放。delta沿用设置时钟重基准、总开关与速率，不新增计时器。
- 动态atlas的Build不代表真实字号/语言字形已预热。生产会话先在不透明覆盖下生成完整页与导航，两个不同全帧backend+Present成功且字体事务就绪后才推进书写；准备尝试有六帧预算，失败回滚该帧时间并沿原HRESULT Retry/DeviceLost路径收束，不能形成永久加载遮罩。完全不透明且值键稳定时暂停底层页/导航生成；当前帧DrawData只保留root标题栏clip、titlebar与foreground，Textures队列仍交生产DX11后端。书写完成（WritingEnd）后仍保持完全不透明，至少两个成功完整布局帧且当帧layoutReady后，先提交不含foreground的真实主页/导航，再CopyResource到同设备单份临时纹理，最后绘制唯一遮罩/字标。捕获成功与字体事务就绪后才发布revealReady。Hold后段、渐退和归位暂停正文/导航CPU生成，Clear后CopySubresourceRegion原样回写客户内容，再提交标题栏/foreground；不能用AddImage再次混合预乘RGBA。终态前在缓存遮挡下恢复至少两个真实child布局帧且layoutReady，再恢复正常整页并释放缓存。不得跨帧保存裸DrawList、ImFontBaked或旧字体UV。
- 主页Pending/Playing完整准备、截图及终态恢复帧向外层BeginScrollChild传settleScrollbarLayout=true，native在Begin前使用完整8 DIP轨道/2 DIPpadding/三态alpha，Finish依据实际ScrollbarY写回value/target/start/progress的0或1。只沿当帧父子窗口标记继承给嵌套正文，不影响其他窗口和后续普通帧；无溢出不保留退出装饰或空白。缺席后的160ms条宽补间会改变WorkRect和hero目标，不能把过渡宽度截进缓存。默认false保持正常滚动条显隐动效，不用AlwaysVerticalScrollbar或额外等待帧掩盖。NoInputs仍只按导航阻断/取消首帧决定，不能为了视觉一致解除输入屏障。
- CompleteHomeEntryLayout仅递归当前真正提交的正文子树，在outer EndChild前按vendored CalcWindowContentSizes的collapsed/hidden保留、ContentSizeExplicit及ImTrunc64规则检查当前ContentSize与ContentSizeIdeal是否消费本帧CursorMax/IdealMax测量；不能把字体准备或固定两帧等同于nested AutoResize尺寸稳定。Begin每帧清layoutReady，失败/key/cache失效撤销；实际GPU捕获和revealReady发布均检查该帧ready。恢复同样至少两次成功提交且ready；capture/restore各自六次不收敛则收束动画，不能永久遮挡或靠猜测增加固定暖帧常量。准备期间不消费书写/归位时间。
- 活动主页入场且Solid backdrop、style.Alpha和WindowBg.w精确为1、RGB有限且在0..1时，可以SetNextWindowBgAlpha(0)省去已由同色不透明Clear建立的根背景填充。根Begin前读取同份backdrop/WindowBg快照供门禁和最终Clear；保留原flags、外框、caption、child与输入。不能使用会同时删除外框的NoBackground；Acrylic、部分alpha或静态终态保持旧路径。必须在真实同色Solid clear下对浅深八阶段full/suppressed精确RGBA及title/border比对，并单独报告透明/部分alpha回退与配对性能，不能将Solid收益推广至Acrylic。
- HomeEntryFrameKey涵盖客户/内容矩形、FramebufferScale、DIP倍率、字体/atlas身份与序号、语言、主题、设备epoch、atlas UniqueID及尺寸、backdrop透明模式和style.Alpha/WindowBg RGBA五个材质值；任一变化撤销缓存并强制完整页准备并重验实际可见包络，同次Show不重播。弹层/真实输入取消时使用完整页并保留取消帧屏障，普通Tab/点击/滚动不因快路径失效。隐藏/最小化/遮挡继续复用既有调度和时钟重基准，临时页面纹理仅由设置共享渲染线程持有；Hide、尺寸/字体/epoch切换、输入取消、终态和失败均撤销，清理须能从RenderSettingFrame同步执行，不能依赖隐藏协程恢复。无新线程、timer或额外帧请求。
- CPU侧仍逐帧NewFrame、布局、输入、tooltip/menu延迟、caret、下载文字轮询与动画时钟；最终DrawData精确等于上次成功呈现时，可在Clear之前跳过cache copy/backend/Present，但必须返回Continue。不能从连续两帧相同推导整个设置客户端Idle；共享FrameInterval和Present策略保持。准备/捕获/恢复由RequiresHomeEntrySubmission强制实际提交，skip不调用CompleteHomeEntryFrame或虚增暖帧成功。
- FrameSubmissionCache单帧存储预算1MiB，只存顶点/索引和命令实际渲染字段的值；ImDrawVert无padding须static_assert，命令逐字段比较ClipRect/GetTexID/VtxOffset/IdxOffset/ElemCount，不比较命令padding，不靠hash。FrameSubmissionKey含HomeEntryFrameKey、clear RGBA、Show/Hide/主题serial、target RTV和页面cache revision，以及橡皮演示 `demoRevision` 与组件页预览 `previewRevision`（2026-12-15：预览与拖放浮层纹理每次实际光栅前递增，纹理像素可在绘制数据不变时改变）。只有backend成功且真实Present==S_OK后ConfirmPresented；热duplicate只memcmp，不复制/扩容，超预算或分配失败回退提交。callback、非OK纹理事务、输入、旧backend失败和所有入场准备事务强制提交；device removed沿旧恢复路径。旧backend Map错误不能在RenderDrawData重置LastResult之前反复提前退出。失败/occluded/Hide/resize/fonts/主题/epoch/teardown撤销基准。
- 已有页面cache在覆盖opacity与style alpha精确1、客户矩形经DisplayPos/FramebufferScale映射后四边全为整数像素时可省copy；部分透明、分数边界或缺失DrawData仍copy，截图保留待渐退。每个实际提交仍正常ClearRenderTargetView，不依赖discard backbuffer内容。省Clear的完整覆盖实验无稳定收益，门禁只保留在离屏测试局部，不加入生产API或提交键。
- 完整归位后仅字标参与4°/6 DIP、1200 DIP透视与约160ms跟随；用未变换布局框和框外120 DIP衰减计算目标。只接受真实鼠标；触摸、笔、按住/拖动、弹层和失焦回正。字标包络完全离屏时不推进姿态或提交字标网格，滚回不制造新Show事件。原彩虹与透明AA保持，文字、按钮和命中矩形不参与运动；一次性按钮装饰仅在hover上升沿触发，不循环。
- 原曲线轮廓、六组笔画截面/书写时间/索引区块在首次Build缓存；书写按每笔完整前缀选择索引，活动定向半圆共用截面，禁止任意截断全局索引或提前显示终端帽。写完立即复用原完整网格，最终RGBA与静态一致。视差缓存仍以姿态/宽度/DPI/主题为键，入场时钟不进入该键；热路径无重新采样/几何扩容。临时笔头为有界额外顶点，覆盖层与单份字标只增加一个前景批次；不新增Shader、设备、线程或额外渲染请求；页面截图独立于字标网格缓存，只允许一张同设备copy-only纹理。
- 首次有效实际布局决定本次Show是否可播放：完整横幅必须在主内容clip内，中央起点、目标字标和整条曲线包络在客户内容区内保留安全边距。按真实三语言/font/DPI/用户倍率/导航宽度判定，不用固定分辨率代替；首帧AutoResize内层clip尚为空时使用有效外层viewport及实际测量，不能先闪正常页面再覆盖。门禁按viewport/contentClip/hero/brand/DPI缓存，稳定帧不重复计算路径包络；布局变化重验，变小不安全即取消，本次放大不能补播。
- HideSerial由窗口状态同步持有，渲染线程在下一次可渲染帧NewFrame后、导航/拖动/布局前消费，共享复位函数回Home并清弹层/焦点/内容reveal；BeginScrollChild(resetToTop)在Begin和旧拖动目标消费前清Scroll、ScrollTarget及拖动storage。隐藏期间不强行Resume无RTV协程；即使Hide→Show间没有渲染帧，重开首次布局仍在主页最顶端。最小化/遮挡不递增Hide或Show，恢复delta重基准。弹层关闭只在栈非空时执行；从首层弹层保存的导航窗回溯到设置root，清旧NavLastIds/child记忆后FocusWindow(root)+NavInitWindow(root,true)。不能仅FocusWindow(nullptr)：无缺帧重开根窗不Appearing时Tab会失去入口。输入取消还需检查IsKeyDown，不能漏掉Show前已按住的导航键。
- RenderHome 仅返回动作；许可证与 GitCode 和其他外链一样由 Setting.cpp 现有异步 Shell 队列处理，Star 复用 GitHub，Sponsor 复用 Support。绘制和测量不得执行 Shell 或写配置。i18n 使用源 JSONC → sync → check，不手改生成头。
- inline 名称链接采用 InvisibleButton 的 EnableNav 与内建焦点绘制，不重复追加 RenderNavCursor。键盘回归先用真实 Tab 从鼠标模式进入键盘模式，再发 Enter/Space；不直接赋值 NavActivateId。换行验收基于真实字体测量。

#### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 英文长署名 / 完整 GPL 名称 / 窄内容宽 | 完整自然换行，所有链接片段可点，不横向溢出 |
| 标语 / 两按钮预算不够 | 语义换行 / 按钮纵排，横幅和滚动占位随内容增长 |
| 浅深切换 / DPI 或用户倍率变化 | 同比缩放、主题即时变化，不重采样原曲线、不重播入口 |
| 首帧 AutoResizeY clip 尚不可见 | 有效外层viewport与真实测量判定，不消费额外时间、不闪旧页面；实际不足直接静态 |
| 写完后的600ms | 同一居中字标、完整原网格、覆盖alpha=1；之后淡退和空间曲线同时开始 |
| 关闭后立即重开 / 已滚主页或其他页 | 先消费Hide复位再布局，Home且Scroll=0，真实Show可重新播放 |
| 首次尺寸不足 / 播放中缩小 / 后来放大 | 跳过或收束后不补播，本次Show已消费 |
| touch / pen / 拖动 / 弹层 / 失焦 | 非零鼠标倾斜归零，不触发额外进入 |
| 链接或按钮轻点 / 按住拖动 | 前者返回一次正确动作，后者只滚内容且不路由 |
| 主页无输入 / 仅测量 | 返回 None，不发起外链或配置写入 |
| 精确duplicate / 完整字标Hold | 保留CPU计时与Continue，跳过实际Clear/copy/backend/Present；不计暖帧成功 |
| 无后续输入的tooltip/caret / 后台文字变化 | 每帧CPU继续，首次变化即实际提交 |
| callback / 纹理事务 / 准备捕获恢复 / 上次backend失败 | 强制实际提交；失败后相同下一帧仍能真实重试。例外（2026-12-15）：只切换混合状态的 `ImGui_ImplDX11_PremultipliedBegin/End` 按回调指针与 `UserCallbackData` 的值参与比较，组件页静止时可跳过提交；其余回调仍强制提交 |
| 整数像素不透明覆盖 / 分数边界或部分alpha | 前者可省cache copy，后者保持copy；实际提交均保留Clear |
| 冷child/缺席后截图与恢复 / 无内容溢出 | 入场完整帧用稳定轨道且等待本帧native尺寸就绪，缓存和终态首帧WorkRect/hero/正文一致；无溢出保持无条/无额外留白 |
| 已提交两帧但native ContentSize仍旧 / 六次不收敛 | 不捕获/不发布ready、不消费相应动画时间；预算到达收束，不永久等待 |

#### 5. Good / Base / Bad Cases

- Good：完整GPL名称分行，所有片段返回同一License动作；隐藏后重开在顶部并行书写，写完Hold600ms，内部切回主页保持静态。
- Base：动画关闭时保留三语言自适应布局、透明字标和完整开源操作。
- Bad：依据缺席帧猜进入、直接从窗口线程改ImGui、隐藏时额外无RTV绘制、直线插值冒充曲线路径，或每帧重采样/重验固定包络。

#### 6. Tests Required

生产RenderHome、真实SC/TC/en-US字体/文案、实际ImGui输入与DrawData覆盖三窗口/额外窄宽、导航展开/收起、浅深和七倍率；验证单行/语义两行、下伸/透明AA、四角视差、并行前缀及活动圆头、600ms完整静止Hold、曲线偏离直线且背景同时渐退、结束单份字标与固定命中区域。生命周期覆盖Show/重复Show/导航返回、Hide→Show无中间帧/其他页/旧滚动、窗口尺寸/速率/开关中途变化、输入取消及旧tap/Tab/Enter/Space/拖动/滚动；触摸/笔各自在非零鼠标目标下验回正。

无窗口WARP明确请求FL11.0，使用现有imgui_impl_dx11和生产CSO，离屏读取实际导航+主页+前景DrawData。书写首/中/完整Hold/Dock/终态分别读回；Hold各帧RGBA相同，覆盖不越标题栏，底层真实字体的几何/UV/颜色和按钮命中保持，终态精确回到静态。圆头接合带使用真实WARP在1/1.875/4倍采样，不能只测圆心或误报正常外缘AA。记录同机同配置静态/静止/移动/回正/书写/Hold/Dock/落定CPU median/p95、完成提交（含copy/Map等待）、顶点/批次及缓存扩容/ImGui分配。该分配计数不代表整页std::string/vector或驱动分配，不能声称整页零分配。 无限速离屏吞吐使用有界D3D11_QUERY_EVENT+Flush/GetData确认绘制/缓存copy完成，热采样不做staging读回、不Sleep/Present；分别报告CPU生成、backend调用、完成等待及同一帧total，FPS由total样本换算。像素回归另用Copy/Map。默认生产WARP与独立hardware诊断分列，注明Debug配置/面积；wait/write不可人为提前捕获cache后回拨时钟。正常共享FrameInterval=16,666,667ns及设置Present(1,0)保持，离屏吞吐不能当屏幕FPS。新增快路径必须以同一个真实Frame分别完整背景与生产Begin/Complete/Filter对照，检查冷字形、两次暖帧、首透明RGBA与终态精确一致，并报告同机同面积书写/Hold/Dock/落定CPU与提交完成median/p95、顶点/索引/批次和有界准备状态。原生必要测量将CPU生成、backend调用、Present等待、回调间隔与Present返回间隔分别记录；离屏copy/Map与Present返回均不能冒充屏幕实际显示FPS。Debug仅Setting.cpp条件编译的INKEYS_SETTING_ENTRY_PROFILE且显式环境变量=1才采样固定512帧，结束一次汇总、超限计dropped，记录真实solid-root-suppressed总体/分阶段计数，不逐帧分配/格式化/写盘；Release不编译该诊断。完整Debug|ARM64 Solution、--no-window、i18n及格式/diff检查；Windows11 WARP、Win7 SP1+KB2670838静态兼容审计与实机/原生观感分别记录。

精确提交回归须调用生产FrameSubmissionCache：17绘制字段和12输出键变化、预算/callback/texture事务、失败与实际Map重试；浅深静态首提交后12次skip整帧RGBA相同，Hold十次skip仍推进时钟且Dock/恢复实际提交。真实Fluent hover/延迟tooltip、InputText字符与至少1.2s caret、caption和业务文字变化都须重新提交。七材质/边界×四时刻×浅深精确RGBA检查省copy与局部省Clear实验，目标预先污染，不能依赖旧像素。固定同帧full/no-ink/no-cover/copy-title消融保留同字体/面积/真实网格；区分CPU仍生成后裁剪的测试开销。报告actual-submits/skips/clears/copies和快照字节；skip没有EVENT或显示FPS。Debug诊断把submitted/skipped/backend-failures分列，只有真实Present产生返回间隔，不将失败backendEnd填入Present样本。

冷布局缓存回归必须开启真实ConfigureRowAnimations(delta,true,rate)，按生产实际条件传NoInputs；不能用关闭条宽动画的夹具声称入场终态一致。覆盖浅深、倍率/窄宽及溢出与无条窗口，记录捕获时ScrollbarY/ScrollbarSizes/WorkRect/hero目标；缓存背景与首个实时帧排除字标后精确RGBA一致。普通动效控制应能复现缺席后条宽未到位，修复路径捕获与恢复稳定；回归故意保留多层AutoResize高度传播，验证至少两次+实际ready门禁与六次不收敛边界，不能忽略WorkRect的Y轴或排除右侧thumb像素。正常滚动和取消输入保持原合同。

#### 7. Wrong vs Correct

- Wrong：两个CPU帧相同就返回Idle，或对skip调用CompleteHomeEntryFrame(true)推进准备；在上一帧Map失败的GetLastResult上永久continue。
- Correct：精确值比较在Clear之前，保留Continue和时钟，事务帧强制实际提交，只在Present==S_OK发布快照；旧backend失败进入真实Render重试。
- Wrong：用缩字号隐藏英文版权，或以持续 hover 每帧重置装饰动效。
- Correct：真实字体决定换行和区域高度；仅 hover 上升沿触发一次，缓存稳定后复用，操作命中区域不随图标运动。

## 设置原生材质表面合同

### 1. Scope / Trigger
修改 Setting 主题、大表面透明度、浮层或主页缓存时适用；不将 ImFluent 壁纸 backdrop 接入已有 accent Acrylic。

### 2. Signatures
`Design::ApplyPalette(bool darkMode = false, BackdropMode backdrop = BackdropMode::Solid)` 仅在渲染线程帧边界调用。默认参数保持旧的纯色调用语义。

### 3. Contracts
Solid 原样复制 `PaletteForTheme`。accent 材质下 appBase/pageSurface alpha 为 204/230，card/cardSecondary/stroke 取 WinUI 3 CardBackgroundFillColorDefault/Secondary 与 CardStrokeColorDefault（浅色白 179、246 灰 128、黑 15；深色白 13、白 8、黑 25），heroFill/featureTint/avatarFill alpha 179，subtleHover/subtlePressed 换成 WinUI SubtleFill（浅色黑 9/6，深色白 15/10，导航选中呈淡灰而非不透明亮白）；控件填充沿用 ImFluent 预设的 WinUI 值；其余 RGB、文字、图标、按钮边框、焦点和全局 style.Alpha 保持不变。标题栏和菜单/弹出层使用基础实色；特别是 ComboBox 与上游 flyout 局部覆盖的 SolidBgQuarternary 必须不透明，不能仅保证全局 PopupBg。半透明下正文不铺 PageSurface，与侧栏、标题栏共用根窗口 AppBase。

### 4. Validation & Error Matrix
原生材质成功或回退后更新 settingThemeSerial，由渲染线程重新调色并使提交缓存失效；主页 key 的 dark/backdrop/material 区分当前帧。材质不可用时恢复完整纯色填充，不沿用旧 alpha。不得降低整个控件透明度模拟材质。

### 5. Good / Base / Bad Cases
Good：浅深主题下大表面透出原生材质，浮层可读；Base：Solid 与原配色完全一致；Bad：只改 PopupBg，但 ComboBox 局部覆盖仍使用半透明 PageSurface token。

### 6. Tests Required
现有 DPI 夹具覆盖 Acrylic/Solid 两个背景模式、RGB/alpha、前景边框不变、实际 popup 填充、材质与纯色往返；离屏 WARP 对真实 Acrylic 调色板执行缓存重放与完整渲染 RGBA 比较。完整 Debug ARM64 solution 与 --no-window setting/design；GUI 仅在用户明确授权时运行。

### 7. Wrong vs Correct
Wrong：`SolidBgQuarternary = GetPalette().pageSurface`，浮层随正文变透明。Correct：该 token 保持 `PaletteForTheme(IsDarkMode()).pageSurface`，正文仍用材质化表面。

## Setting 绘制期间的 Draw3 同步合同

### 1. Scope / Trigger
设置会话在 ImGui 临界区内直接或经橡皮等业务 setter 调用 SyncDraw3State 时适用。2026-10-13 卡死源于渲染线程持 ImGui 锁等待 Setting HWND 命令，而 HWND WndProc 正等待同一把锁。

### 2. Signatures
- `Setting::DeferDraw3SyncIfRendering() -> bool`。
- `Inkeys::config.Drawing.PaintDevice: IdtAtomic<int>`，保存为整数；每次Sync只load一次用于比较和赋值。
- `SettingRenderScope` 标记当前线程正在设置会话 Resume；`settingRenderingOnCurrentThread` 为 thread_local。
- `SyncDraw3State()` 入口先调用 defer guard；业务 FIFO 增加 `SettingBusinessKind::SyncDraw3State`，worker 调用全局生产 Sync。

### 3. Contracts
- 设置绘制作用域内 guard 返回 true 并转交现有 FIFO，调用方立即返回；不能持 ImGui 锁同步等 HWND。
- 非设置绘制线程 guard 返回 false；Sync 立即发布业务/bridge/owner 期望并唤醒 StateMonitoring，原生操作统一由协调线程消费。thread_local 防止业务 worker 再次延后自己。
- 选项先更新当前配置，Sync 命令随后按最新状态应用；配置写盘仍在生产者线程冻结 payload，并排在同一 FIFO 中的 Sync 之后。
- Setting owner 的 HWND 线程所有权、desired/applied 版本与 250ms 重试保持不变，不用 try_lock 丢弃同步或跨线程直接改 HWND。
- 停止生产后排空已接受命令；停止期拒绝入队沿用现有队列语义，不能回退到锁内执行 Sync。guard 的 true 表示已拦截同步，不等于窗口事务已经应用成功。

### 4. Validation & Error Matrix
| 条件 | 行为 |
| --- | --- |
| Render 持 ImGui 锁，模拟 HWND 正等锁 | 同步提交立即返回；释放 render 锁后 worker 能完成 |
| 非 render 调用 | 即时发布业务状态，原生副作用交由既有协调线程 |
| 快速连续修改 | FIFO 保持顺序，应用最新运行时状态，写盘消费各次已冻结 payload |
| 停止队列 | 已接受命令排空，新命令按既有停止语义拒绝，不在 render 锁内执行 |
| 窗口 owner 应用失败 | 保留既有 desired/applied 差异及重试 |

### 5. Good / Base / Bad Cases
- Good：模式下拉或橡皮 setter 发起 Sync 后渲染继续；业务 worker 发布最新状态，协调线程执行原生窗口处理。
- Base：状态监控消费原生期望；非设置工具入口不等待 HWND owner。
- Bad：只换 Combo/Radio 控件，仍在 ImGui 锁内等待 Window::Submit 的 future；或只用计数式 Sync 桩测试就宣称卡死已修复。

### 6. Tests Required
- 使用生产业务 FIFO、render 标记及 defer guard 的无窗口线程回归：锁内提交不阻塞、worker 竞争锁后完成、非render语义、FIFO顺序、重复修改/停止排空。
- 控件回放另验证三语下拉与信息卡片缩放几何；它不能代替线程调度测试。
- 完整 ARM64 solution 与 Headless --no-window；受限环境出现已知 PDB/文件权限失败时区分环境并按权限规则复核。

### 7. Wrong vs Correct
```cpp
// Wrong：设置会话持 ImGui 锁时进入同步 HWND 等待。
void SyncDraw3State() { ApplySettingOwnerDesiredState(...); }
// Correct：设置绘制先转交 FIFO；所有 UI 工具只发布业务状态/原生期望并唤醒协调器。
void SyncDraw3State() {
    if (Inkeys::UI::Setting::DeferDraw3SyncIfRendering()) return;
    // 即时发布业务/bridge/owner 期望，设置 retry 并 NotifyProductWorkspaceProgress。
}
```

## 2026-10-15 白板截图反馈修订

白板最新 UI/最小化合同见 [whiteboard.md](whiteboard.md)，覆盖此前同页的旧行为：更多和主题为同 HWND 内分开的上方/右侧矩形，采用共享属性 Back 动画；2×2 分页标签使用主文字槽。最小化是离开白板的环境切换事务，白板窗口留在任务栏；2026-12-03 起 PPT 放映中允许最小化。居中白板空间不足换向按屏幕边缘计算。白板窗口使用国际化 Inkeys 标题与 exe 图标。

白板 UI3 统一轮使用公共固定属性面板计算、动态 presentation crop、140×32.5 操作行与完整 2×2 主题按钮；已移除独立 popup clock、递归 pose 和旧 springLayout。尺寸、选中 SVG、同帧坐标及 opacity 目标防振荡合同见 [whiteboard.md](whiteboard.md#ui3-统一菜单与主题合同覆盖截图轮旧尺寸)。

## P2 图形属性面板

- 图形面板只扩展原geometry子树：顶部三个等宽分段「常规 / 立体 / 坐标与函数」，右侧关闭；下方最多6列，只排当前分类。35项分为17/6/12，20可用、15禁用。打开按当前工具定位分类；分类切换不改变工具。中间按需参数区，底部样式|线型|粗细。全部控件使用BarButtonClass共享按压/回弹/光源/Advance/Draw和成功呈现hit。分段复用橡皮灵敏度的Selected及主题边框；Tab可聚焦和Enter/Space激活，方向键对类别项只在当前分类内移动。
- 圆单入口按圆心/外接两SVG切换；正多边形3–12边按钮，按preset识别轮播，不能依赖目录下标。常规分类稳定展开、动画开启、正多边形未选中时每1.8s切换SVG；轮播仅视觉，不写业务参数。输入worker沿已有deadline等待只请求一次Bar帧，Advance消费同帧frameTime推进图标并安排下一期限；按下/隐藏/切分类/选中/退出撤销期限，不调用SetTimer/KillTimer。
- 分类布局按可见子集重解析，placements按按钮身份映射到目录槽。尺寸、位置和分段选中态沿0.4s共享动画，主栏timeline前半程CanJoin，之后重开完整批次；新分类项在自己的目标处淡入，旧项锚定退场，不从零坐标飞入。正常工作区宽492.5 DIP，网格高常规220/立体70/坐标与函数145 DIP，固定区含分段行为91 DIP；参数行另加43.5 DIP。少于6项宽回落到属性行392 DIP。
- 参数行按「构造方式/边数 | 辅助开关」排列，分割线沿主栏Divider。Center用于圆/正多边形/圆弧/扇形，Foci用于椭圆，Diagonals用于矩形/平行四边形/菱形/梯形；无构造参数时只放开关。图标型OneOne按钮，Selected表示开启，提示及呈现快照的accessibleNames使用i18n。默认圆Center、椭圆Foci开启，其余关闭；GetShapeAuxiliary/SetShapeAuxiliaryIfRevision逐位记忆，只作用下一笔，不发布对象编辑命令。面板继续使用弹出材质，不应用resident opacity。
- 复用既有异步memory适配，控件点击不得同步磁盘写入阻塞UI3 worker。CLI离屏fixture隔离偏好路径，验证完整生产主栏子树及真实像素/呈现hit，不能只测试新面板的独立绘制。
- Geometry主栏长标签仍使用原70 DIP槽，仅该按钮按当前/待切换目标文字测宽调整字号；透明中点换字前须完成缩小，不得每帧先发默认字号再覆盖目标。`UiWordClass::TargetContent()`在同一content timeline锁中只读目标；三语完整主栏测试逐帧验证字宽。Shape帧公共光源颜色取同帧图形颜色，Pen保留原Brush记忆槽。

- 按用户修正：图形粗细只保留原斜向、无数字的三档按钮，无精调三角/滑块；线型也用斜向图标。关闭旁不加颜色入口，不借用DrawAttribute/Slider/FineDial/ColorPicker子树；类别持有独立list并使用图形自己的GeometryGrid排列，不套用More的GroupedGrid及关闭栏尺寸；按钮复用UI3公共配置、绘制、推进与呈现命中能力。
- 图形底部属性区独立持有attributeList_，按样式/分隔线/线型/分隔线/粗细解析SingleRow目标；业务显隐与退场绘制分离，局部横坐标通过共享UiAdvanceAnimation推进，不逐帧SetDirect覆盖重排动画。底行锚定当前panel.bottom - 5 DIP - buttonHeight；布局及父高度动画中底部净距都保持5 DIP（fit/面板pose缩放后乘相同scale）。隐藏目标立即禁用输入，但保留当前透明度直至退场结束；自定义粗细内容也消费共享当前opacity。属性/参数行在位置或显隐透明度未稳定时禁用本行新命中，hover/press反馈不纳入此门禁；Tab/箭头跳过disabled项，Enter/Space同样验证已呈现hit资格。命中只发布成功呈现的当前矩形。

## 后续图形主栏目录与局部滚动（A 方案）

- `ShapeCategoryCatalog()` 是 Bar 层只读目录，35类各有稳定UI键、标签、SVG和category；20类带真实PresetKind。未实现项用空映射，不扩业务枚举、几何或保存格式。Geometry*派生64个控件（35目录+2圆模式+10边数+3辅助+3样式+4线型+3粗细+关闭+3分段）。圆角矩形仅移除目录入口，枚举值3和ExpandPreset、旧文件渲染/编辑兼容保留；旧工具状态由GetShapeToolSpec回退为Rectangle。
- 禁用项仍走共享标准按钮 Configure/Retarget/Advance/Draw，以公共 0.30 内容透明度显示。state、visual enabled、press/hover、hit、键盘与 Execute 资格同源；完全裁剪外的 hit 同时不可见、不可用。面板内部的禁用区域仍消费指针，避免落到画布。
- 类别list按最多六列排列；正常空间完整显示当前分类的3/1/2行，小空间仅类别区使用裁剪视口和共享 `UiValueClass` 滚动。根据同帧主栏上下可用侧决定展开区，至少保留一行；更极小空间才 fit。参数、独立属性 list 和关闭不随类别滚动，底部仍为 5 DIP × pose/fit scale。拖栏锁冻结侧向/位置跟随，不冻结已经变化的面板宽高；slots/clip 从同帧实际 panel 派生。
- 滚轮沿现有消息入队链，滚动条有 32.5 DIP 触控热区；键盘跳过禁用项并将真实类别滚入视口。worker 只发布原子滚动意图，唯一 render owner 推进共享动画；禁止新增滚动线程、独立时钟或逐帧重载 SVG/测字。
- Draw 的 categoryClip 与已成功呈现 hit 的裁剪区相同。滚动未稳或请求尚未成功呈现时禁止类别动作，参数/属性沿各自门禁；不能用旧成功快照接收新滚动位置的点击。thumb 拖动在失捕、取消、revision/工作区/轨道/倍率变化时结束，失败呈现保留原快照。工作区事实必须进入同批呈现快照与 changed 判定：即使轨道位置恰好不变，工作区变化也应在下一次成功提交后使旧拖动失效，不能只比较几何结果。
- 新增 25 份 SVG 各自嵌入名称型 UI 资源，沿用 24×24、2.6 主描边与主题语义色；反比例/双曲线、正弦/余弦须有可辨的独立轮廓。无新增设置项。验收使用生产 ULW 源像素与空白负例、视口/滚动/禁用动作回放，不能仅靠目录计数或 XML 通过。

## UI3 任务栏基准与真实 DPI 隔离（2026-10-19）

- `dpiZoom` 保持真实屏幕 DPI/96，用于画笔宽度及屏幕DIP；界面基准独立保存为 `uiBaseZoom`，最终 `zoom=uiBaseZoom*configZoom`。初始化、显示过渡、底栏直移、命中和启动预览必须使用同一 UI 尺度；不把任务栏厚度塞进真实 DPI 字段。
- 主栏名义主体高取 `BarMainBarHeightDip=80`，不含阴影/透明HWND包络；100%时关闭模式主体为80DIP、任务栏基础量为固定48DIP、任务栏真实量匹配可信任务栏完整厚度，允许像素舍入。仅真实量在无可信样本时回退80DIP；保留启动空间不足时显式降低用户倍率的既有fit行为。
- Display snapshot包含逐屏 `taskbarThicknessPx`，厚度变化参与语义比较和serial；任务栏低频采样不重复EDID/拓扑枚举，不在渲染或Move热路径查询Shell。自动隐藏用完整矩形而非与屏幕交集或workArea缺口，临时失败仅复用同屏同DPI/几何下可信缓存。
- finite wire不增加字段：`configZoomBits`历史名称保留，值为`UI基准/真实DPI倍率*用户倍率`，Source以DPI×该值还原UI尺寸；不能再把它当仅用户倍率套用0.5..2裁剪。内部`barStyle.configZoom`仍是用户倍率。
- 任务栏Shell窗口类只是兼容采样策略；真实自动隐藏、Explorer重建、第三方Shell和跨屏视觉需独立实机证据，无窗口算法测试不能替代。

## 任务栏方向、显隐与主栏贴底（2026-10-19）

- Display 的逐屏 `MonitorInfo.taskbar` 独立发布方向、autoHide、规范化显隐、同屏同几何最近可信状态与稳定 dockTop；完整 `taskbarThicknessPx` 单独维护。隐藏触发条、动画中间矩形或 Unknown 不能当作完整厚度，也不能把主屏 UI 比例回退误作本屏存在任务栏。
- 桌面顶/左/右任务栏的主栏线为 monitor.bottom-round(5*真实DPI/96)；底部常驻或自动隐藏 Raised 为稳定 taskbar top；底部 autoHide Hidden 为 monitor.bottom-round(5*真实DPI/96)。Unknown 优先同屏同几何可信历史，首次失败按有效 workArea 保守回退。PPT/Whiteboard 原 scene 的 5 屏幕 DIP 优先，不更改业务进入/退出动作。所有线对齐主体描边外沿，不能按透明 HWND 包络计算间隙。
- 非注入 WinEvent 在既有 DisplayObserver owner 线程安装/卸载，回调只过滤缓存 PID/HWND/object 并排队，不持 refreshMutex、查询 Shell 或通知业务。事件合并 25ms；仅缓存底部 autoHide 存在时以 5 秒间隔轻量矩形兜底，结构复查也为 5 秒，负责设置/Explorer 重建。所有任务栏周期轮询间隔至少 5 秒，事件触发的即时刷新与单次合并计时不受此限制。快路径不枚举 EDID/拓扑/全部窗口或更新完整厚度；同值不发布新 generation。epoch 关门与 owner 清理对称，不从任意 Shutdown 调用线程卸载 hook。
- 任务栏归属的已知方向与兼容枚举共用确定性候选解析。常驻按对应 dock 外沿判定且距离须小于厚度，拒绝仅接触屏外边界的邻屏矩形（包括单屏 Mini 快照）；自动隐藏保留跨边界候选，不能仅按矩形交叠面积归屏。同距离歧义只使用同 HWND/非零 PID、同屏名称/几何/DPI 的可信旧归属，不覆盖更近的新几何；无可靠信息时返回 Unknown，不依赖屏幕/方向遍历顺序。当前 EX 接口优先，副屏可信逐屏 autoHide 缓存优先于弱全局模式提示。
- 完整厚度允许真实变矮：主任务栏位置查询的可信完整值可立即更新；兼容副栏完整对齐的结构样本连续确认后更新。禁止用只增不减缓存永久保留旧高度；快显隐采样不改 UI 缩放标尺。
- Bar 的 desktopDockLine/protectBottomEdge 和 bounds/workArea/DPI/UI基准一起受 pending/presented 偶数 serial 保护。渲染、输入 tracker/重基准/blocked release 及居中启动预览消费同代数据。仅同屏任务栏线变化不重算用户 X、不把浮动栏吸底；稳定底栏复用原 0.4 秒 Y 属性动画与配置，重复目标不重播，反向从最后成功显示 Y 开始。拖动/吸附交接/恢复与 PPT/Whiteboard 优先，不引入第二个 Y 写者。
- 固定 held 的透明 HWND 按上述冻结合同允许越屏；其余桌面底部 autoHide 屏幕的 Bar 最终 viewport（包含最终直移量）下界 exclusive<=monitor.bottom-1，保护主体、描边、光影和回弹。source/size 改变用既有完整 ULW 替换清旧像素，稳定恢复 partial dirty；提交前位移改变须重新校验并保留重试。SetWindowPos 直移越界时保留最新输入目标、改走渲染提交，不能把旧位图直接移到底行。此条件策略与双画布 Desktop/PPT 恒定 1px 策略分别维护。
- 无窗口几何/状态机/真实动画类和失败路径测试不能代替实际 Explorer 动画时序、Shell 触发、UIAccess、多屏、Win7 或视觉性能验收；实际结果写任务 validation，不从配置存在推导支持结论。

## UI3 新按钮的笔震动接入（2026-10-20）

新增主栏注册按钮、形状/粗细表项或独立属性控件时，同时遵守 [pen-haptics.md](pen-haptics.md) 的独立偏好与业务接受点合同。公共按钮使用共享入口自动继承；独立状态机必须报告真实接受，不能把命中/Consumed 当作成功。保持 Pen 凭据、取消/禁用/去重、即时功能开关和可选设备回退，并补充相关回归。

## 设置原生外框的系统颜色与旧 Aero 合同

### 1. Scope / Trigger
设置原生外框颜色、caption、NCCALCSIZE、菜单与 Windows 7 兼容改动时适用，不扩展到主栏或其他窗口角色。

### 2. Signatures
`Window::UsesLegacySettingFrame()` 动态、缓存 RtlGetVersion 的 <6.2 判定；查询失败保守用旧 frame。`ResolveVisibleWindowFrameInsets(..., useThinTopBorder=true)` 仅现代恢复态可收薄顶部。

### 3. Contracts
- 设置外框 `DWMWA_BORDER_COLOR=DWMWA_COLOR_DEFAULT`，由系统处理获焦/失焦与用户边框着色偏好；不能用设置浅/深主题的固定灰色覆盖。
- 旧 Aero 标准隐藏创建后先 `GetSystemMenu(FALSE)` 建立 HWND 自有菜单，再仅清除 `WS_CAPTION`，保留 THICKFRAME/SYSMENU/MIN/MAX；复用既有 FRAMECHANGED/真实尺寸校正后才显示。现代 style 不变。
- 旧系统保留完整四周 sizing frame，不套用现代薄顶；不禁用 composition 或 DWM NC rendering 来掩盖按钮重复。
- captionless 旧窗口显式把 Alt+Space、图标菜单和标题栏右键接回 HWND 原生本地化系统菜单，按还原/最大化/最小化和窗口能力设置菜单项；命令仍走 WM_SYSCOMMAND，SC_CLOSE 隐藏设置。
- 菜单及 HWND 样式仅在窗口线程处理，不持 ImGui/render 锁进入 TrackPopupMenuEx；不使用 WTNCA_NOSYSMENU 破坏系统菜单，也不新增 Win7 缺失的 DLL 导入。

### 4. Validation & Error Matrix
菜单初始化/样式设置失败记录错误码并走既有创建回滚；首次创建、NCCALCSIZE 与最小尺寸共用同一几何。DPI/主题/composition 变化保留既有重算；本地菜单使用窗口持有副本，不调用 GetSystemMenu(TRUE) 重置。

### 5. Good / Base / Bad Cases
Good：现代系统外框随系统焦点着色，旧 Aero 只有一套 caption；Base：系统未启用强调边框时保留系统中性色；Bad：固定灰覆盖系统色、整个禁用 DWM，或删除 caption 后仍假定默认过程会显示菜单。

### 6. Tests Required
完整 Debug|ARM64 Solution 与 --no-window；旧/新 frame 的 round-trip、minimum、八方向 resize/client 边界和系统菜单状态回归。真实 HWND 样式/菜单用既有窗口测试，但仅有明确 GUI 授权才执行；Win11/headless 不能替代 Win7 Aero、焦点、Shell/Snap 和实际菜单视觉验收。

### 7. Wrong vs Correct
Wrong：在 Win7 恢复态保留现代 1px 顶部并让原生 caption 继续绘制；Correct：旧 Aero 四边原 frame、显式隐藏原生 caption 并保留原生菜单/系统命令。来源与证据见父任务 research/settings-win32-frame-research.md，实机未覆盖处必须标明。

## 设置 CI/CD 元数据与赞助正文布局

### 1. Scope / Trigger
修改版本页、CI/CD 详情或赞助图片下方说明时适用；不改变更新状态机、实际构建元数据或赞助链接。

### 2. Signatures
`Design::RenderCicdDetails(const CicdContent&) -> CicdAction` 接收真实 UTF-8 元数据并返回动作；`RenderSponsorThanks(const char*, float widthPixels)` 仅绘制说明并登记高度。

### 3. Contracts
- CI详情按当前真实文字宽度测完整高度，当前帧明确约束 Card 高度/内容，长工具链由外层页面滚动，不截入内部小视口；不裁掉字段、内部换行或长URL。
- 外链由 Setting.cpp 消费动作后打开，renderer不 ShellExecute；生产 signal1 注入结构不能残留测试假值，临时元数据仅存在局部测试夹具内存。
- 软件版本页先显示版本概览。主版本突出、后缀按需缩小，日期版本只显示有效日期。仅显示本次目标已确认的版本比较结果，重新检查、目标不符或获取失败时隐藏。保留真实架构、构建模式与来源、通道、构建时间及有条件的 CI 入口。更新日志和官网下载由 Setting.cpp 响应点击。
- 概览后依次是条件警告、用户信息、软件修复和更新偏好。更新偏好包含操作与下载进度、自动更新、独立 Informational 通道说明块、目标通道下拉行和目标架构。通道说明不挤入下拉行。总量未知或进度越界时隐藏进度条与百分比。下载或修复本身不能作为有新版本的依据。
- 赞助感谢文字位于图片卡片之外，以图片卡片宽度逐行居中，使用Body与TextPrimary；保留换行/完整高度及浅深主题，不硬编码只适合浅色的纯黑。
- 隐藏调整入口不等于修改实际功能值：SuperTop指示器只移除UI编辑，PPT加载页则遵守其独立强制禁用合同。

### 4. Validation & Error Matrix
短/长元数据、宽度变化和语言/字体变化均当帧重测；测试移除长fixture后高度应回缩。无真实CI数据时仍保持手动构建状态，不伪造CI记录。

### 5. Good / Base / Bad Cases
Good：外层滚动可到达最后MSBuild行，返回链接枚举而不在测试里打开浏览器；Bad：临时填值遗留生产，卡片仅上一帧AutoResize导致截断，或赞助文案仍为次要灰色。

### 6. Tests Required
既有headless用真实字体/renderer覆盖明暗、三语言、窄/常规宽、DPI、完整长文本/末行可达、真实导航动作、fixture移除重测与赞助文本颜色/逐行居中；完整ARM64 Solution、--no-window、i18n与格式检查。无GUI授权时不启动浏览器或产品窗口。

### 7. Wrong vs Correct
Wrong：把测试CI值写进settingCICD或让renderer执行外链；Correct：局部CicdContent夹具调用同一生产renderer，真实页面使用CI注入值并在外层消费动作。

## 设置主页推荐与专用反馈路由

### 1. Scope / Trigger
修改主页推荐/常用入口、社区联系方式或反馈页面/标题栏按钮时适用，保留品牌入场动画、地区链接和会话资源生命周期。

### 2. Signatures
`PageId::Feedback=15` 追加，不偏移旧路由；`HomeAction::Appearance/Shortcuts/TermsOfUse` 追加在既有枚举末尾；`RenderFeedback(ImTextureID, float, ImTextureID githubTexture=0) -> FeedbackAction` 返回 None/Issues/Questionnaire/Community/Contact（末尾追加）；`RenderFeedbackButton` 与 Debug 使用相同参数和私有标题栏 route button 实现。

### 3. Contracts
- 推荐设置按 Appearance/Draw；常用设置按 Basic/Shortcuts/Plugins/Feedback，基本说明只能对应操作模式、主栏排列和启动等实际内容，不再声称该页管理缩放。
- 简中 QQ 群标题与号码同行，号码沿用地区 Community 动作；繁体/英文直接以各自 GitHub Discussions 标题注册链接，不重复下一行地址。作者卡不再含旧问卷链接或 hover 二维码，页脚不再注册 Version 动作。
- Home 和标题栏反馈均导航到专用页；页内依次 Issues、原问卷、常驻二维码行，文案均说明支持问题和建议。二维码后保留地区社区、作者邮箱和 QQ 联系区；QQ/Discussions 使用相同地区分流，反馈页邮箱保留原 mailto，作者 QQ 点击复制，不伪造个人 QQ 直连。二维码复用原会话 TextureSettingSign[7]，右侧96 DIP宽、按比例定高，左侧一行标题和自然换行说明，扫码行显式 keepDescriptionInline，不能触发通用280 DIP说明退到操作区下方的策略；上/下/右使用同一行内距。原透明PNG模块和alpha不改，原生加载仅转换为白色alpha mask，由TextPrimary随主题着色。
- 作者卡简介与联系方式留12 DIP间隔，QQ和Email行使用无冒号的类型标签，标签/号码/邮箱和地区社区链接使用Body14与相同的8 DIP行内间距；首页 QQ/邮箱、反馈作者 QQ 使用 `CopyHyperlink(id,label,value)`，首页下方仅保留原 Support 赞助动作。共享复制控件在连续悬停内保存成功状态，移出、缺帧或原生隐藏输入重置时恢复提示；`SetCopyLabels` 由 `BindTextFonts` 注入本地化文案，Controls 不引入应用 i18n 聚合头。复制直接走 ImGui 剪贴板，renderer不返回外链动作。
- Issues 使用真实 GitHub PNG，默认白色alpha mask以TextPrimary着色；彩色插件图标保持默认白色tint。新增slot11纳入12槽的SRV/CPU缓存、预热/释放/设备重建流程，RC及工程图片登记齐全；不得另建资源生命周期。
- 页脚顺序为使用条款、官方网站、GitHub、Bili频道。TermsOfUse 在原生动作消费者按简中指向 https://www.inkeys.top/tos/zh-cn.html，繁中/英文指向 https://www.inkeys.top/tos/en-us.html；保留其他目标。
- 普通 SettingRow 与 BeginCard 共用 DrawCardSurface 的铺满背景和1物理像素描边，继续使用同一palette token，统一使用4 DIP圆角（2026-12-14 用户要求语言海报与其他块一致，8 DIP 仅留给弹层），并保留原child/padding/滚动scope栈合同。不能在赞助/EDID等页逐项改色或恢复旧Card随DPI取整描边/内缩填充造成的视觉差异。
- renderer 只返回动作，实际 Issues/问卷外链在 Setting.cpp 消费；页面测量/绘制和无窗口回归不能执行外链。标题栏反馈命中为 HTCLIENT，不能被系统拖窗/缩放格吞掉。
- Feedback/Debug 都不在侧栏占行；点击标题栏入口关闭紧凑模态浮层或窄窗覆盖导航，保留既有释放屏障，不穿透激活正文；进入时清空蓝色选中条，返回普通页重新锚定。

### 4. Validation & Error Matrix
窄宽/简繁英/DPI/浅深均重测；QR 纹理缺失时保留说明，异常比例回退 1。全局主题、配置、首页品牌/缓存逻辑不能因新增路由改变。原 CI signal1 继续为空/真实注入，不再次填人工预览数据。

### 5. Good / Base / Bad Cases
Good：不用 hover 即可扫描反馈卡，用户选择渠道后才触发外链；Bad：标题栏只画图标却未加入 Win32 命中，离开侧栏后旧选中条仍显示，或地区入口统改为同一链接。

### 6. Tests Required
真实 ImGui item 注册/点击覆盖推荐顺序、四个 common 目的地、地区 Community、Issues/问卷/社区/邮箱四反馈动作与无 hover QR DrawData/比例/宽度；真实导航浮层激活标题栏反馈并清选中；纯几何覆盖三按钮顺序、完整顶边命中、系统 DIP 一次缩放及最小窗/极窄预算。移除链接的回归必须使用原真实 scoped item ID，不能用未注册的任意字符串断言不存在。当前 ImGui 的 NavRectRel 相对 DC.CursorStartPos，取点击矩形必须用 WindowRectRelToAbs，不能只加 window.Pos，避免 CardPadding/scroll 导致小链接点击偏移。CPU 纹理回归仅识别二维码/GitHub显式 user TexRef，不调用未上传动态字库的 ImDrawCmd::GetTexID；不得为检查图片伪造字体 backend 上传状态。复制测试替换 Platform_SetClipboardTextFn 为内存mock，检查准确内容、真实tooltip文案与连续悬停/移出/隐藏重置，不写用户系统剪贴板。按图片顶点之前最近的同DrawList描边primitive核对二维码三边内距，不能用宽Y范围混入相邻卡片；核对主题tint，按描边mesh核对Row/Card在各DPI下的相同物理宽度，不能只比较常量。复用完整 ARM64 Solution、适用 --no-window、i18n 与编码/diff检查；`setting/design` 可定向检查复制/描边，不替代完整适用设置回归。

### 7. Wrong vs Correct
Wrong：反馈 HomeAction 继续直接打开问卷、二维码仅在 tooltip 出现；Correct：主页与标题栏进入同一专用页，真实两卡返回独立动作，原二维码在下方常驻。

## 主栏与控件静止字号及连续动画目标（2026-10-24）

### 1. Scope / Trigger

UI3主栏、属性面板及共用Bar renderer的PPT/白板分页文字适用；设置ImGui文字与启动预览排除。本节覆盖初版逐帧floor：用户后续要求仅静止字号/动画目标取整，动画中允许小数，结束时不能追加取整。

### 2. Signatures

- `Experimental.Inkeys3.UI3.AllowFractionalFontSize: IdtAtomic<bool> = false`，main.json、严格bool、NoUpload，key/默认不变。
- `UiFontCorrectionClass::Resolve(targetPixels, allowFractional, frame, context, duration)`：固定状态中的连续修正动画。
- `UIRendering::BeginFontFrame(time, context, targetZoom)`、`FontAnimationsActive()`：共享帧推进与有限续帧。
- `ResolveWordFontSize(context, word, currentSize, nominalTarget)`、`SetFontTargetZoom/Scale`、`FontTargetScope`：当前绘制轨迹与静止目标元数据分离。
- `BarPageSurface::SetFontTargetScale(double)`：接收PageControl缩放动画最终倍率。
- Word保留原始`size.val/tar`；`fontTargetSize`仅为逐帧派生SetDirect路径提供独立名义目标，`fontCorrection`由render owner持有。

### 3. Contracts

- T为原始最终静止物理字号：名义字号目标×目标frameZoom×目标Y向量的设备像素长度。关闭时Q=floor(T)、cTarget=Q/T；开启时cTarget=1。原始当前字号/内容/几何轨迹乘连续cCurrent，不对当前帧floor。
- 只有真实目标变化才重定向，c从当前动画值继续，同目标不重启。首次/禁动画/forceReplace可直达目标；共享dt=0保持当前值，同一word/固定样式每帧至多推进一次。原raw字号/中点/曲线/幂等保持，不用新的独立时钟或无界map。
- T=0的退出几何已自然归零，保留当前有效c避免除0及再打开额外放大；0<T<1的静止目标Q=0则修正到0。动画中间字号允许小于1px，不强行钳到1px。
- 开合式弹出面板（2026-11-26 修订）：主栏绘制/橡皮/撤回/几何属性窗、颜色选择器、More（真实主栏与组件页预览共用 `PositionContentMore`）及 Scene 菜单面板，名义目标一律取**展开态**倍率（几何进度=1，父子组合 `BarAttributePanelFrame::expandedPose`），与开合方向、进度及 `.tar` 无关；收起到非零紧凑倍率（约0.16）的目标不参与取整，否则约2px的收起目标Q/T误差达30%–50%，c再以EaseInOutCubic插值，与面板Back曲线叠加成“展开到位后放大、收起前偏小”。如此一次开合内T恒定、c恒定，字号全程与面板等比，静止展开仍为整数像素，收起后c停在展开值、重开无尾段。收起到0的弹窗仍走T=0保持分支。
- 形状编辑浮条（`ShapeEditorSurface::Impl`，2026-11-26）持有独立 renderer：`Draw` 开头必须 `BeginFontFrame(now,{0,1,false,true},scale)` 重置目标变换（保持立即落定、无修正动画），每层内容前 `SetFontTargetScale(fontTargetScales[layer])`；工具栏/参数/色板/取色器的展开态倍率在布局阶段按几何进度1求出并经 `FitEditorPose` 约束（取色器用 `ResolveEditorPickerPose(1.0,…)`）。宿主 DC 原始变换为单位矩阵，故目标Y向量 {0,展开态倍率} 即静止实际变换。未设置目标的独立 renderer 会退回当前DC缩放并逐帧floor，属错误用法。
- 后续“属性窗/More 用户展开倍率”必须乘在展开态 pose 上（几何与字号同源），不得作为额外DC变换叠加。落点：`UiResolvePanelFrame` 的 `expandedPose`、`PositionContentMore` 的 `scale` 展开端与 `fontTargetScale`、RenderLoop 的 `drawAttributeFontTargetScale`/`fontPanelTargetScale`、`ColorPicker::Layout` 的 `fontPickerTargetScale`。
- 当前DC仅描述实际连续轨迹；动画终点显式组合绝对目标Y向量。禁止用当前FLOAT矩阵与double目标/当前比值反推终点：13×float(0.95)/0.95可能得到12.999999836…并误截断12。不得加epsilon或round掩盖，静态默认入口可用实际DC。
- DIP目标向量的物理长度为hypot(targetY.x*dpiX/96,targetY.y*dpiY/96)，PIXELS模式DPI因子为1；frameZoom已含屏幕/UI基准，不重复乘显示器DPI。
- 公共/固定/手工按钮传press.tar，按住的静止端点也取整；contentScale只乘连续当前值，其换字终点为1，不用中点反复生成目标。父/子panel用展开态pose组合，Eraser/Recall等SetDirect(nominal*currentPose)另供nominal*expandedPose。
- 主栏显示倍率用displayUiBaseScale.tar×configZoom；分页由AnimatedBounds.targetScale交给Scene。Advance→SetBounds→同now Render顺序也须同步最新目标，不冻结旧scale。tooltip/dock用源progress.tar，不能从派生SetDirect的radius.tar猜终点。
- body恢复目标Y为1，直接拖住通过ResolveBarBottomDockFontTargetScale消费已解析mapping中的rigidOverlayTranslationYDip（即真实抓手偏移），不能再读未经重基准的frame输入；捕获下端点弹簧目标保持0。纯X变形不影响字号高度。dock使用自身word修正状态，FPS和细刻度分别用固定有界样式状态；细刻度字体未乘面板动画scale，不重复添加。
- 修正活动必须进入绘制前的demand/damage及Continue判断，源几何结束后仍推进c尾段，落定后回idle。隐藏/不可绘制内容不无限唤醒；同frame重复draw、失败重试、资源重建不能重复推进或重置c到新目标。
- MeasureText仍用未截断逻辑字号和ceil作为保守布局上界，不随字号阶跃重排；文字格式与细刻度cache key使用实际本帧字号。图标/几何、抗锯齿和透明合成不变。
- 实验标题仍为“允许界面字体以非整数像素尺寸渲染”，三语说明明确静止字号取整、动画连续；设置文字自身的渲染方式不改，保存/轻唤醒沿用既有路径。

### 4. Validation & Error Matrix

| 条件 | 行为 |
| --- | --- |
| 13DIP×0.6静止目标，关闭 | 7px |
| 原始字号13→15DIP，zoom=0.6 | 7→9px，动画中允许连续小数 |
| 相同目标重复提交/同frame重复draw | 不重启、不重复推进 |
| 动画中改目标或反向 | 当前c作为起点，dt=0不跳 |
| 源几何已落定、c仍在途 | 持续damage/Continue至修正完成 |
| 动画结束至首idle帧 | 同一最终整数值，不再floor |
| 禁动画/强制替换 | 直接到相同静止目标 |
| 13px释放目标、FLOAT当前0.95 | 目标保持13，不误截断12 |
| 开合式面板收起到紧凑倍率/反向重开 | T取展开态不变，c恒定，字号全程与面板等比，落定无尾段 |

### 5. Good / Base / Bad Cases

Good：原始轨迹×连续目标修正，静止末态自动落到Q。Base：开启时目标系数1，保留原始目标和曲线。Bad：floor(current)、全窗animating时放行后末帧补floor、修改raw size.tar、从每帧派生SetDirect猜终点、仅Word内推进而绘制前idle已早退。

### 6. Tests Required

真实生产修正动画覆盖中间小数/两端整数、dt=0重定向、重复目标/同帧、末帧至idle、禁动画与0目标退出再打开。真实D2D覆盖按压按住/释放、内容缩放、panel当前/目标pose、显示/分页目标倍率、DPI/PIXELS/非均匀变换及13px整数边界。生产调度验证c尾段Continue/damage，不能只测试helper返回值。开合式面板覆盖：More 开合/完整收起/反向重开逐帧等比（`app/bar-eraser-offscreen`），`ResolveBarAttributePanelFrame` 开合全程 expandedPose 恒等展开态（headless eraser_attribute_tests），绘制属性窗收起后笔型/粗细显示/档位数字 fontTargetSize 仍为展开字号（`app/bar-attribute-dirty`）。复用完整Debug|ARM64 solution、Headless --no-window、既有无HWND字体离屏入口、三语及编码/diff检查；实机观感另行观察。

### 7. Wrong vs Correct

```cpp
// Wrong：动画当前采样跨整数档，或者结束时突然补截断。
fontSize = floor(currentSize * currentPixelsPerUnit) / currentPixelsPerUnit;
// Correct：动画内部投影稳定目标，原始采样乘连续修正值。
coefficient = correction.Resolve(stableTargetPixels, allowFractional, frame, context, duration);
fontSize = currentSize * coefficient;
```

## UI3 原生窗口候选与真实回执（2026-10-28）

### 1. Scope / Trigger

适用于 PageControl 的渲染提交及其原生窗口准备；原 Whiteboard Freeze 背景客户端已于 2026-12-03 删除，白板背景由 Draw3 绘制，不经过窗口候选。Window Service 仍为唯一 HWND owner；D2D/GetDC/ULW 仍由现有共享 render owner 执行。

### 2. Signatures

- `WindowCandidate{frameSerial, workspaceRevision, count, targets[2]}`；target 包含 `role/hwnd/generation/bounds/applyBounds/verifyBounds/visibility/promote/presentationRevision/requirePresentationMatch`。
- `Service::PublishCandidate(candidate) -> uint64_t`；零表示未接纳，保留请求后 Retry。
- `TryReadCandidateReceipt(primaryRole, revision)`、`CandidateCurrent(primaryRole, revision)`、`CancelCandidate(primaryRole, revision)`；全部不跨 owner 等待。
- `WindowCandidateReceipt{revision, frameSerial, workspaceRevision, phase, count, actual[2], completedMask, error, rollbackError, latencyMicroseconds, completedTicks}`；实际 surface 包含 `hwnd/generation/bounds/visible/iconic/known/presentationRevision`。
- `SurfaceSnapshot(role)` 返回 owner 已发布的固定快照，未知或争用返回空/unknown；不得以 desired 替代实际事实。
- `BarPageSurface::CapturePresentationCandidate()` / `CommitPresentationCandidate(serial, inputEnabled)` 保留一份固定命中候选及其 damage revision。

### 3. Contracts

- UI 发布/读取仅尝试固定槽短锁，owner 不持 mailbox 锁执行 HWND 调用。按 role/pair latest-wins 合并；slot 与所有参与 role 的 revision 同时匹配才可确认，取消/重建/重启不复用旧版本。
- ULW 已同时提交像素与位置时，候选使用 `applyBounds=false, verifyBounds=true`。owner 核验实际矩形，不重复移动；失败补偿只恢复实际写入的字段，禁止 visibility-only 失败把旧 bounds 写回新的 ULW 像素。
- 普通相同 bounds/Show/Hide 幂等；普通 Show 不隐式整组 Refresh 或 promote。明确 Pointer Down、workspace/topology/band/owner 改变及真实恢复才进入相应层级策略。
- 像素在完整 GetDC/ULW/ReleaseDC/EndDraw 成功时已由场景内表面帧管线受理（任务 12-06 D Q-D1）；只有当前精确 native 回执也成功，才提交捕获的命中、几何及页码 UI-ready。回执不得提交后来计算的命中；回执失败时整窗重画，捕获后的新损伤留在管线里。
- 新几何或业务身份正在等待 ACK 时不接纳对应新输入；已有合法手势及相同几何/身份的旧成功快照不因每个反馈像素刷新而取消。旧快照的保留不授予新身份权限。
- （2026-12-24）只改变页码、目标或例行换页准备的发布不算新身份，点击保持开放：`SamePptClickMeaning` 判定，`inputPublicationRevision` 只在点击含义变化时推进。结束页切换、场次、布局、可见性、遮挡、真实故障仍须等 ACK。页码 UI-ready 与墨迹开放始终要求完整回执，不受此放宽影响。
- （2026-12-24）翻页栏等待回执或锁定时，已确认轮廓内返回 `HTCLIENT` 吃掉点击，不得让点击落到画布；隐藏、透明圆角和阴影边距返回 `HTTRANSPARENT`。首次显现回执之前、淡出期间，以及新几何比已确认轮廓多出的部分仍会穿透。
- （2026-12-24）画布显隐、穿透命令已是目标状态且画布策略也无变化时（`CanvasCommandChangesNothing`）不作废候选，也不把其他窗口的快照标为未知；执行后若失败，或翻页栏、主栏的显隐与位置有变，照常作废。状态循环每次唤醒都会提交这些命令，若重复确认也作废候选，唤醒频率超过约 60 次/秒翻页栏就永远等不到回执。
- 输入屏障仍关闭时不得进入 Idle，须重新提交候选。等待超过 1 秒由 `[PagerInput] result=stalled` 记录。
- 桌面覆盖层组因白板而整体隐藏期间，显示型候选（`visibility=Show`）不被接纳，调用方保留请求并 Retry；Hide 与保持显隐的候选不受影响。
- pair 必须完整 mask 与两个实际身份都匹配；第二窗失败回滚第一窗，未完成的恢复继续持有原责任。停机/安全 Hide 的 generation 检查必须在安全覆盖锁存之前完成。

### 4. Validation & Error Matrix

| 条件 | 行为 |
| --- | --- |
| owner 延迟 | 当前客户端 Retry，其他 Scheduler 客户端继续推进，不提前发布 UI-ready |
| 新 pair 覆盖旧 singleton / 连续 bounds | 只执行最新未消费候选，旧回执不确认新 role 状态 |
| ULW 成功、原生失败或取消 | 旧成功命中快照保留，整窗重画，按原失败恢复责任重试 |
| HWND generation 改变 | 迟到帧/回执拒绝，不复活 prepared |
| pair 半完成 | mask 不完整，不能发布成对成功 |

### 5. Good / Base / Bad Cases

Good：ULW 四步成功即由表面帧管线受理像素，owner 精确核验后再提交捕获的命中快照。Base：没有新像素且 native 未决时只续回执。Bad：入队即清损伤、等回执才确认像素、拿当前 Scene 确认旧帧，或将逐帧整组排序仅移到另一线程。

### 6. Tests Required

`app/page-control-canvas-interference` 覆盖画布命令高频干扰、窗口线程繁忙、普通翻页不关闭点击、等待期间遮挡与自行恢复。`app/page-control-hidden` 覆盖真实生产 mailbox 红绿、owner 延迟时其他客户端推进、普通 Show 零整组提升、幂等显隐、过期/取消/代际、pair 第二窗失败回滚、完整 ACK 前命中/UI-ready 门禁。完整 Debug|ARM64 solution 与相关 no-window/hidden/offscreen/state 回归；性能使用屏外真实四 HWND 的生产 RenderSurface。实际结果及未覆盖项以任务 verification 为准，不能由本合同宣称已通过。

### 7. Wrong vs Correct

Wrong：`PresentScene(); service.Show(role); scene.CommitPresented();`（回执前就提交命中），共享 render callback 同步等待窗口 owner。

Correct：`PresentPageFrame` 四步成功即受理像素后发布 candidate，返回 Retry/Continue；后续仅在完整匹配 receipt 时提交该捕获帧的命中，失败保留原成功命中快照并整窗重画。

## UI3 直移与工作区异步协调（2026-10-29）

### 1. Scope / Trigger

PageControl 成对拖动、Bar 主按钮直移、显式层级提升，以及 StateMonitoring 在桌面与 PPT 之间的 Prepare/Complete 交接适用；涉及白板的切换走环境切换事务（whiteboard.md“独立白板窗口与环境切换”）。复用原三态状态机、Window overlay owner 和共享 RenderPipeline。

### 2. Signatures

- `Service::TryAcquirePresentationLease(first, second=WindowRole::Count)` 返回 move-only `SurfacePresentationLease`；`Revision(role)` / `PixelsChanged(role)` / `Reset()`。
- `RequestCancelCandidatePreservingReceipt(role, revision)` / `TryReadCandidateRetirement(role, revision)` 只管理原生责任退休；退休回执不是 UI-ready 证据。
- `RequestPromotePptWindow(role)`、`RequestTopmostRefreshAsync()`：返回接纳状态，不表示已经成功。
- `RequestPrepareWorkspaceWindowPolicy(policy, guard)`、`RequestCompleteWorkspaceWindowPolicy(policy, prepared, guard)` 返回独立 `WorkspaceWindowReceipt`，含 `Phase/Cancel/Current/Prepared/Revision`。
- `SetWorkspaceProgressObserver(callback)`：实际快照/终态发布后的轻量通知；取消订阅排空正在执行的回调。
- `NotifyProductWorkspaceProgress()` 与 `WaitForProductRuntimeRevision(revision, timeout, waitWhileStopped=false)` 复用原 runtime 信号；仅 StateMonitoring 使用 stopped 等待选项。

### 3. Contracts

- 原生 bounds/rollback 和相同 role 的 ULW 通过一次 CAS 互斥，无自旋、无跨 owner 等待。失败回滚仍执行时，租约与恢复责任一起保留；排队槽等待 release 事件或原命令期限，不自置事件形成忙循环。
- 每次实际成功 ULW 推进 presentationRevision，包括后续 EndDraw 失败的情况；旧成功位图的直移必须匹配其原像素版本，不能把旧 bounds 升级为当前观察到的更大版本。完整成功前不恢复直移缓存资格。
- 原生 completion 提交与候选取消在同一个原子边界裁决；已真实提交但未读取的移动必须保留回执，不能把它改成无回滚的 Cancelled/mask=0。中央 FinishBottomDockTransition(true) 在稳定 serial 发布前退休旧直移；请求发布后还要复查 serial/session/barrier，关闭漏取消窗口。忙碌或回执暂不可读时保留责任，不能凭空重基准。
- pair 入队不是成功；完整 mask、两面 HWND/generation、pixel revision、目标几何及 drag/session 身份全部匹配后才提交双面状态。最后 Move+Up 即使没有后续输入也必须收敛；普通位置不播放历史动画，中轴吸附仍保留原短动画。
- Bar 保留 translation、geometry/deferred barrier、固定 held/release surface、Up 吸收和命中逆映射；旧窗口结果不能把新位图拉回，也不能越过新 dock/center/display 屏障先搬旧位图。测试同步 sink 与产品异步回执分开验证。
- 显式 promote/根刷新为稀疏事件，绑定提交时原生身份，沿既有队列/恢复处理；普通像素候选不能覆盖事件意图。没有恢复/交互/政策变化时不重复全组排序。
- StateMonitoring 沿原 request→Prepare回执→Host/UI ready→Complete回执→Committed 推进。回执 payload/真实窗口快照先于终态和通知发布；Current 校验原生真值版本，已取消/旧代际命令不能仅凭出队就使新回执失效。
- 新 policy/product/Host/PPT 身份到来时取消旧请求；Executing 不是退休，继续保留恢复责任，不能提前发源补偿或绕过屏障。仅真实 Rejected 退休允许原有源预览补偿。
- Complete 的前台基线在该请求入队前捕获一次，匹配成功后重基准一次；轮询不能重新捕获并放宽原焦点许可。
- 原生回执的进展只唤醒，不伪造 ready。250ms 兜底保持；失败按 Wait/NativePrepare/NativeComplete 分类，各类别自上次真实进展起连续 15 秒仍失败才判死（退避 250ms 起翻倍、上限 2s 且不越过判死时刻；超时后仍卡在 Executing 的原生操作到期同样判死，但仍等其退休后才清理）；一拍内密集通知不能加速消耗无进展失败预算，进展仍比较真实输出/内容/UI 身份。
- UI 工具的 SyncDraw3State 立即发布业务/bridge 状态与最新 Setting owner 期望，再轻量唤醒协调线程；原生 reconciliation 不在共享输入 worker 内执行。启动前显式生命周期 reconciliation 保持。

### 4. Validation & Error Matrix

| 交错 | 必须结果 |
| --- | --- |
| ULW 持有单 role lease | 同 role/pair owner 命令延后，其他 role 可推进 |
| pair 第二面失败且回滚未结束 | 不释放 lease、不确认半对、不忙转 |
| 新像素代次 / 新几何屏障 | 旧直移拒绝，不能升级旧成功 bounds 的版本 |
| Prepare/Complete Queued / Executing 被取消 | 未开始不执行；在途先退休恢复，再接受新责任 |
| 原生回执完成且 Draw3 没有新帧 | 通知立即唤醒原等待，仍核完整 ACK |
| 重复通知或停止中的 Host | 不忙轮询、不提前失败、不清独立故障门 |

### 5. Good / Base / Bad Cases

Good：最后一次 Up 由完整回执吸收；原生回执完成直接唤醒协调器。Base：启动/停止保留必要同步。Bad：以入队 true 更新命中、丢弃 Executing 责任、每次通知扣一次失败次数，或用新版 native revision 掩盖旧像素。

### 6. Tests Required

生产 lease/mailbox/期限/错误记录测试、真实 pair 失败回滚与最后 Up、Bar native/ULW/屏障交错、异步政策回执与旧 token、停止态/无丢唤醒、无进展预算红绿；完整 solution Debug|ARM64、hidden/offscreen/state/headless 及同口径性能复验。真实 Office/WPS/任务栏/设备覆盖另列，不能由 fixture 推定。

### 7. Wrong vs Correct

Wrong：`if (PublishCandidate(move)) CommitDragPairDirect();` 或 `if (wake) CommitWorkspace();`。

Correct：发布后保留 pending，非阻塞读取完整匹配回执；仅最终所有像素、窗口、业务身份和输入 fence 条件成立时提交原状态机。

## Scenario: Page 加载状态：整体变浅、内侧边缘环与页码槽状态词（2026-11-05）

本节取代 2026-11-01 的“右上角延迟环形指示器”。白板与 PPT 共用同一个 `PageLoadingIndicator`，旧的白板 `DrawBusyRing`/`Bar.BusyRing.h` 已删除。

### 1. Scope / Trigger
白板翻页等待、PPT 翻页等待/页面准备、PPT 画布恢复中（`Recovering`）及失败类（冲突/读取/显示/故障）在页码控件上的表现。短暂跳变（<500ms）不出现任何文字、变浅或环。

### 2. Signatures
- `Bar.PageLoadingIndicator.h`：`PageLoadState { None, Loading, RetryableFailed, FinalFailed }`；`PageLoadingIndicator::Advance(now,session,allowed,state,dt,speed,animations,Curve)`；公共输出 `reached`（文字/变浅门）、`Dim()`、`Ring()`、`phase`；`WakeDeadline/NeedsFrames`；纯函数 `PageLoadingArcAt(phase,animations)`、`PageLoadingEase`；常量在 `PageLoadingStyle`。稳定 `PageLoadingDeadline::Publish/Consume` 不变。
- `BarPageSurfaceContent`：`loadState`（`BarPageLoadState`，数值同 `PageLoadState`）、`currentPage/totalPage`（恒为常态页码）、`statusPrimary/statusSecondary`（门控到点后替换对应槽，空串=不替换）。`loadingSession`：PPT 为场次，白板用固定非零 `WhiteboardLoadingSession`。
- `PageControl.cpp::AssignLoadState`：唯一的“业务状态→`loadState`+状态词+`interactive`”映射；`BarPageSurface::SetLoadingIndicatorVisible` 对 PPT 与白板可见态都开放。

### 3. Contracts
- **页码槽状态表**（左=当前页码槽，右=原 `/N` 槽）：白板/PPT 翻页等待=左页码不变、右 `Wait`，加载环+整窗口变浅；PPT `Recovering`=右 `Recovering`，同上；失败类可重试=左原因词、右 `Retry`，页码按钮可点且不变浅、无环，上/下一页不可点并变浅；失败类不可重试（终态）=左页码不变、右原因词，环退场，整窗口保持变浅且不可点。`Loading` 文案已删除。
- **500ms 门控**：`deadline=now+500ms`；文字切换、变浅、环都在 `reached` 之后才发生；回到 `None` 立即关门并清 deadline；`Loading→FinalFailed` 等非 `None` 间切换不重置 deadline。变浅（180ms/140ms 曲线）与环淡入淡出各自轨道；文字到点直接 `TransitionToString`，纯页码间仍 Immediate。可重试失败的页码按钮在 `reached` 之前保持不可点。上/下一页在 `recovery.kind!=None` 时命中即锁（`interactive=false`），视觉变浅仍等门控。
- **变浅**：视觉 enabled 由 `LoadingDimmed(id)` 决定（Loading/终态=全部按钮；可重试失败=仅不可点的上/下一页）；命中仍用 `interactive/enabled`，二者独立。通用禁用变浅只覆盖图标与主文字，`pageTotal` 由 Scene 独立持有，必须在 `AdvanceButtonVisual` 前用 `GetThemeDisabledContentOpacity()` 同口径 `pct.SetTar`，否则 `/N` 或状态词不变浅。
- **环几何**：沿页码按钮边框内侧的圆角矩形（内缩=边框厚度+间隙+半线宽，中心线圆角直接取按钮 `rw`（与按钮圆角一致，放不下才收小）），起点顶边中点顺时针；线宽 2.5DIP、无轨道、`IconPrimary`、圆角端帽。用缓存 `ID2D1PathGeometry` + 每帧自定义 dash（`dashes={(L-W)/W,(P-(L-W))/W}`，`dashOffset=(P-start*P)/W`）描边，圆角端帽向两端各延伸半个线宽故弧长扣除一个线宽；尺寸/圆角变化重建路径，设备丢失/新一段失败时 `ResetRingResources`。
- **非线性运动**：`PageLoadingArcAt` 以头部先行/尾部追赶的 in-out 缓动配合每周期 0.3 圈的基础旋转，弧长在 `MinArc=.10` 与约 .6 周长之间伸缩；仅 `ring>0` 且动画开启时推进 `phase`，退场后保留，设备资源重建不影响相位；全局动画关闭用固定弧（长 .25，起点 0）。
- 装饰资源失败只跳过环，不影响数字/状态/业务；`NeedsFrames` 稳定（终态失败/可重试失败/静态环）后必须能 Idle；到期仍由原子 deadline + `WakeInteractionWorker`。
- 损伤：环可见期间每帧只损伤页码按钮包络（+`AntialiasOutset`），各按钮变浅过渡由自身视觉结果登记。

### 4. Validation & Error Matrix
| 条件 | 必须行为 |
| --- | --- |
| 499/500ms 及 dt0 | 门槛前无文字/变浅/环像素；到期保留入场需求；全局动画 off 也不提前 |
| 同目标、同帧 false→true | 新段重计 500ms，旧环/变浅从当前值连续退场 |
| Loading→FinalFailed | 环退场、灰色保持、deadline 不重置，稳定后 Idle |
| 失败类可重试 | 页码按钮可点（门控后）、不变浅、无环；上/下一页变浅 |
| 设备重建/装饰失败 | 相位保持；失败降级且不影响数字 ACK |
| 20 语言 | `Wait/Recovering/Retry/原因词` 在右槽宽度（70DIP，无自动缩放）内；左槽原因词按主标签缩放后不小于一半字号 |

### 5. Good / Base / Bad Cases
Good：真实 worker deadline 唤醒；环、文字、变浅像素 partial 与 full 相等；环与状态词只落在页码按钮内，其余控件与“仅变浅”参照一致。Base：短等待整段无像素变化。Bad：状态文字立即切换而变浅晚半秒；用 `content.switching` 直接驱动视觉；忘记给 `pageTotal` 设变浅；为环保留旧 `ringTrack`。

### 6. Tests Required
`Tests/bar/page_control.test.cpp::TestPageLoadingRingClock`（门控、三轨道、终态失败、弧连续性）；`bar-eraser-offscreen-test`（真实 Scene 像素：门控、环仅在页码按钮内、变浅、四表面/三倍率、设备重建、同帧重启、禁动画、状态文字过渡、20 语言槽宽）；`i18n.ps1 check/sync`。

### 7. Wrong vs Correct
Wrong：用动画dt数满1秒、沿共享Animated标记让窗口不退场，或借装饰初始化失败修改页面状态。
Correct：绝对deadline+原worker唤醒，独立视觉需求/本地缓存资源/实际像素和生命周期验证，所有业务门保持。
Wrong：把“Loading”写进左槽；让白板与 PPT 各用一套延迟/环；文字先切换、环/变浅走另一个门。
Correct：`AssignLoadState` 单一映射 + 单一 500ms 指示器，三个输出（文字/变浅/环）共用同一截止。

## 主栏状态指示器发布与呈现合同（2026-11-02 阶段 1–3，2026-11-04 v2 视觉重设计）

### 1. Scope / Trigger
UI3 主按钮的状态胶囊、停靠方块轨道、同心弧展开、指示环/进度环及设置调试入口适用。纯策略在 `Bar.StatusIndicator.h`，生产接线在同名 `.cpp`；正式 PPT/WPS、超级置顶、更新源、配置迁移和版本页直达均已接入。

### 2. Signatures
- `PublishStatusIndicator(const StatusIndicatorSpec&)`、`RetireStatusIndicator(uint64_t)`、`PublishStatusIndicatorProgress(uint64_t,float,bool)`、`SetStatusIndicatorOptions(bool,bool,bool,bool)`；均经 Bar Main 分区导出。
- `DebugAddRandomStatusIndicator()`、`DebugRemoveStatusIndicator()`、`StatusIndicatorCount()`、`DebugStatusIndicatorCount()`；计数为原子快照，删除计数只含未退场的持久调试项。
- `StatusIndicatorModel::{Advance,NeedsFrames,WakeDeadline}`；`BarStatusIndicatorPanel::{Advance,Layout,Draw,CommitPresented,Pointer,PollDeadline}`。

### 3. Contracts
- 任意发布线程只把值型命令加入 mutex 队列并唤醒；渲染线程消费命令，独占模型、文本/图标和 D2D 缓存；输入 worker 只读成功呈现的几何快照并发布命令，不直接写模型/设备。
- 同 key 更新不重放出现；最多 25 项，调试添加必须在 render drain 再核对容量。关闭类型时保留持久注册，重新启用直接以收起态出现；通知不进入常驻轨道。
- 仅最前展开项计真实 3s，队尾不偷跑计时；动画关闭/速率仅影响过渡。v2 外形全部为主栏材质圆角矩形：胶囊同“底栏模式”指示器（高 30、圆角 6、13 DIP 粗体、左侧 18 DIP 图标、宽上限 160），竖直中心压在主按钮上边框（倒转压下边框）；停靠方块 18 DIP/圆角 4，中心落在超椭圆边框右端；同心弧方块 28 DIP 紧挨、以正上/正下对称。测量与绘制使用同一字体，长文在 3s 内滚完并两端渐隐。
- 环为单通道：可读队首独占其真实 3s，颜色为队首 accent，自身 progress.active 时显示实时进度段，否则显示普通环；队列空后恢复可见、未退场的进行中进度，多进度沿用 idleProgress，直到该周期结束再选择另一项。绘制模式目标为空、双层淡出但保留状态。进度逐条目持有，后台 display 也持续平滑追随 target，同周期单调不减、回零被吸收、失败结束周期但条目保留。确认完成时仅当前目标源的可见层正在显示该进度才满环停留 ProgressCompleteLinger（3s）；后台完成或停留中被新队首接走立即 active=false，未确认完成的 100% 段继续呼吸。普通环/进度段/颜色/owner 切换统一用 rings[0] 旧层淡出（RingOut=.20s）、rings[1] 新层延迟 RingGap=.12s×旧层剩余 opacity 后淡入（RingIn=.30s），短暂重叠、逐层保留原色与独立 breathStart，禁止颜色插值；快速换主只保留更显眼的一层淡出，animations=false 直接切换。淡出层冻结 argb/value，条目删除仍能画完；Advance 先进度后环，使完成周期在让位当帧结束。模拟下载逐项推进各自周期，绘制模式只影响环目标。
- 停靠方块夹在不含指示器贡献的 baseBounds（着陆轻弹短暂探出时计 overflow）；胶囊、飞行中方块与同心弧允许越界，`reserveBounds` 从首帧预留出现回弹峰值、飞行弧线与选中胶囊包络，并遵守既有 viewport/capacity/dirty 事务，收起尾段清除旧像素。
- `【用户确认 2026-11-18】` 小图标态（停靠方块压在主按钮边框上的常驻态）**不得影响窗口大小**：窗口按不含指示器贡献的 baseBounds 定尺寸，`OverflowBounds()` 在稳态为空，不并入 `visibleContentBounds`。它的脏区（`Bounds()`，含光晕外扩 `GlowOutsetDip`）可以越出窗口边缘，越出部分由窗口裁掉，这是正确行为，不能为了让脏区完全落在窗口内而把窗口上沿抬高。窗口上沿只在多步形状步骤栏或“底栏模式”提示栏出现时抬高；胶囊、飞行中方块与同心弧的临时越界预留按上一条处理。
- 收起为弹簧驱动：morph 收进图标 → 延迟 0.1s 后 flight 沿三次贝塞尔先向内（正常向下、倒转向上）离开展开胶囊区域，内侧横移后竖直回到槽 0；层级只在方块完全离开胶囊区域（`FlightPath::clearAt`）时从胶囊之上切到胶囊之下，往返对称，弧上方块同处胶囊之下，任何过渡都不允许相交时换层。新状态发布时立即收回重新展开胶囊或同心弧（`DismissSelection`）；越过 0.97 才着陆占槽（其余方块此刻才让位）并轻弹。延迟在帧内到期只推进剩余时间，几何与帧率无关。单个停靠方块点击按逆过程就地重新展开，再点/点外部/3s 收回；新版本方块仍执行动作。
- 组合成：上层外形以几何遮罩遮挡下层，整项 opacity（停靠 0.5、出现/退场）用一次 PushLayer 合成；禁止逐元素半透明叠加或“看不见就不画”。表面走 themeSurface+residentSurface（用户背景透明度、PPT 闲置淡化），强调色边框/图标/文字乘常驻内容透明度；强调色按材质在 OKLCH 中校正明度。环/进度环 1.5 DIP，仅开启光影时有强调色几何预模糊光晕。
- Fan 内注销/过滤/驱逐持久状态时，先冻结旧弧容量与各项槽位并启动收起，归零后再释放；不能先用新数量重算离散角度而瞬移。普通圆形轨道继续使用实时补位弹簧。
- 停靠方块压在主按钮边框上：命中时伸进主按钮超椭圆内部超过 `MainButtonYield`（3 DIP）的部分让给主按钮，避免点击主按钮误展开同心弧。
- 过滤单方块重新展开态时归一回停靠并清除选择；更新源完成后再次进入 Downloading 清除上周期缓存，由首次正进度经 SetProgress 开启新周期；停靠与着陆层内按当前 dockTarget 排名（0 最新）分配有界 Z 序，禁止对累计 dockSerial 取模。
- 正式状态源：PPT/WPS 在 `IdtPlug-in.cpp` 新场次开始边沿发布、`EndSession` 注销（同场重新锚定与白板往返不触发）；超级置顶在 I18n 就绪后按 `hasSuperTop` 发布一次；新版本由交互 worker 的 `PollDeadline` 以 `StatusIndicatorUpdateTracker` 读取 `AutomaticUpdateState` 与字节进度（下载中 10Hz、其余 1Hz），点击执行 `Setting::ShowSoftwareVersion()`。正式状态文案在绘制时按当前语言取。
- 指示器和主按钮使用同一 Grip 变换，命中做同源逆映射；只有完整呈现成功才 CommitPresented。hover/press 复用既有按钮曲线、驻留淡出与抬手后等待移动的抑制，笔反馈只在真实接受点发送。
- NeedsFrames 只为仍在变化/滚动/呼吸的视觉续帧；绝对截止经已有交互 worker 唤醒，不增线程。发布后首帧前就被过滤/收起的项，必须清掉未初始化槽位标记，避免永久续帧。

### 4. Validation & Error Matrix
| 条件 | 必须结果 |
| --- | --- |
| 同 key 发布 / 类型关闭再打开 | 更新字段但不重放；恢复为圆形 |
| 首帧前过滤或点击收起 | 动画落定后 NeedsFrames=false，无永久忙循环 |
| 新圆形加入/旧项删除 | 新右旧左、按收起顺序堆叠，空位动画补齐 |
| 两条模拟下载重叠 / 线路进度回零 | 单一 owner 正常推进；同周期显示不回退 |
| Fan 打开/关闭、呈现失败 | 首帧包络足够；旧命中快照保留至成功 |
| 仅有稳态圆形 | 不持续请求帧，仅等待真实事件或截止 |

### 5. Good / Base / Bad Cases
- Good：设置页只入队，渲染 owner 在同帧更新布局/dirty，完整成功后发布命中。
- Base：没有状态时不扩大窗口、不维持动画帧；只有小图标（停靠方块）时同样不扩大窗口，脏区越出窗口边缘由窗口裁掉。
- Bad：设置线程改模型；以布局候选提前确认命中；给多个 key 每帧写单个进度状态；把 snapStack 留在已隐藏条目上。

### 6. Tests Required
- `Tests/bar/status_indicator.test.cpp` 直接覆盖生产纯模型的去重、过滤、25 上限、队首计时、轨道补位、正常边界/Fan 镜像、滚动、进度、绘制门禁与首帧前取消后的 idle。
- 完整 `InkeysRepo.sln Debug|ARM64`、`python Tests/run.py --all`、生产 Bar 离屏专项、20 语言 `i18n.ps1 check`、原编码/EOL 与 `git diff --check`。
- 鼠标/笔/触摸、真实桌面透明度/光影和动画观感仍需人工验收；离屏通过不能替代设备与 HWND 视觉证据。

### 7. Wrong vs Correct
```cpp
// Wrong：输入线程直接修改渲染模型，候选布局即成为可点击区域。
model.ClickDocked(key, now);
presented = candidate;
// Correct：输入发布值型命令；渲染 owner 推进，完整呈现成功后才确认快照。
Queue(clickCommand);
if (completePresentationSucceeded) statusIndicator.CommitPresented();
```

## Setting FreeType 动态字体与单通道图集（2026-11-02）

### 1. Scope / Trigger

设置窗口字体、字体DPI/图集、语言切换资源或ImGui DX11 backend修改适用。固定ImGui1.92.7；FreeType只用于Setting文字。Bar/PPT/白板分页继续DirectWrite，MessageBox继续GDI+，不能从全界面语言刷新需求推导为统一替换渲染器。

### 2. Signatures

- `Design::ConfigureFreeTypeAtlas(ImFontAtlas&)`：atlas级FreeType loader及当前灰度Alpha8像素格式。
- `Design::FreeTypeTextFontConfig(notoSource, TextFontRole, notoPrimary)`：真实字族/角色校准、LightHinting、源RasterizerDensity=1；动态字号已包含窗口倍率。Setting启用项目SnapAscentToPixelGrid标志，按baked RasterizerDensity将主脸ascent对齐物理像素；不改变em、advance、字形位图或行框。
- `ImGuiFreeType::HasFontLoadFailure(ImFontAtlas*)`：本地维护的错误锁存接口；其他loader安全返回false。
- `IDR_SETTING_IMGUI_ALPHA_PS = 322`：`imgui_alpha_ps.hlsl/.cso`；原RGBA PS继续用于普通图片。
- Debug无窗口入口：`app/setting-font-lifecycle`、Headless `setting/font-benchmark`及真实Setting页面/控件/WARP回归。

### 3. Contracts

- 字族和regular/bold资源不变，保留Legacy/Design角色与语义行框。图标仍显式使用stb源配置及原密度；FT不解释Oversample。源尺度与主脸基线分开，不能删掉原Noto/Harmony校准而改变字面大小。
- 当前字体采用灰度模式，即便字体文件含COLR/CPAL/SVG表也不能称文件没有彩色能力。若将来启用atlas或任一source的LoadColor，必须显式选择RGBA图集并验证，不得把彩色覆盖压成单通道。
- CPU图集使用Alpha8；支持设备按R8_UNORM上传，专用PS还原白RGB和coverage.r作为alpha。设备能力不满足时保留Alpha8展开RGBA的回退。RGBA图片、自定义shader、混合/采样规则不能随文字改动全局变化。
- backend以自己持有的实际SRV注册信息区分R8/RGBA，缓存DrawData可能只存裸TexID，不能只看TexRef._TexData。创建完整成功后登记，释放SRV前移除登记；更新使用实际GPU格式的row pitch和dirty rect。回退暂存分配失败返回E_OUTOFMEMORY，不消费待重试事务。
- 普通绘制按实际纹理选择默认PS；用户callback之后查询实际绑定PS，属于backend的RGBA/R8默认PS时继续自动选择，外部PS保持接管。ResetRenderState恢复默认状态。无操作/只改sampler的callback不能导致后续RGBA图片误用R8 shader；退出后恢复调用前的D3D状态。
- **ImGui1.92纹理引用使用`texture.GetTexRef()`。不得写`ImTextureRef(&texture)`**：后者会走兼容void*构造，把描述对象地址当成GPU句柄，可能在PSSetShaderResources访问异常。
- 字体替换只在安全帧边界：注册候选atlas及OwnerContext、创建默认bake/初始纹理，准备就绪才提交语言；旧backend纹理在metadata有效时释放，撤销PlatformIO队列/注册后才能删除atlas。更新default/current/ImFluent绑定并撤销旧字体截图和提交缓存，保留ImGui context与导航/编辑状态。
- 相同字族可复用atlas。候选失败恢复旧绑定；已提交atlas后续FT错误或纹理上传失败不Present该帧。FT错误不能清锁存后直接重试缺字缓存，须在安全边界创建新atlas。
- 本地FreeType补丁保留同atlas同buffer/size/FontNo的FT_Face引用共享、独立且按需的merged FT_Size、每次glyph请求激活正确size及失败清理。原始font/charmap仍提前验证；不保留实验性的lazy-face/cmap覆盖缓存。来源与补丁清单见loader目录UPSTREAM.md。

### 4. Validation & Error Matrix

| 场景 | 必须行为 |
| --- | --- |
| 更换语言/倍率时旧字体仍被上一帧引用 | 等安全边界替换；不悬空ImFontBaked/UV/TextureData |
| 候选初始创建/上传或语言revision校验失败 | 释放候选，旧语言及绑定可继续绘制 |
| FT size/glyph加载失败 | 错误锁存、拒绝失败帧，后续新atlas恢复 |
| R8不支持或强制回退测试 | RGBA展开输出等价，相关能力与内存结果分开记录 |
| 带非零offset的多个dirty rect | 按真实格式/stride上传，未更新区域保留，失败后可完整重试 |
| R8文字→noop callback→RGBA图片 | 自动PS选择仍生效；外部自定义PS则保持到reset/显式恢复 |

### 5. Good / Base / Bad Cases

- Good：相同Alpha8数据的RGBA回退与R8路径实际GPU像素完全一致；在完整页面预热语言下拉、基本页、主页后资源仍满足预算。
- Base：同字族只刷新文本及缓存，现有DWrite/GDI+路径各自继续工作。
- Bad：只换io.Fonts而忽略注册/队列；以TexData指针充当SRV；只测小英文样本或在计量时调用会加载字形的方法，宣称所有实际页面节省内存。

### 6. Tests Required

- 保留独立stb基线，生产FT配置共用；20语言、浅深、整数/分数倍率，字号/基线/墨迹/换行与真实控件裁切。
- 公共校准样本保持原严格行框阈值；新增特征字母另查覆盖和实际字号。语义行框不是最终scissor，重音overhang须经真实Caption控件完整字图UV/尺寸、行区域和引用该字图的ImDrawCmd::ClipRect验证；不能只据字形超出16DIP行框就缩字或移全局基线。
- 实际四角色+Legacy图标+标题栏字体集、真实Combo打开/滚动/关闭、页面往返后测量。统计ImGui/FT requested live allocations与全部存活GPU纹理；CPU图集是ImGui分配子集，不能重复相加。GPU以实际resource desc计R8/RGBA字节，WARP不是独立显存；进程/驱动额外开销不伪称已精确计量。
- 指标采样只能查询已有bake/glyph，不用FindGlyphNoFallback等按需加载API污染被测工作负载。冷字体注册/Build与冷首帧、暖态median/p95分别报告。
- 真WARP创建/偏移更新/回退分配失败重试；相同Alpha8数据RGBA↔R8全图像素一致，图片/AA线/noop/外部PS/cached raw ID均覆盖。原始RGBA黑透明padding与Alpha8白覆盖差异单列，不能混作R8转换误差。
- 真实生产替换/同字族复用20语言多轮、过期候选和FT/DX11故障，旧context状态保留、新atlas错误恢复、资源不随轮次增长。无GUI结果不替代实机窗口/其他平台验收，具体通过与限制留在任务记录。

### 7. Wrong vs Correct

```cpp
// Wrong：void*兼容构造会把CPU描述对象地址当作GPU纹理句柄。
list->AddImage(ImTextureRef(&image), topLeft, bottomRight);
// Correct：保留动态纹理身份，由backend处理创建/更新后的TexID。
list->AddImage(image.GetTexRef(), topLeft, bottomRight);
```

## 图形编辑浮条、颜色层级与绘制步骤提示（2026-11-09）

### 1. Scope / Trigger

修改 `Bar.ShapeEditor.cpp`（SelectionOverlay 内的编辑框与浮条）或 `Bar.ConstructionPrompt.cpp`（多步绘制提示）时遵守。视觉数值以 `.trellis/tasks/11-05-shape-ux-edit-visual/design.md` 与 `.trellis/tasks/11-05-shape-ux-construction-prompt/design.md` 为准。

### 3. Contracts

- 浮条是单行 `BarButtonListClass`（SingleRow）：[颜色入口] | [样式] | [线型] | [粗细] | [边数入口] | [辅助开关]，全部走主栏 Configure/Retarget/Advance/Draw，分隔线参数与 GeometryAttribute 单行分隔项相同（`Divider` 色）；整组隐藏时其前导分隔线一起隐藏。选中内容色走公共 helper（Selected→Accent），不得强制 TextPrimary。宽度不足时整体等比缩小，0.75 仍不够才分两行（从粗细组起），两行仍不够继续缩小，永不越出工作区。
- 新会话先整体重置布局（成员与分隔线 SetDirect 到目标），再用 `BarAttributePanelMotion` 从 frameRect 底边中点紧凑态 0.4s EaseOutBack 展开；关闭 0.24s EaseInBack 后清空快照与布局。会话内显隐走 0.4s 批次 + CanJoin，隐藏成员锚定到前一个可见成员；禁止用随宽度动画的裁剪逐步露出内容（“从左往右加载”）。回弹过冲帧也必须钳在工作区内。浮条逐 Move 直接跟随变换后 frameRect 当前顶/底边中心，不在抬手后追赶。新会话默认底部；仅当前侧空间不足且对侧完整可用时换边并锁存，两侧不足时保持侧并稳定 fit。
- 同一窗口三层：浮条 < 第 1 层（色板层 / 边数层）< 第 2 层（取色器层）。输入从最上层命中；点击外部只关闭最上一层且该次点击被消费。键盘操作已移除（2026-11-15 第十一轮，仅保留全局快捷键与 PPT 转发）。取色器层按“色板外侧 → 色板右侧 → 色板左侧 → 浮条对象侧 → fit”选位，不得与浮条或色板层重叠。颜色只写当前对象（`SetStyle`，松手一条历史），不改画笔色；取色器拖动只做本地反馈。
- 键盘操作已移除（2026-11-15 第十一轮，仅保留全局快捷键与 PPT 转发）。
- 绘制步骤提示：外观与底栏模式提示逐项一致（圆角 6、常驻材质、13 DIP Bold、0.4s Back 缩放出现/消失、扩框→换字→缩框三阶段 helper 与底栏共用）。固定步数显示环形进度与 n/N；折线/多边形显示已确定点数。按钮为上一步/下一步/结束（仅折线、多边形）/取消的 OneOne 图标按钮。多步构造期间暂停绘制自动收起：接纳通知自带构造资格（不依赖稍后发布的快照），快照 active 时同样暂停；橡皮策略不受影响。

### 6. Tests Required

`app/bar-shape-editor`（首帧位置、出现/消失、分隔线参数与颜色、层级开关与外部点击、四角与小工作区钳制、深浅 × 1.0/1.5/2.0 截图）、`app/bar-geometry-attribute`（提示截图、按钮语义；键盘操作已移除（2026-11-15 第十一轮，仅保留全局快捷键与 PPT 转发））、`app/bar-state-mode`（自动收起暂停）、`app/draw3-shape-core`（Back/Forward/Complete）。

## 图形续轮 UI 与完成沿（2026-11-13）

### 1. Scope / Trigger
修改图形目录、属性浮条、首次字号或多步完成提示时适用。

### 2. Signatures
ShapeUiSnapshot::completedConstructionSession 保留成功构造的 session；ShapeUiRuntime 在文档提交及首次绘制成功后保存原构造 session，并随 finished 快照发布。BarConstructionPrompt 只消费与当前提示原 session 相同的完成沿。

### 3. Contracts
- 浮条放置使用 frameRect 变换后的边中心；fit 分别处理宽、高，不能因工作区高度不足改变普通跟手缩放。只隐藏 Line/Arrow/Rectangle 圆角框，frameRect、命中、旋转连接线仍保留。
- 主栏与浮条只有 Outline/Fill 入口；旧混合对象可同时选中两项，点击后才转换。纯填充隐藏线型、粗细和辅助控件；构造方式、约束和边数仍可见。
- 专属辅助符号、三角形三种模式、梯形等腰均用实际字体测宽的常驻图标+文字。目录顺序 RegularPolygon、Polygon、Polyline；数字层覆盖 3–14，三行布局/背景/边界/命中一致。
- 追加数字按钮后，后续控件 ID 从 Sides+GeometrySidesCount 派生，避免 13/14 与色板冲突。分组分隔线按 ToolbarItems 顺序判断可见，不能按 ID 数值区间判断。测宽缓存 0–2 用于辅助、3–5 用于分段、6–9 用于约束，不交叉覆盖。
- Shape/More 文本的 fontTargetSize 使用展开态 pose（收起时也不取紧凑倍率），不使用当前回弹倍率；实际字号仍跟随动画；窄屏还须把最终工作区 fit 乘入目标字号。
- 进行中固定两步用 (step-1)/N。正常完成时按原构造 session 消费完成沿并锁存到退场结束，进度从 .5→1 与收缩并行；新构造重新取 active 状态，取消/工具切换/旧会话完成不得走满。随后编辑器可使用不同 session，不能覆盖完成沿身份。

共享 UiFitSurfacePose（原 FitEraserSurfacePose）只平移：实际尺寸在工作区尺寸 + 1e-6 内仍须钳制，并用 max(lower,upper) 保证 clamp 区间有序。缩放贴边的浮点尾差不能跳过整轴钳制，真正过大的对象仍由调用方缩放。

### 4. Validation & Error Matrix
当前侧可用→保持；仅对侧可用→换一次；两侧不足→当前侧 fit。13/14 点击→SetSides，不能发颜色动作。取消或跨 session 完成→不走满。Fill→隐藏辅助控件但不清模型状态。

### 5. Good / Base / Bad Cases
Good：连续 Move 下浮条与边中心偏移恒定，Up 不追赶。Base：旧混合对象先原样显示。Bad：重用已完成提示锁存覆盖恢复中的新构造，或只改数字循环不改 ID/层高度。

### 6. Tests Required
ui3-shape-editor-test 覆盖真实命中、12 个数字字形、小工作区、旋转跟手、深浅与 DPI；ui3-geometry-attribute-test 覆盖模式、字号和完成/取消逐帧进度；bar-eraser-offscreen-test 覆盖 More 生产路径。细线像素断言应考虑抗锯齿覆盖，隐藏负例仍要求无可见描边；拖动夹具须避开浮条覆盖及工作区钳制。Headless 使用 nextafter(.5,1) 覆盖贴边尺寸尾差、负屏坐标和真正过大不平移；完整生产窗口裁剪须覆盖英文正多边形的窄屏场景。

### 7. Wrong vs Correct
Wrong：用 id>=begin && id<end 判断非连续目录的分组；关闭提示仅使用最后 active 快照。Correct：按目录位置判断组；以原构造身份接受成功完成沿，并在退场期间锁存。


## 第二轮形状浮条与控件（2026-11-14）

### 1. Scope / Trigger
修改ShapeEditor、GeometryAttribute的布局/动画/命中时适用，替代上一轮直接跟手和按工作区压缩形状面板的规则。

### 2. Signatures
ShapeUiActionKind::CloseEditor由浮条末尾Finish触发；SetRightSolid与SetConstraint分别修改当前对象约束。构造快照的object/handles可用于只绘制控制点，不可误当已完成编辑器拦截画布输入。

### 3. Contracts
浮条锚点取frameRect四角变换后的屏幕AABB上下中心，16DIP间隔、默认下方、空间不足才粘性换边。动画每帧从当前值追踪目标，不可下一帧SetDirect截断。完成勾选关闭全部子层并走既有焦点落定。
辅助点显示时柄动画偏移且不遮挡真实点；隐藏时归位；输入按显示柄命中、几何按真实点偏移计算。椭圆焦点始终可编辑。图文按钮对称内边距、固定间距、实测文字宽度；移除辅助hover提示，保留可访问文案。
形状主面板尺寸由内容和用户倍率确定，允许超屏、只换向；不改变其他属性面板。Close右边与最右图形列对齐。

### 4. Validation & Error Matrix
连续换边后下一帧→继续动画；旋转对象→浮条目标水平居中而非局部底边中点；勾选→失焦、图形保留；语言变化→重新测宽；构造控制点→输入仍到绘制线程。

### 5. Good / Base / Bad Cases
Good：显示柄与命中矩形共用当前动画值，按下不拉动几何点。Base：旧混合填充仍原样显示。Bad：用目标位置命中仍在运动的柄，或切换辅助显示改变构造坐标。

### 6. Tests Required
ui3-shape-editor-test逐帧验证换边、AABB、失焦、避让；geometry attribute验证自然尺寸和长标签；主题/DPI/多语离屏与既有完成环/首次字号回归。无窗口验证不替代实机触控观感。

### 7. Wrong vs Correct
Wrong：只有sideChanged时推进位置动画，下一帧SetDirect。Correct：初始化才SetDirect，其余帧持续推进动画，绘制与命中都用当前值。

第二轮补充：横向钳制先于上下空间判断，不能因左/右越界误触发换边；停靠边对框外旋转钮额外留出16DIP，确保浮条不遮挡旋转输入。辅助点偏移候选也避开当前样式栏。椭圆焦点与中心重合时Focus优先于中心移动，图形整体仍可通过本体移动。


## 图形编辑第三轮（2026-11-14）

普通几何跟随每帧直接更新屏幕AABB锚点，仅停靠侧或动态避让分支改变时动画偏移衰减；后续拖动帧更新锚点不重启动画。例外（第十轮）：样式栏操作后 3s 冻结期内锚点锁在最近呈现位置，到期从冻结点做一次残差动画再恢复跟随，详见 shapes.md 第十轮。绘制和命中必须共用当前呈现位置。
平面旋转/移动胶囊覆盖有框图形和虚拟框矩形，直线箭头例外；立体仅Move，Z旋转合并到底面柄。等腰两腰双斜杠为瞬态提示，不能进入构造parts、历史或导出。
主栏Rect必须从编辑层原生alpha输入覆盖和逻辑Hit同时排除，包含退出动画和子面板期间；只让Hit返回HTTRANSPARENT不能保证跨窗口线程的触控穿透。主栏几何入口须先关闭Recall浮窗，避免几何面板被互斥条件立即关闭。

## 第四轮图形控件与透明窗口合同（2026-11-14）

### Scope / Trigger
修改图形外框、停靠控制点、构造提示或控件裁切时适用，替代第三轮整主栏矩形排除与固定水平胶囊条款。
### Signatures
ShapeEditorSurface通过SelectionOverlay透明HWND绘制；BarConstructionPrompt通过Bar绘制。两者均使用成功呈现快照命中。PromptOrder改变视觉顺序，原动作索引保持。键盘操作已移除（2026-11-15 第十一轮，仅保留全局快捷键与 PPT 转发）。
### Contracts
- 可见外框统一四角粗标；装饰角标不产生新Scale操作。胶囊/Move与普通圆点同为20DIP，配色和图标遵循thumb，胶囊无额外青框/分隔线。
- 胶囊沿所停靠边切线旋转；空闲当前边超屏才粘性换边，手势锁定边及屏内修正。Rotate使用实际显示指针求角度，不能将其平移到原顶部柄；辅助几何柄仍用pointerOffset避免跳动。
- 焦点优先成对短轴镜像避让；等腰双杠采用同外框accent并保持轴对称。构造提示叉左勾右，窄屏按双列保持终结按钮同排。键盘操作已移除（2026-11-15 第十一轮，仅保留全局快捷键与 PPT 转发）。
- Bar HWND包含透明留白，禁止以GetWindowRect整矩形清空SelectionOverlay或排除命中。实际主栏由既有Z序覆盖，透明区域透出编辑控件。
- 窗口范围须覆盖新快照、仍可见的退场HandleVisual、旋转后控件及粗角标半线宽与AA余量。Present全窗ULW，不能把此类范围缺失误判为局部脏矩形上传失败。
### Validation & Error Matrix
呈现失败继续使用旧命中快照；跨边旋转不得改变旋转中心；退场未结束不得先裁掉控件；所有侧无空间时限制屏内且按下不跳位。
### Good / Base / Bad Cases
Good：撤回远端顶点时完整圆点淡出。Base：真实主栏在编辑层上方接收点击。Bad：把整个主栏透明窗口当作不可穿透遮罩。
### Tests Required
四侧停靠/锁边/粘性、实际旋转轨迹、焦点镜像、退场圆点像素、粗角标边缘、叉勾顺序、真实产品撤回准入（键盘操作已移除（2026-11-15 第十一轮，仅保留全局快捷键与 PPT 转发）），深浅主题及不同DPI离屏。
### Wrong vs Correct
Wrong：仅扩大固定控制点padding。Correct：按实际仍绘制的对象及其姿态计算呈现包络，再核验ULW像素与命中使用同一成功帧。

## UI3 动画工具与活动累计（2026-12-05，纹理尺寸 D）

- “没有下一次”只用 `UiNoDeadline`（`time_point::max()`），汇总用 `UiEarliest`；不要再用 `{}`、`optional` 表示无到期（`ExternalNextDue()`、图形属性轮播／长按唤醒已统一；`time_point::min()` 仍表示“立即”）。
- 普通帧推进上下文用 `UiAnimationAdvanceContextClass::ForFrame(dt, speed, settle)`；`dt ≤ 0` 时开动画的首帧／同帧重定向用 `UiHoldOnZeroDt` 判断并跳过推进、保持姿态。
- 面板开合、换边统一用 UI3 `UiPanelMotion`／`UiSideSwitchPlan`；换边先收拢到透明中点再展开，收拢时长按父批次已走进度补齐前半程（`UiResolveSideSwitchDurations`），跨过中点的帧步余量交给展开段（`UiSideSwitchPlan::CarryDt`）。图形属性不接续父批次（只共用时长计算）。
- 桌面主栏“是否在动”：推进入口按 `UiActivityTag` 累计。**新增会改变可见外框的浮层／弹层动画值时，必须用 `ChangeTagged(..., UiActivityTag::OuterFrame)` 推进**，否则收集可见外框与预测包络都看不到它（外框复用旧值、包络不预留）。粗细目标量用 `ThicknessTarget`（只在粗细弹窗可见时预留），吸附提示用 `DockIndicator`；只改像素的值保持默认 `Repaint`。`active` 位取推进后的 `!IsSame()`（回弹曲线中途数值恰好等于目标时推进仍报 active，不能用推进结果）；因几何无效被跳过推进的值须 `MarkActive`（粗细数字已处理）。收集读 `AnyActive(OuterFrame|ThicknessTarget|DockIndicator)`，预测包络读 `AnyActive(OuterFrame|DockIndicator)`；子面板 `Changed()`、取色器 `Active()`、时间轴与吸附等非值条件仍单独列出。
- 预览相机静态包络：`UiPanelEnvelope` 只取进度区间两端（边是进度的仿射函数）。预览图形／橡皮用保守区间 `UiPanelBounceProgressRange()`（[1−峰值, 峰值]，与旧相位网格逐值相同；按钮靠栏端、面板被横向限位时，下冲一侧决定横向边界，不能省）；预览绘制面板用 `{1, UiPanelReversalPeak()}`（覆盖在峰值处反向一次）；More 用 `{1, 峰值}`。不要改成逐帧续接语义：反向时相机会中途变化。
- 状态指示器 `EnterPeakScale=1.12` 是窗口 viewport 预留，不由曲线极值推导（出现缩放峰值约 1.029，覆盖不了胶囊宽度弹簧约 3.8% 的过冲）。主栏宽度 ×1.06 仍保留（容量裕量）。
