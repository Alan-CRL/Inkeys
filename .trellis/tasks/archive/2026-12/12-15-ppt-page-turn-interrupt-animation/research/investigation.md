# 调查：PPT 动画播放中翻页无法打断（Inkeys2 20261019a 对比 Inkeys3）

- 日期：2026-12-15
- 范围：只读代码与既有实测记录；未改产品代码，未运行 Office、构建或 GUI。
- 代码基准：Inkeys3 `refactoring/draw` `5915f63d`；Inkeys2 `D:\Project\Inkeys\Repo\Inkeys2`，分支 `inkeys2-final` `3bfc8cfc`（Prepare to publish 20261019a）。
- 现象（用户实测）：放映中某个动画正在播放时，点 Inkeys3 翻页控件的“下一页”，动画不会被打断，翻页控件一直显示等待，动画播完后才翻页（或没有反应）。同一份 PPT 在 Inkeys2 1019a 上点下一页会立即打断动画。

## 1. 两边的翻页链路

### Inkeys2 1019a：按下即在 UI 线程直接调用 Office

- 翻页控件消息处理（`智绘教/IdtPlug-in.cpp:3553` 等多处）直接调用 `NextPptSlides(currentPage)`（`智绘教/IdtPlug-in.cpp:548`）。
- `NextPptSlides` 直接调 `pptCom->NextSlideShow(check)`；PptCOM 在**调用方线程**上执行（`PptCOM/PptCOM.cs:1512-1569`）：
  1. 预检 `GetCurrentSlideIndex(pptSlideShowWindow)`（View、Slide、SlideIndex 三次读取 + 两次释放）；
  2. `pptSlideShowWindow.View.Next()`。
- 没有任何锁、队列或在途门：监测线程（每 500 ms 轮询一次，`PptCOM.cs:1285`）在做什么都不影响翻页调用；连按几次就调用几次。
- 每次按下约 7 次跨进程往返（预检 5 次 + View + Next）。

### Inkeys3：按下 → 原生业务队列 → PptCOM 唯一 owner 邮箱

1. 翻页控件回调 `QueuePptUiBusinessCommand(Next)`（`Inkeys/IdtPlug-in.cpp:1612-1613`）。
   - **在途门**：`pptUiPageCommandOutstanding` 已为真时，新的翻页按下被直接丢弃，只记一条 `native-discard outstanding`（`IdtPlug-in.cpp:168-178`）。该标志直到业务线程完成这次命令才清除（`IdtPlug-in.cpp:1686-1691`）。
   - 同时发布“等待”状态，翻页控件显示加载环（`PublishNavigationWaiting`，`IdtPlug-in.cpp:226-229`）。
2. 业务线程 `PPTLinkageMain` 串行取命令（`IdtPlug-in.cpp:1648-1709`）→ `DispatchPptFocusBusinessAction` → `NextPptSlides`（`IdtPlug-in.cpp:659-683`）→ `pptCom->NextSlideShow(false)`。
3. PptCOM `NextSlideShow` → `RequestOwnerCommand`（`PptCOM/PptCOM.cs:1846-1884`）：在调用时刻捕获场次戳记 `slideShowSession.Capture()`，放进 owner 邮箱，**最多等 2000 ms**；超时且尚未开始则作废。
4. 唯一 owner 线程 `PptComService` 循环（`PptCOM.cs:1503-1555`）只在固定检查点处理邮箱：
   - 有观察提示（`showObservationPending`）时，先做完整 `ObserveBoundShow` 再处理邮箱；
   - 然后做描述符刷新 `RefreshPresentationDescriptorIfNeeded`，再处理邮箱；
   - 每 500 ms 的慢维护：`MaintainBinding`（ROT 扫描，可让出一次）→ 完整 Observe → 邮箱 → 描述符 → 邮箱 → 批注工具刷新 → 邮箱。
5. owner 执行 `ExecuteOwnerCommandCore`（`PptCOM.cs:1911-1969`）：
   - 请求戳记的 generation 与当前不一致就直接返回 0（`:1913-1914`），**按下被静默丢弃**；
   - 预检 `GetCurrentSlideIndex`（5 次往返），`polling == 1` 时再原样读一遍（`:1938-1942`）；
   - 取 View、再次核对戳记（`:1950-1953`）、`Invoke Next`、释放 View；
   - 最后**自己置观察提示并请求描述符刷新**（`:1963-1964`），所以每次翻页之后 owner 必定接着做一轮完整 Observe + 描述符读取。

## 2. 关键事实：PowerPoint 播放动画时，每次 COM 往返都很慢

10-30 任务（`archive/2026-11/10-30-ppt-gif-mouse-navigation-stutter`）在有动态 GIF 的页上实测过 owner 各子步骤（`research/observe-substage-results-20261101.md`）：

| 操作 | 耗时 ms |
| --- | ---: |
| ActivePresentation | 16.5 |
| SlideShowWindow | 16.2 |
| View 释放 | 15.7 |
| HWND 解析 | 16.1 |
| View 取得 | 62.1 |
| View.State | 93.9 |
| 当前 Slide/SlideIndex 一组（取得 + 读取 + 释放） | 187.1 |
| Slides 总页数一组 | 187.4 |
| 完整 Observe 合计 | 782 |

即 Office 在播动画时，每次跨进程往返（包括 `ReleaseComObject` 的远程释放）至少约一帧（16 ms），常见 60 ms 以上。同一报告与 `observe-navigation-next-design-20261101.md` 记录的翻页请求：邮箱排队 250–1500 ms、owner 执行 110–400 ms（其中预检 250 ms、View 62 ms、Invoke 84 ms），端到端 0.9–1.6 s。该任务按用户决定于 2026-11-01 收尾，收尾记录（`research/closeout-20261101.md`）明确保留“约 1 秒命令长尾、完整 Observe 排队”未解决。

## 3. 结论：Inkeys3 为什么打断不了动画

按影响从大到小：

### M1（主因）owner 串行：翻页排在“上一次翻页之后的观察”后面

- 第一次按下：Next 执行后动画开始播放；owner 随即按 `:1963-1964` 做完整 Observe（约 13 次往返）+ 描述符快速读取（约 11 次往返）+ Caption（1 次），翻到新幻灯片时 Office 的 `SlideShowNextSlide` 事件还会再触发一轮。动画期间每次往返 16–60 ms，这一串要 0.4–1.5 s。
- 第二次按下（想打断正在播的动画）只能在邮箱里等这一串做完；轮到它时，它自己还要 8 次往返（0.1–0.5 s）。合起来往往已经超过动画时长，于是看起来“一直等待，动画播完才翻”。
- Inkeys2 的同一次按下直接在另一线程发出 7 次往返（约 0.1–0.4 s），不等监测线程，落在动画播放期间，PowerPoint 就把当前动画直接跳到结束。
- 这不是“某个 COM 属性特别慢”：两边每次往返的代价相同，差别在于 Inkeys3 把翻页排在 20 多次非必要往返之后。

### M2 原生在途门：等待期间再按会被丢弃

第一次命令在 owner 那里排队或执行的整段时间里，`pptUiPageCommandOutstanding` 为真，这期间所有翻页按下都被丢弃（`IdtPlug-in.cpp:173-178`）。用户看到加载环一直在、再按也没反应，与“一直处于等待中”吻合。Inkeys2 没有这道门。

### M3 场次戳记：与换页事件赛跑时按下被静默作废

请求在 `NextSlideShow` 调用时捕获戳记；执行前只要 generation 变了就返回 0（`PptCOM.cs:1913-1914`、`:1953`）。`SlideShowNextSlide`（DISPID 2013）、Begin、End 事件都会 `PageChanged()` 让 generation 加一（`PptCOM.cs:881-906`，`SlideShowSession.cs:140-143`）。动画期间事件回调和 owner 都慢，排队时间长，前一次翻页的换页事件晚到时，后一次按下会被当作过期丢掉，界面上表现为等了一会儿什么也没发生。邮箱等待超过 2000 ms 未开始时同样作废（`SlideShowSession.cs:260-278`）。

### 次要：命令本身的往返偏多

预检与执行各自取一次 View，`polling == 1` 时预检连读两遍，每次释放也是一次往返。Inkeys2 的结构相同（也读两遍），所以这不是与 1019a 的主要差异，但在 Office 忙时每省一次就是 16–60 ms。

### 已排除

- 翻页控件在等待期间并未禁用输入（`PageControl.cpp:976-1015` 的 `InvokeDirection` 不看等待状态；`interactive` 只在恢复/失败与调试延迟时置假）。
- `RequestShapeEditorFocusLoss()` 只发布一条动作，不等待（`Draw3.Product.cpp:69-78`）。
- 两边 COM 线程模型相同（主线程 `COINIT_MULTITHREADED`，PptCOM 运行在 MTA），没有 message filter 或 STA 泵消息差异。
- 预检读取的属性两边一致（View → Slide → SlideIndex）。

### 尚未实测确认的部分

- 本次没有在“点击触发的动画播放中再按下一页”这一具体场景采样；M1 的量级来自 10-30 的 GIF 页数据。M2、M3 各自占多大比重需要一次采样区分（见 §5）。
- 没有验证 PowerPoint 对 `View.Next()` 在动画中途的处理细节（立即完成当前动画还是直接进入下一步），只依据用户“Inkeys2 能打断”的实测。

## 4. 修复方向

约束：规范 `ppt-interop/com-contract.md:54` 与 `native-session-ui3.md:21` 规定 Office 对象只由唯一 owner 读取与执行命令、每次取得必须确定性释放。以下方向都保持这一点，不回到 Inkeys2 的“任意线程直接调用”。

### A（推荐，主修）翻页优先于非必要的观察与维护

- 邮箱队首是 Next/Previous 时，owner 先执行它，再做观察、描述符、批注工具与 ROT；
- 在 Observe、描述符读取、批注工具刷新的各次往返之间加检查点：发现排队的翻页，就在释放完已取得的临时对象后中止这一轮（不提交半截结果），先执行翻页，之后从头重做观察；
- 一次只提前一条翻页（保持 FIFO，不把 ExitShow、View 等一起提前）；提前执行后必须至少完成一次完整观察，避免连续翻页饿死页面刷新。

这改变了现行合同“有观察提示时先观察再处理邮箱”。10-30 的设计稿（`observe-navigation-next-design-20261101.md` §3–§5）已列出安全边界，需要在本任务 design 里明确：

- 翻页仍是对象定向命令：只对 owner 持有的放映窗口取 View、执行前核对场次；结束页保护（预检）保留；
- 提前执行前，先把页状态发布为“待定”（Unknown/Pending），让原生暂停旧页墨迹输入，直到命令后的新鲜观察与 Present/UI 确认完成。不能让 Office 已翻页、Inkeys 仍把旧页当 Valid 写墨迹的窗口变长；
- 轮询模式（无事件）、换窗、换文稿、Count=0 等分支仍走原完整观察。

预期效果：第二次按下的等待从“一整轮观察”降到“当前这一次往返结束”（约 16–60 ms）加命令本身的往返，与 Inkeys2 同一量级。

### B（建议同做，低风险）减少命令自身的往返

- 预检与执行共用一次 View 取得：View → Slide → SlideIndex → 释放 Slide → Next → 释放 View，8 次降到 6 次；
- `polling == 1` 分支不再紧接着重复同一个读取；
- 语义不变：结束页仍不翻、忙时仍失败。

### C（需用户决定）等待期间的再次按下

现状是丢弃。可选：

1. 保持丢弃（A 生效后等待通常很短）；
2. 等待期间最多再记一次同方向按下，命令完成后补发（Inkeys2 是每按一次发一次）；
3. 累计次数，按次补发（最接近 Inkeys2，但 Office 很慢时可能连翻多页）。

推荐 2。

### D（需用户决定）换页事件导致的戳记作废

Next/Previous 是相对命令。可选：

1. 保持现状（generation 变了就丢弃）；
2. 对 Next/Previous 只核对场次（`Matches(session)`）与绑定，不因同场换页事件作废；Begin/End、换窗、换文稿仍会改变场次，照旧拒绝。

推荐 2：同一场放映里，用户按“下一页”就应该从 Office 当前位置往后走，这也是 Inkeys2 的行为。

### 不建议

- 恢复 Inkeys2 的“任意线程直接调用 Office”：违反唯一 owner 与确定性释放合同，与 owner 的 `FullCleanup` 存在释放后使用的竞争。
- 用模拟键盘消息替代 COM 翻页（10-30 已列为 Out of Scope）。
- 删掉结束页预检：会改变结束页确认流程。

## 5. 建议的确认采样（可选，A 开工前或开工后对比用）

仓库已有现成工具：`Scripts/Start-PptNavigationDiagnostic.cmd`（开启 `INKEYS_PPT_PERF=1` 等诊断后启动 Debug ARM64 Inkeys），采集后用 `Scripts/analyze-ppt-navigation.py` 分析。复现步骤：

1. 准备一页带较长（≥2 s）点击动画或进入动画的 PPT；
2. 放映，按一次下一页触发动画，动画播放中立刻再按一次（重复 5 次以上）；
3. 也在 Inkeys2 1019a 上做同样操作，主观记录是否打断。

分析时看每个请求的 `native-discard outstanding`（M2）、`mailbox-wait` 与其间的 Observe/descriptor 区段（M1）、owner 结果 0 即戳记作废（M3）。A 实施后用同一份 PPT、同样步骤对比。

## 6. 相关文件

- `Inkeys/IdtPlug-in.cpp`：业务队列、在途门、`NextPptSlides`、`DispatchPptFocusBusinessAction`。
- `PptCOM/PptCOM.cs`：`RequestOwnerCommand`、`ExecuteOwnerCommandCore`、`PptComService` 循环、事件处理、描述符刷新。
- `PptCOM/SlideShowSession.cs`：场次戳记、owner 邮箱。
- `PptCOM/PresentationDescriptor.cs`：快速/完整描述符读取。
- `PptCOM.Tests/ManagedCompatibilityTests.cs`：owner 邮箱与顺序的既有测试夹具。
- 规范：`.trellis/spec/ppt-interop/com-contract.md`、`.trellis/spec/ppt-interop/native-session-ui3.md`。
- 既有调查：`.trellis/tasks/archive/2026-11/10-30-ppt-gif-mouse-navigation-stutter/`。

## 7. 用户第二轮方向（2026-12-15）

用户不采用 §4 的“owner 内翻页优先 + 检查点”方案，改为回到 Inkeys2 式直连：结束放映页可绘制，不再拦截退出，去掉结束页预检与 `polling`；只防墨迹错页；顺带删多余内容，dynamic 逐笔释放。§4 的 C、D 两项随之消解（翻页不进邮箱，不再有戳记作废；在途门保留作限速）。新方案见 `design.md`。

补充核对（供 design 使用）：

- owner 替换/释放放映窗口 RCW 只有三处：`FullCleanup`、Observe 的 Count=0 与换窗安装；直连只需与这三处互斥。
- ROT 让出（`DeferRotScan` 11 处检查点、`CanDeferRotDiscovery`、`HasPendingNavigationRequests`）只为“翻页在邮箱里时让 ROT 让路”而存在，翻页移出后恒为假。
- `DiagnoseComStatus()` 从未被调用。
- 原生把描述符状态 TransientBusy 视为“同场 busy”：不作基础控制、只暂停墨迹输入、保留画布与页码，raw 页码不变时后续翻页照常派发（`PptSession.cpp:19-21`，`IdtPlug-in.cpp:1407-1415`、`:1532-1538`、`:850-853`）。若待定状态保留基础控制，原生会走撤销墨迹目标、页码置 -1 的分支，因此待定必须用 TransientBusy 形状。
- PowerPoint 在切换到下一张幻灯片之前触发 `SlideShowNextSlide`，只推进动画时不触发，适合作为“页面待定”的信号。
