# PPT 会话、UI3 与可写页合同（2026-09-25）

## 1. Scope / Trigger

修改 native PPT 消费、UI3 位置/缩放/主栏场景、显式退出或 Draw3 页切换时适用。本页取代旧文档中把 `IdtDrawpad/PptImg` 视为生产页加载路径、把控件隐藏视为结束、把 dispatch 视为保存成功的描述。实际生产入口为 `IdtDrawpadFacade` + 单 Draw3 Host；旧键盘转译源码是 vcxproj 的 `None` 项。

## 2. Signatures

- 新独立 IID `D7A63F98-43B8-4BA1-A875-B55A5A04DC3E`：`IPptCOMSessionState.GetSlideShowState(long afterRevision)`、`EndSlideShowIfSession(long expectedShowSessionRevision)`。旧 IPptCOMServer 的 IID、顺序和 v1 descriptor 不变。
- 状态 envelope 恰含 `schemaVersion/stateRevision/showSessionRevision/bindingRevision/lifecycle/pageStatus/descriptor`。生命周期 `Active/Inactive/Unknown`；页状态 `Valid/EndScreen/Unknown`；descriptor 仍由原严格解析器校验。
- `Ppt::PublishSession(uint64_t,bool,HWND)`、`PublishPageState(int,int,uint64_t targetRevision=0,PageStateMode=InkReady,bool continuousNavigation=false,bool endScreen=false)`、`ResetPositions()`；业务回执 `pagePresented(session,target,current,total)`。
- `PublishProductPresentationUiReady(PresentationReadyIdentity)`、`SetProductPresentationInputSuspended(expectedIdentity,bool)`；target/ready 均含 `sessionRevision` 与 `PresentationPageKind`。Slide 用真实 `pageIndex<N`/SlideID；EndScreen 用内部 `pageIndex=N`、无 SlideID，`totalPages=N` 不变。
- `MessageBox::FallbackPolicy.enabled` 默认true，本入口置false；`MessageBox::IsShowing()` 覆盖排队/模态及回退调用期。`Bar::SetEndShowRequestCallback(function<void(uint64_t)>)` 与 `CompleteEndShowRequest(requestId)` 按请求配对。
- `TracePptTiming(stage,session,target,observedQpc=0)`；环境变量 `INKEYS_PPT_TIMING=1` 开启，默认关闭。原生 `[PptGate]` 仅输出数字/布尔：`sessionActive` 是活动状态、`sessionId` 是 `localSession`、`trustedTarget` 是可信目标布尔；`publish_accepted/document_ready/page_ui_ready` 用同 `sessionId` 与 target revision 关联。日志不写文稿路径、标题或墨迹，单次阶段差不是光学或 P95。
- 真退出边沿先捕获严格 `PptInputWorkspaceEpoch()` 再捕获 `StateModeTransitionRevision()`，由 `CompletePresentationExitStateMode(expected, inputEpoch)` 在白板意图锁与模式锁内先核验 epoch、保存 Presentation 工具、恢复 Desktop，再仅为仍有效的退出版本进入 Selection；Exiting 的 scene epoch 只授权完整场景恢复，不能授权该工具收尾；不得先在 Presentation 上选择后再保存工作区，否则下次放映会丢失工具记忆。窗口事务使用 `Window::Service::SetDrawpadSurfaceVisibility(visibility, stillDesired={})`。`stillDesired` 在窗口 owner thread、释放 Drawpad capture/更改显隐之前同时校验 bridge revision 与工具模式 revision；false 不触碰 HWND，调用方按最新状态重试。`INKEYS_PPT_EXIT_TRACE=1` 开启限频退出诊断，默认关闭。

## 3. Contracts

### 状态来源、调度与身份

- COM getter只取owner发布的纯值缓存；相同revision返回空字符串。事件只作轻量代次/唤醒提示（换页事件另发布纯值同场待定，见下条），owner负责常规dynamic读取和除Next/Previous外的命令（翻页直连见 [com-contract.md](com-contract.md)），不能在getter/事件handler跨线程扫描长期root。descriptor恢复优先于慢维护，busy重试不受稳定3秒复核deadline挡住。
- （2026-12-15）**换页事件即同场待定，防墨迹错页**：`SlideShowNextSlide`（DISPID 2013）在 PowerPoint 切到新幻灯片之前触发，上一页同样触发（用户实机确认），只推进动画不触发。事件处理调用 `SlideShowSessionCache.MarkPagePending()`：推进 generation；仅当场次 Active、本场已有 owner 发布过的页且 binding 未变时，发布同场 TransientBusy 形状——lifecycle 不变、`pageStatus=Unknown`、descriptor 为上次发布值的副本且 `status=TransientBusy/currentSlideId=null/slideIds=[]`，其余字段（页码、身份、HWND/PID、bindingRevision）保留；否则只推进 generation。待定内容在 owner 发布时预先序列化，事件回调不序列化、不访问 Office。换页前开始的观察因 generation 屏障不能覆盖待定，owner 新鲜观察发布新页 Valid 后才解除。
- native 无需新逻辑：`ResolvePptControlPage` 对 TransientBusy 返回未知页，不构成基础控制，于是走同场同 binding 分支，只 `SetProductPresentationInputSuspended(true)`，保留墨迹 target、画布与已显示页码（Pending）；raw 页码未被改写，Next 照常派发；新页 Valid 后按原 target→Present→UI ack 开放输入。待定形状不得保留基础控制（如 `Unavailable` 且 currentPage 仍等于 raw 页）：那会让 native 撤销墨迹 target、`PptInfoStateBuffer={-1,-1}`，页码显示与目标都要重建。无事件的轮询模式仍只靠 owner 观察发现换页，旧页墨迹窗口不在本合同覆盖范围。
- **绘制与 HWND 无关**（2027-01-01 用户确认）：文稿与页只认 COM（`ActivePresentation`、`SlideShowWindow.View.Slide`）。`ResolvePptShowAdmission` 分别给出翻页、墨迹、窗口三项：前两项只要场次有效；窗口项只管焦点、主栏定位和窗口关闭检测。句柄为 0、失效或 PID 不符都按“没有可用窗口”处理，不得关闭画布或翻页。descriptor 的 PID 由同一个 HWND 反查得来，比较它不能证明文稿归属。没有可用窗口时不抢焦点、不猜测OS目标。
- 没有窗口锚点的场次靠两处结束：托管侧确认断开（见 [com-contract.md](com-contract.md)）发布 Inactive；绑定服务代次变化（`IsWindowlessPptServiceEnded`）。不用 IsWindow(0) 推断退出。已结束场次的迟到 Active 缓存不能重开。
- 画布未开放的原因写普通日志：新场次一条 `[PptShow] … window=ready/unverified/missing`；目标持续缺失 1 秒写 `[PptInk] state=blocked reason=…`，同因不重复，恢复时写 `state=ready`。不含路径和标题。
- HWND保留用户已确认dynamic读不到的包装标量例外；读不到时按 [com-contract.md](com-contract.md)“标题识别”查找，不确定时返回 0。OS焦点仍验证非零窗口及当前场次；页级墨迹不验证窗口。不能只用固定HWND/PID的FakeAccessor宣称真实兼容。
- 基础控制页码不代表画布已加载，不写PptInfoStateBuffer、不发送pagePresented/Draw3 UI-ready；以PageStateMode的Pending/BasicControl/InkReady显式区分发布模式，不能凭targetRevision=0假装ready。提升为可信墨迹目标仍走完整target→Present→UI ack，旧Presentation目标必须隔离。
- UI内部pageAckEpoch随页码、target或mode变化推进，相同publication幂等；该代次必须来自实际PageControl渲染快照，经commit tracker传至五参内部回执。Ppt在同一stateMutex内校验代次并转发原四参native纯值回执，防止同数字同target的Pending→InkReady恢复接收旧帧。它不改变COM/Draw3 wire schema。
- 无事件时比较本次成功取得show的COM identity；旧对象的Active属性仍能读取不代表仍是当前show。更换时明确转移窗口所有权并推进场次，明确showCount=0后废弃旧show。Count缺成员可由fresh show文稿identity与View/页证据判断，属性失败本身不证明结束。
- 每场放映有独立 session revision；begin/end/读取候选存在 generation 屏障。旧事件、迟到候选不能复活旧会话。真实退出与结束页分开处理。当前放映仍在且总数 N 有效时，本轮 SlideIndex=-1 或 View.Slide 本身的普通 COM 取页失败可生成 -1/N，等同 View.State Done 的 EndScreen。不依据应用 Name、Caption 或 provider 决定结束页资格，无需末张、Next、事件或二次确认。忙碌、断连、缺成员、暂停或黑白屏取页失败、SlideIndex 异常均不合成 -1。Pending 时显示沿用稳定数字，操作依据本次控制页，允许同场手动回退与前进，保留在途防重和回执门禁。
- `View.State==5` 的 EndScreen 可在 `View.Slide` 不可用时读取同一次 `Slides` 的完整、唯一、正数 SlideID 拓扑；descriptor 保持旧 schema、`currentPage=0/currentSlideId=null`。忙碌/坏拓扑为 Unavailable/TransientBusy，绝不把部分 SlideID 或普通 Unavailable 放入结束页目标。State 3/4 的临时黑白屏不是结束页。
- native 新路径在放映期有界16ms观测，未放映100ms；旧 DLL 放映兼容路径保留50ms。16ms 是调度策略，不是实测端到端延迟承诺。必须保留 descriptor/原始页一致性、文稿 key、binding/target/session revision、SlideID/index 校验。
- runtime snapshot 在字段前取得 wait revision；等待必须使用判定前的版本，不能在决定等待后重新取版本。Host 重启不能复用旧 target revision。
- 可见性与生命周期分离；白板覆盖仅隐藏控件并拥有其工作区，不保存位置、不重放 PPT 进入/退出。临时无效页只暂停写入；不同 binding 的未知目标隔离。若已捕获的show HWND确实销毁，或成功查询到其拥有PID已改变，即使COM为Unknown也结束旧会话；不能以暂时隐藏或失焦作同样判断。

### Draw3 页边界

- target 接受后关新 contact admission；绘制线程收尾已接受持久笔迹到旧页，保留 FIFO 已接受命令及保存边界，取消 Laser，停止重连/惯性。未抬起的物理接触隔离至真实 Up/Cancelled，不允许跨页续写，也不无界等待 Up。
- 文档切换和成功 Present 是不同阶段。只有 replay + Present 成功才发布 identity-ready；页码随后带同一 target 发布。可见 PageControl surface 全部成功提交（没有可见控件则直接回执）后，匹配当前 target 才开放新输入。
- Unknown 暂停后清除旧 UI-ready；恢复同一页也须取得新回执。完整、可信的 EndScreen 则走独立 target→页槽切换→成功 Present→`-1/N` UI 提交→输入开放，版本与普通页同等严格。旧 UI ack、load/save 完成和 Host 重启前结果不能重新激活旧目标。
- 真正退出放映时，PptInfo 的可靠 Inactive/已销毁或复用 HWND 边沿发布 Desktop，并以退出检测时的工具模式 revision 有条件地调和 Selection（即使工具枚举本来是 Selection）；后来的用户 Pen/Shape/Eraser 修改不能被旧退出覆盖。等待 Desktop Selection 输出帧期间保留旧可见表面并重试；最新工作区/模式/输出与内容帧就绪后成对交接，有墨迹走辅助穿透 ULW，空 clean 页允许隐藏画布而主栏保持。条件 Selection 成功后再次更新 Bar 样式/渲染；退出的 Desktop 就绪交接立即刷新根，较新工具不被旧退出覆盖，也不跳过该层级恢复。不能靠非 layered 主 HWND 的 `WS_EX_TRANSPARENT`、AdmissionBlocked 或 MA_NOACTIVATE 推断 USER32 穿透。白板、Unknown、结束黑页和同次 rebind 不触发此收尾。
- EndScreen 的 UInk 是同一文稿文件中 N 个正常页之后的独立第 N+1 个 active canvas：`pageIndex=N/pageNumber=N+1`、2026-11-26 起写官方 `pageKind = 1`（EndScreen）、无 SlideID、独立 pageGuid/history（私有 `inkeysPageKind` 已删除，见 [uink-storage.md](../native-desktop/uink-storage.md)）。真实 `slideIds`/COM 总数仍只有 N 项；文件中没有结束页时冷读补空结束页。重排/增删页按 SlideID 投影正常页，结束页 pageGuid 随文稿保留并移至新的内部 N。
- parked/warm slot 先恢复旧 target，再比较有序 SlideIDs；普通 pageIndex/当前 SlideID/targetRevision 变化不是拓扑变化。

### 位置、保存和有效缩放

- facade 拥有运行偏好；PageControl 候选和成功提交按 session、layout epoch、pair version 交接。tracker 候选身份使用同一 D→S 短事务取得的 published 原始布局，runtime fit 只用于手势起点/可行几何及实际呈现；released pending 上开始下一次手势不能在相同 revision 上以 fit 倍率覆盖原始候选。全局 direct-move revision 只用于过期帧门禁，不是另一组的提交版本。旧完整快照在 ownership 释放后也不得覆盖新位置。
- 拖动候选的最终位置交接必须等同 pair 两面实际几何到位；released pending 继续持有布局，非吸附渲染兜底的纯位置移动不沿旧动画继续滑行；仅中轴吸附Y修正允许140ms的UI3过渡，中间帧不得提前确认pair。Up 使用该事件屏幕终点，保留 Page 阈值内预览及 Arrow/Whiteboard 边界；取消与旧代次不写回新手势。中间竖pair仅在距水平中线及距对应侧边扣除既有间隙后的额外距离均<=20屏幕DIP时吸附，复用BarBottomDockThresholdDip、只按既有布局DPI换算，不随控件倍率放大且不绕过组间碰撞；X仍跟随、两面同一动画时刻且进度单调，较早的render批次时间不得回拉owner已呈现坐标；重复采样/页码/Up不重启，真实打断与Up后旧capture取消分别处理。
- 拖动永不触发写盘。开关打开/关闭瞬间保存；记忆开启时真正结束放映或正常退出软件保存；关闭后保持冻结位置。每场进入恢复最近一次明确保存请求的冻结基线（当前进程可含尚未完成的请求），新进程恢复实际磁盘值。重置无论开关均更新默认值。
- 冻结请求基线与 durable saved revision 分开，不能将待保存称为已保存。两个业务队列统一版本仲裁；旧 JSON 跳过。临时文件完整写入/flush 后原子替换；失败保留原文件和原请求重试，不采集后续临时拖动。
- DPI、用户缩放、最终有效缩放分别归一化；最终值传入 BarPageSurface 后不重复 DPI 上下限裁剪。绘制、文字、命中、阴影、presentation 使用相同值。主屏布局边界与 DPI 来自同一显示快照；运行适配不写保存偏好，backing capacity 不决定呈现大小。白板继续独立布局。

### 主栏、确认和焦点

- PPT/白板共用桌面基线恢复合同，见 [Whiteboard 初版](../native-desktop/whiteboard.md)：进入前状态命中“位置”页勾选项（默认仅底栏状态）则变为居中底栏、展开并贴屏底5 DIP，可选主按钮方向；未命中沿用旧行为（展开底栏贴底保留是否居中，浮动/折叠保持）。互切不重拍基线，最终回桌面恢复进入前位置与形态。
- 主栏和四分页控件不互为位置障碍；共享光标光效接收区域不属于排斥逻辑。
- PPT/白板分页列表与主栏共用 UI3 按钮计算/推进/绘制及单一输入 worker，Window Service 仍独占 HWND；PPT 成对拖动、pair/version、页面呈现确认协议不变。长按由输入 worker 的计时状态推进，不在渲染回调中调用翻页业务。
- 持续 PPT 长按允许跨同会话的 page target revision；切入白板、换放映会话或当前 workspace 已失效时，旧请求必须被拒绝/取消，不能按新白板动作解释。Previous/Next 入业务队列时捕获窄白板意图 epoch，调用 COM 前再次校验非零且相等；进入/活动/离场阶段拒绝准入，完整 PPT→白板→PPT 往返也不能复活旧请求，重复同目标不退休有效请求。普通页码 revision 不影响这一身份，显式 Focus 仍独立沿原场次/前台策略。白板 Down/Up 还须校验当前页面代次，不能将旧页释放点击写到新页。同会话换页时 Draw3 例行发布 `Kind::Recovering`（恢复债务，呈现后清除，该状态也覆盖真实故障的自动重试 `Retrying`），不计入已接纳按压的身份，也不能取消按压或停止长按。已接纳的长按按原按钮已提交的几何判断是否移出，忽略按钮暂时禁用的状态。新 Down 的准入身份仍包含原始恢复状态，恢复帧提交会使排队的旧 Down 失效（拖动柄等恢复帧中仍可命中的控件照常）。已接纳按压使用不含例行恢复的按压身份，真实故障类状态仍使已接纳的按压失效，并立即停止长按重复。
- 仅主栏 EndShow 点击确认。PageControl 结束图标/滚轮/长按及原生 Esc/Office 退出不新增确认。请求携带 session 和 request id，过期完成不能解除新请求。MessageBox 在业务线程且不持渲染/窗口锁，默认取消、关闭取消、失败关闭，不走系统回退。
- （2026-12-15）结束页是可绘制页，Inkeys 不再拦截 Next 从结束页离开：托管结束页预检与 `polling`/`check` 语义已删除，结束图标和滚轮前进都派发 Next，兼容宿主决定是否退出。主栏 EndShow 确认对话框与 PageControl 结束页按钮映射为“结束放映”不变。
- 确认执行时再次校验managed session。返回1才代表匹配目标的Exit调用成功；0为过期/状态不匹配，-1为失败/超时。尚未执行的超时请求取消后不得迟到执行；已经进入Office的COM调用不能靠等待超时撤销，不得盲目重发。COM对象定向退出不以HWND非零为共同前提，但取得View后仍需核对同场generation/对象；取消、失败或新会话不改变模式。
- 有效进入放映、白板返回放映和有效 Previous/Next 业务动作须通过原业务队列向可信当前放映窗口交接焦点；先发布放映可见性，白板返回则等待离场事务完成。请求捕获会话与前台 HWND/PID，允许无激活悬浮 UI 从同一外部前台显式交接；执行前拒绝旧会话、已结束/不可信窗口和期间切换到另一前台的请求，不能因正常 Down/Up/Move/长按而误拒。白板受控隐藏导致的前台 fallback 按隐藏前后分段校验，仅当本段确实影响当前白板前台窗口时允许更新上下文；原本已是外部前台时，窗口/PID 变化必须取消交接。设置、颜色编辑、MessageBox 和仍活动的白板期间不抢焦点；绘制、拖动、渲染和周期轮询不反复触发焦点交接。

## 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| remember off 拖动后页码/显隐/设置刷新 | 保留运行位置，保存基线不变 |
| end/toggle 保存未完成立即重入 | 恢复冻结请求基线，durable revision 不提前推进 |
| 文件替换失败或旧 Settings payload 后到 | 保留原字节、当前偏好及对应重试；旧 payload 不回写 |
| DPI2 × user2.5、最终<.5 | BarPageSurface、背景、控件、命中和呈现同尺度 |
| 按住笔/鼠标/触摸切页 | 旧页收尾，旧 contact 后续样本不写新页 |
| 画布成功但页码 surface 失败 | 新页输入保持关闭，成功重试后才开放 |
| 同页暂停再恢复 / Host 重启 | 旧 ack 无效，重新呈现/回执，不复用旧 target revision |
| 新场次在旧确认框期间开始 | 旧请求拒绝，不退出新场次、不切新场次模式 |
| 白板覆盖 / 临时 descriptor 失败 | 不触发正常 PPT 退出或位置保存 |
| 退出检测后用户主动切 Pen/Shape/Eraser | 模式 revision 已变化时旧 Selection 收尾不覆盖新工具；窗口 owner thread 旧显隐命令在释放 capture 前因 bridge 或工具模式 revision 不匹配而拒绝 |
| Selection 输出未 ready / Present 失败 | 保留旧已呈现表面，等待最新目标帧并重试，不主动双隐藏、不伪造 ready；旧主窗保留期不承诺系统穿透，最终以辅助帧完成交接 |
| EndScreen 已确认并成功 Present / 拓扑暂不可用 | 前者才用独立 `N` 槽和 `-1/N` 同 revision UI 回执开放输入；后者保留安全待定且不冒充普通页 |
| 无事件且同 HWND 的结束重开完全落在观测间隙 | 外部可观测性限制；必须设备验收，不能宣称仅缓存已证明该提供方全部场景 |
| `SlideShowNextSlide` 已到达、owner 尚未观察到新页 | 同场 TransientBusy 待定：只暂停墨迹输入，保留 target、画布与显示页码；新页 Valid 经 target→Present→UI ack 后恢复；只推进动画不暂停 |
| 结束页上 Next / 原生页码落后时 Next | Inkeys 不拦截；宿主按自身规则前进或退出放映 |

## 5. Good / Base / Bad Cases

- Good：记忆打开→移到顶部→关闭并冻结→临时移到底部→重入恢复顶部；重置关闭态也持久更新默认。
- Base：相同目标和页码 heartbeat 幂等，不重复布局动画/descriptor 解析/磁盘保存。
- Bad：FinishDragPersistence 当成磁盘完成；等 active.empty 才发现换页；取一个更新的 revision 去等待已经发生的 ready；只先显示新数字而仍写旧页。

## 6. Tests Required

- 生产 PositionState/WriteJournal 与真实临时文件失败测试：旧完整快照、交错 pair、session/epoch、freeze desired vs durable saved、失败重试。
- 实际公共按钮/BarPageSurface offscreen 绘制/像素/命中与白板比例测试，不能只验证重复公式。
- ContactInput 并发 Up/retire/admission、Draw3 hidden held-Down→switch→Present→UI ack→old Up→fresh Down、late ack/暂停/Host reset/warm重排。
- managed owner/cache/退出及 acquisition-release ledger；native envelope 复用 descriptor parser，过期会话/请求确认状态机。
- managed `MarkPagePending` 发布 TransientBusy 形状并推进 generation，换页前开始的观察不再发布；非 Active/本场未发布时只推进 generation。native headless 同场 busy 只暂停输入、保留目标与页码的既有用例仍须通过。
- 完整 Debug|ARM64 Solution、headless、hidden/offscreen、托管测试、i18n、diff check。真实 Office/WPS/设备与延迟/CPU 另列实际条件，未跑标 NOT VERIFIED。

## 7. Wrong vs Correct

~~~cpp
// Wrong: 刚发生的 ready 已被这个新基准吞掉，还要再等一个采样周期。
if (!ready) WaitForProductRuntimeRevision(ProductRuntimeSnapshot().runtimeRevision, 50);
// Correct: snapshot 在判断之前捕获，通知发生在任一侧都能保留进展。
const auto before = ProductRuntimeSnapshot();
CheckTargetAndPublishPage();
WaitForProductRuntimeRevision(before.runtimeRevision, timeout);

// Wrong: 隐藏分页就当作真正结束；mem-off 松手也丢弃运行位置。
PublishSession(session, presentationVisible, hwnd);
if (remember) CommitRuntimePositionAndSave();
// Correct: 生命周期独立；提交运行位置与保存触发分离。
PublishSession(session, authoritativeShowActive, hwnd);
CommitVersionedPairPosition(); // 始终；仅 toggle/end/reset 冻结保存请求
~~~

## Scenario: PPT 原生批注接管与旧加载页门禁

### 1. Scope / Trigger

改动 `GetSlideShowAnnotationTool`、`ExitSlideShowAnnotationTool`、native 自动接管或旧 PPT 加载页时，沿用本合同；两套设置仍分别归属 `main.json` 的 `AutoTakeOver*` 与 `pptcom_configuration.json` 的 `ShowLoadingScreen`。

### 2. Signatures

- 旧 `IPptCOMServer` 方法顺序/GUID 不变：`int GetSlideShowAnnotationTool()` 返回 0=无/不可识别、1=画笔、2=激光笔、3=明确命名的荧光笔；`bool ExitSlideShowAnnotationTool()` 只在 owner 确认原生工具退出后返回 true。
- native `ChangeStateModeToPptAnnotation(PptAnnotationTool tool, uint64_t expectedRevision)` 在同一工具模式锁内校验 revision、设置笔型与 Pen 模式，再发布 Draw3。

### 3. Contracts

- `PptComService` owner 每次维护时读取 `SlideShowWindow.View`，释放本次获取的 View；跨线程 getter 只读按 session/binding/window 配对的纯值缓存。WPS 可有活动会话但 typed HWND 为 0，managed仍维护基础控制与工具缓存；native自动接管须取得已呈现的可信墨迹目标，避免退出Office笔后没有可用画布；不要求窗口。
- 标准 `PointerType=Pen` 映射画笔；可用的 `LaserPointerEnabled=true` 优先映射激光笔。当前 PIA 无此属性，激光状态按名称 late-bound；荧光笔仅在提供方明确返回其名称时映射，不猜测未知整数，也不把标准 Pen 推断成荧光笔。
- 退出原生工具请求走同一 owner 邮箱，超时请求不能稍后执行；owner 重读工具、关激光/复位指针并确认已退出。native 仅在同一 service/session 且原生退出成功、用户工具 revision 未变化后接管，成功才消耗 `AutoTakeOverOnce`。
- 旧 PPT 加载页的实现（`kPptLoadingPageEnabled` 开关、`FreezePPT` 触发与加载画面显示）已于 2026-12-03 随 Freeze 窗口作为死代码删除；设置页保留停用说明卡但不提供 toggle。读取时忽略本地 ShowLoadingScreen 并固定内存 false；完整设置快照与 WriteJournal 公共序列化边界（含仅位置写回）均固定输出布尔 false。

### 4. Validation & Error Matrix

| 条件 | 行为 |
| --- | --- |
| Office 忙碌、未知工具或 native 原生退出失败 | 不切换 Draw3，不消耗一次性接管；下一次维护可重试 |
| 退出请求等待时换场或用户换工具 | 拒绝迟到接管，不覆盖新场次/新工具 |
| WPS Active 但 typed HWND 为 0 | 页面可信时画布、按页保存和自动接管照常可用，只是不抢焦点；页面或文稿身份不可信时仅保留基础控制 |
| `ShowLoadingScreen=true` 的旧文件 | 说明块可见但无编辑器、本场不触发加载页；下次任意设置/位置写回规范为 false |

### 5. Good / Base / Bad Cases

- Good：owner 读到原生 Pen/Laser/明确命名 Highlighter，成功退出后同一修订切换对应 Draw3 工具。
- Base：无原生批注时 getter 返回 0，不动用户当前工具。
- Bad：native getter 直接跨线程访问 Office RCW；先切 Draw3 再忽略原生退出失败；把未知 `PointerType` 整数当作荧光笔。

### 6. Tests Required

- managed fake View 覆盖 owner 缓存、跨线程 getter 不读 live View、Pen/Laser/明确命名 Highlighter、活动会话 HWND=0、owner 退出确认与过期请求。
- 完整 `InkeysRepo.sln Debug|ARM64` 与 headless/managed 测试；真实 PowerPoint/WPS 的工具选择、原生退出、输入命中仍需非自动 GUI 验收。

### 7. Wrong vs Correct

~~~cpp
// Wrong: 先切应用工具，原生批注即使仍占用输入也当作成功。
ChangeStateModeToPen(); ExitPptSlideShowAnnotationTool();
// Correct: owner 确认退出后，同一会话与工具版本才发布 Draw3。
if (ExitPptSlideShowAnnotationTool(server) && SameSession() && SameModeRevision())
    ChangeStateModeToPptAnnotation(tool, expectedRevision);
~~~

## 2026-10-15 白板截图反馈修订

白板最新 UI/最小化合同见 [whiteboard.md](../native-desktop/whiteboard.md)，覆盖此前同页的旧行为：更多和主题为同 HWND 内分开的上方/右侧矩形，采用共享属性 Back 动画；2×2 分页标签使用主文字槽。最小化隐藏画布和分页但保留主栏，已有展开底栏回到任务栏居中位置；PPT 活动时拒绝最小化。居中白板空间不足换向按屏幕边缘计算。Freeze 使用国际化 Inkeys 标题与 exe 图标。（2026-12-03：Freeze 窗口已在第 3 步 S4d 删除，任务栏按钮、标题与图标改由独立白板窗口承担，本段的最小化与 Freeze 表述仅作历史记录，现行合同见 [whiteboard.md](../native-desktop/whiteboard.md) 的“独立白板窗口与环境切换”。）

## PPT 全局 UI 缩放（2026-10-19）

- 四分页使用布局屏幕的主栏三态缩放基准（关闭/DPI、48DIP基础量、任务栏真实量）×`UI.Bar.Zoom2`×各自控件倍率，当前仍按主屏布局；`PptState.uiScale`为帧内派生值，不属于保存位置或控件偏好。Bar内结束放映按钮继承Bar尺度，不恢复旧独立退出窗口或兼容exitScale。
- PageControl几何、运行fit、Clamp、拖动及呈现共用有效UI尺度；PPT 与白板底部主体的可见描边外沿默认距屏幕底边 `5×真实DPI/96` 像素（按整数坐标保守舍入），底部布局/fit/Clamp/拖动反算共用此底距与含半描边的可见高度；仅 PPT 继续叠加用户保存的 bottomPairHeight 偏移；左右侧和 middle 既有间距仍随控件尺度变化，20屏幕DIP中轴吸附阈值与组间碰撞间隙继续仅使用真实DPI。同屏工作区转换的底部列表、背景宽度和按钮位置沿同一批次动画；保留内容不参与整栏淡出，窗口包络跟随 Scene 实际几何。底部活动会话资格与中部放映可见资格分别用于布局/适配/预算，输入仍按原门禁执行。全局倍率不写回PPT各自倍率；白板展开也使用同一主栏任务栏/DPI基准×`UI.Bar.Zoom2`，保留独立位置且不叠加PPT局部倍率。
- 全局倍率/基准模式变化显式RequestAll，PPT与白板均不能依赖后续翻页唤醒；页码提交、pair版本和实际几何到位门禁保持原合同。横纵PPT默认使用70×70DIP标准按钮及双行页码，原32.5DIP紧凑布局由共享编译期开关禁用并保留源码。

## 三工作区交接中的放映准备（2026-10-27）

- Desktop／Presentation／Whiteboard的稳定业务投影统一读取协调层Committed；尚未退休的Pending用于准备目标呈现，不提前改变稳定主栏、工具记忆或Desktop基线。
- Whiteboard返回Presentation时，当前版本的目标页码允许先按Pending实际呈现并发布既有UI-ready，不能等待Committed先成为Presentation；分页命中、墨迹和会话操作仍逐项遵守原有权限，准备呈现不等于接纳输入。旧会话、旧target或旧工作区版本的回执不可确认新交接。
- 合法BasicControl以及Unknown会话事实沿用既有资格；缺少可信墨迹target/HWND时可在真实隐藏并穿透画布后完成仅控制呈现，不伪造InkReady，不为不存在的墨迹target永久等待。受保护/fatal安全退场仍核对完整故障身份，不清独立故障门。
- 白板内的放映开始、结束和换文稿更新后台可信会话事实；关闭白板时按最新事实返回Presentation或Desktop，不恢复已经结束的旧会话。普通翻页不推进工作区交接版本，继续使用session/target、slot、输出及UI-ready身份。
- 验证须覆盖W→P的实际页码准备、PPT结束后W→D、过期UI-ready、BasicControl和Unknown；离屏测试不代表Office/WPS及系统任务栏实机验收。

## 分页异步原生确认（2026-10-28）

PageControl 的页码/UI-ready 同时要求像素事务和 Window Service 当前 candidate 的完整真实回执。固定帧命中与 damage revision 随候选捕获；旧 session/target/pageAckEpoch、workspace/publication、设备或 HWND generation 的完成不得提交后来帧。新几何/身份 native pending 期间禁止对应新输入（2026-12-24 起，仅页码、目标或例行准备变化不算新身份，见下方链接的候选合同）；保留合法已准入手势不等于提前确认新页。普通 Show 不作为 promote，显式 Pointer Down 提升与可见性分开。具体 candidate/receipt 与失败矩阵见 [窗口候选合同](../native-desktop/rendering-and-ui.md#ui3-原生窗口候选与真实回执2026-10-28)。

成对拖动只在当前 mask=3 的真实回执后提交；owner 与 ULW 通过 role lease/presentationRevision 互斥。最后 Move+Up 无后续消息也保留 pending 并收敛；旧像素/旧 session/旧 pair 回执不能覆盖新位置。Pointer Down 的 RequestPromotePptWindow 是独立异步事件，不受逐帧 candidate latest-wins 覆盖。

## Scenario: 普通翻页快速描述符与导航等待反馈（2026-10-30）

### 1. Scope / Trigger

修改 `PresentationDescriptorReader`、普通/周期 descriptor 刷新、PPT owner 命令顺序或 Previous/Next 等待视觉时适用。目标是避免动态媒体和长文稿把全文稿 COM 扫描放大成秒级无响应，同时不放宽墨迹身份门。

### 2. Signatures

- `ReadFastShow(presentation, slideShowWindow, stableTopology, out pageStatus, out requiresFullTopology)` 读取新鲜 `FullName/Name`、当前 `View.State`、同次 `SlideIndex/SlideID` 和 `Slides.Count`；完整 `ReadShow` 继续负责有序全量拓扑。
- `stablePresentationTopology` 是 owner 私有的最后一次完整 `StableSlideIds` 纯值缓存；公开 descriptor schema 与 COM ABI 不变。
- native `PublishNavigationWaiting(session,epoch,next)`、`CompleteNavigationWaiting(session,epoch)`、`ClearNavigationWaiting(session=0)` 只发布命令视觉等待，不产生页回执。`PageControl::PptState.pagePreparing`（默认false）与 `IsPptPagePreparing(state)` 独立表达已观测的页面准备。
- `INKEYS_PPTCOM_TRACE=1` 开启 managed fast/full/owner 聚合诊断；`INKEYS_PPT_TIMING=1` 同时开启 native `[PptNav]` 与既有 `[PptSync]`。两者默认关闭。

### 3. Contracts

- fast 仅在相同有效 binding 与放映 session、文稿身份仍由本次新鲜 `FullName/Name` 确认、非 EndScreen、页数一致、当前索引合法且当前 SlideID 等于缓存该索引 ID 时复用拓扑；周期到期本身不授权全量 `Slides.Item`。
- 无缓存、binding/session/文稿身份/页数变化、当前 ID 缺失或不匹配、显式失效、EndScreen 及无法安全分类的错误必须 full 或走既有安全降级。只有当前 generation 的完整成功才能重建缓存；busy、部分读取和普通失败不得污染它。
- 非当前页重排允许延迟发现；访问到不一致索引时，完整校验成功前不得发布该页可信墨迹目标。fast 不复用旧场 HWND/PID。
- owner 每轮先完成最新页面/场次观察，再按进入时有界邮箱排水，最后进行非必要 descriptor 维护；不得为了命令优先使用旧 stamp 操作已变化页面，也不得让持续新命令饿死维护。该顺序只约束仍走邮箱的 ExitShow/ExitAnnotation/View/Activate；Next/Previous 自 2026-12-15 起在调用线程直连，不排在观察之后（见 [com-contract.md](com-contract.md)）。
- 命令等待反馈携带 session/epoch/direction；重复点击保留原 epoch，完成未翻页、换场、退出和 shutdown 必须清除或替换。三点不确定标记保留真实旧页码和布局，不参与 Draw3 ready、PageControl ack 或输入准入。`PptNavigationWaitingState.BeginSession` 只由真实场次发布建立活动身份；`Complete` 即使早于 `Publish` 也记录同场完成 epoch，迟到/旧发布不得复活等待；`Clear` 退休场次，无标记时也拒绝在途旧发布。

- 页面准备从Ppt同一stateMutex快照投影：positions Active、PPT Visible、非零session、PageStateMode::Pending或Recovering进度，且按当前session过滤后的recovery为None或Recovering。pagePreparing进ArePptStatesEquivalent，保持同数字模式切换的重绘；BuildPageContent在PPT准备阶段提供方向标记，由Scene合并为页码区域右上角单组三点，OR原命令方向等待，不借旧方向/epoch。白板明确隔离，错误/重试保留原文案。
- InkReady/BasicControl使pagePreparing为false，清点与新页码由同一成功UI事务显示；false不证明Draw3最终ACK/输入已开放。原target/Present/UI ack门、命令水位与single-flight均不变。命令Complete后到首次Pending尚无忙证据的区间不补假进度，不用TTL或等待target变化来猜同页动画/no-op；键盘触发真实Pending同样可显示准备点。

### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 同场普通翻页或周期 fast | 全量 `Slides.Item` 次数为 0，raw/descriptor 当前页一致后才推进 target |
| 当前 ID 不匹配后 full busy/失败 | 可疑缓存失效，不能下轮静默复用 |
| fast busy 后恢复 | 保留最后完整缓存；恢复 fast 仍重新核对新鲜身份、当前页与页数；身份 busy 不携带旧路径冒充当前文稿 |
| 同 binding 另存/首次保存/结束后重放 | 重新确认 FullName/Name，新 session 首次完整验证；旧文件身份不得进入新目标 |
| 非当前页重排后被访问 | 先 full 并验证有序唯一拓扑，再开放该页输入 |
| 命令完成但页未变/同页动画/no-op | 清除命令等待并允许重试；仅真实Pending保留通用准备点，不伪造页码/ready或永久等待换页 |
| 命令已Complete、raw/descriptor失配或新页未呈现 | 原Pending保留旧数字，页码区域右上角显示单组三点；恢复InkReady/BasicControl同帧去点 |
| HWND0 BasicControl/同场recovery/白板隐藏 | 不等待不存在的墨迹ACK；错误/重试和白板语义优先，不残留通用PPT点 |
| 导航 Complete 先于 Publish | 记住终态并拒绝该 epoch 及更旧发布，不能留下永久等待 |
| 旧 session/epoch 完成或退出 | 不得清除新场等待；shutdown 清空全部等待 |

### 5. Good / Base / Bad Cases

- Good：普通第 3→4 页 fast 只核对当前页，点击后的等待标记不替代 `descriptor_accepted → canvas_presented → page_ui_ack → input_open`。
- Base：非当前页重排暂未改变当前 ID 时可 fast；访问受影响页时 full。
- Bad：固定 3 秒到期就扫描全文稿；邮箱命令先于最新观察执行；full busy仍保留不匹配缓存；把命令Complete当页面已呈现或用等待标记提前开放画布。

### 6. Tests Required

- `PptCOM.Tests` 断言同场 fast/周期全量 Item=0、同 COM identity 的另存/首存及结束重放、身份 busy/失败/意外 COM 标量、迟到 generation、失效矩阵、非当前页重排、fast/full 释放账本及真实 service 对邮箱命令的观察→命令→维护顺序。
- `bar/page-control` 覆盖等待生命周期、Complete→Publish、旧epoch/场次乱序、退出/shutdown后迟到发布、pagePreparing状态比较、命令Complete后Pending双点、BasicControl/recovery/白板隔离及ready/旧ACK不变；`ppt/session`保留数值协议。真实`app/bar-eraser-offscreen`覆盖四surface三倍率、同页3/N Pending持续双点、InkReady4/N同帧去点、BasicControl target0清除、partial=full与采样启停BGRA一致。完整`--no-window`另行回归。
- 完整 `InkeysRepo.sln Debug|ARM64`、同步同次 DLL/TLB 并核对 EXE 内嵌 DLL。真实 Office 冷/暖鼠标键盘进入/离开动态媒体页须记录 fast/full 与 QPC；未运行的 WPS/版本标 NOT VERIFIED。

### 7. Wrong vs Correct

~~~csharp
// Wrong：周期到期或普通翻页都重新枚举全文稿。
candidate = presentationDescriptorReader.ReadShow(application, presentation, window, revision, out pageStatus);

// Correct：先核对当前证据；只有失效或必须重建时才 full。
candidate = presentationDescriptorReader.ReadFastShow(presentation, window, stable, out pageStatus, out requiresFull);
if (requiresFull)
{
    stablePresentationTopology = null;
    candidate = presentationDescriptorReader.ReadShow(application, presentation, window, revision, out pageStatus);
}
~~~

~~~cpp
// 同一发布快照先过滤recovery，再投影真实Pending；视觉不生成ready。
state.pagePreparing = state.presentationActive && state.presentationVisible
    && state.layout.session != 0
    && (pageState.mode == PageStateMode::Pending || state.recovery.kind == PptRecovery::Kind::Recovering)
    && (state.recovery.kind == PptRecovery::Kind::None || state.recovery.kind == PptRecovery::Kind::Recovering);
content.navigationWaitingPrevious = !content.whiteboard
    && (IsPptPagePreparing(ppt) || IsPptNavigationWaiting(ppt, false));
content.navigationWaitingNext = !content.whiteboard
    && (IsPptPagePreparing(ppt) || IsPptNavigationWaiting(ppt, true));
~~~

## Scenario: 导航分段性能诊断（2026-11-01）

### 1. Scope / Trigger

定位控件请求总等待与owner执行不一致（例如1228ms对141ms），仅增加观测，不改变队列/调度/超时/COM访问/焦点或ready行为。人工PPT与GUI复测由用户执行，AI只构建和跑无窗口验证。

### 2. Signatures

- 进程启动开关 `INKEYS_PPT_PERF=1`，默认关闭；既有 `INKEYS_PPT_TIMING=1` 可同时采集PptSync。
- 数值协议 `[PptPerf] v=1 source=native|managed pid tid qpc frequency span parent event=begin|end|instant stage op`。
- native附加 `local_session/epoch/result/hr`；managed附加 `request/show_session/binding/result/executing/completed/cancelled`。各source独立编号，不把本地场次与managed场次、epoch与request强行相等。
- 用户入口 `Scripts/Start-PptNavigationDiagnostic.cmd` / `.ps1 [-PrepareOnly]`；离线 `Scripts/analyze-ppt-navigation.py <采集目录或日志> --json <输出文件>`，自测 `--self-test`。

### 3. Contracts

- QPC/Stopwatch为共同时间基准，记录frequency；取时先于格式化与sink。native-request在入锁前开始，native-queue在成功push后锁内捕获，出队结束也锁内取时；实际写日志都在锁外。
- native阶段为native-request/native-queue/native-business/native-com/native-focus，附加complete/discard/com-error事件；COM的returned不冒充Office已成功翻页。
- managed阶段：Next/Previous（2026-12-15起直连）为managed-request/view-get/invoke，不再产生mailbox-wait/owner/command-precheck；仍走邮箱的命令为managed-request/mailbox-wait/owner；维护为observe/maintain-binding/rot/descriptor/descriptor-fast/descriptor-full/annotation/caption。mailbox-enqueue/dequeue/stop-drain/skipped/complete仅保存纯值，不创建或跨线程缓存RCW。分析器对直连导航缺少的邮箱/owner字段保持null，不视为配对错误。
- Observe细分为`observe-active-presentation/presentations-count/presentation-identity/show-count/window-get/window-presentation/window-presentation-identity/total/view-get/view-state/current/hwnd/window-identity/session-commit`（每项均带`observe-`前缀）；释放分组为`observe-view-release/retired-window-release/temporaries-release`。这些只包裹原调用，不增加读值、比较、转移或释放。
- 共享getter子项为`read-current-slide-get/index/release`、`read-slides-get/count/release`、`read-show-windows-get/count/release`和`read-presentations-get/count/release`（各项使用完整前缀）。它们嵌套在相应Observe分组下（command-precheck已随结束页预检删除），不能把一次对象取得当成多个独立读取。
- 禁用不格式化或读QPC；输出失败不得穿透业务或改变IErrorInfo，禁止Marshal.GetHRForException。managed原始stderr仅在新开关显式启用时打开，独立于ConsoleOutput.PptCOM，不创建可见控制台、不改Console全局出口。
- 邮箱命令的2秒wait返回与owner结束分别记录；executing超时仍可晚完成，不推断取消、不自动重试。直连导航没有本地超时。原dynamic与每次取得finally释放合同保持不变。
- 分析按pid/source/span配对并核对不可变身份；跨层在native-com内寻找唯一managed-request（先同OS线程，再唯一时间包含）；封送换线程允许，歧义保持unknown。维护重叠仅统计实际owner线程，嵌套维护不重复累加。
- `maintenance_overlap[]`子阶段结构包含`total_ms/overlap_ms/children/breakdown_status`及`accounted_total_ms/accounted_overlap_ms/unattributed_total_ms/unattributed_overlap_ms/notes`。仅沿同owner线程、有效parent与时间包含的直接子项递归展示；只在直接子项完整且互不重叠时计算accounted，孙级不能再次加进父级。unattributed是实测父区间减直接子项，不能据此猜为某个Office调用。
- 旧v1无子阶段时`children=null`、`breakdown_status=unavailable`，父总时长/旧聚合仍有效；没有记录不是0ms。子边界缺失、身份/时钟冲突、越界、parent非法或兄弟重叠时标partial，相应不能证明的统计保持null/unknown。
- 入口固定本工作区EXE/工作目录，记录产物SHA、内嵌DLL一致性、诊断标记、HEAD、PID与QPC/UTC锚；已有Inkeys时拒绝启动，由用户正常退出，不kill。仅子进程设置开关，不改配置/PPT或永久环境；正常退出后复制原生日志，异常/中断保持明确状态。
- 使用已安装且执行策略允许的PowerShell宿主，不修改/绕过执行策略。PrepareOnly只验证并写元数据，不启动产品窗口。

### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 开关关闭 / Console设为Null | 前者0字节；后者显式开关开启仍有成对stderr事件 |
| writer抛错 / COM成员失败 | 业务原返回/异常与IErrorInfo不变，既有释放完成 |
| producer锁等待 | 计入request总时间/剩余，不误算为成功入队后的驻留 |
| 超时后owner晚完成 | 分别保留wait-return、owner end，不声称取消 |
| begin/end身份冲突、记录缺失或时钟频率冲突 | partial/unknown，不凭行顺序或不同编号猜配 |
| 有维护/键盘日志但无控件请求 | no-native-navigation，不称为已分析到控件慢样本 |
| 旧Observe聚合无子阶段 | 父区间有效，children=null/unavailable，不倒填0ms或误报已定位成员 |
| 细分读取/释放开关启停、busy/missing/断连/换场 | 读取次序/次数、释放账本/顺序和原状态结果完全一致 |
| 已有实例、旧EXE无标记或内嵌DLL不一致 | 正式采集拒绝，保留元数据/明确错误 |

### 5. Good / Base / Bad Cases

- Good：一条Previous分清native队列、COM进出、直连view-get/invoke及focus；邮箱命令另分清精确邮箱驻留与owner执行。
- Base：纯键盘没有native-request时仍可保留维护数据，并明确没有控件样本。
- Bad：用文本写出顺序配对、把整个native-com当View.Next、跨线程ROT误归因于owner、把timeout当取消或日志缺失当0ms。

### 6. Tests Required

Managed既有dynamic/释放账本、启用/禁用、writer异常、IErrorInfo、实际请求和维护、停止排空/取消/2秒超时晚完成；native `ppt/session` 测生产诊断helper的禁用零调用、跨线程乱序、异常闭合、context恢复、精确入队和输出故障。分析器测试长队列/焦点、嵌套去重、精确邮箱、超时晚完成、乱序/重复/缺失、pid/clock/身份冲突、无控件及异线程维护排除。入口PrepareOnly和PS AST无GUI检查，完整Debug|ARM64、同次DLL/TLB与EXE资源哈希交接；Observe细分还须对照启用/禁用时的原操作序列、acquisition/release和场次状态，覆盖正常、Count0、missing/busy/断连、换窗/结束及迟到generation；分析树须测试getter/release嵌套、直接子项去重、旧无子项、部分/非法子项与未归属统计。具体Observe成员归因待用户细分版日志，不能由原聚合记录倒推。

### 7. Wrong vs Correct

- Wrong：在获取业务队列mutex前记queue begin，或在COM wait超时后写cancelled=1。
- Correct：push成功后取queue时刻，锁外输出；按原request状态分别记录wait与owner，未知仍为未知。

## 导航等待时让出 ROT 发现（2026-11-01，已于 2026-12-15 删除）

Next/Previous 改为调用线程直连后不再在 owner 邮箱排队，ROT 让出失去作用，已整套删除：`ScanActivePowerPoint(targetApp, out bestPriority, out targetPriority)` 不再有 `pending`/`deferred` 参数与扫描器内检查点，`CanDeferRotDiscovery`、`rotScanDeferredLastPass`、`SlideShowOwnerMailbox.HasPendingNavigationRequests` 及 `rot-deferred`/`rot-forced` 区段均不存在。ROT 发现按原 500ms 慢维护完整执行；扫描器单项与外层 `finally` 逐笔释放、唯一 winner 转移、禁止 GC/FinalRelease 补漏的合同不变（见 [com-contract.md](com-contract.md)）。不得为翻页重新引入发现让出或扫描中途返回。

等待不可见时，业务enqueue不证明UI接受/绘制/提交；默认关闭的PptWait固定数值链路与同attempt/pending回执证据合同见 [UI3 Render Diagnostics](../native-desktop/ui3-render-diagnostics.md#scenario-ppt-导航等待的有限数值链路2026-11-01)。该诊断不改COM/场次/页码/ready；离屏三点像素通过不能替代用户实机可见性验收。

## Scenario: 恢复进度页码角标与稳定数字（2026-11-01）

### 1. Scope / Trigger
正常新目标也会发布Recovering；进度不应使数字进入Status文字动画。前后翻页和准备共用页码右上角三点，不在箭头上画。

### 2. Signatures
Ppt私有StablePageNumbers::Observe(session,current,total,mode,endScreen=false)；PptState新增numericPageOverride/displayedCurrentPage/displayedTotalPage（默认无override）。字段仅用于显示，不进入COM/wire schema。

### 3. Contracts
- Recovering保留原非None控制状态，PptInfo强制Pending/target0、Ppt PagePresented拒绝、Host输入门、Retry资格全不改变。只有内容分类改为Numeric+Preparing；真正Conflict/ReadFailed/PresentFailed/Failed保留Status文案与Retry，Recovering期间中心原不可交互规则保留。白板switching文字不变。
- 同stateMutex快照先过滤同场recovery；Pending或Recovering使用明确视觉override。稳定缓存只在实际PublishPageState的合法InkReady/BasicControl数字更新，初始化/换场/退场清除；无缓存显示-/-，不能fallback到未来控制数字。Recovering先到旧InkReady与None先到仍Pending都不能泄露未来数字。
- currentPage/totalPage/target/pageAckEpoch仍是原控制身份；显示override只生成文字并参与equivalence，不授权ACK、输入或改变EndShow判别。真实Ready/Basic取消override，更新数字与去点同帧。
- Scene把任一navigationWaiting方向合并到Page(id3)局部右上角，中心y=top+7DIP、x=right-20/-15/-10DIP，半径1.6DIP，按原scale变换；不改布局/字号，角标包络与主次文字槽分离，Arrow无点。waiting变更损伤Page区域，清除不留残影；每面仅3点/1branch。

### 4. Validation & Error Matrix
| 条件 | 必须行为 |
| --- | --- |
| control4/Pending或Recovering、稳定显示3 | 仍显示3和角标，控制4/target0/ACK不变 |
| 初次无稳定值 | -/-与准备角标，不能提前展示目标数字 |
| InkReady4或BasicControl | 同帧显示实际数字并清准备角标，原UI/input门保持 |
| 真正错误/冲突/可重试 | 原文字/动作保持，不能清恢复态绕过Pending |
| 左/右翻页方向切换 | 同一Page角标位置，箭头像素不因等待变化 |

### 5. Good / Base / Bad Cases
Good：Recovering前后Numeric即时，旧页数字在准备中保持，之后真实新数字同帧替换。Base：默认无视觉override的旧构造仍沿原currentPage。Bad：把Recovering清None止动画、用未来目标数字填画面、为去点提前ACK、把缓存显示值用于业务。

### 6. Tests Required
page-control-only覆盖缓存合法ready/basic/EndScreen/换场重置、显示与控制隔离、旧ACK与EndShow语义；真实离屏覆盖四surface三倍率、左右方向同角标/箭头不变/数字本体不遮/partial=full/清除、9999与999槽包络，control4显示3的双乱序快照及Ready4同帧去点。旧Recovering0/20ms复现改成不再Status/不动画；真实ReadFailed/Conflict状态过渡保留，数值采样启停BGRA等价。

### 7. Wrong vs Correct
Wrong：直接覆写控制currentPage为旧3，或把正常恢复进度当文字Status。
Correct：保留control4+Pending，视觉override3+Page角标；只有实际ready发布更新数字，故障控制与纯显示分离。

当前Page角标已由旧三点更新为持续等待满500ms后出现的环形指示器；左右方向共用原角落、数字/控制/ACK语义不变，旧三点计数仅历史样本。实际视觉/调度契约见rendering-and-ui.md“Page右上角延迟环形指示器”。

## Scenario: 翻页控件闲置淡化与“联动”设置页（2026-11-02）

### 1. Scope / Trigger
修改四个PPT翻页控件透明度、外部翻页识别、`PPTHelper.IdleFadeSeconds`或设置“联动”页时适用。

### 2. Signatures
- `config.PlugIn.PPTHelper.IdleFadeSeconds: IdtAtomic<int>=10`，NoUpload；仅接受JSON整数0(关闭)/5/10/15/30，其他类型/数值/超宽整数读盘回退10，界面与实际时长一致。
- `PptState.idleFadeSeconds`由`Ppt::PublishSnapshot`写入，参与`ArePptStatesEquivalent`；设置变更调用`Ppt::NotifyConfigurationChanged(ConfigGroup::IdleFade)`仅重发快照。
- `PageControl.cppm`：`ResolvePptIdleFade`、`IsPptExternalPageTurn`、`PptIdleFadeOpacity=0.4`、`PptControlNavigationGrace=3s`。
- 设置：原“联动”页（`PageId::Linkage=17`）已撤销并重定向到窗口与显示器·放映场景，控件设置在该页、插件介绍与总开关回到插件页（见 settings-navigation.md）；`NavigationState::middleBounds`长度必须等于`NavigationMiddleItemCount`（static_assert）。

### 3. Contracts
- Scene透明度目标=可见?(淡化?0.4:1):0，只在`ConfigureSurface`渲染线程设置；显隐沿用工作区过渡，淡出0.5s、恢复0.15s。淡化不改变命中。
- 每个控件独立：每次进入“可见且PptCompact”（含白板→PPT时底部控件不经隐藏的模式切换）即重置为不透明并计时；真实鼠标悬停(非touch/非指针合成)与接受的按下视为占用；Leave/Up/Cancel/CaptureChanged重新计时。`InvokeDirection`与控件HWND上的WM_MOUSEWHEEL登记控件翻页并重新计时；`MarkIdleActivity`无条件请求一帧，避免与渲染线程淡化决策竞态。
- 外部翻页=同场次页码变化且距控件翻页超过宽限；递增全局序号，所有未占用控件立即淡化，交互消费序号后恢复。新场次重置全部计时。白板模式复用的底部控件不淡化。
- 输入worker/发布线程只写原子信号；截止时间经`idleDeadlines`在`PageControlInputTick`唤醒渲染，生命周期结束清为max。

### 4. Tests Required
`python Tests/run.py --all`的`TestPptIdleFadePolicy`；侧栏条目数变化须同步`setting_design_tests`中的中段高度与按下标点击的行。

### 5. Wrong vs Correct
Wrong：在LL键盘钩子识别PgDn等键触发淡化，或在显隐分支外直接`SetOpacity(1)`覆盖淡化。
Correct：由页码外部变化统一覆盖翻页笔/键盘/滚轮，透明度只经`opacityTarget`单点决策。

## Scenario: 翻页控件进入/退出淡变期间冻结内容（2026-11-02）

### 1. Scope / Trigger
修改 `ConfigureSurface` 内容重建条件、`BuildPageContent` 的白板 switching 映射，或宿主白板工作区交接的页状态发布时适用。

### 2. Contracts
- 控件进入隐藏（`desiredMode==Hidden` 且已配置）后不再按新发布重建内容，保留离场前的文字、启用状态与 switching 外观；被跳过的修订不写入 `observedRevision`，重新可见时按最新发布重建。
- 白板 `switching` 仅在稳定白板内（`!::WhiteboardSwitching()`）映射为“加载中/请稍候”和禁用外观；工作区进入/退出期间宿主置 switching 只锁输入（`WhiteboardWorkspaceSwitching`/输入快照），不改变可见内容。
- 根因：宿主在交接时依次发布 `PublishExpandedLayoutTarget`、`PublishPageState(...,true)`、`PublishPageState(...,false)`；PPT 结束同时发布 page=-1。旧逻辑在淡入/淡出途中逐次重建内容，文字在页码/加载中间切换、按钮在启用/禁用间往返，表现为文字闪烁与背景渐变来回。

### 3. Tests Required
`app/bar-eraser-offscreen`（PageControl `RunOffscreenTests`）的分步工作区场景：白板进入/退出、PPT 开始/结束四段整体透明度单调，且淡出期间 `configuredContent` 文字/switching 与正文尺寸不变。

### 4. Wrong vs Correct
Wrong：隐藏后仍对每次发布 `ConfigurePagination`，或把交接期 switching 直接当作页面加载状态。
Correct：淡出冻结最后可见内容；交接期 switching 只作输入门禁。

## 界面尺寸模式（小尺寸）

- 小尺寸（`SizeMode=1`）翻页：PPT 控件 160×42.5（竖向转置），白板控件 155/192.5×42.5；页码封顶 999，不显示状态词；根外框按 lround 取整；拖动直移要求已提交像素的档位一致且布局已落定。详见 native-desktop/rendering-and-ui.md「UI3 界面尺寸模式」。

## Scenario: 长按按压令牌、单个待发槽与墨迹门（2026-12-17）

### 1. Scope / Trigger

- PageControl 长按重复翻页改走 `IPptCOMNavigation`，托管侧合同见 [com-contract.md](com-contract.md) 同日条目。native 负责三件事：按压身份、业务队列的节奏、长按期间的墨迹与页码显示。来源任务 `12-16-ppt-longpress-owner-yield`。

### 2. Signatures

- PageControl `PptCallbacks`：
  - `repeatPage(bool next, uint64 pressId, const PptSessionToken&, uint64 inputWorkspaceEpoch)`
  - `endContinuousPress(uint64 pressId)`
  - 由 `UI::Ppt::BusinessCallbacks` 接到 `IdtPlug-in.cpp` 的 `QueuePptRepeat` / `RetireContinuousPress`。
- `IdtPlug-in.cpp`：`QueuePptRepeat`、`RetireContinuousPress`、`QueueContinuousEnd`（轻量 `EndContinuous` 命令）、`DispatchPptRepeat`（每次调用前 QueryInterface）、`CompletePptPageCommand`。
- `Business` 纯值 helper：
  - `PptRepeatSlot<Request>`（`Submit` / `Take`）、`MatchesPptRepeatPress`、`MatchesPptRepeatContext`（`PptSessionToken.h`）；
  - `ShouldReadContinuousPptPage`、`MatchesContinuousPptInkSession`、`ShouldOpenContinuousPptInkGate`（`PptSession.h`）。

### 3. Contracts

- **按压令牌**：`pressId` 单调递增，第一个被派发的重复请求进入连续模式。重复请求的方向在入队时就固定为 Next 或 Previous，**绝不变成 EndShow**。
- **统一结束**：松手、失败、换场、EndShow / ViewShow 都走 `RetireContinuousPress(pressId)`。它只对当前按压生效，负责清空待发槽，并入队 `EndContinuous`（不占翻页槽，也不占退出确认门）。进入连续模式后，任何失败都结束本次按压，不再退回旧路径。
- **派发前复核**：每次调用 PptCOM 之前（包括 Begin 返回之后），都要复核按压、会话令牌、工作区代次、服务代次和停止状态。
- **单个待发槽**：
  - 只对已进入连续模式（Begin 返回 1）的重复请求生效。
  - 有页命令未完成时，请求停入槽中；同一按压、同一方向的新请求覆盖旧值。记 `native-defer`，结果为 `parked` 或 `overwritten`。
  - 页命令完成时，`CompletePptPageCommand` 在“连续按压锁 → 业务队列锁”内原子取出槽中请求，复核后补发，并保持 outstanding；复核不过就清掉 outstanding。
  - 结束按压时清槽，记 `native-discard`，原因为 `defer-cancelled`、`defer-stale` 或 `defer-shutdown`。
  - `navigationEpoch` 在真正入队时才分配；前台上下文沿用这条请求自己捕获的值。
  - 单击、尚未进入连续模式的按压、旧 DLL 仍是“忙时丢弃”。
- **锁序**：`pptContinuousMutex` → `pptUiBusinessMutex` → `pptSessionMutex` / `workspaceHandoffMutex`（后两者是叶子锁）。持 `pptUiBusinessMutex` 时不得再取 `pptContinuousMutex`，锁内也不写日志。
- **长按数字**（2026-12-20）：同场连续翻页的 BasicControl 短暂出现 -1/-1 且未确认结束时，PagePresentationState::NumericPageOverride 仅用 StablePageNumbers 补显示。12/100 → 待定 → 13/100 应显示 12/100 → 12/100 → 13/100。首次无缓存、换场、确认结束均不借用旧数字。-1/N 立即显示 -/N，无总数的结束页清除先前数字。禁止把缓存写回控制页、结束标志、墨迹目标或 ACK。用 bar/page-control 的 TestContinuousNumericDisplay 覆盖。
- **读页节奏**：事件不可信时，native 用 `ShouldReadContinuousPptPage` 决定是否给 `readPage`（距上次准许读页至少 300 ms）。事件可信时，托管侧忽略这个标志。
- **墨迹门**（用户裁定）：
  - 进入连续模式就关闭书写。`pptContinuousInkGate` 按 localSession、服务代次、放映代次和绑定匹配，不比较 HWND。
  - 显示照常跟随翻页：Draw3 切到每一页，并显示该页已有的墨迹。
  - 门关闭期间，页码标签走 `PageStateMode::BasicControl`，不用 `Pending`（`Pending` 会一直显示“等待”）。
  - 状态 JSON 的 `continuousSettledPressId >= pressId` 之后才重开，即松手后页面重新确认完成，才恢复书写。
  - `AcknowledgePptPageUi` 只读原子 `pptContinuousInkSession`，不取 `pptContinuousMutex`。

### 4. Validation & Error Matrix

| 条件 | 结果 |
| --- | --- |
| Begin 返回 -2 | 本拍不翻页，下一次重复时重试 |
| Begin 返回其他非 1 的值 | 标记为 legacy，本次按压走旧路径 |
| 已进入连续模式后，Navigate 返回值不是 1，或抛出 COM 异常 | 结束本次按压 |
| 补发时会话、工作区或按压已失效 | 丢弃槽中请求（`defer-stale`），清掉 outstanding |
| 松手时槽中有请求 | 丢弃（`defer-cancelled`）；已经出队的请求由 `DispatchPptRepeat` 的 `readPress` 在调用 COM 前拦截 |
| 关闭 | 清槽（`defer-shutdown`） |

- 已知残留：原生最后一次复核到托管准入之间约 0.1 ms（实测 p90），这期间松手，这一步仍会执行。这一步在松手前已经发出，复审后决定不加取消通道。

### 5. Good / Base / Bad Cases

- Good：动画页上 `Next` 需要 40–80 ms 时，两次原生调用之间的空隙 p50 从 15–19 ms 降到 0.2–6 ms，每步 p50 从 42–53 ms 降到 36–41 ms。
- Base：普通页每步 33 ms（键盘重复节奏），不会触发待发槽。
- Bad：
  - 在 `pptUiBusinessMutex` 内取 `pptContinuousMutex`：与 `QueueContinuousEnd` 的取锁顺序相反，会死锁。
  - 完成时先无锁清 outstanding，再另取锁补发：单击可能在中间插入，造成两个页命令同时在途。

### 6. Tests Required

- `ppt/session`：
  - `PptRepeatSlot` 的准入、覆盖、按 `pressId` 取消，以及会话或工作区失效；
  - `ShouldReadContinuousPptPage` 的 300 ms 边界；
  - 墨迹门匹配不含 HWND；
  - 状态 JSON 7 / 8 个字段。
- `bar/page-control`：单击松手不发 End；第一个被派发的重复请求开始连续按压；过期 `pressId` 不能结束新按压，End 只发一次；结束页上的重复请求不派发 EndShow。
- `app/bar-state-mode`：PPT 焦点业务派发（`RunPptFocusProductionTest` 直接弹出 `pptUiBusinessCommands`）。
- 实机：动画页按住；停顿中松手不多翻；结束屏、末页、第一页回退、白板切换。

### 7. Wrong vs Correct

#### Wrong

```cpp
// 完成时无锁清 outstanding，再另取锁补发：单击可插到中间，两个页命令同时在途。
pptUiPageCommandOutstanding = false;
if (auto pending = TakePendingRepeat()) Requeue(std::move(*pending));
```

#### Correct

```cpp
lock_guard pressLock(pptContinuousMutex);
lock_guard queueLock(pptUiBusinessMutex);
if (auto pending = pptRepeatSlot.Take(); pending && StillValid(*pending))
	EnqueuePptRepeat(std::move(*pending));      // outstanding 保持为 true
else pptUiPageCommandOutstanding = false;
```

## 结束页控制与普通画布准备（2026-12-20）

- 适用范围为已核实的同一放映。分页单击和滚轮通过 Previous/Next 共用在途防重，主栏确认才走 EndSlideShowIfSession。单击回调传递按下时的令牌和工作区代次，经 NavigateIfSession 复核。首次进入放映等待画布时 PptNavigationWorkspaceEpoch 允许手动尝试，白板交接及长按仍使用原限制。实际 Inactive 或可信窗口结束才触发退出收尾。
- State=5 缺总数仍可发布 Active/EndScreen，描述符无可写拓扑。PptState.endScreen 只用于图标及抑制重复前进。上一帧稳定数字、旧恢复目标及未知页占位均不能授权退出或书写。
- Draw3 Recovering/None 且无消费者致命故障时，PptRecovery::State.ordinaryPreparation 为真。保留等待提示与墨迹回执检查，允许按两个方向。Retrying 及真实故障沿用原保护。窗口辅助信息忙碌允许已验证场次的对象控制，不授予窗口焦点或墨迹权限。断连须失效。
- 验证普通 7/7、隐藏末页 5/7、无总数 Done、RPC 异常和同场回退。旧图标点击只能发 Next，禁止按缓存数字调用 Exit。离屏检查准备期及就绪后的双向命中、499/500 ms 的提示范围和故障锁定。生产队列检查回退在途时前进不会旁路入队。
