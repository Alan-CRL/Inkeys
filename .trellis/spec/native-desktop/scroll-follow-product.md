# Desktop 视图调整产品合同

## 范围与证据

本功能在Desktop主屏单一主要内容区域输出二维平移，不启用双指导航，不增加第二套GPU画布，不改Stroke点/历史/PageGUID或UInk v10。捕获和算法分别见scroll-follow-capture.md、scroll-follow-tracking.md。当前实现与结果以10-21-scroll-follow-product-integration的core-implementation/check报告为准；真实Mag worker与系统窗口交接仍必须单独现场验收，隐藏seam不能代替。

## 生产入口与所有者

- Business/ScrollFollow.h/.cpp：Off、Initializing、Tracking、Paused、Stopping；异步RequestToggle/RequestStop与GetSnapshot/Available，ActionTicket和生命周期退休。UI只读选中/未选中，原工具/笔属性保留。
- 原MagnifierThread的FreezeCapture回调：独占当前Context的Tracker Initialize/Process。借用图像不保存出回调，图像计算不占服务控制锁或目标邮箱锁，不等待Draw3/窗口ACK。Context用shared lifetime保护迟到回调。
- Draw3唯一owner：Host::BeginFollow、FollowChannel、WakeFollow、EndFollow；Draw3.ScrollFollow.h固定大小Channel保存身份、基准、latest和final。Apply只能由owner改真实Canvas。

Host每次Start必须按commandPublishMutex→presentationTargetMutex保护重建Channel和清零hold；FollowChannel复制走presentation门。窄接口为BeginFollow(session, expectedChannel={})、EndFollow(disposition=Restore, expectedChannel={})和HoldFollowAction(bool, expectedChannel)->bool；hold必须显式传所属Channel并检查是否取得/归还，不能裸减计数。Business Context和Action保存取得所有权时的Channel，Begin/End/Hold及归还均带凭据，Host在同门内核对。旧Host迟到的End或release不得关闭或递减新Host会话；不以可复用数字session替代拥有者凭据。Begin/End无expected只用于既有明确“当前场景”入口，进程整体RequestShutdown保留当前Host语义。
- 原StateMonitoring/WindowService：临时selection有效输出及双窗交接；控制worker读取精确ACK，不能同步要求UI等待PrintWindow或渲染屏障。

启动按Desktop/Freeze/能力检查、新Down关闭及accepted contact收尾、owner真实基准、有效F0/Tracker、辅助输出ready与实际窗口ACK执行。初始化失败回滚本会话；运行失效保持最后可信位置Paused，无自动恢复。Frame和采样状态必须关联成功Capture::Start返回的session；初始化新会话前不能解释上一轮保留的stop reason/统计。

## 像素、身份与单槽

Tracker.total是原捕获图像px，按Frame.sourcePixelsPerPixelX/Y映射一次到client/canvas px；当前Mag只接受identity transform，比例1。source/client差1px表示裁切，不按宽比重缩放；不乘除96/DPI。固定workArea ROI或显示/client/DPI改变应退休，不能在会话中重选ROI。

Target携带session、严格递增sequence、workspace/page GUID、host/scene/device/geometry与client尺寸。稳定身份不含每帧runtimeRevision，也不含交接会改变的outputRevision。重复/旧代/错场景/非finite拒绝；latest覆盖，不排图像或逐目标FIFO。owner从baseViewport-total求绝对目标，不能把丢中间帧当丢位移。

## 视口与结束屏障

owner用ApplyCanvasContentTranslationChecked计算位移，再复用画布平移的beginViewportRefresh(PanShift)：同一安全点提交真实Canvas viewport、L2环形平移与就绪表、缺块预算恢复（Tile 缓存随画布保留，不清热前像）；设备恢复路径只提交CPU viewport并请求权威刷新。平移不建Undo项、不清Redo，不改原点或Stroke点。钳制须报告并暂停，不能继续积算成成功跟踪。

Seal与Publish共用短锁，关闭发布并冻结最后成功提交的final；End可靠固定槽与普通命令容量独立，退出最终保存另有原final命令。Begin/End/Presented/Handoff回执都核对session，晚旧End不能改变新会话。Follow命令不走普通命令的场景重放，不能把旧Desktop重新切回来。

正常End跨帧阻止所有后继业务命令执行，仍继续contact终端回收、状态泵和渲染。final写回真实CPU Canvas后，要完成指定viewport的full present及recovery/refresh，再恢复当前真实工具effective output并等窗口成对ACK，才释放该会话准入。commandProcessed和仅outputReady均不能替代。其它输入blocker保留。

RetireScene和Shutdown是单调升级的不同终态，能打断正在等正常显示ACK的End。先撤销发布、在仍有效旧Canvas应用最后可信CPU目标，再执行场景/设备替换或PrepareExitAutoSave；结束进程不能等待已关闭WindowService的可见ACK。同步PW无取消/强杀保证，其占用资源按捕获合同保活。

SetOffSignal的最早退出通知只能调用RequestShutdownNoWait：只发原子撤销/唤醒，不构造控制worker、不取Host或Capture业务锁。必须保留原Window BeginShutdown→ArmShutdownSupervisor→offSignal/失败接管顺序；监督成功并完成原隐藏入队/Wake后，才允许有锁RequestShutdown。不能为了跟随收尾把业务等待插到Arm之前。

## 动作、工具与快捷键

临时selection有独立projection epoch，参与真实IdtState Publish/Reconcile/guard与Bridge输出，不递增真实modeRevision或shortcutIntentEpoch。恢复使用当前真实工具，不覆盖为启动时的过期工具快照。

Bar完整原动作保留原coroutine，PrepareAction/PollAction非阻塞等待End Ready，再执行原setter；同工具early return也必须先处理退出跟随。保留原bool、面板与触觉语义，不能跨等待持有原即时作用域。CompleteAction带该动作真实发布revision receipt，等同projection/同工具代的实际窗口ACK后再释放动作hold；取消、作用域退休和异常要归还自身ticket，不能放行到新场景。

Shortcut保持原owner pending/expected scope/lease/conditional result，先等待Follow End再走原发布。Follow关闭contact准入不能把整个shortcut context.available设false，避免Ctrl+Z等落到底层应用。普通Undo/Redo/Clear命令保留原接纳租约和FIFO，Host中央前置End保证跨帧顺序。

## 资源、诊断与测试边界

官方ViewAdjust ID、仅默认布局含ViewAdjust（已持久化B不补缺）及未知插件/自定义顺序保留见configuration-i18n-and-assets.md。Win8.1+与WOW64仅限制可选功能；能力查询动态解析新增入口，不提高Win7主程序硬导入门槛。

--scroll-follow-console和--scroll-follow-verbose复用唯一DiagnosticOutput::Session与有界异步队列；2026-12 合并统一日志后产品进程不再分配console，诊断行随DiagnosticOutput日志模式写入日志，专测入口仍用StdStream。默认状态/错误与每秒摘要，verbose逐帧；摘要包含capture accepted/rejected/API/耗时/占用、Tracker reason/confidence/FB/residual/coverage/relay、owner seq/viewport/clamp。可信度为质量分数。

纯protocol测试可纳入--no-window。新实际Host测试必须严格早退、拒坏argv、不读写用户配置/文档，所有自建HWND全程不可见/不激活、不调用真实ShowWindow或前台操作。私有持久化root显式传入；空root的owner退出测试只能证明CPU final，不能宣称落盘。实际输出ready可验证，系统窗口显隐ACK只能用明确标记的seam。名字含hidden的既有旧GUI测试可能仍ShowWindow，不能只凭名字运行。

保存回归必须包含实际Pen/HardPen的Drawing点路径：SolidLine是Shape，两个端点的平移不能替代普通笔验证。A前后点/width/style逐项一致，普通笔B锚点等于client Down加最终viewport；不要求不同时刻两笔的建模采样点完全相同。Eraser沿原蒙版stroke表示保存，不能拿其类型完成就当已擦中。

真实磁盘恢复测试不能以worker的committed计数代替Controller已消费并释放CPUfallback。有限harness观察receipt必须在原file/scene资格分支内、事实发生后发出：CommittedConsumed在diskReady且canvas.reset之后，LoadRequested在原请求实际接纳后，LoadedInstalled在CanInstall及真实restore成功之后，内存恢复另计MemoryRestored。声明/初始化/赋值/读取使用相同harness宏，且只在enableHiddenTestContactInjection绑定；不暴露任意Load或伪completion入口。A与codec零位移往返的x/y/width/style应逐值精确相等，只有实际平移后不同Stroke的浮点比较使用必要容差。

Desktop只改Viewport也应由原Clear/Exit捕获当前canvas.viewport；不为跟随增加逐帧保存。文件/codec往返、现有Clear Undo磁盘恢复、任意冷载Host是不同层级；当前没有通用Desktop冷载替换API，不得以codec Read/Import宣称产品冷载已验。A几何逐点/style/GUID比较，完整快照哈希还含fileGuid和viewport，不能当纯几何摘要。


## 早期UI生命周期与实屏夹具（2026-10-22）

Business状态转换可先于Bar::InitializeUI发生，Initializing/Stopping/Off的刷新必须使用已有`UI::Bar::RefreshToolState()`就绪入口，不能裸调用`barUISet.UpdateRendering()`。真实contentStateUpdatesReady=false时仍通知渲染但跳过状态/粗细文字对象访问；true时保持原完整UI更新。不得手造wordMap对象或fake ready以通过测试。Service自带16ms worker，不以手工Tick替代正式调度。

早退产品夹具的COM模式必须与普通Main保持MTA；用STA触发RTS RPC_E_CHANGED_MODE只能说明夹具差异，不能称设备不支持RTS。AV的WER异常模块/偏移不能代替线程栈；确定危险代码路径、修复后行为和精确故障指令的证据须分开。

用户单独授权可见/native测试后，旧hidden用例仍保持原不可见约束，另用严格早退入口。系统点击前必须验证专用Source屏幕GT/实际cursor命中自身窗口/取消和安全状态；激活Source的点击不是Pen输入证据。每个成功注入Down保留自身归还凭据、Up有界重试，部分注入或释放未证实不能PASS。正常退出仍走真实Business/StateMonitoring/WindowService ACK，安全层出现立即撤销新Show，不为测试改变前台限制或外部窗口。

空页Tracking按真实规则可pair(0,0)、Off恢复(1,0)，它只能证明协议/滚轮/视口，不能称墨迹可见。除中途settled外，Off后也必须将最终Viewport与实际Source累计GT核对。Capture Mag排除了墨迹，墨迹跟随须用真实屏幕像素；B的世界首点从实际Exit文件核对，不跨线程直接读取Canvas或构造预期文件。


## 真实样式与精确窗口回执（2026-10-22）

正常颜色/粗细setter会发布新的mode/bridge，而未必改变内容或runtimeRevision；StateMonitoring不能仅依赖runtimeChanged或一次性retry bool触发精确ACK重核。产品运行期间，当前ScrollFollowProjectionEpoch的真实回执过期也须在原250ms循环进入现有Reconcile/WindowService；稳定ACK一致后停止额外核对。不手写ACK、不额外Publish或改dirty/retry清除协议，不把Available误述为检查ACK。样式修复的静态/构建通过与实际setter→ACK收敛分开记录；安全层初始化前退出不能证明后者通过或失败。


实屏有限验证新增：PID43872已观察真实setter后同mode3/bridge5的ACK从0收敛为1，OS注入A被原RTS消费，非空辅助窗交接及32px移动的专用红墨迹core均零误差；它只证明这个案例，不是完整样式并发/硬件笔/退出保存通过。GT后续失配必须停止下一输入，不以Tracker高可信或当前ACK一致覆盖底图真值失败；先记录少量失配像素与实际窗口命中，只保存通过既有专用区域校验的图像。


## 原生短案例与测试预期校正（2026-10-23）

PID22200的专用OS鼠标完整短案例已独立核验：真实A/非空辅助交接、正32反16、正常Off、B、唯一实际Exit文件v10读回，viewport(0,16)。这是限定案例，不能外推长程、硬件笔、任意冷载或完整A历史数组。

屏幕测试中，已知笔色与灰底的极小覆盖混色可落在旧色差/背景容差间隙；只允许在既有墨迹走廊、原ink=false且背景失配时，以同覆盖率≤5%、各通道残差≤1解释固定笔色混色。强core、位置、数量、GT门槛保持；不能用允许N个未知像素或统一放宽颜色阈值代替。保存截图仍必须全ROI被解释。

OS整数光标位置与真实RTS解码Down不是同一精度层；专用native鼠标、稳定有效DPI、1:1原点/客户区、原始整数可精确转float等前提成立时，可用一HIMETRIC与推导float运算界校验光标到输入的量化差。Display DPI/2540不是任意RTS设备的解码系数，生产仍用GetPacketDescriptionData结果。文件Viewport .001、身份与codec校验不随输入量化界放宽，确定性hidden点测试不沿用这个界。

长程初始特征退休不得用relayGeneration增加代替；该值每个可信参考帧都增加。使用现有verbose同一帧的session/capture_session/accepted与initial_survivors、added/retained/retired事实，结合真实Source/owner移动及返程像素作离线验收；不新增可变Tracker/目标接缝。初/终真实ACK与每步只观察ACK须分开表述。


实屏原因码相同但门槛不同的定位应先复用现有`MotionStatistics`：verbose在原pw_us字段之后追加FB有效数、点/空间内点比例、存活率、格覆盖、次流、affine及参考序号/拒绝计数。保持旧日志前缀、唯一DiagnosticOutput队列和算法决策不变。点内点比例不能替代按格空间比例，coverage未填0也不能单独当确定门槛来源。外部固定标记/DOM位移正确与Capture质量/API成功，不是某个Mag帧逐像素无误的证明。

## 2026-10-23 局部追踪集成边界

visual-tracking 保留 Initialize/Process、原图像素 delta/total、绝对目标发布、Draw3 owner/GPU 缓存/UInk 保存协议。Capture LowInformation 保留标记交由 Tracker 判断，不直接作为 Capture 故障暂停。权威参考、内容锚点、支持范围和累计量只随可信结果一起提交；恢复期间 Draw3 保持最后可信绝对位置，不追补未经验证的滚轮量。短恢复不改变公开 MotionState 三态，超时 Paused 后不自动重定位。

应用与成功 Present 的新增计时只观测实际 Pending 的同序号执行，不能改变原 Begin/End/Off/Freeze/drain ACK 或把结束握手 Presented 当作每帧实际呈现。历史协议/持久化和 invisible-HWND 测试仍需通过，且不替代 Edge/Word/PDF 的真实墨迹、Off 后书写、保存恢复、Freeze 和退出的可见验证。准确性通过但实际仍6–10Hz必须明确标记流畅度/端到端未通过，不由离线CV耗时推断达标。


## 合并 refactoring/draw 后的集成边界（2026-12-08）

- 正常End完成（Complete）且最终viewport相对基准有变化时，只调用一次markPresentationMutation，使崩溃恢复日志记录最终视口；跟随期间逐帧不推进保存修订。
- 设备恢复路径提交同页最后可信CPU视口并Fail后，若视口相对基准有变化，同样登记一次修订。
- owner按绝对目标base-total计算后用RoundCanvasViewportCoordinate取整再提交，遵守对方“视口恒为整数设备像素”；Tracker保留精确累计，Applied回执上报实际提交的整数坐标，PanShift只对整数视口复用L2。
- 本帧先复位panShiftMayScroll再应用跟随目标，跟随的PanShift须保留到本帧Present（否则无墨迹露出条带时漏呈现位移）。
- Desktop崩溃恢复装入保留快照视口（MaterializeCanvasPage取整），不再用新会话空画布视口覆盖；跟随后Desktop视口可非零。
- 已知限制：识别修正的原稿是active但不visible，整页快照/冷页/崩溃恢复只保存visible，重载后撤回矩形不再露出原稿（与对方重载后丢失重做分支同类）；保留需UInk新增条件渲染字段，另行处理。
- 结束屏障的Presented要求最终视口完整恢复后的full present，渐进翻页的概览占位帧不能满足；workspace ready沿用对方渐进放行规则。
- Follow命令不走场景前缀，也不设置requireSceneMatch；准入原因位4096表示跟随会话或动作交接关闸。
- 对方已移除独立Freeze窗口角色与IDTLogger，Mag排除列表不再含Freeze窗；诊断窗ScrollFollowDebug按Setting线程分组参与成组隐藏、原生快照与安全清理。

## 2026-12-09 第二版：追踪线程、丢失状态与运动模型

本节补充当前合同。前文的启动、结束屏障、视口提交、身份与单槽规则保留。依据见任务 12-08-sfv2-b-capture-pipeline、12-08-sfv2-d-lost-recovery、12-08-sfv2-e-motion-model 的 research/。

追踪线程：

- 采集回调只做一件事：把工作区裁剪拷进帧槽（三个缓冲轮换，单槽）。Tracker 在独立的追踪线程上运行。来不及处理的帧被新帧覆盖，不排队、不补跑。
- 测试端口下同步执行，行为与改动前一致。
- 服务结束时先回收工作线程，再关闭帧槽、回收追踪线程。新会话开始时在持锁状态下回收上一条追踪线程，时长有上界（上一帧处理完）；这一点是已知并接受的。

丢失状态：

- `State` 增加 `Lost`。Tracker 报丢失时业务状态切到 Lost：不停采集、不封口通道、不撤销投影，位置保持最后可信值。Tracker 重新接受后回到 Tracking。
- Paused 的含义不变：Tracker 报严重故障或采集失效时停采集，不自动恢复。

运动模型：

- 目的是让墨迹在两次测量之间继续走、并盖住“采集到发布”的延迟。位置加速度估计；提前量随速度稳定程度从 0 到 100 ms；纠偏量按 40 ms 时间常数收敛；连续两次无位移判停；从静止一步走出 24 像素以上时直接到位、当次不外推；两次测量相隔超过 0.25 秒时重置并直接到位；非有限值、时间不晚于上一次的测量不采用。
- 追踪线程收到可信测量时写入模型并立刻发布一次；控制线程每个节拍在跟踪状态下再取值发布。位置与依据的测量都没变时不发布。
- 取时、写入测量、取值、发布在同一把锁内完成，取时不早于上一次；序号更大的发布不能带着更早时刻的位置。置暂停与发布共用这把锁（所有置暂停的地方都经 `MarkPaused()`），检查暂停与发布之间不会再插进一次置暂停；关停标志同样在锁内重查。模型关闭时的逐测量发布也在这把锁内。
- `Follow::Target` 增加 `trustedX/trustedY`（最后一次可信测量）、`measurement`（依据的测量序号）、`predicted`。模型开启时发布序号严格递增，但不再等于采集序号。
- 会话结束封口时，最后一个目标若是外推出来的，终值改取可信测量并把序号加一，让绘制线程重新应用。终值永远是测量值。
- `SetMotionModel(bool)` 在下一次会话生效，默认开；测试端口默认关。关闭时逐测量发布、序号等于采集序号，与改动前一致。产品设置里还没有入口。

复算结果与边界（30 Hz 测量、40 ms 到达延迟）：匀速 1200 与 2400 像素/秒偏差约 0（收到测量才动是 40 与 160）；减速滑行 12 像素；突然停下过冲约 30 像素，下一次测量到达后回位；阶跃无过冲。

没有验证过的，不得当作已通过：

- 实机观看：滚动时是否连续、停下时的回弹是否看得出来。
- 等间隔的大步跳动（没有平滑滚动的程序里匀速连拨滚轮）会被当成匀速并外推，两次跳动之间多走一段再被拉回。
- 发布频率提高后绘制线程一侧的开销。
- 连上 Tracker 之后整条链路的帧率与延迟。
