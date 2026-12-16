# Claude 独立调查（2026-12-16，HEAD 32e0c6f7d）

> **12-16 更正（第二轮实机日志）**：B 的实际根因是 B2——每页例行的画布"恢复中"让 50 ms PointerTimer 判定按压失效。B1（WM_MOUSELEAVE）已被实测否定，只作为潜在风险保留。A2 第 3 条"rootGate 上界小"的写法不准：上界取决于实际持锁的工作，直连持锁期间 owner 跟着等，实测 0.9–1.2 s。C10 的 `RequestAnnotationExit` 有测试调用；C1/C2 被测试反射断言。详见 `log-analysis-1216-r2-and-codex.md`。


标记：【代码确认】静态读码可证；【推断】有代码依据但需运行期证据；【需实测】只能靠日志定案。

## A. 长按中途"加载中"、停顿约 1 秒

### A1 "稍候/加载环"可以不靠 COM 卡顿单独出现【代码确认】

- 页码区的加载状态 = `pagePreparing || navigationWaiting`（`PageControl.cpp:1104-1106`，`AssignLoadState` `:1080`）。门控是同一次等待累计满 500 ms 才显示（`Bar.Scene.cpp:521-564`：只有 `loadState` 回到 `None` 时才重置门控）。
- `navigationWaiting`：原生入队即发布、业务线程返回才清除（`IdtPlug-in.cpp:228`、`:1692`）。
- `pagePreparing`：`SlideShowNextSlide` 事件 → `MarkPagePending`（`PptCOM.cs:885`）→ 描述符 TransientBusy → 原生 `PageStateMode::Pending`。之后 owner 读到新页，并且 Draw3 呈现了该页画布（`IdtPlug-in.cpp:1493-1532`）才解除。
- 长按约 33 ms 重复一次（键盘重复速率），而每次翻页后"owner 观察 + Draw3 换页"往往长于一个重复间隔。于是下一页的 Pending 会接在上一页 Pending 之前，`loadState` 一直不回 `None`，连续长按超过 500 ms 就会显示"稍候"。即使每一页 COM 都很快，也会这样。
- 加载状态**不阻断**翻页：`AssignLoadState` 的等待分支不改 `interactive`（`:1080-1082`），长按 tick 与 `InvokeDirection` 都不检查加载状态。

### A2 真正能让翻页停下的环节（按可能性排序）

1. **单次在途门控 + COM 调用本身慢**【需实测】。`pptUiPageCommandOutstanding`（`IdtPlug-in.cpp:173`）只允许一条翻页在途，在途期间的重复全部丢弃（`native-discard outstanding`）。所以只要某一次 `View.Next` 在 PowerPoint 里耗时约 1 秒（下一页首次渲染大图/媒体、转场中途、STA 正在处理 owner 的调用），长按就会停约 1 秒。这属于"Next 卡住"。Inkeys2 在 UI 线程直接调用，同样会卡，只是没有加载 UI 显示出来。
2. **业务线程顺带工作**【代码确认存在 / 耗时需实测】。每次翻页后同一线程还要做 `FocusPptSession`（`IdtPlug-in.cpp:859`）：`OpenProcess` / `GetProcessTimes`，必要时 `SetForegroundWindow`。通常是毫秒级。
3. **rootGate 等待**【代码确认上界小】。owner 只在纯值提交和释放旧窗口时持锁（`PptCOM.cs:549`、`:1347`、`:1411`），不会出现秒级等待；`FullCleanup` 例外，但它只在换绑定时发生。
4. **长按 tick 被推迟**【需实测】。重复由共享交互 worker 的 deadline 驱动（`PageControlInputTick` `:2969`），worker 若被别的表面阻塞，重复也会被推迟。

结论：这里没有"等页准备好再翻"的多余结构。停顿要么是 PowerPoint 的 `Next` 本身慢，要么是业务线程或 worker 被别的事占着；加载 UI 则是 A1 的门控累计造成的。要分清是哪一种，只能靠下面 §D 的日志。

## B. 鼠标按住时按钮自行抬起

能结束按压的全部路径：

| # | 路径 | 视觉抬起 | 鼠标/触摸 | 判定 |
|---|---|---|---|---|
| B1 | **WM_MOUSELEAVE**：worker 对非 touch 事件直接 `PointerLeave` 并清长按（`PageControl.cpp:3081-3087`）。生产侧只对 Touch/Pen 接触期间的离开打 `leaveDuringContact` 标记（`:3455`），鼠标按住期间没有防护。 | 是 | 仅鼠标 | 【推断，首要嫌疑】 |
| B2 | PointerTimer 每 50 ms 检查 `NativePointerCurrent`（`:3402-3410`, `:3686-3688`），以下任一变化就发 WM_CANCELMODE：`input.locked`、语义修订（模式/场次/布局 epoch/**画布恢复状态**）变化、窗口模式变化。 | 是 | 两者都会 | 【代码确认机制】只有出现"恢复中/失败"或布局动画时才触发 |
| B3 | 长按 tick 的 `enabled` 不成立（`:3358-3361`，如 `presentationVisible` 闪断、白板遮挡、场次/epoch 变化）。 | 否，只停重复 | 两者 | 【代码确认】与"按钮抬起"的现象不符 |
| B4 | 到达末页（Next 变为结束放映） | 否 | 两者 | 设计如此 |

B1 是怎么触发的：
- PPT 模式下，`WM_NCHITTEST` 在 `input.locked || input.nativePending` 时返回 `HTTRANSPARENT`（`:3788-3793`，`ShouldAcceptPageControlClientHit` `cppm:213-223`）。
- `nativePending` 的含义是"已有新发布、但本表面还没呈现对应帧"（`:525`）。长按期间页码、等待、准备中每次变化都会 `publishedRevision++`（`:7136`），所以 `nativePending` 会频繁短暂为真。
- 此时鼠标只要有微小移动或系统合成移动，系统就会认为光标下的窗口变成了 PowerPoint，于是给我们的窗口投递 WM_MOUSELEAVE（`TrackMouseEvent` 在每次 Move 时重新登记，`:3518`）。worker 收到后取消按压，按钮视觉抬起；鼠标捕获仍在，物理按键仍按着。
- 这与 `:2809` 的设计注释"新页面 ACK 前只关新业务准入，不取消整段手势"相矛盾。
- 触摸不受影响（有 `leaveDuringContact` 防护），这与"鼠标按住时出现"相符。
- 是否属实，看日志：按住期间出现 `consume dequeued message=0x2A3` 后紧接着 `release`/无点击，即可确认。

## C. PptCOM.cs 审查（不改线程架构）

### 多余结构【代码确认】

| # | 位置 | 说明 | 建议 |
|---|---|---|---|
| C1 | `forcePolling`（`:163`, `:517`, `:939`, `:948`, `:1464`） | 轮询分支已删，只剩写入和一条日志字段 | 删字段，日志 `polling=` 改为 `events=` 一项 |
| C2 | `bindingEvents`（`:164`, `:463`, `:516`, `:938`, `:947`） | 只用于诊断/日志，可由 `eventConnection != null` 代替 | 删字段 |
| C3 | `GetAnyActivePowerPoint`（`:958`） | 无调用方 | 删 |
| C4 | `LegacyEventTypeMetadata`（`:211`） | 私有且无调用方。注释说"保留旧 TLB 委托类型"，但这些委托属于 Interop 程序集，不会进入 PptCOM 的 TLB | 删，删后核对 TLB 字节不变 |
| C5 | `SlideShowPointerArrow/AlwaysHidden` 常量（`:173`, `:175`） | 无引用 | 删 |
| C6 | `IsSlideShowWindowActive` 内 `dynamic ssw` 及注释掉的行（`:756`, `:771`） | 未使用的局部变量和死注释 | 删 |
| C7 | 文件末尾注释掉的 `Get/SetSlideShowViewAdvanceMode`（`:1989-2019`） | 死代码，而且是链式 dynamic 写法，违反规范 | 删 |
| C8 | `SlideShowExitRequest.Check` 与 `RequestOwnerCommand(..., bool check)`（`SlideShowSession.cs:279`, `PptCOM.cs:1792`） | Next 预检已删，所有调用都传 false 且从不读取 | 删字段和参数（COM 签名 `NextSlideShow(bool)` 保留） |
| C9 | `ExecuteOwnerCommandCore` 的 Next/Previous 防御分支（`:1869-1870`） | 翻页已不进邮箱 | 可保留（廉价防御），或连同枚举改为只用于 perf 标签 |
| C10 | `SlideShowOwnerMailbox.RequestAnnotationExit`（`SlideShowSession.cs:411`）无调用；`RequestExit`、`SlideShowSessionCache.Begin/Observe(long,bool?,long)` 只被测试使用 | 测试残留接口 | 确认是测试 seam 后保留并注明"仅测试"，否则删 |
| C11 | 未用的 using：`System.CodeDom`、`System.Collections.Concurrent`、`System.Reflection`、`System.Reflection.Emit`、`System.Windows.Forms`，`System.Linq` 很可能也未用 | 噪声 | 删，以编译为准 |
| C12 | 两套 HWND 读取：`GetPptHwndFromSlideShowWindow` 与 `ResolveSlideShowHwnd` 的直读段 | 轻度重复 | 低优先，可不动 |

### 隐患

| # | 级别 | 说明 |
|---|---|---|
| H1 | P2（已知、已记入规范） | 直连在调用线程上同步调用 Office，**没有超时**（`:1906-1925`）。旧邮箱路径最多等 2 s 就返回。PowerPoint 真正卡死时，原生业务线程会被一直挂住，之后的焦点、结束放映和 PPT 联动关闭（关闭序列就在这个线程上，`IdtPlug-in.cpp:1773`）都会跟着卡住。`com-contract.md:56` 已写明"不能用本地超时撤销"，并接受了这一点；插件化时再处理。 |
| H2 | P2 | `NavigateSlideShow` 在 rootGate 内做两次跨进程调用。这是设计允许的，但会让 owner 的提交和 `FullCleanup` 等待一次 Office 往返（转场中常见 16–60 ms，极端情况可达秒级）。规范需要写明：rootGate 内只允许这一组调用。 |
| H3 | P2 | `SlideShowNextSlide` 在换页**之前**触发，事件之后开始的观察仍可能读到旧页并发布 Valid（12-15 复核 Q3，未采纳）。长按时这个窗口出现得更频繁，但长按期间不会落笔，影响有限。墨迹错页的残余风险仍在，可在实机日志里看 `[PptGate]` 是否出现旧页回执。 |
| H4 | 信息（用户裁定保留） | `FullCleanup` 在 owner 上 `GC.Collect + WaitForPendingFinalizers`（`:574-576`），是 11-14 用户裁定保留的三行 GC（`com-contract.md:288`），不改。约束里应写明这是唯一允许的 GC 调用点。 |
| H5 | P3 | ROT 扫描里 `enumMoniker.Next` 不在逐项 try 之内（12-15 Q2，既有问题），出错时会整轮放弃。影响是一次维护周期，没有泄漏（`finally` 会释放列表）。 |
| H6 | 信息 | `CheckCOM()` 仍返回 `"20261209a"`。原生只读取不比较（`IdtPlug-in.cpp:487`），规范 `com-contract.md:130-138` 把"何时更新"列为待确认政策，所以不算缺陷。是否要定版本号更新规则，需要用户裁定。 |

释放纪律：抽查了 `ObserveBoundShow`、`NavigateSlideShow`、`ExecuteOwnerCommandCore`、`ExitSlideShowAnnotationToolOnOwner`、`ResolveSlideShowHwnd`、`ScanActivePowerPoint`、各 `Get*Count` 和 `FullCleanup`：每次对象取得都在 `finally` 里恰好释放一次，先子后父，没有链式 dynamic（注释块 C7 除外）。锁顺序 rootGate → 会话 gate 在三处一致。

## D. 下次实机复现的日志开关

启动前设置环境变量（进程级，用完删除）：

- `INKEYS_PPT_PERF=1`：原生 `native-request/queue/business/com` 与托管 `managed-request/view-get/invoke`、`observe*`、`descriptor*` 的耗时 span，以及 PptWait 加载门控记录。**A2 主要靠它**：`invoke` 约 1 s → PowerPoint 的 Next 慢；`native-queue` 长 → 业务线程被占；看不到 `native-request` → worker 或长按 tick 没有发出请求。
- `INKEYS_PPT_TIMING=1`：`[PptNav] enqueue/complete` 和 `[PptGate]`（可看旧页回执，H3）。
- `INKEYS_PPTCOM_TRACE=1` 加上设置里的 PptCOM 调试输出：托管 `[PptOwner] direct/fast/full` 耗时。
- 设置里的 Haptics 调试输出（`ConsoleOutput.Haptics`）：它同时打开 PageControl 的 UiDiag 输入日志。**B 靠它**：看按住期间有没有 WM_MOUSELEAVE（0x2A3）、`timer_cancel`、`session_reset`、`capture_release`。
