## 结论

**需再修改。** r2 还不能作为 E0 的录制契约。`iter` 和真实空闲等待会让同一输入经过不同的处理顺序，部分回执收不到，G0 也缺少真实 Host 场景所需的接线。以下结论基于 `ed2c8292` 的源码静态核对。全程只读，未运行构建或窗口自检。

下文 `DC`、`CI`、`WC`、`HO`、`TP`、`HR` 分别指 `Draw3.DrawingController.cpp`、`Draw3.ContactInput.cpp`、`Draw3.WindowControl.cpp`、`Draw3.Host.cpp`、`Draw3.TransparentPresentation.cpp`、`Draw3.HapticRequest.h`。`r2` 指 [e0-scenario-reachability.md](/D:/Project/Inkeys/Repo/Inkeys/.trellis/tasks/12-10-haptic-e-arbiter-refactor/research/e0-scenario-reachability.md)。

## 仍未闭合的阻塞

1. **`iter` 可以安全停线程，但不能和真实等待互换。** 将停点放在 `DC:32857–32859` 的左花括号后、`Fatal::Beat` 前，源码在这里没有持有跨轮 DC 锁。J1 的范围操作在窗口线程完成，ControlWake 和 Down 在生产者侧发布，均无需等待绘制线程消费。夹具仍须保证 WndProc 与生产者只发通知，录制器等待时释放自己的锁，并在 Host 停止或 join 前打开所有屏障。真实 `WaitDequeue` 唤醒后会在回到 `iter` **之前**执行 `processCommandAndReconcile`。从 `iter` 注入同一笔 Down，在静止、无 Pan 的路径上，可以先经过一段触觉服务，之后才出队。用 S2 即可区分这两种顺序。`S19` 的无唤醒发布在无限等待中则根本不会推进。**修正**：每步指定唯一注入停点。把真实等待用例单独列出，并明确每步从哪个事件开始记账、回执所在段是否计入 K，以及段外的 Begin、End、Stop 如何归属。`r2:44–61、74–76、120、142`，`DC:32856–32859、33566–33582、33832–33938、34574–34602`，`CI:914–920、1411–1426`，`WC:1925–1929、3758–3768`。

2. **回执还不能支撑逐步调度。** `canvas-hit` 在 Begin 之前，实际建笔在 `DC:27136`，两者需要不同回执。Claimed 的 Move/Up 走路由器 `Drain/Deliver/Recycle`，隔离后的 Up 由协调器收尾，都等不到画布 `consumeLatestSnapshot`。`Publish*` 返回 `bool`，r2 也没有定义夹具如何取得要比较的快照序号。Click 没有 `seq` 字段，丢弃诊断只给最后一个 pointer ID 和原因，同笔多凭据无法据此认领回执。WndProc 返回只能确认消息处理完成，某些消息不会产生新的唤醒。G2 重开且无活动接触时，seal 还会在现拟标记之前提前返回。**修正**：登记 `tcid/cid/generation` 和夹具输入身份，分别记录入队结果、路由完成、建笔、路由交付/取消、画布消费、隔离释放和退休。成功取出的 Click 用测试侧凭据身份关联，混合丢弃只断言聚合值。把 `控制已生效`、`seal 实际执行` 和 `触觉段结束` 分开，用逐轮放行推进到这些回执，避免先等只能由被停线程产生的事件。`r2:48–56、101`，`DC:27136–27138、27348–27367、27742–27750、27885–27941`，`Draw3.Environments.cppm:770–806、838–875`，`CI:667–739、914–926、1021–1029`，`HR:29–35、259–264、334–350`。

3. **G0 尚未覆盖文档承诺，部分许可也过宽。** `DC:24048/27890` 已列入，连同 `33851/33919/33931` 覆盖 DC 内 Click 有效性时钟。实际 `Host::PublishHapticClick` 仍读 `HO:5743`，真实浮条和翻页激活也各读实时时钟。若这些场景要做确定性期限断言，需逐点批准同一测试时钟。若保留实时时钟，只适合做路径验收。还缺 `HO:2002` 的保存屏障、Host 给内部 WC 安装 Pointer 替身的入口、M1 发布及非画布回执、Attach 后复核前的显式屏障，以及活动帧节拍和橡皮/续接等待标记。`DrawingPointerApi()` 是无实例的自由函数，仅改函数开头无法按实例选表，应列明实例分派和各调用点。**修正**：同步更新 `design.md:28–32、94、124–126`。G0 按函数、原语句、允许形态和参数逐点列出。保留原短路条件和调用次数，标记复用已有值，禁止额外读取会变化的状态。等待型钩子与只记账的标记分开许可。`r2:83–94、101–105、222–238`，`HO:1836–1845、2002、4390–4406、5740–5748`，`WC:214–260、1397、1441、1627、1701、3218、3651`，`DC:36768–36787、36928–36939`，`Draw3.ShapeEditorLayer.inl:298–305`，`Draw3.WhiteboardControlsHost.cpp:66–73`。

4. **G0-5 的统一条件式不能复现四个失败点。** 四处都可以录 DC 对结果的消费，但只有下表所列范围有现成入口。**修正**：逐点规定注入值和截止位置。要验证下一轮恢复时，在真实失败路径内注入并保留该路径的副作用。白板另用 `DC:33096–33102` 的现有钩子，删掉 `33255` 的通用替换许可。那里只造 `false` 无法设置 `RecreateWithoutRedirectionStyle`，可能走致命退出。`r2:208、232`，`DC:33255–33301`，`TP:3999–4013`。

   | 位置 | 现有失败入口与修正 |
   | --- | --- |
   | 合成变化 `DC:33419–33428` | `false`。`TP:4738–4750` 在 Win7 DWM 更新失败后调用内部 `SetFailure(fallbackResult)`，此前还刷新合成状态。外部可调用 `MarkRuntimeFailure(hr)` 复用恢复标记，但不能替代整个刷新过程。边界测试应先发真实合成变化请求，并在该轮 `continue` 截止。 |
   | `PrepareManualCanvas` `DC:33487–33491` | `false`。`TP:3356–3369、3382–3395` 已有 `MarkRuntimeFailure(capacity/hr)`。纹理创建失败还会清理 `cleanCanvas`，DComp 分支则直接成功。选定具体的非 DComp 失败点，或只断言 DC 消费 `false`。 |
   | 帧延迟 `DC:33505–33529` | 需要 `FrameLatencyWaitState::Tripped`。真入口是内部 `TripFrameLatency()`，会修改 gate 并排恢复。没有等价的公开入口，单填 `Tripped` 或单调 `MarkRuntimeFailure` 都无法复现熔断状态。`TP:2660–2673、4696–4727`。 |
   | ULW `DC:33535–33551` | 需要 `UlwFrameReport.failed=true`。真入口在 `ServiceFrameStart` 后同步 fuse，再调用内部 `SetFailure(E_FAIL)`。`MarkRuntimeFailure(E_FAIL)` 只复用恢复标记，不能复现待提交槽或 fuse 的变化。验证真实失败需在 ULW 内部注入，并证明待服务槽或累计脏区存在。`TP:4758–4775、4954–4957`。 |

## 重要

- **W9/W10 仍缺真实取消来源的基线。** S21 的直接撤销能固定 Take 前、复核前和发送后的交错。白板翻页的真实路由 Up 会激活、清掉 `press` 并回收路由 owner，之后 `CancelClaimed` 找不到该已激活凭据。测试应分别录制白板已认领且尚未激活的事务取消，以及仍持有已完成凭据的独立 Bar 窗口收到真实取消或普通 Leave。后者需要在 Bar 侧提供输入接线，仅替换 WC 的 Pointer 查询无法建立 Bar 凭据。`r2:37、145–147、180`，`Draw3.Environments.cppm:794–817、838–875`，`Draw3.WhiteboardControlsHost.cpp:222–244`，`Bar.Haptics.Pointer.cpp:37–79`。
- **W1/W4/W5/W6/W7 还有提纲，缺可冻结的步骤。** W1 分开录纯 Leave 时 Click 保留、B2/B5/B9 截断、到期后有范围但未恢复。W4 须统一设计中对 `awaitingReconnect` 的处理。W5 明确同笔/异笔和首项失败后第二项的完整命令。W6 给 `downAt`、`activatedAt` 独立取值，分别测 `250/251ms` 和 `5000/5001ms`，并指定到期前由哪个事件替换绑定。W7 固定控件提交代际、悬停样本与 Claimed 的先后。§5.1 的“未列出的行同 r1”应换成明确的输入、回执、K 和预期，尤其是 S5/S9/S10/S12/S22a/S23/S24/S27–S29/S37。`r2:115、173–180`，`DC:26301–26312、33842–33935`，`HR:37–42、306–350`，`design.md:57、76、152–157`。

## 可降级为代码审查的项

- **真实 GPU 故障和恢复副作用。** X6/X7 可保留确定性的 DC 返回边界轨迹。真实熔断、ULW 尾帧失败及 X5 的真实 resize 失败，在没有精确失败注入入口时降级为代码审查。普通设备恢复成功另录。同理，N5/W1-a 的模型 Reset 失败须先给出可复现的坏参数或现成钩子，否则审查该出口。`r2:173、190–191、208`，`DC:23815–23841、26991–26996、33486–33551`，`TP:4696–4727、4758–4775`。
- **依赖线程碰运气或墙钟窗口的精确轨迹。** B14 目前没有已证明的生产输入组合，可保留 N4 的 B10 实测并单独审查 B14。S18c 与续接等待要把候选建立、有效的 QPC 和等待分支做成握手；若只靠测试线程抢在真实 80ms 内发布，降级为分支断言或代码审查。X8 要证明真正的无限等待时，应在 CI 最后一次复查后的等待点取证，DC 的调用前标记只能证明即将调用。`r2:140、176、189、209`，`DC:27649–27679、33876–33902、34596–34599、34717–34730`，`CI:1411–1426`。

## 逐行问题

| 行 | 问题与修正 |
| --- | --- |
| **S2/S3/S6/S7a–b** | S2 只在指定的出队顺序下有表中两段。S3 的 Up 在触觉段之后消费，应固定活动笔前置并明确同轮 `B13 → End → B3`。S6 的 B15 在 Up 后的下一段。S7a/b 也需要第二段才能取到 Reset 产生的 Leave。逐行写明停点和各段断言。`DC:33846–33913、34597–34602、34641–34645`，`HR:80–85、146–155`。 |
| **S14、X1/X2** | 本次泵返回 `false` 会执行 seal 后继续；跳过来自返回 `true` 的那轮。先在泵内发布并确认一次 `true → skip:pump`，再推进时钟，让下一轮返回 `false`，分别记录 seal 和 expired。`DC:33047–33065`。 |
| **S16/S38/N1** | 现有 Host 隐藏接触入口固定产生 `RtsCapabilities`，M7 要求 `PointerCursor`，所以复用该入口建形可以，复用它点击拿不到凭据。给 B-W 指定真实 Pointer 路径并令 `contactId == pointerId`，或给 Host 夹具接入带可信来源的 J2。S38 若复用现有 Host 浮条脚本，应归 B-H。N1 分别断言旧凭据和下一次 M7 的结果，避免用后者代替前者。`HO:5419–5453`，`DC:27885–27893`，`HR:226–255`，`Draw3.HiddenWindowTest.cpp:8808–8826`。 |
| **S17** | 独立 `ClickSent` 没有建立画布范围，Down 会 `Begin → await_range → B2 Detach`。先 `Hover`，再发送 Click，随后用同 cursor 在空白处 Down，断言实际建笔与 `B9/B11/B12/B13`。`HR:86–102`，`DC:26294–26302、33859–33898、33927–33934`。 |
| **S22c / B-H 启动失败与异常** | 复用空 HWND 的启动失败会在创建绘制线程前返回，录不到 `Initialize/Shutdown`。另选通过 HWND 校验且已 Initialize 之后的现有启动失败入口，并断言清理配对。异常用已有 debug fatal，预期 Host `Shutdown`，Run 正常尾部的 B21 不会执行。`Draw3.HiddenWindowTest.cpp:8269–8273`，`HO:4145–4154、4257–4264、4526–4557、5609–5613`，`DC:36958–37002`。 |
| **S27、P2、P3** | S27 的原生 Pointer 变体应归 A-P。P2 指定 `CANCELED` 的更新或终态，并固定到 `FinishPointerContact` 清范围之后再放行 DC。`WM_POINTERCAPTURECHANGED` 本身会清触觉范围，但不会从该分支发布 Pointer 接触终态。P3 的异 ID Leave 应单独指定非取消，取消检查发生在登记 ID 比对之前。`WC:1529–1546、1560–1585、3523–3559、3842–3847`。 |
| **S30b/S31c/N4** | 活动 cursor 为 7 时，异 cursor Enter 会清范围并拒绝排队，只有 B8 和 Leave，无 B9。要录 B8→B9，换为**同 cursor、新 pointer ID**且不中途 Leave。这也给 S30b 一个可达前置：等新 revision 实际绑定后再发原接触 Up，验证 End 因旧 revision 返回 false。`HR:104–135`，`DC:33846–33887`。 |
| **S33/X3/X4、S34b** | S33 要明确装上重建回调并等待目标替换回执，否则 `false` 可能直接退出或一直挂起。S34b 若用工作区切换的真实撤下，控件在撤下前已从路由器注销，会错过 `RejectWithdrawn`。应指定同目标、provider 仍注册、已提交空层且 `lastHit` 仍覆盖原坐标的窗口，断言 `hits-withdrawn`。给不出该前置时，将这条降级为路由分支测试。`DC:24067–24100、32942–32947、33000–33004、33255–33288`，`Draw3.WhiteboardControlsHost.cpp:178、709–725`，`Draw3.Environments.cppm:1022–1027`。 |

另需修正 `r2:3` 的工作树说明。核对时 `Inkeys/` 已有三份源码文件相对 `ed2c8292` 的差异，本审查使用的是提交中的源码。