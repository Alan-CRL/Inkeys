# 共用定格 Mag 的正式取帧与验证边界

## 当前范围与授权

原独立 Capture-Only/runtime lease 方案已删除，不得恢复。正式入口为 `Inkeys::Graphics::FreezeCapture`，复用原定格 Mag、窗口对、初始化和 readyPromise。2026-10-21 用户批准全部后续实施；本轮测试只能无窗口或完全不在屏幕显示的 HWND，禁止 Computer Use、显示测试内容和推前台。必要可见验收时停止，不自动 commit/push。

上一轮 `--freeze-mag-printwindow-test` 已证明实际原 Mag 在不登记 callback 的冷启动、静止和变化图案中能由 PrintWindow(2) 取图。它是可见诊断，当前轮不能直接运行；它位于 HWND owner，不是当前 MagnifierThread 正式读回的实屏证据。

## 线程、运行库与停止

- WindowService Overlay STA owner 保留 `PrepareMagnifierWindow -> Host/Child Created -> readyPromise`，初始化及窗口创建在同一原 owner。不另建 Mag HWND，不增加 MagInitialize、全局 lease 或 owner RPC。
- 原 `MagnifierThread` 串行执行正式 Capture 的 Begin/Update/Read/End 和普通 Freeze 事务。Coordinator 只增 timed wait/external wake；监督线程只持短状态锁，不操作 HWND/DIB/Mag，不运行消费者。
- Capture Start 必须在原窗口就绪、Freeze 不 active 且原 Freeze revision 已处理、旧占用完全排空后才接受。Freeze 请求先撤销 Capture 发布，原 worker 在当前 Read/回调自然返回并 Drain 后执行 Freeze。
- Stop 只撤销后续发布并唤醒，不在 UI 等待同步 PrintWindow 或已准入的回调。回调捕获对象必须 shared lifetime 保活，DIB 借用持续到该回调返回。旧 Read/回调/End 尚未返回时保持 occupied，禁止重启。
- 正常退出保持 `StopMagnifierCoordinator -> join 原 worker -> WindowService StopAndJoin`，由原 owner MagUninitialize。同步 PW 永久不返回时不能声称 join 有界，不强杀线程或提前释放资源。
- 异常 Host 销毁/Shutdown 通过 DisableWindowAccess 关门，不等待 PW；inFlight 时跳过 MagUninitialize、标记 runtime abandoned 并禁止后续初始化/捕获，保留至进程退出。此窄接口不能证明拦截 Windows 已开始的 Child 销毁，系统边界须明确保留。
- `magnificationCreateReady` 跨 owner/worker 读取必须 atomic。监督 stop callback 需在同一短状态锁内通知条件变量，避免检查谓词与 wait 之间丢通知。

## 公共接口与帧寿命

`Graphics/FreezeCapture.h` 提供 `Start(FrameCallback) -> {status, session}`、`Stop(StopReason)`、`GetSnapshot()`。Session/Backend 是无 HWND 的状态调度测试边界，不是第二套产品采样者。

Frame 为 top-down BGRA/alpha255 的借用 span，宽高/stride、真实 primaryBounds/sourceRect/workArea/displayGeneration、sourcePixelsPerPixelX/Y、steady_clock timestamp、session/递增 sequence、质量与统计均按值。span 只在同步回调内有效，不能留存。timestamp 为 Read 返回时刻，不能当作 compositor 最新帧完成凭据。

Snapshot 公布 ready/publishing/occupied/inFlight、session/sequence、固定几何、reason、quality、attempts/accepted/rejected/apiFailures/skipped/lateResults 和读回耗时。Start/Stop/截图失败不能伪造 accepted 或 completed。

## 几何、更新与图像

Start 从同一个 Display snapshot 固定主屏和 workArea，读取原 child client；当前支持主屏原点(0,0)及原 source/client 少一像素布局，不悄悄改定格窗口尺寸。每次 backend 操作核对原 HWND、Display generation/几何、系统主屏与 client，更新后核对实际 MagGetWindowSource；变化即结束，不在会话内重选。

**source/client 宽比不是缩放因子。** 后端通过 MagGetWindowTransform 检查完整 identity 矩阵，其他矩阵拒绝；此时 Frame 映射明确1:1。少一像素是原裁切边界，不能据此乘 sourceWidth/clientWidth。Tracker 的降采样按真实处理尺寸还原一次；Draw3 当前输入/stored/viewport 都是 client/canvas px，不能再除96/DPI。

Begin 复用原 PrepareHidden：先 alpha=0，再保留可绘制生命周期，不采用最小化、SW_HIDE 或屏外替代。Update 复用原 BuildCurrentFilterList 的角色窗口排除、固定 Source、Invalidate/Redraw；不宣称已经枚举未知同进程所有顶层窗。Read 用原 child 的 PrintWindow(2)/GdiFlush，不设置禁止捕获属性，不依赖 callback。

Analyze 至多64x64分布采样；近黑为 maxRGB<=2 的比例>=.995，最大RGB方差<2为低信息。暗纹理可有效，同图静止可持续有效；API成功、hash不变/变化、质量统计均不能替代完整像素、排除或真实内容更新的验证。

## 调度、失败与消费

目标50ms/20Hz，首次 Update 后等待800ms，有限重试100ms，稳定更新至读回等待10ms。只有一个 DIB，没有 FIFO；慢调用跳过错过时隙。该目标不是实测帧率，固定等待/Redraw/DwmFlush 不能保证最新整帧已完成。

Start 起5秒内必须 accepted F0；此后1秒无有效 accepted 结果就撤销。无效或API失败不能续期限；Pump 在提交前也检查期限。后续服务应同时观察 rejected 和 apiFailures 新计数/quality：Begin/Update失败只增加 apiFailures，不能只看 Read rejected 或等待超时。严重无效暂停，迟到结果不发布。

## 可选 callback 与历史诊断

上轮按用户要求动态解析并实际尝试 MagSetImageScalingCallback/MagGetImageScalingCallback，保存/恢复原值，只用于同步候选，图像仍取 PrintWindow。回调只做直通与计数，不保存系统借用图像、不等待、不输出日志。登记失败或不触发需有界等待，不关闭DWM，不增加Win7图像导出。原API废弃及DWM限制不能当成跳过实测的理由；本机触发/返回也不能当作所有系统最新整帧完成保证。正式路径不登记此回调，无callback可用是必要要求。

## 验证门槛与兼容

当前正式实现通过无 HWND fake backend 测试、完整 ARM64 solution 及 `--no-window`，顺序 check 修复 atomic/监督通知问题。具体证据见捕获任务 `research/production-capture.md` 与 `production-capture-check.md`。纯离线 Tracker 可以继续，不能把假图、上一轮 owner 读回或通过构建称为正式跨线程实屏验证。

必要的正式路径真实变化像素/排除/持续帧率/长期资源、普通 Freeze 前后、桌面穿透和墨迹跟随仍须单独验收。旧 Windows、触控/笔、锁屏、浏览器/Word/PDF等未测项须分别列明，不标全功能通过。功能门只限Win8.1+、非WOW64且Mag能力有效，不能提高全程序Win7系统门槛或增加不可用API硬导入。

实际构建用完整 InkeysRepo.sln Debug|ARM64、vswhere 定位 ARM64 原生 MSBuild，同一 PowerShell 规范 Path/PATH并禁 node reuse。sandbox MSVC C1902先核对正常宿主，不改工程/PDB/依赖绕过。保持原BOM/EOL，验证工程XML、diff、物理编码，新增定向测试纳入 `--no-window`。

参考：[PrintWindow](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-printwindow)、[MagSetWindowSource](https://learn.microsoft.com/en-us/windows/win32/api/magnification/nf-magnification-magsetwindowsource)、[MagSetWindowTransform](https://learn.microsoft.com/en-us/windows/win32/api/magnification/nf-magnification-magsetwindowtransform)、[MagSetImageScalingCallback](https://learn.microsoft.com/en-us/windows/win32/api/magnification/nf-magnification-magsetimagescalingcallback)。


## 实屏测试安全与证据边界（2026-10-22）

Default输入桌面名称、WTS Active、IsWindowVisible/Topmost和DWMWA_CLOAKED=0都不足证明专用图案实际可见。LockScreenBackstopFrame可在Default/Active条件下作为全屏更高层安全遮挡；发现后停止GUI，不提升到它之上、不隐藏/最小化/解锁。只允许用户手动解锁后重跑。必须用屏幕专用内容GT证明源画面可见，再评判Mag帧；仅蓝中心或WM_PAINT完成不能证明整个source。读回近黑但source屏幕GT未证实时，报告原始观测，不认定PW/Mag刷新/线程根因。owner-only PW、owner-only Flush与owner更新/重绘分别对照；未实际运行不能写通过。


## 真实路径检查点与取消验收（2026-10-22补充）

用户本轮允许专用可见GUI、原生操作和截图，禁止Computer Use；具体授权与当前锁屏停止见父任务research/live-test-authorization.md和validation-matrix.md。解锁后原共享Mag/原MagnifierThread正式路径无callback取得12帧，4阶段变化/静止与Bar覆盖排除、5张专用ROI逐像素均通过，详保存子任务research/live-capture-check.md。它只证明本机有限专用图案取帧，不能代替20轮启停、Freeze、墨迹/系统ACK、长期性能或其它OS。Read平均约71ms、短夹具约6.7次/s是当前观测，20Hz仍只是目标；前文不可见权限描述软件交付历史，不覆盖本轮新授权。

无hook测试在观察inFlight后调用Stop存在调度竞态，不能以“观察过在途”或取消前后accepted相等即声称撤销成功。实际Read撤销用例必须核对Stop时accepted为0、排空后仍0、本session回调增量0、lateResults至少1及Requested原因；先提交时标race-missed，排空后有界新session重试，耗尽记未覆盖/失败，不能进入成功汇总。lateResults含义以实际Session为准，不靠测试手写完成；跨session回调计数必须使用独立基线。热身后资源计数稳定也不能称初次初始化零泄漏，Freeze显示状态确认不能替代屏幕像素和真实产品ACK。

## 2026-10-23 只读调试观测

Frame 按值追加本次 Statistics 与真实 sampleInterval，Snapshot 追加 Read 开始/完成、最近 accepted sample、失败时间/阶段及可靠原生错误有效位；不改变调度与返回决定。qualityObserved 只在实际 Analyze 的 Read 成功结果旁设置，在原质量重置处清除，API 失败时不能把默认 Quality 当成实际分析结论。原 lastReadDuration 在 Backend.Read 返回后、Analyze 前结束，包含几何/PW/GdiFlush/alpha repair，不是纯 PW 耗时或 compositor 新鲜度保证。所有错误码只有对应 API 合同保证 last-error 时才有效。

本轮调试窗口和导出选择器沿原 BuildCurrentFilterList 的当前 HWND 校验加入排除；列表通过不替代真实覆盖像素测试。当前跨层有效性、所有权和本轮验证边界见 [scroll-follow-debug-window.md](scroll-follow-debug-window.md) 及调试窗口任务 validation.md。

## 2026-10-23 局部追踪：交付活性、过载周期与分段计时

本节补充本轮 visual-tracking 合同；前文描述的质量失败/调度旧行为以本节为准。LowInformation 图像仍交付消费者，Frame 保留原质量标记，statistics.lowInformation 独立计数；Capture accepted 只表示有效图像交付和采集活性，不代表位移可信。无效缓冲、近黑、API/几何错误沿用原保护。Tracker 自行决定低信息是否足以恢复或拒绝，不能由 Capture 预先把白页误判为读回故障。

每个采样周期以实际 Backend.Update 开始时刻计算，Update/稳定等待/Read/Analyze/同步消费者的时间全部计入周期。处理超时则立即开始下一次 Update，没有补跑积压帧或新增工作线程。首次800ms、稳定10ms等待未凭推测缩短；调整前仍需专用像素新鲜度对照。

分别记录 Update 总时长、其中 Redraw、PrintWindow、GdiFlush、像素整理、Analyze 及实际采样间隔；分段都有真实有效位，同一序号才可关联。Snapshot.failureQuality/failureQualityObserved 是 Quality 失败当时的副本，后续白帧或正常帧不能覆盖它；最近分析 quality 与原始失败 quality 必须分开显示，其他失败不能伪造质量分析。

用户在 visual-tracking 任务中已明确允许可见 GUI 和 Computer Use，覆盖早期仅无窗口的会话限制。安全界面 gate 仍需用户手动解锁，不得绕过。现有 Mag 顶层 Host 的 WGC 探针仅作有界设备试验，未通过完整像素/排除/新鲜度/Freeze 生命周期和帧率+50%、延迟-30%之前不能接入生产；不增加全程序 Windows 7 导入或门槛。


## 2026-10-24 排除窗口首帧预热

实屏独立原尺寸纹理 GT 证明：诊断窗在会话开始前可见时，第一次 PrintWindow 仍可能包含旧排除表面，第二次完整 Update/Read 已正确。提前提交过滤表并不能修复；不能以 Tracker 放宽、失败时更新参考或加长任意等待掩盖 F0 污染。

原 FreezeCaptureBackend 每次 Begin 重置 primed；首次成功 Read 标记 BackendResult.warmup，Session 仍核对几何、质量、启动期限和发布权，但有效预热帧不回调、不加 sequence/accepted、不续活性，也不记图像故障，单独累计 warmupReads。下一轮立即 Update，沿现有未首次交付时的100ms等待 Read，才允许建立 F0。无效缓冲/近黑/API错误保留原保护。Stop、在途借用、Drain、Mag/Freeze owner 与窗口寿命不变。

warmupReads 应在当前统计、帧快照和导出中明确可见。此规则由本机三次会话首两帧完整像素证据支持，不意味着 PrintWindow 已获得 compositor 时间戳，也不能替代其他系统的排除/新鲜度验收。

## 2026-12-09 第二版：回调取帧、半分辨率交付与调度

本节是当前合同。它取代前文三处：“正式路径不登记缩放回调”；“目标 50 ms/20 Hz、首次 Update 后等待 800 ms、稳定等待 10 ms”作为产品节拍；“Update 复用 Invalidate/Redraw”。普通定格、窗口所有权、Stop 与排空、首帧预热等其余条款保留。依据见任务 12-08-sfv2-b-capture-pipeline 的 research/。

后端：

- 三种：`CallbackHalf`（主路径）、`Callback`（1:1 回调）、`Readback`（PrintWindow 回读）。`Statistics::backendKind` 与 `BackendResult::kind` 如实上报本次用的是哪一种。
- `MagSetImageScalingCallback`、`MagGetImageScalingCallback` 用 GetProcAddress 动态查找，不增加硬导入；查不到就走回读。
- 回调在 Mag 窗口所属线程上、在 `MagSetWindowSource` 返回之前同步执行，显示窗口后的第一次设源就会触发。回调里不等待锁、不分配、不写日志；接收缓冲是静态寿命（系统自行重绘时也会触发回调）。
- **系统传给回调的窗口句柄不是 Mag 控件本身，而是它内部的子窗口（类名 MilMagnifierHwnd，父窗口是控件）。** 核对归属时两种都要认，父窗口用 `GetAncestor(window, GA_PARENT)` 取（`GetParent` 对顶层窗口返回的是所有者）。只认控件本身的话回调永远被拒收，每次会话都会悄悄退回回读——这个错误曾经存在，定向测试查不出来，只有实屏测试能发现。
- 回调只接收本会话子窗口、32 位格式、尺寸相符的画面；同格式同布局时按整行步长原样交还给系统（控件表面与未登记回调时一致）。
- 首轮设源后回调没有触发：本会话改用回读，之后不再切换。

半分辨率交付：

- 子窗口改为半尺寸，变换设为 0.5 倍。Frame 的 width/height 是交付尺寸，`sourcePixelsPerPixelX/Y` 为 2。前文“只接受 identity 矩阵”的检查改为按后端核对。
- 比例精确为 2，但系统的缩放核不是严格对齐的 2×2 均值：跨在颜色边界上的像素混合比例不同。逐像素核对只能比较落在同一色块内部的像素。
- 只有工作区裁剪缩半后不小于 160×120（Tracker 的最小输入）才选半分辨率，取整方式与业务层裁剪相同。
- 业务层把这样的帧交给 Tracker 时设置 `processingResolution`。

还原：

- 会话结束时撤销回调、把子窗口尺寸与变换还原。登记接口的返回值不可靠，以读回的当前值为准。
- 没还原成功的标记保留，并且属于登记时的那个子窗口。普通定格事务开始前调用 `EnsureRestored()` 再试；仍不成功，这一次定格按失败处理，不能把半尺寸或 0.5 倍的控件交给定格。子窗口已经销毁或被替换时丢弃标记，不能把旧状态套到新窗口上。

调度：

- `Session::Start` 接受 `Schedule{interval, settle, minimumGap}`。默认值保持 50 ms、10 ms、0（回读与测试）。
- 产品按主屏刷新率（限制在 30 到 120）给 interval，settle 为 0，minimumGap 为 4 ms：上一轮结束到下一轮开始之间至少留出这段空隙，让窗口所属线程处理别的消息。会话期间 `timeBeginPeriod(1)`。
- 回调后端不再同步重绘；探针证实设源之后的画面即为最新。回读后端仍然 Invalidate。
- 首帧预热规则不变。预热帧之后同样留出 minimumGap。

实测与边界（不得外推）：

- 内屏 2880×1920、60 Hz，独立探针：1:1 回调只能到 30 Hz；0.5 倍时 55 到 58 Hz，窗口所属线程的消息延迟 P95 约 12 到 19 ms。
- 外接 1920×1080、75 Hz，产品进程实屏测试（Debug 构建，不含 Tracker）：交付 59.4 帧/秒，设源中位 6.2 ms；21 次会话结束后回调与布局都已还原；与普通定格的交接通过。
- 实屏测试没有整体通过：20 轮启停后的资源计数一项失败（GDI 不变，USER 在 60 与 61 之间来回，无逐轮增长，原因未查清），它之后的子测试没有执行。强制回读、强制 1:1 回调两种后端没有在实屏上跑过。
- 环境变量 `INKEYS_SCROLL_FOLLOW_CAPTURE_BACKEND`（readback 或 callback）只在内部测试构建里生效；`INKEYS_SCROLL_FOLLOW_CAPTURE_EXPECT` 让实屏测试逐帧核对后端。
- 实屏测试夹具自己创建 Mag 窗口、不经过产品启动流程，须自行声明定格开关要求的“放大 API 可用”标志并在结束时还原。
