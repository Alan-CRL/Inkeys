## 结论

**需修改后录制。** 在 `refactoring/draw` 的 `ed2c8292` 上静态核对后，Tier A 可以覆盖真实 `DrawingController::Run` 和大部分 RTS 模式下的窗口触觉入口。当前表中，`Settle` 会漏掉已经发生的消费，也可能在本步尚未被消费时返回。另有数行指定的注入无法进入目标分支。按现表冻结轨迹，会把夹具调度差异和错误的预期一起固化。

本次只读，未修改文件，未运行构建、隐藏窗口自检或实机测试。下文 `DC`、`WC`、`CI`、`HR`、`HO`、`TP` 分别指 `Draw3.DrawingController.cpp`、`Draw3.WindowControl.cpp`、`Draw3.ContactInput.cpp`、`Draw3.HapticRequest.h`、`Draw3.Host.cpp`、`Draw3.TransparentPresentation.cpp`。场景表末节只列需要修正的行。

## 阻塞

1. **§7.3：`Settle` 既可能超时，也可能提前返回。** `PublishDown` 可以在返回前就被出队，`SendMessageW` 返回前也可能已完成触觉段并进入无限等待，要求 `D.seq > e1` 或 `I.seq > e1` 会漏掉唯一回执。反过来，`34574` 紧接着还有二次出队和 `commandBoundaryPending` 检查，在那里标记 `idle_wait` 只能证明到达等待前的检查点。`HasPendingWork()` 含近似队列大小，也不包含尚待消费的笔划快照、Click 邮箱或 Pointer 邮箱。普通画布 Move/Up 走快照消费，未必有专属出队事件。逐步等待超时也无法打断一个卡住的同步 `SendMessageW`。  
   **修正**：注入前登记步骤身份和期望回执。Down 用带代际的路由完成，Move/Up 用实际消费的快照序号或路由终态，设置用应用回执，Pointer/Click 用对应邮箱操作。再按场景等待指定轮的 `section_end`、明确的跳过点、真正等待入口或退出回执。普通空闲等待复用 `34596–34599` 的前后钩子，`34574` 单独作为 Z3 的交错点。暂停点放在锁外，窗口线程保持消息泵，发送和握手均有超时，失败时先放行屏障再退出。时钟推进且禁止唤醒的步骤单独定义，无需等待新轮次。`CI:914–920、975–1018、1411–1436`，`DC:34574–34599、34641–34645、36893–36946`

2. **§7.3：合并连续相同行会丢掉回归证据。** S2 同一段内 B12 和 B13 就能产生两条相同的 `Tick Ink`。合并后，删掉其中一次或多调用一次都能通过。若保留每轮的 `TakeLeave -> 0`、`Take -> none`、`click Take -> none`，这些行又会隔开跨帧的 Tick/Reset，合并仍无法稳定帧数。同波形 Tick 在真实后端通常返回成功且不重发，失败后重试则可能真的发送。  
   **修正**：保存完整原始有序日志，带轮次、调用点和请求身份。在握手指定的轮次内逐条比较并保留计数。对等待期间未固定数量的活动帧，逐轮断言 B13 的调用次数与波形、M15 的调用条件，以及无额外 Attach/Stop/Detach/Click。空 Take 可以从展示中省略，消费点与次数仍须可断言。`DC:33846–33924`，`Draw3.HapticFeedback.cpp:520–542`

3. **§7.1–2：Tier A 的覆盖边界成立，§1.3 的排除理由不足以满足 r2。** 对已绑定 HWND，测试窗口直转 `HandleExternalMessage` 可走真实 WndProc 分支。合成 `WM_SHOWWINDOW(TRUE)` 足以设置触觉可见位，但呈现器仍从 `IsWindowVisible` 判断帧延迟超时能否计入，Host 也对真实 `WM_WINDOWPOSCHANGED` 有额外处理。J2 从协调器开始，覆盖不了 RTS 发布前的笔反馈和光标状态。J4 从不调用 `saveOldScene`/`redraw`，覆盖不了保存过程中发布。裸 DC 的退出也观察不到 Host 的启动失败、异常清理和 `Shutdown`。Pointer 接触还独有范围清除、取样失败和按钮身份匹配。  
   **修正**：常规 RTS 场景保留现有转发方式。Pointer 详情替身限定到夹具窗口或实例，同时提供小组 Pointer 专项所需的 `POINTER_PEN_INFO`。复用现有 Host 自检路径，补正常退出、启动失败、Run 异常、真实环境泵保存期间发布，以及真实白板翻页的激活和取消。Host 生命周期记录应保留 `Initialize`/`Shutdown` 语义。`WC:1100–1106、1542–1545、3551–3559、3842–3855、3922–3941`，`TP:2581–2588`，`HO:1836–1845、2002、4257–4264、4394–4398、4526–4557、5676–5700`，`Draw3.RealtimeStylus.cpp:1378–1403`，`design.md:124–126`

4. **§7.6：G0 既漏许可，也放得过宽。** 四处时钟替换漏了 M7 生成凭据的 `downAt` 和形状浮条的 `activatedAt`。S16 会把实时时戳与手动 `now` 混用，触发 `clock_order` 或过期。构造期 recorder 接线、锁外的 WndProc/邮箱事件、Host 生命周期接线和真实保存屏障也未列入。另一方面，任意 `HAPTIC_TRACE(...)` 参数和 `Inject ? failure : X` 可以执行额外求值或跳过必要状态写入。例如真实 ULW 失败会设置 presenter 的恢复状态，单造 `report.failed` 会改变下一轮路径。  
   **修正**：更新 `design.md:94、124–126` 与场景表的共同门禁。按**文件、函数、调用点、参数**枚举允许的改动，校验剥离接缝后原表达式、短路、日志条件和调用顺序等价。给参与 Click 有效性的时间同一个非零测试时钟。`upAt` 当前不参与 `Current`，若纳入诊断轨迹也应统一或省略数值。故障尽量走现有失败入口并校验关联状态。若某行只模拟返回边界，明确其覆盖止于 DC 消费该结果。`DC:24044–24049、27885–27890、33419–33551`，`Draw3.DrawingController.cppm:200–208、229–234`，`Draw3.ShapeEditorLayer.inl:298–305`，`Draw3.Environments.cppm:845–855`，`HR:37–42、265–276`，`TP:4758–4774`

## 重要

1. **§7.5：W1–W10 的改动前基线还不齐。**
   - **W1/W2**：拆开 Click 播放后的未匹配 Begin（B2）、匹配且实际建笔（W2）、Begin 后被抑制或建笔失败。把 B5 seal、B9 新范围和到期后有效范围恢复分别断言。画布绑定失效与 Click 自身失效要分开验证。B16 已清 `hapticCanvasBound`，所以单独 Leave 或关闭画布门禁通常不会经 B8 截断当时的 Click。`DC:26301–26312、26855–26876、27776–27782、33849–33865、33924–33935`
   - **W3/W4**：分别录制泵保存、挂起与恢复、各实际跳过点，以及触觉段之后才发布、随后进入等待的窗口。等待至少覆盖普通空闲、Laser Hold、活动帧节拍和橡皮/续接等待。W4 分开录普通书写、不合格但仍在 `active` 的 Laser、Up 已发布未消费、续接候选、Pan、隔离。现有 W4 文字对 `awaitingReconnect` 的门禁存在冲突，需先确定 E2a 期望，E0 均按 `!active.empty()` 录。`DC:32967–33089、33919–33935、34530–34599、34641–34669、36768–36946`，`design.md:57、76、134–135、155`
   - **W5/W6**：补激活顺序与槽序相反、并列时间、同笔和异笔在后续轮次到达，以及首个 Attach/Send 失败后已有第二项待发。到期用延迟消费拉开 `activatedAt` 与 Send 时点，断言 250ms/5000ms 的包含边界，并覆盖到期前绑定已被替换。`HR:37–42、319–349`，`DC:33849–33856、33919–33935`
   - **W7/W8**：补同一笔从画布移到控件再返回、静止时控件提交或撤下、悬停于控件时换工具和重开绘制震动、可信来源/绑定换代，以及 Enter 和 Claimed Down 同轮。S5/S10 目前均在画布空白，S16/S38 是同一个桌面浮条场景。`WC:2636–2650、3729–3745`，`DC:27885–27911、33859–33910`，`Draw3.Environments.cppm:972–1053`，`design.md:139–142、157`
   - **W9/W10**：按实际生产取消链分别录制事务派生取消、独立 Hard 取消、普通 Leave 保留凭据，以及 Attach 后复核前和 Send 后的撤销。直接翻 `valid` 可以固定交错，无法证明取消来源。G3 继续按**场景、命令位置、触发条件**放行。`Draw3.Environments.cppm:838–875`，`Inkeys/Inkeys/UI/Bar/Bar.Haptics.Pointer.cpp:33–80`，`DC:33930–33935`，`design.md:146–159`

2. **还有触觉相关的生产路径缺行。** 补以下场景，并在比较器中保留对应的生产调用点。
   - **Claimed 后的原生 Pointer Up**：在已经建立凭据的 Down 与 RTS Up 之间，分别发在范围内、出范围、Cancelled 的 Pointer Up。范围内 Up 保留已有按钮条目，但不会新增条目；出范围或取消会删除。分别断言已有凭据和下次 Down 能否生成凭据。`WC:3191–3196、3643–3649、3706–3716、3758–3768`，`DC:27885–27911`
   - **Pointer 模式取消和 Leave**：建立真实由 `HandlePointerContact` 发布的接触，覆盖取消终态与登记 ID 不匹配的 Leave。取消会先在窗口路径清范围，DC 的 End 可能因此返回 false，不能套用 S29 的 RTS `Stop → Detach`。另补 RTS 模式 `details.cancelled` 分支与换绑/解绑。`WC:1000–1001、1052–1053、1529–1545、3551–3559、3748–3751`，`HR:80–85、104–114`
   - **按钮关后重开**：覆盖已排队与已发送两种旧凭据、快速关开、新 run 首次 Click，以及按钮开关不影响现有画布绑定。另测绘制开关变化不截断独立 Click。`HR:282–305、354–359`，`DC:33842–33856`，`HO:5732–5737`
   - **B8/B9 与 B10**：已绑定时换到新范围，可以先因 revision 不同 B8 Detach，再因不复用 B9 Detach。B10 可借 `Take` 后、candidate 的 revision 复查前的锁外屏障，插入真实 WndProc Reset，使同一请求可复用却不再有效。另补加载拒绝、调试探针和 Begin 后无笔划的出口。`DC:33836–33882、27866–27874、27922–27926、26304–26312、26991–26996`

## 建议

- **给录制后端明确两层观测范围。** DC 命令日志要保存每次调用。若同时断言实际发送结果，复用真实后端和已有 fake controller，或至少让替身模拟同波形成功短路、Stop 后重发、Attach 失败缓存及 Detach 清缓存。把测试断言写成“命令次数”和“实际发送次数”，两者分别核对。`Draw3.HapticFeedback.cpp:451–498、520–554`
- **把注入和预期写成可执行步骤。** 公共前置固定 QPC、坐标转换、Pointer flags、来源代际和等待点。J1 用一致的 `wParam`、真实格式的 `lParam` 和替身详情。给 `Click 已发送`、`Up 已消费`、`接触已退休` 分开命名，防止引用 S15 全段时把已经过期的 Click 当作正在播放。M16 的 `ClickTakeDiagnostics` 只保留丢弃总数与最后一个原因，多项混合丢弃测试应明确断言该语义。`WC:3191–3195、3640–3648、3691`，`HR:259–264、334–349`

## 待核项逐条结论

| 项目 | 结论、证据与修正 |
| --- | --- |
| **S7e 重开后的隔离** | **可达。** 关闸 seal 先结束 runtime，退休时 `DiscardUntilTerminal` 才把物理上仍按下的接触转为 `Quarantined`。重开只改准入 revision，真实 Up/Cancel 才减隔离计数。等 `retireEndedContacts` 完成并断言隔离为真后再开闸，保持原笔按下，发 Click 验证 M16 gate，最后发 Up 验证门禁解除。过早重开还可能因 `active` 非空再走一次 B5。`DC:27742–27782、32786–32800、35936`，`CI:667–735、1174–1198、1223–1233、1317–1320` |
| **S7f 桌面 Touch Pan** | **不可达。** `MoveModePansCanvas` 只对白板 Selection 返回 true。桌面绘制模式 Touch 会建笔，桌面 Selection 会丢弃到终态。改到已进入白板工作区的夹具，先开 Selection，再注入真实 Touch 并断言 `TouchPanHeld`/`HasContacts`。分开记录切 Selection 时已有预设的 Detach 和持有 Pan 时的 Click 拒绝。仅传白板 `EnvironmentTarget` 不会改变 Run 初始化的 Desktop 工作区。`Draw3.Bridge.h:279–283`，`DC:4960–4969、5717–5746、26366–26376、28044–28103、32024–32036`，`Draw3.Environments.cppm:636–643` |
| **S16 浮条激活** | **普通按钮在匹配的 Up 激活。** `Deliver` 在真实路由事件外建立激活作用域，按钮跟踪器在 Up 命中原按键时通知。选已提交的具体普通按钮并验证动作一次，避免用只会拖动的本体、手柄或弹层外部。修正 `downAt`、激活和 Publish 时钟后才可断言 M1 入队。`Draw3.ShapeEditorLayer.inl:92–109、129–145、298–305`，`Inkeys/Inkeys/UI/Bar/Bar.ShapeEditor.cpp:2918–2942`，`Inkeys/Inkeys/UI/UI3/UI3.Interaction.cppm:188–205` |
| **S18c `awaitingReconnect`** | **普通 Pen 加总开关不可达。** 合格身份是 Touch 或倒转且实际工具为 Eraser 的 Pen，还要启用对应设备位，且模型更新成功、有滤速和足够的尾部方向。用有连续位移、单调 QPC 的 Touch 或笔尾，等候选建立后发布 Click，保证指定触觉段仍处在 80ms QPC 续接窗口。手动 Click 时钟不会冻结这个窗口。`Draw3.InkPrediction.cpp:384–405、912–919`，`Draw3.InkPrediction.cppm:91`，`DC:25547–25551、27441–27445、27466–27476、27649–27679、34717–34730` |
| **S25b 倒转字段** | **可达。** 注入 `ContactSnapshot::isInvertedCursor = true`，RTS 从 `bIsInvertedCursor` 填充此字段，DC 在 Down 锁存到 `runtime.invertedCursor`。保持匹配范围，并让 Pointer 的 `eraserHint` 为 false，即可观察悬停 Chisel 转为笔划 Ink。B12 与 B13 都可调用 `Tick Ink`。若还要验证实际切为橡皮，另开启笔尾橡皮设置。`Draw3.RealtimeStylus.cpp:1378–1380`，`DC:26429–26441、26921–26924、8087–8094、33867–33898` |
| **S31 Move 更新身份** | **该注入无法命中 B14。** DC 会更新整个 `lastInputSnapshot`，但协调器读取快照时始终从 `downSnapshot_` 取 `source`，Move 的 Conflict 进不了 runtime。改成负向场景，断言原身份和 Tick 保留。另用不可信 Down 验证 B2，或活动笔期间异 cursor 的 Pointer start 验证范围换代后 B8。B14 若需要单独覆盖，应给出可复现的生产前置，或明确作为合成分支测试。`CI:327–382、972–974`，`DC:27354–27367、26294–26303、33849–33856、33890–33902`，`HR:116–125` |
| **S32 掌触打断** | **可达。** 默认掌触关闭，且默认并行写入模式的邻近打断只遍历 Touch。设置 `enabled=true`、`parallelWriting=false`，保持匹配笔物理按下，注入识别窗内达到阈值的 `CanvasPixels` Touch 面积。B20 先 `End → Stop`；仍按下的旧笔退休后进入隔离，下一段还会 B8 `Detach`、M15 `Reset`。两段都要录。`Draw3.PalmEraser.h:11–17`，`Draw3.PalmEraser.cpp:135–175`，`DC:4666–4676、26064–26092、34683–34711、32786–32800、33837–33856、33913` |
| **Tier A-W 隐藏白板重建** | **源码上可达，条件是隐藏 HWND 已成功建立 Opaque DComp 会话。** 创建时使用 `WS_EX_NOREDIRECTIONBITMAP`，断言 `WhiteboardRoute::Composition`，只触发 `injectWhiteboardFailure` 并唤醒。默认 `E_FAIL` 在健康设备上进入重建路由，该判断没有 `IsWindowVisible` 守卫。`loseDevice` 会走 device-lost 恢复路径，不能用两钩叠加保证目标分支。S33 还必须有已建笔划或关闭准入，否则 `force=true` 仍会在 `27749` 提前返回。X3 要实际完成目标切换或退出，保持旧 target 时会一直挂起。优先复用真实重建回调与目标替换。现有白板路由自检调用了 `Show`，隐藏 DComp 初始化仍需夹具实跑确认。`TP:3918–3931、3999–4013、4057–4090`，`DC:27742–27750、33067–33102、33255–33288`，`Draw3.WhiteboardWindowTests.inl:584–615、633–641` |

## 场景表逐行问题

以下使用待核项中已给出的修正，另列影响脚本或轨迹的差异。

| 场景 | 问题、证据与修正 |
| --- | --- |
| **S1、S2、S27、C6** | S1 的可信 `A` 在 Enter 前发布，RTS 模式下 WndProc 还可写一条沿用身份的样本。给 E2b 比较使用的可信空中样本应在 Enter 后明确发布并确认。S2/S27 可达，但 B12 和 B13 必须分开记。C6 从无范围的 Base Down 只会 Begin `await_range` → B2 Detach，下一轮没有可取范围；若要验证下一轮 Take/Tick，先 Enter 并确认真正进入 `WaitDequeue`。`WC:2636–2650、3729–3745`，`HR:86–102`，`DC:26301、33859–33898、34595–34602` |
| **S3、S4、S6、S29、C1、C2** | Up/Cancel 消费在触觉段之后，同轮仍可能先有 B13 Tick。连笔必须等上一笔退休再复用接触号。S6 是“笔中换工具，Up 后因工具差异重设”，C2 所需“Up 后才换工具”还缺独立输入。S29 命令 `Stop → Detach` 正确，下一段还有取消产生的 `TakeLeave -> 1`。`DC:27415–27437、33890–33910、34641–34645、35936`，`HR:104–114、146–155` |
| **S7a/b/d/e/f、S18d** | 按表的完整邮箱轨迹，S7a/b 还需记录 Reset 产生的后续 `TakeLeave`，S7d 的 seal Reset 在该段前时应同段取到 Leave。S7e/f 按待核结论修改。S18d 分别在闸已重开且仅隔离、以及已建立白板 Pan 且无活动笔划时发布，断言具体门禁状态，单凭 `click gate` 无法区分。`HR:80–85、146–155`，`DC:27776–27782、33582、33837–33854、33913–33926` |
| **S8、S11、S13、S21b、S22a** | 这些行都依赖 Click 尚有效，而完整 S15 已到期并解绑。抽出 `Click 已发送` 前缀，在随后的指定轮执行动作。S8 还应断言 Selection 刚打开时 Click 仍保留，随后 Enter 被 Take 才由 B9 截断。`DC:33849–33865、33927–33935`，`HR:37–42` |
| **S14、C9、X1、X2** | J4 的六次真实时间等待与注入无握手，Click、Advance 或 Enter 可能落在泵结束后。以泵内已进入的屏障固定发布，显式推进时钟，再允许泵退出。X2 的 `Pump(0)` 必须保持 `environmentPending=true` 到回调实际返回 false，并安排尚未被 seal 消费的准入 revision。另增实际保存期间发布。`DC:24021–24024、32967–32972、33047–33065`，`HO:1836–1845、2002` |
| **S15、S19、S20、X8** | S15 的时钟推进与后续 wake 应按一个调度步骤定义，或分别使用带唤醒与无唤醒两类断言。S19 的 C1 每次发布都会唤醒，须在首个 Take 前挡住绘制线程，或拆成两次 Publish 后一次 wake。S20 要把首次 Take 固定在 `+240ms`，否则 C1 已可能在 `t` 发送。X8 删去固定睡 500ms，先确认无限 `WaitDequeue` 入口，推进手动钟且验证等待未退出，再显式唤醒取证。`DC:33919–33935、34585–34599`，`CI:1411–1426、1439–1442` |
| **S16、S17、S38** | S16 按待核结论修正。S17 的“空白处”不保证是合格画布书写，某些浮条按钮会打开拦截外部点击的弹层，形状焦点也有自己的 Down 行为。选定可退出编辑的按钮并等提交完成，或用独立 C1 Click 建立 W2 前置。明确切到 Pen、断言 Canvas 路由和实际建笔，再核对 B9/B11/B12/B13。若 S16 要覆盖白板翻页，应走真实白板 provider；桌面浮条留给 S38。`Inkeys/Inkeys/UI/Bar/Bar.ShapeEditor.cpp:957–965、2813–2817`，`Draw3.HiddenWindowTest.cpp:9054–9069`，`Draw3.WhiteboardControlsHost.cpp:226–229`，`DC:27885–27941、33859–33898` |
| **S18b、S18c、Z1** | 普通 Up 在帧后半段转为 `ended` 并在同帧退休，中间没有触觉段，Z1 所写的 Take 不可达。把 S18b 改为在本轮触觉段前发布 Up 和 Click，验证 **Up 已发布、尚未消费** 时 `click Take → gate`。`ended` 未退休若另有可达生产路径需独立证明。S18c 用真实续接候选覆盖下一轮。`DC:33832–33938、34641–34669、35502、35936` |
| **S21a** | 先撤销再 Publish 会直接被 Publish 拒绝，`Take` 不会产出 `drop cancelled`。先在 Take 前屏障内 Publish 成功，再 Revoke 后放行，另保留一个 Publish 时已撤销的拒绝断言。`HR:306–329、334–350` |
| **S22b/c** | S22b 以线程返回和 B21 为退出回执。S22c 需在 join 后重置协调器并建立新 backend/窗口状态，或直接走 Host 重启；仅重建 DC 和 `mb.Start()` 不能把同一仍置 `ExitRequested` 的窗口恢复到 Base。`WC:2182–2186`，`CI:1510–1554`，`DC:33939–33943、37002`，`HO:4257–4264` |
| **S25b、S26、S28、S30、S31、S32** | S25b/S31/S32 按待核结论修改。S26 第二个 Begin 的 `multiple_pens`、B2 Detach 和门禁 Reset 可达，同时要记录 `ClearRange` 导致的 Leave，验证两笔均被建成 runtime。S28 命令可达，脚本要固定 Down 先完成 B2，再发同 cursor 的 Pointer Down。S30 在 S26 后确实可让旧 runtime 的 End 返回 false；若要证明旧终态保护**已绑定的新范围**，还需安排新范围实际建立后再交付旧代终态。`HR:86–135`，`DC:26297–26302、27430–27435、33837–33913` |
| **S33、X3、X4、X5** | S33/X3/X4 按 Tier A-W 条件修改。X5 的普通设备恢复成功后继续本轮，失败可能直接 `break`。`33486` 的 `skip:recovery` 应通过真实 resize 失败等使该处 `graphicsRecoveryPending_` 为真。将“恢复成功，同轮服务”和“resize 失败，本轮跳过”各录一条。`DC:23815–23841、33255–33332、33383–33391、33431–33491` |
| **S34a/b/c、C4** | S34a 用 `SetAdmissionBlocked` 可以投到 DC 拒绝，若换成目标准入关闭，PublishDown 会直接失败。S34b 的浮条撤下不触发 `RejectWithdrawn`，该方法默认 false；应换用真实白板控件撤下窗口，并重新建立预设前置，或单独制造路由取消/预约拒绝并标出路径。S34c 的 Selection Pen 会隔离至终态，C4 应另录无触点、无隔离的 Selection，证明 Click 仍可播放。`CI:860–889`，`DC:27852–27874、27915–27921、33926`，`Draw3.Environments.cppm:720、1022–1050`，`Draw3.WhiteboardControlsHost.cpp:178` |
| **S35、S36、S40、C8** | S35 拆成 Laser 接触中和 Up 后已退休，前者 `Take → gate` 才覆盖 W4 的不合格笔划；范围早已被门禁清除时，Pen Down 还会 B2 Detach。S36 的关闭构造按录制层只记 `SetEnabled 0`，后续 Click 完整顺序是 B16 `Detach → Attach(false) → Detach`，不会调用 `PlayDiscrete`。C8 两个失败例也都先有 B16，需加入第二条待发 Click 才能验证失败后尝试下一项。S40 补到期或下次画布 Down 的接续步骤。`DC:23326、26301、26923–26924、33849–33935`，`Draw3.HapticFeedback.cpp:890–895` |
| **S39、Z2** | seal 后 B5 已清 `hapticUiSource`，同一个 Click 后续不会再由 B8 截断。已播放的 Click 也无法同时证明泵里仍有旧凭据待发。拆成三个独立交错：发送后 seal、实际取消使待发或已发凭据失效、泵或保存期间发布 pending Click。保留组合场景时，只断言组合真正可观察到的事件。`DC:27776–27782、33047–33065、33849–33856、33919–33935` |
| **X6、X7、Z3** | X6 合成失败须先有真实 CompositionChanged request，X7 帧延迟须进入帧准备守卫，ULW 须有真正待服务的尾帧或累计脏区。故障夹具应提供对应恢复状态和一次触发后的回执。Z3 放在 `34574` 之后、二次出队之前，可以验证该窗口，但可能被二次 `TryDequeue` 直接消费；再补二次复查之后、`WaitDequeue` 之前，以及 ACK 前后发布的变体。`DC:33419–33428、33494–33551、34574–34599、27837–27843`，`TP:4758–4774`，`CI:1411–1426、1504–1508` |