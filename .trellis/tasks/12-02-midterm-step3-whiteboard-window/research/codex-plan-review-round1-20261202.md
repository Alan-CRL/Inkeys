> 来源：Codex `gpt-6.2-sol` High 只读审查原文（report.md）。其后的规划已据此整体改写，处理结果见各子任务 design.md 与本目录 `../handoff.md`。

## 1) 结论摘要

- **建议修订规划后再按 S1 → S6 开工。** 顺序可以保留，关键是让 S2 先交付可回滚的目标切换和单页冷读合同，让 S3 先交付 S4、S5 可复用的合成与输入合同。
- 有四处按现有设计执行会失败或退化：隐藏窗口等待可见帧回执、用光标观察通道传控件接触、把橡皮算子应用到背景上，以及用现有 PPT 整文稿加载路径做逐页冷读。
- Win7 的 `SEQUENTIAL` 单缓冲与 `Present1` 多脏区有现有实现和平台依据。仍须补齐不透明白板回退、手动合成的提交截止、D2D 与 DComp 资源的线程和退休合同。
- 已通过本地文件核对 `refactoring/draw` 指向 `8bb70ad2`。审查以父任务 D1–D16 为准，全程只读，未修改文件，未构建或运行产品。

## 2) 问题清单

下文 `S1`–`S6` 指 `.trellis/tasks/12-02-step3-s1-root-topmost/` 至 `.trellis/tasks/12-02-step3-s6-cache-budget/` 的对应子任务目录。`Draw3.*` 源码位于 `Inkeys/Inkeys/Drawing/Draw3/`。

### S2、S3 须为后续任务补齐的合同

1. **P0 · S4 首帧交接存在循环依赖**  
   **位置** S2 `prd.md` AC2、`design.md` §2.2、§7，S4 `prd.md` R2、`design.md` §3.1–3.3。  
   **事实** S4 要目标保持隐藏或最小化，等 `ConfirmShownFrame` 后才显示。现有确认要求 HWND 可见，主链还要求原始 `Present1 == S_OK`。现有交接先 `ShowTarget`，再请求一张新的完整帧。另一个冲突是 S2 先退休旧树，S4 却依赖旧组在新帧确认前继续显示。 [Draw3.TransparentPresentation.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.TransparentPresentation.cpp:2900) · [IdtState.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/IdtState.cpp:1112)  
   **推断与修订** 当前顺序无法取得回执。S2 先定义「隐藏准备完成 → 可见后重提完整帧 → 确认 → 退旧」及其回滚点，明确旧画面由哪个表面保留、何时释放、两个窗口过渡期间谁可接收输入。回执绑定 HWND 代次、环境、PPT 场次及页、内容修订和设备代次。S4 双向复用，覆盖隐藏、最小化、`DXGI_STATUS_OCCLUDED`、目标撤销和切换期间 PPT 翻页。隐藏自检只断言准备，真实 HWND 用例另验可见确认及旧组退休。

2. **P1 · S2 换 HWND 横跨 Host、窗口 owner 与 RTS 生命周期**  
   **位置** S2 `design.md` §2.2–2.3、`implement.md` §2，S4 `design.md` §1。  
   **事实** RTS 由 Host 启动调用线程初始化，`Shutdown()` 配对 `CoUninitialize()`。Pointer／鼠标、触控板有窗口 owner 停产握手。产品消息由 `DrawpadMsgCallback` 转发，Host 还用 `attachedWindow` 过滤 DPI／显示消息。当前停产无法证明时进入失败清理，S2 却写成普通回退。 [Draw3.Host.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.Host.cpp:3728) · [Draw3.RealtimeStylus.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.RealtimeStylus.cpp:3064) · [Draw3.Product.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.Product.cpp:384)  
   **推断与修订** 只改 `EnvironmentTarget` 与 `WindowController::RetargetExternal` 会留下旧 HWND 的消息、显示状态或生产者。S2 应列出各 owner 的停启职责、旧代接触与捕获排空、Host 句柄及样式回调更新、新窗口消息转发，以及重新开放输入的提交点。区分「旧生产者已停、新目标建立失败」与「旧生产者未证实停产」，后者走既有安全失败路径。加入 Win7 RTS 和 Win7Dwm 真路径门禁，避免仅用注入消息证明附着。

3. **P0 · S3 的拒收观察通道无法承载 S5 控件接触**  
   **位置** S3 `design.md` §6、`implement.md` §5，S5 `design.md` §3、§5。  
   **事实** `TryReadObservedContact` 只在 `Quarantined` 状态给出最新位置，关闭、释放或复用统一返回 `Ended`。`DiscardUntilTerminal` 还可能直接回收已结束的记录。现有编辑器消费独立的 Up、Cancel、捕获和已呈现修订。S5 写的命中顺序也与 D15 的视觉顺序相反，形状编辑会先于盖在其上的控件接受命中。 [Draw3.ContactInput.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.ContactInput.cpp:1011) · [SelectionOverlay.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/UI/SelectionOverlay/SelectionOverlay.cpp:145)  
   **推断与修订** 短点击可能丢 Up，取消可能被当成点击结束，重叠时可能点到下层。S3 先建立目标内接触路由，按已提交层树从上往下命中，固定 Down owner，按序交付 Up 或 Cancel，允许合并中间 Move。保留光标观察用途。冻结触点身份、坐标、命中修订、捕获票据和销毁前取消协议。用同轮 Down/Up、跨区拖动、失焦、失去捕获及切环境验证，S5 只增加消费者。

4. **P1 · D14 的类型已列出，更新与消费仍可能绕过目标和视图**  
   **位置** S2 `prd.md` R2a、`design.md` §2.1a、`implement.md` §1–2，S3 `design.md` §2、§6，S4 `design.md` §2.2，S5 `design.md` §4–5。  
   **事实** S2 写了 `CanvasView` 和 `PresentationTarget`，实施清单只列目标表，未列页绑定、视口和修订的更新责任。现有 `resolveCanvasFrameView()`、形状坐标仍从活动文档和当前窗口独立取值。S3 形状编辑避让读取桌面 Bar HWND，S5 白板栏实际是层块。 [Draw3.DrawingController.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:23305) · [Draw3.ShapeRuntimeActions.inl](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeRuntimeActions.inl:12)  
   **推断与修订** 若保留两套取值，换页、Resize 或 DPI 改变时，墨迹、背景与编辑命中可能使用不同版本。S2 将 `目标 → 视图 → 内容` 加入实施清单，明确谁在切页、恢复、平移和 Resize 时原子更新绑定，谁发布客户区／世界坐标变换。S3 的编辑器接收目标内遮挡矩形，S4 按页内容提供背景栈，S5 从同一层树提供白板 Bar 遮挡和命中。加入非零窗口原点及非零视口的端到端断言。

### 保存、卸载与缓存复用

5. **P0 · PPT 逐页驱逐有去路，现有读回路径没有对应的单页入口**  
   **位置** S2 `design.md` §4.1、§4.6，`implement.md` §4，父 `prd.md` D3。  
   **事实** 现有 `LoadLane` 按绑定读出全部已确认页，回执安装整槽。发起条件要求槽未初始化且无待保留内容。同 lane 翻页后，已初始化的槽可直接发布页就绪。 [Draw3.PagedInkStore.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.PagedInkStore.cpp:751) · [Draw3.DrawingController.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:30322) · [Draw3.DrawingController.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:30456)  
   **推断与修订** 只加逐页驱逐会让冷页空壳被当成就绪页，改用全 lane 重读则有覆盖驻留脏页和重新加载全稿的风险。S2 先明确 `Cold → Loading → Ready/Failed` 的单页路径，按文稿、场次、绑定、页 GUID、修订和请求代次核对回执，只装目标页，再开输入。保留现有驱逐许可及 `retainedSlides` 处理。合成缓存复用须验证内容及栅格版本，不能只看页 GUID。验收加入 A→B→A 快翻、加载中离开、未确认邻页及跨 Clear。

6. **P1 · 桌面暂存需要独立于崩溃恢复的写入、回执与 Clear 状态**  
   **位置** S2 `design.md` §4.3–4.5、`implement.md` §4，父 `prd.md` D3、D6。  
   **事实** 桌面 store 现已在持久化根非空时创建。现存整页保存只接受活动桌面且要求恢复开关打开，写入尚未结束时只置补写标志。恢复开关关闭时 Host 仍可建本进程会话，`RecoveryRegisterFile` 仍尝试登记，启动恢复扫描才受开关控制。Clear 留档回执已有独立的 `DesktopClearRecovery` 路径。 [Draw3.DrawingController.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:27897) · [保存与补写](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:28258) · [Draw3.Host.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.Host.cpp:1130)  
   **推断与修订** 仅放开开关条件，补写仍可能在桌面停放后被拒绝，暂存文件也可能被登记。实施清单应固定 D6 已决定的 `desktop-live`，让保存和读回回执按停放槽身份、Clear 代次及修订结算。关闭恢复时跳过桌面暂存登记，在当前运行期保留已确认的 Clear 留档路径。空尾区间也须保留跨 Clear 撤回点。覆盖 Clear 后未再落笔、写入未完成就返回、写失败、开关运行期切换，以及关闭恢复后强退重启。

### 合成、调度与 Win7

7. **P0 · S4 的背景绘制顺序会覆盖背景或让橡皮影响背景**  
   **位置** S4 `design.md` §2.2、`implement.md` §2，S3 `design.md` §3，父 `prd.md` D13。  
   **事实** `CompositeFinalRegions` 首先直接复制 L2 到输出，再应用 `Add + Retain × Below`。现有图案在这些算子之后走 under pass。S4 一面要求先画背景再跑 L2／L1／L0，一面要求橡皮只擦墨迹。 [Draw3.DrawingController.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:22925) · [Draw3.Renderer.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.Renderer.cpp:373)  
   **推断与修订** 保留 L2 复制会覆盖先画的背景。改成直接叠墨再跑 `Retain` 又会让它乘到背景上。S3 先留出透明墨迹解析与最终画布合成的边界。S4 对脏区先解析透明墨迹，再以预乘 alpha 合到背景上，也可把背景作为 under pass 落地。DComp 画布 visual 与 Win7 `cleanCanvas` 使用同一合同。验收读回活动橡皮、半透明荧光笔、冷页占位和滚动条带的像素。

8. **P1 · 手动合成必须在一次提交内落实墨迹优先**  
   **位置** S3 `prd.md` R1–R2、`design.md` §3、§5、`implement.md` §3、§6，S5 `prd.md` AC6。  
   **事实** §5 第 2 步写画布先 `Present1`，第 4 步又要求 Win7 合成后一次提交。现有 waitable 等待、异步 ULW 读回和 idle 前收尾各有自己的位置。  
   **推断与修订** 手动路径若先 Present 会多交一次或闪出无控件帧，若等待所有当轮 UI 工作又可能错过墨迹提交。明确两条调度路径。DComp 可先提交到期画布，之后独立 Commit 上层。手动路径先更新干净底图，用最近成功纹理合成，到截止就一次 `Present1`，把未完成的上层工作留到后续轮次。按可延后块设置开始条件和公平性，防止连续书写饿死控件。统一合并脏区后先完整重建提交区域，超过矩形上限时同样重建外接矩形。ULW 延用每次调用一个 `prcDirty`。给 AC6 加实际提交次数、墨迹延迟和 UI 最长推迟时间。 [Present1 脏区合同](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_2/nf-dxgi1_2-idxgiswapchain1-present1)

9. **P1 · DComp surface 更新、命中发布及退休需要独立合同**  
   **位置** S3 `design.md` §2.2、§6、`implement.md` §2，S4 `design.md` §2.1，S5 `design.md` §4–5。  
   **事实** 当前生产代码通过动态加载的 `DCompositionCreateDevice` 建 Win8 V1 树。`IDCompositionSurface::BeginDraw` 首次须覆盖全表面，更新使用返回的偏移，须写满请求区域，返回对象不能跨更新缓存，同一设备只允许一个活动更新。直接取得 D2D context 的 V2 路径从 Win8.1 起可用。 [Draw3.TransparentPresentation.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.TransparentPresentation.cpp:1500) · [BeginDraw](https://learn.microsoft.com/en-us/windows/win32/api/dcomp/nf-dcomp-idcompositionsurface-begindraw) · [DCompositionCreateDevice2](https://learn.microsoft.com/en-us/windows/win32/api/dcomp/nf-dcomp-dcompositioncreatedevice2)  
   **推断与修订** S3 应确定以 Win8 V1 的 DXGI surface 为基线，写明裁剪、偏移、清旧像素及 `EndDraw → Commit` 顺序，并为上层独立维护候选与已提交版本。`Present1` 成功不能替上层推进命中，`WaitForCommitCompletion` 只确认 DComp 处理批次。Commit 失败保留旧命中，退休超时隔离旧树并保留待退休计数。把扩容、偏移变化、Resize、选择态切换和设备丢失纳入故障注入。 [WaitForCommitCompletion](https://learn.microsoft.com/en-us/windows/win32/api/dcomp/nf-dcomp-idcompositiondevice-waitforcommitcompletion)

10. **P1 · D2D 的线程归属覆盖创建、缓存、解绑和销毁**  
    **位置** S3 `design.md` §1、§9、`implement.md` §1，S5 `design.md` §2、§8。  
    **事实** Draw3 有同设备 WARP 参考自检，代码在 `EndDraw` 后显式 `SetTarget(nullptr)`。UI3 的 `GetGeometryFactory()` 返回全局工厂，圆头描边与超椭圆几何会缓存。`ID2D1DeviceContext::GetFactory` 取得的是基础工厂接口，需要 `ID2D1Factory1` 的调用点还需转换。 [Draw3.RendererPattern.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.RendererPattern.cpp:261) · [UI3.Renderer.cppm](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/UI/UI3/UI3.Renderer.cppm:219) · [UI3.Renderer.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/UI/UI3/UI3.Renderer.cpp:737)  
    **推断与修订** 换工厂 getter 与重绑 D3D 状态还不足以处理旧几何或目标仍被绑定的情况。S3 规定 Draw3 线程独占其工厂、D2D/D3D context、目标位图和 GPU 缓存，UI3 worker 只交付 CPU 数据。缓存按工厂及设备代次失效，绘制前解除冲突绑定，绘制后处理 `EndDraw` 错误、解绑目标，再交给 D3D。分别验证 `D2DERR_RECREATE_TARGET` 与 D3D 设备移除。Win7 SP1 + Platform Update 具备 D2D 1.1，应以 HARDWARE 和 WARP 实测该合同，像素对照同时固定 DPI、alpha 与字体抗锯齿模式。 [Win7 Platform Update](https://learn.microsoft.com/en-us/windows/win32/direct3darticles/platform-update-for-windows-7) · [Direct2D 线程合同](https://learn.microsoft.com/en-us/windows/win32/direct2d/multi-threaded-direct2d-apps)

11. **P1 · 白板普通 HWND 回退与桌面透明 ULW 回退须分别定义**  
    **位置** S2 `design.md` §2.2、§7，S3 `design.md` §3、§8，S4 `prd.md` R1、R4、`design.md` §2.1。  
    **事实** 现有 Win7Dwm 探测要求 Aero 合成及可用玻璃，失败可退到 `WS_EX_LAYERED` 的 ULW。D5 白板是非分层、不透明的普通窗口。现有产品也把 `WS_EX_NOREDIRECTIONBITMAP` 作为建窗期的 DComp 选择。 [Draw3.Win7DwmPolicy.h](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.Win7DwmPolicy.h:10) · [IdtMain.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/IdtMain.cpp:4060)  
    **推断与修订** 复用透明后端选路会让 Win7 Basic 白板走错分支，或让 DComp 失败后的白板继续使用为 DComp 创建的 HWND。S4 明确不透明 HWND 链独立探测，写明 Win7 的 `SCALING_STRETCH`、alpha 设置及无滚动矩形，明确 DComp 回退何时重建普通 HWND 并递增代次。Win7 Basic 的白板链失败时，定义可回滚出口。桌面继续保有透明 ULW 路径。测试分别断言 Win7 Aero、Basic 和现代 DComp 失败实际选中的后端。 [Win7 DXGI 限制](https://learn.microsoft.com/en-us/windows/win32/direct3darticles/platform-update-for-windows-7) · [DXGI 脏区与滚动参数](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_2/ns-dxgi1_2-dxgi_present_parameters)

### 白板窗口、主栏和收尾验收

12. **P1 · D7、D8 需要同一事务处理 Settings 和 Shell 意图**  
    **位置** S1 `design.md` §1–2，S4 `design.md` §1、§3，父 `prd.md` D7–D8。  
    **事实** S4 离开流程先抬桌面根，再改挂 Settings，与 D7 顺序相反。现有 Settings 协调器用一个布尔位表达 Drawpad／无 owner，切工具时可重新发布。白板消息方案只把 `WM_SIZE SIZE_RESTORED` 当备用入口，旧代码同时校验实际 `SIZE_MINIMIZED`。S4 的 `{WS_POPUP, APPWINDOW}` 也未交代如何提供它列入验收的系统菜单。 [IdtState.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/IdtState.cpp:152) · [Window.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Window/Window.cpp:196)  
    **推断与修订** 工具变更可能盖掉改挂结果，提前到达的原生还原也可能显示旧内容。S4 将 Settings owner 意图扩为带环境及目标代次的 `Whiteboard / Drawpad / None`，在 Settings 线程确认改挂后再抬根和退休旧组。单独记录白板 HWND 的打开、最小化状态和活动环境，合并 `SC_*`、`WM_SIZE` 与程序发出的重入消息。定义最小化期间关闭，以及待还原时收到关闭的优先级。验收含 Alt+Tab、Win 键、Win+D、任务栏切换与关闭、PPT 放映、Explorer 重启，同时记录实际任务栏按钮。 [Windows 任务栏合同](https://learn.microsoft.com/en-us/windows/win32/shell/taskbar#managing-taskbar-buttons)

13. **P1 · S5 实例化还缺场景事实、业务动作与 worker 退出合同**  
    **位置** S5 `prd.md` R1–R3、`design.md` §1–3、§8、`implement.md` §1–5。  
    **事实** `currentPageHasContent`、激光可见性和撤回能力当前经桌面单例发布，主栏协程由一个全局 handler、邮箱和等待循环驱动。S5 把页内容归为所有实例共享的进程事实，并保留按钮中的全局产品调用。 [Bar.Main.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/UI/Bar/Bar.Main.cpp:551) · [Bar.Interaction.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/UI/Bar/Bar.Interaction.cpp:8688) · [UI3.HostInput.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/UI/UI3/UI3.HostInput.cpp:428)  
    **推断与修订** 三个实例能构造也可能共用一份页状态。白板邮箱里的迟到动作可能在还原到 PPT 后修改活动页。S5a–c 先固定三条接口：按实例发布页与历史快照，按宿主和场景修订发出并校验动作，按实例合并邮箱与截止时间。D9 的工具和笔属性继续共享。Draw3 只取不可变 CPU 快照光栅化，注销要取消捕获、排空旧代动作并唤醒正确宿主。验收增加两实例交错输入、同号触点、预览无产品动作、白板退出时存在待处理动作，以及颜色、撤回、面板动画与高频书写并发。

14. **P1 · D15、D16 在选择态和控件层顺序上仍有漏洞**  
    **位置** S3 `design.md` §2–4，S4 `design.md` §2.1，S5 `design.md` §4–5，父 `prd.md` D15–D16。  
    **事实** S3 写 `cleanCanvas` 进入选择态即释放，同段又写白板常驻。S5 隐藏系统光标，但 `buildDrawingCursorVisuals` 在选择态直接不产出光标。S5 又将形状编辑列为控件层内的一块，S3 层树将它放在控件层下方。 [Draw3.DrawingController.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:27238)  
    **推断与修订** 机械复用会让白板选择态丢光标、释放常驻底图或得到与命中顺序不同的重叠效果。S3 把选择态隐藏上层、释放底图的策略限定在桌面／PPT。S4、S5 明确白板选择态的画布光标、控件覆盖与手动合成合同，全程让光标置顶、点击控件只发控件动作。对选择态、有无上层脏区、最小化和设备重建分别检查 `cleanCanvas` 的分配与释放。

15. **P1 · S6 的即时改档与驻留边界不能直接照现有实现复用**  
    **位置** S6 `prd.md` R2–R3、AC2–4，`design.md` §1–2、§4，S2 `design.md` §3、§6。  
    **事实** 当前两项 setter 分别推进代次，绘制线程调用的 `Set*Policy` 会同步淘汰、分配替换纹理及复制槽。已有逐槽压实是另一条空闲路径。`±kCanvasViewportLimitDip` 限制视口原点，`ComputeRasterCacheBounds` 另用宽高得出完整可见范围。 [Draw3.DrawingController.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:31503) · [Draw3.InkHistoryGpu.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistoryGpu.cpp:2032) · [Draw3.InkHistory.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistory.cpp:1470)  
    **推断与修订** 连续调用两个 setter 可能应用到混合档位，同步缩容也可能出现帧尖峰与临时显存增长。原点到正边界时直接裁剪整个驻留矩形会裁掉可见瓦片。S6 应一次发布两池预算，分别验预算生效和物理回收，写明分步缩容是否复用空闲维护。边界只裁预取余量，始终覆盖可见范围，并将同一计算传给预取、查找与驱逐。S2、S3 预先提供分目标字节、池分配水位和命中／缺失计数。S6 按 D11 留待实测定值，并用真实内存压力设备与仅压低档位的结果分别记录。

16. **P2 · 修正会影响验收的基线描述和遗漏项**  
    **位置** S2 `design.md` §3、§4.6，S4 `design.md` §2.3、§4、`implement.md` §4，父 `prd.md` §日志与跨子任务验收。  
    **事实** `DiscardHotPreimages` 和 `DiscardCompositionCache` 已清纹理页数组，分别重建 planner。PPT 同 lane 的缓存保留条件在 `Draw3.DrawingController.cpp:28174–28186`，`:28212–28214` 是统计和日志。S4/S5 调查 §7.2 仍写 `canvasOrigin` 恒 0，代码实际是客户区屏幕原点减视口。Freeze 的启动权重表有 `NominalTotal() == 1000` 静态断言。 [Draw3.InkHistoryGpu.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistoryGpu.cpp:2295) · [Draw3.DrawingController.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:28174) · [Startup.Progress.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Startup/Startup.Progress.cpp:19)  
    **推断与修订** S2 直接以实际资源归属计量，区分应用释放引用和 DComp 尚待退休。S4 删除 Freeze 时明确剩余权重如何调整到 1000，并更新 S1 快照的角色表。图案验收用 GPU 读回比较「滚动复用＋露出条带」与「同一新视口完整重画」，覆盖正负奇数像素、分数 DPI、极限视口和 Resize。CPU 参考和旧 Freeze 截图各自只能证明数学或外观，无法单独证明 GPU 拼接逐像素一致。另将 11-30 §8 的页／视口／目标／提交身份，以及「未收到 Down、穿透、拒绝准入、建笔」写进 S2、S3、S5 的具体诊断验收，供 S1 外窗插入回归对时。

## 3) 已核实无误的关键事实

- 现有置顶确实先抬根，再逐窗 `HWND_TOP` 并复核全局顺序。Host 首帧后的刷新失败确实走 `0xD102`。S1 去复核、S4 替换旧白板结构的分工有源码依据。 [Window.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Window/Window.cpp:2641) · [IdtMain.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/IdtMain.cpp:4417)
- 当前 DComp 是单 visual 挂交换链。Win7Dwm 已用 `SEQUENTIAL` 单缓冲，现有 DComp 与 Win7Dwm 共享 `Present1` 脏区提交。ULW 的单次调用只有一个脏矩形。 [Draw3.TransparentPresentation.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.TransparentPresentation.cpp:2133) · [ULW 提交](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.TransparentPresentation.cpp:1098)
- Draw3 后备图案参与画布帧时确实会让滚动规划退回整帧。D13 把背景和墨迹放到同一交换链，同时把窗口固定控件留在上层，可以延续现有分层思路。 [Draw3.DrawingController.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:2174)
- 当前白板普通翻页确实尝试驱逐非当前页，PPT 同 lane 切页保留合成缓存。驱逐前检查已确认修订，白板还取实时存储驱逐许可。 [白板翻页](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:30989) · [白板驱逐许可](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:861)

## 4) 无法静态确认、需实测的点

- **S2–S4 窗口切换**：Win7 RTS 停启及 WM_POINTER 捕获、PPT 快翻和窗口切换交错、可见帧交接、Settings 无焦点跳变、D8 各入口及 Explorer 重启。Win7 Aero 与 Basic 分别记录实际后端、任务栏按钮和屏幕结果。
- **S3–S5 GPU 与输入**：Win7 HARDWARE／WARP 的 D2D、透明 ULW 和不透明 HWND 像素对照，DComp 子层扩容及设备丢失后的命中恢复，红外触控短按与取消，连续书写时控件最长更新间隔。现代 Windows 用 PresentMon 或 ETW 对照控件显隐、书写和平移时的实际呈现模式。 [DXGI flip model 与 PresentMon](https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/for-best-performance--use-dxgi-flip-model)
- **S2、S6 存储与水位**：对三个环境执行写入中断、冷读和跨 Clear 撤回。关闭恢复后强退重启，检查无恢复询问、无存储或会话错误、后续写入成功。实际显存是否回落、档位数值、橡皮跨档尖峰与激光抽动的原因，均需按场景测量。