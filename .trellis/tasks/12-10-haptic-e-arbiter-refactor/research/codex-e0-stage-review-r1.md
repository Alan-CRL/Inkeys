## 结论

**E0 需修改，暂不能冻结并进入 E1。** 逐 hunk 核对后，`trace_ == nullptr` 时，当前 diff 保留了生产路径的触觉命令、邮箱操作、短路和等待顺序。阻塞项在验收链：G0 能放过未获批准的生产改动，夹具把“即将等待”当成“线程已经停住”，部分基线也缺少 E1 搬运所需的邮箱结果和分支证据。

本次全程只读。已从原始日志核实 `InkeysRepo.sln` 的 `Debug | ARM64` 构建退出码为 0，78 条录制输出与仓库中的 78 份基线逐行匹配，5 轮比较及仓库目录复核均为 78 PASS、0 FAIL，headless 退出码为 0、0 FAIL。原始执行记录还确实输出了 `G0 PASS`。这些结果没有重新运行。10 个变更的 `.cpp`、`.cppm`、`.h`、`.inl` 均逐字节确认是 **UTF-8 BOM + CRLF**，`git diff --check` 通过。 [构建日志](C:/Users/alan-/AppData/Local/Temp/inkeys-codex/build-e0h.log:568) · [录制日志](C:/Users/alan-/AppData/Local/Temp/inkeys-codex/trace-all4.log:2378) · [第 5 轮比较](C:/Users/alan-/AppData/Local/Temp/inkeys-codex/trace-cmp5.log:787) · [仓库基线复核](C:/Users/alan-/AppData/Local/Temp/inkeys-codex/trace-repo.log:787) · [headless 日志](C:/Users/alan-/AppData/Local/Temp/inkeys-codex/headless-e0.log:915)

下文 `DC` 指 `Draw3.DrawingController.cpp`，`夹具` 指 `Draw3.HapticTraceTests.inl`，基线行号对应 `InkeysHeadlessTests/data/haptic-trace/` 下的文件。

## 阻塞

1. **等待协议允许测试线程在绘制线程仍执行时开始结算。** `IdleWait(0)` 在选择 `WaitForWake` 或 `WaitDequeue` 之前，`IdleWait(2)` 在可能立即返回的定时等待之前，`IdleWait(4)` 在 `WaitForEraserIdle` arm、复查快照和检查退出之前。三者都立即发布 `Waiting`。真实等待返回后也没有成对标记。具体交错是 `Settle` 首次看见 `Waiting` 后释放锁，绘制线程返回并通过 `processCommandAndReconcile`，此时 `Settle` 再取锁，可能把已生成的行算入旧步骤，或看到 `Running` 后直接返回成功。`GrantUntilBarrier` 也会因先看到一次未命中屏障的 `Waiting` 而停止，哪怕该等待立即返回并能在下一轮命中。`GrantUntilWaiting` 和 X8 的 300 ms 检查只确认 Recorder 状态，无法证明进入了无限 `WaitDequeue`。**修复**：区分等待前屏障、实际等待分支、等待返回和 `Park`，用同一停点代次结算。普通无限等待在 `WaitDequeue` 最后一次出队及代次复查之后握手。活动帧与橡皮等待使用各自的配对回执。每个普通步骤结束都确认下一次 `Park`，并按事件序号断言整个中性唤醒区间。`DC:8045–8075、34613–34646、36984–36989`，`Draw3.ContactInput.cpp:1411–1426、1572–1589`，[夹具](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticTraceTests.inl:339)。

2. **G0 目前无法作为白名单门禁。** `Park();.*` 会接受同一行追加的 `window_.RequestExit();`，宏定义的正则会接受把 null 守卫删掉或在宏中加副作用，`mark_ok` 只扫描调用形态，允许在标记参数中赋值或递增。标记、Site、构造接线的位置和次数也没有逐点绑定。`check_additions_only` 允许在 `QueryPointerDetails` 开头直接插入 `return {};`，后端模块校验允许额外插入成员或语句。脚本只扫描指定文件，因此 `Host` 或 `Draw3.HapticFeedback.cpp` 的生产改动可以绕过检查。`git diff` 的失败也被当作空输出。**修复**：按文件和原语句锚点精确匹配接缝、参数、数量及位置，对剥离后的生产文件逐字比较。枚举整个生产 diff，显式允许测试入口，Git 失败即报错。至少用上述反例验证门禁拒绝未批准改动。 [g0_check.py](D:/Project/Inkeys/Repo/Inkeys/.trellis/tasks/12-10-haptic-e-arbiter-refactor/scripts/g0_check.py:32)

3. **轨迹缺少部分可独立比较的结果。** M5/M18 的 `mb End` 在调用前记录，只证明尝试，S30b 中看不到 `false`，S03/S32 中也只能靠 B3/B20 反推 `true`。`click gate` 由“取出后没有观察到 B16”反推，移除一整段后端调用也会得出同样的门禁结果。空 `TakeLeave`、空画布 `Take`、空 Click `Take` 没有进入冻结计数。B6 在 Recorder 中是空函数。若 B14 被触达，还会沿用 B13 标签，M14 Reset 也没有独立标记。**修复**：记录实际 End 返回值、Click 门禁及发送结果，按段统计空取和 B6，在 B14 分支加独立标签。回执和中性区断言应消费结构化事件，文本只负责呈现。`DC:27440–27448、33860–33981、34744–34748`，[夹具](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticTraceTests.inl:96)，[契约 §2.4](D:/Project/Inkeys/Repo/Inkeys/.trellis/tasks/12-10-haptic-e-arbiter-refactor/research/e0-scenario-reachability.md:72)。

## 重要

- **生产路径逐 hunk 结论。** `HAPTIC_TRACE` 的 `do { if (trace_) … } while (false)` 保证参数只在启用时求值，现有插入点无悬空 `else`。构造先复制 observer，再给 `trace_` 赋值，再标 B1，原 `SetEnabled` 的条件及位置保留。`publishDrawThreadClick` 原有 `[this]` 足以调用 `hapticNow()`，五处时钟替换在空 sink 下均回到 `GetTickCount64()`，`Current` 的短路保留。合成和手动画布的三元式仍各调用原表达式一次，帧延迟和 ULW 的 `||` 仍判断原结果。M16 仍按原诊断开关决定是否传 `&dropped`。`Park`、所有 IdleWait 标记及 M18 新增的记录参数都受 null 守卫。`IHapticBackend` 的生产实现继续调用原方法，默认强度一致。`WindowControl` 的全局 provider 为空时，高区间 ID 仍落回原查询。`DC:105–106、23279–23332、24050–24058、26243–27906、32804–33576、33860–33981、34613–34748、36984–37053`，`Draw3.DrawingController.cppm:354–361`，`Draw3.HapticFeedback.cppm:72–110`，`Draw3.WindowControl.cpp:292–334`。
- **夹具失败路径可以挂住或误报。** 现有 `WaitFor` 谓词在 `mutex_` 下读取字段，进入等待和泵消息时会释放锁，未发现这些谓词递归加锁。屏障也释放 Recorder 锁，但绘制侧等待没有期限，`Stop` 没有统一释放屏障，忽略 `GrantOne` 的结果并无限重试等待退出。运行入口还丢弃 `scenario.run` 的布尔返回值，未知 `ONLY` ID 会零场景 PASS，录制写入失败也可以打印 RECORD。**修复**：统一退出清理，关闭所有屏障后请求退出并核验退出回执，给外层自检进程设硬超时。START、场景返回、预期异常、匹配数和写入结果都应显式失败。`夹具:199–210、317–353、683–703、1291–1300、1370–1436`。
- **setup、exit 与后端模型需要收紧判据。** setup 自由运行时丢弃所有非 B 行，所以错误的 Reset 或提前取邮箱也可消失。exit 里的 B13、Reset 和 TakeLeave 是 `RequestExit` 后最后一轮真实触觉段产生的调用，其**归属**取决于夹具的退出步骤。`Tick -> 1` 和 `Attach -> 1/0` 是录制后端的返回值。真实后端会对同波形 Tick 短路、缓存 Attach 失败并在 Detach 清缓存，夹具目前无波形状态、失败缓存或实际发送计数。**修复**：setup 按已知前置驱动至首个停点并核验事件。exit 明确只放行一轮并断言 B21 或已验证的预期异常。按契约用一个对照序列校验录制模型与真实后端的发送次数。`夹具:52–93、454–483、673–698`，`DC:33981–33987、37052–37053`，`Draw3.HapticFeedback.cpp:451–554`。

## 建议

- 把窗口线程上的同步消息发送和分支屏障写入同一份契约。现有 Pointer 发送释放 `pointerTable.mutex` 后才进 WndProc，可保留。全局 provider 的函数和 context 分开加载，卸载或换装如果和查询并发，会读到旧函数配新 context 或空 context。当前单夹具顺序使用没有观察到这个交错。扩展 Host 场景前，使用带生命周期的单一注册对象，或把接口固定为窗口线程安装、卸载，并用作用域清理覆盖异常。`夹具:519–527、739–756、1375–1433`，`Draw3.WindowControl.cpp:292–305、942–948`。
- 让步骤文件记录实际停点、回执和 K，并明确“段内”或“第几段之后”。目前例如 S02 中的 `s1 route` 发生在第一段结束以后，单看文本容易被理解为段内事件。同步修正 §9.7 的文件名和 §9.9 的覆盖数量。`夹具:355–375、454–461`，[可达性表](D:/Project/Inkeys/Repo/Inkeys/.trellis/tasks/12-10-haptic-e-arbiter-refactor/research/e0-scenario-reachability.md:323)。

## 基线逐个核对结果（有问题的行）

18 个指定文件均逐行对照了触发脚本和源码。各文件共有的 B1、Enter 绑定、Click 命令和退出行按上面的归属及后端模型解释。下表列出每个场景的关键序列和需要修正的证据。

| 基线 | 核对结果 |
|---|---|
| `S02.txt:10–22` | 第一段结束后才路由 Down、Begin 并建笔。第二段消费同范围请求，复用绑定，依次调用 B12、B13。第三段再 B13。总计 3 段符合回执之后 K=2，修正第 11–13 行的段外标识。`DC:27146、33888–33934、34562–34624` |
| `S03.txt:19–28` | `B13 → consume Up → End → B3 → retire` 顺序正确。第 22 行仅记尝试，补 End 返回 `1`。2 段包含退休之后一段。`DC:27357–27448、33860–33981、32804–32807` |
| `S07d.txt:10–23` | 准入 revision 变化先触发 seal、Reset、B5。随后门禁段取 Leave 并再次 Reset。第 18、21 行是关闸期间继续调用 Reset，空范围时不会继续换代。保留次数。`DC:27755–27797、33864–33886、33950–33951`，`Draw3.HapticRequest.h:80–85` |
| `S08.txt:10–29` | B16 清画布绑定，切 Selection 时仍持独立 Click。门禁 Reset 产生 Leave，下一次 Enter 的新请求使 B9 截断后端绑定，随后因门禁不 Attach。`rev=3` 和 Selection 步的第 2 段可由前置 Enter、Reset 和桥接唤醒顺序推出。`DC:33864–33922、33950–33978`，`Draw3.HapticRequest.h:130–155` |
| `S13.txt:4–19` | 播放后关闸执行 B5 并清 UI 凭据，随后只有门禁 Reset 和 B21。该序列成立。`DC:27755–27797、33950–33978` |
| `S14.txt:4–7` | `skip pump → drop expired` 真实发生于 Run。问题是夹具第 1075 行在泵首次返回 `true` **之前**已推进 300 ms。它无法区分“跳过时仍有效”与“跳过前已经过期”，会漏掉 W3 要捕捉的服务机会。先确认 `skip pump`，再于下一固定停点推进时间，并断言发布成功及准确的丢弃原因。`DC:33065–33084`，`夹具:1065–1079` |
| `S17.txt:16–30` | Hover 先建范围，Click 清 DC 绑定，Down 匹配原范围并实际建笔，随后 B9/B11/B12/B13 恢复书写。第 17–19 行同 S02 应标为段外。`DC:26305–26310、27146、33888–33934、33966–33978` |
| `S18b.txt:19–30` | 的确先 Tick 和取 Click，再消费已经发布的 Up，之后 End、Stop、退休。第 22 行的门禁目前靠缺少 B16 推断，第 24 行缺 End 返回值。补直接回执。`DC:33957–33978、34652–34717` |
| `S26.txt:19–36` | 第二笔的 `multiple_pens` 清范围并 B2，仍建立笔划。第 25 行来自 Begin 清范围，第 27 行来自接着的 Reset 清 `contactValid_`，两次 Leave 都可解释。保留，勿合并。`DC:26305–26310、33864–33886、33950–33951`，`Draw3.HapticRequest.h:80–102、146–155` |
| `S28.txt:4–23` | 无范围 Down 返回 `await_range` 并 B2，随后伪造 Pointer 详情经 WndProc 产生 `inContact` 请求，B9/B11/B12/B13 成立。第 11 行 `hint=2` 是字段编码。该场景证明 RTS 先到及窗口范围登记，Pointer 后端接触发布另需 P1。`Draw3.HapticRequest.h:86–102、116–136`，`Draw3.WindowControl.cpp:3733、3800–3810` |
| `S30b.txt:19–38` | p2 已换代并绑定，旧接触 Up 时 `contactRangeRevision_ != range_.revision`，End 返回 false，故无 B3。第 33 行没记 `-> 0`。显式记录返回值，并在 Up 后断言 p2 仍有绑定。`Draw3.HapticRequest.h:104–114、130–135`，`DC:27440–27448` |
| `S31c.txt:19–33` | 新 pointer、同 cursor、不中途 Leave，所以 B8 由 revision 不符触发，随后 B9、Attach p2 和两次 Tick。符合 §9.6。`DC:33863–33934`，`Draw3.HapticRequest.h:116–136` |
| `S32.txt:21–36` | 掌触收尾使 M18 后执行 B20，退休后隔离使下一段 B8/Reset，再下一段取 Leave。`100×100 DIP` 标尺和 `220×220` 接触面积是可接受的夹具前置。第 25 行补 `End -> 1`，并用掌触激活及指定笔退休作回执，取代只等 3 个段。`DC:34717–34754、33863–33886`，`夹具:1264–1289` |
| `N4.txt:10–20` | M13 取走可复用请求后，WndProc 的 Leave 改变 revision，候选复查失败，B10 成立。第 18 行是退出时第一轮取走尚未消费的 Leave。单独给 Leave 一步再退出，可把两个证据各自固定。`DC:33874–33916`，`夹具:1302–1312` |
| `W5b.txt:4–13` | B17 的首项失败来自替身，DC 随后 B19，再按槽序取第二项并播放。序列有效。补首项 **Send** 失败且第二项已排队的独立变体，`C08b` 只有一项。`DC:33954–33978`，`夹具:1020–1021、1161–1170` |
| `X6a.txt:4–10` | `WM_DWMCOMPOSITIONCHANGED` 设置真实请求，注入后确实走 `skip composition`。第 6–9 行发生在跳过后的下一轮，且 `RefreshAfterCompositionChanged` 被短路，属于无真实失败副作用的夹具后续。按契约在第 5 行所在轮的 `continue` 截止，另设独立的下一轮步骤。X6b 同理。`Draw3.WindowControl.cpp:3939–3943`，`DC:33443–33449`，`夹具:1022–1042` |
| `X7b.txt:19–26` | `UlwDirtyRect` 模式成立，第 20 行验证 DC 的失败分支。这里允许 `BeginUlwFrame` 成功甚至提交后再注入 `failed` 判断。第 21 行只说明夹具下一轮重新服务，不能证明真实 ULW 失败后的恢复。单独冻结失败轮，并按 §5.5 断言待服务尾帧或脏区前置。`DC:33560–33577`，`Draw3.TransparentPresentation.cpp:4758–4775`，`夹具:605–609、1053–1059` |
| `Z3a.txt:15–21` | 源码中的屏障确实位于 CaptureWakeGeneration 后、二次出队前。第 17–20 行证明 Click 最终播放，文本没有证明是二次出队处理了该次 wake。第 15 行还隐藏了到达屏障前的段数。补带身份的出队、ACK 和停点回执，断言过渡段无意外触觉事件。`DC:27853–27859、34618–34624`，`夹具:1243–1257` |

## 覆盖缺口

| 范围 | 裁定与修复 |
|---|---|
| **E1 前必须补齐** | §9.9 声称覆盖六处跳过，78 份文件实际只有 **5 种** `skip`，缺 `suspended`、`rebuild`、`recovery`。补 S33/X3/X4 的强制 seal、挂起和目标替换回执，以及 N6/X5 的成功恢复同轮服务。真实 resize 失败可按 §9.5 降级，但要经审查或经批准的边界测试明确覆盖 `DC:33508–33509`。同时补 C6 真实空闲中到达 Down、Z3c 的 ACK 前后变体、X8 真等待握手、S35b 的完整 `Laser Up → retire → Click → Pen Down`，以及 N5 的加载和调试拒绝、S34c 的 Selection 最终回执。`S35b` 当前注册的是 Laser 版 `S2`，只有 Enter 和 Down。`DC:27882–27890、27929–27942、33086–33121、33308、33508–33509`，`夹具:1133–1142、1315–1333`。 |
| **Tier A 表内的部分覆盖** | S01 缺 Enter 后的可信空中样本。S18c 和 `ended` 未退休的窗口缺独立凭据，续接的 80 ms 路径可按 §9.5 降级，但应记录证据。W1-a 缺 Begin 后被 Pan 抑制，模型 Reset 失败已允许降级。W5-a 缺后续轮次的异笔和首项 Send 失败，W6-a 缺到期前换绑及待发 Click 的 250/251 ms 边界，N2 缺 RTS `details.cancelled` 与窗口换绑/解绑，N3 缺快速关开和保留画布绑定，W9/W10 缺 Attach 后、`Current` 复核前的撤销。W3-b 还缺 Laser Hold、活动帧节拍及橡皮/续接等待。对 E1，凡用于证明本次搬运的分支、门禁或复查顺序，都须录制或逐项写明获准的静态降级。其余新增行为矩阵在 **E2a 开工前**用 E1 代码补原行为。 [可达性表 §5.2–5.5](D:/Project/Inkeys/Repo/Inkeys/.trellis/tasks/12-10-haptic-e-arbiter-refactor/research/e0-scenario-reachability.md:169) · [登记表](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticTraceTests.inl:1315) |
| **§9.9 分阶段录制** | **有条件接受。** S16、S38、N1、W7-a 的真实控件及可信悬停组合，可在 E2b 前用 E2a 代码录制。W9-a 的真实事务取消、Hard 取消和普通 Leave 保留可在 E3 前用 E2b 代码录制。P1–P4、S27 原生变体均缺，当前 provider 只有详情查询，缺 `DrawingPointerApi` 表和设备替身。P4 可随 E2b，P1–P3 和 S27 涉及真实 Down/终态及先清范围的顺序，要么在 E0 录制，要么在 E1 前逐点审查其与已录调用路径的对应，并最迟在 E2a 前补上。B-W 不能整组延到 E2b/E3：S7f 的 Pan 门禁与 W3-a 的真实保存期间发布是 E2a 行为，需在 E2a 前取基线。S33/X3/X4 的 DC 跳过证据属于 E0。S34b 可按 §9.5 用分支审查降级。后补的基线只能证明相邻阶段的差异。 [§9.9](D:/Project/Inkeys/Repo/Inkeys/.trellis/tasks/12-10-haptic-e-arbiter-refactor/research/e0-scenario-reachability.md:335) · [design.md 等待与门禁契约](D:/Project/Inkeys/Repo/Inkeys/.trellis/tasks/12-10-haptic-e-arbiter-refactor/design.md:50) |
| **§9.9 B-H 降级** | **接受 Host 生命周期降级。** 源码保留 `Start → Initialize` 和 Run 后 `drawing.reset → mailbox Stop → Shutdown`，Host 文件没有 diff。S22b 的 B21 已在普通场景退出中观察到，S22c 的真实重启和启动失败可走静态审查。X9 原始日志确认触发了指定调试异常，其基线也无 B21。冻结前仍应让夹具自己断言指定异常及退出原因。此降级只覆盖 Host 接线和清理。真实浮条和白板翻页的 M1/M7–M9 仍需要对应阶段的路径用例。`Draw3.Host.cpp:4257–4264、4526–4557、5732–5748`，`夹具:663–666、1291–1300`，[X9 原始日志](C:/Users/alan-/AppData/Local/Temp/inkeys-codex/trace-repo.log:783)。 |