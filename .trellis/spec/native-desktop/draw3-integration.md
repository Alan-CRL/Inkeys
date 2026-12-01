# Draw3 集成规范

## 来源与文件边界

- 来源快照：D:/Project/Inkeys/inkStrokeModelerTest/Inkeys3-Draw3@8d045298eaaac76f752b4f8b5f3303b3520e50b7；不嵌套源.git。2026-10-12阶段1获批，仅调整Modeler/Abseil构建归属，算法及产品几何不变。
- Draw3产品源在Inkeys/Inkeys/Drawing/Draw3；Modeler运行源唯一存放于Inkeys/additional/ink_stroke_modeler；Abseil通过vcpkg同包头/库消费，Inkeys/additional/absl保留旧.0头用于回退。
- Inkeys/resource.h/Inkeys.rc保留资源301-304及现有shader嵌入链。
- 产品不编译demo入口、独立测试窗口、window_performance_hud或Abseil.cc。共享清单保留13个未修改上游Modeler运行.cc；2026-10-12阶段2授权新增独立terminal_tail_reconstructor本地扩展TU，不隐式接入产品；排除GMock type_matchers.cc和测试/fuzz源码。

## Scenario: 固定版本 Ink Stroke Modeler 与 vcpkg Abseil ABI

### 1. Scope / Trigger
修改Ink prediction、vendor源/头、共享MSBuild清单、vcpkg依赖或CRT时应用此合同。阶段1证据归10-12-modeler-source-build-baseline，配置存在不代表验收。

### 2. Signatures
- vcpkg.json精确override Abseil20250512.1#0，保留原baseline与其他版本。
- 三个static-v143 triplet仅给Abseil设置C++20/REQUIRED，MSBuild三消费者统一VcpkgConfiguration=Release。
- Modeler13个传统TU共享清单/canonical Modeler头；Abseil头与静态库来自同一vcpkg installed包，旧merge/.0头只作独立对照/整套回退。

### 3. Contracts
- active vcpkg Abseil include优先于保留的vendor .0头；实际patch版本、std string_view/ordering、lts_20250512、MT/NDEBUG/iterator0与库一致，不混用版本。
- 不手工合并/复制Abseil库或拆旧merge；记录包source/port/toolchain/flags/hash/machine/CRT/namespace，无Modeler定义。
- 业务Debug保持原调试/优化合同；仅共享清单标记的Modeler TU（13个上游源及阶段2独立扩展）保持旧MinSizeRel /O1 /Ob1、/MT、NDEBUG、C++20、/fp:precise、EH/RTTI，PCH/模块扫描关闭。运行期obj更新用逐项marker限制，不能改变业务cpp/cppm obj。
- Abseil使用vcpkg标准Release优化，须对照验收；其他依赖/SDK/toolset不升级。
- triplet文件hash参与所有包缓存，首次可重建同版本依赖；改变依赖设置前检查空间，不以cache失效为由改版本。
- 源码Modeler与旧merge不能混链；Update追加、Predict非修改、Save/Restore、参数和几何接纳保持。

### 4. Validation & Error Matrix
| 条件 | 必需结果 |
|---|---|
| package或13cc缺失 | 构建失败，不静默回旧merge |
| MTd/_DEBUG/iterator不匹配 | ABI错误，不忽略LNK2038 |
| 头与库版本/ABI不同 | 同包配套并完整Rebuild |
| 回放字段差异 | 仅声明的.0→.1依赖版本metadata可不同；语义全部bit exact |
| 可重复且超噪声退化 | 阶段1不通过，不调算法掩盖 |

### 5. Good / Base / Bad Cases
- Good：13TU独立优化、vcpkg同包Release头/库、业务flags保持，完整Rebuild/回放/性能通过。
- Base：三架构共享源码，各自对应installed包。
- Bad：vendor.0头+.1库、源码+merge混链、整工程MTd、旧obj复用。

### 6. Tests Required
- InkeysRepo.sln Debug ARM64完整Rebuild，补三架构Release；demo/test既有solution。
- 切换前独立旧EXE；--modeler-replay精确状态/计数/时间/全部Result，--modeler-benchmark 30轮交替。
- 计时在无构建干扰时执行；reset为完成Up后64次无参Reset批次均摊，不能据此推断Reset(params)/新Down初始化成本。
- 来源/实际include/flags、三架构ABI与x86/x64静态imports，旧头/库hash保持。
- Headless --no-window保持MTd且不消费Abseil。GUI/D3D/Win7真机本阶段不执行。

### 7. Wrong vs Correct
Wrong：Debug MTd + MT包，vendor旧头混新库，源码和merge同时链接。
Correct：同包Abseil头/库、MT/NDEBUG/iterator0/std别名、13TU独立优化、严格旧/新对照。

共享props中运行期metadata更新必须逐项限制 `InkStrokeModelerRuntime=true`；不要在Target内用 `ClCompile Update="@(InkStrokeModelerSource)"` 假定已限制范围，否则业务cpp/cppm可能共用obj。实际vcpkg properties/imports先于ItemDefinition求值，installed路径需用getItem及CL.read双重确认。

## 窗口与所有权

- `WindowService` 是 `WindowRole::Drawpad` 与 `WindowRole::DrawpadPresentation` HWND 的唯一创建、显示、隐藏和销毁者。Draw3 只把主 Drawpad 交给 `AttachExternal(HWND, callbacks)`；辅助窗不得绑定 RTS、WndProc mailbox、document 或第二套 Host。
- Draw3 不创建/销毁顶层窗口，不修改标题、owner 或 Z 序；样式和 `Primary/Presentation/Hidden` 可见性变化必须通过 Window Service 的 owner-thread 命令完成。
- owner 层级保持 `MagnifierHost -> Freeze -> DrawpadPresentation -> Drawpad -> PPT/Bar`，使 PPT/Bar 通过传递 Owner 关系始终高于两套画布表面。Drawpad 仍是顶层 owned popup，不是 `WS_CHILD`。Draw3 presenter 不得调用 `SetWindowPos`、`SetParent` 或直接改 owner；`SetBounds(Drawpad)` 必须同步两窗。

## Scenario: 产品 RTS 注册前置顶准备

### 1. Scope / Trigger

产品首次启动或 DComp 失败后重建 ULW HWND 链时适用。历史 Inkeys2 在 0c0aaf0e99a4 / 649de99daecc 保留根置顶先于 RTS 创建的经验合同；不将该经验写成微软 API 强制要求。

### 2. Signatures

`IdtMain.cpp` 私有 `bool PrepareDraw3WindowTopmost(Window::Service&, HWND drawpad, const char* phase)`；复用公开 `RequestTopmostRefresh()`、`Handle()`、`OverlayRoot()`，不改变 Host/Window 公共接口。

### 3. Contracts

- 每次 `StartDraw3ProductWithFallback` 的 `StartProduct` 前准备，phase 为 initial 或 rebuilt-ulw；后者只在旧 Host/窗口清理并完成新链创建后执行。
- 桌面策略必须允许 topmost 且非 Whiteboard；只通过 Window Service 同步刷新根，Mag 缺失时 Freeze 为根，不显示/激活或单独置顶画布/主栏。
- 检查 root、Freeze、DrawpadPresentation、Drawpad 的有效句柄、直接 GW_OWNER、实际 WS_EX_TOPMOST 和刷新前后身份；策略 true 和 API 成功都不能代替 HWND 事实。
- 初次准备失败立即返回，不能误进 DComp 回退；新链准备失败也不启动 Host/RTS。启动根刷新最多等待 5 秒；超时队列命令不再执行，准备失败在日志和 join 前建立既有退出监督。准备成功后才创建该次 Host cleanup scope，保留原失败监督。
- 首帧后的 Preview observer/InitialTopmostRefresh 及周期刷新、白板 NOTOPMOST 保留。日志每次准备一次，含阶段、角色、原因和 HWND/owner/exstyle/read error；服务调用错误由 owner thread 捕获，不从调用线程读取陈旧 GetLastError。

### 4. Validation & Error Matrix

root/策略/句柄/owner/实际 topmost 不符、刷新失败、读取样式失败或身份变化 → 返回 false，不调用该次 StartProduct。Mag 未创建但 Freeze 为有效无 owner 根 → 允许。成功 → 返回 true，随后才初始化 RTS。

### 5. Good / Base / Bad Cases

Good：初代及重建代都完成准备再初始化 RTS；Base：Mag 缺失仍以 Freeze 抬升整链；Bad：只在首帧后刷新，或 prepare && StartProduct 失败统一进入 DComp 回退。

### 6. Tests Required

静态核对两处 gate、回退/清理边界和无激活合同，完整 Solution Debug|ARM64 与 `InkeysHeadlessTests --no-window`。后者不验证真实 HWND/RTS/Z 序；真实窗口/笔输入和白板行为须另按授权验证，不能将编译或属性检查认作视觉证明。

### 7. Wrong vs Correct

Wrong：只等 RtsReady/首帧后刷新；Correct：每代窗口准备失败直接返回，成功后调用 StartProduct，保留后置恢复。实际 Windows/RTS 系统内部因果仍需故障现场证据。

## 设备与线程

- Draw3 独立创建 D3D11.1 设备、context、DXGI factory、交换链和呈现资源；按启动快照 RenderAcceleration 选设备：自动 = hardware-first/WARP-fallback，硬件加速 = 只用硬件、失败不回退 WARP，软件加速 = 直接 WARP；设备丢失恢复复用同一快照（`allowWarpFallback`）。禁止引用 `Inkeys.UI.RenderPipeline` 的设备。
- 硬件尝试按启动快照 AdapterPreference（`GraphicsAdapterPreference`）选适配器（2026-11-21；2026-11-22 自动档恢复原逻辑）：自动档不枚举，直接 `D3D11CreateDevice(nullptr, HARDWARE)`（即 DXGI 0 号，随用户在系统/驱动中选的高性能档位变化），失败即按 RenderAcceleration 回退 WARP，与引入偏好前完全一致——Optimus 实测（GT 630M 未接显示器）每帧跨卡拷贝到核显再合成，帧率与延迟均不如 i5-2450M 上的 WARP，故自动不再尝试其他显卡。优先核显/独显：每次初始化/设备丢失重建都新建 `IDXGIFactory1` 重新 `EnumAdapters1`，跳过软件适配器；`OrderGraphicsAdapters` 给出顺序（该类在前、另一类在后，类内保持枚举顺序；自动只返回 0 号，生产路径不经过），逐个 `D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, …)`（11_1,11_0；Win7 `E_INVALIDARG` 时改 11_0），第一个成功即用；枚举为空时退回 `D3D11CreateDevice(nullptr, HARDWARE)`。分类 `ClassifyGraphicsAdapter`：D3DKMT 混合显卡标志优先（Win8+，`D3DKMTOpenAdapterFromLuid` + `KMTQAITYPE_ADAPTERTYPE`），否则独占显存 ≤ 512 MiB 为核显。手选档每次失败记 `[Draw3Diag][device] ... adapter=#i "名称" vendor/device/dedicatedMiB/kind(memory|hybrid)` Warn，成功始终记一行 Info `[Draw3Diag][adapter] preference=… candidates=N selected=… featureLevel=…`；自动档沿用原 `[Draw3Diag][device]` 记录。纯函数由 `--draw3-device-policy-test` 覆盖。已知限制：手选到未接显示器的适配器（如 Optimus 独显）时，Win7Dwm/DComp 的 HWND 交换链需由驱动/系统完成跨适配器呈现，开销大；ULW 改为 GPU 回读，不依赖跨卡呈现但仍需等 GPU 完成。UI3 `RenderPipeline` 目前固定 WARP（未调用 `PrepareBackend(Hardware)`），不受此偏好影响。
- Hardware 与 WARP 都可落在 FL11.0；这不保证动态 SRV 的 `WRITE_NO_OVERWRITE`。除实际 Hardware adapter VendorId=0x1D17 且启动 EnableZhaoxinCompatibility=true 时大结构化资源使用 DEFAULT 局部更新外，动态路径的生产 renderer 必须在当前设备上查 `D3D11_OPTIONS::MapNoOverwriteOnDynamicBufferSRV`，不支持或查询失败时普通笔与 Shape 逐批 DISCARD 且 buffer offset 为零；支持设备保留环形路径。此上传门禁与 presenter 的交换链/离屏目标选择独立，不能为修一项而替换呈现方式。
- UI 线程只向 bridge 发布不可变快照和命令；renderer、document、history、RTS 消费只在 Draw3 绘制线程进行。
- 进程只允许一套 Draw3 Host、绘制线程及选定的 RTS 或 Win32Mouse 输入 producer；Desktop、Whiteboard 及每个 `PresentationKey` 的 document/history 是该绘制线程独占的独立 slot。辅助 HWND 仅是同一最终 backbuffer 的 presentation target。退出先关闭绘制准入并预约最终保存命令，停止并排空选定输入 producer，再唤醒绘制线程、执行最终保存屏障并排空 worker、释放双 presenter/设备，最后由 Window Service 销毁两窗。
- `DrawingControllerRuntimeObserver::drawingActivityChanged` 只按全部 physical contact 的聚合值发布 `0→1/1→0`；每个命令消费边界与帧末复核，避免 Down 后提前 `continue` 漏报。Host 通过独立 `HostRuntimeCallbacks` 注入产品通知、再次去重，并在 Run 正常返回、异常或 stop/join 后补发一次 false；Draw3 核心不得直接依赖 Bar。

## 样式与透明度

- 主 Drawpad 固定不带选择语义的 `WS_EX_TRANSPARENT`；只有 `ShouldPreconfigureNoRedirectionBitmap()` 能力探测通过时才在创建前预置 `WS_EX_NOREDIRECTIONBITMAP`，随后按主 presenter 模式切换 `WS_EX_NOREDIRECTIONBITMAP`/`WS_EX_LAYERED`。
- `DrawpadPresentation` 出生即固定包含 `WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW`，运行期不得清除或借其承载输入。
- DComp 清除 `WS_EX_LAYERED`；ULW 设置 `WS_EX_LAYERED` 并清除 `WS_EX_NOREDIRECTIONBITMAP`。手选 Win7Dwm 使用普通重定向 HWND 和小区域 blur-behind，整窗扩展玻璃保持禁用。
- ULW 必须提交 premultiplied-alpha、top-down 32-bit DIB 和 dirty rect；未绘制像素的 alpha 为零，禁止整窗不透明更新遮挡下层窗口。

Windows 对创建时带 `WS_EX_NOREDIRECTIONBITMAP` 且已经绑定过 DComp target 的主 HWND 可能拒绝后续清除该位（`ERROR_INVALID_PARAMETER`）。Window Service 必须写后读取并核对真实样式。若产品 DComp 启动失败，必须在首帧显示和 Setting 初始化前停止 Draw3 与整条隐藏窗口链，再顺序重建 legacy-compatible 主 Drawpad 及其 presentation-only 前置表面；新 Host 禁用 DComp 并只尝试 ULW。自动在 Win7 上（低于 6.2，会尝试 Win7Dwm）与手选 Win7Dwm 一样启用该重建重试（2026-11-21 阶段 A2）。两个主 Drawpad generation 不得同时存在，但同一 generation 必须包含长期待命的 presentation-only 前置表面。

## 功能边界

桥接工具固定为 Pen、HardPen、Highlighter、FixedEraser、SpeedEraser、Laser、SolidLine、DashedLine、OutlineRectangle、FilledRectangle。清屏、撤销/重做、页面切换、Desktop UInk 自动保存及当前进程内的 PPT UInk 自动保存/恢复已接入；手动保存、跨进程 PPT 恢复/冲突交互、超级恢复、自动直线拉直和输入测试仍保留 `Unsupported/NotReady` 空接口并隐藏产品入口。保留 Draw3 速度橡皮、固定橡皮及 `SpeedEraserOcController`；仅删除旧 Draw2 压感橡皮实现和设置入口。

Whiteboard 的独立保存、按页冷热状态与冷读撤回语义见 [whiteboard.md](whiteboard.md)，存储合同见 [uink-storage.md](uink-storage.md)。其保存不读取 Desktop 开关；白板与 PPT 共用按页追加服务，但 PPT 按 lane 批量冷读、页常驻。

## Scenario: Desktop 墨迹快照与退出屏障

### 1. Scope / Trigger

修改 Draw3 workspace、Desktop Clear/Redo Clear/正常退出、`config.Drawing.AutoSave.Enable`、Desktop 快照保存与跨 Clear 恢复、Host/controller/worker 生命周期时必须应用本合同。Whiteboard 与 PPT 不读取 Desktop 开关；文件格式、发布与读取容错见 [uink-storage.md](uink-storage.md)。2026-11-26 起取代旧的 `DesktopAutoSaveService`、日索引与命名 mutex。

### 2. Signatures

- `Bridge::Workspace { Desktop, Whiteboard, Presentation }`。
- `DesktopInkSnapshots::{Save, Load, Take, Close}`（Host 持有）；回执带请求身份、`publishedPath` 与降级标记。
- `Bridge::CommandType::PrepareExitAutoSave` / `CanvasCommandType::PrepareExitAutoSave`。
- 产品根：`<exe>\Inkeys\Save\Ink`；文件 `desktop\YYYY-MM-DD\HHmmssfff_<请求GUID前8位>[_n].uink`。

### 3. Contracts

- 保存只接受 `Desktop + 开关开启 + 当前页非空`；活动桌面与停放桌面（PPT/白板活动时的 `desktopSlot`）、故障封笔沿用同一资格。Desktop slot 与 Whiteboard/PPT slot 独立。
- Clear 与 Redo Clear：Clear 前用 `CaptureCanvasTail` 截取一次，CPU Clear 成功后才提交保存；文件只含被清空的当前区间（单页、隐式 Workspace/Device、不含 Clear）。退出写当前区间。不做任何修正。
- 每次有效 Clear 替换最近恢复点。保存回执可见前释放快照引用；成功回执按请求身份登记实际发布路径，内存副本按恢复点状态释放。跨 Clear 撤回先用内存副本，已释放时按登记路径整读该快照并在绘制线程安装；恢复点退休（二次 Clear、成功撤回）时释放对应路径登记。
- 迟到回执只核销自身：保留 Clear 代次、每次加载的请求身份、页 GUID 与加载时历史修订，只有匹配当前恢复点的结果才改状态。
- 编码与发布由 Host 拥有的单一可 join worker 执行（发布成功即提交点，无回读/索引）；回执经 Host 泵投递到 WindowController 预留槽，保持与已排队命令的相对顺序。
- 正常退出顺序：停止新命令/contact producer → controller 存活时执行最终截取屏障 → 关闭提交端 → 排空已接受的保存、未执行的读取以取消结算 → 销毁 controller/worker。不得用会放弃已接受写入的硬超时。

### 4. Validation & Error Matrix

| 条件 | 必需结果 |
|---|---|
| 当前 workspace 为 Whiteboard 或 Presentation | 活动 Desktop 不截取；停放 Desktop 按资格在退出时写出 |
| Desktop Clear 且符合条件 | 截取 → CPU Clear → 提交，不等待磁盘 |
| Undo/Redo（非 Redo Clear）、空画布、开关关闭 | 零保存调用、不创建目录 |
| 目标名已存在 | `_n` 后缀，不覆盖 |
| 写入失败 | 回执失败，内存恢复点保留，Error 日志 |
| 第二次有效 Clear 早于第一次回执 | 新恢复点替换旧的；旧回执不得释放新快照 |
| 快照冷读部分损坏 | 安装可显示内容并 Warn；身份/结构错误时当前画布保持权威，可再次请求 |
| 正常退出存在慢写 | 等待明确终态，不弹阻塞窗口、不伪报成功 |

### 5. Good / Base / Bad Cases

- Good：Clear 后立即空屏；保存完成前撤回走内存，完成后从对应文件恢复；第二个 Clear 只保留最新恢复点。
- Base：开关关闭、空 Desktop、Whiteboard 或 PPT 只执行原业务行为，`desktop\` 目录可以不存在。
- Bad：在 Clear 调用栈同步编码/写盘、按日期扫描目录找文件、detached writer、写盘后回读比对。

### 6. Tests Required

- `inkStrokeModelerTestTests.exe --desktop-ink-snapshots-only`：开关/空请求/启动不建目录、跨日期、并发不覆盖、碰撞后缀、写失败、按已发布路径冷读、回执未消费时快照释放、恢复点退休释放登记、日志行。
- 产品自检 `--draw3-parked-desktop-exit-test`、`--draw3-hidden-test`；C09/C11 真实夹具通过协议传递发布路径并独立读回验真。
- 完整 `InkeysRepo.sln Debug|ARM64` 构建；人工产品验证未完成前任务保持 active。

### 7. Wrong vs Correct

~~~cpp
// Wrong：Clear 前提交保存并在绘制线程写盘，Clear 失败也留下文件。
SaveSnapshotFile(CaptureVisibleCanvas());
ClearCurrentInterval();

// Correct：截取一次，CPU Clear 成功后提交给 worker；退出显式排空。
auto snapshot = CaptureCanvasTail(page, runtime, 0);
if (ClearCurrentInterval() && eligible) desktopSnapshots.Save({identity, std::move(snapshot)});
// Host stop: PrepareExitAutoSave -> drain -> Close.
~~~

当前会话/目标代次、成功 Present 后 UI 回执门禁及活动 contact 页边界详见 [PPT 会话合同](../ppt-interop/native-session-ui3.md)。不得再以无限等待 active.empty 作为唯一换页条件。

## Scenario: PPT 三态 slot、UInk 按页保存与当前进程恢复

### 1. Scope / Trigger

修改 Presentation target、Desktop/Whiteboard/PPT 切换、PPT 页切换、页级 dirty/修订、PPT 页元数据、Host 退出屏障或多放映切换时必须应用本合同。只恢复当前 Inkeys 运行实例写过的文件；跨进程恢复、冲突交互与 pptx 内嵌/Tag 跟随不在范围内。文件格式、读取容错、足迹预算与服务通用合同见 [uink-storage.md](uink-storage.md)。2026-11-26 起取代旧的 `PresentationAutoSaveService`、多轨 `index.json`、版本文件、私有 Workspace 128 与 `ImportApplicationOwnedPresentation`。

### 2. Signatures

- `Bridge::PresentationTarget { key, bindingMode, sourceIdentity, bindingToken, pageIndex, totalPages, slideId, slideIds, targetRevision, processLocalIdentity }`。
- `Bridge::ProductState::presentationTarget` 与 scene-stamped `Bridge::Command` 共享不可变 target；`PresentationReadyIdentity` 是固定大小 runtime ready 值。
- `PublishProductPresentationTarget(Bridge::PresentationTarget) -> optional<uint64_t>` / `ClearProductPresentationTarget()`。
- `StablePresentationTopologyChanged(previous, next) -> bool`；只比较同一 StableSlideId 文稿的有序 `slideIds`。
- 存储：Host 持有的 PPT 存储注册表，每个完整 `PresentationKey` 一个懒建的 `PagedInkStore`（`Load(kind=LoadLane|LoadPreviousInterval)`、`Save(kind=Clear|Full)`）；`Draw3.PresentationPages` 的 `BuildPresentationPageMetadata`、`ProjectPresentationLane` 纯函数。
- 产品布局：`<root>\presentation\<文稿名≤40>_<key前8位>\YYYYMMDD-HHmmssfff_<文件GUID前8位>.uink`，每个运行实例每份文稿一个文件。

### 3. Contracts

- 绘制线程持有 Desktop singleton、Whiteboard singleton 和按 `(PresentationKey, SlideBindingMode)` 分 lane 的 Presentation slot；每个 slot 自带 document、history、当前页、页 runtime、非零 slot generation。切换必须先准备目标 lane，再 park/swap 整个 slot 并执行完整 GPU reset/replay；page-index 与 StableSlideId 两个 lane 不共用 document 与页面。
- managed/native 把 key、binding、topology、page 和 `targetRevision` 作为一个共享不可变 target 事务发布。产品命令固定发布时的 workspace/target；Host 按 FIFO 执行 `captured scene -> command`，排空后再应用 latest state。ready 同时匹配 workspace、key、binding revision、page/SlideID 和 target revision；仅页码相同不算 ready。
- `StableSlideId` 以规范化绝对路径作 source identity；无稳定路径时的 process-local identity 含 Inkeys PID、Office provider/PID/HWND、binding revision 和名称。process-local 文稿只在现有 `process:` key 稳定期间续写同一文件。
- `SetPresentationTarget` 复用 active 或 parked/warm slot 时，必须先读取该 slot 的旧 target，再比较新旧有序 `slideIds`、按旧 SlideID 映射页面，成功后才写入新 target。普通翻页中的 `pageIndex`、当前 `slideId`、binding/target revision 变化不是拓扑变化，不能因此重建 document/runtime。
- **文件结构**：一份文稿一个显式 Workspace（`workspaceType = 2`、`hostId = PresentationKey`）；两个 lane 共用文件、各自 `pageGuid`，Canvas `binding` 标明归属；稳定页写 `slideId`，页序绑定与结束页不写；删除/不可见的幻灯片写 `pageState = 1`（Retained，沿用原 GUID），重新出现改回 Active；结束页 `pageKind = 1`，不进入 retained SlideID 集合。
- **dirty 与修订是页级的**：每页持有当前修订、已排队修订、确认修订、确认边界代次、降级、待写、上一区间在盘等状态，随页 GUID 移动。Stored stroke、成功 Undo/Redo、有历史的 Clear、viewport 修改、以及热重排/冷重投影/进出保留页/结束页移动推进受影响页修订；Laser/预测/纯 Present 不推进。不得用 `currentPageHasContent` 作保存门控：恢复后 Clear 再离页也必须写出空的当前区间。未登记且无历史的空白占位不写、不挡驱逐。
- **保存时机**：Clear 成功后提交该页“上一区间 + Clear”，确认落盘后释放 `boundaryFallback`；同 PPT 换页、A/B/workspace 离开与正常退出屏障提交脏页的完整记录。最终 scene-stamped 屏障位于前序 Clear/Undo/Redo 之后并扫描 active 与全部 parked slot。写入自动重试 0 次：失败页保留内存与脏状态，下一个自然保存点再提交，Error 日志。
- **加载**：普通翻页复用常驻页、不读盘。只在首次进入某 lane 或该 lane 被驱逐后重进时，按 lane 批量读取该 lane 全部已登记页（含保留页、结束页，按有效 `binding` 过滤），绘制线程成组安装；从未写过的 lane 直接确认空槽。首次 lane 加载失败最多自动重试 4 次（250/500/1000/2000 ms），之后转人工重试状态；调用方跨驱逐保留页序 lane 的可信旧页数，冷投影前检查页数变化。加载期间清空 surface、不发布 identity-ready，并丢弃 physical contact/破坏性命令，直到结果收敛。
- **跨 Clear 撤回**：当前区间 Undo 到 floor 且 `previousClearUndoAvailable` 时，依次使用 `clearUndoHistory`、`boundaryFallback`、单页 `LoadPreviousInterval`（只读该页最后版本，取 Clear 之前的部分，并按确认边界核验）。controller 只替换匹配 Page/Slide 的 runtime，以 `undoFloor = 0、intervalOrdinal = 0` 物化并消费跨 Clear 资格；恢复出的 Stroke 可逐笔 Undo/Redo，到空后不得继续进入更早区间。跨最近 Clear 的会话 Redo 以同页有限 CPU continuation 保留后继隐藏 Stroke 及 redo 栈；新 Stroke 取消分支。
- **驱逐**：PPT 槽整体驱逐的入口共用一个谓词 = 历史保护（无 redo、无 Clear redo、无 `clearUndoHistory`、无图形编辑历史）+ 每个有持久化义务的页都通过 `IsPageEvictable`，实际释放持有驱逐许可；被写入/整理屏障拒绝时登记重试。dirty/pending/failed/降级 slot 保持 warm，不得被旧磁盘内容覆盖。
- `PageIndexFallback -> StableSlideId` 不能凭路径、页数或完整 SlideID 列表证明旧 ordinal 墨迹的一一对应；当前会话旧 fallback lane 保留其内容，新 Stable lane 建立独立空页集合（同一文件内不同 `pageGuid`）。

### 4. Validation & Error Matrix

| 条件 | 必需行为 |
|---|---|
| descriptor busy，或 shared 页码已更新而 descriptor 仍是上一页 | 仅 descriptor bindingRevision 与当前 target 相同才保留且不发 ready；新 binding 首次 busy/stale 必须隔离 |
| descriptor 明确 unavailable/无放映 | 切到隔离 Presentation slot 或 Desktop，不复用旧 key |
| 未修改或首次空 PPT | 不写文件 |
| 恢复后 Clear/Undo/Redo 到空状态 | 页修订推进，下一安全点追加该页新版本 |
| 当前区间已经 Undo 到 floor | 先恢复上一区间；恢复画布撤空后停止跨区间 Undo |
| interval load 时用户继续绘制/破坏命令 | loadPending 输入闸门抑制，结果匹配后才重新开放 |
| SlideID 重排且旧区间加载完成 | 以 pageGuid/SlideID 定位目标页，只替换该页 |
| 稳定 SlideID 重排/插入/删除 | 按 SlideID 映射 active projection；受影响页追加新版本更新 `pageIndex`；新增页为空；删除页 retained，重新出现恢复原页 |
| Desktop→同一 PPT 或 A→B 命中 parked/warm slot，且有序 SlideID 已变化 | 用 destination slot 的旧 target 重映射后再更新 target |
| lane 页段部分损坏 | 安装可显示内容、该页标记读取降级并 Warn；页身份/结构错误时该页保持未安装，不用空白替代 |
| 写入失败或写入器封闭 | 回执失败，页保持 warm 与 dirty，不驱逐 |
| A save 慢时直接 A -> B -> A | 两 key 独立；A 的 pending 页保持 warm，旧回执不能更改 B |

### 5. Good / Base / Bad Cases

- Good：A 上绘制 -> 换页保存 -> 切 B -> 再进 A；被驱逐的 A lane 批量冷读恢复，B 不变。A 重排或删除页面后仍按 SlideID 显示，删除页 retained，重新出现时恢复。
- Base：PPT 从未修改，切页/退出零写盘；Desktop 与 Whiteboard 的 slot 不变。
- Bad：用当前页非空作 dirty，按页生成多个 `.uink`，用页码代替 `PresentationKey`，未确认落盘就释放 `boundaryFallback`，或读取失败时用空白页覆盖有确认记录的页。

### 6. Tests Required

- descriptor/bridge 纯逻辑：Unicode 路径、provider-independent key、process-local binding token、重复 SlideID、A/B 同页、stale descriptor/busy 保持和 identity-aware ready。
- `--presentation-pages-only`（页元数据与 lane 投影）、`--paged-ink-store-only`（两 lane 同文件、retained/EndScreen、`LoadLane`、`LoadPreviousInterval`、驱逐与整理）。
- 产品自检：`--draw3-ppt-completion-delivery-test`、`--draw3-ppt-current-load-retry-test`、`--draw3-pending-topology-load-test`、`--draw3-parked-ppt-retained-test`、`--draw3-fallback-stable-lane-test`、`--draw3-hidden-test`；C10 真实夹具（`artifacts\C10\Save\Ink\presentation`）。
- 完整 `InkeysRepo.sln Debug|ARM64` 构建；真实 PowerPoint/WPS 放映、COM busy 与 Office 进程退出仍须设备验收。

### 7. Wrong vs Correct

~~~cpp
// Wrong：空画布就认定无需保存，会把已清空的页在冷读时复活。
if (currentPageHasContent) SubmitPresentationPageSave(page);

// Correct：门控只看页修订（PresentationPageState::Dirty() = revision != confirmedRevision），快照可以是空的当前区间。
SavePresentationPage(slot, page, runtime, state);  // !Dirty() 时零写；同页在途写入时先登记 saveRequestedWhileWriting

// Wrong：页号匹配即发布 ready，A/B 同页会串画布。
ready = runtime.pageIndex == observedPage;

// Correct：同一不可变 target 的身份、拓扑和 revision 全部匹配后才 ready。
ready = runtime.presentationTarget == expectedTarget;
~~~

## Scenario: 工具光标样式与有效透明度

### 1. Scope / Trigger

修改 Pen、Highlighter、Eraser 或 Laser 的颜色、粗细、光标可见性、透明度或 Bar 显示值时必须应用本合同。

### 2. Signatures

- `Bridge::ProductState { tool, colorRgba, widthDip, revision }`
- `StateModeClass::Pen.Laser.color` / `ResolvePenColorStateSlot(laserActive, highlighterSelected)`
- `GetEffectivePenOpacity() -> float`
- `WindowController::SetProductVisualStyle(colorRgba, widthDip)` / `ProductVisualStyleSnapshot()`
- `ConfigureDrawingCursor(tool, appearance)` / `ResolvePrimaryDrawingCursorVisual(...)`

### 3. Contracts

- `stateMode` 只保存产品工具意图；`Pen.Laser.color` 是独立于 Brush/Highlighter 的颜色槽，默认 `RGB(255,16,0)`。`laserActive` 记录最后选择的 Pen 子类型是否为 Laser，不污染已记忆的 `Pen.ModeSelect`；Laser 活动时颜色调节按钮、预设色和自定义颜色窗口只读写该槽。Laser 仅在顶层模式为 Pen 时映射为当前工具；选择、橡皮和图形必须覆盖当前工具但保留该记忆，返回 Pen 时恢复 Laser。
- bridge 只跨线程传递当前工具的稳定 RGB 和粗细快照；活动笔画在 Down 时锁存 `ProductVisualStyle`，Hover 光标在帧边界跟随最新快照。Laser 的实际轨迹外壳、Hover/Touch 笔尖外壳与 Bar 粗细预览外壳必须使用 Laser RGB，不得回退到固定红色或其他笔的颜色槽。
- 普通笔光标直径是 `max(widthDip, 5 DIP * dpiScale)`；只有最小光标值按 DPI 缩放，实际笔画粗细不重复缩放。
- 产品荧光笔矩形尺寸复用当前 `CanvasDiameterForTool` 和笔尖长宽比，不再引用旧 demo 的固定 `6.25 × 50 px`；最终填充 alpha 为 `opacity * fillAlpha = 0.35`，Bar 显示同一有效透明度。鼠标/笔类型、荧光笔独立预览和固定设备边缘合同见 [draw3-cursors.md](draw3-cursors.md)。
- Eraser Hover 整体 alpha 为 `0.5`，Contact 为 `1.0`；这一规则同时适用固定/速度橡皮、鼠标和倒转笔橡皮。
- Touch 速度橡皮的场景、标尺及有效阈值由 Down 时的 `SpeedEraser::Config` 锁存；Host/Controller 的帧级诊断应报告同一 contact 的目标、实际几何和最终光标，不得用光标列表首项代表另一指或鼠标。
- Laser 使用独立的 `Pen.Laser.width/color`；光标、笔迹与粗细预览必须共用当前 Laser 宽度和颜色语义，固定漫反射宽度仍只由 Draw3 的 DPI 尺寸契约决定。

### 4. Validation & Error Matrix

| 条件 | 必需结果 |
|---|---|
| 颜色/粗细在 Hover 期间改变 | 下一光标帧使用新样式；已 Down 笔画不重染 |
| Laser 模式点击预设色或提交自定义颜色 | 只更新 `Pen.Laser.color`，实际外壳、Hover 光标和粗细预览同步使用新 RGB；Brush/Highlighter 记忆不变 |
| 荧光笔经过 Pen 默认 alpha 归一化 | 仍保持 `0.35`，不提升为 `1.0` |
| 橡皮 Hover / Contact | 分别为 `0.5` / `1.0` |
| Laser 尺寸调整 | 同时修改共享直径来源，不单改光标或笔迹 |
| 记忆 Laser 后切换到选择/橡皮/图形 | 当前工具按顶层模式发布，Laser 记忆保留；返回 Pen 后重新发布 Laser |

### 5. Good / Base / Bad Cases

- Good：颜色/粗细快照由绘制线程在帧边界消费，Laser 光标立即更新为所选颜色，活动笔画保持 Down 样式。
- Base：没有样式变化时不重复配置 appearance。
- Bad：让 resolver 无条件覆盖工具 alpha，或用普通笔的颜色/宽度暗中驱动 Laser，或在渲染/预览层重新硬编码红色。

### 6. Tests Required

- 纯逻辑测试覆盖荧光笔 `0.35`、橡皮 Hover/Contact、鼠标、倒转笔和 Touch Contact，并断言 Laser 默认红色及其颜色槽与 Brush/Highlighter 隔离。
- 静态检查普通笔最小 DIP 直径、荧光笔矩形复用当前产品宽度，以及 Laser 光标/笔迹/粗细预览共享当前 Laser RGB、活动 layer 锁定 Down 样式。
- 完整 ARM64 `Debug|ARM64` Solution 构建，再运行 `InkeysHeadlessTests.exe --no-window` 和 `Inkeys.exe --draw3-hidden-test`。

### 7. Wrong vs Correct

- Wrong：`Pen sample -> opacity = 1.0`，把 Highlighter 或 Eraser Hover 当普通笔处理。
- Correct：只对原本不透明的普通 Pen/Mouse appearance 做默认归一化，部分透明工具保留自身 alpha。

## Scenario: 选择模式、当前页内容与可撤回 Clear

### 1. Scope / Trigger

修改产品模式桥接、Drawpad 显隐/消息穿透、Bar 选择布局、runtime history、Clear/Undo/Redo、页面切换或高精度计时器时必须应用本合同。

### 2. Signatures

- `Bridge::ProductState::selectionMode : bool`，默认 `true`；由 `IsComputerInteractionMode(StateModeSelect)` 将 `IdtSelection`/`IdtClickThrough` 统一投影，保留独立 UI 工具身份；不得从 `WS_EX_TRANSPARENT` 反推模式。
- `DrawingControllerRuntimeObserver::currentPageContentChanged(void*, bool, uint64_t)`。
- `HostRuntimeSnapshot` 包含内容、已应用选择模式、请求/就绪输出目标及 revision、`presentedContentRevision`、`auxiliaryFullFrameClean`、`runtimeRevision`；状态线程使用 `WaitForRuntimeRevision()`。
- `CanvasPageRuntimeState::{undoFloor, intervalOrdinal, intervalLoadPending, previousClearUndoAvailable, boundaryFallback}` 与 UInk Type 6 Clear。
- `ResolveBarClearClickAction(selectionMode, currentPageHasContent, doubleClickContinuation, clearAttemptedForDoubleClick, acceptedClearForDoubleClick)`。
- `ResolveDrawpadPresentationSurface(selectionMode, currentPageHasContent, auxiliaryFullFrameClean)`。
- `TimerPeriodController::SetSelectionMode(bool)`。

### 3. Contracts

- 当前页内容真值唯一来自当前 interval 的 `CanvasRuntimeHistory::LastVisibleItem()`：存在可见 Stroke 时有内容，否则无内容。Pen、Highlighter、Shape 和 Eraser 都算 Stroke 内容；Laser 与 UInk Clear marker 不算；Eraser 即使把视觉画面擦空仍算。
- DrawingController 在文档初始化、Stored Stroke 成功进入 runtime history、Undo/Redo 成功、Clear 和页面切换后检查内容；跨文档/页槽切换即使 `hasContent` 不变也发布新的 `contentRevision`。Host 必须把 `(hasContent, contentRevision)` 当成完整载荷：任一字段变化都存储、通知 `WaitForContentRevision` 并推进 runtime wake；两者都相同才幂等跳过。每次成功 Present 记录实际目标、输出 revision 和对应内容 revision，Selection 显隐仍要求 `presentedContentRevision == contentRevision`，不得用新呈现版本反向伪造目标。
- presentation 使用桥接 selectionMode：绘制只显示主 Drawpad；选择/穿透先把最终 backbuffer 全量提交到辅助 ULW，再隐藏主窗并显示辅助窗；选择无内容时只有辅助完整帧 alpha 全零才隐藏两窗。换窗前必须满足请求/就绪 target 与 revision 一致且 `presentedContentRevision == contentRevision`。白板例外：`SelectionUsesAuxiliaryOutput(selection, workspace) = selection && workspace != Whiteboard`，白板 Selection 即"移动"模式，输出仍是主 Drawpad、Drawpad 不穿透，Touch/鼠标左键 Down 由控制器作为画布平移触点处理（见 [runtime-and-rendering.md](../native/runtime-and-rendering.md#scenario-free-canvas-navigation-and-predictive-recovery)）；上述辅助 ULW 切换只适用于桌面/PPT。
- Window Service 用批量窗口位置命令确保两窗互斥可见；失败时先隐藏两窗再收敛到唯一目标。主 Drawpad 不得动态切换 `WS_EX_TRANSPARENT`。
- Bar 仅在“选择+无内容”隐藏 Eraser/Geometry/Recall 等绘制按钮；选择+有内容与其他工具保持完整布局。合并式选择沿现有语义，分离式非选择状态显示“选择(清空)”并在 Clear Accepted 后进入选择；独立 Pierce 仅按[选择与穿透合同](configuration-i18n-and-assets.md#选择与穿透操作模式合同)注入运行时主栏，旧持久化 Pierce ID 与 `penetrate.select` 不恢复。
- Clear 只在 UInk canonical `Canvas.content` 中是 append-only Type 6 操作；活动 runtime 必须清空 `InkCanvas` Stroke、替换为 fresh history/raster token 并全量清理 GPU/瞬态资源。保存成功后释放 fallback，Undo 到 floor 时再按 Desktop locator 或 PPT page/ordinal 物化最近目标区间；该画布可逐笔撤空，但不能再跨越更早 Clear。
- Clear 成功后仍分配新的 raster token，丢弃不兼容的热前像、composition GPU cache/维护、恢复计划和 trusted L2，并重置 Laser/粒子/光标/瞬态层后全量透明呈现；CPU history、当前 viewport 和其他页面保留。Undo 隐藏 Clear 并恢复旧 Stroke，Redo 重新显示 Clear 并清空。
- 清空按钮采用两步语义：有内容时单击只发布 Clear 并保持模式；无内容且非选择时单击进入选择；空页已选择时使用统一 Disable 灰色且不响应。绘制或穿透有内容时双击由第一击已接受的 Clear 资格使第二击直接进入选择，不等待异步内容回报；发布失败时第二击重试 Clear。Clear 不进入 300ms toggle 点击合并。
- `timeBeginPeriod(1)` 只在进入非选择模式时幂等尝试；回到选择或绘制线程退出时，仅对成功 begin 配对 `timeEndPeriod(1)`。begin 失败后同一次绘制停留不重试，必须离开并重新进入绘制模式。例外：白板移动模式的平移/惯性活动期间（`SelectionReleasesTimerPeriod(selectionMode, canvasPanActive)` 为 false）保持 1 ms 计时器，空闲的 Selection 仍整段释放。
- 2026-11-08当前产品导航由CanvasPanDynamics持有，ContactInput导航历史与DrawingController统一截面连接；真实尾段估速、向量摩擦和当前残余投影取代阶段1逐字Chromium规则。门禁、笔仲裁、视口/tile/背景不变；见[平移规范](canvas-pan.md)。

### 4. Validation & Error Matrix

| 条件 | 必需结果 |
|---|---|
| 初始选择空页 / 清空后选择 | 辅助 ULW 完整帧 clean 后两窗隐藏；Bar 精简 |
| 空选择进入绘制但未落笔，再选择 | 重新进入隐藏空页状态 |
| 选择且有 history | 主 Drawpad 隐藏，辅助穿透窗显示；Bar 保持完整 |
| 选择可见态 Clear 或 Undo 到无内容 | 当前内容帧与 full-frame clean revision 就绪后隐藏辅助窗 |
| 选择空页仍有 Laser/粒子 | 辅助窗持续呈现淡出；最后全帧 alpha 为零后隐藏 |
| Eraser 在空页形成 history 或擦到视觉空白 | `currentPageHasContent=true` |
| Clear 后 Undo / Redo | Undo 恢复旧 Stroke 并发布有内容；Redo 再次透明清空并发布无内容 |
| 空内容执行 Clear | no-op，不追加连续 Clear，不推进 content revision |
| 绘制有内容时双击清空 | 第一击 Clear，第二击进入选择；observer 是否已回报空内容不影响结果 |
| 第一击 Clear 未 Accepted | 不锁存进入选择资格；双击第二击重试 Clear |
| 切换空页/有内容页 | 发布对应布尔值；其他页 history 与当前页 viewport 不受 Clear 影响 |
| `timeBeginPeriod(1)` 失败 | 不调用 end；同次非选择停留不重试 |

### 5. Good / Base / Bad Cases

- Good：有一笔的选择态由辅助 ULW 穿透显示，Clear 后等当前 revision 的完整 clean 帧再隐藏；Undo 恢复该笔并重新显示辅助窗，Redo 再次隐藏，另一页的 Eraser history 仍存在。
- Base：初始选择空页两窗隐藏；进入 Pen 先预热主 presenter 再显示，未落笔返回选择再次经辅助 clean 后隐藏。
- Bad：用窗口穿透样式推断选择模式、让主 Drawpad 承担穿透、复制固定 L2、视觉像素是否为空推断内容，或 Clear 时删除 Stroke/替换 runtime。
- PPT 真退出及 Desktop/Presentation、Selection/绘制交接必须保持旧可见画面直至最新工作区、模式、输出目标/revision、content Present 与场景身份均匹配；等待或过期帧不主动双隐藏。就绪后通过 owner-thread 成对显隐事务切换目标，有内容选择页使用辅助 ULW，空 clean 页可隐藏画布但主栏保留。旧非 layered 主表面保留期间不承诺系统穿透；AdmissionBlocked 不能代替该穿透。可信退出的条件 Selection 成功后必须再刷新 Bar 样式和渲染，不能沿用提交前的高亮；Desktop交接就绪时刷新根并在失败时重试。
- PPT EndScreen 仅由可信 State=5 与同次完整文稿拓扑产生明确 `PageKind::EndScreen` 目标：内部索引为真实 `N`，COM/UI 总页数仍 `N`，无 SlideID。正常页与 EndScreen 共用单 Host 页边界、contact 隔离、成功 Present、UI ready 和保存 worker。UInk 文件中结束页是一个独立 pageGuid 的 Canvas，`pageKind = 1`、不写 `slideId`（见 [uink-storage.md](uink-storage.md)）；文件中没有结束页时冷读补空页。重排/增删幻灯片不能把该页放入 retained SlideID 集合。

### 6. Tests Required

- Headless 覆盖 `Primary/Presentation/Hidden` 解析、Clear 点击/双击决策，以及 timer begin/end 幂等、失败、模式往返和析构清理。
- CPU history 覆盖普通 `A/B/C` 的 Undo/Redo、`undoFloor` 截止、Clear 恢复画布逐笔撤空且不跨第二个边界、新 Stroke 分支丢弃 redo 和每页隔离；UInk/storage 覆盖 `A/Clear/B/Clear/C`、空 Clear no-op 与最近区间恢复。
- 隐藏 HWND 集成覆盖双窗固定样式/owner/bounds、互斥可见、输出 generation 往返、clean 握手、Stored Stroke 内容发布、页面切换、Clear 后 Undo 恢复、普通 Stroke Redo 和 presenter recovery；跨最近Clear的会话Redo以同页有限CPU continuation保留后继隐藏Stroke及redo栈，旧区间Stroke→Clear→后继Stroke逐步回到最新；新Stroke取消分支，不改变UInk格式。
- Selection PPT 页级回归须通过真实 Controller observer 和 Host 覆盖两个不同有墨迹页的 `true/r→true/r+1`、两个空页的 `false/r→false/r+1`、相同完整载荷幂等、EndScreen 与普通页往返；每次比较 Host 目标/成功 Present 内容版本及辅助 ULW 的完成输出，不能只等待 `presentationReady` 身份或内容 bool。Pen 模式与真退出保留旧帧、就绪交接和主栏模式同步合同同时复测。
- 完整 `InkeysRepo.sln Debug|ARM64` 构建，运行 `InkeysHeadlessTests.exe --no-window`、`Inkeys.exe --draw3-hidden-test` 与 `git diff --check`；不得启动可见窗口。

### 7. Wrong vs Correct

Wrong：`selection = current WS_EX_TRANSPARENT`、`主 Drawpad + WS_EX_TRANSPARENT`，或 `Clear -> ClearStrokes + replace runtime -> Undo no-op`。

Correct：`显式 selectionMode + 当前 interval content + generation/content/clean 握手 -> 双 surface 互斥切换`；`Clear 封存 UInk boundary -> fresh runtime + GPU/瞬态全清 -> Undo 到 floor 后按 locator/ordinal 恢复`。

## Presenter 合同

以下首发选路合同来自 2026-09-27 用户决定；H0 源码仍含 DWM 自动/强制路径。本次工作区已在源码中禁止该选择，但隐藏 HWND、Win7 与运行期设备故障尚未实测，不能把静态选路当作透明呈现 PASS。

- Draw3 自己创建 D3D11.1 device/context（按 RenderAcceleration 快照：自动 hardware-first/WARP-fallback，硬件加速不回退，软件加速直接 WARP）、DXGI factory、swap chain 和 presenter，不注册 `Inkeys.UI.RenderPipeline` client，也不共享其 device epoch。
- 自动 presenter 顺序（2026-11-21 阶段 A2 起，`BuildProductModeChain`）：Win8+ 为 DComp -> ULW；Win7（低于 6.2）为 DComp -> Win7Dwm -> ULW（Win7 无 `dcomp.dll`，`allowDirectComposition` 为假且 DComp 在改动窗口样式前即被 API 探测拒绝，实际从干净的重定向 HWND 进入 Win7Dwm）。手选 DComp 不经过 Win7Dwm，手选 Win7Dwm 为 Win7Dwm -> ULW。自动回退不产生呈现方式警告。自动在本代启动时选中 Win7Dwm 后（`automaticWin7DwmEntered`），运行期失败与设备丢失都与手选一致只恢复到 ULW、受无进展保护，不再重进 Win7Dwm；自动选路的运行期恢复不会首次进入 Win7Dwm。进入 Win7Dwm（自动或手选）前检查 Win7 SP1、合成和透明着色；其 HWND 链一律 SEQUENTIAL/1（2026-11-20：Win7 Aero 实机 FLIP 链创建与 Present 均成功但黑屏，DWM 模糊合成读不到 FLIP 内容），不受交换链偏好影响。Win7Dwm 跳过 waitable，明确失败转 ULW。每次失败都销毁该模式的 swap chain/presenter 状态后再降级。DComp 在创建前通过能力探测决定是否预置 `WS_EX_NOREDIRECTIONBITMAP`；legacy 重建 Host 明确跳过 DComp。ULW 不创建交换链（2026-11-18 起）：Draw3 直接画到一张独立 BGRA8 纹理（RT|SRV），经 Staging 读回到 premultiplied top-down 32-bit DIB 后提交，保持 `1/255` CPU alpha 边界和 dirty rect，透明像素 alpha 必须保持零；读回流水线合同见“ULW 独立纹理、异步读回与合成对齐”。
- 用户已在 Win7 SP1 且仅安装 KB2670838 的环境实测 `FLIP_SEQUENTIAL` 可用；微软通用 DXGI swap effect 文档写 Win8 起支持，与该实测相冲突。ULW 已不再使用交换链；但 Win7 Aero 实机证明 FLIP 在 Win7Dwm 下静默黑屏，因此 Win7Dwm 固定 SEQUENTIAL。DComp 一律直接创建 FLIP，不再先试 SEQUENTIAL；FLIP 创建失败按呈现失败转 ULW，不添加其他 swap effect 降级。设备/驱动、Hardware FL11.0 与无 FL11.0 时的 WARP、ULW 成功 Present 仍须逐格复验；文档冲突不能替代本轮真机证据。
- 主 presenter 与辅助 ULW target 共用 renderer/final backbuffer，每帧只向请求目标提交；辅助初始化失败即 Host 启动失败，运行期失败必须重建并全量重试，不回退到主窗穿透。DComp退休使用共享有界等待，超时或已有退休在途时禁止第二worker及后续模式初始化；迟到完成只清理旧状态。样式可清除时才在原HWND降级ULW；否则运行期进入受保护故障退出，不在运行期停止Window Service或重建窗口链——Bar/PPT/Setting/白板等UI客户端在初始化时绑定HWND，整链重建会让它们持有已销毁的窗口。完整legacy窗口链重建只允许发生在启动期UI客户端初始化之前。
- 只允许一个绑定主 Drawpad 的选定输入 producer（RTS 或 Win32Mouse）；Draw2 RTS 不得初始化或重复发布。退出顺序为关闭绘制准入并预约最终保存 -> 停止并排空选定 producer -> 唤醒绘制线程并执行最终保存屏障 -> 释放双 presenter/device -> Window Service 销毁两窗。

## Scenario: DComp 交接上屏屏障与 Laser 最终过期

### 1. Scope / Trigger

修改 Primary DComp 与 Selection ULW 输出切换、Present/ready 发布、窗口显隐交接，或 Laser 生命周期多次求值与瞬态资源清理时适用。`Present1` 返回不代表 DWM 已显示新帧；隐藏主 HWND 也不清除其最后已显示内容，过早 ready 会在重新显示时露出旧 Laser 或旧笔迹。

### 2. Signatures

- `TransparentPresentationController::SetOutputTarget(target)` 生成单调 output revision；`Present(dirty, presentFull, contentRevision)` 是交接屏障所有者。
- `DCompHandoffBarrierState::{Arm,Cancel,Consume}` 记录待上屏 revision；`DrawingController::PresentFrame` 只在 `Present` 整体成功后调用 `observer_.presented`。
- `LaserTrailExpiredThisFrame(previous, final)` 以帧首和本帧最终 `LaserTrailPhase` 判定唯一过期边沿。

### 3. Contracts

- 切回 Primary 时 arm 最新 revision；仅该 revision 的 DComp 全帧 `Present1` 成功后执行一次 `DwmFlush`，其成功返回后才允许 Host 发布 handoff ready。普通 DComp 帧和 ULW 不执行此等待。
- `Present1` 失败不消费屏障；`DwmFlush` 失败必须恢复同 revision pending、不得成功 ready，并记录 target/output/content revision 与 HRESULT，沿用现有恢复。切到 ULW 或快速产生新 revision 时淘汰旧等待，不能为旧目标补 ready。
- Laser 一帧可先在动画阶段、再在输入阶段求值。最终相位仍为 Active/Hold/Fade 时不清资源；最终进入 Inactive 时当帧清理 coverage、stable/live bounds、stroke layers 和 coverage mode，下一帧不重复。首次过期即使 opacity 增量低于 dirty 阈值，也必须 union 旧 bounds，保证不被 idle/maintenance 提前跳过。

### 4. Validation & Error Matrix

| 条件 | 必需结果 |
|---|---|
| DComp 普通或 partial 帧 | 不调用交接屏障 |
| 交接 Present 失败 | 不等待、不 ready，同 revision 全帧重试仍可取得屏障 |
| `DwmFlush` 失败 | 不 ready，保留 pending 并进入恢复 |
| DComp→ULW→DComp 快速往返 | 旧 revision 被拒绝，仅最新目标等待一次 |
| Laser 第二次求值才 Inactive | 当帧最终清理一次 |
| 同帧新 Down 回到 Active | 不误清旧批次，沿用既有生命周期 |
| 末段 opacity 变化低于阈值 | 旧 bounds 仍 dirty，清理不被 idle 跳过 |

### 5. Good / Base / Bad Cases

- Good：全帧 Present → DWM 上屏屏障 → ready → owner-thread 成对显隐。
- Base：连续书写和普通 ULW 呈现保持原有无额外 `DwmFlush` 路径。
- Bad：用固定 Sleep/重复 Present 代替同步，或只在第一次 Laser 求值后计算过期并可能永久丢失清理。

### 6. Tests Required

- 纯状态测试覆盖屏障成功、失败、Present 重试、普通/ULW/partial 不等待、成功后不重复和快速 revision 往返；这些只证明顺序，不冒充真实 DWM 视觉证据。
- Laser 探针覆盖第二次求值才过期、下一帧不重复及新 Down；检查生产代码先强制旧 bounds dirty、再在最终相位后清理。
- 完整 Solution 原生 Debug 构建，运行 `InkeysHeadlessTests.exe --no-window`、`Inkeys.exe --draw3-control-fence-test`、`Inkeys.exe --draw3-hidden-test` 与 `git diff --check`。
- 真实桌面必须反复验证 Laser→Selection→消失→绘制及普通笔迹快速往返；未执行可见视觉验收时保持设备待验收。

### 7. Wrong vs Correct

Wrong：`Present1(...) == S_OK -> observer.presented(success) -> ShowWindow(primary)`；或 `laserExpired` 只在第一次相位求值后计算。

Correct：`Present1 -> DwmFlush(仅交接全帧) -> observer.presented(success)`；Laser 用 `LaserTrailExpiredThisFrame(frameInitial, finalAfterInput)` 驱动最终清理，首次过期预先保留 dirty。

## Scenario: DComp waitable 帧延迟等待与熔断（2026-11-17）

### 1. Scope / Trigger

修改 DComp 交换链创建标志、帧循环开头的等待点、`PresentSwapChain`、帧延迟熔断/恢复、`EnableWaitableWait` 开关或相关运行指标时适用。来源任务 `11-17-dcomp-waitable-latency`（提交 `0c8a7337`，用户实机 120Hz/预设120、60Hz/预设240 通过）。

### 2. Signatures

- `Draw3.FrameLatencyGate.h`：纯状态机 `FrameLatencyGate`（不依赖 D3D），`Acquire(targetFrameMs, refreshMs, policy, nowMs, wait)`（`policy` 为 `FrameLatencyTimeoutPolicy{Count,Exclude,Neutral,GpuBusy}`，或返回它的可调用对象——只在主等待 `TimedOut` 后调用一次，`Signaled`/`Failed`/补等均不调用；实际采用的策略写入 `FrameLatencyWaitResult::timeoutPolicy`）、`OnPresentCalled(bool succeeded)`、`NeedsWaitBeforePresent()`、`ShouldTrip()`、`Trip()`、`Debt()`、`TotalDebtOverflows()`；常量 `kFrameLatencyTimeoutScale=1.5`、超时下/上限 4/200 ms、`kFrameLatencyTripTimeouts=8`、`kFrameLatencyTripMinimumMs=1000`、`kFrameLatencyMaxDebt=2`、`kFrameLatencyMaxBusyDebt=32`；`FrameLatencyTripReason{None,SignalLost,WaitFailed,QueueOverflow}`；`FrameLatencyWaitResult` 带 `debtRepaid/debtRepayTimedOut`，`waitedMs` 含补等。
- `TransparentPresentationController::PrepareFrameLatency(targetFrameMs, countsTowardTrip) -> FrameLatencyWaitReport` 与 `ConsumePresentLatencyWait()`。
- 配置 `Experimental.Inkeys3.Draw3.EnableWaitableWait`（默认 true，启动快照）经 `HostStartOptions.enableWaitableWait` → `TransparentPresentationOptions` 传入。

### 3. Contracts

- **令牌语义**：未持有令牌才等一次；`Signaled` 持有令牌，只有实际调用且成功的 `Present1` 消耗。空裁剪矩形不调用 `Present1`、`Present1` 失败、`DwmFlush` 失败都不消耗。
- **等待点**：主循环在设备恢复/Resize 处理之后、导航 Drain 与输入批次之前调用 `PrepareFrameLatency`；帧循环外的 Present（清屏、整画布）在 `PresentSwapChain` 内按 `NeedsWaitBeforePresent()` 补等，策略 `Neutral`（不计数也不打断连续计数）。
- **超时仍 Present**：超时不是错误，本帧照常合成与 `Present1`；启动首帧初始句柄已发信号。
- **超时欠账与还账（2026-11-18 压力实测后补）**：waitable 交换链的 `Present1` 不阻塞，`SetMaximumFrameLatency(1)` 也不限它；没拿到名额就成功 Present 会永久多压一帧（压力下 10–25% 超时，表现为 DComp 越拖越远、ULW 不会）。因此 `OnPresentCalled` 在“成功且未持有令牌”时记一笔欠账（上限 2，已满只计 `TotalDebtOverflows`；本帧主等待以 `Count`/`GpuBusy` 超时时上限为 32，见下条）；之后拿到本帧令牌时若有欠账，再以同一超时多等一次信号，等到则还一笔、每帧最多一笔，补等超时只保留欠账、本帧照常 Present。补等不计入超时次数与熔断；但补等返回句柄失效（`Failed`）与主等待失败同样置 `waitFailed_`，`PrepareFrameLatency` 随即熔断（`Trip` 清令牌），本帧与主等待失败一样跳过，下一轮重建为不带 waitable 的交换链并整帧重放。空闲后欠账对应的信号已积在句柄里，补等立即返回，不产生落笔突发排队。`Reset`（交换链重建）与 `Trip` 清零欠账，溢出累计不清零。
- **自适应超时** `clamp(1.5 × max(预设帧间隔, DWM 刷新间隔, 信号间隔 EMA), 4, 200) ms`。EMA 只吸收不超过 200 ms 的获取间隔（更长的是空闲，不是合成节奏）；刷新间隔取 `DwmGetCompositionTimingInfo`，失败按 16.7 ms。任一次等待或补等超时，都把 EMA 抬到本次超时值（下一次超时放宽 1.5 倍）——否则开画布时 GPU 已慢，估计只靠成功获取更新，实测第一秒超时 58 次、欠账溢出 28 次。
- **GPU 忙超时不计入熔断（2026-11-20 阶段 A，R5）**：`PrepareFrameLatency` 在可计数状态下传入解析器：主等待超时后用 `PreviousFrameGpuIdle(true)`（允许提交命令缓冲，避免 Present1 之后插入的查询一直未提交而永远读到“忙”；每帧节奏统计仍用不提交的读取）判断上一帧 GPU 工作是否完成。超时后先重查可见性与交接屏障（等待期间转为隐藏/最小化/交接 → `Exclude`，并清零 5 秒忙计时）；仍未完成 → `GpuBusy`（被其他程序抢占 GPU、信号迟到而非丢失：不计数、不打断连续计数，汇总计 `gpuBusyTimeouts`）；已完成 → `Count`。只有 `S_FALSE` 算忙，设备移除等错误按空闲处理。连续 GPU 忙超过 `kGpuBusyNeutralLimitMs = 5000` 仍等不到信号则恢复 `Count`（防止查询长期未就绪掩盖真实丢失）；计时在获取成功、判为空闲与句柄关闭时清零。
- **GPU 忙期间的欠账（实测回归后补）**：饥饿期间每次超时仍 Present，帧确实压在合成队列里。若仍按 2 封顶，超出部分永不补还，GPU 恢复后永久残留（实测 3 秒饥饿后同配置 45 ms → 130–250 ms 不恢复；上限 16 时 7 秒饥饿溢出 5 帧，REALTIME 下约 +200 ms）。因此 `GpuBusy` 超时后（以及 `Count` 超时后）的无令牌 Present 按 `kFrameLatencyMaxBusyDebt = 32` 如实记账（只有 `Exclude`/`Neutral` 沿用 2）（5 秒忙计时内约 25 次超时 Present），GPU 恢复后按“每帧多补等一次”还清；GPU 忙期间仍溢出（长时间“半饥饿”偶有信号使 5 秒计时清零）→ `ShouldTrip` 立即为真，熔断原因 `QueueOverflow`，重建为普通链清空队列。排除状态的溢出仍只计数。
- **只在可能失效时熔断**：`Count` 策略下连续超时 ≥ 8 且连续区间 ≥ 1000 ms，或句柄等待本身失败（`WaitFailed`），或 GPU 忙期间欠账溢出（`QueueOverflow`）。任何一次成功获取都清零连续计数：GPU 慢（信号迟到）不熔断；GPU 被抢占的饥饿只在连续 5 s 仍无信号或欠账溢出 32 时作为兜底熔断。窗口隐藏/最小化、交接屏障 pending、`recoveryPending`、非主画布输出（SelectionUlw/ULW）、工作区交接/加载未决时为 `Exclude` 或直接不等待。
- **熔断后**：本会话不再尝试 waitable，经现有 `RecoverFromRuntimeFailure` 重建为同模式、不带 waitable 标志的 FLIP，仍由设备级 `SetMaximumFrameLatency(1)` 限流；新会话复位。
- **开关关闭（2026-11-20 阶段 A，R6）** = DComp 直接创建普通 FLIP 交换链（不带 `FRAME_LATENCY_WAITABLE_OBJECT`），由设备级 `SetMaximumFrameLatency(1)` 在 Present 内限流，创建时输出 `waitable disabled by setting; using ordinary swapchain`。**禁止**保留 waitable 标志而不等待：该标志下 Present 不受设备级上限约束，提交无界堆积（实测压力下可见延迟 400→1840 ms 随笔画增长；普通链 37–133 ms）。Win8.0（waitable 创建失败）、ULW、Win7 路径不新增任何应用侧等待。
- **口径**：等待耗时计入帧预算（等得越久帧尾睡得越少），但**不计入工作耗时**——`RecordActiveFrame` 的 `workMs` 扣除；画布调试与设备性能看板的无限制渲染帧率只扣其中的纯显示节拍部分 `FrameLatencyWaitReport::pacingWaitMs`（等待开始时上一次 Present1 之后插入的 `D3D11_QUERY_EVENT` 已完成；未完成说明在等 GPU，整段计入耗时）；运行指标单列 `latencyWaitMs`/`latencyWaitState` 与会话计数 `latencyWait.timeouts/tripped`。
- **诊断**仅 Debug 级 `[Draw3Diag][latency]`：创建时启用/禁用/跳过原因与 `refreshMs/timeoutMs`，约每秒一行汇总（acquired、timeouts、gpuBusyTimeouts、repaid、repayTimeouts、debt、debtOverflowTotal、平均/最大等待、timeoutMs、signalIntervalMs），熔断一行（reason=signal-lost/wait-failed/queue-overflow，附 gpuBusyTimeoutsTotal）。不逐帧输出。
- 实测（SyncInterval 0）：句柄约 1 ms 内回补，正常情况几乎零等待（无压力 120 Hz：每秒 120 次获取、0 超时、0 欠账）；waitable 只在 GPU/合成吃紧时把排队压回一帧。`acquired` 每秒计数可直接读作实际出帧率。压力脚本下（GPU 约 35–55 ms/帧）开画布首秒约 2 次超时，之后每秒 1–3 次超时并当秒还清。

### 4. Validation & Error Matrix

| 条件 | 必需结果 |
|---|---|
| 句柄已发信号 | 立即返回，令牌持有直到成功 Present |
| GPU 慢、信号迟到 | 超时随 EMA 放宽，等待成功，不熔断 |
| 超时后 Present 成功 | 记欠账：Count/GpuBusy 超时后上限 32，Exclude/Neutral 上限 2；后续拿到令牌的帧逐帧补等还清；已满计溢出（GpuBusy 下溢出即熔断） |
| 开画布时 GPU 已慢 | 每次超时把下一次超时放宽 1.5 倍，几次内适应，不溢出 |
| 空闲后残留欠账 | 首帧补等立即返回并还清，不突发排队 |
| 窗口隐藏/最小化/交接/加载期间超时 | 只计统计，打断连续计数，不熔断 |
| 超时时上一帧 GPU 仍忙（其他程序抢占） | `GpuBusy`：不计数不打断，欠账按 32 记账，GPU 恢复后逐帧还清；只在连续 5 s 无信号或欠账溢出时兜底熔断 |
| GPU 忙连续 ≥ 5 s 仍无信号 | 恢复 `Count`，满足条件即熔断 |
| GPU 忙期间欠账超过 32 | 熔断（`QueueOverflow`），重建普通链清空队列 |
| 信号持续缺失 ≥ 8 次且 ≥ 1 s，或等待失败 | 熔断，重建不带标志的 FLIP，本会话不再尝试 |
| Present 失败或空裁剪 | 令牌保留，下一帧不重复等待 |
| 开关关 | DComp 创建普通 FLIP 链，设备级上限限流，不等待 |
| Win8.0 / ULW / Win7 | 不等待，行为与改动前一致 |

### 5. Good / Base / Bad Cases

- Good：主循环帧首等待 → 读输入 → 合成 → `Present1` 成功消耗令牌；设备严重吃紧时 `acquired` 下降但 `timeouts=0`。
- Base：正常负载下每帧等待 < 0.1 ms，帧率由预设帧率决定。
- Bad：把超时当失败跳过 Present；在帧中途直接换交换链；把隐藏期超时计入熔断；把等待耗时算进负载百分比；超时 Present 后不记欠账（每次超时永久多排一帧）；只在成功获取时更新间隔估计（GPU 慢的开头连续超时、欠账溢出）。

### 6. Tests Required

- `InkeysHeadlessTests/draw3_frame_latency_gate_tests.cpp`（`RunDraw3FrameLatencyGateTests`，`--frame-latency-gate-only`）：禁用不等、首获令牌、令牌消耗规则、自适应超时、EMA 空闲过滤、四种超时策略（含解析器只在主等待超时后调用一次、GPU 忙欠账按 32 记账与恢复后还清、忙转 Count 不按小上限溢出、Exclude 仍封顶 2、GPU 忙溢出熔断）、熔断阈值、等待失败熔断、还账补等失败熔断；欠账只在无令牌成功 Present 时记、GPU 抖动超时后在途帧回到 1、空闲后补等零等待、信号丢失时欠账封顶且计溢出、开画布 GPU 慢（60 ms/帧、初始超时 25 ms）≤3 次超时内适应且不溢出。
- 完整 Solution `Debug|ARM64` 构建，`InkeysHeadlessTests.exe --no-window`、`Inkeys.exe --draw3-control-fence-test`。
- 熔断路径没有故障注入开关，单纯加压不会触发；真实熔断只能代码审查 + 状态机单测证明。

### 7. Wrong vs Correct

Wrong：`if (WaitForSingleObjectEx(handle, timeout) == WAIT_TIMEOUT) return /*跳过本帧*/;` 或在 `PresentSwapChain` 无条件等待。

Correct：`PrepareFrameLatency(1000/target_fps, countable)` 在帧首有界等待一次，超时照常 Present；帧循环外的 Present 只在 `NeedsWaitBeforePresent()` 时以 `Neutral` 补等。

## Scenario: ULW 独立纹理、异步读回与合成对齐（2026-11-18）

### 1. Scope / Trigger

修改主画布 ULW 的最终目标、读回/复制/提交流程、提交节流与 DWM 合成对齐、`UlwDirtyRectPresenter`、相关完成点或 `EnableUlwAsyncReadback`/`UlwCompositionAlign` 时适用。来源任务 `11-17-ulw-texture-pipeline`（父任务 `11-17-win7-ulw-presentation` 阶段 B），设计细节见其 `design.md`。用户本机强制 ULW 实机认可（动态刷新率 60/120 Hz、60 Hz/预设 240、压力脚本）；Win7 Aero/Basic 实测并入阶段 D。

### 2. Signatures

- `TransparentPresentationController`：`BeginUlwFrame(frameStartMs, targetFrameMs)`（C1 帧开头探测）、`ServiceUlwBeforeFrameWait()`（帧尾累计脏区拷出）、`CompleteUlwBeforeIdle(textureValid)`（C3 空闲前）、`DiscardUlwAccumulated()`（光栅失败帧）、`UlwFramePhaseAdjustMs(frameStartMs)`（相位微调），均返回 `UlwFrameReport{waitedMs, failed}`；ULW 下 `SwapChain()` 返回空。
- 纯逻辑头：`Draw3.UlwReadbackPacing.h`（即时/流水自适应：连续 3 帧超预算且 Map 等待 ≥ 帧间隔 25% 进流水；每 500 ms 试一帧即时，≤ 帧间隔 90% 回即时）、`Draw3.CompositionClock.h`（`CompositionClock` 每 250 ms 重读 DWM 时序；`Invalidate()` 同时作废旧周期，DWM 关闭后不再重读时 ULW 节流回到显示器刷新率，`CommitDurationEstimator` 取 EMA 与最近 16 次最大值，`UlwCommitPlanner`、`ClassifyCompositionCadence`）。
- 配置 `Experimental.Inkeys3.Draw3.EnableUlwAsyncReadback`（默认 true，界面开关）、`Experimental.Inkeys3.Draw3.UlwCompositionAlign`（默认 true，与 Win7DwmCompositionAlign、DcompCompositionAlign 共用性能页选择项），启动快照经 `HostStartOptions` → `TransparentPresentationOptions`。
- Win7dwm 合成时机对齐（2026-11-21）：`FramePhaseAdjustMs` 中 DComp 与 Win7dwm 共用 `DcompPhaseAdjustMs` 相位算法，仅时钟来源不同——DComp 读 `IDCompositionDevice::GetFrameStatistics`，Win7dwm 读 `DwmGetCompositionTimingInfo(nullptr)`（与 ULW 对齐同源，时钟存于 `DwmBlurBehindPresenter::phaseClock`，随 presenter `Reset()` 清零）；只在主画布输出、`enableWin7DwmCompositionAlign` 开启时生效，诊断行 `[Draw3Diag][win7dwm-align]`，`EffectiveState().win7DwmCompositionAlign` 写入设备性能签名。截止余量沿用 `kCompositionDeadlineMarginMs`，Win7 实机效果待验证。

### 3. Contracts

- **无交换链**：ULW 主画布与运行期 DComp→ULW 降级、强制 ULW 都走 `TryInitialize` 的离屏分支，`InkRenderer::Resize` 接受空交换链。辅助 SelectionUlw 仍同步读回。
- **双槽异步读回**：两张 Staging 轮流，最多一条待完成提交，CPU 最多领先 GPU 一帧；每次拷贝入队后 `Flush`。完成点：C1 帧开头 `Map(DO_NOT_WAIT)` 探测一次（不拷出累计脏区）；C2 Present 内背压（上一条未完成则阻塞完成）；即时模式在 Present 内当场完成；帧尾拷出累计脏区；C3 每个空闲等待前阻塞完成并拷出累计脏区（停笔最后一帧必上屏）。整帧（Resize、恢复、输出交接、清屏）一律当场完成、不节流。
- **回执**：`Present` 成功 = 已写入最终纹理并进入提交流程，与 DComp `Present1` 同口径；实际上屏晚 `commitLag`。延后完成失败 → `SetFailure` + 下一次整帧读回，帧循环 `RequestFullPresent`。光栅失败帧 `DiscardUlwAccumulated`，之后任何收尾都不读回该纹理。
- **节流**：预设帧率高于刷新率时每个刷新周期最多提交一次 ULW，跳过帧合并脏区；简单间隔规则按刷新周期推进槽位（保留余数，落后超一周期重新起算）。强制提交（整帧、C3、熔断收尾）从本次提交重新起算，不挤后续普通提交。
- **刷新间隔**：DWM 合成时取 DWM 时序，否则窗口所在显示器刷新率，再失败 60 Hz；启动、`WM_DWMCOMPOSITIONCHANGED`、Resize 时重测并记 `[ulw-dwm]`。
- **合成对齐**：仅主画布 ULW + DWM 合成 + 即时模式 + 对齐开启。预设高于刷新率：下一帧来提交也赶得上截止（`nextVBlank − 2 ms`）就本帧只合并脏区；预设等于刷新率或其约数：帧尾等待微调相位（每帧 ≤ 帧间隔 10%）；非约数不调相位。提交耗时估计只记入队后当场完成的非整帧提交（整帧与延后完成不计入，否则对齐时机偏离约 16 次提交）。动态刷新率靠 250 ms 重读跟随，空闲后首帧立即重读。
- **SIMD 复制**：Staging→DIB 单遍 SSE2/NEON，命中 α 修正、全透明与预乘检查逐字节等于标量版；像素诊断采样帧仍走标量。
- **口径**：Map 阻塞计入等待、不计入工作耗时（Present 内经 `ConsumePresentLatencyWait`，C1 直接累加，C3 只累加 `frameLatencyWaitMs_`）；逐行复制与 ULW 调用计入工作耗时。Map 阻塞是在等 GPU，不是人为等待：画布调试与设备性能的无限制渲染耗时**保留**它（不进 `pacingWaitMs`）。
- **熔断/开关**：`Map(DO_NOT_WAIT)` 非 `WAS_STILL_DRAWING` 错误且设备未移除 → 本会话改同步读回并整帧读回；开关关闭 = 同步读回、不节流、不对齐。
- **诊断**（Debug）：每秒 `[Draw3Diag][ulw-pipeline]`（mode、immediate/deferred/probeHit/backpressure/frameEnd/beforeIdle/skipped、mapWait/commitLag/rows/ulw 均值与最大）与 `[Draw3Diag][ulw-align]`（aligned、periodMs、marginMs、leadAvg/Min、lateCount），模式切换与对齐启停原因各一行。`commitLag` 是本次提交里最早一帧到 ULW 返回，节流合并时自然偏大，不等于最新帧延迟。

### 4. Validation & Error Matrix

| 条件 | 必需结果 |
|---|---|
| GPU 跟得上 | 即时模式，延迟同同步路径，`map_wait` 只等本次拷贝 |
| GPU 拖慢（大橡皮、加压） | 进流水，CPU 最多领先一帧，背压阻塞完成，不堆积 |
| 预设 240 / 屏 60 | 每秒提交 ≤ 约 60 次，其余帧 `skipped`，`lateCount` 接近 0 |
| 停笔进入空闲 | C3 完成并拷出累计脏区，最后一帧上屏 |
| Resize / 输出切到 SelectionUlw | 丢弃或先完成主画布待完成提交，辅助走同步 |
| 光栅失败帧 | 不读回被部分覆写的纹理，下一次整帧 |
| DWM 未合成 / 时序读取失败 | 不对齐，按显示器刷新率简单节流 |
| 异步开关关 | 同步读回、每帧提交，独立纹理与 SIMD 保留 |

### 5. Good / Base / Bad Cases

- Good：压力下 ULW 进流水后每秒 20–50 次提交、约一半背压完成、`commitLagAvg` 有上限，笔迹不越拖越远。
- Base：普通书写即时模式，`mapWaitAvgMs` 约 0.3–0.5 ms，`leadAvgMs` 约 3–6 ms。
- Bad：在帧开头拷出累计脏区（用上一帧旧画面占周期）；把整帧提交耗时计入对齐估计；Map 阻塞计入工作耗时；把 `commitLag` 当成最新帧延迟。

### 6. Tests Required

- 无窗口：`InkeysHeadlessTests.exe --ulw-readback-pacing-only`、`--composition-clock-only`（120/90、240/165、240/60 等长期提交率与对齐判定）。
- `Inkeys.exe --draw3-ulw-pipeline-test`（WARP + 从不显示的分层窗，5 场景异步/同步 DIB 逐字节一致）、`--draw3-ulw-copy-benchmark`（SIMD 与标量对照）。
- 完整 Solution `Debug|ARM64` 构建。自检参数按 `lpCmdLine` 全等匹配，PowerShell 用 `& .\Inkeys.exe --xxx | Out-File` 运行，不要用 `Start-Process -ArgumentList`（尾空格会误启动产品）。
- 实机：强制 ULW 下书写、大橡皮、漫游、清屏、选择态切换；预设 120/240 对 60/120 Hz 与动态刷新率；压力脚本；Win7 Aero/Basic 归阶段 D。

### 7. Wrong vs Correct

Wrong：`Present -> Map(READ, 0) -> 复制 -> ULW`（GPU 慢时整帧串行等待）；或每帧都 ULW 提交而不管刷新率。

Correct：`Present -> 拷贝入槽 + Flush -> 背压完成上一条 -> 即时模式当场完成 / 流水模式留给下一帧 C1/C2`，预设高于刷新率时按周期只提交最后赶得上合成的一帧，空闲前 C3 收尾。

## 来源任务与验证状态

- 源任务历史统一保存到 `.trellis/tasks/archive/2026-08/draw3-source/`；其中 `active/` 保留源快照的 `in_progress` 状态但不进入目标 active task 列表，原 2026-07/08 归档按月份保留。
- 截至 2026-08-16，文件/资源映射、固定库 ABI、HWND/owner/Z 序、独立设备和唯一 RTS 约束已完成静态审计；ARM64 Debug/Release Solution 全量 Rebuild、`--no-window` 纯逻辑测试和隐藏 HWND 的真实 DComp/DWM2/DWM/ULW 合成测试均通过。测试按 DComp-compatible 与 legacy 两个顺序生命周期运行，并验证样式回调结果与实际样式一致；产品启动使用同样的显示前顺序重建合同。

## RuntimeMetrics 有限软件证据（2026-09-30）

- Session 的唯一 render owner 预分配固定 payload，总预算32MiB（不含 allocator metadata），open-address 去重表负载不超过0.5，最多64 pending；这些是诊断容量，不限制产品准入或减少输入。超容量保持 seen/dropped/invalid/missing 分母，不覆盖前缀，不热扩容/写盘/log。
- 每个真实 Down 只登记一次实际源 QPC/tool/device 和 opaque record值+generation，保存数值不延长或读取ContactRecord寿命。布局/当前frame/output/content身份为完整proof；失败不能通过lastConsumedSequence、hasContent revision或old snapshot推定采纳/权威像素。
- 同步记实际Present attempt/result。Stored proof可在Up/recycle后按纯值保留，失败后只能在同一当前权威内容的新成功帧确认；Live/Laser必须当前帧重新Stage，BeginFrame不能借用旧活动层proof。旧API/无proof一律legacy/unverified，不宣称正式Down landing。
- schema2区分attempt/success/failure/unknown、finite invalid/drop/missing和不支持项。tool按真实enum映射。统计仅有限有效分母；小于1000有效样本P99=null，空值null，legacyThresholdMet不是releaseVerdict。WriteJson只在owner结束后离线create-new，不覆盖已有用户文件。
- U1/M01–M16直接测试真实Session/Coordinator与错误身份/失败/精确帧restage，Debug CPU probe绿和独立review只证明数值合同。实际Controller normalRun/PresentFrame采用源、Host是否创建Session、phase和三轮完整DComp/ULW轨迹必须另由U2/U3证据确认；未实现的接线不能记PASS。
- Laser的正式Down/Up landing在首次有限proof中不支持，但真实帧成本、Hold/Fade/particle、输入语义和长期资源仍必须单独调查。Down/Move/Up逻辑提交、软件Present return、光学像素可见及GPU duration分别报告，不用一种替代其它。

## 共享 UInk 文件层（2026-11-26 更新）

旧 `uink_file.cpp` 的 SaveUInkFile、temp/backup/new-recovery sibling 路径、strong source revision/SHA 与锁已随 C1.4 删除。现行文件层是共享 `draw3.uink_store`（主产品与模型器测试共同编译），合同见 [uink-storage.md](uink-storage.md)：同目录 `CREATE_NEW` 临时文件、叶名不长于目标叶名、`MoveFileExW(WRITE_THROUGH)` 不覆盖发布（只有空闲整理使用 `REPLACE_EXISTING`）。不承诺任意长路径（不做 `\\?\` 扩展路径）；不授权按后缀清理未知文件。

## Whiteboard 页级 UInk 与编辑历史合同（2026-11-26 更新）

白板使用 `Draw3.PagedInkStore`（与 PPT 共用的按页追加服务）与 L3 `draw3.uink_draw3_v11`；旧 `whiteboard_store`、`draw3.uink_page_file`、`current` 索引、版本文件与 `extra["inkeysWhiteboardHistory"]` 历史 JSON 已删除。产品范围与撤回语义见 [whiteboard.md](whiteboard.md)，格式、保存时机、读取容错与驱逐许可见 [uink-storage.md](uink-storage.md)。

- 每个 Draw3 运行实例一个白板文件（`<root>\whiteboard\YYYY-MM-DD\HHmmssfff_<文件GUID前8位>.uink`），首次写入时创建；同进程关闭重开白板续写，新进程新建，不读旧文件。
- 绘制线程只截取不可变单页快照（当前区间 + 可用时的上一区间、背景、视角）并消费回执；编码、写盘、按页读取与 L3 导入在 worker。保存回执以页修订、边界代次与页身份仲裁；只有确认落盘、非当前页、非加载目标、未降级且文件健康时才驱逐，且须持有驱逐许可。
- 冷读回执携带页面及运行 generation，安装前核对 active workspace、待加载页、generation 和 pageGuid；成功才成对恢复内容/主题并切页。页身份/结构错误时保留原页，部分损坏时安装可显示内容并 Warn。
- 必须验证多页与主题空页 roundtrip、Clear 前后时机与拼接、过期回执、写失败与封闭、快速返回，以及至少 100 个非空页的正常卸载（`--draw3-whiteboard-storage-test`）。GUI/PPT/任务栏验收不由无窗口测试替代。

## 启动输入回退

完整 RTS → 基础 X/Y RTS → Win32Mouse，每档安全停止/排空后才进入下一档。Host按InputReady放行；RTS与窗口鼠标绘制互斥。鼠标owner线程启停、捕获和最终保存的合同见input-and-ink.md。迁移不新增性能采集或资源探针。

## 双画布底行与非全屏策略（2026-10-19）

- `Drawpad` 与 `DrawpadPresentation` 在 Desktop/PPT 的实际可见/输入区域始终排除目标屏幕最底 1 **物理像素**；不依赖任务栏方向、autoHide、UI 倍率或 DPI。由 Window Service owner 在线程内设置 window region，保留完整 HWND/client、Host/backbuffer、RTS 标尺和文档坐标；区域外笔迹不删除、不改写持久化。
- 两窗首次显示前设置公开的 `NonRudeHWND` 属性；调用者传入 WS_VISIBLE 也必须先撤掉，策略成功后才显示。`MarkFullscreenWindow(FALSE)` 只撤销显式标记，不能替代禁止 Shell 自动识别全屏的属性。
- Whiteboard 恢复两画布创建时的原 region/属性，继续由 Freeze/root 作为既有全屏锚点。退出、进入失败和窗口重建均恢复相应场景；selection 固定穿透、单 Host 与 owner 链不变。
- scene、实际 bounds/monitor 或 HWND 变化才重新应用；两个角色共同隐藏、应用、核对并恢复可见性后才确认白板 mode。失败逆序回滚；原状态可信、几何未变且完整回滚时保留旧 applied key 并停止内部重试，避免对原场景重复隐藏/显示；首次空 key 保持空值，后续显式请求仍可应用。旧 region 不适用于新 bounds、回滚未收敛或已有 dirty/恢复状态时保留双隐藏及原显隐意图，交既有 owner 循环 250ms 失败重试，正常无额外轮询。后来的 Hide/Hidden/HideAll 优先于保存的恢复显隐；连续失败即使已清旧 applied key，也必须保持双隐藏直到真实成功。
- 2026-11-20 起（任务 `11-20-draw3-canvas-gesture-fullscreen`）：上面“两窗始终排除底行”改为按角色解析 `CanvasPolicyKey.keepNonFullscreen`（`ResolveCanvasKeepNonFullscreen`）。`DrawpadPresentation` 在 Desktop/PPT 仍排除底行并设 `NonRudeHWND`；`Drawpad` 默认不排除、不设属性，让 Shell 认定全屏，使 `DisableTouchWhenFullscreen` 屏蔽边缘手势（绘制态下自动隐藏任务栏不升起，选择态由辅助窗兼容）。设置“窗口和显示器 → 窗口 → 其他选项 → 桌面画布绘制时使用非全屏窗口”（`UI.DesktopCanvasNonFullscreen`，默认关）开启后恢复旧行为；`Service::SetDrawpadNonFullscreen` 唤醒 overlay owner 按键差异重算，不置 `canvasPolicyDirty_`。只有全屏意图变化（几何、场景、样式均未变）时原位改 region/属性，不走双窗隐藏事务，失败再回退完整事务；2026-11-20 真机确认：原位修改后 Explorer 会重新分类，仅去掉底行与 NonRude 即可屏蔽边缘手势，`MarkFullscreenWindow` 仍只用于白板。
- 2026-11-20 ULW 单窗口选择态：主呈现实际为 ULW（`PresentModeUsesAuxiliarySelection` / `HostModeUsesAuxiliarySelection` 为 false）时，`Bridge::SelectionUsesAuxiliaryOutput(selection, workspace, auxiliaryAvailable)` 恒为 false：桌面/PPT 选择态仍输出到 `PrimaryDrawpad`，Drawpad 保持可见并沿用稳定态 `SyncDrawpadClickThrough` 的 `WS_EX_TRANSPARENT` 穿透；`ResolveDrawpadPresentationSurface` 返回 Primary（空页也不隐藏），不做辅助全帧净化校验，选择态切换不重发输出目标、不强制整帧，点击承接垫底（α=1/255）保留。辅助前置 HWND 仍在窗口链中但不初始化 presenter、保持隐藏；运行期回退到 ULW 时恢复分支当帧把辅助目标改回主画布，已有读回像素由隐藏回执回收。此时 Drawpad 的底行策略按状态切换：`Service::SetDrawpadSelectionNonFullscreen` 在选择态保留底行与 NonRude（兼容自动隐藏任务栏），绘制态回到全屏策略；只改全屏意图时原位更新。调试信息“辅助前置表面”显示“由画布承担”。DComp/Win7Dwm 行为不变。
- `Window.CanvasPolicy.h` 的生产区域和双窗事务 helper 由 Headless 无 HWND 测试直接覆盖；测试不证明真实 USER32 重入、DComp/ULW 可见裁剪或 Shell 分类。既有全屏 COM 链仍为 best effort；GUI/Shell/旧系统结果单独记证据。已有 capture 按原输入所有权收尾，不为底行策略擅自取消笔迹。

## 三态过渡与实际选择态准入（2026-10-27）

- Host接纳工作区Pending时先关闭基础新Down门，以当前协调epoch绑定；只同epoch完成可撤其自身原因，旧false不能开放新pending。同epoch已退休的旧true也不能复活。停止/新run按实际生命周期复位，不用业务版本替代Host代际。
- Pending原因OR到现有stop/fatal/recovery/load/scene/UI-ready，不能整体清AdmissionBlocked。墨迹shortcut baseline也不得绕过这些适用原因；Release、ControlWake、目标准备、成功帧/UI回执与真实终态drain不受此新门阻挡。BasicControl和系统/Bar安全动作保持各自资格。
- 物理鼠标可在RTS成功路径以TDK_Mouse进入MouseLeft/Right；Win32 fallback的选择态拒绝不足以覆盖它。DrawingController对所有workspace的实际Selection新Down统一DiscardUntilTerminal，不能仅限白板，不能因稍后切Pen补画旧尾事件；正常非Selection工具/临时擦除语义不变。
- 产品已发布的工具不等于绘制owner已应用。协调使用真实已应用产品/工具/选择凭据与Host代际，UI稳定工具按Committed对应记忆，不能仅看ActiveTool=Pen推断选择尚未应用。
- 生产无窗口probe只证明实际共用拒收操作、ContactInputCoordinator/DrainIngressBatch或Host实际准入接缝；私有Run/Service未动态执行部分另做源码审查，不冒充真实Win32/RTS设备/任务栏实测。

- 过渡准入setter绑定真实HostGeneration及请求epoch：旧run的相同数字epoch不能设置或撤销新Host的门。完成只撤自身Pending原因，不能清加载、恢复、停止或fatal原因；最小化Whiteboard继续闭门，恢复使用新视图版本。工具完成凭据读取owner实际appliedProductRevision/appliedTool，不用Bridge已发布revision冒充应用成功。

## 画布调试选项通路（2026-11-05）

- 通路：设置页/启动同步/状态位变化 → `Host::SetCanvasDebugOptions` → `DrawingController::canvasDebugOptions_`（仅绘制线程读取，Host 原子即可，未加 WindowControl 原子）。
- “可视化模式”位以**进入时的 state-mode revision** 保存：`IsCanvasDebugVisualActive()` = 开关开且该 revision 仍为当前。任何工具/模式切换都会 bump revision 从而自动退出，无需逐个改 `ChangeStateModeTo*`；开关关闭也会清除。
- 注意：同笔/同形状重复点击会 bump revision 但不走 `SyncDraw3State`，这两条路径需显式 `PublishCanvasDebugOptions()`。
- 已知限制：绘制设备或笔宽上下文变化也会 bump revision 并静默退出可视化模式，A1 按钮状态下次 Bar 刷新才同步。
- 可视化与选择/绘制/橡皮/几何/穿透互斥：底层虽借用一个标注工具身份让 Draw3 收到接触，Bar 在可视化期间必须把这些工具按钮显示为未选中（`ApplyMainPresentationLocked`、各 `Update*ButtonStyle`、`PresetHoming`、橡皮属性栏），且它们的点击处理不能把“底层身份 == 当前工具”当作已选中（否则只会展开属性栏而不 bump revision，无法退出）。打开“画布调试”开关会自动进入可视化（`SetCanvasDebugEnabled` → `EnterCanvasDebugVisualLocked`）；启动时已持久化为开启则不自动进入。
- 实现细节与探测接触合同见 `native/runtime-and-rendering.md` 同名场景。
- 调试板接触表读取的是绘制线程的 `ContactSnapshot`:`source.kind` → `Src`,`record->TabletContextId()/ContactId()` → `Id`,整体输入通路取自 Host 的 `HostInputMode`(经 `SetCanvasDebugInputMode` 下发,数值 1/2/3/4 = RTS 扩展/RTS 基础 X/Y/Win32 鼠标/WM_POINTER)。鼠标兼容通路与 WM_POINTER 的 contact 没有 RTS 编号；Pointer 模式下真实鼠标仍显示为 Win32 通路。速度在 Overlay 内由相邻快照测得,不是管线里的估计值。
- 调试板位置:锚点为“最大板子(全部列、满行数)在画布内居中”的左上角,`left = max(0, (canvasW - capacityW) / 2)`、`top = max(0, (canvasH - capacityH) / 2)`;内容变化只改右端、下端,不要再按当前尺寸居中(否则每次增减行整块板子会跳动并扩大脏区)。输入到上屏延迟在 `Present` 成功且非调试自刷新帧之后用 `OnPresented(QPC)` 结算。

## 产品停机时的导航 owner 握手（2026-11-14）

### Scope / Trigger
修改 StopProduct、窗口消息转发或导航 owner 退休路径时适用。
### Signatures
Draw3.TouchpadNavigation.h 的 Detail::kTouchpadNavigationMessage 与 IsTouchpadNavigationStopMessage(message, operation)；WindowController::StopTouchpadNavigation。
### Contracts
StopProduct 先关闭普通产品调用，但 DrawpadMsgCallback 和 ForwardProductMessage 两层都必须放行精确的 MouseInputOwner Stop / TouchpadNavigation Stop。触控板仅低 Stop 位为1的对应消息放行；owner继续校验目标 HWND、this 和 attach identity，退栈后发出停止确认。DM隔离不等于可以跳过排队 owner 消息退休。
### Validation & Error Matrix
普通 update/其他消息仍经过停止门；旧身份不能确认新 attach；实际未收到停产证明仍沿原超时和 FailUnprovenProducerStop，不能将超时当成功。
### Good / Base / Bad Cases
Good：关闭产品准入后，合法 Stop 仍到 owner并确认。Base：普通运行更新不变。Bad：以 ProductRunning=false 为由吞掉停止自身需要的确认请求。
### Tests Required
分类正反例加真实隐藏 Host 的 StopProduct 返回后证明（SF48）。只检查 ProductRunning=false 或功能断言完成，不能证明资源已经安全停止。
### Wrong vs Correct
错误：放行所有导航消息或延长超时掩盖丢消息。正确：只放行精确 Stop，保持 owner 身份和失败保护。


## Scenario: 设备性能看板计数与移交（2026-11-18；2026-11-19 帧率口径轮）

### 1. Scope / Trigger
修改 Draw3 帧尾、空闲等待分支、呈现器生效状态、Host 启停顺序，或 `Draw3.DevicePerformance*` 文件时应用。看板只读这里产生的统计，不额外采样。

### 2. Signatures
- `Draw3.DevicePerformanceModel.h`：`Dimension`、`ToolDimensionMask(int drawingTool)`、`FrameSample`、`Tally::Add(mask, sample)` 与 `Tally::display`（`DisplayRange::Observe(hz)`）、`Signature`/`NormalizeSignature`、`MergeTally(store, signature, date, now, counters, display)`/`MergeStore`、`MakeFigure`、`BuildReport`、`ClassifyFigure`。纯逻辑，无 Windows 依赖（2026-11-18 起不再计算帧率建议）。
- `Draw3.DevicePerformanceJson.h`：`SerializeStore` / `ParseStore`（jsoncpp，字符串进出）；`kFileVersion = 4`，计数器为 8 元数组 `[frames, costMs, timedFrames, displayedFrames, intervalMs, missed, computeFrames, computeIntervalMs]`（渲染帧按 DWM 合成周期计数、去掉限制间隔），日桶带 `display: [minHz, maxHz]`，版本 1–3 文件按 schema 不符改名 `.bad`，不兼容；签名项 `dcompCompositionAlign`（阶段 E 后）与 `win7DwmCompositionAlign`（2026-11-21，仅 Win7dwm 有意义，键后缀 `-walign`）为追加的可选字段，缺键按未对齐读入、不升版本。
- `DevicePerformanceLedger`（`Draw3.DevicePerformanceLedger.h/.cpp`）：`Start(path)`、`Stop()`、`SetCurrentSignature`、`MarkBusy()`、`Submit(signature, tally, segmentEpoch)`、`SetRecordingEnabled`、`Clear`、`Snapshot(knownRevision, out)`。
- `TransparentPresentationController::CommittedPresentCount()`（DComp 成功 Present1 + 主画布/辅助 ULW 成功 UpdateLayeredWindow 次数，单调递增）、`LastCommittedPresentMs()`（最近一次提交完成时刻）、`SampleDisplayTiming(nowMs)`（DWM 合成时序 `CompositionTimingSample`，周期保留小数，约 250 ms 重读一次）、`FrameLatencyWaitReport::pacingWaitMs`；`DevicePerformance::RefreshSlotCounter`。
- `TransparentPresentationController::EffectiveState()`、`InkRenderer::UsesZhaoxinCompatibleUpload()`：签名只读主画布实际生效状态。
- `Host::DevicePerformanceSnapshot / SetDevicePerformanceRecording / ClearDevicePerformance`；`HostStartOptions::devicePerformancePath`（空 = 只在内存记录）。

### 3. Contracts
- 帧内只做固定计数器加法：无锁、无分配、无 I/O。
- **三个帧率口径**（与画布调试 HUD 共用同一份逐帧测量）：
  - 计算帧率：帧循环推进速度，帧间隔 = 本轮开始到下一轮开始，只在本轮以帧率截止等待结束时有效（`markPendingFramePaced`；空闲、掌触期限、错误退避等分支结束的轮次无效），含无脏区不 Present 的帧。
  - 渲染帧率：有脏区且 Present 成功的帧里，本轮有真正提交且提交完成时刻落进**新 DWM 合成周期**的帧数 / 这些帧的帧间隔之和。合成周期按 `RefreshSlotCounter` 判定：取不早于提交时刻的合成截止（垂直同步 − `kCompositionDeadlineMarginMs`），与上一次计数的截止相差不到半个周期视为同一周期；没有合成时序时每次提交都算。无脏区轮次完成的 ULW 延后提交也推进周期，但不计入上屏帧数。ULW 节流合并跳过的帧照常画进纹理，计入渲染帧与耗时，但不上屏。必须按周期计：DComp 以 `Present1(0, …)`（SyncInterval 0）提交，**waitable 不会把帧循环压到刷新率**——实测画布 240、屏幕 120 Hz 时帧循环与 Present1 都是约 240/s，DWM 每次刷新只显示最新一帧。不能用“min(提交帧率, 刷新率)”封顶：那只是由刷新周期推出的上限，显示值永远是整数刷新率。看不到 DWM 内部丢帧。
  - 无限制渲染帧率：渲染帧数 / Σ(进入帧率截止等待前的整帧耗时 − `framePacingWaitMs_`)。帧率截止等待与 DWM 对齐相位调整在终点之后自然不计；帧尾 `serviceUlwBeforeFrameWait` 在终点之前，等 GPU 的 Map 计入。
- 一轮的测量挂起在 `PendingFrame`，在下一轮 `frameStartMs` 之后结算（那时才知道帧间隔与提交计数）；Run 正常退出前以“帧间隔无效”结算最后一轮。
- 日桶记录计数期间测得的刷新率范围（四舍五入整数 Hz，只用于显示）。
- 负载百分比**只看帧循环能否按画布帧率推进**：耗时占比 = 平均无限制渲染耗时 / 画布帧间隔；缺口占比 = 画布帧率 / 计算帧率，> 103% 时取两者较大值（至少超载），否则取耗时占比。掉帧 = 帧间隔 > 1.5 × 画布帧间隔，占比 > 10% 时至少偏紧。GPU 吃紧时 DComp 的 waitable 阻塞、ULW 的 Map 等待都会拖慢帧循环，所以照样能测出。
- **渲染帧率不参与负载**：它含显示器刷新率与呈现同步损失。实测 ULW 异步读回 + 对齐、画布 120：计算帧率 120.4、耗时 19%，只有约 9% 的合成周期没有新内容（读回在“即时/延后完成”间切换时两次 UpdateLayeredWindow 落进同一周期），渲染 106；若用“限制帧率 / 渲染帧率”定档会误报超载。也不要再引入“限制帧率”：按帧加权的 Σ限制间隔 与按时间计的渲染帧率不可比（曾出现渲染 112.5 > 限制 104.3）。
- 不能直接用“整帧耗时含 waitable 等待 / 帧间隔”：waitable 等待含显示节拍，空闲设备也会显得很忙。
- 计数帧：不是画布调试板自刷新帧（板子自刷新帧只算计算帧，不算渲染帧）、不是一次性重帧（设备恢复、合成变化、Resize、共享层重建、画布命令出队，用帧内局部标志判断）、不是 `outputTargetChanged`、不是 `selectionUsesAuxiliary`（桌面/PPT 选择模式辅助输出），画布调试可视化未开启，记录开关开启，且维度掩码非空。
- **不得排除 `selectionMode`**：白板移动模式就是选择模式，漫游只在其中发生。**不得用 `forceFullPresent` 作为排除条件**：每个平移帧都强制全帧。
- 维度掩码在 `if (hasEndedStroke)` 之前、结束的笔画移出 `active` 之前计算，跳过 `palmObservationOnly` 与 `cancelled`。Pan 位取 `navigationInProgress || canvasPan.Active()`；激光 `Hold/Fade` 补 Laser 位。多工具同帧各维度都计，总体只计一次。
- 签名每个计数帧比较一次。变化时把旧签名的段拷进第二个预分配槽，空闲时再移交并调用 `SetCurrentSignature`，帧内不调用任何加锁接口。
- 移交只在循环顶部真正空闲分支 `completeUlwBeforeIdle()` 成功之后，以及 Run 正常退出收尾处。异常退出路径丢弃在途统计。
- 写盘：一段的第一个**实际计入**的帧 `MarkBusy()`（原子写，同时返回当前清除代次，存为本段代次；没计入的帧不标记，免得一直挡住写盘）。只有计算帧、没有渲染帧的段移交时不入账，`Submit` 清除忙碌标志，并在账本锁内复查：记录已关闭或段代次与当前清除代次不同（段内点过“清除数据”）时整段丢弃。写盘线程只在不忙碌、记录开启且距上次写盘 ≥ 30 s 时写，Stop 时写最后一次（记录关闭时也不写）。原子写复用 `PptSettings::WriteAtomically`。
- Host：账本在 `autoSave.Start` 之后、绘制线程创建之前启动。Stop 在每条路径的绘制线程 `join` 之后调用，含 3 条启动失败路径和 Stop 早退分支，Stop 幂等。DComp 失败后会以 ULW 重启 Host，同一路径不重读文件。

### 4. Validation & Error Matrix
| 条件 | 必须行为 |
| --- | --- |
| 记录关闭 | 帧内不算掩码、不累加；移交时丢弃在途段；写盘线程不写；坏文件不改名 |
| 加载时文件存在但读不出 | 本会话禁止写盘（不能用新数据覆盖历史）；下次重新加载时重新判定 |
| 坏文件且记录开启 | 改名 `.bad` 后从空开始；改名失败则本会话禁止写盘 |
| Start 后、加载完成前清除 | 加载结果按 Start 时固定的代次作废 |
| 账本已停止后清除（关机时设置页晚于 Host） | 在调用线程同步删除文件 |
| 运行中熔断、回退或转 WARP | 新签名自然生效，旧段保留在旧签名下 |

### 5. Good / Base / Bad Cases
- Good：白板移动模式拖动画布，漫游维度有数据；激光抬笔淡出期间计入激光；GPU 压力测试下渲染帧率掉到限制以下，看板显示超载。
- Good：画布 240 FPS、120 Hz 屏、DComp waitable：计算帧率约 240，渲染帧率按合成周期实测（约 119.x），耗时占比按 4.17 ms 计，不误报超载也不虚报 240 渲染帧率。
- Base：画布调试只开数据板时照常计数，只有板子自刷新的帧不计。
- Bad：帧尾检查 `graphicsRecoveryPending_`（到帧尾已被清零）；在帧尾从 `active` 取掩码（抬笔帧已被移除）；帧内调用 `Submit`；把 ULW 阻塞 Map 当人为等待扣掉（GPU 吃紧时无限制渲染帧率虚高）；用静止接触的轮次算渲染帧率（无脏区帧不是渲染帧）。

### 6. Tests Required
`InkeysHeadlessTests --device-performance-only`：映射、累加（渲染帧/计算帧/帧间隔无效/掉帧/刷新率范围）、帧率与负载口径（跟得上、跟不上、3% 容差、显示器限制、ULW 节流、无帧间隔回退）、签名规范化、日桶淘汰、报告回退与刷新率范围合并、档位分类、JSON 往返/坏文件/旧版本/单桶非法，以及账本文件级场景（坏文件 `.bad`、Stop 落盘、重载合并、同路径重启不翻倍、清除删文件、记录关闭时坏文件不动且不被覆盖）。帧尾计数条件没有无窗口整循环测试，需要实机验证。

### 7. Wrong vs Correct
错误：签名变化时在帧尾直接 `Submit` 旧段。正确：拷入第二个槽，空闲时移交。

## L0 局部清除（2026-11-20 阶段 A，R7）

### 1. Scope / Trigger
书写每帧 `ShouldRebuildSharedL0` 分支对共享 L0（Add BGRA8 + Retain R16F，整屏）的清除。原先每帧两次整屏 `ClearRenderTargetView`（2880×1920 约 31.6 MiB/帧）。抬笔、重建、恢复、形状等其余 `ClearOperatorLayer(L0)` 调用点本阶段不变（阶段 B）。

### 2. Signatures
- `InkRenderer::SetOperatorTarget(layer, const RECT& writeBounds)`：绑定并声明本次绑定期间写入的像素范围（画布像素，可超出画布，空矩形表示不写）。仅 L0 记账。
- `InkRenderer::SetOperatorTarget(layer)`：对 L0 视为“写入范围未知”。
- `InkRenderer::ClearOperatorLayerContent(layer)`；常量 `kOperatorContentClearMargin = 2`。

### 3. Contracts
- **不变量**：L0 在记账范围 `l0Content_.bounds` 之外处处为 Add=0、Retain=1。
- **先声明、后绑定**：记账在绑定时完成（先于绘制），批次上传中途失败只会多清。三个写入点必须声明：`DrawL0LiveComposite`（荧光笔取 `l0HighlighterGeometry.bounds`；普通笔取 `currentL0Rect`，单点圆点右界再加 `ceil(max(0.25, 0.05r)) + 1` 覆盖第二端点右移）、`DrawActiveShapePrimitives`（逐对象/逐批 `RuntimeShapeBounds`）、构造预览（`shapeBoundsRect`）。新增 L0 写入点必须走带范围的重载，否则下一次清除退回整屏。
- **清除判定顺序**：自上次清除以来无写入（范围空且无未知写入）→ 不清（纯橡皮、纯激光接触）；未知写入 / 无 `ID3D11DeviceContext1` / 设备 `D3D11_FEATURE_D3D11_OPTIONS.ClearView` 为假 / 外扩后面积超过画布一半 → 整屏 `ClearOperatorLayer`；否则范围外扩 2 px、裁剪到画布后对 Add、Retain 各一次 `ClearView`。`ClearOperatorLayer(L0)` 把记账重置为干净；L0 纹理创建/释放（Resize、重建、设备恢复）置为未知。
- `ClearView` 能力在 `Init` 中与 `ID3D11DeviceContext1` 一并确定，缺任一项 `context1_` 为空。
- 合成与 Present 的脏区不变（`frameDirty` 已含 `lastL0Rect ∪ currentL0Rect`）。

### 4. Validation & Error Matrix
| 条件 | 必需结果 |
|---|---|
| 两处声明写入 | 并集外扩后清除，读回 L0 全部复原 |
| 声明范围外已有内容 | 局部清除不触碰 |
| 清除后无新写入 | 再次清除跳过 |
| 未声明写入 / 无 ClearView / 面积 > 50% | 整屏清除 |
| 形状合成矩形比几何包络大 1 px | 由 2 px 外扩覆盖 |

### 6. Tests Required
- `Inkeys.exe --draw3-renderer-upload-test`（WARP 离屏，含 L0 局部清除像素读回：生产记账链路、跳过分支、未声明回退、无 ClearView 回退）。
- 生产探针：`--draw3-renderer-pixel-test`、`--draw3-shape-renderer-test`、`--draw3-shape-focus-hidden-test`、`--draw3-palm-eraser-test`、`--draw3-pen-taper-test`、`--draw3-control-fence-test`、`--draw3-canvas-pan-feel-test`、`--draw3-whiteboard-pattern-test`。（`--draw3-hidden-test`、`--draw3-eraser-hidden-test` 在 cf5160ed 基线同样以 127 失败，为既有问题。）

### 7. Wrong vs Correct
- 错：绑定后再报告范围并清除“未知”标志——多指/形状连续绑定时，后一次报告会掩盖前一次未报告的写入。对：绑定时声明，未声明的绑定一律置未知。
- 错：只检查 `ID3D11DeviceContext1` 是否存在。对：同时检查 `ClearView` 能力位（Win7 平台更新下旧驱动可能有接口无能力，清除静默失效会留残影）。

## Scenario: 操作层写域跟踪、抬笔合成与窗口两段交接（2026-11-22 阶段 B）

### 触发条件

修改任何写入 L0/L1 的绘制路径、L0/L1 的清除、L1∪L0 到 L2 或到屏幕的合成、抬笔帧流程、图形临时层，或墨迹主窗与辅助窗之间的显隐切换。

### 合同

- **写域不变量**：L0、L1 在已登记写域之外处处为单位操作（Add=0，Retain=1）。写这两层只有三种合法方式：`SetOperatorTarget(layer, rect)` 事先声明不小于实际写入的范围；`BindOperatorTarget` 后由 `NoteOperatorWrite` 补登记；失败或范围不可知时 `MarkOperatorLayerUntracked`。不声明范围的 `SetOperatorTarget(layer)` 视为未知。通用图形的合成矩形比几何外框各边多 1 像素，声明范围必须按合成矩形。
- **清除**一律走 `ClearOperatorLayerContent`：没写过跳过；未知或无 `ClearView` 整屏；写域面积和（外扩并裁剪后）超过画布 1/16 整屏；否则按矩形 `ClearView`。紧挨整屏清 L2 的四处仍用整屏清。不得为清除新增着色器或拷贝路径。
- **合成选择** `ApplyActiveOperatorLayers`：两层皆空跳过，一层空走类型 25 单层合成，否则双层；有序模式始终双层。前提是写域不变量成立——漏登记会同时造成漏显和残留。
- **抬笔**：路径 B（通用）清 L0 → 整笔重放进 L0 → 单层合成进 L2 → 清 L0，全部结束笔处理完后 `RebuildActiveLayers`。路径 A（沿用 L1 前缀，只画尾段再双层合成）必须同时满足：除激光外唯一触点、无焦点层、非图形、视口未变、前缀指纹与定稿点列一致、L1 内容世代自起笔未变且起笔时 L1 为空、定稿点列逐点往返还原；荧光笔比较图元前缀（阶段 C1 起：圆形橡皮起笔印记、无手掌观察接触、多触点按区域的放宽见下节“多区域脏区”）。两条路径与整笔重放逐字节相同，容差 0。实时颜色的 RGB 解码写法须与入库重放一致（乘 `1.0f/255.0f`）。
- **L1 内容世代** `StableLayerEpoch()`：L1 的清除、未声明范围的绑定、补登记、标记未知、纹理重建都递增；声明写域的绑定不递增。本帧结束的触点全是激光时只刷新 L0、不重建共享层，但仅限上次抬笔重建后世代未变；历史直接回放会借 L1 作工作区并留下最后一笔，世代变化后必须按原流程重建。
- **图形临时层**（材质层、合成层）按各自上一次写域清除；通用图形图元在带剪裁的光栅状态可用时剪裁到图形矩形，该状态是可选资源，缺失时不剪裁并退回整屏清。
- **窗口交接**：墨迹主窗（DComp / Win7Dwm）与辅助 ULW 之间切换时，目标隐藏时准备全帧（`DXGI_STATUS_OCCLUDED` 仍算已准备）→ 只显示新窗 → 显示后确认上屏（主窗重新呈现全帧且 `Present1` 返回 `S_OK` 后等一次 `DwmFlush`；辅助窗等一次 `DwmFlush`）→ 复核场景、页、内容与输出版本、窗口代际 → 隐藏旧窗。每次确认期限 1 秒，最多 3 次；耗尽后退回直接成对切换（最坏情况与改动前一致），不得停在“模式已切、窗口未切”。同一工作区内翻页、白板、空页、主 ULW 单窗沿用直接成对切换。

### 验证

- `--draw3-renderer-upload-test`（写域、清除规则、类型 25）、`--draw3-renderer-commit-failure-test`（路径 A/B 等价与拒绝条件）、`--draw3-laser-raster-failure-test`（合成选择）、`--draw3-shape-renderer-test`（图形临时层）、`InkeysHeadlessTests.exe --no-window` 的 `TestInkWindowHandoff`。
- 抬笔帧主流程与真实上屏没有无窗口自检，改动后需实机验证。
- 隐藏自检的 Drawpad 必须经 `DrawpadMsgCallback`（`HiddenDrawpadWindowProc`）转发，测试私有消息不得与产品消息同号（`WM_APP+0x3D3`～`+0x3D6` 已被测试接触注入、鼠标 owner 握手、触控板导航启停、触控板启动占用）。Win11 + RTS 会启用触控板 owner：若 Stop 被测试 WndProc 吞掉或落到 `DefWindowProcW`，Host 等待 5 秒超时后以 `0xE143001D`（停产未证明）自终止。2026-12-01 修正后三个隐藏自检都能跑完并全部通过。`--draw3-eraser-hidden-test` 的 8 条面积辅助 FAIL 是合成面积元数据未随公式 E 更新（300×200 px 超过 96 DIP 上限被拒）；改面积换算时须同步核对隐藏自检注入的合成元数据。
- `--draw3-hidden-test` 被提前退出掩盖期间积下的 FAIL 均为测试侧问题，已修正：
  - `CheckPenPhysicalRelease` 的运动中抬笔（scenario 0）只断言显示时间锁定到物理 Up，不断言末点等于真实 Up。依据是普通笔抬笔收尾合同（C2.4，见 `native/runtime-and-rendering.md`）：Touch 断触等待期的追赶段不进 `realPoints`，锁定时端点差可达二十余像素；预测追赶段允许差一两像素。停住后抬笔仍要求精确端点。
  - 同位重触续接门禁的落点误差约为“速度 × Up 到重触的间隔”，容限约 4px + 35%。测试轮询候选时，间隔可达一两帧，所以续接子测试要按帧节奏慢速移动（每 16ms 2px）；不得改回按消费速度连发的大步长。
  - ULW 异步读回会把节流帧的脏区累计到空闲前提交，那一路不计入 `ulwDirtyRectPresentCount`。验证 dirty-rect present 的接触要按帧间隔分几次发送，不能一次性把 Down/Move/Up 全部发出。

## Scenario: 多区域脏区、L2 足迹与按区域的抬笔尾段（2026-11-24 阶段 C1）

### 触发条件

修改帧脏区的收集与合并（`Draw3.DirtyRegion`）、上屏合成或 `Present1` / ULW 的脏矩形、任何笔画的足迹或抬笔写入 L2、撤回重做的局部重放、圆形或矩形橡皮的扫掠图元，或抬笔时的路径选择。

### 合同

- **区域先规整再用**：帧内各来源的矩形放进 `DirtyRegion`，按代价合并或保持独立；写入 L2 与 L1∪L0 合成的运算不幂等，交给合成的矩形必须两两不相交。“正在书写的激光”“点击光波可见”“平移快照”“清空碎裂”“有未烘干激光层要合成”的帧折叠为单矩形，其余按多矩形逐个合成。
- **足迹必须覆盖实际绘制**：笔画的 L2 足迹（抬笔写入、撤回、重做都按它分块）与绘制必须使用同一份笔尖尺寸。荧光笔笔尖统一取自 `Draw3.HighlighterNib.h`；单点笔画实际画成向右伸出 `max(0.25, r×0.05)` 的短胶囊，足迹与栅格脏矩形都要包含这段。荧光笔近重合点去重一律按局部坐标，书写、整笔重放、分瓦片重放三处一致。图形仍按整笔外接矩形合成。
- **矩形橡皮 E1**：每段在“起点矩形内缩 2 像素”的范围内不画，拆为四条边带（接缝重叠 1 像素）；仅当一批至少 3 点、最大半边长不小于 24 像素，且不是本次上传的第一段、起点半宽半高各不小于 6 时启用。抗锯齿带个别像素可能差 1 级，与圆形橡皮相同。
- **按区域的抬笔尾段（E2）**：总开关 `kRegionalTailPathEnabled`（默认开，关掉即回到改动前判断）。成立条件：L1 内容全部来自接触前缀（渲染器“归属世代”未变，只有声明范围的接触绑定不改变它）；每个接触的 `l1WriteRegion` 均已知（任何一次写入失败即标未知）；抬起这一笔在 L1 的矩形、尾段矩形、合成区域各外扩 4 像素后与其他每个接触在 L1 的矩形都不相交；有 `ClearView`；无图形预览、焦点层、构造预览；本帧无提交失败。成立时尾段画进 L0，只在本笔足迹区域把 L1∪L0 并入 L2，只按矩形清本笔在 L1 的范围，不重建共享层，只重画其余接触的尾段；不成立走路径 B 并重建。试画失败不算本帧失败，清掉 L0 后改走整笔重放。
- **观察接触与落点印记（E3）**：未提升的手掌观察接触不计入接触数；取消且从未画过内容的接触不计入，画过的仍计入。圆形橡皮第一帧画圆作暂存印记，下一批到来时若独占 L1 则清掉印记、从第一点按真实线段重画，前缀从此精确；不独占时保持不精确，抬笔走路径 B。
- **诊断**：`[Draw3Diag][frame-cost]`、`[dirty-stats]`、`[lift-path]` 只在画布调试打开时输出并长期保留；`[lift-path]` 只在没有走尾段路径时打印各项前提的实际值。

### 已知边界

- 相邻多指（如五指同时书写）按每批外接矩形加边距判断，通常判为相交而退回整笔重放；这是有意的保守取舍。
- 清除登记不记分段矩形；整层清除或来历不明的写入仍使所有前缀不精确（世代号变化），只有按矩形清除不影响别人。
- 读入文件时荧光笔、普通笔、橡皮的宽度都没有上限，极大宽度会使足迹瓦片数量爆炸，应在读入处统一加上限（未做）。

### 验证

- `InkeysHeadlessTests.exe --draw3-dirty-region-only`（`draw3_dirty_region_tests.cpp`，区域规整与代价）；`--draw3-renderer-commit-failure-test`（足迹、L2 多区域、圆形橡皮印记后的尾段路径、按矩形清除与归属世代、两笔交错按区域尾段与整笔重放逐字节相同）；`--draw3-renderer-upload-test`（矩形、正方形橡皮挖洞的各类几何与退回条件）、`--draw3-renderer-pixel-test`；`--draw3-laser-raster-failure-test`、`--draw3-ulw-pipeline-test`。
- 帧循环里真正的多指抬笔（区域尾段、跳过重建、交叉时退回）没有自动化覆盖，改动后必须实机验证，并打开画布调试看 `frame-cost` 的 `regionalTail` / `skippedRebuilds` 与 `[lift-path]`。

## Scenario: 瓦片就绪表、渐进翻页、低分辨率概览与合成缓存提速（2026-11-28 阶段 C2a）

### 触发条件

改动 L2 的读写入口（抬笔落定、重做、热前像采集、焦点落定、整块重放）、视口刷新与预算恢复、翻页与文档槽切换、合成缓存节点构建、`CanvasRuntimeHistory`，或冷页载入链路时。

### 合同

- **视口始终为整数设备像素**：`CanvasPanInput::ApplyToCanvas` 内部累计精确位置并先限位，提交 `SetViewport` 时按 `RoundCanvasViewportCoordinate`（`floor(x+0.5)`）取整；估速与 ACK 用取整前实际接受的增量，整数没变也确认。冷载入、视口记忆恢复都取整；换页与安装调用 `ForgetExactViewport`。
- **瓦片就绪表**（`TileReadiness`）：只记“可见范围内尚未按当前历史写完的内容瓦片”。视口刷新时重置为可见内容瓦片；整页同步恢复成功即全部就绪；整块覆盖或重放（冷撤回、`Replace`、焦点回退重放、图形预览/提交/构造）按覆盖域 `markTilesReady`。
- **写前补齐**：依赖旧像素的混合与采样（抬笔、重做、焦点落定的前像采集与落定）先 `EnsureTilesReady`，历史切面取 `settledRangeEnd`（截到本次追加/重做项与焦点项之前）。补齐不借用 L0/L1（`CompositionRestoreRequest::allowDirectReplay = false`）；失败时不采前像，该块保持缺失，之后预算恢复先清除再重放。
- **预算恢复**：跳过已就绪块；按操作前切面；先清除再重放；书写或焦点期间禁止直接回放；视口静止时每帧至少一块；落笔区优先；可见区补完且预算为零时退休屏外预取。
- **渐进翻页**：白板翻页与 `restoreAfterDocumentSlotSwitch` 走 `startProgressivePageRestore`——计划只含可见块，构建概览，首帧前限时补块（这些块不淡入），其余由预算恢复逐块完成（翻页期间每帧约 60% 帧间隔，池化有序重放、不建缓存节点）并淡入约 100 ms。渐进期间开门不等全部补完（首帧成功提交即发布 ready），合成不走旧可信快照垫底。
- **概览占位**：`InkHistoryGpuCache::EnsurePageOverview` 以 `ContentStamp()` 为新鲜度键；笔画/橡皮/荧光笔用双源混合（`Add + Retain × 目标`）直接作用于概览纹理（`StoredStrokeRasterTarget::singleTarget` + `InkRenderer::SetOperatorBlendOverride`），参数图形走暂存精确路径；呈现由 `CompositeOverviewPlaceholder` 复用类型 20 两遍混合实现 `f·L2 + (1−f)·0.5·overview`，不新增着色器。概览从不写入 L2。
- **合成缓存**：tile generation 与 `ContentStamp` 都取进程级全局单调时钟，候选副本与同 GUID 新树不会撞值；叶构建首项直写累积值、末项直写目标槽、单子节点借用、无贡献叶为恒等，多项叶用 32 片暂存池整组清除；以上与旧实现逐字节一致。PPT 同 lane 纯换页（`pureSameLanePageSwitch`）保留合成缓存、不递增 pipeline generation；图形编辑区间重建不整体丢弃合成缓存。
- **冷页后台物化**：`PagedInkStoreOptions::preparePage` 在 worker 上调用 `PrepareLoadedCanvasPage`（笔画、足迹、合成树、空间索引），绘制线程 `AdoptPreparedCanvasPage` 按原顺序重分配 raster token；载荷只能接管一次。
- **空间索引**：`CanvasRuntimeHistory::QueryItems` 返回足迹与世界区域相交的项（层序升序）；`All` 只附带待重做项，不返回已丢弃的 redo 分支；随历史对象复制/移动自动迁移。

### 已知边界

- 渐进冷恢复的有序重放与树路径量化位置不同，可有 ±1 差（与原有有序重放降级路径相同）。
- 冷翻页补完全部可见块的总工作量受每项 D3D 调用开销限制（离屏基准约 2 ms/块）；再提速需要渲染器层面的批处理。
- 开门以 `PresentFrame` 成功为准，未按场景/输出身份结算真实提交；翻页首帧强制整帧，ULW 同步完成。
- ~~补齐失败（仅缓存不可用）时 Clear 碎裂取样可能读到缺失块的半成品像素。~~ C2b 已修：恢复失败清回透明，Clear 冻结无效域并从取样副本中清除。

### 验证

- `--draw3-history-raster-test`（叶构建 A/B 逐字节、`Replace` 区间重建与 generation 不复用）、`--draw3-page-overview-test`、`--draw3-tile-readiness-test`（缺块组合与有序全重放比较，含补齐失败、无 ClearView、池化重放与跳过补齐的对照组）、`--draw3-cold-flip-benchmark`（离屏冷翻页 CPU/GPU 计时）、`InkeysHeadlessTests.exe --draw3-spatial-index-only`、`--canvas-pan-only`、`--draw3-canvas-pan-feel-test`（精确链与整数链）、`--draw3-whiteboard-storage-test`（worker 载荷等价）、`--draw3-hidden-test`。
- 帧循环里的同批安全点、零预算推进、落笔优先、惯性边界与渐进翻页的观感没有自动化覆盖，改动后须实机验证并看 `[Draw3Diag][page-load] ... progressive=1` 的分阶段计时。

## Scenario: 平移增量显示、环形 L2、滚动呈现与运动中撤回（2026-11-29 阶段 C2b）

### 触发条件

改动白板平移的视口刷新、L2 的寻址与读写入口、平移帧的合成与 `Present1` 参数、概览占位与淡入、平移时的恢复与预建、拖动或惯性中的命令（撤回、重做、Clear、翻页），或平移诊断时。

### 合同

- **环形 L2**：运动中只用一张 L2，以原点偏移寻址。`origin` 相对最近一次正常布局累计（每轴 `origin = nonneg_mod(origin + Δviewport, size)`），转回、整清、Resize、设备恢复、冷翻页时置 0。屏幕矩形 → L2 矩形一律经 `InkRenderer::MapL2Rect`（跨缝拆成至多 4 块）；`origin == (0,0)` 与正常 L2 完全相同。视口移动只改 `origin` 并在绕回位置清透明新露出的条带，**不拷贝 L2**；无重叠的大步走整清。
- **转回**：静止首帧（先于停下后补建）、合法绘制 Down、以及任何不支持环形的读写方使用前（Clear/重做 Clear 取样、图形焦点、热前像的静止采集（C2c 起贴回与运动中重做的采集支持环形，不转回）、抬笔与焦点落定、Resize 保留复制、调试读回）调用 `NormalizeL2`。方法是横带 `W×64` 与竖带 `64×H` 两张暂存，各轴一遍“L2 → 暂存 → L2”（D3D11 `CopySubresourceRegion` 要求不同子资源，同一纹理内即使不重叠也不能互拷）；偏移为 0 的轴跳过。暂存不可用时整清并经 `onL2Normalized` 把可见块标为 Missing、要求整帧。惯性中的撤回、重做保持环形，不转回。
- **无效域**：L2 中不属于有效写域的像素恒为透明（条带清透明；恢复失败把本次写域清回透明）。就绪表条目带世界坐标有效矩形；补画只写“瓦片 ∩ 视口 − 有效矩形”，整块写完才标就绪。合成时无效域矩形内**一律替换**：概览新鲜（按 `ContentStamp()` 在最终合成时核对）显示约 50% 占位，否则透明；占位管线不可用时直接清透明并照常呈现。
- **滚动呈现（DComp `FLIP_SEQUENTIAL`）**：滚动基准只在 `Present1` 返回 `S_OK` 且交接成功时推进，记交换链、表面代次、输出、画布身份、整数视口与屏幕叠加物范围；失败、`DXGI_STATUS_OCCLUDED`、交接失败、Resize、设备恢复使基准失效（下一帧整帧）；空脏区早退、waitable、ULW 回执既不推进也不失效。纯平移、有重叠时给出 `pScrollRect = B ∩ (B + o)`、`pScrollOffset = o`；脏矩形含新露出条带、本帧补写区、无效域与淡入区（每个滚动帧都重画）、屏幕叠加物的本帧范围与上次提交范围平移后的位置。合成与 `Present1` 共用同一份 C1 收敛后的脏矩形；直接写 backbuffer 的顶层 pass 要么裁到脏矩形，要么把完整写域并入脏矩形。Draw3 自绘白板纹理时（点阵用 `fwidth` 抗锯齿，整数平移也不逐字节等价）退回整帧。参数被拒（设备正常）时关闭本会话滚动并整帧重提。环境变量 `INKEYS_DRAW3_DISABLE_SCROLL_PRESENT=1` 恢复整帧路径。Win7Dwm、ULW 不滚动。
- **运动中的命令**：只有合法落笔立即停止惯性。普通撤回、重做（含图形 `Replace`）按候选历史当帧重画受影响的可见瓦片（整块视口裁剪域），成功后一起提交历史、就绪状态与内容戳，失败保留原历史并把这些块清透明、置 Missing；C2c 起撤回优先热拷回、重做在运动中按环形重新采集（见 C2c 场景）。Clear/重做 Clear 在事务提交后、撤回 Clear 在热恢复成功或冷读获接收后、翻页与工作区切换在实际执行时停止惯性；白板翻页在 Host 入口关闭准入时即停止（即使随后判为无操作）。
- **预建与停下后补建**：预测带（速度 × 150 ms，上限视口对角线 1.5 倍）只预建世界坐标合成缓存，不写 L2；预建槽上限为全局容量的 1/4，每帧至多 4 个节点，递归子节点计入额度，不淘汰可见、前缘与固定节点。系统惯性估速只用同手势、同准入代、正 QPC 差的样本，末样本超过 1/16 s 未更新即清零。静止首帧转回后先给停下后补建剩余预算，满池可替换未受保护的屏外冷节点。预算恢复除块数外还按时间截止（`ShouldStopCanvasTileRecovery`），单块不拆分。
- **键盘**：画布与白板不接受原有快捷键体系以外的键盘操作；`TranslateViewport` 已删除（无产品发送方）。

### 诊断

`CanvasPan` 通道（设置 → 调试软件 → 诊断日志输出 → 白板平移与惯性诊断，配置 `Experimental.Inkeys3.ConsoleOutput.CanvasPan`）：逐帧 `render`（原字段 + `shift-ms`、`scroll-used`、`dirty-rects`、`dirty-area-pct`、四类补块、预建计数、占位面积、`ring-origin-*`、`normalize-*`、`history-redraw-*`、刷新率与输出尺寸）、`render-gpu`（非阻塞时间戳）、每手势 `pan-summary`（帧间隔百分位、超过 1.5 个刷新周期的帧、CPU 百分位、停下到清晰与淡入结束、取整与精确位移、例外帧计数）。关闭时零开销。手势汇总会把画面不动时的空闲间隔计入帧间隔，个别手势 p99 可能偏高。

### 已知边界

- 白板背景窗口（Freeze，WARP）与画布不在同一窗口，平移中滞后属已知现象，由中期重构第 3 步合并视觉树解决。
- 概览无法分帧，只在空闲时整页重建；运动中概览过期则占位为透明。
- 单个昂贵瓦片可超过恢复预算；转回在一帧内完成（2880×1920 双轴约相当于拷贝 L2 四遍）。
- 构造激活时快捷键撤回/重做绕过消费时校验与回执（基线既有，登记于 C2b `handoff.md` §3.5）。

### 验证

`--draw3-pan-shift-test`（环形写读、接缝、转回、有效矩形、失败回滚、预建与补建、运动中撤回、Clear 无效域、栅格身份）、`--draw3-pan-scroll-test` 与 `--draw3-pan-scroll-swapchain-test`（滚动 + 脏矩形与整帧逐字节一致，含真实 DComp 交换链）、`--draw3-whiteboard-pattern-test`（占位与纹理层序、占位管线不可用）、`--draw3-laser-raster-failure-test`（CPU 碎裂取样排除无效域）、`InkeysHeadlessTests.exe --canvas-pan-only`（百分位、触控板估速、恢复截止）。实测数据见 C2b `research/baseline-s1-20261129.md`、`checkpoint1-20261129.md`、`checkpoint2-20261129.md`。

## Scenario: 热前像跟随画布、混合撤回、视口驻留与纹理整理（2026-11-29 阶段 C2c）

### 触发条件

改动热前像的采集、匹配、贴回、结算或丢弃，撤回、重做的写域分流与回滚，合成缓存与热前像的驻留、淘汰、纹理页释放与活槽迁移，平移中的可见块恢复保底，或移动模式切换对平移的影响时。

### 合同

- **热前像坐标**：`HotTile` 保存当前 `rasterKey` 设备栅格下的 128 瓦片坐标与有效采集矩形（= 该瓦片 ∩ 采集视口，裁到窗口），像素紧贴槽 `(0,0)`。采集计划 `PlanHotPreimageCapture` 只接受整数 1x 视口；读前补齐按同一计划的实际读域。匹配键为画布身份、`RenderItemId`、`rasterKey`、`afterState`，不含视口与窗口尺寸；平移不再丢弃热前像。翻页（含 PPT 同 lane）、文档槽切换、Clear、Resize（`pipelineGeneration` 递增）、设备恢复、旧图形路径仍丢弃；静止 `Replace` 在重放前丢弃，运动 `Replace` 在提交成功后丢弃；单纯 DPI 通知不丢弃（不改 L2 栅格）。
- **三段式贴回**：`FindHotPreimage`（不消费）→ `PasteHotPreimage`（按 `MapL2Rect` 拆块写环形 L2，不调用 `NormalizeL2`；源盒相对采集矩形原点）→ `SettleHotPreimage`（成功提交后才消费）。抬笔与静止重做的采集先转回；运动中重做以 `preserveRingLayout` 按环形采集，先对读域补齐隐藏态，候选提交成功后才提交票据，采集失败或抛异常降级为“重做成功、未重新采集”。
- **混合撤回**：静止与运动共用 `PlanAppendUndo`/`ApplyAppendUndo`，按 256 写域分流。对写域 D：T = 目标 `undoTiles`（128）∩ 外接矩形 ∩ D（矩形集合），V = D 内现有效像素（不在就绪表即 D），H = 匹配票据的采集矩形 ∩ D。`H ∪ (V − T) ⊇ D` 时热拷回并 `MarkReady`，否则整块按候选历史重画；视口外只提交历史与合成树代次。只有出现冷写域才复制候选历史。任一写入失败或抛异常：保留票据，用原历史切面重画已写或可能写过的域，再失败则清透明、置 Missing。写入与回滚的屏幕矩形都进入滚动呈现的脏区。
- **视口驻留**：驻留范围 = 整数视口按四向独立余量扩展（默认左右各 1/4 视口宽、上下各 1/4 视口高，`RasterResidencyMargins`，设备像素）。计划与执行两端都过滤：预测预建、停下后补建、旧维护队列不在范围外建节点；满池替换先取范围外非 pin 节点，再由远到近（与诊断开关无关）。静止后在可见 L2 恢复与可见合成树补建完成之后分批淘汰：范围外合成节点、旧栅格代次节点、范围外热前像小块（同步扣减 `UndoCachePlanner` 条目槽数与 `usedSlotCount_`，空条目保留元数据、仍占 FIFO）。每批后有输入就让出，新运动中止。
- **纹理页释放与活槽迁移**：两池页号稳定，释放后留空洞，增长优先复用空洞，所有遍历跳过空洞。静止维护先释放全空页，再逐槽迁移：选活槽最少且其他页空位足够的源页（跳过含 pin、未提交票据或旧栅格节点的页），解绑后在同一 immediate context 复制（合成池 Add 与 Retain，热前像池 BGRA8），以 `std::swap` 一步更新唯一持久引用并归还源槽。全程不新分配纹理、不等待 GPU；设备丢失走整池重置。合成节点构建失败或抛异常时，作用域守卫归还槽位与子节点 pin，成功后才可命中。
- **可见块恢复保底**：`SelectVisibleRecoveryGuarantee` 在可见区有缺块时返回 `Rest`（静止或未平移）、`Still`（本帧整数视口未变）或 `Starved`（运动中约 100 ms 未补可见块），保底的第一块越过零块预算与待处理输入；EWMA 公式与预算不变。
- **运动中可见补块不建节点**（C2 最终审查发现 2）：`ConfigureVisibleRecovery` 在渐进翻页或 `VisibleRecoveryMoving`（阶段为 `Moving`、本帧导航提交了整数位移、或导航手势仍在进行）时让可见缺块走 `RestoreComposition` 的有序分支：按历史顺序贴仍有效的驻留区间，空档池化逐项回放，不新建也不淘汰持久节点。持久节点只由预测预建（每帧 4 个、≤ 1/4 池）和停稳补建产生；静止时的可见补块仍走合成分支。逐项回放与合成树的量化位置不同（就绪自检容差每通道 2），同一手势内离开又回到的未预建区会再次回放。
- **移动模式切换**：同一白板内切换选择模式不停止平移（惯性滑完；按住的平移触点保持到松手）；新模式下合法绘制 Down（笔或触摸书写）仍立即停止并压制旧平移触点到终态；离开白板工作区、翻页、Clear 仍立即停止。触控板原生惯性离开移动模式时仍取消。
- **缩放就绪**：`L2WorldViewport` 与热前像换算对非 1 比例拒绝；驻留与余量按设备像素；热前像按 `rasterKey`（含比例）隔离。

### 诊断

`CanvasPan` 通道：`history-op`（`op`、`class=hot|mixed|cold|offscreen|focus_layer`、`moving`、各类写域数、`cpu-ms`、`hot-remaining`、`rearmed`）、`history-op-failed`、`pan-summary` 中的 `history-*` 计数、`cache-residency`（两池持有页数与字节、节点、热条目与小块、范围外数量）、`cache-compaction`（淘汰条目与槽、迁移槽、释放页、前后字节、总耗时与单步最大耗时）、`render` 的 `recovery-guarantee`、`navigation-mode-change keep=1`、`navigation-stop reason=leave-workspace`。“关闭时零开销”仅指 `CanvasPan` 通道的附加探针（GPU 查询、逐帧计时、扫描与格式化）；翻页计时、同 lane 保留计数等既有诊断与测试钩子的少量检查不在此列。

### 已知边界

- 墨迹着色器以 `fwidth(d)` 求抗锯齿宽度，整数平移不逐字节等价（视口原点奇偶不同，笔帽处可差 20 级以上）；跨视口像素对照每通道允许差 1。
- 重页上“视口 + 1/4 余量”的合成节点需求可超过 512 槽，此时池保持满，只按预算尽力保留；默认大小与用户自定义留到中期重构第 3 步之后。
- 运动中重做或 `Replace` 失败仍按 C2b 清透明、置 Missing；首个平移增量前撤回焦点项走冷重画（仅性能）。
- `Draw3.DrawingController.cpp` 因包含测试 `.inl` 超过目标文件节数上限，工程只为该文件加 `/bigobj`。

### 验证

`--draw3-pan-shift-test`（四类撤回、双缝贴回与采集、覆盖证明、回滚保票据、FIFO、驻留淘汰、空页释放、活槽迁移、恢复保底、模式切换）、`--draw3-pan-scroll-test`、`--draw3-pan-scroll-swapchain-test`、`--draw3-canvas-pan-feel-test`、`--draw3-control-fence-test`、`--draw3-whiteboard-storage-test`、`InkeysHeadlessTests.exe --no-window`。实测见 C2c `research/baseline-s1-20261129.md`、`checkpoint-s2-20261129.md`、`checkpoint-s4-20261129.md`，审查见 `research/review-c2c-20261129.md`。

## Scenario: C3 画布视图、屏幕叠加物与产品边界四态

### 1. Scope / Trigger

修改 `DrawingController` 渲染路径中“当前画布”的取法、按工作区的渲染开关、帧尾光标／激光笔尖／调试标记的登记与绘制、`TransparentPresentationController::Present` 参数，或 Host 快照里与当前画布有关的字段时适用。第三步按环境组织呈现（独立全屏白板、桌面／PPT 分开）以这些接口为起点。

### 2. Signatures

- `Draw3.FrameOverlay.h`：`FrameOverlayKind{LaserTip, DrawingCursor, DebugMarker}`、`FrameOverlay{kind, bounds, redraw, payloadIndex, joinsConvergence}`、`FrameOverlaySet`、`FrameOverlaySummary`、`SummarizeFrameOverlays`。
- `DrawingController.cpp`：`DrawFrameOverlays(renderer, overlays, laserTips, cursors, dpiScale, drawDebugMarkers)`；`CollectPanOverlayBounds(..., const FrameOverlaySet&, ...)`。
- `TransparentPresentationController::Present(dirtyRects, presentFull, contentRevision, scroll, diagnostics, const FrameOverlaySet* overlays = nullptr)`、`LastFrameOverlaySummary()`。
- `Draw3.CanvasFrameView.h`：`CanvasBackground{None, Draw3Pattern, ExternalFreeze}`、`CanvasFrameTraits`、`ResolveCanvasFrameTraits(workspace, owner)`、`CanvasSelectionUsesAuxiliaryOutput`、`CanvasSelectionIsPassThrough`、`CanvasContentIdentity`。
- `Run()` 内 `resolveCanvasFrameView()`、`publishCanvasView()`；观察者 `DrawingControllerRuntimeObserver::canvasViewChanged`；`HostRuntimeSnapshot::activeCanvas`／`canvasViewRevision`；诊断行 `[Draw3Diag][canvas-view]`。

### 3. Contracts

- **叠加物只指三类**：激光笔尖、绘制光标（含橡皮精灵）、画布调试标记。`FrameOverlaySet` 的顺序就是绘制顺序（笔尖 → 各光标 → 调试标记），平移叠加物范围也按此顺序登记。激光主体、粒子、点击光波、清屏碎裂、调试板与墨迹交错，属于画布合成内容，不入列；“笔尖可独立呈现”不改变激光主体的可见性与清除语义。
- 叠加物只写 backbuffer（第三步可改为独立表面），从不写 L0/L1/L2、热前像、页面历史或概览。收敛循环只处理 `joinsConvergence` 为真的项；常驻调试标记在帧脏区非空时直接并入。
- 激光笔尖与调试标记总会登记一个占位项（可为空范围）；`FrameOverlaySummary` 只统计范围非空的项。现有 DComp/Win7Dwm/ULW 后端只记录摘要，提交行为与不传 `overlays` 时完全相同。
- **渲染路径不直接判断工作区**：白板图案门控、平移准入、向 Freeze 发布视口、选择态输出目标、设备性能计帧都读 `CanvasFrameTraits`；当前页、设备画布、视口与内容身份从 `resolveCanvasFrameView()` 取。解析函数每次调用按此刻的活动文档求值、不缓存，所以帧内命令切换页或工作区后各点观察到的状态与原先一致。持久化、恢复、场景命令与输入准入的工作区判断不在此范围，文档槽仍在 `Run()` 内（第三步再搬）。覆盖范围：帧合成、呈现、平移规划与锚点、概览占位与淡出、可见区恢复、写前补齐、后停缓存与空闲概览。已知保留的独立取法：历史与命令路径、缓存驱逐等维护路径；`beginViewportRefresh` 写视口，用自己的可变取法；`Run()` 之外的成员函数（如 `DrawWhiteboardPatternUnder` 读纹理相位视口）无法调用 `Run()` 内的解析函数，仍直接读成员；raster key 只来自 `currentRasterKey()`。这些与原先等价，第三步把文档槽移出 `Run()` 时一并收口。
- **内容身份不含 HWND／显示器**：`CanvasContentIdentity = {workspace, workspaceGuid, pageGuid, deviceKey, pageIndex, canvasAvailable}`。`publishCanvasView()` 与白板视口在同样三个时点（平移帧、命令处理后 idle 判定前、帧尾合成前）**采样**，采样到的身份与上次发布不同才递增修订并回调观察者：首次发布修订为 1，回绕时跳过 0。工作区切换、普通翻页、白板冷页完成后的内部 SetPage 都会经过这些采样点；同一批命令里被后续命令覆盖的中间身份可能被合并，PPT 重建若保留工作区 GUID、页 GUID 与页序号则修订不变，PPT 占位画布同样带身份。视口平移不改变身份。形状 UI 快照沿用已有的 `ShapeUiIdentity`（工作区、页 ID、页序号），同样不含 HWND；其 `documentGeneration` 是编辑场景代次（Clear/Undo/Redo 也会推进），不能与 `canvasViewRevision` 对齐。
- **产品边界四态**，调用方不得混用：

  | 状态 | 机制 | 不代表 |
  | --- | --- | --- |
  | 状态已发布 | `StateBridge::PublishState`（返回 `void`）更新快照 `revision`；`PublishProductPage` 返回 `true` 表示桥中已是该页或页状态已发布；`HostRuntimeSnapshot::appliedProductRevision` 只表示 owner 已应用偏好 | 工作区命令已执行、已绘制或已上屏 |
  | 命令已受理 | `Bridge::CommandResult::Accepted`：已入队，形状预览可能与队尾合并 | 命令已执行 |
  | 命令处理结束 | `commandProcessed` 回调：命令出队后处理完毕，**包括**场景不匹配或被取消 | 内容已改变 |
  | 内容已应用 | 控制器侧：`contentRevision`（有无内容变化或显式退休旧版本时推进；同页第二笔等编辑走快捷键上下文的独立版本）、`activeCanvas`/`canvasViewRevision`（正在绘制的画布身份） | 目标画面已显示 |
  | Present 返回成功 | `presentedContentRevision`：`Present` 返回成功时的内容版本——异步 ULW 可能只累计了脏区，DComp 隐藏准备也接受 `DXGI_STATUS_OCCLUDED`；工作区就绪同样在此后发布。PPT `presentationReady`：目标页 `Present` 成功后发布，渐进恢复时首个概览或空白帧即可满足 | 系统已显示到屏幕 |
  | 已确认上屏 | `ShownFrameKey` → `ConfirmShownFrame`：另行校验场景、输出与窗口可见性，并经 `DwmFlush` | — |

  PPT 页码就绪不等于画布就绪；`activeCanvas` 可能先于 `HostRuntimeSnapshot::workspace`（上屏后才发布）变化；快照的其他字段也可能来自不同发布时点。

### 4. Validation & Error Matrix

| 情况 | 期望 |
| --- | --- |
| 无激光、无绘制光标、调试关闭 | 列表仍有笔尖与标记两个空占位项；摘要计数为 0 |
| 帧脏区越界保护（>16 或重叠） | 外接矩形并入全部叠加物范围，全部重画 |
| 滚动帧同帧整帧重试 | 复用同一份列表与重画标志 |
| 无文档／当前页无该设备画布 | 视图 `canvas == nullptr`，滚动跟踪与占位关闭，`canvasAvailable == false` |
| Freeze 归属、非白板 | 发布非活动视口样本；Draw3 归属时视口发布在编译期关闭 |

### 5. Good / Base / Bad Cases

- Good：新增“画在最上层、每帧可能移动”的内容时加一个 `FrameOverlayKind`，在 `DrawFrameOverlays` 中按顺序绘制，并同步平移登记与摘要。
- Base：只改光标外观，不碰列表结构。
- Bad：把激光主体或粒子塞进叠加物列表；在渲染路径重新写 `activeWorkspace == Whiteboard`；用 HWND 或显示器作为内容身份。

### 6. Tests Required

- headless：`draw3_dirty_region_tests.cpp` 的 `CheckFrameOverlaySet`；`draw3_bridge_tests.cpp` 的 `TestCanvasFrameTraits`（全部工作区 × 两种图案归属 × 选择态／辅助输出组合与原表达式逐一等价）。
- 产品自检：`--draw3-pan-scroll-test`（经 `DrawFrameOverlays` 画光标后 backbuffer 变化、L2 逐像素不变）、`--draw3-pan-scroll-swapchain-test`、`--draw3-hidden-test`（DComp 呈现摘要、白板切换后 `activeCanvas` 一致）及 C2 缓存／平移系列。

### 7. Wrong vs Correct

- Wrong：在 `composeFrame` 末尾再追加一段 `DrawTransientDrawingCursor`。Correct：登记到 `FrameOverlaySet`，由 `DrawFrameOverlays` 绘制。
- Wrong：在帧开头缓存一份视图供整帧使用。Correct：在每个使用点调用 `resolveCanvasFrameView()`，保持原有求值时机。
- 诊断对齐：`[Draw3Diag][present]` 事件行带 `canvasView=<修订>`，与 `[Draw3Diag][canvas-view] revision=` 对应；事件分类沿用 success/recovery/failure，设备丢失与上屏确认见各自的既有日志。
