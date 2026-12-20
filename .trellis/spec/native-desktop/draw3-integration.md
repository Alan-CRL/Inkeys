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

- `WindowService` 是 `WindowRole::Drawpad` 与 `WindowRole::DrawpadPresentation` HWND 的唯一创建、显示、隐藏和销毁者。启动时 Draw3 把桌面主 Drawpad 交给 `AttachExternal(HWND, callbacks)`；换目标时附着迁移到新主 HWND。辅助窗只负责呈现。
- Draw3 不创建/销毁顶层窗口，不修改标题、owner 或 Z 序；样式和 `Primary/Presentation/Hidden` 可见性变化必须通过 Window Service 的 owner-thread 命令完成。
- owner 层级保持 `MagnifierHost -> DrawpadPresentation -> Drawpad -> PPT/Bar`（Freeze 窗口已于 2026-12-03 删除；MagnifierHost 缺失时 DrawpadPresentation 无 owner 并成为根），使 PPT/Bar 通过传递 Owner 关系始终高于两套画布表面。Drawpad 仍是顶层 owned popup，不是 `WS_CHILD`。Draw3 presenter 不得调用 `SetWindowPos`、`SetParent` 或直接改 owner；`SetBounds(Drawpad)` 必须同步两窗。

## Scenario: 产品 RTS 注册前置顶准备

> 2026-12-03 现状：Freeze 窗口已在第 3 步 S4d 删除，Mag 缺失时由 DrawpadPresentation 作根，下文已按此改写。另自 2026-12-02 起 `PrepareDraw3WindowTopmost(Window::Service&, HWND drawpad, Window::RootRaiseTrigger)` 只核验 Mag／DrawpadPresentation／Drawpad 的 HWND 与窗口代次身份，根置顶结果不影响返回值，owner 与扩展样式只写入日志；下文关于 owner／实际 topmost 核验和白板 NOTOPMOST 的条目仅作历史记录，现行合同见 [canvas-freeze-boundaries.md](canvas-freeze-boundaries.md#overlay-根窗口置顶2026-12-02) 的“Overlay 根窗口置顶”。

### 1. Scope / Trigger

产品首次启动或 DComp 失败后重建 ULW HWND 链时适用。历史 Inkeys2 在 0c0aaf0e99a4 / 649de99daecc 保留根置顶先于 RTS 创建的经验合同；不将该经验写成微软 API 强制要求。

### 2. Signatures

`IdtMain.cpp` 私有 `bool PrepareDraw3WindowTopmost(Window::Service&, HWND drawpad, const char* phase)`；复用公开 `RequestTopmostRefresh()`、`Handle()`、`OverlayRoot()`，不改变 Host/Window 公共接口。

### 3. Contracts

- 每次 `StartDraw3ProductWithFallback` 的 `StartProduct` 前准备，phase 为 initial 或 rebuilt-ulw；后者只在旧 Host/窗口清理并完成新链创建后执行。
- 桌面策略必须允许 topmost 且非 Whiteboard；只通过 Window Service 同步刷新根，Mag 缺失时 DrawpadPresentation 为根，不显示/激活或单独置顶画布/主栏。
- 检查 root、DrawpadPresentation、Drawpad 的有效句柄、直接 GW_OWNER、实际 WS_EX_TOPMOST 和刷新前后身份；策略 true 和 API 成功都不能代替 HWND 事实。
- 初次准备失败立即返回，不能误进 DComp 回退；新链准备失败也不启动 Host/RTS。启动根刷新最多等待 5 秒；超时队列命令不再执行，准备失败在日志和 join 前建立既有退出监督。准备成功后才创建该次 Host cleanup scope，保留原失败监督。
- 首帧后的 Preview observer/InitialTopmostRefresh 及周期刷新、白板 NOTOPMOST 保留。日志每次准备一次，含阶段、角色、原因和 HWND/owner/exstyle/read error；服务调用错误由 owner thread 捕获，不从调用线程读取陈旧 GetLastError。

### 4. Validation & Error Matrix

root/策略/句柄/owner/实际 topmost 不符、刷新失败、读取样式失败或身份变化 → 返回 false，不调用该次 StartProduct。Mag 未创建但 DrawpadPresentation 为有效无 owner 根 → 允许。成功 → 返回 true，随后才初始化 RTS。

### 5. Good / Base / Bad Cases

Good：初代及重建代都完成准备再初始化 RTS；Base：Mag 缺失仍以 DrawpadPresentation 抬升整链；Bad：只在首帧后刷新，或 prepare && StartProduct 失败统一进入 DComp 回退。

### 6. Tests Required

静态核对两处 gate、回退/清理边界和无激活合同，完整 Solution Debug|ARM64 与 `InkeysHeadlessTests --no-window`。后者不验证真实 HWND/RTS/Z 序；真实窗口/笔输入和白板行为须另按授权验证，不能将编译或属性检查认作视觉证明。

### 7. Wrong vs Correct

Wrong：只等 RtsReady/首帧后刷新；Correct：每代窗口准备失败直接返回，成功后调用 StartProduct，保留后置恢复。实际 Windows/RTS 系统内部因果仍需故障现场证据。

## 设备与线程

- Draw3 独立创建 D3D11.1 设备、context、DXGI factory、交换链和呈现资源；按启动快照 RenderAcceleration 选设备：自动 = hardware-first/WARP-fallback，硬件加速与兼容一同样 hardware-first/WARP-fallback（2026-12-14 起产品 `allowWarpFallback` 恒为 true，仅测试可关闭），软件加速 = 直接 WARP；设备丢失恢复复用同一快照（`allowWarpFallback`）。禁止引用 `Inkeys.UI.RenderPipeline` 的设备。
- 硬件尝试按启动快照 AdapterPreference（`GraphicsAdapterPreference`）选适配器（2026-11-21；2026-11-22 自动档恢复原逻辑）：自动档不枚举，直接 `D3D11CreateDevice(nullptr, HARDWARE)`（即 DXGI 0 号，随用户在系统/驱动中选的高性能档位变化），失败即按 RenderAcceleration 回退 WARP，与引入偏好前完全一致——Optimus 实测（GT 630M 未接显示器）每帧跨卡拷贝到核显再合成，帧率与延迟均不如 i5-2450M 上的 WARP，故自动不再尝试其他显卡。优先核显/独显：每次初始化/设备丢失重建都新建 `IDXGIFactory1` 重新 `EnumAdapters1`，跳过软件适配器；`OrderGraphicsAdapters` 给出顺序（该类在前、另一类在后，类内保持枚举顺序；自动只返回 0 号，生产路径不经过），逐个 `D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, …)`（11_1,11_0；Win7 `E_INVALIDARG` 时改 11_0），第一个成功即用；枚举为空时退回 `D3D11CreateDevice(nullptr, HARDWARE)`。分类 `ClassifyGraphicsAdapter`：D3DKMT 混合显卡标志优先（Win8+，`D3DKMTOpenAdapterFromLuid` + `KMTQAITYPE_ADAPTERTYPE`），否则独占显存 ≤ 512 MiB 为核显。手选档每次失败记 `[Draw3Diag][device] ... adapter=#i "名称" vendor/device/dedicatedMiB/kind(memory|hybrid)` Warn，成功始终记一行 Info `[Draw3Diag][adapter] preference=… candidates=N selected=… featureLevel=…`；自动档沿用原 `[Draw3Diag][device]` 记录。纯函数由 `--draw3-device-policy-test` 覆盖。已知限制：手选到未接显示器的适配器（如 Optimus 独显）时，Win7Dwm/DComp 的 HWND 交换链需由驱动/系统完成跨适配器呈现，开销大；ULW 改为 GPU 回读，不依赖跨卡呈现但仍需等 GPU 完成。UI3 `RenderPipeline` 目前固定 WARP（未调用 `PrepareBackend(Hardware)`），不受此偏好影响。
- Hardware 与 WARP 都可落在 FL11.0；这不保证动态 SRV 的 `WRITE_NO_OVERWRITE`。除兼容上传生效时大结构化资源使用 DEFAULT 局部更新外（`UseCompatibleDefaultUpload`：实际驱动必须为 Hardware，且满足其一——启动档为“硬件加速（兼容一）”（`forceCompatibleUpload`，不看厂商，取不到适配器身份也生效）；或 adapter VendorId=0x1D17 且启动 EnableZhaoxinCompatibility=true；回退 WARP 后一律不用；初始化日志 `Draw3 操作层局部清除` 行带 `compatibleUpload=` 与 `forced=`），动态路径的生产 renderer 必须在当前设备上查 `D3D11_OPTIONS::MapNoOverwriteOnDynamicBufferSRV`，不支持或查询失败时普通笔与 Shape 逐批 DISCARD 且 buffer offset 为零；支持设备保留环形路径。此上传门禁与 presenter 的交换链/离屏目标选择独立，不能为修一项而替换呈现方式。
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

白板和 PPT 共用按页追加服务，确认保存后可卸载非当前页，返回冷页时按单页读取。PPT 首入 lane 仍成组读取。白板冷读撤回与存储见 [whiteboard.md](whiteboard.md)、[uink-storage.md](uink-storage.md)。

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
- 存储：Host 持有的 PPT 存储注册表，每个完整 `PresentationKey` 一个懒建的 `PagedInkStore`（`Load`、`LoadLane`、`LoadPreviousInterval`、`Save(kind=Clear|Full)`）；`Draw3.PresentationPages` 的 `BuildPresentationPageMetadata`、`ProjectPresentationLane` 纯函数。
- 产品布局：`<root>\presentation\<文稿名≤40>_<key前8位>\YYYYMMDD-HHmmssfff_<文件GUID前8位>.uink`，每个运行实例每份文稿一个文件。

### 3. Contracts

- 绘制线程持有 Desktop singleton、Whiteboard singleton 和按 `(PresentationKey, SlideBindingMode)` 分 lane 的 Presentation slot；每个 slot 自带 document、history、当前页、页 runtime、非零 slot generation。切换必须先准备目标 lane，再 park/swap 整个 slot 并执行完整 GPU reset/replay；page-index 与 StableSlideId 两个 lane 不共用 document 与页面。
- managed/native 把 key、binding、topology、page 和 `targetRevision` 作为一个共享不可变 target 事务发布。产品命令固定发布时的 workspace/target；Host 按 FIFO 执行 `captured scene -> command`，排空后再应用 latest state。ready 同时匹配 workspace、key、binding revision、page/SlideID 和 target revision；仅页码相同不算 ready。
- `StableSlideId` 以规范化绝对路径作 source identity；无稳定路径时的 process-local identity 含 Inkeys PID、Office provider/PID/HWND、binding revision 和名称。process-local 文稿只在现有 `process:` key 稳定期间续写同一文件。
- `SetPresentationTarget` 复用 active 或 parked/warm slot 时，必须先读取该 slot 的旧 target，再比较新旧有序 `slideIds`、按旧 SlideID 映射页面，成功后才写入新 target。普通翻页中的 `pageIndex`、当前 `slideId`、binding/target revision 变化不是拓扑变化，不能因此重建 document/runtime。
- **文件结构**：一份文稿一个显式 Workspace（`workspaceType = 2`、`hostId = PresentationKey`）；两个 lane 共用文件、各自 `pageGuid`，Canvas `binding` 标明归属；稳定页写 `slideId`，页序绑定与结束页不写；删除/不可见的幻灯片写 `pageState = 1`（Retained，沿用原 GUID），重新出现改回 Active；结束页 `pageKind = 1`，不进入 retained SlideID 集合。
- **dirty 与修订是页级的**：每页持有当前修订、已排队修订、确认修订、确认边界代次、降级、待写、上一区间在盘等状态，随页 GUID 移动。Stored stroke、成功 Undo/Redo、有历史的 Clear、viewport 修改、以及热重排/冷重投影/进出保留页/结束页移动推进受影响页修订；Laser/预测/纯 Present 不推进。不得用 `currentPageHasContent` 作保存门控：恢复后 Clear 再离页也必须写出空的当前区间。未登记且无历史的空白占位不写、不挡驱逐。
- **保存时机**：Clear 提交该页“上一区间 + Clear”，确认后释放 `boundaryFallback`。同 lane 翻页时为有持久化义务的非当前页准备卸载用 Full，离开文稿或环境时为旧槽准备 Full。退出屏障在前序 Clear、Undo、Redo 之后扫描活动与停放槽。写入失败保留内存、后续自然保存点再尝试。
- **加载**：首次进 lane 用 `LoadLane` 批量读取已登记页，按 binding 过滤，空 lane 直接确认。已有 lane 的页为 `Resident / Cold / Loading / Failed`。回翻冷页以页 GUID 提交 `Load`，回执须匹配文稿、场次、槽代次、绑定和目标修订、页 GUID、读取代次，以及快照中的页序、SlideID、页修订和确认边界。只安装该页。准入保持关闭，直到有效场景帧就绪。瞬态读失败沿用 250、500、1000、2000 ms 退避，随后转显式重试。翻页或离开会取消旧单页读取意图。Stable SlideID 重排若要改写冷页元数据，先按 GUID 定向读回并在候选槽安装完整载荷，核验失败则保留原槽和原文件。
- **跨 Clear 撤回**：当前区间 Undo 到 floor 且 `previousClearUndoAvailable` 时，依次使用 `clearUndoHistory`、`boundaryFallback`、单页 `LoadPreviousInterval`（只读该页最后版本，取 Clear 之前的部分，并按确认边界核验）。controller 只替换匹配 Page/Slide 的 runtime，以 `undoFloor = 0、intervalOrdinal = 0` 物化并消费跨 Clear 资格；恢复出的 Stroke 可逐笔 Undo/Redo，到空后不得继续进入更早区间。跨最近 Clear 的会话 Redo 以同页有限 CPU continuation 保留后继隐藏 Stroke 及 redo 栈；新 Stroke 取消分支。
- **卸载**：`EvictPresentationPage` 按页守住 `EvaluateUnload` 和存储许可。离开后仍保留 lane 拓扑与 retained 页身份，页壳保留 GUID 与视口。翻页、离开、回执和许可唤醒使用同一逐页路径。等待确认、失败或降级的页保留原运行态。已确认页可释放原撤回历史、重做和跨 Clear 重做分支，逐笔撤回和上一区间从 UInk 恢复。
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

- Good：A 上绘制 -> 换页保存 -> 切 B -> 再进 A；A 的目标冷页单独读回，B 的驻留或待写页保持原状。A 重排或删除页面后仍按 SlideID 显示，删除页 retained，重新出现时恢复。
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

## Scenario: 图形识别与条件渲染修正

### 1. Scope / Trigger

修改 Draw3 图形识别、自动修正、`.uink` 条件渲染映射、runtime history 可见性或修正结果的 Undo/Redo/GPU 恢复时必须应用本合同。

### 2. Signatures

- `Inkeys.CV.ShapeRecognition::RecognizeInkShape(std::span<const InkStrokeView>, float dpiScale) noexcept -> ShapeResult`；导出接口不得包含 `cv::` 类型，OpenCV 头文件只存在于实现单元。
- `EvaluateInkShapes(strokes, ShapeRecognitionContext, diagnostics) noexcept -> ShapeEvaluation` 返回矩形、直线、椭圆、三角形、一般四边形、正多边形六类候选（`kShapeModelKindCount`）；`SelectShapeHypothesis(...)` 统一仲裁。`ShapeResult::type` 为 `AxisAlignedRectangle / RotatedRectangle / Ellipse / Triangle / RegularPolygon`，`geometry`（中心、宽高、旋转、边数、半径、三角形顶点、`square`/`circle`）为画布 px；`rectangle` 仅在 `AxisAlignedRectangle` 时有效。
- `ShapeRecognitionContext::{inputClass, surfaceLongEdgeMillimeters, deviceMode, screenShortSideDip}` 给出输入类别（`Indirect / ScreenPen / DirectTouch`）、触摸面板长边、设备模式（`ShapeDeviceMode::Desktop / LargeTouch`，即设置里的“普通设备 / 大屏触摸”）与屏幕短边 DIP；`ResolveShapeRecognitionThresholds(context) noexcept` 返回当次生效的一档 `ShapeRecognitionThresholds`，绝对尺度字段已解析为 DIP 并以 `*Dip` 命名。`EvaluateInkShapes(..., const ShapeRecognitionCancellation*)` 可在拟合初值与模型之间取消（`Cancelled`），`ShapeEvaluation::sizeVetoed` 表示整组因尺寸否决。
- `ShapeHypothesis` 记录每个候选的质量构成（`baseQuality`、`curvatureEvidence`、`curvaturePenalty`）、闭合测量（最大/合计缺口、最长尾巴及各自限度、`pathPerimeterRatio`）、`largestEdgeBendDegrees`、规整动作与输出几何、全部否决原因。旧标量 `_px` 以几何平均 DPI 为参考（`scalar_px_basis=geometric_mean_dpi`），点坐标 `_px` 保持真实画布坐标。
- `Drawing.ShapeCorrection : bool = true`（设置“形状纠正”）与 `Drawing.LineStraightening : bool = true`（设置“线形纠正”，2026-12-10 由“直线拉直”改名，说明为“支持直线、虚线和箭头”；配置键与代码标识符不改，虚线、多笔直线、延伸、相邻拼接与箭头都受这一位控制）经 `Bridge::ProductState::{shapeCorrection, lineStraightening}` 下发；`WindowController::SetRecognitionSwitches(shape, line)` 一次原子发布两位并唤醒绘制线程，`RecognitionSwitchSnapshot()` 为“位 0 形状、位 1 直线、其余位版本”（任一值变化版本加一），即时生效。
- `Inkeys.CV.LineRecognition::RecognizeLine(LineRecognitionInput) noexcept -> LineRecognitionResult`：单笔直线判定的纯函数，输入存储点列（画布 px）、建模流与物理事件流样本（相对落笔的真实秒）、判定上下文与书写语境用的前几笔，输出是否拉直、两端（画布 px，默认真实落笔/抬起点）、否决原因 `LineRejectReason` 与全部特征 `LineRecognitionFeatures`。`CV::ShapeType::Line` 只作直线拉直的输出类型。
- `ActiveStroke::{motionCapture, inputCapture}`（`MotionCaptureSample` / `InputCaptureSample`，上限各 16384，超限或建模失败标 `motionCaptureTruncated`）；`BeginMotionCapture / CaptureModelOutputs / CaptureInputSample`。`RecognitionMotionBlock` 格式 2（`captured`、`truncated`、`qpcOrigin`、频率、视口、两类样本，坐标已加落笔视口）。
- 调度：`RecognitionScheduler`（绘制线程独占：窗口、组、按 `originId` 的游标、单一在途任务、改写版本；`AcceptRecord / NextJob / Settle / ApplyLanding / CollectFollowers`），`RecognitionJob`（窗口快照）→ `RecognizeJob(job, cancellation, cancelled, diagnostics) noexcept -> optional<RecognitionProposal>`（纯函数），`ShapeRecognitionWorker::{SubmitJob, CancelJob, SetPaused, TakeResult, RequestStop}`（一次一个任务、每个任务交回 `RecognitionJobResult` 终态）。
- `Drawing.DwellCorrection : bool = true`（设置“停留纠正”，形状识别分组第三项）经 `Bridge::ProductState::dwellCorrection` 下发到 `WindowController::{SetDwellCorrectionEnabled, DwellCorrectionEnabled}`：独立原子量，**与“直线拉直”“形状纠正”完全独立**（两者都关时停留照样拉直与纠正），不并入开关快照，切换不作废抬笔识别。
- `Drawing.RecognitionPriority : int = 0`（设置“绘制 → 交互和手势 → 形状识别 → 后台识别优先级”，分组位于触摸与橡皮擦之间，顺序为线形纠正（原“直线拉直”）、形状纠正、停留纠正、后台识别优先级；0 低（推荐）、1 标准，越界按低）经 `Bridge::ProductState::recognitionPriority` 下发到 `WindowController::{SetRecognitionPriorityLevel, RecognitionPriorityLevel}`（独立原子量，**不并入开关快照**：切换不清窗口、不作废结果，从下一个任务起生效）。`RecognitionJob::priority`（`RecognitionPriority::Low / Standard`）由识别线程在接任务时换成 `THREAD_PRIORITY_BELOW_NORMAL / NORMAL`（线程启动即为 BELOW_NORMAL）。不使用 IDLE 与 EcoQoS。提案带 `kind`（Shape / Line / DashedLine / Arrow）、`jobId`、`rewriteVersion` 与按入库顺序的 `segments`（普通笔画或被代表的组）。
- `Experimental.Inkeys3.ConsoleOutput.ShapeRecognition : bool = false`（设置 → 软件调试 →“图形识别诊断日志”，所有构建可见，下次启动生效）对应日志调试通道 `Inkeys::Log::Channel::ShapeRecognition`；`SetShapeRecognitionDiagnosticsEnabled(bool)` 只在进程启动读取配置、通道掩码生效之后设置。
- 识别以不可变的笔画记录 `RecognitionStroke`（点列、样式、来源与标尺、设备模式、屏幕短边、场景键与内容戳、结束边界的交互代次、开关快照、运动数据块与结束原因，均带版本号）为输入：`RecognizeShapeGroup(window, ShapeGroupRecognitionOptions, diagnostics) noexcept` 是只读入参、可在任意线程调用的纯函数（回找、分组、评估、仲裁，并构造替换图形与它自身的足迹）；`CollectRecognitionStrokes(canvas, history, ...)` 与 `BuildShapeCorrectionPlan(..., ShapeRecognitionDatasetDiagnostics* diagnostics = nullptr) noexcept` 是测试与回放用的适配入口。生产路径由绘制线程的 `RecognitionScheduler` 发出 `RecognitionJob`，`ShapeRecognitionWorker`（专用线程）调用 `RecognizeJob` 交回终态，绘制线程校验后落地并以 `RecognitionLanding` 直接改写窗口（不再有回执消息）。`FormatShapeRecognitionDatasetDiagnostics(...) -> std::string` 只做格式化；`WriteShapeRecognitionDatasetDiagnostics(...) noexcept` 把文本写入日志通道。`Inkeys::Log::WriteReliable(channel, module, level, text, timeoutMs, countDropOnTimeout = true)` 供这类不能丢的成批诊断使用：缓冲暂时放不下时唤醒写线程并等待，直到入队或超时；调用方保留数据重试时传 `false`，只在最终放弃时 `RecordDropped` 一次。两个开关的快照见上。
- `InkStroke::{RenderOnlyWhenLatest(), SetRenderOnlyWhenLatest(bool)}` 保存独立于 Undo 的内容元数据。
- `RenderItemState::{active, renderOnlyWhenLatest, visible}` 中 `active` 表示未撤回，`visible` 表示实际参与合成。
- `CanvasRuntimeHistory::{SetRenderOnlyWhenLatest(...), ClearLatestConditionalGroup()}` 负责条件尾组重算和新分支固化。

### 3. Contracts

- 输出矩形（含正方形、保留倾斜的矩形）、椭圆（含正圆）、三角形（等边、等腰、直角、等腰直角、一般）、凸四边形（菱形、平行四边形、等腰梯形、直角梯形、梯形、一般四边形）、正五边形与正六边形（七、八边形手绘时与圆、正方形难以区分，不输出正多边形）；直线只参与竞争，胜出时保留原稿。修正结果是 `StoredInkType::Shape` 的预设图形对象（`Rectangle / Circle / Ellipse / Triangle / Parallelogram / Rhombus / Trapezoid / Polygon / RegularPolygon`），倾斜由对象变换表达，仅描边，颜色、透明度取原稿画笔，线宽取原稿点宽中位数。
- 回找：候选以最新 Stroke 结尾，逐笔向前，最多 20 条（`kMaximumShapeStrokeCount`）连续、同样式、active 且 effectively visible 的 Pen；沿用工具/条件/隐藏/Redo/样式边界。**不按几何相邻提前结束**（2026-12-12 更正 D5/D6）：图形的笔画只要求是连续的一段、与笔顺无关；先画两条对边时它们要靠更早的笔才连得上，按“与已并入笔画相邻”早停会截断合法图形。夹着无关笔画的组由下面的连通判断排除。`UnrelatedStroke` 停止原因只为旧日志保留。连接距离 = `max(基础距离, 包围盒短边 30%, 包围盒周长 9%)`；基础距离为 `max(3×容差下限, 最小短边 25%)`，取最新一笔所属的参数档；停留时低于抬笔下限的小图形按 `clamp(短边/抬笔下限, 停留下限/抬笔下限, 1)` 缩小。
- 完整评估只对“有闭合迹象”的后缀进行：后缀包围盒短边不小于预筛尺寸下限的 80%（预筛下限取最新一笔档、同上下文改间接输入档、改屏幕比例档三者中最宽松的，不得严于整组实际所用的档）；每个笔画端点都接到同组其它笔画上（点到抽样折线段的距离），或先远离端点再绕回自身（远离要求为 `2×连接距离`，另按笔迹主方向上的尺寸估算一次取较小者，斜放的细长图形不被轴对齐包围盒挡住）；并且整组按“端点接到哪一笔就与它相连”只有一个连通分量。每笔按弧长等距抽 32 个点比较（点数不超过 32 时取全部点）。识别在后台线程进行，每个闭合后缀各评估一次（不再限 4 次），跨后缀仲裁的假设上限为 20×模型数，全部评估完再统一选择。
- 两个开关都关时抬笔不采集记录；任一开关的值或版本变化时清空调度窗口、取消在途任务（等它交回终态再发新任务），已经算出的提案按快照不符作废（关了又开落在同一帧也不会落地旧结果）。形状提案要求形状位、直线提案要求直线位仍开；拉直线参与再识别要求形状位开。
- 闭合候选优先于开放直线；同模型、同边数且特征点互在容差内的解释视为等价并合并，质量差不超过 0.02 时取笔数多的一组；胜者与次优分差不足该档 `minimumModelMargin`（初值 0.06）时拒识。
- 后台识别（设计见任务 12-09-recognition-background-worker 与 12-09-line-straightening §12–13）：`NormalUp` 入库成功的普通笔迹在结束循环里复制一份记录交给调度器（单笔超过 16384 点不发）；调度器在没有在途任务时按游标发出下一笔的识别任务；每轮循环取终态、校验并在空闲时落地。识别线程不读 `InkCanvas` 与 `CanvasRuntimeHistory`，也不持有窗口。
- **暂停**（后台识别优先级“低”）：识别服务每轮在“有画布接触（任何工具、手势）或 `navigationActive`（含平移与惯性）”时 `SetPaused(true)`，否则 `false`，只在值变化时发布；暂停期间不发新任务。识别线程在取消轮询处暂停：轮询先无锁读暂停量，为真时在 `State::mutex` 上等待“恢复、取消本任务或停止”；`SetPaused`、`CancelJob`、`RequestStop` 都先写原子量、再在同一把锁下同步后通知，不丢唤醒。计算是任务快照的纯函数，暂停不改变结果。检查点：形状组后缀循环、单组评估的准备后与过滤后、贴边比例循环每 256 段、每个拟合初值、矩形/多边形拟合的每轮迭代、去尾重拟合与计分之前、直线判定三处；单个 OpenCV 调用不中断。暂停时长记为 `pause_us`（数据集 `pen_up_end` 行末与绘制线程 `outcome` 行），`elapsed_us` / `compute_us` 仍为墙钟时间（含暂停）。
- 调度与识别线程：同一时刻最多一个在途任务；每个任务恰好结算一次（无提案、作废、取消、失败、落地都结算），结算后游标前移，落地且恢复了后来各笔时游标回到第一笔被恢复的笔（递归）。识别线程对每个任务都交回终态并唤醒；停止在等待用的同一把锁下同步、已接收的任务交回取消；故障时交回失败，绘制线程见 `Running()` 为假即清空窗口。只接受当前在途任务、当前改写版本的结果。窗口按“页面 GUID + 场景代次”保留最近 20 条（记录总量超 32 MB 整组淘汰），**连续性只靠内容戳**：新记录的“追加前内容戳”等于窗口末尾的“入库后内容戳”（或落地后内容戳）才接上，否则清空窗口——撤回、重做、擦除、图形提交等任何改了可见内容的操作都自动隔断。新记录不取消在途计算；诊断数据集排在终态交付之后，只在没有任务时逐批写（待写队列上限 16 MB，超限整块丢弃并记一行）。
- 提案落地前五项全部与当前值相等：页面 GUID、场景代次 `acceptedStrokeSceneGeneration`、内容戳、画布交互代次、开关快照。画布交互代次在落到画布上的落下（任何工具、手势、选择模式拖动）、平移与惯性进行中（以及视口变化）、图形焦点、回读/加载/非持久化画布命令、退出保存屏障与致命保存开始时推进；记录上存的是这一笔**真实结束边界**（处理决定它结束的那次抬起时）的值，续接成功后由真正结束的那次抬起覆盖。暂缓条件：绘制接触、手势、续接候选、导航与加载、编辑焦点、待结算命令、待处理输入；来源必须正好是可见末尾的完整、有序序列（延后落地见下）。没有后来各笔的普通提案沿用 `applyShapeCorrection`；第一次写画面之前与补图块之后各复查一次提交排序点（`recognitionCommitBlocker`：停止、开关、交互代次、待处理输入、待处理命令、命令边界），复查没过只说明准备期间来了新输入或命令，提案保持待落地，下一帧重新走正式校验（不设次数上限；复查能拦住的情况都会先被正式校验处理，不会每帧失败）；其它原因的失败作废。替换图形复制进计划与候选画布，重试时仍可用。`canIdle` 含 `!recognitionWake.ready`；有时限的等待先取唤醒代次再试取输入并复查命令与识别唤醒。
- **延后落地**（用户 2026-12-10 裁定，同时适用于形状纠正与直线拉直）：结果已满足、只因又落下了新笔画而没落地时不作废——新笔全部抬起后撤回全部新笔 → 落地之前的纠正 → 原样（不带条件标记）恢复新笔 → 新笔按入库顺序重新进入识别（递归：可单独纠正、与前面未纠正的笔成图形、并入之前的组，或什么都不是）。资格：提案之后没有阻断（`advanceCanvasInteraction(qpc, nonBlocking)`：非激光的画布接触与平移、惯性、视口变化传 `true`；编辑焦点、回读、加载、命令、退出、栅格提交失败、激光记为阻断）；`CollectFollowers` 要求提案全部来源仍在窗口、窗口内容戳一直接到当前历史、其后都是普通笔画。没留下笔画的接触（取消的点按、手掌观察）不阻断。**平移不作废**（用户 2026-12-10 裁定）：平移、缩放与惯性只改视口、不改笔迹的画布坐标；平移进行中按导航暂缓，停下（惯性也结束）后的第一帧照常落地，平移期间画的笔画照常走延后落地；落地准备期间开始平移由提交前复查拦住，停下后再落。热前像按画布身份、`RenderItemId`、`rasterKey`、`afterState` 匹配、不含视口（见“热前像跟随画布”），平移后落地不会贴回错位像素。
- 基于原始笔迹的再识别与延后落地共用候选事务 `applyRecognitionTransaction`：从末尾逐项回退（后来各笔 → 各段；组先撤代表项再撤显露的原稿；第一段是组时保留它的原稿作条件尾部；锚点是普通笔时撤到它为止），栅格令牌取最后弹出那一项的前状态并逐项串接；参与笔画带条件标记按原顺序重新追加，再追加 R，后来各笔原样重新追加；登记已初始化时游标回退 N（N 为实际撤回的 `Append` 项数且逐项相符），新追加的项一律取新的递增序号（重写区间夹着激光终结或有待编号的激光终结时拒绝——`lastLaserTerminalSequence` 常驻记录，不随激光消退丢失）；来源记录转给副本；一次合成重建，成功才整体换入并丢弃热前像，失败用原画布与原历史重建。之后撤回顺序：后来各笔 → R（显露全部原稿）→ 原稿逐笔；拉直线等中间纠正结果不可达。多个组可与普通笔画交错参与（例如三条拉直线 + 第四笔 → 矩形）。以下为单组情形的原始描述，规则已由上式推广：回执把窗口末尾的原稿记为“由纠正图形 Q 代表的组”；之后的笔画与组整体进出后缀。得到新图形 P 时，绘制线程在候选画布与候选运行态上撤回后来各笔与 Q、把后来各笔按原样带条件标记重新追加（沿用原笔的操作顺序号、栅格令牌首尾相接）、再追加 P，用候选做一次合成重建，成功才整体换入并丢弃热前像；失败用原画布与原历史重建。之后撤回一次显示全部原稿，再撤回逐笔少掉后来的笔，Q 不可达；整页保存保留原稿与副本（条件项）和 P，重载后显示 P、撤回一次显示全部原稿。前提（沿活动链逐一相接——允许跳过已废弃的槽位，不得跨过活动项或重做栈里的项；undoFloor；已初始化登记的最后 N 条都是 `Append`；无编辑焦点与待落定焦点项）任一不满足即作废。后缀可以从任何普通笔画或任何组的首条开始（组整体进出）。
- 退出保存屏障与 `captureGraphicsFatalExit` 开头停止采集与落地（不等线程）；线程由 `Run` 里的 `std::optional<ShapeRecognitionWorker>` 持有，析构时置停止并汇合。
- 数据集诊断默认关闭，与其它调试开关一样写入日志文件（`<程序根目录>\Inkeys\Logs`）的 ShapeRecognition 通道，不受日志等级过滤。**不得创建控制台，也不得写标准输出**：产品里没有 `AllocConsole`，识别相关代码不使用 `std::cout`。开启它不得顺带开启 Draw3 设备/驱动环境诊断。
- 数据集写入必须不丢、不截断：日志单条记录上限 16 KB，原始笔迹与采样点的点列每 128 个点分成一条 `stroke_points` / `stroke_fit_points` 记录（带 `offset`、`count`）；文本按行成批（每批不超过 12 KB）经 `WriteReliable` 提交。启动标识只有真正写进日志才算写过。日志未在接收或等待超时则放弃本次剩余内容，不影响识别与绘制。
- 同一次最终抬笔尝试只读取一次诊断原子开关。关闭时不得构造 dataset/attempt 容器或格式化字符串，并向 CV/adapter 传 `nullptr`；开启时记录候选停止原因、回找（连接距离、各后缀的闭合迹象、实际评估的后缀）、笔画/点数、DPI、样式、输入与视觉边界、实际中位笔宽、替换宽度、每个候选模型的全部指标与否决原因、当次生效的参数档、置信度、结果、识别耗时和完整评估次数。只有实际评估的后缀产生 attempt。绝对量输出键必须以 `_px`/`_dip` 标明单位。
- `median_width_px` 必须来自视觉诊断的实际输入中位宽；`replacement_width_px` 只在生成修正结果时赋值，拒绝样本保持 0。诊断 writer 必须 `noexcept` 并在分配/控制台异常时关闭失败，不能终止绘制线程。
- 候选样式只比较 Pen 类型、RGB、opacity 和 texture；采样点 width 受压力影响，不得用于切断跨 Stroke 候选。width 只参与最小尺寸、边带和最终替换宽度计算。
- 识别器最多处理每笔 1024 个采样点、总计 4096 点；非法坐标/DPI、超限、OpenCV 异常都返回 `Unknown`。所有绝对容差先以 DIP 计算并只转换一次到画布 px；同一几何与 width 同比例缩放后，1x/2x DPI 必须得到等价分类和 DIP 容差。
- 判定为“少量硬否决 + 统一质量分 + 模型竞争”。硬否决：短边小于该档最小短边或 `8×中位笔宽`、长宽比超过 6、路径长度比不在 0.70–2.50、任一笔自身路径超过周长 1.5 倍（绕圈）、尾巴超限、单处缺口或缺口合计超限、某一笔去尾去掉过半或去尾后带内比例低于 0.50（无关笔画）、笔迹中途连续离开轮廓带的最长一段超过 `max(2×容差, 周长 5%)`（轮廓上另有结构，例如房子形的屋顶）、多边形任一边实测覆盖低于 0.50、正多边形顶点偏离超过外接圆半径 18%（角点结构已确认时为 35%）。**角点结构确认**：正多边形在规整之前先按各边自由拟合出多边形；它的每个内角都在 60°–150°、最短边不低于平均边长的 0.35、按 0.4×容差计算的严格残差不超过 0.15，且比矩形与椭圆的严格残差至少低 0.05 时，认定笔迹确实画了这么多个角——（自由四边形存在时还要求它的严格残差不低于该多边形的结构残差，否则多出来的角没有依据。）此时矩形、椭圆、三角形与四边形以 `structure_mismatch` 退出竞争（矩形靠圆角放宽、椭圆靠宽容差也能贴上手绘五边形，但解释不了这些角），顶点偏离上限放宽到 35%，变形限度不变。凸包近似得到的 5–8 个顶点先去掉内角大于 150° 的假角（笔画出头造成）再作为初值。规整后原迹到输出轮廓的 P90 距离超过 1.5×容差时不纠正。 **闭合图形的前置过滤**（在任何拟合之前）：重采样后全部点的凸包最小外接矩形短边低于 `max(最小短边, 8×中位笔宽)` 直接按 `shape_too_small` 否决；离凸包边界超过 `max(2×容差, 25%×凸包短边)` 的笔迹长度占比超过 25% 按 `off_edge_ratio_too_high` 否决（一行手写）。**尺寸判定以贴合最好的闭合模型为准**：基础质量分最高的闭合模型只因太小被否决、且变形与结构检查都能通过时，整个后缀按 `shape_too_small` 否决，其假设不进入跨后缀仲裁，别的模型不得顶替。同样整组否决、保留原稿的还有两种“宁可不纠正，也不纠正成错误图形”的情形：椭圆贴合最好（基础质量分最高的闭合模型）却只因闭合检查（尾巴、缺口、合计缺口、中途绕出）被否决——这是起笔带回钩的圆，多边形靠角区吸收了回钩，不得顶替；正多边形的角点结构虽已确认，但边中段的圆弧证据不低于 0.30——这是画歪的圆，不给多边形也不把椭圆放回来（实测识别正确的五、六边形都不超过 0.28）。`ShapeEvaluation::vetoed` 表示整组否决，原因写在 `selection.rejectionReason`。
- **三角形与四边形的子类**（`ShapeGeometry::variant`）：规整从约束最多的一档开始试，规整后原迹到轮廓的 P90 距离超过 1.5×容差就退到下一档，最后一档保持拟合出的形状。三角形：三边相差不超过 12% 为等边（退到等腰）；有一个角与 90° 相差不超过 8° 且两直角边相差不超过 10% 为等腰直角（退到直角）；两边相差不超过 10% 为等腰；一个角在 8° 内为直角；其余为一般三角形（只摆平最接近水平的一条边）。各档独立判定、按“等边 → 等腰直角 → 等腰 → 直角 → 一般”的顺序逐档尝试，梯形同理（等腰 → 直角 → 梯形）。四边形：两组对边都在 8° 内平行为平行四边形，其中拟合出的四条边最长与最短相差不超过 10% 的先试菱形；只有一组对边平行为梯形，其中两腰倾斜量之和在 8° 内的先试等腰梯形、有一条腰与底的垂线相差不超过 8° 的先试直角梯形；其余为一般四边形。带约束的子类摆平最接近水平的边时整体刚性旋转（不破坏已吸附的等长、平行、直角），限度与矩形相同（10° 且位移不超过摆正限度）；变形检查针对摆平之前的轮廓，与矩形、正多边形一致。x/y 标尺不同时仍按子类规整，但 `variant` 报 `none`、只交出顶点（DIP 里的等长、垂直换算到像素后不再成立，无法按带约束的预设构造）。梯形输出顶点的约定：两底是 `quad[0]→quad[1]` 与 `quad[3]→quad[2]`；等腰与直角三角形的 `triangle[0]` 是顶角或直角顶点。
- **矩形与四边形的仲裁**：四边形四个角与直角的偏差都不超过 10° 时归矩形——矩形合格则四边形以 `equivalent_model` 退出；矩形不合格（例如低于书写大小）时四边形留在竞争里以免被椭圆顶替，但不用它来纠正，原因沿用矩形的否决原因。偏差超过 10° 且矩形合格时，**矩形优先**：四边形的最终质量分（含圆弧证据扣分）领先矩形不足 `minimumModelMargin` 即以 `equivalent_model` 退出；不再凭“严格残差更低”让矩形退出。最短边低于平均边长 0.25、或有内角小于 30° 或大于 150° 的四边形按 `irregular_polygon` 否决（只因太小被否决的四边形同样检查）。
- **构造为图形对象**：带约束的图形在局部坐标里构造，使图形系统的约束校验在浮点下精确成立，位置与朝向放在对象变换上。等边三角形用 `Triangle + CenterRadius + Equilateral`（中心与一个顶点）；等腰三角形用 `Triangle + Isosceles`，底边在局部 x 轴、顶角在局部 y 轴、`constraintVertex = 0`；平行四边形以中心为原点取 `{a, b, -a, -b}`；菱形把两条对角线放在局部坐标轴上；梯形两底沿局部 x 轴，等腰梯形以下底中点为原点并带 `Isosceles` 约束；一般四边形用 `Polygon + Points`；直角三角形与一般三角形直接用三个顶点。
- 已知取舍：一边一笔画五边形时，如果前四笔已经首尾相接（最后一条边很短），会在第四笔抬笔时先被纠正成一般四边形；第五笔抬起后由基于原始笔迹的再识别改成五边形。结果到达时下一笔已经落下按延后落地处理。
- **直线拉直**（设计见任务 12-09-line-straightening §3、§11.7、§12.6 与 implement.md 实施记录）：闭合图形没有胜出、直线开关开、普通笔迹、真实抬笔或续接到期时，对窗口末尾那一笔判定；接受则输出 `PresetKind::Line` 图形对象（两端默认真实落笔/抬起点，样式与笔宽取法同其它纠正），走普通纠正落地。判定单位：间接输入（两种设备模式）与桌面档用 DIP；大屏档（屏幕笔/手指）在 `physicalScaleTrusted` 时用毫米，否则用虚拟毫米 `DIP × 1000 / 屏幕短边 DIP`（未知按 1080）。前置：运动数据完整（截断、缺真实端点即不拉直）、弦长不小于最短长度（桌面·间接/屏幕笔 120 DIP、桌面·手指 160 DIP、大屏 120 mm）、书写语境未命中（与上一笔间隔 ≤ 500 ms 且挨近的连写链里，只有短于最短长度的笔画算字迹；长度不到字迹尺寸中位数 2.5 倍视为书写；长边小于 2 倍笔宽的“点”不计）。否决：出锋（抬笔前 16–50 ms 的真实速度 / 峰值 > 0.35，覆盖不足时改用 Modeler 同源速度且门槛 0.25；停住之后才抬起视为速度 0）、往复、波浪、折角（逐个候选：≥ 常规门槛，或附近有同段显著速度谷且修正证据不在此处时 ≥ 较低门槛；端部小钩只有横向偏移超过 max(2×抖动上限, 0.3×容差) 才否决）、圆弧（只对像圆弧的笔画：在平滑后的轨迹上判断（平滑只用所看区间内的样本，端点抖动段不参与），须偏在一侧、横向偏离只有一个峰（去掉首尾 5%，按峰值 15% 的滞回计转折，`bow_humps` ≤ 1）、中段前进方向不换向（去掉首尾 15%，按 max(8°, 50% 净转角) 的滞回，`bow_reversals` = 0）；多段弯曲、中段向心方向相反与两侧波动都不受圆弧规则限制。单笔判定中，最大偏离 / 弦长超过直区 0.045 且不呈目标运动形态时否决；峰在 0.3–0.7 且超过上限 0.07 时，不论运动形态都否决——弧线末段自然弯向终点，会伪造修正证据。停留模式与多笔片段不适用；多笔整组仍用各档 `straightRatio`。任务 12-11-line-false-positive-tightening）、速度剖面（峰均比低于门槛且没有修正证据，`speed_profile`）、偏离（容差 `clamp(a + b·L, 下限, 上限)`，有末段修正证据时最多放宽到 `(1+c)` 倍；平均偏离不超过 0.7–0.75 倍容差）。速度先做 5 点中值（不跨段）去掉输入时间戳抖动造成的单帧尖刺。端点抖动：抖动上限路程内最后一个静止样本之后的位移且方向与主体明显不同时，该端改回静止位置。全部参数为经验初值，集中在 `LineRecognition.cpp` 的 `kTiers` 与文件头常量。
- **运动采集**：只在直线开关开且工具是普通笔/硬笔时于落笔锁存开启；建模流在五处 Modeler Update 成功后追加本次输出（落笔、普通 Move/Up 的增量、终点更新、续接（标续接插值并开始新段）、停笔推进（标 Settle）），抬笔补帧（Save/Restore 之间）与预测、合成续写不采集；物理事件流在 `consumeLatestSnapshot` 按序号去重后记录（合成终态标 `synthetic`）。建模失败标截断。复制进记录时加落笔视口，带 `qpcOrigin` 与频率；“模型时间 + 生成时的 `modelTimeOffset`”即段内真实相对时间。
- 统一质量 `Q=0.50×(1-E)+0.30×C+0.20×I-0.01×(参数数-2)`，其中 E 是按容差截断归一的弧长残差，C 为轮廓覆盖，I 为解释比例；再减去圆弧证据修正：对多边形的每条边取带内笔迹在 [0.20,0.35)、[0.35,0.50)、[0.50,0.65)、[0.65,0.80] 四段的质心，前两段连线与后两段连线的夹角按顶点绕向求和，与 `0.30×外角和` 之比为 μ∈[0,1]；多边形扣 `权重×μ`，椭圆扣 `权重×(1-μ*)`，μ* 取质量不低于椭圆 0.15 的最佳合格多边形的 μ（权重初值 0.12）。Q 不低于该档接受线（初值 0.70，直接触摸 0.68）才可纠正。
- 闭合：每笔两端连续离开轮廓带的部分是尾巴，在重拟合与计分前去掉，限度 `max(2×容差, 周长 6%)`；轮廓上未覆盖的弧段是缺口，单处限度 `max(2×容差, 周长 8%)`、合计 `max(2×容差, 周长 15%)`，多笔的每个接头各自适用；允许范围内的缺口不增加 C。初值同时取整体凸包与“每笔两端各去一小段”后的凸包，尾巴不得撑大拟合结果。
- 角区：多边形每个顶点沿相邻较短边的 30% 为角区；位于该顶点两条邻边内侧、到顶点距离不超过 `角区长度/cos(内角/2)`、且在“尖角”与“内切圆弧”之间的笔迹距离记为 0，并把顶点到其投影之间补为已覆盖。手绘圆角矩形因此按矩形识别，圆角大小不参与判定。
- 规整：矩形倾斜不超过 10° 且角点位移不超过 `max(2×容差, 0.20×短边)` 时摆正，否则保留倾斜输出；宽高相差不超过 10% 吸附为正方形。椭圆两轴相差不超过 12% 吸附为正圆，否则主轴按同样的角度与位移限度摆正或保留。正多边形相位与“底边水平”相差在限度内时取标准朝向。三角形保持三个顶点，只把最接近水平且在限度内的一条边摆平。矩形输出沿用名义 4 DIP 圆角。
- 一组笔画的显示快照（X/Y DIP 标尺）、设备模式与屏幕尺寸取最新一笔落笔时锁存的值。CPU 提交旁挂最近 20 笔自有数值来源记录，按 item generation 隔离，不写入 uink、不保留 contact 指针。输入类别取可靠识别的来源（屏幕笔、触摸，其余为间接输入）；一组笔画全部有来源记录且类别一致时采用该类别，否则按间接输入。物理标尺可信要求每一笔自身可信，且全组的显示器、显示代次、标尺数值与最新一笔一致、来源**种类**相同（手指多笔每次接触的编号与代次本来就不同，不比较）；未知/间接/混合/失效来源回退，诊断明确记录 physical_unavailable/indirect_input/mapping_mismatch/missing_provenance/display_changed/source_changed 等原因。速度橡皮响应和调测覆盖不影响识别。
- 参数分档先按设备模式：间接输入两种模式都用 DIP（最小短边 56、容差 `clamp(max(6, 0.06×短边, 0.75×中位笔宽), 6, 20)`）；**桌面绘制**下屏幕笔 72/10 DIP、手指 80/12 DIP（最小短边/容差下限，不用物理尺寸）；**大屏触摸**下屏幕笔与手指同一档：EDID 可信时 `20 mm + 130 mm×w` 与 `3 mm + 3 mm×w`，`w = max(0.25, SmoothStep((长边 − 320 mm)/880 mm))`（与笔速橡皮同源，52–150 mm），不可信时取屏幕短边的 14% 与 0.55%，屏幕尺寸也未知时 151/6 DIP。最小短边桌面档在 32–480 DIP 内、大屏档只保留 32 DIP 下限；容差下限两档都夹到 4–48 DIP；触摸相对量 0.07、接受线 0.68，容差上限为 `max(下限, 0.12×短边)`。数值为经验初值，集中在 `ResolveShapeRecognitionThresholds`。
- 条件可见性按 active 序列从后向前计算：`visible = active && (!renderOnlyWhenLatest || 后方不存在 active 非条件项)`。修正时原稿设为条件项，追加的修正图形保持非条件；因此修正图形存在时隐藏原稿，撤回它之后末尾条件原稿整体恢复可见。
- **停留纠正**（设计见任务 12-10-dwell-correction）：画笔/硬笔的笔画在笔按着时停留 1 s（`Draw3.DwellDetector.h`：动态窗口，最近 1 s 的样本外接框对角线不超过设备档阈值——屏幕笔 1.5 mm/6 DIP、桌面手指 3 mm/12 DIP、间接输入 4 DIP、大屏 4 mm 或 0.0037×屏幕短边 DIP，夹在 3–48 DIP；路径不足 64 DIP 不触发；触发后锁存，离开停留范围即重新武装并推进 epoch）。落笔时锁存资格，运动采集在“直线拉直或停留纠正”任一开着时开启。触发后由活动笔画构造单项 `RecognitionJob{dwell = true, holdPoint}`（点列与运动样本加锁存视口，停留纠正自带最近 8 条入库普通笔迹记录（两个抬笔开关都关时也收集，但不进调度器），使用时只取同页、同场景、历史里仍 active 且 visible 的项，只作直线书写语境，`suffixStartAllowed` 只允许末项），交给**第二个 `ShapeRecognitionWorker`（停留识别线程，任务优先级 Standard，从不 `SetPaused`）**；同一时刻最多一个停留任务，那一笔失效（抬起、取消、离开停留范围、关闭开关）即 `CancelJob`；结果在本帧输入（抬起、移开、手掌仲裁）消费之后才应用，停留线程的唤醒并入空闲判定。断触续接 `Restart()` 停留窗口（保留路径、推进 epoch）并以续接落下为首样本。已知限制：只看每帧消费到的最新快照（帧内越界又返回会被合并）；停留拉直至少要 3 个物理样本；停留 Click 后立刻抬笔，部分设备可能截短震感。停留模式的判定：直线不看速度与加速度（跳过建模流要求、出锋、速度剖面、弧线速度佐证、速度谷拐角与目标修正证据），终点取停留点，偏离容差 ×1.5；形状 `ShapeRecognitionContext::dwell` 让轮廓带容差 ×1.3、最低置信度 −0.08，其余门槛不变。识别线程对停留任务不写完整数据集，只写一行 `dwell_job`。结果在每帧 `serviceDwellCorrection`（`Draw3.DwellCorrection.inl`）校验：同一接触仍按着、epoch 未变、开关开、工具与视口未变、无编辑焦点，否则 `dwell_discard`（抬笔前没算完就按原抬笔流程）。转换：识别对象减去视口后换成活动形状（`RuntimeShapeState` generic），清 L1 写域并按手掌转换同一路径重建共享活动层；直线 = `PresetKind::Line` 起点固定、终点走形状工具的预测路径；形状按 `ResolveDwellGrab` 抓点——顶点类控制点、正多边形任一顶点（绕中心旋转换算到唯一顶点控制点）、正圆圆周任意处抓半径点（按 r/|笔尖−圆心| 缩放，不跳）、椭圆长短轴四端点抓轴点（另一侧中心对称），命中半径 22 DIP；抓到则 `dwellEdit`（真实端点推进会话、预测只作用于副本，提交取 `Commit()`，无效退回纠正结果），否则 `dwellFixed` 定住。抬笔按形状工具的提交路径入库（一条历史，原手绘从未入库）并进入形状编辑；形状不再参与手掌晋升与抬笔识别。诊断：`dwell_trigger`、`dwell_job`、`dwell_apply` / `dwell_discard`、`dwell_result`、`correction_haptic`。
- **线形纠正的多笔部分**（设计见任务 12-10-dashed-line-correction，`design.md` §3–§12）：仲裁顺序为闭合图形 → 箭头（2026-12-11）→ 虚线 → 多笔直线（先延伸紧挨着的直线组，再原始多笔）→ 末尾单笔直线；都只对真实抬笔或续接到期的普通笔迹末尾，停留任务只做单笔。`Inkeys.CV.LineRecognition` 新增纯函数 `RecognizeDashedLine`、`RecognizeMultiStrokeLine`、`SnapLineToNeighbor` 与 `ResolveLineUnits`（单位与分档同单笔，三档参数在 `kGroupTiers`），`RecognizeLine` 新增 `motionPiece`（多笔逐笔只做出锋、往复与速度剖面）。
  - 虚线：≥ 3 节，只看几何、不看速度；节长 ≥ max(3×笔宽, 6/8 DIP、4 mm) 且 ≤ 72/96 DIP、72 mm 并 ≤ 2.5×其余节中位数；每节偏离 ≤ max(噪声, 0.2×节长)、路径/弦 ≤ 1.3；方向 ≤ 15°/18°、前后半折线 ≤ 10°/12°、共线 ≤ 0.6·T(总长)；沿线单调；间隙 ≥ G0 = max(1.5×笔宽, 6/8 DIP、3 mm)、≤ 3×节长中位数且 ≤ 2.5×间隙中位数+噪声；节间时间 ≤ 1 s（已落地虚线组内与组到第一条新节不查）；总长 ≥ 60/80 DIP、60 mm。输出 `PresetKind::Line`、`LinePattern::Dashed`，按各节中心线的平均节长与平均间隔（`LineGroupResult::dashLength/dashGap`，画布 px）经 `FitDashPattern` 铺满线长，首尾都是完整一节（2026-12-11）。线宽：单笔直线、原始多笔与虚线取点宽中位数，但不低于参与笔画中最大的 `RecognitionStroke::nominalWidth`（提交时的笔设定宽度；`motion_meta` 记 `nominal_width_px`）；`line_extend`、`dashed_extend` 沿用落地线宽。
  - 虚线暂扣：`RecognitionProposalKind::DashedLine` 的结果在绘制线程先 `Settle` 任务并放进 `heldDashedProposal`（后面的笔照常识别）；之后的结果若是完整包含它的虚线提案（续画一节）就替换并重新计时，否则（别的提案、无提案）丢掉这次结果、`RewindCursor` 把游标退回虚线末节之后、虚线立即转入 `pendingRecognitionProposal`，新笔按延后落地重新识别（虚线作废或落地失败时也会重新识别）。到期：从末节最后一次真实抬起（`tailLiftQpc`，运动截断时取提交时刻）起满 1 s，且 `heldDashedReady()`（无在途任务与待识别记录、`active` 为空、无手势、无排队输入）时转入；先判到期再查条件。空闲等待只在“仅差时间”时按到期封顶（已过期至少 1 ms），其余由事件唤醒。`ApplyLanding` 对已结算的任务同样把游标移回第一笔被恢复的笔，所以暂扣落地时不得有在途任务。
  - 多笔直线：原始多笔 ≥ 2 笔，整体拟合，方向、折线、偏离与平均偏离同单笔容差，投影并集连通（空隙 ≤ G_join = max(3×笔宽, 12/16 DIP、6 mm)，重合不限长度），沿线相邻两笔接头处横向错位 ≤ G_join，每笔沿整体方向的实际回退（正反取小）≤ max(噪声, 2%×跨度），每笔在其余笔之外的新长度 ≥ max(2×G_join, 10%×自身长度)（重描不算接续，`retrace`；延伸时下限为 max(噪声, 10%)，短补笔也能延伸），这组仍可能成虚线（全是短节、节间 ≤ 1 s、每个接头都隔着 ≥ G0 的间隔）时留给虚线（`dash_like`；两段短节之后没有第三节时保持原样，已知限制），最大偏离用原始点、平均偏离用等弧长样本，整体长度 ≥ 单笔最短长度，书写语境按整组判定；逐笔运动：长度 ≥ 0.5×最短长度且运动完整的笔各自跑 `motionPiece`，全部通过且至少一笔可测，弯线区证据取最长可测笔。延伸：紧挨着的同样式直线组（`RecognitionWindowGroup::kind == Line`，带落地时的两端与线宽）为 anchor，方向固定、新笔不做运动判定、新长度规则同上（否则 `no_extension`），两端都可延伸；落地走再识别。虚线组续画同理走再识别（`dashed_extend`），判定前把组的原稿副本投影到落地的那条线上并沿线线性伸缩到落地两端（拼接造成的横移、沿线移动与旋转都按看得见的线算），原稿不改。虚线组不参与图形与直线后缀。
  - 相邻拼接：线形提案准备落地时（三条路径之前统一调用），前一个可见历史项（沿前驱链跳过被隐藏的条件原稿，最多 64 步）若是直线图形（`ReadLineShapeEndpoints`：`Kind::Line`、无 parts、构造预设为 Line；纠正产生的或形状工具画的，线型不限），新线一端距它一端 ≤ 24/32 DIP、20 mm，方向差 ≤ 10°/12°，远端沿外向延伸超过该距离且偏离延长线 ≤ T(新线长) 时，把新线放到延长线上、近端与其端点重合，`RebuildLineReplacement` 保留身份与样式重建替换与足迹；每次准备落地从识别给出的两端重算，落地回执把最终两端写进窗口里的组。
  - 箭头（2026-12-11，设计见任务 12-11-arrow-correction `design.md`）：杆是紧挨着的直线组或虚线组（窗口内，落地走再识别事务），或窗口首条记录带的锚点 `RecognitionStroke::lineAnchor`（提交记录时由绘制线程捕获：紧挨着的前一个活动项是可见、非条件的形状直线，且它前面不是条件原稿）；头部是其后 1–4 笔、颜色与透明度与杆一致的普通笔画。`CV::RecognizeArrowHead`：对杆两端各试一次，顶点取沿外向最远的头部点、到杆端 ≤ max(4×杆宽, 24/32 DIP、20 mm)；每笔最近点离顶点 ≤ 翼长上限+噪声（否则 `stray_stroke`）；按杆轴两侧分翼，每翼过顶点拟合，翼长下限 max(2.5×杆宽, 8/10 DIP、4 mm)，上限按点到顶点的实际距离 ≤ min(64/80 DIP、50 mm, 杆长 1/4)（用户裁定），偏离 ≤ max(噪声, 0.25×翼长)，与杆反方向夹角 10°–70°、总张角 ≤ 140°、两翼长度比 ≤ 2.5；头长与总宽取两翼投影的平均（线宽单位，头长 ≥ 2）。只有一翼时不成立（`one_wing`），补齐后再识别。提案 `kind = Arrow`（`IsLineKind()` 为真）、`arrowTipAtEnd`、`arrowHeadLength/Width`、锚点杆的 `anchorItem`（排在 `expectedVisibleItems` 最前面，不进 `sourceOrigins`）。落地前所有路径先 `prepareArrowProposal`：杆（预期可见末尾第一项）须仍是活动、可见、非条件的直线图形且两端与识别时差 ≤ 0.5 px，再 `RebuildArrowReplacement`，否则作废 `anchor_changed`；箭头不走相邻拼接。锚点杆只走普通纠正：有后来各笔时作废 `anchor_followers`；来源核对只对第一项放宽为 Shape（`ShapeCorrectionPlan::firstIsShapeAnchor`），它与第一笔头部之间允许夹着不活动项；锚点与头部原地标条件后追加箭头，撤回一次显示形状直线与头部。组杆撤回一次显示杆的手绘原稿与头部。落地后组种类 `RecognitionGroupKind::Arrow`：不进图形后缀，也不作延伸、延长或箭头的杆。已知限制：短于延伸方向检查下限（约 9 DIP）、又伸出杆端的极短单翼可能先被直线延伸吸收；窗口之外的纠正直线不作锚点。
  - 诊断：数据集 `record=line_group`（每种取被接受的或最长后缀的那次）；去向新增 `held`、`superseded`、`released_next`、`released_timeout`、`after_dashed`，`line_snap` 行；回放额外按日志顺序扫描多笔线形并把接受的写到标准输出（不进回放日志）。箭头写 `record=arrow`（杆来源、笔数、结果、两翼长度与夹角、张角、头部尺寸），去向新增 `anchor_followers`、`anchor_changed`，结果日志 `kind=arrow|arrow_anchor`、`type=arrow`；回放只调用判定函数，不覆盖箭头。
- 纠正震动：停留纠正转换成功与抬笔拉直/纠正落地成功时，若这一笔由笔绘制（`RecognitionStroke::hapticCursorId` / 提案同名字段非 0）且“绘制时震动反馈”开着，按 `pen-haptics.md` 的纠正确认合同震一次。
- 持久化（UInk 1.1 INK-15 / SAVE-4）：`CaptureCanvasTail` 导出全部 active 项（已撤回项不导出），条件项带 `renderOnlyWhenLatest`；导入把 Ink 与 Shape 的标记带进 `Draw3UInkStrokeSnapshot`（不再计 `latestVisibility` 回退）；`MaterializeCanvasPage` 以同一标记写入 `InkStroke` 与 history 条件项，可见性由上式得出，与 INK-15 的末尾最新组等价。整页写入、翻页冷读、重启恢复、桌面撤回清空之后，撤回修正图形仍显示原稿。读回后不恢复识别线程的“被代表的组”，不做再识别。
- 撤回矩形仍只消耗一个历史项；之后原稿按原 Stroke 顺序逐笔撤回。Redo 先隐藏条件原稿再恢复矩形。撤回矩形后追加新内容时，必须先把当前末尾条件组固化为普通内容并同步 document sidecar，再丢弃 Redo 分支。
- 修正、Undo 和 Redo 的 dirty rect、热前像与 composition restore 必须覆盖原稿和矩形 footprint 的 Tile 并集。先用预演 history 生成目标画面，GPU 成功后才提交 CPU history、document 元数据、raster token 和 redo 游标。

### 4. Validation & Error Matrix

| 条件 | 必需结果 |
|---|---|
| 输入非法、OpenCV 异常、低置信度或负类冲突 | 返回 `Unknown`，原稿与 history 不变 |
| 诊断关闭 | 仅一次 atomic load；不构造报告、不格式化、不输出 |
| 候选在样式/工具/history/几何边界截断 | 输出真实 collection stop reason；恰好 20 笔不得覆盖已记录的 `history_start` 等原因 |
| 同一 Pen 的不同 Stroke 压力宽度变化 | 继续收集候选；不得报 `style_mismatch` |
| DPI 从 1x 变为 2x，坐标/width 同比例缩放 | 分类、归一化几何和 DIP 容差等价 |
| 2% 简化得到的角数不对，但 3%–5% 存在合法角数 | 各尺度都作为初值，不因首个 epsilon 早退 |
| 圆与正多边形在放宽容差后互相都能拟合 | 由边中段净转向（圆弧证据）决出，分差不足时保留原稿 |
| 圆钝转角、接头留小缺口、收笔带短尾巴或沿边重描 | 在各自限度内允许修正；尾巴不进入输出几何，缺口不增加 C |
| 缺口或尾巴超限、单笔绕圈、书写大小、组内混入无关笔画、笔迹中途离带过长 | 保留原稿，并给出对应否决原因 |
| 诊断格式化或日志写入异常、日志未启动、缓冲等待超时 | 吞掉诊断异常并放弃本次输出，识别、修正与绘制线程继续正常运行 |
| history/document 预演或修正 Stroke 追加失败 | 回滚暂存尾项，不设置条件标记 |
| GPU restore 在提交前失败或可能部分写入 | 用旧 history 重放受影响 Tile；仍失败则请求权威刷新，CPU 状态保持旧值 |
| Undo/Redo 可见性重算失败 | 不推进 active 游标或 redo 栈，并恢复旧条件可见性 |
| 撤回修正后追加普通 Stroke | 条件标记先固化，原稿保持可见，旧修正图形不可再 Redo |

### 5. Good / Base / Bad Cases

- Good：四笔矩形被替换为同色、同透明度、同中位笔宽的预设矩形对象；圆、三角形、正六边形同理；Undo 一次恢复全部原稿，Redo 再次隐藏原稿并显示修正图形。
- Good：开启数据集输出后，日志文件里以 `format_version=7`（版本 7 另有 `motion_meta / motion_modeled / motion_input / motion_points`——末尾那笔的运动块与完整点列，画布 px——以及 `line_context`（判定上下文与书写语境）和 `line`（直线判定的全部特征与结果））用 `record=startup/pen_up_begin/lookback/stroke/stroke_points/attempt/geometry/fit/edge/stroke_fit/stroke_fit_points/model/selection/thresholds/outcome/pen_up_end` 记录；`lookback` 给出连接距离、各后缀的闭合迹象与实际评估的后缀；`model` 给出每个候选的质量构成、否决原因、缺口与尾巴及其限度、边弯折、规整动作和输出几何；`thresholds` 给出输入类别与当次参数；`pen_up_end` 给出接受的图形类型、完整评估次数与耗时。`stroke_fit_points.sampled_points_dip` 保留该候选实际送入识别器的弧长重采样点，拒绝样本仍保留真实 `median_width_px`/`median_width_dip`、DPI、视觉边界及 `primary_reject_reason`。 版本 6 另有：`geometry` 的 `hull_short_side_dip` 与 `hull_off_edge_ratio`；`selection` 按候选带 `device_mode`、`context_input_class`、`screen_short_side_dip`；`pen_up_end` 带 `proposal_id`、`queue_us`、`compute_us` 与本块行数 `lines`。绘制线程另写 `[ShapeRecognition] record …`（复制耗时、结束原因）与 `[ShapeRecognition] proposal_id=… outcome=…`（applied / scene_changed / content_changed / new_interaction / switch_changed / exiting / sources_not_tail / apply_failed / superseded，含等待与落地耗时），按提案编号与数据集关联。
- Good：粗糙单笔矩形在 2% 产生局部额外凸点时可由更大 epsilon 恢复四角证据；同样本按 1x/2x 缩放后结果一致。
- Base：候选不是可输出的图形或仍有活动输入时完全保持普通 Pen 流程；单笔闭合、乱序反向、允许的缺口与尾巴、压力变化和重复边仍按同一合同判断。
- Bad：把 `renderOnlyWhenLatest` 当作 `active=false`、只更新 document 或 history 一侧、跨过隐藏/异样式项拼候选、用 replacement width 冒充拒绝样本中位笔宽，或在 GPU restore 前提交 CPU 游标。
- Bad：以画布 px 写死容差、用压力点 width 判断样式变化、只运行固定 2% 简化、让尾巴参与拟合而撑大图形、把整笔都不在轮廓上的笔画当尾巴去掉，在绘制线程上同步识别，或在识别线程里读画布与运行态历史。

### 6. Tests Required

- 识别正例覆盖矩形（单笔、四笔、乱序反向、小角度摆正、保留倾斜、正方形吸附、不同半径的圆钝角）、正圆与椭圆（含倾斜）、三角形（含底边摆平）、正五边形与正六边形（含朝向摆正、一边一笔且各边长短不一的手绘五边形）及 1x/2x DPI 等价；七、八边形断言为不输出正多边形；三角形与四边形的每个子类各一例，核对识别出的子类、规整后的几何约束（等长、平行、直角）以及修正计划构造出的预设与约束；负例覆盖书写大小、缺口过大的 C/U、长尾巴、单笔绕圈、X、直线、不规则五边形。
- 闭合回归覆盖“差一点”（单笔收尾缺口、多笔每角小缺口、端点内勾外翘）与“多一点”（沿边重描、短尾巴且输出不被撑大、多笔每角出头）。回找覆盖远处旧图形不与新图形同组评估、与笔顺无关（最后两笔是对边的正方形与 4:1 矩形都纠正）、两个互不相接的图形不同组评估、斜放细长单笔椭圆进入完整评估、书写式小笔画不产生完整评估、每个闭合后缀各评估一次、组内混入无关笔画不纠正（含两端贴边、中段离边的笔画）、细长图形的接头不被截断、样式边界、一边一笔的八边形。参数分档覆盖设备模式 × 输入方式 × EDID 是否可信的每一档（含大屏不截断 480 DIP、无 EDID 不退回桌面档）、手指多笔与单笔同档。前置过滤覆盖一行手写在拟合前被否决、凸包低于门槛、贴合最好的模型只因太小时整组不纠正、角上出头的矩形不被误伤；矩形优先覆盖一条边斜十几度的手绘矩形仍为矩形。
- History 覆盖修正、Undo、原稿逐笔 Undo、Redo、Redo 分支丢弃、页面隔离、条件尾组 Tile 可见性及可见性操作失败回滚。
- 调度与识别线程合同：每笔依次作为末尾识别；内容戳接不上时隔断窗口（“A、B、撤回 B、C”不成组）；落地改写窗口后新笔与被代表的原稿一起识别；三个组与一笔普通笔画可一起再识别；延后落地取后来各笔的条件（来源全在窗口、内容戳连续）与落地后游标回到第一笔被恢复的笔；淘汰后游标前移不卡住；识别线程对每个任务交回终态、一次只接一个任务、取消后仍交回终态；暂停时不交回、恢复后交回且结果与同步识别相同、暂停中取消交回取消、暂停中停止及时汇合；停止汇合（并记录识别进行中停止的汇合耗时）；跨后缀仲裁可接收 30 个以上假设。直线判定用合成轨迹（点列 + 两类运动样本）覆盖钟形直线、出锋、太短、运动不完整、钩形与平台速度下的浅弧、折线、末端小钩、波浪、往复、书写语境与“点”、抬笔抖动、末段修正与同几何的连贯运动、大屏分档，以及端到端直线提案与格式 7 数据集往返回放。延后落地与多组再识别的历史语义：撤回先撤后来的笔、再撤纠正显露原稿；拉直线始终不再出现。再识别依赖的历史语义：撤回两次、重做两次旧纠正图形始终不出现。画面重建与落地需要真实绘制线程，列入实机确认。停留纠正：停留判定（1 s 触发、阈值内抖动、1 s 内缓慢漂移不触发、离开后重新武装、路径太短不触发、设备档阈值与夹取），停留模式直线（匀速直线与平台速度浅弧可拉直、折线与明显弧线不拉直）与形状门槛只放宽误差项；抬笔识别对三份基线日志与 10:50 直线日志回放逐条不变。运行时转换、抓点手感与震动体感列入实机确认。线形纠正的多笔部分：虚线（接受与点虚线、过长一节、折线、相连、乱序、平行、间隙过大/不均、超时、总长不足）、多笔直线（接续、重合续画、短笔免检、无可测笔、出锋笔、拐角、断开、平行错开、单笔折返、重描）、延伸（两端、重描不吞并、斜出）、拼接（四种配对、方向、偏离、折回、远离），以及任务级虚线提案、虚线续画延长、直线延伸、原始两笔合成与拼接重建；回放对照形状与单笔直线判定逐条不变。暂扣、到期、续画并入与立即落地的运行时行为列入实机确认。箭头：判定接受（一笔、两笔、描补、起点端、斜杆、头部尺寸跟随手绘）与否决（单翼、翼超绝对上限、翼超杆长 1/4、张角近平角、开口朝外、顶点远、沿杆描回、两翼悬殊、混入远处的笔、超过 4 笔），任务级组杆与锚点杆提案、颜色不同不成立、重建（箭尖换端、虚线相位不变、带变换的杆在画布空间重建、箭头不按直线重建）；锚点落地、撤回重做与保存重开列入实机确认。
- 诊断测试覆盖默认关闭/独立切换、accepted 与明确拒绝码、无候选/非 Pen/样式边界、formatter 的 DPI/视觉边界/中位宽与替换宽度区分、`format_version=6` 的回找/闭合/参数档/耗时字段、长点列分段后任何一行都低于日志单条上限，以及 writer 关闭失败。修正计划覆盖各图形的预设类型、样式与被替换的笔画。
- 日志落盘端到端用例（只在 `--shape-recognition-only` 入口运行，因为它会启动进程内唯一的日志服务）：在临时目录启动日志、开启 ShapeRecognition 通道，连续写入总量超过日志前台缓冲的数据集，停止后读回日志文件，断言各类记录条数完全吻合、没有 `[truncated]` 与 `dropped` 行。
- 调门槛用的日志回放：`InkeysHeadlessTests.exe --shape-recognition-replay <日志文件> [输出文件]` 读取产品日志里的数据集，按 `stroke_points` 重建每次抬笔收集到的笔画，连同 `selection`/`thresholds` 记录里的标尺、输入方式与（版本 6 的）设备模式和屏幕短边交给当前的 `BuildShapeCorrectionPlan`，输出同样格式的数据集（不含点列）。版本 5 没有设备模式，按桌面绘制处理，没有进入完整评估的抬笔沿用上一条已知值并标 `context=carried`；版本 6 的块缺少 `pen_up_end`、行数对不上或有候选缺少上下文时跳过并计数。版本 7 的块带运动块与 `line_context` 时另以 `[LineRecognitionReplay]` 与 `record=line` 行输出用当前规则重跑的直线判定（小整数字段先校验范围），汇总行带 `line_pen_ups`。回放只验证识别与分组，不还原真实历史、线程时序与落地。改识别规则前后各回放一次并对照，是确认“实测样例变好且其它结果不变”的依据；它不是自动化测试，不在任何测试入口里运行。
- 构建完整 `InkeysRepo.sln Debug|ARM64`，运行 `InkeysHeadlessTests.exe --no-window`；识别可用 `--shape-recognition-only` 独立无窗口验证；只有用户授权 GUI 验证时才运行 `Inkeys.exe --draw3-hidden-test`；linker map 只允许 OpenCV core/imgproc 对象进入 EXE，PE 导入和输出目录不得出现 OpenCV/FFmpeg DLL。

### 7. Wrong vs Correct

Wrong：`标记原稿 inactive -> 追加 Shape -> GPU 失败后再猜测恢复`；每层重复读取开关；或用 `abs(pointWidth-referenceWidth)` 切断候选、写死 `edgeBand=6px`、将水平包围框或固定简化结果直接当作分类器、用一组全局常量对待鼠标与大屏触摸。

Correct：`复制 history 预演条件可见性 -> 恢复 footprint union -> 成功后原子提交 metadata/history/raster state`；稳定样式不含压力 width，容差按输入类别与物理标尺解析且只转换一次，多尺度初值经去尾、质量分与模型竞争后才输出；诊断在 latch 消费后快照一次开关并关闭失败输出。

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

- Draw3 自己创建 D3D11.1 device/context（按 RenderAcceleration 快照：自动/硬件加速/兼容一 hardware-first/WARP-fallback，软件加速直接 WARP）、DXGI factory、swap chain 和 presenter，不注册 `Inkeys.UI.RenderPipeline` client，也不共享其 device epoch。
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
- 绘制线程只截取不可变单页快照（当前区间 + 可用时的上一区间、背景、视角）并消费回执；编码、写盘、按页读取与 L3 导入在 worker。保存回执以页修订、边界代次与页身份仲裁；确认完整记录、非加载目标、未降级且文件健康时才可卸载，实际释放持有驱逐许可。翻页保护当前页，离开白板时可卸载原当前页。
- 冷读回执携带页面及运行 generation，安装前核对 active workspace、待加载页、generation 和 pageGuid；成功才成对恢复内容/主题并切页。页身份/结构错误时保留原页，部分损坏时安装可显示内容并 Warn。
- 必须验证多页与主题空页 roundtrip、Clear 前后时机与拼接、过期回执、写失败与封闭、快速返回，以及至少 100 个非空页的正常卸载（`--draw3-whiteboard-storage-test`）。GUI/PPT/任务栏验收不由无窗口测试替代。

## 启动输入回退

完整 RTS → 基础 X/Y RTS → Win32Mouse，每档安全停止/排空后才进入下一档。Host按InputReady放行；RTS与窗口鼠标绘制互斥。鼠标owner线程启停、捕获和最终保存的合同见input-and-ink.md。迁移不新增性能采集或资源探针。

## 双画布底行与非全屏策略（2026-10-19）

- `Drawpad` 与 `DrawpadPresentation` 在 Desktop/PPT 的实际可见/输入区域始终排除目标屏幕最底 1 **物理像素**；不依赖任务栏方向、autoHide、UI 倍率或 DPI。由 Window Service owner 在线程内设置 window region，保留完整 HWND/client、Host/backbuffer、RTS 标尺和文档坐标；区域外笔迹不删除、不改写持久化。
- 两窗首次显示前设置公开的 `NonRudeHWND` 属性；调用者传入 WS_VISIBLE 也必须先撤掉，策略成功后才显示。`MarkFullscreenWindow(FALSE)` 只撤销显式标记，不能替代禁止 Shell 自动识别全屏的属性。
- Whiteboard 恢复两画布创建时的原 region/属性，继续由 Freeze/root 作为既有全屏锚点。（2026-12-03：Freeze 窗口已在第 3 步 S4d 删除，白板改为独立全屏窗口并只由它带 Shell 全屏标记，本句仅作历史记录，现行合同见 [whiteboard.md](whiteboard.md) 的“独立白板窗口与环境切换”。）退出、进入失败和窗口重建均恢复相应场景；selection 固定穿透、单 Host 与 owner 链不变。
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

- 白板背景窗口（Freeze，WARP）与画布不在同一窗口，平移中滞后属已知现象，由中期重构第 3 步合并视觉树解决。（2026-12-03：已解决，Freeze 窗口已删除，背景由 Draw3 背景栈同帧合成，见 [whiteboard.md](whiteboard.md) 的“白板背景栈与同帧合成”。）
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
- **视口驻留**：驻留范围 = 整数视口按四向独立余量扩展（默认左右各 1/4 视口宽、上下各 1/4 视口高，`RasterResidencyMargins`，设备像素；白板虚拟边界处只裁余量，见下文“画布缓存预算、档位与逐步回收”）。计划与执行两端都过滤：预测预建、停下后补建、旧维护队列不在范围外建节点；满池替换先取范围外非 pin 节点，再由远到近（与诊断开关无关）。静止后在可见 L2 恢复与可见合成树补建完成之后分批淘汰：范围外合成节点、旧栅格代次节点、范围外热前像小块（同步扣减 `UndoCachePlanner` 条目槽数与 `usedSlotCount_`，空条目保留元数据、仍占 FIFO）。每批后有输入就让出，新运动中止。
- **纹理页释放与活槽迁移**：两池页号稳定，释放后留空洞，增长优先复用空洞，所有遍历跳过空洞。静止维护先释放全空页，再逐槽迁移：选活槽最少且其他页空位足够的源页（跳过含 pin、未提交票据或旧栅格节点的页），解绑后在同一 immediate context 复制（合成池 Add 与 Retain，热前像池 BGRA8），以 `std::swap` 一步更新唯一持久引用并归还源槽。全程不新分配纹理、不等待 GPU；设备丢失走整池重置。合成节点构建失败或抛异常时，作用域守卫归还槽位与子节点 pin，成功后才可命中。改档缩容另走待回收页的逐步回收，见下文“画布缓存预算、档位与逐步回收”。
- **可见块恢复保底**：`SelectVisibleRecoveryGuarantee` 在可见区有缺块时返回 `Rest`（静止或未平移）、`Still`（本帧整数视口未变）或 `Starved`（运动中约 100 ms 未补可见块），保底的第一块越过零块预算与待处理输入；EWMA 公式与预算不变。
- **运动中可见补块不建节点**（C2 最终审查发现 2）：`ConfigureVisibleRecovery` 在渐进翻页或 `VisibleRecoveryMoving`（阶段为 `Moving`、本帧导航提交了整数位移、或导航手势仍在进行）时让可见缺块走 `RestoreComposition` 的有序分支：按历史顺序贴仍有效的驻留区间，空档池化逐项回放，不新建也不淘汰持久节点。持久节点只由预测预建（每帧 4 个、≤ 1/4 池）和停稳补建产生；静止时的可见补块仍走合成分支。逐项回放与合成树的量化位置不同（就绪自检容差每通道 2），同一手势内离开又回到的未预建区会再次回放。
- **移动模式切换**：同一白板内切换选择模式不停止平移（惯性滑完；按住的平移触点保持到松手）；新模式下合法绘制 Down（笔或触摸书写）仍立即停止并压制旧平移触点到终态；离开白板工作区、翻页、Clear 仍立即停止。触控板原生惯性离开移动模式时仍取消。
- **缩放就绪**：`L2WorldViewport` 与热前像换算对非 1 比例拒绝；驻留与余量按设备像素；热前像按 `rasterKey`（含比例）隔离。

### 诊断

`CanvasPan` 通道：`history-op`（`op`、`class=hot|mixed|cold|offscreen|focus_layer`、`moving`、各类写域数、`cpu-ms`、`hot-remaining`、`rearmed`）、`history-op-failed`、`pan-summary` 中的 `history-*` 计数、`cache-residency`（两池持有页数与字节、节点、热条目与小块、范围外数量）、`cache-compaction`（淘汰条目与槽、迁移槽、释放页、前后字节、总耗时与单步最大耗时）、`render` 的 `recovery-guarantee`、`navigation-mode-change keep=1`、`navigation-stop reason=leave-workspace`。“关闭时零开销”仅指 `CanvasPan` 通道的附加探针（GPU 查询、逐帧计时、扫描与格式化）；翻页计时、同 lane 保留计数等既有诊断与测试钩子的少量检查不在此列。

### 已知边界

- 墨迹着色器以 `fwidth(d)` 求抗锯齿宽度，整数平移不逐字节等价（视口原点奇偶不同，笔帽处可差 20 级以上）；跨视口像素对照每通道允许差 1。
- 重页上“视口 + 1/4 余量”的合成节点需求可超过 512 槽，此时池保持满，只按预算尽力保留；预算由档位决定（默认中档 192 MiB），见下文“画布缓存预算、档位与逐步回收”。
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
- `Draw3.CanvasFrameView.h`：`CanvasBackground{None, Stack}`（`ExternalFreeze` 已于 2026-12-03 随 Freeze 窗口删除；`Draw3Pattern` 后备归属已于 2026-12-04 删除）、`CanvasFrameTraits`、`ResolveCanvasFrameTraits(workspace, hasBackgroundStack)`、`CanvasSelectionUsesAuxiliaryOutput`、`CanvasSelectionIsPassThrough`、`CanvasContentIdentity`。
- `Run()` 内 `resolveCanvasFrameView()`、`publishCanvasView()`；观察者 `DrawingControllerRuntimeObserver::canvasViewChanged`；`HostRuntimeSnapshot::activeCanvas`／`canvasViewRevision`；诊断行 `[Draw3Diag][canvas-view]`。

### 3. Contracts

- **叠加物只指三类**：激光笔尖、绘制光标（含橡皮精灵）、画布调试标记。`FrameOverlaySet` 的顺序就是绘制顺序（笔尖 → 各光标 → 调试标记），平移叠加物范围也按此顺序登记。激光主体、粒子、点击光波、清屏碎裂、调试板与墨迹交错，属于画布合成内容，不入列；“笔尖可独立呈现”不改变激光主体的可见性与清除语义。
- 叠加物只写 backbuffer（第三步可改为独立表面），从不写 L0/L1/L2、热前像、页面历史或概览。收敛循环只处理 `joinsConvergence` 为真的项；常驻调试标记在帧脏区非空时直接并入。
- 激光笔尖与调试标记总会登记一个占位项（可为空范围）；`FrameOverlaySummary` 只统计范围非空的项。现有 DComp/Win7Dwm/ULW 后端只记录摘要，提交行为与不传 `overlays` 时完全相同。
- **渲染路径**：帧合成、呈现、平移规划、概览和选择态输出读取 `resolveCanvasFrameView()` 的 `CanvasFrameTraits`，页、设备画布与视口来自活动目标的 `CanvasView`。历史、命令和维护路径需要访问活动文档时用 `DrawingEnvironments`，纹理相位与形状屏幕原点读取已绑定视图和 `ViewTransform`。栅格身份仍由 `currentRasterKey()` 提供。
- **内容身份不含 HWND／显示器**：`CanvasContentIdentity = {workspace, workspaceGuid, pageGuid, deviceKey, pageIndex, canvasAvailable}`。`publishCanvasView()` 在三个时点（平移帧、命令处理后 idle 判定前、帧尾合成前）**采样**（原先同时点的白板视口发布已随 Freeze 窗口删除），采样到的身份与上次发布不同才递增修订并回调观察者：首次发布修订为 1，回绕时跳过 0。工作区切换、普通翻页、白板冷页完成后的内部 SetPage 都会经过这些采样点；同一批命令里被后续命令覆盖的中间身份可能被合并，PPT 重建若保留工作区 GUID、页 GUID 与页序号则修订不变，PPT 占位画布同样带身份。视口平移不改变身份。形状 UI 快照沿用已有的 `ShapeUiIdentity`（工作区、页 ID、页序号），同样不含 HWND；其 `documentGeneration` 是编辑场景代次（Clear/Undo/Redo 也会推进），不能与 `canvasViewRevision` 对齐。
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
| 白板页／桌面与 PPT | 白板页 `background == Stack`；桌面与 PPT 为 `None`，没有背景像素（原“Freeze 归属发布视口样本”一行已随 Freeze 窗口删除） |

### 5. Good / Base / Bad Cases

- Good：新增“画在最上层、每帧可能移动”的内容时加一个 `FrameOverlayKind`，在 `DrawFrameOverlays` 中按顺序绘制，并同步平移登记与摘要。
- Base：只改光标外观，不碰列表结构。
- Bad：把激光主体或粒子塞进叠加物列表；在渲染路径重新写 `activeWorkspace == Whiteboard`；用 HWND 或显示器作为内容身份。

### 6. Tests Required

- headless：`draw3_dirty_region_tests.cpp` 的 `CheckFrameOverlaySet`；`draw3_bridge_tests.cpp` 的 `TestCanvasFrameTraits`（全部工作区 × 有无背景栈 × 选择态／辅助输出组合与原表达式逐一等价）。
- 产品自检：`--draw3-pan-scroll-test`（经 `DrawFrameOverlays` 画光标后 backbuffer 变化、L2 逐像素不变）、`--draw3-pan-scroll-swapchain-test`、`--draw3-hidden-test`（DComp 呈现摘要、白板切换后 `activeCanvas` 一致）及 C2 缓存／平移系列。

### 7. Wrong vs Correct

- Wrong：在 `composeFrame` 末尾再追加一段 `DrawTransientDrawingCursor`。Correct：登记到 `FrameOverlaySet`，由 `DrawFrameOverlays` 绘制。
- Wrong：在帧开头缓存一份视图供整帧使用。Correct：在每个使用点调用 `resolveCanvasFrameView()`，保持原有求值时机。
- 诊断对齐：`[Draw3Diag][present]` 事件行带 `canvasView=<修订>`，与 `[Draw3Diag][canvas-view] revision=` 对应；事件分类沿用 success/recovery/failure，设备丢失与上屏确认见各自的既有日志。

## Scenario: Draw3 环境宿主、目标事务与卸载

### 1. Scope / Trigger

维护桌面、PPT、白板的文档归属、视图绑定、换目标输入与呈现握手，或调整环境切换与冷页卸载时适用。Draw3 绘制线程独占共享设备即时上下文。桌面和 PPT 共用透明目标，白板未注册独立目标时沿用桌面目标。

### 2. Signatures

- `DrawingController::environments_` 是 `DrawingEnvironments`，含 desktop、whiteboard、presentation、活动 workspace 与活动页状态。`Run()` 通过同名引用使用成员，进入和退出负责重置本次会话。白板槽和 `PagedInkStore` 首次进入时建立，实际装入白板崩溃恢复包是提前创建的例外，离开后 worker 保留到 Host 退出。
- `RefreshCanvasBinding(dpiScale)` 调用 `UpdateCanvasViewBinding(PresentationTarget&, DrawingEnvironments&, EnvironmentTarget, origin, width, height, dpiScale)`。切页、恢复、平移、调整尺寸、DPI 和换窗以这一写入点更新内容引用、窗口、裁剪和 `ViewTransform`。身份、视口、目标、原点、尺寸或 DPI 改变时推进绑定修订。
- `RegisterEnvironmentTarget`、`UnregisterEnvironmentTarget` 使用 `EnvironmentTarget {workspace, primary, auxiliary, kind, generation}`。Host 的 `EnvironmentTargetTable` 保留活动目标和每个可登记环境的最后代次。桌面和白板可登记，PPT 解析到桌面。禁止替换、注销活动目标或复活旧代次。
- `BeginEnvironmentSwitch(EnvironmentSwitchRequest)`、`QueryEnvironmentSwitch()`、`ReplyEnvironmentSwitch(expected, succeeded)` 以事务 ID、阶段序号和帧身份握手。`TransparentPresentationController` 的每目标会话持有交换链、DComp 树、ULW 资源、失效与等待状态。切换中同时持有 active 和 retiring。renderer 与内容 GPU 池仍只有一套。

### 3. Contracts

- **内容／视图／目标**：`CanvasContentRef` 引用环境内的文档、页和设备画布，通过 `CanvasContentIdentity` 标识。每个 `PresentationTarget` 的 `canvasViews` 本期只有一个 `CanvasView`，带视口、裁剪、透明度、Z 序与修订。`resolveCanvasFrameView()` 读取绑定。Down 经 `HitCanvasView`、`TargetPointToContent` 锁存视口，随同该接触结算。页视口随页保存和冷读。
- **T0 / T1**：关旧准入，正常抬笔结算已有墨迹，再保存旧场景完整记录。在 T5b 前保留可回滚的 CPU 场景。产品侧的窗口快照随事务带入，回滚 C 送回。
- **T2**：请求输入 owner 证明旧生产者已排空并停止，随后迁移窗口、启动新生产者，准入保持关闭。在隐藏候选窗上建立呈现会话、重绑 renderer、装入目标场景并提交完整准备帧。旧会话保留最后一帧。
- **T3 / T4**：收到窗口已显示回执后请求新的完整帧。以事务、实际输出 HWND 和主／辅助输出及其修订、目标代次、场景、PPT ready 身份、视口／页／内容修订、设备代次核对证据。PPT 更新或显示变化可使回执作废并重新准备或确认。
- **T5a / T5b**：等待产品窗口准备回执，再校验当下场景并开放新准入，退休旧会话、释放 GPU 资源、尝试卸载已确认的页。发起后仍可能被场景变化作废的 T5a 回执须重新核验。共用 HWND 的换槽使用既有场景命令和帧就绪链路。
- **输入 owner**：Host 将启停请求放进输入所有者线程的邮箱，`ServiceInputOwnerRequests` 在该线程消费，按事务 ID 和阶段序号返回回执。RTS 和 COM 在原所有者线程启停。窗口 owner 处理指针生产者排空和目标迁移，`RetargetExternal` 保留已有命令队列。触控板导航随输入停启，主／辅助 HWND 用于 Host 消息过滤与样式回调，辅助 HWND 仅呈现。
- **GPU 计量**：尺寸纹理在 T2 解绑并按新目标重建，换槽也可能先丢弃旧热前像或合成池。T5b 显式清理两池、概览和旧呈现会话，保留设备、即时上下文及设备级资源。计量取 T2 准备前载荷与 T5b 后实际水位，事务开始和结束各取显存样本。资源计量包含旧呈现表面载荷、`SizeDependentBytes()`、两池页数、字节及命中／缺失计数和 `PageOverviewBytes()`。显存取 `QueryVideoMemoryUsageMiB()` 的适配器进程用量。DComp 待退休与应用已释放字节分别计量，旧会话待退休时延后清理。
- **CPU 卸载**：三环境用 `EvaluateUnload`，翻页保护当前页，离开时尝试卸载原环境。卸载前提交 Full 与恢复开关无关。Full 确认修订匹配、文件健康且非降级后再取 `ScopedPagedInkEviction` 许可，释放内容与运行历史，保留页身份及视口。保留原因按当前页、持久化关闭、加载中、写入失败或文件失效、当前修订未确认的顺序判定。许可尚未取得时也计为未确认。恢复后的当前区间可逐笔撤回，最近 Clear 前的内容由白板和 PPT 的上一区间加载或桌面的 Clear 留档恢复。桌面使用 `desktop-live` 暂存，关闭恢复时完整记录仍用于本次运行内返场，启动不扫描恢复。文件与登记规则见 [uink-storage.md](uink-storage.md)。

### 4. Validation & Error Matrix

| 条件 | 结果 |
|---|---|
| T2 新生产者启动、呈现器或隐藏帧准备失败 | 回滚 A，拆候选，反向迁移输入，恢复旧页和旧目标完整帧，再开放旧准入 |
| T3／T4 候选呈现失败或无完整帧证据超预算 | 回滚 B，先隐藏候选，再走 A |
| T5a 窗口准备失败，或曾发出 T5a 后再次需要回滚 | 回滚 C，先恢复 T0 窗口快照，再走 A |
| 旧输入停产无法证实，或回滚无法恢复旧目标 | 安全失败，进入 Host 失败清理 |
| DComp／HWND flip／Win7 Aero | 可见、非最小化、显示后的完整帧 `S_OK` 与 `DwmFlush` 成功。当前 S2 生产会话为透明目标，HWND flip 是确认判定支持的类型 |
| Win7 Basic | 完整帧 `S_OK`、可见、非最小化，无 DWM flush。`DXGI_STATUS_OCCLUDED` 不计整帧证据 |
| ULW（含选择态辅助输出） | 实际完整的 `UpdateLayeredWindowIndirect` 成功且实际输出 HWND 可见 |

确认超时按帧、可见性、DWM flush 分类，缺证据类的无进展预算为 15 s，250 ms 起指数退避至 2 s。当前身份第一次取得某项证据才算进展。DWM flush 异步执行，绘制线程读取与阶段序号匹配的结果。证据齐全为 `Confirmed`，呈现失败或缺整帧证据超时为 `Failed`，已有整帧证据但其余证据超时为 `Unconfirmed`，允许继续提交。事件字段见 [errors-logging-and-resources.md](errors-logging-and-resources.md)。

### 5. Good / Base / Bad Cases

- 换目标后旧页仍有待写时保留内存，确认回执到达后再卸载。PPT A → B → A 优先处理最新页身份，旧读回执只能结算自身。
- 普通桌面／PPT 换槽沿用桌面呈现会话。PPT 同 lane 纯换页且目标页已驻留时可复用身份和栅格版本仍匹配的合成条目。冷回翻重建栅格，经 C2 概览与逐块补清。
- 隐藏窗口的准备帧和重复的同身份 `S_OK` 均不足以证明新目标已上屏。

### 6. Tests Required

`InkeysHeadlessTests --no-window` 覆盖视图绑定、事务状态机、逐页卸载、PPT 单页冷读与诊断格式。`--draw3-environment-retarget-test` 覆盖 DComp／ULW 双窗口交接、回滚和释放计量。Win7 RTS、Win7Dwm、真实窗体与 DComp 退休时序另行实测。

### 7. Wrong vs Correct

保存排队表示已有写入意图。页替换须等待 Full 确认且匹配当前修订，再在 `ScopedPagedInkEviction` 生命周期内换成冷壳。按回执关联窗口日志时使用 `tx` 和实际场景身份。

## Scenario: 分层合成

### 1. Scope / Trigger

桌面画布上的形状编辑、控件和光标共用呈现目标。目标切换、手动合成和 DComp 上层提交都要维护同一个命中边界。

### 2. Signatures

- `PresentationTarget::{canvasViews, upperLayers, inputRouter}` 保存画布绑定、按 Z 序排列的层表与该目标的输入提供者。
- `LayerTable::Submit(apply, commit, hidden)` 管理候选与已提交块表。`TargetInputRouter::RouteDown` 查询已提交版本。
- `PrepareLayerWork(deadlineMs, canvasReserveMs, canvasFrame)` 在提交前准备候选。提交返回后，`PrepareOverdueLayerWork()` 可以准备下一轮的候选。期限、预算与耗时均以毫秒计。
- `InkRenderer::DrawD2DToSurface` 向回调提供 Draw3 的 D2D 设备上下文及设备代次。几何工厂从绘制上下文取得，详见 ui3-layers.md「几何工厂来源」。

### 3. Contracts

- `Layers::DisplayOrder(whiteboard)` 统一决定 DComp 容器挂接与手动脏区重放顺序。白板从下向上为画布、ShapeEditor、Cursor、Controls，其他目标为画布、ShapeEditor、Controls、Cursor。`Layers::order` 与 `LayerKind` 数值对齐，按层取纹理、准备批次和发布修订时保持原槽位。DComp 空树根直接承载交换链；有上层块时画布成为子 visual，块的内容与位置可分别更新。单独移动光标可以只改偏移。
- Draw3 在绘制线程创建单线程 D2D 工厂。重建 D2D 时更换代次，外部上下文绘制结束时解除目标绑定、恢复 D3D 状态。跨代次的设备位图需要重新绑定。
- 画布先解析墨迹并完成已启用的背景 under pass，再绘制清屏碎裂与激光。手动模式的这些输出写入 cleanCanvas。上层在最终输出合成，不进入墨迹历史、页面概览和画布快照。
- 在手动后端，桌面首个可见块要求建立完整底图；选择态释放底图，普通隐藏保留 3 秒宽限期。提交前从底图恢复受损区域，按 Z 序混合相交块。手动输出按块计算损伤。新旧块均可见、位置和尺寸、容量及像素对齐方式不变、两帧均未显示容量框，且本次局部重画（`partial` 且 `damage` 非空）有完整的备用纹理历史时，只加入平移到输出坐标的块内损伤。新建纹理、整块重画、未受理光栅补画、拒收重试、重建及调试框开关或末帧重涂等情况仍取新旧可见外框；块内损伤全部落在输出区外（块部分越出客户区）时也取外框，否则损伤为空、候选无法进入提交。ULW 有层变化时把本轮与未提交损伤合为一个外接矩形，一次提交成功后才发布命中。
- DComp 只有画布交换链尝试创建 waitable。已准备的上层批次在本轮画布 Present1 成功返回后直接 Commit，早于交接的 DwmFlush；仅上层提交直接走 SubmitLayers。Win7Dwm 使用 SEQUENTIAL 链。DComp 的 FramePhaseAdjustMs 读取 IDCompositionDevice::GetFrameStatistics，Win7Dwm 读取 DwmGetCompositionTimingInfo。Win7 Basic 使用帧节拍。
- 帧循环合并待处理的层期限。编辑层读取 UI 的 30／60 Hz 设置，光标在画布提交时跟随最新接触位置。空闲悬停在最终帧成功后撤销层期限，待输入通过 WaitDequeue 唤醒；开启画布性能 HUD 或有底图回收期限时，仍保留对应的独立等待。
- 帧尾取活动层的最早期限。30 fps 画布与 60 Hz 编辑动画同时活动时，中间的编辑帧单独提交，画布保留原截止。会话与内容修订唤醒编辑层，只有连续动画受层频率限制。休眠帧和纹理容量框的几何见 ui3-render-diagnostics.md「Draw3 层调试框」。
- 光标与形状编辑按 `WholeBatch` 准入。按本批实际待画块的耗时 EMA 求和，剩余时间须覆盖该和与画布预留才能开始。预留来自画布合成与提交的 EMA，已完成的底图合成从预留中扣除，仍须留足输出提交时间。随画布提交的光标取最新位置，其光栅开销计入画布。白板控件有推进需求时直接准入，由 `beginControlsBatch` 推进动画、确定包络并分配容量。DComp 画布轮次在墨迹呈现和同步后单独提交控件（需要整树重建时不拆分，随画布整批受理），手动合成轮次把控件与画布一起提交；块划分与命中受理见 [whiteboard.md](whiteboard.md)“白板控件层、D10 布局与外观”。
- 块容量（`LayerTile::capacity`）由 UI3 `ResolveSurfaceCapacity`（`UI3.SurfaceCapacity.cppm`）按块的 `capacityPolicy` 决定，宽高两轴独立：`Fit` 贴合内容（箭头、笔图标、激光尖、调试标记）；`Dynamic` 层休眠或本帧为末帧时精确贴合，活动中内容突破时按 1.25 倍扩并取到 16 px，某轴小于容量一半且余量尺寸更小时收到同样的余量（形状编辑、橡皮精灵、随笔宽变化的圆点／荧光笔矩形光标、白板翻页）；`Viewport` 动画中按 `capacityReserve` 只扩、非动画时贴合（白板主栏）。规则须幂等（预绘与提交在同一帧各解析一次，结果必须相同，否则预绘纹理与提交容量不一致）。不按 2 的幂取整；扩容余量截断到设备特性级别的最大纹理边长。末帧的收缩随末帧一起提交。
- 预备批次每块双缓冲：DComp 的 `ApplyLayer` 在 Commit 前换挂 surface，被换下的旧 surface 先暂存为 `retired`，提交受理后才转为 `spare`，未受理时放弃暂存（拒收后整树重建）。下一轮候选在 spare 容量相同时复用并按光栅历史清除重画，否则新建；容量变化后旧 spare 立即释放；取消的候选从未上屏，还回空的 spare 槽。手动合成同理：`manualSpares` 只在受理后接收被换下的旧纹理，未受理时本轮新画的候选还回备用。层诊断计数 `surfacesCreated`／`surfacesReused`／`scratchCreated`。
- 末帧标记（`LayerDebugFrames::finalFrame`）只在调试框开启时参与“块是否变化”。关闭调试框时末帧无像素变化，不提交：呈现器的 `UpdateLayerSleepFrames` 在更新末帧标记后立即解析容量（末帧收缩本身是变化）并 `SettleUnchanged`，把没有块变化的层按受理后的同一规则推进为休眠；`LayerTable::Submit` 的 `!any` 与受理后未变化的层同样推进。主循环（含画布限帧期间的上层循环）都只在 `HasChanges` 时提交，所以推进不能依赖 Submit。
- 对齐临时纹理（DComp 图集偏移为奇数时激光尖与带框调试标记的偶数原点绘制）由 presenter 按设备复用，只用左上 `request` 区域并按该盒拷入；光标层清空或设备重置时释放。
- 不可变提供者使用 `SnapshotTiles`，每个调度单位为一个待画块。一次批次固定版本 V 的绘制输入与命中快照，新状态只覆盖排队中的下一版。V 整批受理后才一起发布像素和命中，然后从最新状态开始。失去设备、目标或窗口代次、隐藏、Resize 布局重建及提供者注销时，丢弃失效候选。本阶段由 headless 提供者驱动该模式，白板控件不使用它。
- 上层连续顺延严格超过 50 ms 时，本轮提交结束后、进入等待之前执行该层一个单位。光栅完成不发布，下轮整批提交受理后再切换。不可中断单位占用的时间可能推迟下一轮开始；最长推迟目标为 100 ms。
- 手动混合帧先更新 cleanCanvas，再准备上层候选，沿用已提交纹理补齐顺延层。按当轮相位截止安排一次可打断的提交；Win7 Basic 按普通帧节拍。有画布与待更新层的 ULW 轮次将挂起读回损伤一并合成，一次物理提交后发布受理层的命中。编辑层在本轮墨迹呈现后不再追加一次提交。
- 提供者从最高层向下查询成功提交的布局。认领接触后沿 Down 的票据交付 Move 和终态，墨迹准入只处理 Canvas 路由。路由跟踪用 tx、env、page、viewportRevision、generation 关联环境日志，contactGeneration 表示触点记录的代次。
- 画布调试打开时，layers 汇总记录已提交块的创建、扩容与释放、cleanCanvas 生命周期、实际 Present1 和上层 Commit 调用，以及块光栅、整批工作耗时分档与最长顺延时间。输入到首个有墨迹提交的延迟沿用 RuntimeMetrics 的落笔样本。

### 4. Validation & Error Matrix

| 条件 | 可观察结果 |
| --- | --- |
| DComp 候选提交失败 | 保留上次提交的命中；重试重建批次，连续失败进入恢复 |
| 手动输出提交失败 | 保留已提交纹理与命中，保留待修复的脏区 |
| 上层隐藏或目标已退休 | 命中查询跳过不可见版本，失效的设备资源须重建 |
| 单独上层提交 | 页面就绪、内容版本和整帧交接回执保持原值 |

### 5. Good / Base / Bad Cases

编辑块重画失败时，墨迹仍可用上次成功的编辑像素呈现。候选块已经画完只说明绘制成功，发布命中还须取得该批次的提交结果。

### 6. Tests Required

- Headless 的 LayerBatchPublishesOnlyOnAcceptance、ManualLayerDamageAndPublication、ManualCleanCanvasLifetime、LayerDiagnosticsTrackAcceptedTiles 与 RoutedShortTapAndDrag 分别验证版本发布、手动损伤、底图回收、生命周期计量与路由锁存。
- `RunDraw3CompositionClockTests` 注入慢块与时钟，检查预留、50 ms 严格边界、下一轮发布、快照最新者胜及作废。
- 产品自检 `--draw3-layers-test` 验证 DComp visual 顺序、手动像素、上层拒收重试及独立回执，并对 ULW 混合帧检查提交数与实际窗口更新调用数都只增加一次。真实 Win7 Aero 后端另行验证。

### 7. Wrong vs Correct

不能从画布 Present1 成功推断编辑的候选命中已经生效。形状编辑宿主通过 SyncCommitted 读取层自己的 committedRevision 后才发布布局。

## Scenario: 画布缓存预算、档位与逐步回收（2026-12-04 第3步 S6）

来源：任务 `12-02-step3-s6-cache-budget`（实测数据见其 `research/cache-measurements.md`）。“存储”页见 [settings-storage.md](settings-storage.md)，配置项见 [configuration-i18n-and-assets.md](configuration-i18n-and-assets.md)“画布缓存配置合同”。

### 1. Scope / Trigger

改动热前像池或合成缓存池的预算数值、档位解析与 `Auto` 判定、预算发布与生效、缩容回收、`Residency()` 计量、`[Draw3Diag][cache-budget]` 诊断，或驻留范围（预取、驻留判断、驱逐）时。

### 2. Signatures

- `Other.Config.cppm`（`Inkeys`）：`CanvasCacheTier { Auto=0, Low=1, Medium=2, High=3, Custom=4 }`；`CanvasCacheCustomLimits::{UndoMinMB, UndoMaxMB, CompositionMinMB, CompositionMaxMB}`；`CanvasCacheCustomValues{undoMB, compositionMB}`；`CanvasCacheDeviceInfo{optional physicalBytes, adapterBytes, primaryPixels; bool warp, win7}`；`CanvasCacheBudget{undoBytes, undoMaxEntries, compositionBytes}`；`constexpr ResolveCanvasCacheBudget(tier, custom, info) noexcept`。
- 桥与宿主：`Bridge::CacheBudget{undoBytes, undoMaxEntries, compositionBytes}`（默认值 = 中档）、`Bridge::AppliedCacheBudget{budget, generation}`、`ProductState::cacheBudget`、`StateBridge::PublishCacheBudget(budget) -> bool`；`HostStartOptions::startupCacheBudget(IDXGIAdapter*, bool warp, bool win7)`、`Host::PublishCacheBudget(budget)`、`Host::CurrentCacheBudget()`；产品入口 `Draw3.Product.h` 的 `ApplyProductCacheBudget()`。
- 控制器：`DrawingController::SetCacheBudget(Bridge::CacheBudget)`（合并入口）；`SetUndoCachePolicy`／`SetCompositionCachePolicy` 仍在，各自推进一次代次，产品不调用；观察者 `cacheBudgetApplied(void*, Bridge::AppliedCacheBudget)`。
- 缓存：`InkHistoryGpuCache::{SetUndoPolicy, SetCompositionPolicy, NeedsBudgetReclaim, ReclaimOneBudgetSlot, Residency}`；`InkHistoryGpuResidency::{undoTargetBytes, compositionTargetBytes, undoRetiringBytes, compositionRetiringBytes, undoBytes, compositionBytes}`；`CacheBudgetDiagnostics::{Applied, Pending, AfterStep}`（控制器与基准共用）；`Draw3.CacheRetirement.h` 的 `CacheRetirement::{MarkPages, PrepareFreeSlots, Advance}`（两池与 headless 共用）。
- 驻留：`ComputeRasterCacheBounds(viewport, width, height, margins = nullopt)`、`RasterCacheBounds{viewport, residency, ContainsTile(tile, tileSize)}`、`RasterResidencyMargins`。

### 3. Contracts

**档位与数值**：下表与 `Auto` 规则是 2026-12-04 依据单台设备（Windows 11 ARM64，Adreno X1-85 共享显存）实测的推荐值，用户尚未确认。调整时只改 `ResolveCanvasCacheBudget` 与 `CanvasCacheCustomLimits`，同步本节、headless 期望与基准。

| 档位 | 热前像（字节／条数） | 合成缓存 |
| --- | --- | --- |
| Low | 32 MiB／10 条 | 96 MiB |
| Medium（`default` 分支；与 `Bridge::CacheBudget`、`UndoCachePolicy`、`CompositionCachePolicy` 的默认值相同） | 64 MiB／20 条 | 192 MiB |
| High | 128 MiB／40 条 | 384 MiB |
| Custom | 用户 MiB 钳到 [8, 512]；条数 = `clamp((MiB × 20 + 32) / 64, 4, 128)`（四舍五入，与三档同比例） | 用户 MiB 钳到 [24, 1024] |

- `Auto`：只有在非 Win7、非 WARP 且物理内存、适配器内存、主显示器像素三项都取得时才判定。物理内存 < 3.5 GiB 或适配器内存 < 800 MiB → Low（适配器内存含共享系统内存，核显一般不会因显存一项落到 Low）；物理内存 ≥ 16 GiB 且适配器内存 ≥ 4 GiB 且主显示器像素 ≥ 3840×2160 的九成 → High；其余 Medium。任一项缺失、Win7 或 WARP → Medium。
- 设备信息来源：物理内存为 `GlobalMemoryStatusEx` 的 `ullTotalPhys`；适配器内存为 Host 实际适配器 `DXGI_ADAPTER_DESC` 的 `DedicatedVideoMemory + SharedSystemMemory`；主显示器像素来自 `EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS)`；Win7 指系统版本 ≤ 6.1。
- 采集时机与线程：`StartProduct` 填入 `startupCacheBudget` 回调；Host 在启动调用线程上、图形设备就绪之后、输入初始化之前调用它一次（此时 GPU owner 正在等待，适配器有效），返回值由 Host 发布为首代预算。物理内存、适配器内存、像素数在进程内只采集一次（`std::call_once`），`warp` 在每次 Host 启动时按本次实际驱动更新。之后改档沿用缓存的设备信息，不重新查询。
- `ResolveCanvasCacheBudget` 是 constexpr 纯函数，不读配置、不查设备；产品侧由 `Draw3.Product.cpp` 的 `ConfiguredCacheBudget()` 读取三项配置与缓存的设备信息后调用。

**发布与生效**

- 两池预算只作为一个 `Bridge::CacheBudget` 发布。`StateBridge::PublishCacheBudget` 在桥锁内比较，值相同返回 false 且不推进修订，不同则推进一次修订；`PublishState`（工具快照）保留已发布的 `cacheBudget`，不得覆盖。`Host::PublishCacheBudget` 只在发布成功时唤醒绘制线程。
- Host 消费桥快照时调用 `DrawingController::SetCacheBudget`：在 `historyCachePolicyMutex_` 内同时写两池策略并推进一次 `historyCachePolicyGeneration_`，值相同不推进。新建 Controller 时 Host 用当前桥快照补齐初值。不得用两个单池 setter 发布两池（中间帧可能应用混合档位）。
- 绘制线程在帧开始比较代次；变化时在同一帧对两池调用 `SetUndoPolicy`、`SetCompositionPolicy`，再 `CacheBudgetDiagnostics::Applied`，并经 `cacheBudgetApplied` 回执 `{budget, generation}`。`Run` 初始化缓存成功后也回执一次。`Host::CurrentCacheBudget()` 读回最后一次回执；Host 未运行时返回空值（`generation == 0`）。
- 产品接线：启动经 `startupCacheBudget`；设置“存储”页写回三项配置后调用 `ApplyProductCacheBudget()`（持 `productMutex`；产品停止中或 Host 未运行时不发布），再排队写盘。改档无需重启。

**预算生效与物理回收分开**

- 生效：`SetUndoPolicy`／`SetCompositionPolicy` 只更新规划器目标（`SetTarget`）并重新标记待回收页，不同步淘汰、不分配替换纹理、不复制槽。新目标立即约束新分配：持有超过目标时，新的热前像采集与合成节点分配不成功，已有条目照常命中；归还借用（unpin）不触发整池同步裁剪。分配器经 `PrepareFreeSlots` 把待回收页的空槽排除在可分配范围之外，这些空槽只用于判断整页能否释放。
- 选页规则（`MarkPages`）：槽容量由字节预算按每槽字节数换算（热前像在 `maxEntries == 0` 时为 0）；按物理页索引递增遍历，页的已分配槽数能放进剩余容量就保留并扣减，否则标记待回收。每次改档都按最新目标重新标记：扩容使原待回收页不再标记，即取消未完成的回收；回收中再次缩容按新目标继续。
- `NeedsBudgetReclaim()` 为真的条件：热前像条目数超过 `maxEntries`、任一池有待回收页、或合成预建节点超过合成槽容量的 1/`kCompositionPrebuildSlotDivisor`（4）。`ReclaimOneBudgetSlot()` 每次只做一个物理动作，依次检查：
  1. 热前像条目数超额：释放最久未用条目的一个槽，条目槽清空后移除条目。
  2. 热前像待回收页：保留页有空槽时，把待回收页上最近使用条目的一个槽迁移过去；没有空槽时，淘汰该页上最久未用条目的一个槽；页上已无活槽时释放整页纹理（页项留作空洞）并按当前目标重新标记。
  3. 合成预建节点超额：淘汰最久未用的预建节点。
  4. 合成待回收页：迁移、淘汰、释放规则同第 2 步，迁移复制 Add 与 Retain 两张纹理的对应 slice。

  迁移只改物理槽地址，节点键、代次与规划器逻辑槽不变。被淘汰的条目都可重建，只牺牲速度。
- 安全点：存在合成借用（规划器 pin）或未提交的热前像时，整步推迟（返回 false），等借用结束或前像提交。
- 调度：绘制线程每轮循环至多一步。回收未完成时普通驻留淘汰让出切片；空闲帧推进一步后回到循环入口重新检查输入；活动帧在没有待处理 Down 和画布命令时也推进一步，然后正常提交。单步工作量上限为一个槽的复制（热前像一个 64 KiB slice，合成 Add＋Retain 共 384 KiB）或一张空页的释放，不等待 GPU。
- 回收全程不新分配页纹理。完成条件：两池都没有待回收页，且持有字节都不超过目标。

**计量**：`Residency()` 分别给出 `undoTargetBytes`／`compositionTargetBytes`（当前策略字节预算，即“预算生效”）、`undoRetiringBytes`／`compositionRetiringBytes`（待回收页的已分配槽字节）、`undoBytes`／`compositionBytes`（仍持有的页纹理字节，空闲槽按整页计）。

**诊断**：`[Draw3Diag][cache-budget]` 只在代次应用与回收完成时输出，不逐帧。

- `phase=applied generation=<n> undoTarget=<B> undoRetiring=<B> undoHeld=<B> compositionTarget=<B> compositionRetiring=<B> compositionHeld=<B>`：每次应用新代次（含启动首代）一行，字节为应用时的 `Residency()`。
- `phase=reclaimed`：同上字段，另加 `steps=<推进步数> elapsedMs=<从应用到完成的毫秒>`。只在该代次确有回收且完成时输出一行；被新代次取代的回收不报告完成，同一代次不重复报告。

**驻留范围与白板边界**

- `ComputeRasterCacheBounds` 的默认四向余量保持 1/4 视口（左右按宽、上下按高，设备像素）。白板虚拟边界 `kInkCanvasViewportLimitDip`（±1048576）限制的是视口原点；余量按原点到对应极限的剩余距离裁剪，使 `residency.left`、`residency.top` ≥ −limit，`residency.right` ≤ limit + 宽，`residency.bottom` ≤ limit + 高。可见矩形（`viewport`）不裁，原点等于 ±limit 时仍完整覆盖；被裁掉的只有预取余量。桌面与 PPT 视口恒为原点，不受影响。
- 预取（预测预建与停下后补建的候选过滤、`cancelOutsidePrebuilds`、合成节点预建准入）、驻留判断（满池替换的范围内外）与驱逐（`EvictOutsideResidency`）都使用同一个 `RasterCacheBounds::ContainsTile`（半开区间，与 `RasterTileIntersects` 一致），不得在其中一处另算范围。可见优先级的瓦片不经此过滤。

**已知事实**

- 白板翻页，以及不保留合成缓存的文档槽切换（含 PPT 冷读），在装入新页时调用 `DiscardCompositionCache()`；重访页的历史领取新的瓦片代次，旧节点留着也不会命中。合成缓存只对同页操作（平移、撤回）有收益；PPT 同 lane 暖页保留合成池（`keepCompositionCache`）。
- 热前像在常见情况下先受条数上限约束：1080p 全宽笔画每条约 1.6 MiB，20 条约 32 MiB；字节上限只对大面积笔画或 4K 起作用。

### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 设备信息任一项缺失、Win7 或 WARP | `Auto` 解析为 Medium |
| 自定义值越界 | MiB 钳到上下限，条数钳到 [4, 128] |
| 同值重复发布 | 桥修订与控制器代次都不推进 |
| 工具快照 `PublishState` | 保留已发布的预算 |
| 改档 | 同一帧应用两池，一次回执，`CurrentCacheBudget().generation` 加一 |
| 缩容时有 pin 或未提交前像 | 回收推迟，不计步 |
| 缩容未完成时扩容 | 取消回收，保留现有页 |
| 回收中再次改档 | 按最新目标重新标记继续；旧代次不报告 `phase=reclaimed` |
| 回收中新的热前像采集 | 不占用待回收页的空槽 |
| 单页超预算且仍有活槽 | 逐槽淘汰到页空后释放 |
| 视口原点 = ±limit | 可见矩形完整覆盖，余量不越过边界 |
| Host 未运行 | `CurrentCacheBudget()` 为空值；`ApplyProductCacheBudget()` 不发布 |

### 5. Good / Base / Bad Cases

- Good：改档位数值只动 `ResolveCanvasCacheBudget`／`CanvasCacheCustomLimits`，设置页、配置读取与自检都引用这组常量。
- Base：Medium 与此前的默认预算相同。
- Bad：在 `Set*Policy` 里同步淘汰或分配替换页；分两次 setter 发布两池；预取用一套范围、驱逐用另一套；一次回收步处理多个槽。

### 6. Tests Required

- `InkeysHeadlessTests.exe --no-window`：`TestCanvasCacheTiers`（五档 × 设备组合、门槛两侧、缺项／WARP／Win7 回退、自定义端点与四舍五入）、`TestCanvasCacheConfig`（配置读写与钳制）、`TestCacheBudgetPublication`（单一修订、重复发布空转、工具快照保留预算）、`TestDeferredCacheTargets`（新目标立即约束新槽、归还借用不同步裁剪、热前像逐槽释放）、`TestBudgetPageRetirement`（借用推迟、每帧一个动作、扩容取消、热点插入不占待回收页、最后一张超预算页也能排空）、`TestRasterCacheResidency`（±limit 及附近四向裁剪、半开边界共用）、设置页 `CheckStoragePage`。
- `Inkeys.exe --draw3-cache-budget-benchmark`（退出码 0 = 全部通过）：先跑五个场景 `whiteboard_flip`、`whiteboard_pan`、`ppt_flip`、`undo_across_clear`、`environment_roundtrip` 的内容校验与计量（预算组 0.5×／1×／2×／very_low；4K 只跑 1×；环境往返只跑 `product_default`），再跑三个预算阶段：
  - `CheckProductBudgetPublication`：经 `StartProduct` 以 High 启动，改 Low、改 Custom、只改自定义 MB，各推进一个代次，经 `CurrentCacheBudget()` 读回。
  - `CheckBudgetSlotLifetime`：pin 与未提交前像推迟、一步一槽、改档取代旧回收且不报告完成、扩容保留现有页、热点插入不回填待回收页、超预算页最终释放。
  - `CheckBudgetReclaimFrames`：2×（= High）缩到 0.5×（= Low），逐帧写 `cache-reclaim-frames.csv`；收敛后无待回收、持有不超过目标、页纹理分配数不变；`phase=reclaimed` 缩容轮恰一次、等长基线轮零次。
- 回收计时判据：单步直接计时取 99 分位，≤ 1 ms；整帧以缩容轮与等长 2× 基线轮的中位数对照，缩容中位数 ≤ 基线中位数 + 1 ms；最大值只打印。理由：单个样本受系统调度抢占影响（同一构建两次运行的单步最大值为 0.84 ms 与 20 ms）；两轮各约千帧的整帧 99 分位彼此可差 1.5 ms，分辨不出一个 1 ms 切片。
- `Inkeys.exe --draw3-pan-shift-test`：三张双槽页缩到 5 槽目标时，两池先各持有 6 槽、各标记一页（待回收 2 槽字节）；16 步内回收完成，两池各剩 2 页／4 槽；`middle` 仍走 `composition_cache` 且整帧像素差异为 0，热前像粘贴逐行一致。逐项输出 `[Draw3.PanShiftTest] PASS|FAIL shrink <field>`。
- `Inkeys.exe --config-boundary-test`：自定义上下限的读取钳制。

### 7. Wrong vs Correct

Wrong：改档后在绘制线程按新预算同步重排两池（帧尖峰、临时显存增长、释放的槽被下一帧立即占回）。

Correct：新预算立即约束新分配，待回收页不再接收新条目，空闲与活动帧各至多推进一个槽，分别验收“预算生效”与“物理回收完成”。
