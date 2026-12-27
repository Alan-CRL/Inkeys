> 来源：Codex `gpt-6.2-sol` High 只读审查原文（report-confirm.md）。其后的规划已据此整体改写，处理结果见各子任务 design.md 与本目录 `../handoff.md`。

## 1. 结论

**建议暂缓按现稿开工。** 上轮 16 项中，6 项已解决，10 项部分解决。可见帧交接和控件输入仍有 P0 缺口。  
附录的优先声明能帮助解释冲突，但旧流程仍出现在 PRD、正文和验收清单里，实施者按任一入口执行都可能走错。  
已核对 `refactoring/draw` 的 HEAD `8bb70ad2`、工作区规划文档和下列源码锚点。全程只读，未构建、运行产品或做实机验证。

## 2. 16 项逐条状态

1. **部分解决** · S2 `design.md` §9.1、S4 §8.1 补齐四步交接、回执身份和回滚点。仍缺分后端回执、超时出口，以及旧画面保留期间的输入和状态提交规则。
2. **部分解决** · S2 §9.2 与 `implement.md` 补充清单覆盖 RTS 所属线程、停产证明、消息转发和安全失败。仍需明确主／辅助 HWND、样式回调切换，以及确认新输入已开放的时点。
3. **部分解决** · S3 §10.1、S5 §9.2 补齐有序事件、固定 Down 归属和 Cancel。S3 §6、S5 §5 仍指定旧观察通道，且新队列缺少“认领前已到达终态”和“注销前已送达 Cancel”的处理约定。
4. **已解决** · S2 §9.3 和实施补充明确绑定及坐标变换的唯一发布点和非零原点验收。S4 §2.2 落实背景归属，S5 §9.3 从同一已提交层树读取避让信息。旧取值指令见下文。
5. **已解决** · S2 §9.4 和实施补充定义 PPT 单页状态、回执核对、准入门、缓存版本及快翻用例，首次进入仍可使用 `LoadLane`。
6. **已解决** · S2 §9.5 和实施补充固定 `desktop-live`、停放槽补写、Clear 代次结算、关闭恢复时跳过登记和空尾区间撤回点。旧清单仍留有选型指令。
7. **已解决** · S3 §10.2、S4 §8.1 规定先解析透明墨迹，再把背景合到墨迹下方，并补充像素读回。S4 旧合成步骤需同步改写。
8. **部分解决** · S3 §10.3 区分独立 DComp 提交和手动路径一次提交，并补了测量项。仍缺 50 ms 保底与不可中断光栅化的协调规则，以及手动提交成功后如何发布命中。
9. **部分解决** · S3 §10.4 补齐 V1 surface 更新规则、候选／已提交版本和退休计量。仍缺 Commit 批次失败后如何清理或重建候选，以及区分批次受理、合成器处理完成和实际可见的口径。
10. **已解决** · S3 §10.5 和实施补充覆盖线程独占、缓存失效、冲突解绑、`EndDraw`、`SetTarget(nullptr)` 与两类设备恢复验证。
11. **部分解决** · S4 §8.2 独立定义白板后端、Win7 描述符和失败出口。现代 HWND 回退还缺完整交换链参数、手动合成的损伤处理和对应验收。
12. **部分解决** · S4 §3.2、§8.3 补齐 Settings 三态、确认后抬根、Shell 状态机和关闭优先级。进入、还原及 HWND 重建时的 owner 改挂和失败回滚仍需写进同一事务。窗口样式也不足以保证文中承诺的系统菜单。
13. **已解决** · S5 §9.1 和实施补充定义按环境发布状态、带身份的动作、实例邮箱、不可变 CPU 快照、注销与交错用例。旧正文仍有共享页状态和直接调用产品函数的指令。
14. **部分解决** · S3 §3、§10.6，S5 §4–5 与 `prd.md` R3 落实白板选择态光标、层顺序和常驻策略。仍缺白板手动路径在选择态、无上层脏区、最小化离场及设备重建时的 `cleanCanvas` 生命周期断言。
15. **部分解决** · S6 §7 和实施补充规定双池原子发布、分开验收预算与物理回收、保护可见矩形和区分真实内存压力。现有逐槽压实无法保证缩到新预算，旧 PRD 和清单也仍指向原实现。
16. **部分解决** · S2 §9.6、S4 §8.4–8.5 修正资源计量、Freeze 权重与快照，补了图案 GPU 读回。S3 §10.7 补了输入分类。S5 调查 §4.1、§7.2 仍误写 `canvasOrigin`，S2 §6、S5 §6 和父任务跨任务验收仍缺页／视口／目标／提交与输入事件的关联断言。

## 3. 新问题与代码锚点抽查

- **P0 · 交接事务仍有两套执行顺序。** S2 `design.md` §2.2–2.3、§7、`prd.md` R2／AC2 仍写先退休或要求隐藏测试确认上屏。S4 `design.md` §1、§3.1–3.3、§7、`prd.md` R2 仍保留确认后显示或显示前等待。S2 §9.1 又让旧窗口在共享画布已经切到新场景时继续接收输入。应统一为可回滚的事务，准备前冻结旧输入并按旧场景结算在途接触，定义两边暂时关闭准入的区间，以及提交时新输入、Settings、窗口组和资源各自的生效点。回滚要能恢复旧场景和输入，隐藏测试只验证准备。
- **P0 · 通用帧回执覆盖不了计划中的后端。** S2 §9.1、S4 §8.1–8.2 复用的 `ConfirmShownFrame` 仅接受当前 GPU 模式，并调用 `DwmFlush`。主 ULW 无法通过，Win7 Basic 的普通 HWND 路径也不能依赖 DWM。Flip 链不会返回 `DXGI_STATUS_OCCLUDED`，所以该状态无法统一判断遮挡。应按后端定义提交证据及窗口状态检查，把超时作为独立结果，明确保留旧画面或回滚的条件。 [Draw3.TransparentPresentation.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.TransparentPresentation.cpp:2900) · [DXGI 状态码](https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/dxgi-status) · [Win7 DWM 合成条件](https://learn.microsoft.com/en-us/windows/win32/dwm/composition-ovw)
- **P0 · 新路由正文仍要求用丢终态的通道。** S3 §6 的 RTS／WM_POINTER 项和 S5 §5 首个子项、`implement.md` §5 仍写 `DiscardUntilTerminal` 加位置观察，与 S3 §10.1、S5 §9.2 相反。应把保留 Down 与 Up／Cancel 的路径并入正文，覆盖绘制线程消费 Down 前 Up 已到达、邮箱拥塞及注销期间 Cancel 的交付，再让控件动作通过宿主和场景校验。`TryReadObservedContact` 的引用准确。 [Draw3.ContactInput.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.ContactInput.cpp:1044)
- **P1 · 手动提交、保底调度和命中发布未接通。** S3 §5 步骤 2／4 和 `prd.md` R2 仍可读成先 `Present1` 再合成提交，与 §10.3 相反。50 ms 保底时间片也拦不住已开始的同步 D2D 工作。应重写两条时间线，明确上层工作的启动条件、最大工作粒度、逾期处理与验收阈值。手动路径要按成功提交的区域发布对应命中版本，尤其要定义逐矩形 ULW 部分成功时的行为。DComp 则按同一 `Commit` 批次推进快照，明确失败批次的清理和恢复。 [DirectComposition Commit](https://learn.microsoft.com/en-us/windows/win32/api/dcomp/nf-dcomp-idcompositiondevice-commit)
- **P1 · 现代 HWND 回退仍容易按 Win7 单缓冲实现。** S4 §2.1、§8.2、`prd.md` R4／AC4 对现代回退的描述不一致。应补齐 `FLIP_SEQUENTIAL` 至少两个缓冲的描述符，定义跨缓冲损伤历史或整帧回退，并说明固定控件同缓冲时如何处理滚动矩形。将 AC4 的滚动占比断言绑定到支持该路径的后端。S4 §2.1 所称“重建后立即显示保证任务栏连续”也应改成实际 Shell 状态验收。 [DXGI 交换链描述符](https://learn.microsoft.com/windows/win32/api/dxgi1_2/ns-dxgi1_2-dxgi_swap_chain_desc1) · [多缓冲脏区与滚动规则](https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/dxgi-1-2-presentation-improvements)
- **P1 · 白板样式和光标指令仍可能误导实现。** S4 §1 只列 `WS_POPUP`，§8.3 增加 `WS_SYSMENU | WS_MINIMIZEBOX` 就宣称保留系统菜单和 Win+D 行为。应明确具体验收入口，以及无标题栏时如何处理。S5 §5 的“`WM_SETCURSOR` 返回空光标”也要写成明确的 Win32 操作：对已接管且已有画布光标的客户区调用 `SetCursor(nullptr)`，消息返回 `TRUE`。 [窗口样式](https://learn.microsoft.com/en-us/windows/win32/winmsg/window-styles) · [WM_SETCURSOR](https://learn.microsoft.com/en-us/windows/win32/menurc/wm-setcursor)
- **P1 · 缩容可能永远达不到目标。** S6 §7 只复用空闲压实，但 `CompactOneSlot` 要求其他纹理页有足够空槽。单张超预算页仍有活槽时，既不能搬也不能释放。应补有界的逐页淘汰或迁移出口，明确持续输入和再次改档如何处理，并测试单页超预算。同步改写 S6 `design.md` §2、§4–5、`prd.md` R2／R3／AC4、`implement.md` §4，将整矩形求交替换为仅裁预取余量，正负边界都断言完整覆盖可见区域。 [Draw3.InkHistoryGpu.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistoryGpu.cpp:582)
- **P1 · 其余旧正文仍会导向错误实现。** S2 §2.1a 的“内部取法不变”、§4.1 的 `LoadLane` 回翻和 `implement.md` §4 的桌面暂存重新选型，应分别并回 §9.3–9.5。S4 §2.2 和 `implement.md` §2、父 PRD D13 的“墨迹之前合成”应明确为视觉层级，实际执行使用 under pass。S5 §1 应收口到 §9.1 的场景快照和动作校验。父 PRD「画面组织」及 S5 `prd.md` R2 应按 D15 写清独立形状编辑层，父 PRD 的“无 DComp 按需分配”应按 D16 限定环境。父 PRD「环境互斥与任务栏」首条也应补足“白板已最小化、桌面／PPT 正活动”的 D8 情形。
- **P2 · 锚点和验收口径需校正。** Host 的 `3728` 是启动和停产分支，`attachedWindow` 消息过滤在 `4523–4531`，样式回调接线在 `3291`、`3400`。两池清空分别在 `Draw3.InkHistoryGpu.cpp:2295`、`:2687`。under pass 混合状态在 `Draw3.RendererPattern.cpp:46–49`，`Draw3.Renderer.cpp:373` 属于墨迹算子绑定。`DC:31503–31516` 是代次消费，setter 发布在 `:22859`、`:22877`。`UI3.Renderer.cpp:737` 对应圆头描边，超椭圆从 `:1989` 起。`Startup.Progress.cpp:45` 的断言准确，S4 §4 应写明转移权重，并点名 `Draw3FirstFrameCommitted`。
- **抽查吻合。** RTS `Shutdown` 从 `:3064` 起，`CoUninitialize` 在 `:3114`。`Draw3.Product.cpp:384`、`Draw3.Host.cpp:1130`、`Draw3.PagedInkStore.cpp:751` 和 `DC:28258` 分别支持消息转发、恢复登记、整 lane 读取和桌面保存判断。形状坐标的完整计算在 `Draw3.ShapeRuntimeActions.inl:12–19`。DComp V1 动态入口在 `TP:1513–1522`，D2D 解绑在 `Draw3.RendererPattern.cpp:312–313`。`Bar.Main.cpp:551–564` 支持页、激光、撤回的单例判断，`UI3.HostInput.cpp:428` 是单处理器注册入口，注销在 `:443`。`Draw3.InkHistory.cpp:1470` 确实分别计算可见矩形和驻留余量。

## 4. 建议开工前必须处理的清单

- [ ] 将 S2／S4 交接合并成一套可执行事务，补齐各后端回执、超时回滚和输入／Settings 的提交点，同步 PRD、正文和测试。
- [ ] 将 S3／S5 路由正文改为有序事件交付，明确短点按、邮箱拥塞、捕获丢失和注销时的终态处理。
- [ ] 定稿手动合成的单次提交、命中发布和现代 HWND 回退合同，并写入对应验收。
- [ ] 补齐 S6 可收敛的物理缩容出口及边界断言。清理仍指向旧流程的条目、错误锚点和跨任务诊断缺口。