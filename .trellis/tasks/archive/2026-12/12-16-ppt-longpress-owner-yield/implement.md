# 实施计划（第三版）

依据是 `design.md`（第三版）。

**分工（用户 12-16 放行实施时改定，取代此前的分工）**：
- 全部代码由 Codex（gpt-6.2-sol，High）编写：阶段一按 1a（PptCOM，步骤 1–2 及托管测试）、1b（原生，步骤 3–4）两次委派，阶段二再委派一次；
- 独立复审也由 Codex 完成，每轮复审新开一次委派，复审方只读；
- Claude 负责任务规划、写简报、监督进度、审查 diff 与独立验收。

## 阶段一：让路、读页与按压令牌（待发槽暂不打开）

1. **PptCOM**（`PptCOM/PptCOM.cs`，必要时改 `SlideShowSession.cs`）
   - [x] 追加 `IPptCOMNavigation`（新 IID）：`BeginContinuousNavigation`、`NavigateContinuous`、`EndContinuousNavigation`，由 `PptCOMServer` 实现。
   - [x] 加 `viewAdmissionGate` 及其状态，状态机为 Idle / Active / Draining（design §6、§6.1）。实现以下方法，锁内只做纯值操作：
     - `TryEnterOwnerView` / `ExitOwnerView`；
     - Begin：屏障等待之后，在锁内复核 pressId、场次、绑定、状态和 `offSignal`；
     - End 与 1 s 超时：只转入 Draining；
     - 场次变化、FullCleanup、服务停止：转入 Draining，作废按压和交接值，唤醒所有等待者；
     - 最后一次翻页在 finally 中释放 View 之后，Draining → Idle。
   - [x] 用准入包住 owner 的 View 访问：
     - `ObserveBoundShow` 的 View 块，含释放；
     - `RefreshPresentationDescriptorIfNeeded`（快速与完整）；
     - `RefreshSlideShowAnnotationTool`。
     
     被拒时走让路分支：观察沿用当前页或交接值；描述信息推迟；批注跳过。
   - [x] 显式 owner 命令（ExitShow、ExitAnnotation、Activate、View）执行前，若仍处于连续模式，就转入 Draining，等在途翻页结束。超时不丢弃命令，留到下一个安全点重试。
   - [x] 2013 处理：
     - 照旧 `MarkPagePending`；
     - 递增换页序号；
     - 记“事件可信”：本次绑定已收到过 2013，绑定变化时清零。
   - [x] `NavigateContinuous`：
     - 先核对按压与场次，登记在途；
     - 走直连翻页；
     - 按 design §8 的门控顺序读 `Slide → SlideIndex/SlideID`，先释放 Slide 再释放 View；
     - 交接值只含纯值，盖上读取前的会话观察代次，owner 提交前复核；
     - 读 Slide 失败（例如已在结束屏）时不交接；不做结束屏保护（用户裁定，design §8.1）；
     - 释放 View 后撤销在途登记，必要时完成 Draining → Idle。
   - [x] perf 标记，不新增日志通道：
     - `continuous-begin`，带屏障等待毫秒与结果；
     - `continuous-end`；
     - `observe-view-yield`、`descriptor-yield`、`annotation-yield`；
     - `continuous-page-read`；
     - `continuous-page-commit`、`continuous-page-stale`。
2. **构建与同步**
   - [x] 构建 PptCOM Release；把同一次构建的 `PptCOM.dll` 与 `PptCOM.tlb` 同步到 `Inkeys/`。
   - [x] 核对 `#import` 生成的 C++ 签名：64 位参数，以及返回值和 HRESULT 的包装方式。
3. **原生**（`Inkeys/IdtPlug-in.cpp`、`Inkeys/Inkeys/UI/PageControl/*`，以及回调注册所在模块）
   - [x] PageControl：
     - 每次按下分配 `pressId`；
     - 重复派发前判断方向动作，EndShow 或不可重复的动作不派发并结束按压；
     - 重复派发携带 `{pressId, repeat}`，调试延迟路径也携带；
     - 所有结束路径统一走幂等的 `RetireContinuousPress`，回调在 UI 锁外执行。
   - [x] 原生侧维护活动按压（pressId + 放映令牌）与每次按压的读页时间（300 ms 节奏，只按被准入的读页请求计时，决定 `readPage`）。
   - [x] 原生墨迹门（design §7）：以 `(pressId, 放映令牌)` 为键，在 Begin 成功之后、第一次重复派发之前关闭，整个按压期间保持关闭；页码标签照常更新；按压结束后，必须有 owner 的新鲜完整观察，并走完 Draw3/UI 回执，才重新打开。
     - 挂载点（规划调查确定）：`IdtPlug-in.cpp` PPT 观察循环（约 L1119–1600）。门关闭时：
       - **显示跟随翻页**（用户 12-16 夜裁定）：可信页（`trustedTarget`）照常 `PublishPrimaryPresentationTarget`，让 Draw3 切到该页并显示其墨迹；但门关闭期间，发布后**不得**调用 `SetProductPresentationInputSuspended(…, false)`，改为保持挂起（`true`）；
       - 非可信页（同场 TransientBusy 等）照旧走“同绑定则 `SetProductPresentationInputSuspended(…, true)`”的挂起分支；无稳定拓扑的降级页沿用现有基础模式行为；
       - 页码标签**不得**用 `PageStateMode::Pending`：Pending 会触发 `pagePreparing` 的“等待”指示，并让 `numericPageOverride` 冻结旧页码（即 v2 实验中用户看到的一直等待）。也**不得**用 `InkReady`（会转发墨迹回执）。改用只显示数字的 `BasicControl` 语义（无等待、`CanAcknowledge` 为 false），数字取已提交的页码；
       - 重新打开：同一服务器代次内，`cachedState` 的 `continuousSettledPressId` ≥ 本次 `pressId`（design §7 补充），之后照常走可信目标发布与 Draw3/UI 回执（InkReady）。场次或服务器代次变化时门作废，回到常规流程。
   - [x] 每次调用 PptCOM 之前（包括 Begin 返回后）都复核：活动按压、放映令牌、工作区代次、服务器代次、是否正在停止服务；任一不符就结束按压。
   - [x] `IPptCOMNavigation` 指针与服务器实例及代次绑定，服务器重建或 PPT 联动线程退出时释放，一定在 `FreeLibrary(pptComModule)` 之前。
   - [x] 业务线程处理重复请求：
     - 首次重复：通过 QueryInterface 取得 `IPptCOMNavigation`，调 `BeginContinuousNavigation`。返回 `-2` 时本拍跳过，下一拍先复查按压再重试；
     - 之后的重复：调 `NavigateContinuous`；
     - 按压结束时，作为轻量命令排队调 `EndContinuousNavigation`；
     - QueryInterface 失败时退回 `NextSlideShow` / `PreviousSlideShow`。
   - [x] 显式命令（结束放映、退出批注、激活等）排队前，先结束活动按压。
   - 1b 规划补充（12-16 夜，Claude 调查后确定）：
     - 回调链：PageControl `PptCallbacks` ← `UI::Ppt::BusinessCallbacks`（`Ppt.cppm` / `Ppt.cpp` 的 `SetPptCallbacks`）← `IdtPlug-in.cpp` `PPTLinkageMain` 中的 lambda（约 L1612）。两个新回调（重复翻页、连续结束）要沿这条链都加上。
     - 接口指针：仿照 `QueryPptSessionApi`，每次请求从当前服务器快照 QueryInterface，取得局部智能指针，用完即释放，不长期持有，这样天然满足“在 `FreeLibrary` 之前释放”；需核对 `IdtMain.cpp` 中 `FreeLibrary(pptComModule)` 确实在业务线程结束之后。
     - Begin 或 Navigate 返回 `0` / `-1`：本次按压不再使用连续接口（若 Begin 已成功则排队 End），剩余的重复退回 `NextSlideShow` / `PreviousSlideShow` 旧路径；墨迹门仍按 settled ≥ pressId 或令牌变化重新打开。返回 `-2`：本拍跳过，下一拍复查后重试 Begin。
     - 首次重复的同一个请求内：Begin 成功 → 关闭墨迹门 → 立即 `NavigateContinuous`。
     - `FocusPptSession` 只用本地 `SetForegroundWindow`，不经过 PptCOM owner，重复翻页后照常调用，不会触发排空。自动接管时 `ExitPptSlideShowAnnotationTool` 会让 PptCOM 排空，下一拍返回 0 并退回旧路径，可以接受。
     - 状态 JSON 解析（`Business/PptSession.cpp` 与 `PptSession.h`）新增可选字段 `continuousSettledPressId`，缺省为 0，兼容旧 DLL。
4. **测试**（只做必要的）
   - [x] 纯函数或状态机单测：
     - PageControl 连续边沿与统一结束（单击不进入、首次重复进入、各结束路径、重复遇到 EndShow 不派发）；
     - 300 ms 读页节奏。
   - [x] 托管单测（现有测试替身）：
     - 准入：owner 在途时 Begin 等待；超时返回 -2，且不重新开放准入；
     - Begin 迟到醒来（按压已结束或已重绑）返回 0；
     - 迟到的 End（旧 pressId）被忽略；
     - 翻页在途时，超时和清理只进入 Draining，最后一个 finally 之后才回到 Idle；
     - 交接被新的观察代次作废；
     - 事件可信门控与 `readPage` 忽略规则；
     - 停止服务时唤醒等待者、作废按压与交接值。
   - [x] 构建 `InkeysRepo.sln` Debug|ARM64，核对内嵌哈希，跑相关的最小自检子集。
5. **阶段一实机**（用户，`INKEYS_PPT_PERF=1`，队列仍是丢弃语义）
   - [x] 第 5 张多步动画页按住“下一页”连推 5 次以上：`Next` 超过 200 ms 为 0。
   - [x] 按住时跨越多张：页码标签跟随，按压期间墨迹门关闭，松手后恢复到正确的页。
   - [x] 用 perf 标记确认两点：2013 在 `Next` 返回之前到达；`Next` 返回时读到的 Slide 已是新页。不满足就退回“松手后同步”，并告知用户。（实测相反：2013 在 `Next` 返回后约 0.3 ms 才到，返回时 Slide 已是新页；读页门控据此改为“上次读页以来收到过 2013”，见 design §8）
   - [x] 长按一路推过结束屏：可以退出放映（用户已接受）；松手后墨迹自动恢复，没有异常。
   - [x] 单击翻页与现状一致；长按回退正常。
   - [ ] 无事件与 HWND = 0 两条路径：用临时测量开关模拟，验证基本功能与页码退化发布。测完还原，不提交。（12-17：无事件路径已用 `INKEYS_PPT_NO_EVENTS` 实机验证并删除开关；HWND = 0 未模拟）
   - [x] 进程清理：分别用 Office 和 WPS，在放映结束后、Inkeys 退出后，确认没有残留 POWERPNT / WPP 进程。

## 阶段二：单个待发槽（节奏）

6. **原生业务队列**
   - [x] 对重复请求实现单个待发槽，只在取得 `IPptCOMNavigation` 后启用，按 design §4：
     - 槽位替换、补发、取消在 `pptUiBusinessMutex` 下串行；
     - 补发前复验按压、会话与工作区代次；
     - 入队时才分配 `navigationEpoch`；
     - 保留原请求的前台上下文；
     - 方向在入队时固定，绝不变成 EndShow。
   - [x] 单测：
     - 补发后松手、松手后补发；
     - 完成与新请求的竞争；
     - 场次或白板替换；
     - 非重复请求仍是丢弃语义。
7. **阶段二实机**
   - [x] 每步间隔 p50 ≤ 约 40 ms，且不再呈 33/66/99 的阶梯。
   - [x] 在停顿中松手不会多翻一步。
   - [x] 结束屏、末页、第一页回退、白板切换正常。
   - [x] 轮询模式（`INKEYS_PPT_NO_EVENTS` 只是实验开关，正式代码中没有）改用临时测量代码验证。测完还原，不提交。

## 收尾

8. **spec**：按 design §9 更新 `com-contract.md` 与 `native-session-ui3.md`。
9. **提交**：两个阶段都实机通过后统一提交。代码、spec、任务记录分开提交。

## 审查关口

- 每个阶段完成后自查 diff，重点看：
  - 锁顺序：rootGate → 会话 gate；`viewAdmissionGate` 内不调 COM，也不在持有它时取 rootGate；
  - 临时对象释放；
  - 超时与在途的关系；
  - 旧 DLL 的退回路径；
  - 重复不会变成 EndShow（PageControl 侧的路由）。
- 实机通过前不提交。

## 回滚点

- 阶段一：原生侧不调 Begin，重复照旧走 `NextSlideShow`。
- 阶段二：关闭待发槽，恢复丢弃语义。
