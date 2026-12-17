# 交接：PPT 长按连续翻页期间 owner 让出 View（12-16 夜，压缩会话前）

接手顺序：本文件 → `prd.md`（尤其是“用户裁定”）→ `design.md`（第三版，权威）→ `implement.md`（第三版）→ `research/codex-design-review.md` → 需要数据时再看 `research/slowdown-experiment.md`。

## 0. 当前状态（一句话）

方案已经定稿（design 第三版，经 Codex 两轮审阅，并已去掉结束屏保护）。**压缩会话后，用户已明确批准开始实施**（12-16 夜），阶段一 1a（PptCOM）已委派 Codex。

- **进度（12-16 深夜，用户挂机中）**：
  - 1a（PptCOM + 托管测试）已完成，Claude 审查后修了三处（超时只在无在途翻页时触发、失效后仍可结算、BOM），待实机。
  - 用户新裁定：长按期间墨迹**显示跟随翻页**，书写全程禁止（已写入 prd、design §7、implement 步骤 3）。
  - 1b（原生侧）已派给同一个 Codex 子线程（“1a：PptCOM 连续翻页让路实现”），先补回两个 `.cs` 的 BOM 并重建 PptCOM。
  - 之后：Claude 审 1b → 新开只读 Codex 独立复审阶段一 → 修正 → **继续实现阶段二**（带临时开关）→ 阶段二审查与复审 → 请用户实机。
  - **12-17 进度**：1b 已完成并经 Claude 审查与独立复审（记录见 `research/phase1-review.md`）；1 个阻断（状态 JSON 字段数）与 3 个主要问题已派实现线程修正；2 个既有问题（旧路径重取服务槽、退出时 owner 线程 detached）记录待用户决定。
  - **12-17 上午**：修正完成并核对；阶段一实机第一轮通过停顿目标（连续模式内 0/486 超过 100 ms），但按住时页码不跟随（2013 在 `Next` 返回后才到）。用户同意先做一轮测量：实现线程加 `TEMP-PROBE` 临时代码（记录 2013 时刻、强制 Next 前后读页），备份在 `%TEMP%\inkeys-codex\ppt-nav\pre-probe\`，**测完必须按备份恢复并核对哈希**，再据数据改读页门控。
  - **12-17 读页修正**：测量代码已按备份还原（哈希核对一致）。Claude 按用户指定亲自修改：design §8 改为“上次读页以来收到过 2013 就读”“偏旧值不丢弃、只在换场时丢”；PptCOM 新增 `continuousReadSequence`，`PublishContinuousPage` 去掉代次比较；加了 `TEMP-TEST` 开关 `INKEYS_PPT_NO_EVENTS=1`（`BindEvents` 直接返回，**提交前必须删除**）。托管测试、Release、整体构建、内嵌核对均通过（DLL `0E41D6EB…`）。Codex 只读复审（重试后）两处 minor 已由 Claude 修正（见 `research/phase1-review.md`），DLL `2D3A6ECF…`。下一步：用户实机测回调可用与不可用两种场景。
  - **12-17 实机第二轮**：回调可用时每次跨页都读页，回调不可用时约 330 ms 读一次；连续模式内 561 次翻页，超过 100 ms 0 次；用户主观“完全正常”（见 `research/phase1-review.md`）。这份文稿没有动画步，最初出停顿的动画页场景已补测：连续模式内 321 次翻页，超过 100 ms 0 次。**阶段一实机通过**，用户放行阶段二。
  - **12-17 阶段二**：已委派 Codex（gpt-6.2-sol，High）实现单个待发槽（纯原生，不加临时开关，理由：阶段一已实机）。Codex 已完成（IdtPlug-in.cpp、PptSessionToken.h、ppt_session_tests.cpp），Claude 审查未发现问题并亲自核对构建与测试；只读 Codex 复审 1 major + 2 minor，经核实均不改（理由见 `research/phase1-review.md`），待用户实机阶段二。POWERPNT 残留经用户确认不属本任务（见 prd）。
  - **12-17 阶段二实机通过**（用户“完全没有问题”）。已删除 TEMP-TEST 开关并重建（DLL `106FA5BB…`），spec 已更新。12-17 用户授权签名提交（代码、spec、任务记录分开），任务暂不归档；既有问题 #4、#5（阶段一复审）与阶段二复审 minor #3 已登记到 `12-17-pptcom-exit-generation-races`，等 PptCOM 模块改进时一并修复。
  - 挂机安排见 prd“挂机期间的安排”：Codex 不可用时 Claude 子代理接手；允许弹窗自检（锁屏导致的失败记为环境原因）；退化模拟开关实机时再加。

- 任务状态：`in_progress`。这是我在用户放行前提前运行 `task.py start` 改的，用户叫停后没有要求改回。
- 第一次派出的 PptCOM 实现子代理已被叫停：只跑了基线托管测试，**没有改动源码**，也没有残留进程。
- **放行规则**：“审完再实施”这类说法只是在说顺序，不是授权。压缩后如果用户的第一句话不是明确的“开始”，先确认再动手。详见记忆 `planning-phase-no-code-changes`。

## 1. 工作区状态（全部未提交）

- `.trellis/spec/ppt-interop/com-contract.md`：在“生产必须用 dynamic”那条后面加了一条 12-16 用户裁定，说明为什么用 dynamic、已知代价和长期方向。另一条“并发 owner 调用拖慢 View.Next”的实测结论，已在 e70c84bc 提交。
- 任务目录：`prd.md`、`design.md`、`implement.md`、`implement.jsonl` / `check.jsonl`（已整理，validate 通过）、`task.json`（状态）、`research/`（`slowdown-experiment.md`、`codex-design-review.md`），以及本文件。
- 代码与二进制：与 HEAD 一致。`PptCOM.cs` 已还原；`Inkeys/PptCOM.dll` 的 SHA256 为 `B92C8100…`，EXE 内嵌的一致；用 HEAD 源码重建 PptCOM 可以字节级复现（`Deterministic=true`）。
- 分支 `refactoring/draw`，本地领先 origin 14 个提交，均未 push。

## 2. 根因（已用实验确认）

- 现象：在 30 多步动画的第 5 张幻灯片上按住 Inkeys 的“下一页”，约 3.5% 的步骤里，`View.Next` 会卡 0.2–1.1 s。键盘按住、外部 COM 翻页都不卡。
- 根因：PptCOM 的 owner 用 C# `dynamic` 读放映视图（View 的 State、当前页、批注 PointerType、描述信息快速读取、View 的释放），恰好与翻页线程的直连 `View.Next` 并发。PptCOM 订阅了整个 `EApplication`，PowerPoint 每推进一步动画都同步回调 2012、2019、2023 三个事件，进一步放大了影响。
- 关键证据：
  - 五份 Inkeys 日志中，View 类读取在途时停顿 33/520，其他读取 0/160，空闲 0/146。
  - 探针在 Inkeys 之外复现了停顿：`dynamic` + 订阅事件 + 并发读 View（SDWR）出现 8 次超过 100 ms；改用反射访问 0 次。
  - Inkeys 联动时由探针翻页 0/288。
  - Inkeys 进程内的自动翻页 11/288（与鼠标、按钮无关）。
- 节奏不匀的另一个原因：原生 `QueuePptUiBusinessCommand` 在上一次未完成时丢弃重复请求，间隔被量化为 33 ms 的整数倍。

## 3. 关键实验数据（详见 slowdown-experiment.md）

| 实验 | 结论 |
| --- | --- |
| D：翻页期间 owner 不读 View（700 ms 窗口） | 让路 0/144，不让路 3/144；每步间隔 p50 42 / 39 ms，p90 90 / 64 ms |
| F：关闭事件注册，翻页线程每次 `Next` 后顺序读页 | 不卡（0/144）。但每次读 p50 14 ms、p90 121 ms，推进速度只剩约 0.55 倍。所以只在跨页那一步读，或每 300 ms 读一次 |
| 探针 P / S（无其他调用） | `Next` 后的首个调用要等 35–50 ms，每步 66 ms；有读取流量时每步 33 ms，所以非 View 读取要照常进行 |
| 键盘设置 | 本机 KeyboardDelay=1、KeyboardSpeed=31，对应 500 ms / 33 ms；按钮的 `ResolvePptKeyboardRepeatTiming` 已经用的是这组值 |

## 4. 用户裁定（全部记在 prd.md 末尾）

1. 不把 `dynamic` 换成反射或类型化访问。dynamic 是为 COM 注册损坏时准备的；将来 PPT COM 插件化、多线程化后，再同时提供 dynamic 与 interop。已写入 spec。
2. 采用方案 D：连续长按期间 owner 不访问 View；D 无效就保持现状。
3. 放弃“两次翻页之间让 owner 确认页码”（Codex 第一轮的建议），风险太大。
4. 事件可用时，由翻页线程在跨页那一步、`Next` 返回后同步读页，不在回调里读（回调在换页前触发）。
5. 轮询模式约每 300 ms 读一次页。读不读由 C++ 在每次请求中给出 `readPage` 标志，C# 不持久化；事件可信时 C# 忽略这个标志。
6. **结束屏不做保护**：长按越过结束屏、退出放映是正常的。12-15 起结束页是可绘制页，墨迹有自动恢复。
7. **分工**（12-16 放行时改定）：全部代码由 Codex（gpt-6.2-sol，High）编写，独立复审也由 Codex 完成（每轮新开委派、只读）；Claude 负责规划、写简报、监督、审 diff、独立验收。
8. 用户最看重的两点，每个阶段都要验证：
   - COM 注册损坏的电脑上，靠 ROT + dynamic 仍能运行基本功能；
   - 退出后正常清理，不残留 POWERPNT / WPP 进程。

## 5. 方案要点（design 第三版各节）

- §3 按钮端：每次按下分配一个 `pressId`。只有第一次**重复**才进入连续；重复派发要带上 `{pressId, repeat}`。重复遇到 EndShow 或其他不可重复的动作时不派发，直接结束按压（现在第 3390 行是清零后仍会调用 `InvokeDirection`）。现有 8 处 `lastRepeat = {}` 收口到幂等的 `RetireContinuousPress`。
- §4 原生队列：按压与放映令牌绑定，派发前复核。单个待发槽属于阶段二，只在取到新接口后启用；补发和取消在 `pptUiBusinessMutex` 下串行；方向在入队时固定，绝不变成 EndShow。
- §5 新扩展接口 `IPptCOMNavigation`（新 IID，IUnknown）：`Begin(场次, 绑定, pressId)`、`NavigateContinuous(场次, 绑定, pressId, next, readPage)`、`End(pressId)`。返回值：1 = 已调用；0 = 不匹配或在排空；-1 = 异常；-2 = 准入超时。接口指针与服务器代次绑定，在 `FreeLibrary(pptComModule)` 之前释放。
- §6 / §6.1：纯值锁 `viewAdmissionGate`，状态 Idle / Active / Draining。
  - owner 用原子的 `TryEnterOwnerView` / `ExitOwnerView` 包住三处 View 访问：观察中的 View 块、描述信息刷新、批注刷新。
  - Begin 的屏障最多等 100 ms；超时返回 -2，且不重新开放准入；醒来后在锁内复核。
  - End、1 s 超时、清理都只进入 Draining，最后一次翻页的 finally 执行完才回到 Idle。
  - 显式命令执行前先进入 Draining，超时就推迟到安全点。
  - 等待一律在 rootGate 与会话 gate 之外进行。
- §7 墨迹：原生墨迹门以 `(pressId, 放映令牌)` 为键，**整个连续按压期间关闭，与有没有事件无关**；页码标签照常更新；松手后要有新鲜的完整观察，并走完 Draw3/UI 回执，才重新打开。
- §8 读页：读 `Slide → SlideIndex/SlideID`，先释放 Slide 再释放 View。交接值只含纯值，并盖上读取前的会话观察代次，owner 提交前复核。SlideID、拓扑或 HWND 不可用时，退化为只发布页码。
- §10.1：用户两个重点的落实方式与验证要求。

## 6. 修改范围（已向用户介绍，等待放行）

- **PptCOM**：
  - `PptCOM.cs`：新接口；状态与准入；`ObserveBoundShow`、`RefreshPresentationDescriptorIfNeeded`、`RefreshSlideShowAnnotationTool` 的让路；主循环中的超时与补做；`NavigateSlideShow` 抽出公共部分并加读页；`DispatchBoundEvent` / `SlideShowChange` 记“事件可信”；`ExecuteOwnerCommand` / `ProcessSlideShowExitRequests` 的排空；`FullCleanup`、换绑、停止时作废状态。`NextSlideShow` / `PreviousSlideShow` 不改。
  - 视需要改 `SlideShowSession.cs`（观察代次、交接提交）与 `PresentationDescriptor.cs`（不读 View 的快速发布，可选；也可以长按期间只更新页码）。
  - `PptCOM.Tests/ManagedCompatibilityTests.cs` 的新测试，必须保持 `Accessor.IsBalanced()`，也就是没有泄漏的 Office 引用。
  - 从同一次构建同步 `Inkeys/PptCOM.dll` 与 `Inkeys/PptCOM.tlb`。
- **原生（阶段一）**：
  - `UI/PageControl/PageControl.cppm` / `.cpp`：pressId、重复携带令牌、统一结束、EndShow 不派发，`PptCallbacks` 新增“重复翻页”和“连续结束”两个回调。
  - `UI/Ppt/Ppt.cpp`（约第 240 行，`SetPptCallbacks`）：注册这两个回调。
  - `IdtPlug-in.cpp`：请求字段、QueryInterface、Begin / Navigate / End、300 ms `readPage`、派发前复核、显式命令先结束按压、指针生命周期。
  - 原生墨迹门：已定，挂在 `IdtPlug-in.cpp` 的 PPT 观察循环，按压期间不用 Pending（会一直显示等待并冻结页码），细节见 implement.md 步骤 3。
  - `InkeysHeadlessTests`：相关单测。
- **阶段二**：`IdtPlug-in.cpp` 中的 `QueuePptUiBusinessCommand` 与 `CompleteRequest` 加单个待发槽，并配单测。
- **收尾**：更新 spec `com-contract.md`、`native-session-ui3.md`。

## 7. 未决或需要注意的点

- 2013 是否在 `Next` 返回之前到达、`Next` 返回时 Slide 是否已经是新页：实验 F 关闭了事件，没有验证。阶段一实机要用 perf 标记实测；不满足就退回“松手后同步”，并告知用户。
- `bool` 参数的封送要与现有的 `NextSlideShow(bool)` 一致；`#import` 生成的签名，尤其是 64 位参数，要核对。
- 原生侧拿到的放映令牌字段：`PptSessionToken.showSessionRevision` / `bindingRevision`（`Business/PptSessionToken.h`），对应托管侧的场次与绑定修订号。实现时要确认它们与 `GetSlideShowState` 发布的值是同一套。
- 免注册激活：`PptCOM.manifest` 只声明了 `clrClass`，现有两个扩展接口都靠 QueryInterface 取得，同在 MTA，不需要代理或存根。新接口照此处理，不改 manifest。
- 实验开关（`INKEYS_PPT_AUTONAV`、`NAV_NOVIEW`、`NAV_FETCH`、`NO_EVENTS`）都已从代码中删除。实机验证时如需自动翻页或无事件模拟，要重新加临时代码，测完还原；写法可参考 slowdown-experiment.md 中实验 D 与 F 的描述。

## 8. 工具与做法

- 构建脚本都在 `%TEMP%\inkeys-codex\ppt-nav\`，可能会被清理：
  - `pptcom-build.ps1`：PptCOM Release，并导出 TLB；
  - `solution-build.ps1`：`InkeysRepo.sln` Debug|ARM64，构建 Inkeys 与 InkeysHeadlessTests；
  - `verify-embedded.ps1`：核对 EXE 内嵌的 PptCOM.dll 哈希；
  - `managed-tests.ps1`：构建并运行 PptCOM.Tests。
  - 用 `powershell.exe -NoProfile -ExecutionPolicy Bypass -File <路径>` 调用。
- 同步 DLL：`cp PptCOM/bin/Release/PptCOM.dll Inkeys/PptCOM.dll && touch Inkeys/PptCOM.dll`；接口变了，TLB 也要一起同步。
- 日志分析脚本（`analyze_ab.py`、`autonav_fetch.py`、`view_category.py` 等）和探针（`probe\PptNextProbe.cs/.exe`）也在同一目录。
- 测试命令要一行设好所有环境变量（用户曾开新窗口，丢了 `INKEYS_PPT_PERF`）。Inkeys 日志在 `Build\ARM64\Debug\Inkeys\Logs\`。
- Codex 委派：用 T3 的 `delegate_task`，provider `codex`，model `gpt-6.2-sol`，**必须显式写 `options.reasoningEffort = "high"`**（默认是 low）；没有速度选项。每一轮新的审阅都新开一个 delegate_task。只读要求只能写在提示词里。
- 源文件编码：`.cs` / `.cpp` / `.cppm` / `.h` 保持原有的 UTF-8 BOM 与 CRLF。用 Edit 工具改，不要用 `sed -i`。
- 提交：两个阶段都实机通过后统一签名提交（1Password，需要用户在场）。不 push，不带 AI 署名。
