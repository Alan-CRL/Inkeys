> 来源：Codex `gpt-6.2-sol` High 只读审查原文（report-round3.md）。处置见 `../handoff.md` §8。

## 1. 结论

**现稿暂不建议启动 S1。** S1 的旧窗口行为可以独立实施，但父 PRD 要求整包审阅通过后再开工。当前 S2 仍有两处 P0：确认可能永远等不到退出条件，提交阶段也可能在窗口事务完成前开放新输入。  
S1 将独立白板、Shell 全屏标记和 Freeze 删除留给 S4，分工符合 D5、D8。D15、D17 的新行为由 S2–S5 承接。S1 需要提前明确 S4 调用根置顶时使用的环境身份和事务 ID。  
已从本地 Git refs 核对 `refactoring/draw` 指向 `8bb70ad2`，并检查工作区规划、需求原文和下列源码。全程只读，未修改文件，未运行构建、自检或实机测试。

## 2. 上轮清单逐项状态

下文 `S1`–`S6` 指 `.trellis/tasks/12-02-step3-s1-*` 至 `12-02-step3-s6-*` 对应目录。`DC`、`TP` 分别指 `Draw3.DrawingController.cpp`、`Draw3.TransparentPresentation.cpp`。

| 第二轮「建议开工前必须处理」 | 第三轮状态 |
|---|---|
| 1. 统一 S2／S4 交接、后端回执、超时回滚、输入与 Settings 提交点 | **部分解决**（已统一 T0–T5、隐藏准备和分后端回执。仍缺可耗尽的确认预算、T5 成功屏障及失败回滚）。S2 `design.md` §2.2–2.4，S4 `design.md` §3。 |
| 2. 有序路由、短点按、拥塞、捕获丢失及注销终态 | **部分解决**（已改用有序事件，写明短点按和注销确认。有限邮箱仍无认领限额与终态槽分配规则，超时强制回收也缺迟到事件隔离）。S3 `design.md` §5.1，S5 `design.md` §3、§5。 |
| 3. 手动单次提交、命中发布、现代 HWND 回退与验收 | **部分解决**（两条时间线和两缓冲回退已落文。仍缺部分 ULW 成功后的安全命中、滚动底图维护及 HWND 回执，waitable 选路与 D17 冲突）。S3 `design.md` §2.3、§3.3、§6，S4 `design.md` §2.1、§6。 |
| 4. 物理缩容、边界断言、旧正文、锚点与跨任务诊断 | **部分解决**（逐槽压实失败后有 LRU 出口，正负边界断言已同步。持续输入可重新填满待释放页，诊断关联字段也未贯通）。S6 `design.md` §2、§4–5 和 PRD AC2／AC4，父 PRD 跨任务验收，S1／S2／S5 诊断章节。 |

| 第二轮「新问题与代码锚点抽查」 | 第三轮状态 |
|---|---|
| 两套交接顺序 | **部分解决**（统一为隐藏准备、显示、确认、退旧，T0 也关闭旧准入。T5 双线程先后关系及失败时的恢复步骤仍缺）。S2 §2.2，S4 §3.1–3.4、PRD R2。 |
| 通用帧回执覆盖不了各后端 | **部分解决**（DComp、HWND、Win7 Aero／Basic、ULW 已区分。返回桌面选择态时的辅助 ULW、`OCCLUDED` 分类和确认截止仍缺）。S2 §2.3、PRD R2／AC2。 |
| 新路由正文仍采用丢终态的通道 | **已解决**。S3 §5.1、S5 §5 及两份 `implement.md` §5 已明确独立于 `TryReadObservedContact`。邮箱容量是剩余执行缺口。 |
| 手动提交、50 ms 保底、命中发布未接通 | **部分解决**（已写单次提交、提交后保底及按损伤发布。仍缺可执行的工作时限、ULW 部分成功期间的命中规则，以及 DComp 失败批次的完整恢复）。S3 §2.3、§3.3、§6.3。 |
| 现代 HWND 回退仍可能按 Win7 单缓冲实现 | **部分解决**（两缓冲 `FLIP_SEQUENTIAL` 已明确，滚动验收已按平台拆开。当前滚动回执无法直接复用到 HWND，`cleanCanvas` 的滚动更新也未定义）。S3 §3.3，S4 §2.1、PRD AC4。 |
| 白板样式及光标指令误导实施 | **部分解决**（`SetCursor(nullptr)` 与 `TRUE` 已写清，系统菜单有实机测试入口。无标题栏时的 `Alt+Space` 实现仍缺，捕获期间也不能只靠 `WM_SETCURSOR` 切换抓手）。S4 §1.1–1.3、§6，S5 PRD R3。 |
| 缩容无法达到目标 | **部分解决**（单张超预算页已有逐条淘汰出口，改档与边界用例已补。缺待回收页停止接收新条目、借用解除和单步上界）。S6 §2、§4–5，`implement.md` §2、§4。 |
| 旧正文仍指向错误实现 | **部分解决**（S2 视图绑定、PPT 单页冷读和 `desktop-live`，S4 under pass，S5 场景快照，以及父 PRD 的 D8／D13／D16 正文均已同步。S5 PRD Goal 仍把形状编辑归入控件层，R3 仍无条件隐藏系统光标）。S5 PRD 第 5、39 行与 `design.md` §4–5。 |
| 锚点、启动权重与验收口径 | **部分解决**（上轮点名的 Host、两池、under pass、setter、几何锚点均已校正，S4 已把权重转入 `Draw3FirstFrameCommitted`。父任务 UI 调查第 261 行仍写 `canvasOrigin` 恒零，跨任务字段也缺实现落点）。S4 §4，父任务 `research/step3-whiteboard-ui-bar-current-state.md`。 |
| 上轮「抽查吻合」所列锚点 | **已解决**（复核结果一致）。另确认 `PagedInkStore.cpp:751` 为整 lane 读取，`:1703` 已有单页请求，`InkHistory.cpp:1470–1486` 分开计算可见区与驻留余量，`UI3.HostInput.cpp:428`／`:443` 确为单处理器注册／注销。 |

## 3. 新问题

1. **P0 · 同一次交接可能一直停在 T4。** S2 `design.md` §2.3。**事实** 每次 `Present1` 成功都可重置确认计时，而每次尝试可能都是 `S_OK` 加 `DwmFlush` 失败。`OCCLUDED` 又被列作“已呈现但未确认”的例子。现有 `IdtState.cpp:275–297` 只重置确有进展的类别，`DwmFlush` 是同步调用。**推断** 两边可能一直关闸，或在只有遮挡回执时误退旧。**修订** 同一帧身份的重复成功不重置未完成证据的预算。将阻塞等待与事务计时解耦。只有当前身份已有完整帧提交证据时，预算耗尽才可按 `Unconfirmed` 提交。用连续 `S_OK` 加 flush 失败、连续 `OCCLUDED`、迟到回执验收。 [IdtState.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/IdtState.cpp:275) · [DwmFlush](https://learn.microsoft.com/en-us/windows/win32/api/dwmapi/nf-dwmapi-dwmflush) · [DXGI 状态码](https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/dxgi-status)

2. **P0 · T5 没有共同提交点。** S2 §2.2，S4 §2.1、§3，S1 §1。**事实** S2 的绘制线程在 T5 开放新准入并退休旧 presenter，S4 同期才改挂 Settings、抬根和隐藏旧组。S4 的 PRD 又要求失败回原环境，运行期 HWND 重建流程则先隐藏旧窗。S1 对白板活动时的桌面根会返回 `environment-inactive`。**推断** Settings 改挂失败、重建失败或抬根读到旧环境时，旧输入和旧画面可能已不可恢复。**修订** 将 T5 拆成有回执的窗口准备和最终提交。显式传入待提交环境，保存旧 owner／显隐／全屏状态，Settings 改挂失败走回滚，保留 S1 根置顶失败仅记录的语义。新输入开放和旧资源退休放在窗口提交回执后，运行期重建复用同一协议。注入 Settings 改挂失败和新 HWND 创建失败，断言旧环境可继续输入。

3. **P1 · 交接确认缺实际输出身份，PPT 意图也可能过期。** S2 §2.2–2.3，S4 §3.2。**事实** 回执键缺主／辅输出、输出修订和视口修订，PPT 翻页或退出一律排到提交后。现有选绘确认核对具体 `outputTarget/outputRevision`，桌面选择态可以显示辅助 ULW。**推断** 返回 PPT 时可能用主窗回执退掉旧画面，或短暂提交过期页再换页。**修订** 按实际显示的输出和完整帧身份确认，纳入事务、HWND／设备代次、页与视口修订。把 PPT 最新场次／页和显示变化设为回执失效条件。覆盖返回选择态、反向交接中翻页／退出和显帧后 Resize。 [Draw3.TransparentPresentation.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.TransparentPresentation.cpp:2900) · [IdtState.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/IdtState.cpp:1070)

4. **P1 · 临时并存的生产者仍共用停产边界。** S2 §2.4、`implement.md` §2。**事实** Host 只有一个 `WindowController` 和 `RealTimeStylusInput`，`AttachExternal` 拒绝第二 HWND 并清命令队列，RTS `Shutdown` 会关闭协调器里的全部生产者接触。**推断** 按现稿先开新准入再停旧 RTS，可能扫掉新接触。**修订** 选定先证实旧生产者停产、再启新生产者的单实例顺序，或把停产和接触清理限定到各代生产者。两种实现都应保留命令队列，测试旧停产回执迟到、新附着失败后恢复旧输入，以及精确触控板重新附着。 [Draw3.WindowControl.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.WindowControl.cpp:901) · [Draw3.RealtimeStylus.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.RealtimeStylus.cpp:3064)

5. **P1 · 控件认领与导航接管缺共同仲裁。** S3 §5.1，S5 §3、§5。**事实** 两份设计都说邮箱预留终态容量，未规定容量用尽时能否认领新 Down。`DM_POINTERHITTEST` 在窗口线程直接关联触控板，RTS 下的触控板入口也在绘制线程路由前消费消息。RTS 自身还会产生鼠标 Down。**推断** 拥塞时会出现无终态的认领，另接 `WM_MOUSE*` Down 可重复投递，控件上的触控板拖动可绕过控件归属。**修订** 在认领时预留 Down／终态票据，受限时拒绝该接触直至终态。给两种触控板接管入口同一份已提交命中快照，明确每种后端的唯一鼠标按钮来源。动作绑定原始接触代次，在实际消费处复核。测满邮箱、迟到 Cancel、双来源鼠标和控件边缘触控板拖动。 [Draw3.WindowControl.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.WindowControl.cpp:3105) · [Draw3.RealtimeStylus.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.RealtimeStylus.cpp:1390)

6. **P1 · waitable 选路和调度违背 D17。** S3 §6.2，S4 §2.1，父 PRD「画面组织」。**事实** S4 给 HWND flip 回退开启 waitable 的选项，S3 又在处理输入和上层前同步等画布。现有创建逻辑只给 DComp 尝试 waitable，`FramePhaseAdjustMs` 的 DComp 分支取 `GetFrameStatistics`，Win7Dwm 分支才取 DWM 时序。**修订** 只在 DComp 画布且能力可用时开启，Win8.0 走普通链，HWND flip 只做相位对齐。等画布令牌时仍响应输入和到期上层工作。为 HWND flip／Win7 Aero 接上时钟，Basic 用帧节拍。加 waitable 未就绪而上层到期的测试，并统一父 PRD 的 Win7 交换链口径。 [Draw3.TransparentPresentation.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.TransparentPresentation.cpp:2149) · [相位源码](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.TransparentPresentation.cpp:3123) · [DXGI waitable 支持范围](https://learn.microsoft.com/windows/win32/api/dxgi/ne-dxgi-dxgi_swap_chain_flag)

7. **P1 · HWND flip 滚动缺一张正确的底图。** S3 §3.2–3.3，S4 §2.1、§2.3。**事实** `Present1` 的滚动参数复用上一张已呈现画面，应用侧的 `cleanCanvas` 不会随之平移。现有 `RecordDCompScrollReceipt` 只推进 DComp 主输出。**推断** 首轮可能因没有有效回执而一直整帧。若直接放开滚动，从未平移的 `cleanCanvas` 擦固定控件时会露出旧视口像素。**修订** 为 HWND flip 定义自己的成功回执和失效条件，先把 `cleanCanvas` 更新到新视口，再修复固定控件损伤，重建所报的每个脏区。首帧、Resize、滚动失败时整帧回退。已分配的桌面 `cleanCanvas` 也应说明首轮如何填满。用两缓冲连续滚动、控件显隐和失败重试与整帧读回对照。 [滚动回执源码](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.TransparentPresentation.cpp:1446) · [DXGI 滚动与脏区合同](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_2/ns-dxgi1_2-dxgi_present_parameters)

8. **P1 · 手动提交失败时，显示像素与命中仍可分离。** S3 §2.3、§3.3、§6.3，S5 AC5／AC6。**事实** ULW 逐矩形提交可能先把新按钮画出来，部分失败后仍保留旧命中。DComp 失败处理只重画相关层，未规定如何重置候选的偏移、显隐和树挂接。一个不可中断块也只有 EMA 和暂定 p95。**修订** 将交互块的旧／新区域合成一次 ULW 提交，或冻结受影响区域的新 Down 至整块重新提交成功。DComp 失败后重建完整候选批次，或退休失败树。为画布提交留出预算，并明确最大提交延迟和上层最长等待的验收口径。注入第二矩形失败、`Commit` 失败和超慢块。 [DirectComposition 批次合同](https://learn.microsoft.com/en-us/windows/win32/api/dcomp/nf-dcomp-idcompositiondevice-commit)

9. **P1 · Win7 白板选路基本成立，Shell 与系统光标还缺实现入口。** S4 §1、§6，S5 PRD R3。**事实** 项目基线是 Win7 SP1 + KB2670838，S4 的 HWND `SEQUENTIAL/STRETCH` 符合该平台入口。`WS_SYSMENU` 的标准可见菜单依赖 `WS_CAPTION`，而 `WM_SETCURSOR` 在鼠标捕获期间不能承担握拳切换。现有窗口控制器已有主动光标刷新。**修订** 补无边框窗口的 `Alt+Space` 菜单入口，并统一接入窗口状态机。在模式切换、鼠标捕获取得／丢失及设备来源变化时主动刷新光标，明确笔沿用系统光标的路径。测试 Win7 Aero／Basic 实际选路、静止换工具、按下立即握拳、失焦恢复。Win11 RTS 触控板和支持 DirectManipulation 的 Pointer 分别验收。 [项目 Win7 基线](/D:/Project/Inkeys/Repo/Inkeys/README.md:124) · [窗口样式](https://learn.microsoft.com/en-us/windows/win32/winmsg/window-styles) · [WM_SETCURSOR](https://learn.microsoft.com/en-us/windows/win32/menurc/wm-setcursor)

10. **P1 · S6 的缩容在持续输入时仍可能反复淘汰和补入。** S6 §2、PRD AC2，`implement.md` §2。**事实** 现有分配优先消费空闲槽。热前像一个条目可占多个槽，压实代码也显式跳过借用中的合成槽和未提交热前像。**推断** 一步淘汰释放的槽可被下一帧立即占回，且“一条／一步”无法保证耗时上限。**修订** 标记待回收页并停止向其分配，在槽借用结束的安全点推进回收。明确区分预算生效、待回收和已释放，测试持续插入热点、仅剩一张超预算页、仍有借用与再次改档。 [Draw3.InkHistoryGpu.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistoryGpu.cpp:434) · [压实安全点](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistoryGpu.cpp:2770)

11. **P2 · 部分门禁早于其依赖，诊断也少一个入口。** S1 `design.md` §4–5，S2 `implement.md` §2–4，S3 `design.md` §7，S4 `implement.md` §1–3。**事实** S2b 的 T1/T5 依赖 S2d 的新保存／卸载，S3 自检要求白板最小化释放和真实 Win7Dwm 路径，白板 HWND 到 S4 才存在，ULW 也无法验 Win7Dwm。S4a 先改单目标全屏标记，S4c 才接真实事务。父 PRD 要跨任务对时，S1 的窗口命令和 S5 日志尚缺相应身份字段。**修订** S2b 用明确的测试替身，S2d 再跑实存储门禁。S3 用测试目标验证生命周期，S4 验真实白板，最终实机单列 Win7Dwm。保留旧全屏路径到 S4c 接管。S1 的根置顶入口预留事务身份，S4 删除 Freeze 快照角色并接通调用，S2／S5 用同一条事务记录验证页、视口、目标、输出和 Down 结果可串联。

## 4. 开工前必须处理与可在实施中处理

- **开工前必须处理**：定稿交接的进展条件、回执身份和 T5 提交／回滚顺序，确定生产者停启与控件认领合同，统一 D17 的 waitable 选路，补齐 HWND 滚动、提交失败后命中恢复及 S6 缩容收敛条件。同步影响前序实现的门禁和 S1→S4 根置顶接口。
- **可在实施中处理**：按已定合同完成系统菜单与光标资源细节，实测工作单元耗时并定阈值，复核 Win7 Shell、触控板和 PresentMon 表现，确定 S6 档位数值，清理遗留调查行号。首帧、输入屏障和失败回滚应有自动化断言，Shell 实际表现仍按计划留到最终集成。