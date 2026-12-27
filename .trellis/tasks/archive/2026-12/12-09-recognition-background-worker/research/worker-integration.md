# 研究：后台识别接入绘制线程的前提

- 日期：2026-12-09。只读核实，未改代码。行号以 `f8959473` 为准，`DC` = `Draw3.DrawingController.cpp`。
- 来源：只读探索代理的报告；其中“来源记录环容量”一项我另行核对过。实施时以代码为准。

## A. 采集点

- 提交函数 `CommitRuntimeStoredStrokeCpu`（`DC:6265`）的调用者：
  - 生产：`DC:35936` 结束循环（`NormalUp`，唯一会触发识别的地方）；`DC:29938` 致命保存封笔（`Fatal`）；`DC:33657` 白板窗口重建（`NormalUp`，随后直接 `retireEndedContacts(); continue;`，不触发也不作废）。
  - 控制器内的测试探针：`DC:12069`、`12581`、`15448`、`21806`、`23059–23337`，以及 `PanHistoryTests.inl`、`ShapeRuntimeTests.inl`。
- 提交模式只有 `NormalUp` 与 `Fatal`（`DC:6255`）。
- 生产的结束循环（`DC:35909–36295`）：入库 → `submitStrokeAppend` 与发布（`35965`）→ 栅格（尾段路径或 `DrawStoredStroke`，`36094`）→ `ApplyOperatorLayer` → 普通笔迹且开关开启则 `Arm`，否则 `Invalidate`（`36233–36237`）；入库失败 `Invalidate`（`36242`）；循环后 `retireEndedContacts()`（`36295`）。
  - 栅格提交失败只置 `rasterSubmissionFailed` 与 `viewportRefreshPending`，**仍然会 `Arm`**。
  - 同一帧结束多笔时最后一笔说了算。
- 断触续接：抬起且尾部方向有效时置 `awaitingReconnect` 与截止时间（`DC:27757`），这一笔不结束。续接成功则同一运行态继续（`DC:26819`）；窗口到期（`DC:35088`）或被挤出（`DC:35023`）时才最终结束，并在同一帧入库。`cpuCommitAttempted` 保证一笔只入库一次。
- 合成的结束：`sealPresentationContacts`（`DC:27810`）在准入修订变化时执行（翻页、加载、最小化、工作区切换），走同一条入库与触发路径；页面命令在其后执行，因为命令处理要求 `active.empty()`。
- 入库返回 `StoredStrokeCpuCommit{ strokeIndex, renderItem, beforeState, afterState }`。
- 触发处可用的数据：页面、画布、运行态、刚入库的存储笔画、历史项、`*runtime`（含 `stroke.modeledResults`、`inputStartPoint`、`speedEraserDisplayScale`、`speedEraserDeviceMode`）。`runtime->rebuildPoints` 在栅格阶段被当作暂存区覆盖（`DC:36021` 的注释），不要用它。
- 来源记录环容量是 `kMaximumShapeStrokeCount`（20）；`DC:6381` 的注释“最近六笔”已过时。提交处在“模式不是 `NormalUp`”或“落笔与最后一个快照的来源不同”时把标尺标为不可信。
- `ink::stroke_model::Result`：三个二维浮点向量、一个只含一个 `double` 的时间类、三个浮点。可按内存整段拷贝，但不是平凡默认构造。

## B. 场景与内容的标识

- 触发锁存器以“页面 GUID + 历史修订号”为键（`Draw3.ShapeRecognition.cpp:957`），有重入漏洞：修订号按历史对象从 0 计；清空保留同一个页面与 GUID、换上全新的运行态（`DC:4248`）；重载会用同样多次追加重建出同样的修订号。
- 内容戳：进程内全局原子时钟，从 1 起单调（`Draw3.InkHistory.cpp:816`）。新历史的戳是 0。副本在分叉前共享同一个戳，所以“撤回清空”从保存的运行态副本恢复时会带回旧戳。`ClearLatestConditionalGroup` 加修订号但不换戳（`:1325`）。
- 现有计数：
  - `acceptedStrokeSceneGeneration`（`DC:24360`）只在 `resetGpuForPageSwitch`（`DC:29113`）里推进；翻页、清空、文档槽切换后的恢复、区间加载都经过那里；撤回与重做不推进它。**适合作场景代次。**
  - `shapeUi.documentGeneration` 另在清空、撤回、重做、图形场景命令时推进（`DC:31882`）。
  - `rasterPipelineGeneration` 还会因窗口尺寸变化与设备恢复推进，且放映同车道切换时不推进，不合用。
  - `CanvasPageRuntimeState` 里没有代次字段。

## C. 现有的失效点

`shapeRecognitionTrigger.Invalidate()` 的调用处：

- `DC:26530`：落下的工具不是普通笔或硬笔。普通笔落下不作废，只靠“有绘制接触”挡住。
- `DC:31952`、`DC:32027`：桌面清空回读完成、分页加载完成。
- `DC:32120`：一切非持久化的画布命令（撤回、重做、清空、翻页、工作区、图形命令等）。
- `DC:32943–32956`：开关关闭，或文档、页面缺失。
- `DC:36237`、`DC:36242`：结束循环处。

可以推进交互代次的位置：全部落笔在 `processCommand` 的非空分支（`DC:27915–27993`，含选择模式平移 `27970`）；命令在 `processCanvasCommands`（`DC:31429`）里、`31882` 或 `32120` 旁；场景变化在 `resetGpuForPageSwitch`；准入变化在 `sealPresentationContacts`；图形进入焦点在 `shapeUi.focus.pending =`（`DC:36163`、`ShapeRuntimeActions.inl:480`）。

只有轮询、没有通知的量：“形状纠正”开关（`WindowController::ShapeCorrectionEnabled()`）、当前工具、选择模式（每帧算 `selectionModeChanged`，`DC:33498`）。

## D. 空闲循环与唤醒

- 循环从 `DC:33268` 开始。`window_.ExitRequested()` 在 `34318` 处跳出。
- `active.empty()` 时执行 `processCanvasCommands`（`34433`）；`whiteboardWake.ready` 只在其中的 `while (active.empty())` 里被换回（`31711`）。
- 识别尝试每轮无条件执行一次（`34512`）。
- `canIdle = idleForCache && !shapePreviewSlot.held && !whiteboardWake.ready && !desktopJournalWake.ready`（`34853`）。
- 空闲等待：`WaitForWake`（保持、定时重试）或 `WaitDequeue` 加 `processCommandAndReconcile`（`34971`）。
- `PublishControlWake` 往队列里放一个空标记（`Draw3.ContactInput.cpp:434`）；队列非空时 `HasPendingWork` 为真（`:1429`），所以同一帧里“有待处理输入”成立、识别的空闲条件不成立。`WaitDequeue` 会取走标记；定时等待之后标记多留一轮。空标记在 `processCommand` 里还有副作用：确认、置 `presentationEvictionWake`、`sealPresentationContacts`、同步激光资源（`DC:27905`）。
- 建议：识别线程置 `recognitionWake.ready` 再 `PublishControlWake()`；绘制线程在识别尝试点之前换回标志并取走提案；`canIdle` 加上 `!recognitionWake.ready`；“因为忙而保留的提案”不要加进 `canIdle`，靠之后自然产生的帧重试。

## E. 启停

- 主机每次启动建一个 `DrawingController`，调用一次 `Run()`，在绘制线程上销毁；重启是新建控制器。
- 存储对象在 `environments_` 里，`Run` 退出时经 `ResetSlots()` 重置；`PagedInkStore` 析构时关闭并汇合。`DC:24051` 的注释要求唤醒上下文活得比 `ResetSlots` 久。
- 主机停止的顺序（`Draw3.Host.cpp:4849`）：关闭输入准入 → 排入退出保存屏障 → 停止输入生产者 → 唤醒 → 等“退出保存已准备” → 关闭桌面快照与放映存储 → 请求退出并唤醒 → 汇合。
- 绘制线程上，屏障在 `DC:32584` 处理（`ProcessPresentationExitBarrier`，`DC:1500`：置 `exitPrepared_`、做退出保存、确认）。之后循环继续跑，直到 `ExitRequested`。`CanvasCommandAllowedAfterExitBarrier`（`DC:1512`）是“屏障之后还允许什么”的现成判定。
- 致命路径：`captureGraphicsFatalExit`（`DC:29901`，开头是 `StopFatalInputConsumer`），在 `33679`、`33710`（之后跳出）与 `37308`（之后重新抛出）调用。
- 提前返回：`DC:24026`、`24035`（循环之前）、`33016`（平移历史测试）。
- 主循环整体在 `try` 里，三种处理分支都会重新抛出（`37282–37323`）；主机捕获 `Run` 的异常（`Host.cpp:4529`）。
- 汇合点：`Run` 里的守卫对象，覆盖所有离开路径。停止采集与落地的时刻：退出屏障处与 `captureGraphicsFatalExit` 的开头。
