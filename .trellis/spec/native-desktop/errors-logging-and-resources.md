# Errors, Logging, and Resources

本文区分 `【直接确认】`、`【合理推断】`、`【待确认】` 和 `【历史/兼容】`。仓库并存多套错误与所有权模型；现状不等于以后必须复制，也不能在没有运行证据时把静态风险写成缺陷。

## 错误处理边界

| 边界 | `【直接确认】`的当前实现 | 证据 |
| --- | --- | --- |
| D2D/D3D11 初始化 | 检查 `HRESULT`/`FAILED`，记录并 reset 已创建对象 | `IdtD2DPreparation.cpp::D2DStarup` |
| 设置 D3D11 | device/RTV/SRV 创建函数返回 bool；resize、occlusion 与 present 走显式分支 | `Setting.Base.cppm::CreateDeviceD3D/ResizeSwapChain/LoadTextureFromMemory`、`Setting.cpp` |
| RealTimeStylus | HRESULT 加 `SafeRTSInit` 的 SEH 防护，失败切换 mouse fallback | `IdtRts.cpp::SafeRTSInit`、`IdtMain.cpp` |
| PPT native | 调用处可见 `_com_error`，服务通过快照取得并判空 | `IdtPlug-in.cpp::GetPptComSnapshot` 及 PPT 命令包装 |
| PptCOM managed | `COMException`/HRESULT 分类，识别 Office busy 并限时重试 | `PptCOM/PptCOM.cs::IsBusyComException`、`HandleBusyException` |
| 文件/配置/更新 | 返回值、`error_code`、局部 catch 与默认回退并存 | `IdtConfiguration.cpp`、`Other.Config.cpp`、`Net.Update*.cpp` |
| 不可继续的启动路径 | 日志、MessageBox、退出或重启按场景并存 | `IdtMain.cpp::wWinMain`、`IdtStart.cpp` |

`【历史/兼容】` 空 catch、只返回 false 或混合异常模型在部分旧代码中存在，不是新代码的推荐范例。

`【合理推断】` 局部修改应在目标子系统已有边界转换错误，并保留能定位操作与错误码的上下文；更换整个异常模型属于独立架构任务。是否需要用户提示、回退或终止，必须按实际调用方决定，不能套用一条全局规则。

## 统一日志服务合同（2026-11-16 起）

### 1. Scope / Trigger

新增或修改任何日志、诊断输出、调试开关、退出/崩溃排空路径，或在 C#（PptCOM）中输出诊断时适用。旧的 `IDTLogger`、`UI3Diagnostics` logger、`spdlog::init_thread_pool(8192, 64)`、`<EXE>\log\idt*.log` 与调试控制台（`InitializeDebugConsole`/`AllocConsole`）均已移除，不得恢复。

### 2. Signatures

`Inkeys/Inkeys/Log/Log.h`（头文件，传统 `.cpp` 与 module 全局模块片段直接 include；`Log.cpp` 编入 `InkeysBase`，主程序与测试共用，不依赖 IdtMain 全局变量）：

```cpp
namespace Inkeys::Log {
enum class Level : std::uint8_t { Debug, Info, Warn, Error, Critical };
enum class Threshold : std::uint8_t { Debug, Info, Warn, Error, Off };
enum class Module : std::uint8_t { Main, Launch, Config, I18n, Window, UI3, Bar, Setting, Whiteboard,
    PageControl, Magnifier, Ppt, PptCOM, Draw3, Input, Haptics, Update,
    Plugin, State, Shutdown, Logging, UInk, Count };   // UInk：2026-11-26 墨迹存储读写（见 uink-storage.md）
enum class Channel : std::uint8_t { TouchArea, PptCOM, Draw3, Haptics, Cursor, CanvasPan, ContactArea, InputTrace, ShapeRecognition, Count }; // 2026-11-30 C2.1/C2.2 新增触摸面积回报、输入报点与断触接续；2026-12-09 新增图形识别数据集

template <class... A> void Debug/Info/Warn/Error/Critical(Module, fmt::format_string<A...>, A&&...); // 取锁只等内存拷贝
template <class... A> void TryFormat(Level, Module, fmt::format_string<A...>, A&&...);              // 热路径非阻塞
template <class... A> void Trace(Channel, Module, Level, fmt::format_string<A...>, A&&...);         // 通道，非阻塞，绕过阈值
bool TryWrite(Level, Module, std::optional<Channel>, std::string_view) noexcept;
bool WriteReliable(Channel, Module, Level, std::string_view, unsigned timeoutMs = 500) noexcept; // 不能丢的成批诊断：放不下时唤醒写线程并等待，直到入队或超时；重试期间不计丢弃；日志未在接收时立即返回 false
void RecordDropped(Level) noexcept;                // 调用方在自身格式化失败时计入丢弃统计
bool Start(const SessionInfo&) noexcept;          // 建目录、预留文件、写会话头、起写线程；不清理
void ApplyConfig(Threshold, int retentionDays, int maxSizeMb, std::uint32_t channelMask) noexcept; // 读配置后调用一次
void SetThreshold(Threshold) noexcept;            // 设置页热更新
void ApplyRetention(int days, int maxSizeMb) noexcept;
void FlushAndStop() noexcept;                      // 正常退出，最多等待 12 s
void EmergencyFlush() noexcept;                    // CrashHandler，最多等待 500 ms
std::wstring Directory();
}
```

### 3. Contracts

- 文件：`<globalPath>Inkeys\Logs\YYYY-MM-DDTHH-MM-SS.log`（本地时间，同秒以 `_1`、`_2` 后缀，`CREATE_NEW` 预留）；不读取、不创建、不删除旧 `log\`。
- 行格式：`[YYYY-MM-DD HH:MM:SS.mmm][LEVEL][Module][T线程ID][通道] 正文`；多行正文逐行补完整标头；截断（单条 > 16 KiB，退回 UTF-8 字符边界）末行追加 ` ...[truncated]`。正文中的结构化标签（`[PptPerf]`、`[PptGate]`、`[UI3Diag]` 等 key=value）由脚本解析，不得删改；手写模块前缀（如 `[主线程][IdtMain]`）不得再出现，模块由 `Module` 表达。
- 会话头（纯文本，文件最前）：时间与时区、edition/version、`build=Release|Dev`（按 `IDT_RELEASE`，项目 Debug 配置不定义 `_DEBUG`）、架构、系统版本、pid、userId、路径、启动状态；`ApplyConfig` 再写一行不受阈值影响的 `session.config threshold=… channels=… retention.days=… retention.maxMB=…`。
- 同步：两块 2 MiB 静态缓冲，SRWLock 只保护容量检查与 memcpy；唯一写线程交换缓冲后在锁外经 `spdlog::sinks::basic_file_sink_st` 写文件。Debug/Info 只用前 75%，Warn+ 可用全部。Warn+ 立即落盘，其余距上次落盘 1 s 内落盘。
- `Module::UInk`（2026-11-26）：墨迹存储由 L4 worker 在服务锁外输出，每次实际读盘一行 `[UInkRead]`、写入失败/降级 `[UInkWrite]`、读盘前失败 `[UInkQueue]`、整理 `[UInkCompact]`；先查 `Enabled`、只记文件名、计数取 L1 汇总；格式化异常调用 `RecordDropped`。判级与字段见 [uink-storage.md](uink-storage.md)。新增模块须同步 `Log.h` 枚举与 `Log.cpp` 名称表（`static_assert` 校验）；模型器测试工程中引用 `Log.h` 的源文件需单文件 `/utf-8`。
- `Module::Window` 的 `[WindowTopmost]` 由窗口 owner 线程按根角色和触发原因维护边沿。字段为 `result`、`error`、`env`（`desktop/ppt/whiteboard/overlay`）、`rootRole`、`hwnd`、`generation`、`trigger`、`after`（`TOPMOST/NOTOPMOST`）、`flags`、`tx`（未传为 0）与 `reason`。首次失败、错误码或结果变化后的失败为 Warn，错误码在原生调用线程立即保存。上一次结果为失败且本次成功时记一次 Info 恢复。暂停、无根、过期或环境未活动仅在未执行原因变化时记 Debug。异步入队和普通成功不输出此标签。异步请求到期走 `stale` 边沿，跳过原生调用。信箱预检发现旧请求已被取代且尚未到期时，直接丢弃该请求。
- `Module::Draw3` 的 `[Draw3Diag][environment]` 每次换目标事务终止时一行，通常为 Info。耗时超过 300 ms 或有完整帧但确认超时为 Warn。公共字段 `tx`、`page`（从 1 起，0 表示尚无页）、`viewportRevision`、`generation`（呈现目标代次）记录候选场景。业务字段 `from`、`to`（`desktop/ppt/whiteboard`）、`targetChanged`（0/1）、`kind`（`transparentOverlay/opaqueWindow`）、`hwnd`（主目标，十六进制）、`phase`（终止前最后到达的正向阶段 `T0` 至 `T5b`）、`confirm`（`confirmed/timedout/failed`）、`released={surface,sizeBytes,undoBytes,compositionBytes,overviewBytes,pendingRetire}`（字节数与待退休标志）、`vramMiB={before,after}`（不可用为 `n/a`）、`elapsedMs`、`result`（`committed/rolledBackA/rolledBackB/rolledBackC/safeFailure`）。DComp 待退休状态取提交时快照，后续退休重试沿用原事件。
- `targetChanged=0` 的环境换槽事件取文档换槽完成点，`tx=0`、`phase=T5b`、`confirm=confirmed` 表示换槽已应用，实际就绪仍由既有帧回执给出。`released` 保留尺寸与内容缓存字节字段，主目标与呈现会话复用。
- `[WhiteboardControls][route]`（`Draw3.WhiteboardControlsHost.cpp`，S5f-2b）：白板控件的三种路由异常 `reason=hit-snapshot-missing|instance-not-ready|mailbox-reservation` 各用一个 `Bar::BarRouteLogState` 维护边沿，首次失败 Warn、持续不重复、恢复 Info（`result=failed|recovered`），字段为实例前缀（`FormatBarLogPrefix`，如 `instance=whiteboard env=whiteboard`）、`tx`（只在环境事务回调内取得，否则为 0）与 `scene`。只在实际 Down（`ObserveRouteAvailability`、`TryReserve` 的首个 Down 预留）、worker 注册失败与批次受理处观察失败；解冻（`Resume`）时 worker 尚未发布首份快照是正常过渡，只记恢复不记失败（否则每次正常进入白板都会多一条 Warn），不得放到逐帧、逐包、悬停或命中查询路径上。白板窗口目标（`TargetPresentationKind::OpaqueWindow`）的呈现初始化、图层提交（成功受理前只记一次）、运行期设备故障、控件光栅化失败与路由取消超时日志都带同一前缀（`Bar::FormatWhiteboardBarFault`），桌面目标保持原写法；“控件已绘制”不能当作系统实际命中写日志。用例：`Tests/bar/whiteboard_ui.test.cpp` 的 `TestWhiteboardRouteLogEdges`、`TestWhiteboardPresentationFaultLog`。
- 翻页失灵诊断（2026-12-24，均为正常日志、只记边沿）：`Module::Window` 的 `[SettingOwner] result=failed|recovered|abandoned`，失败首条含双方样式、owner 链、是否成环、窗口层与 DPI；`Module::Draw3` 的 `[StateLoop] result=busy|normal`，状态循环每秒唤醒超过 200 次记 Warn，低于 100 次恢复；`Module::PageControl` 的 `[PagerInput] result=stalled|recovered`，点击未开放（`clickClosed=true`）或页码未确认超过 1 秒，`mismatch` 位序为窗口身份、可见性、最小化、位置、像素版本、最新快照；`result=stroke-over-pager` 表示放映笔迹从可见翻页栏内开始，最多每 10 秒一条。
- `Module::Draw3` 的 `[Draw3Diag][unload]` 在环境离开、翻页或存储回执及许可唤醒时汇总卸载判定，级别 Info。公共字段同上，场景身份取事件时的活动场景。`env` 指被评估的环境，`trigger` 为 `page-turn/leave/receipt`，`unloaded` 是实际释放 CPU 页数，`kept={unconfirmed,writeFailed,persistenceOff,loading,current}` 是保留原因页次。无可评估非当前页的翻页和回执省略汇总。T5b 的离开事件沿用本次事务 ID，其余 `tx=0`。两类事件靠 `tx` 与场景字段对齐窗口和路由日志。逐帧缓存驻留诊断仍由平移诊断开关控制。
- `Module::Draw3` 的 `[Draw3Diag][loop-stall]`（`Draw3.LoopStallTrace.h`，2026-12-09）：只在 `Channel::Draw3`（“Draw3 日志”）开启时计时，不依赖日志等级与画布调试板；关闭时各段的窗口指针为空，不读时钟、不格式化。以画布上屏计数为窗口边界，两次上屏之间按段**独占**累计（内层段进入时外层暂停，未归段的记 `other`，各段之和等于窗口时长）；超过 50 ms 且窗口内有书写接触、形状手势或新落笔时写一行 Debug，`trigger=present|first-frame`（落笔到首次上屏超过 50 ms 记 `first-frame`），字段 `gapMs`、`downMs`、`iterations`、`previews`、`maintQueue`、`postStop`、`missing` 与 `ms{段=独占累计/单次最大x次数}`（只列非零段）。帧循环外的成员函数（如 `PresentFrame` 的观察回调）经绘制线程的 thread_local 指针计时，退出 `Run` 时清空。新增等待或可能阻塞的调用要放进已有段或新开段，不能落到 `other`。
- 开头墨迹消失诊断（2026-12-09）：只在 `Channel::Draw3` 开启且出现异常时各写一行 Debug，平时不格式化。`[Draw3Diag][stroke-anomaly]`（Module Draw3）：`kind=cancelled-with-ink`（已有 ≥2 个真实点的非激光、非图形接触以 Cancelled 结束，整笔不入库；附时长、首末点及取消前是否另有落笔 `downDuring*`）、`kind=down-after-cancel`（上述取消后 300 ms 内的新落笔，附 `gapMs`、`distPx`）、`kind=head-gap`（入库时首个真实点或入库首点离落笔点超过 `max(24, 4r)` 像素）。`[Draw3Diag][contact-cancel]`（Module Input）：RTS 取消按下中的接触 `source=rts reason=duplicate-down|up-without-packet|up-decode-failed|up-without-decoder`，RTS 整体复位且有活动接触 `reason=rts-enabled|rts-disabled|display-change|tablet-added|tablet-removed|rts-error|update-mapping activeContacts=N`，Pointer 后端取消 `source=pointer`。
- `Module::Window` 的 `[WindowSnapshot]` 只由设置调试页手动触发。五秒后设置业务线程读取 `Window::Service::CaptureDiagnosticSnapshot()` 和 Draw3 产品运行快照，成功时合写一条 Info。关闭或隐藏设置窗口不取消等待（延时用于让用户回到要记录的现场），业务队列停止或程序退出时放弃。窗口采样在 overlay owner 线程进行，使用有限回执等待，全程只读。日志字段包括 `env`、`overlayTopmost`、`whiteboardMode`、`minimized`，以及 Root、Bar、Drawpad、DrawpadPresentation、Whiteboard、MagnifierHost 各自的 HWND、代次、owner、可见、iconic、TOPMOST 和屏幕矩形。另含前台 HWND／类名／PID／是否本进程、光标屏幕坐标及有效位、命中 HWND／类名／PID／根 owner，以及 Draw3 的工作区、输入后端、运行态、选择态、放映输入就绪、Down/Move/终止发布计数。外部窗口标题既不读取也不输出。单行日志格式与 HWND 只读性分别由无窗口和真实 HWND 测试覆盖。
- 热路径（Draw3 绘制/输入线程、RTS 回调、WndProc、窗口 owner、UI3 渲染回调、UI3 输入 owner）只能用 `TryWrite`/`TryFormat`/`Trace`/`DiagnosticOutput`：拿不到锁或空间不足即丢弃计数，下一批开头写 `dropped debug=… info=…` 行。
- `Inkeys/Inkeys/UI/UI3/` 内的代码无法预知调用线程，一律只用 `TryFormat`/`TryWrite`，Module 固定为 `UI3`；不做逐帧日志，失败类事件经闩锁后每设备代次或每次状态边沿记录一次。事件、级别与频率表见 [ui3-layers.md](ui3-layers.md) §6。
- 阈值：Critical 永远写入；`Off` 只关闭普通分级日志，会话头、`session.config`、Critical 与已开启通道仍写入。9 个调试开关（`Experimental.Inkeys3.ConsoleOutput.*`，需重启）与非 Release 的 `INKEYS_DRAW3_WIN7_DIAGNOSTICS` 合成通道掩码，通道记录不受阈值过滤。
- 启动顺序：`Start` 早于读配置（之前的日志进入缓冲不丢）；清理必须等 `ApplyConfig` 取得真实 `Application.Logging` 参数后由写线程执行，否则用户的“永不清理”会被默认 7 天误删。
- 清理：只匹配本规范文件名；排除当前文件；先删超过天数（0=永不）的，再按最旧优先删到目录总量不超过上限（0=无限制）；删除失败只记 Debug。
- 命名、占用与清理的规则在 `Log/Log.Files.h`，插件自己的日志文件也用它（见 `plugin-host.md` 3.9.2）。插件写的内容不进主日志，主日志里的 `Plugin` 模块只有宿主产生的记录。
- 退出：`FlushAndStop` 在所有业务线程 join、COM 清理之后调用；PptCOM 回调在释放 PptCOM 前撤销。`[ShutdownTrace]`（`ShutdownProgressTrace.h`）与退出时 `[PptWait]` 发生在日志停止之后且受“Arm 之前不做诊断 I/O”约束，保持直写 stderr。
- `Draw3::DiagnosticOutput`：`Session::Start(Mode)` 必须显式选择模式。产品为 `Mode::Log`（直接 `Log::TryWrite`，不建队列/线程）；`runDraw3SelfTest`、`app/draw3-diagnostic-output`、`[Draw3.*.TestIo]` 使用 `Mode::StdStream`，保留原队列与字节协议。`Stream::Error`→Warn、`Stream::Output`→Debug，可用 `Target{stream, Channel, Module}` 或预设覆盖。

### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 目录不可建 / 文件不可写 / 线程创建失败 | 进入丢弃模式，`OutputDebugStringW` 报一次，不弹窗、不影响启动 |
| 写线程卡在磁盘 > 12 s | `FlushAndStop` 放弃等待，由退出监督兜底；不强杀线程 |
| 崩溃线程持有缓冲锁 | `EmergencyFlush` 500 ms 超时放弃，不死锁 |
| 格式化/分配异常 | 入口吞掉并计入丢弃，不改变调用方结果与 `GetLastError()` |
| 日志停止后仍有线程写入 | 静默丢弃 |
| 致命启动失败直接 `return` | 静态析构兜底排空，最多 1 s |

### 5. Good / Base / Bad Cases

- Good：`Log::Warn(Module::Ppt, "exit failed: 0x{:08X}", hr)`；WndProc 中 `Log::TryFormat(Level::Info, Module::Input, "[UiPointerDrag] …")`。
- Base：调试开关关闭时通道调用在原子掩码检查后立即返回，不格式化。
- Bad：在 RTS 回调里调用 `Log::Info`（可能等锁）；在消息里手写 `[窗口线程][TopWindow]`；新代码用 `printf/std::cout/Console.WriteLine` 输出产品诊断。

### 6. Tests Required

- `app/draw3-diagnostic-output` PASS（标准流字节与 LastError 保持）；Draw3 自检仍输出到标准流。
- `python Tests/run.py --all`；`Tests/setting/design.test.cpp` 覆盖日志页四行只出现在 LogsLog 子页。
- `PptCOM.Tests.exe`（`ManagedLog.TestOutput` 捕获）。
- 实机：启动生成新文件且会话头、`session.config` 完整；等级切换立即生效；清理只删匹配且超期文件；正常退出后末尾含退出阶段日志。

### 7. Wrong vs Correct

~~~cpp
// Wrong：启动即按默认 7 天清理，用户配置的“永不清理”尚未读取。
Log::Start(info); Log::ApplyRetention(7, 0);

// Correct：Start 不清理；读完配置后一次性应用并清理。
Log::Start(info);
/* ... config.Read() ... */
Log::ApplyConfig(threshold, config.Application.Logging.RetentionDays,
                 config.Application.Logging.MaxSizeMB, channelMask);
~~~

Draw3 输入/橡皮诊断仅在显式开关启用时发布：显示/EDID 信息走显示快照发布边界，输入记录复用约250ms帧级门及同一选中 contact 的坐标、身份与尺寸。它是稀疏快照，不在 RTS packet 回调中同步写盘。

## 资源所有权映射

| 资源 | `【直接确认】`的当前所有权 | 证据/边界 |
| --- | --- | --- |
| D3D11、D2D、DWrite、DXGI | `Microsoft::WRL::ComPtr` | `IdtD2DPreparation.cpp`、`Bar.Main.cpp` |
| 设置窗口 D3D11、DXGI、SRV | raw COM pointer + 显式 `Release`；SRV、RTV、swap chain、context、device 按依赖逆序清理 | `Setting.Base.cppm::CleanupSettingTextures/CleanupDeviceD3D` |
| ImGui context/backends | 显式 DX11/Win32 shutdown 与 `DestroyContext` | `Setting.cpp` 的窗口线程退出路径 |
| Office COM（C#） | owner 按每次取得配平 `ReleaseComObject`；raw 事件连接显式解绑，不以 GC/FinalRelease 补漏 | `PptCOM/PptCOM.cs::FullCleanup` 及 release helpers |
| native PPT 服务 | `_com_ptr_t` 包装、`pptComSlotSm` 保护服务槽/快照 | `IdtPlug-in.cpp::Get/Set/ResetPptComSnapshot` |
| `Graphics::DibSurface`/临时画布 | RAII 管理 HDC、DIB bitmap、旧选入对象和像素地址；容器按值拥有 | `Inkeys/Graphics/Surface.*`、`IdtDrawpad.cpp`、`IdtImage.cpp` |
| Win32 HWND/消息 channel | `Inkeys.Window` 所属线程创建、解绑并逆序销毁；外部只持有非 owning HWND | `Inkeys/Window/Window.*`、`IdtMain.cpp` |
| 线程 | 窗口、Setting 和低级 Hook 使用受管 `jthread/stop_token`；遗留业务线程也必须在 Window Service 前 join | `IdtMain.cpp`、`Inkeys/Window`、`Inkeys/Input` |

`【合理推断】` 在局部功能中沿用目标资源的现有所有者和释放点。raw pointer → smart pointer、detached thread → jthread 等会改变生命周期和退出顺序，应作为可验证的独立改动，而不是顺带“清理”。

### 内存优化的既有所有权边界

- `【直接确认】` `IdtImage.cpp` 的 `alpha_drawpad/tester/pptdrawpad` 仅保留默认空构造和既有 extern；产品 ClCompile 中已无消费者，`IdtMain.cpp` 不再为它们做整屏 resize。保留 `LegacySurfaceReady` 日志/里程碑；旧 Draw2 源码仍是工程 None 项。不能为了保留历史符号重新创建整屏 DIB；有效的 Draw3/UI 表面不属于这些空占位。
- `【直接确认】` UInk 导出循环以 `const auto& sourceCanvas` 读取局部规范页；Desktop/PPT 导入结果保持非 const，再将独占 snapshot 移入后续投影。`std::move(*constOptional)` 仍会选择深复制，不能仅凭出现 `std::move` 就认为转移了容器。移动后不再读取来源，异步请求仍按值拥有数据，现有 active/retained/legacy 投影与输出格式不变。
- `【修改约束】` 内存优化继续保持 UI 共享 WARP 与 Draw3 独立 hardware-first/fallback device、L0/L1/L2 和原渲染线程合同。优先去除无消费者分配和不必要值副本；将大分配、解码、资源重建移入首笔、Undo、切页或首次显示路径属于另行评估的行为变化。
- `【验证】` 先解析工程 ClCompile/None 再查全部读写方；保留文件 BOM/CRLF及启动里程碑顺序；通过主产品构建、现有 UInk/保存恢复测试及相同配置的前后内存采样。像素载荷、缓存预算、Private Bytes、Working Set、映像/映射的统计口径不得重复相加。

## 已能追溯的清理路径

仓库没有一条可证明适用于所有子系统的统一“七步清理顺序”。可直接确认的是各自路径：

- `【直接确认】` 设置线程关闭 ImGui DX11/Win32 backend 与 context，再释放用户图片 SRV、RTV、swap chain、device context 和 device；hide/show 与 stop 路径都执行该顺序。证据为 `Setting.cpp`、`Setting.Base.cppm`。
- `【直接确认】` `PptCOM/PptCOM.cs::FullCleanup` 由 owner 先失效 binding，再解绑事件并按 slide-show window、presentation、application 配平释放；PowerPoint/WPS 均禁止依赖强制 GC 或 FinalRelease 补漏，失败解绑见 PPT COM 合同。
- `【直接确认】` `IdtMain.cpp` 的退出路径处理 COM apartment、activation context、加载模块和部分进程级 handle。
- `【直接确认】` 多个传统线程观察 `offSignal` 或线程状态；具体等待范围和超时逻辑位于 `IdtMain.cpp` 及各线程入口。

`【合理推断】` 修改某个子系统时，按其实际依赖逆序检查“停止生产者 → 等待仍使用资源的线程 → 释放目标/设备/COM/窗口”。这只是审计方法，不能替代对具体退出代码的追踪。

## 受管线程退出合同

### 1. Scope / Trigger

当线程由主退出路径执行 `join()`，或线程可能无限等待事件、消息、状态值时，必须应用本合同。

### 2. Signatures

- 进程级退出入口：`SetOffSignal(int)`。
- C++20 线程入口：接收并观察 `std::stop_token`，或观察全局 `offSignal`。
- 会话结束（2026-12-25）：`Inkeys.Helper.SessionEndGuard` 在独立线程的隐藏顶层窗口接收 `WM_QUERYENDSESSION` / `WM_ENDSESSION`。询问时只登记阻止原因，不改变当前工具；确认后调用 `SetOffSignal(1)`，等 `wWinMain` 走完退出流程调用 `Finish()` 才返回，程序侧的上限即正常退出的 15 秒强制结束（用户强制关机或系统策略可能更早结束进程）。退出流程走完不等于保存成功：保存失败时同样放行，由会话记录保留恢复状态。不得在画布、主栏或设置的窗口过程里等待退出（会互相卡住），也不得改用 `HWND_MESSAGE` 窗口（收不到该消息）。`ENDSESSION_CLOSEAPP` 不触发退出。用例：`platform/关机时等退出完成才放行`。
- 共享 UI3 调度器：发布退出标志时同步调用 `Inkeys::UI::RenderPipeline::WakeForStop()`。

### 3. Contracts

- 被 `join()` 的线程中，每一层可能持续等待的循环都必须观察同一个退出条件；只在最外层检查不成立。
- `SetOffSignal()` 必须先发布 managed/native 共用退出槽和 C++ `offSignal`，再唤醒所有无限等待对象。
- 窗口服务销毁前，所有仍可能访问 HWND 或 UI3 target 的线程必须已经返回。

### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 状态值在退出时长期保持不变 | 内层等待在一个轮询周期内观察退出并返回 |
| UI3 调度器处于 `WaitForSingleObject(..., INFINITE)` | `SetOffSignal()` 同步设置 wake event，渲染线程重查退出条件 |
| 退出入口被重复调用 | 标志发布和唤醒保持幂等，不创建第二个调度线程 |

### 5. Good / Base / Bad Cases

- Good：`while (!offSignal && RequestUpdateMagWindow == 0)`，退出不依赖状态先变化。
- Base：`stop_token` 的 stop callback 设置等待事件，线程醒来后重查 `stop_requested()`。
- Bad：外层 `while (!offSignal)` 内嵌 `while (state)`，随后主线程对其执行无限 `join()`。

### 6. Tests Required

- Headless 覆盖退出通知能唤醒 idle 的 UI3 调度器，并在有请求/无请求两种状态下有界返回。
- 手工验证默认放大镜状态、穿透状态和 UI3 完全 idle 状态下退出，进程不得停留超过一个轮询周期。

### 7. Wrong vs Correct

~~~cpp
// Wrong：状态不变化时，退出标志永远没有机会被重新检查。
while (RequestUpdateMagWindow == 0)
    std::this_thread::sleep_for(100ms);

// Correct：所有可能长期等待的层级都观察退出条件。
while (!offSignal && RequestUpdateMagWindow == 0)
    std::this_thread::sleep_for(100ms);
~~~

## 关闭前隐藏用户窗口合同

### 1. Scope / Trigger

正常 Close/Restart 意图（Bar、设置页直接按钮、窗口服务）进入本合同；UEF 的 `offSignalInterop=3` 使用独立报告/确认/重启仲裁，只共享监督器原语，不把报告阶段当作正常 `SetOffSignal(1/2)`。带确认框的动作只有用户 OK 后才算已确认；取消不能启动监督器。

### 2. Signatures

- `SetOffSignal(int signal)`：`1=Close`、`2=Restart`；只接受首次 `offSignalInterop` CAS。
- `CloseProgram()`、`RestartProgram()`：统一发布退场意图，再以 `Window::Service::RequestHideAllUserWindows()` 请求 owner thread 隐藏。
- `Shutdown::ArmShutdownSupervisor(Intent, deadlineMilliseconds=15000)`：外部精确旧进程 HANDLE 与进程内 Win32 截止兜底；`Window::Service::BeginShutdown()` 是显示请求的单调门。
- `[[noreturn]] Shutdown::EnforceFailedShutdownDeadline(Intent) noexcept`：仅首次普通 Close/Restart owner 的有效 Arm 已结束为双失败后调用，接管当前线程；不用于 UEF、任意重复/state1/非法参数的低层 Failed。
- 设置页 `QueueClose()`/`QueueRestart()`：直接调用全局入口；确认式 `ConfirmRestart` 仍在用户 OK 后执行。

### 3. Contracts

- 首次 `SetOffSignal` 先 CAS 决定 Close/Restart，再关 Window Service 的新显示门，并在任何业务清理、磁盘 I/O、jthread join 或 COM 等待前调用 `ArmShutdownSupervisor`。`Armed/FallbackArmed` 证明独立截止已建立，正常顺序继续为发布 offSignal→隐藏入队→WakeForStop→日志/清理。普通有效 Arm 双失败时，发布 offSignal 后仅 WakeForStop 并进入 EnforceFailedShutdownDeadline，不等隐藏、日志或业务清理。迟到显示/恢复请求不得重新显出画布。
- Failed 接管复用 Arm 在任何监督创建之前保存的同一个绝对 tick，仅在当前线程用 GetTickCount64/Sleep/TerminateProcess 守截止；零或已过期立即尝试自终止，不重新加15秒、不调用 ExitProcess/DLL析构。不得依赖新线程、堆、文件I/O、COM或业务锁。专用退出码 Close=0xE1430018、Restart=0xE1430019。意图CAS/前奏、尚未返回的OS调用或OS不调度不等于光学点击起算的硬实时证明。
- 隐藏与清理尽力按原顺序完成，正常退出仍排空已接受保存请求；`Armed/FallbackArmed` 的截止到达时按用户决定无条件结束旧进程。已 durable 的 UInk/索引保留最后有效点，未 durable 请求可丢失，不能把强退写作保存成功。
- 重启 helper 只针对握手验证的当前可信 EXE 和旧进程 HANDLE；旧进程真正 signaled 后才尝试拉起一次。FallbackArmed 或普通双失败的同步接管都能结束旧进程，但没有可信 launcher 时不能保证新实例；双失败以专用退出码表示，不在唯一截止线程上依赖日志或另起普通实例。普通1/2与UEF3共享意图CAS，低层state1返回Failed不自动等于双失败。重复请求不能多发helper；确认取消不占意图槽。
- 设置页直接关闭/重启按钮先执行本地 `Setting::Hide()` 的短状态锁与隐藏命令入队，再在同一渲染回调直接调用全局退场入口；不能排在配置写盘、ShellExecute 或其它业务 FIFO 后才尝试监督。`Hide()` 本身若停住，尚未进入 `SetOffSignal`，不是已受 15 秒保护的阶段。先前排队的写入继续由正常退出排空，已建立监督且超过 15 秒时按上述 durability 边界处理。

### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| owner thread / Draw3 / 设置业务 worker 卡住 | 首次正式请求在同步业务等待前尝试 Arm；成功时独立 15 秒退场，不能等隐藏回执后才 Arm |
| helper 创建或握手失败，但自身线程已建立 | `FallbackArmed` 截止强退旧进程；Restart 不能假报新进程成功 |
| 有效普通 Arm 的 helper 与自身线程均失败 | 当前线程复用原绝对截止，跳过业务清理；专用强退码，不保证 Restart 新实例 |
| Failed 前已消耗/超过原截止 | 只等剩余时间；已过期立即接管，不再加15秒 |
| 低层重复/state1/非法参数 Failed 或 UEF | 不能套用普通双失败接管前提；分别核实际意图owner/报告合同 |
| 正常提前结束 | 监督器只观察旧进程退出，不误拉起 Close；Restart 最多一个新实例 |
| 旧进程死亡延迟超过 5 秒 | Restart helper 继续等精确旧 HANDLE，不并行新旧实例 |
| 用户取消确认 / 重复点击 | 取消零退场；首次 CAS 决定意图，后续请求不改写 |
| 持久化 I/O 卡住超过 15 秒且监督已建立 | 强制结束，旧 durable 恢复点仍有效，待保存请求明确未验证/可能丢失 |

### 5. Good / Base / Bad Cases

- Good：设置页直接 Exit 的业务 worker 已被旧写盘卡住，`Hide()` 正常返回且监督建立后旧 PID 至迟约 15 秒退场，双 Drawpad 不在退场期重新显示。
- Base：正常保存/线程关闭较快，完整排空后自然退出；确认式 Restart 取消后继续运行。普通双失败用当前请求线程守原截止，未 durable 请求按用户决定可丢，不能宣称保存成功。
- Bad：先把 Close/Restart 投递到被I/O卡住的FIFO，或先等owner隐藏再Arm；Failed后继续join或重新加15秒；把外部强杀当UEF验证。

### 6. Tests Required

- 独立进程故障注入：正常 Close、Restart、helper 创建/握手失败、旧死亡延迟、重复请求、真实 RaiseException 报告/重启分别核旧PID、dump/report及唯一新PID。`launch/shutdown-supervisor-*` 中的 failed-arm 各项通过已验真的 copied-child/继承句柄调用实际 SetOffSignal；双创建/握手失败、耗6秒和已过期、父文件身份/无继承句柄拒绝均需证据。固定48B pagefile观察包只写POD再Interlocked发布，禁止在Failed接管前新增磁盘/日志等待。sentinel不替代UInk恢复，TerminateProcess不冒充UEF。
- 自建隔离 GUI/config 测设置页直接关闭/重启在旧 worker 卡住时的点击到退场；双画布 HWND/capture、设置窗口和单实例交接分别验收。无可靠 GUI 命中或 Win7 设备时记需要人工，不以无窗口套件代替。
- 最终完整 `InkeysRepo.sln Debug|ARM64` 与 Release 可得架构、相关 Headless/PptCOM；本机编译不推导 Win7 SP1+仅 KB2670838 运行通过。

### 7. Wrong vs Correct

~~~cpp
// Wrong：已确认的关闭按钮仍排在可能永久阻塞的设置业务 I/O 后面。
void QueueClose() { QueueBusiness({ SettingBusinessKind::Close }); }

// Correct：不等业务 worker 即尝试建立监督；既有命令在正常清理中排空。
void QueueClose() { ::CloseProgram(); }

// Wrong：双失败后先等业务清理，或从此处重新计15秒。
if (supervisor == ArmResult::Failed) StopProduct();
// Correct：只供首次普通owner的有效Arm双失败，沿用原始截止。
if (supervisor == ArmResult::Failed) {
    RenderPipeline::WakeForStop();
    Shutdown::EnforceFailedShutdownDeadline(intent);
}
~~~

## Scenario: 已确认 fatal 启动失败的退场顺序

### 1. Scope / Trigger

wWinMain已经确认无法继续启动（D001/D002/D003/D004/D005及窗口/Host/分页等fatal分支），或Bar首次就绪前发布B001/B002；SelectionOverlay Acquire失败的B003同属fatal，须按窗口层级失败同序清理并return 1，不得继续启动链。这里只保护已知失败后的日志/提示/清理；正常构造尚未返回的OS/driver调用及可恢复DComp→ULW不能无条件当Close。

### 2. Signatures

- `PublishFatalStartupFailure(std::uint32_t code, const wchar_t* message) noexcept`。
- 正式普通退出仍走 `SetOffSignal(1)`；Caller必须在调用helper前已知fatal的阻塞logger/消息构造前先调用它，helper首业务步骤也幂等发布。
- 私有测试（要走真实启动流程并弹出提示，不自动运行，用 `Test` 或 `Debug` 构建的产品手动执行）：`Inkeys.exe --shutdown-supervisor-tests --startup-failure-only D004|D005|D003|B002`；站点逐一审查运行，不是普通GUI故障开关。

### 3. Contracts

- `IDTLogger`使用block溢出策略，fatal日志本身可能等待。不能先error/log、等失败帧、Show或Preview.Stop，再Arm；失败红帧/提示是best-effort，保持原消息与返回码。
- D005在各失败API立即锁存首个适用错误；CreateActCtx/ActivateActCtx/LoadLibrary失败取当时GetLastError，不能CloseHandle/Arm后再取。没有LastError保证的bool/HANDLE验证helper用明确ERROR_GEN_FAILURE；不能把旧的残留线程错误伪装成本次错误。随后Arm再写日志/清理。
- 当前B001/B002均发生在Bar第一次成功完整提交前；cached width只有首次成功提交生产，FirstFrameCommitted后拒旧失败状态，因此不能凭Main两次snapshot之间就上报config.Write先行竞态。改该producer或重启协议时必须重新追证。
- copied child必须在配置/互斥/HWND前验证精确继承父HANDLE/PID/镜像文件身份、私有非reparse根/bin/EXE及独立128B POD观察包；只有有效child继续真实wWinMain。它显式跳过真实注册表自启、shortcut/DDB、SuperTop/PPT/update/全局业务线程，所有文件在私有bin，不能只靠复制目录宣称隔离。

### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| fatal前置error logger背压 | 已先接受退出/Arm，约原15秒边界不依赖logger |
| D005失败后关闭handle | 日志用此前锁存错误，不受CloseHandle/Arm覆盖 |
| Startup私有child错身份/无继承句柄 | 在产品初始化前拒绝，不落普通GUI |
| B002合成状态 | 只能证明实际Main读取失败处理，不能称自然Bar Register失败 |
| failedStart内部join/RTS/owner卡住 | 使用下述独立 FailedCleanupDeadline 合同；实际模块 hold/release 与成功 RTS 静止另验，不由启动提示 helper 外推 |

### 5. Good / Base / Bad Cases

- Good：实际wWinMain D004到达提示前gate，intent/Arm已发布，由产品自身监督结束旧HANDLE。
- Base：无挂起正常提示确认后按原返回码/清理退出；该反例尚须独立运行。
- Bad：复制EXE却仍写真实自启/快捷方式；父强杀后把测试FAIL写成产品GREEN；仅看普通Headless编译便声称所有启动分支通过。

### 6. Tests Required

独立copied child先真wWinMain旧顺序红，再同站点Arm-first绿，核site/failure/gate、intent、原deadline、自然死亡/退出码与父身份拒绝。当前Debug ARM64四指定站点已逐轮通过，这四站点普通无hold已由同一真实wWinMain按普通返回码/owned提示关闭验证；其它初始化分支、Win7及Host/Window内部真实故障cleanup仍分别留门禁。sentinel只证私有文件未覆盖，不是UInk/index恢复。

### 7. Wrong vs Correct

```cpp
// Wrong：已确定失败后仍先进入可能阻塞的logger。
logger->error("fatal"); SetOffSignal(1);
// Correct：API失败时锁存其错误，先Arm再依该快照记录。
const DWORD error = GetLastError();
SetOffSignal(1);
logger->error("fatal error={}", error);
```

## D2D/GDI present 借用资源事务合同

### 1. Scope / Trigger

当 Bar、Whiteboard 或其他 RenderPipeline 客户端从 renderer/scene 取得 raw `ID2D1DeviceContext*`、`ID2D1GdiInteropRenderTarget*` 并跨越 `BeginDraw`、GDI interop 或 `EndDraw` 使用时适用。ARM64 上资源重建更容易暴露借用指针在事务中失效的问题。

### 2. Signatures

~~~cpp
BarSurfaceRenderResult BarSurfaceScene::Render(
    ID2D1DeviceContext* deviceContext, ...);
HRESULT ID2D1GdiInteropRenderTarget::GetDC(D2D1_DC_INITIALIZE_MODE, HDC*);
HRESULT ID2D1GdiInteropRenderTarget::ReleaseDC(const RECT* update);
HRESULT ID2D1DeviceContext::EndDraw();
~~~

### 3. Contracts

- Scene/renderer 返回的 raw COM 指针是借用引用，不转移所有权。调用方必须立即用本地 `Microsoft::WRL::ComPtr` 建立本帧 lease，并持有到对应 `EndDraw` 返回。
- `BeginDraw -> Render -> GetDC -> ULW -> ReleaseDC -> EndDraw` 是一个提交事务。不得在 `GetDC` 或 ULW 成功后提前释放 context/interop，也不得因中途失败跳过 `ReleaseDC`/`EndDraw` 结算。
- 只有所有阶段成功后才推进业务 damage、viewport 与 debug 快照。红框记录业务 dirty；绿框记录实际 present union，上一帧绿框只参与下一帧擦除，不得写回业务 dirty。
- 任一阶段失败时保留请求并强制下一帧全脏；target/device 分类继续沿用 RenderPipeline 的局部重建与 device epoch 恢复规则。

### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| renderer 在调用期间替换内部 COM owner | 本地 lease 保证旧对象存活到 `EndDraw` |
| `GetDC` 失败 | 不调用 ULW；仍结算 `EndDraw`，快照不推进 |
| ULW 或 `ReleaseDC` 失败 | 完成可执行的 release/end，标记整笔事务失败 |
| `EndDraw` 返回 recreate target | 丢弃该窗口资源并全脏重试，不发布成功快照 |
| debug 绿色 present 框扩大提交范围 | 只更新 presented-frame 快照，不污染业务 dirty |

### 5. Good / Base / Bad Cases

- Good：ARM64/x64 都以局部 `ComPtr` 持有 context 与 GDI interop，所有退出分支在 lease 析构前完成 `EndDraw`。
- Base：无 debug overlay 时 present damage 等于本帧业务 damage，成功后推进两类快照。
- Bad：只保存 Scene 返回的 raw pointer，或把 `previousDebugPresentedFrames` 写成业务 `drawResult.damage`；前者可能 use-after-release，后者无法可靠擦除上一帧绿框。

### 6. Tests Required

- Headless 对纯 damage transaction 断言失败不推进、成功才推进，以及红/绿框 union 的下一帧擦除范围。
- 完整 `Debug|ARM64` 与 `Debug|x64` Solution 构建及两架构 `--no-window` 测试。
- D2D Debug Layer 与重复进入/退出需要在允许 GUI 的独立阶段验证；静态 COM lease 审计不能替代运行时 layer 输出。

### 7. Wrong vs Correct

~~~cpp
// Wrong：raw pointer 的所有者可能在 EndDraw 前重建。
auto* context = renderer.DeviceContext();
context->BeginDraw();
RenderAndPresent(context);
context->EndDraw();

// Correct：本帧持有借用对象，事务结算后再释放 lease。
Microsoft::WRL::ComPtr<ID2D1DeviceContext> context = renderer.DeviceContext();
Microsoft::WRL::ComPtr<ID2D1GdiInteropRenderTarget> interop = renderer.GdiInterop();
context->BeginDraw();
RenderAndPresent(context.Get(), interop.Get());
const HRESULT endDrawResult = context->EndDraw();
~~~

## 待确认风险（不是已确认缺陷）

- `D2DShutdown`：`IdtD2DPreparation.cpp` 有声明/定义，但全仓静态搜索未找到调用。需确认是否有意依赖进程退出，影响未来 Codex 是否可以复用或调整 D2D 生命周期。
- detached workers：墨迹、Bar、PPT 等处可见 detached thread，且部分配有 `offSignal`/状态等待。需确认官方退出保证，影响涉及捕获对象、全局资源和快速退出的修改边界。
- 主退出等待：`IdtMain.cpp` 对选定线程状态有等待与超时逻辑；本轮没有运行验证，不能称为死锁或遗漏。
- 日志政策：代码已有 7 天/10 MiB 清理行为，但它是否是正式保留要求、是否需要隐私/导出/崩溃上传约束仍待维护者确认。

## 首发更新与崩溃处理边界（2026-09-27）

- 首次发布沿用用户确认的 HTTP/HTTPS 更新策略：先尝试 HTTPS，失败时允许同源 HTTP 回退，合法显式端口（1..65535）保留；HTTPS 链仍须验证证书与主机名。每一跳验证 scheme、host、路径与跳转次数，远端 `representation`、安装器相对路径、哈希格式和 JSON/ZIP 大小在文件操作前校验。HTTP 与同源哈希不提供发布者身份认证，现阶段作为用户明确接受的剩余风险记录，不把它误记为已修复的安全边界。ZIP 只能向本次创建的 staging 目标提取指定 EXE，不能将归档 entry 名直接交给落盘 API，也不能递归清理未知用户文件。
- 从同一远端 JSON 取得的 MD5/SHA-256 只证明下载结果与该 JSON 一致，不构成发布者身份认证。当前源侧签名/发布公钥和 CDN host allowlist 仍未定；实现运输与路径修补不自动升级为完整供应链验收。启动 update.json 的两阶段解析和旧程序替换还须验证磁盘满/权限错误下旧 EXE 保持可启动。
- `SetUnhandledExceptionFilter` 的返回值是**前一个**过滤器，可合法为 `nullptr`；是否已安装必须另记。`CloseProgram`/`RestartProgram` 正常清理前无条件恢复前一个值（包括空值）。崩溃路径只保证尽力写 dump/报告与尝试拉起，不在受损进程里同步走业务保存或无限等待；进程内第二次异常不得重复创建子进程，`-CrashTry` 的启动循环要有有限抑制窗口。
- Desktop/PPT 已提交 UInk 与索引的可读性、自动重启创建新进程、新进程完成初始化、画面恢复分别记录。当前跨进程可见墨迹恢复仍受功能 gate 约束，不因存在自动保存就宣称已支持。真实未处理异常与外部强杀分别验收，Win7 SP1+仅 KB2670838 的结果不得由 Win11 ARM64 编译推导。

## 已知初始化失败的清理寿命合同（2026-09-30）

### 1. Scope / Trigger

Window Service、Draw3 Host/RTS/透明 presenter 的外层可观察 bool/catch 已确定启动失败，随后可能阻塞日志、rollback、Stop 或 owner join。普通 cold start、未返回的 OS/COM/driver API、内层先日志和异常展开不自动被该合同覆盖，不宣称所有 API 首错起均有期限。

### 2. Signatures

- 普通头 Helper/FailedCleanupDeadline.h：FailedCleanupDeadline::PrepareOrFatal/Signal/CompleteOrFatal；FailedCleanupSignal::BeginKnownFailure(inheritedGraceDeadline)/FailUnprovenProducerStop。
- publisher 固定为进程寿命 ULONGLONG(*)() noexcept。PublishFatalFailedCleanupNoWait 只做意图 CAS、原子关门/offSignal、WakeForStop 和取已有更早 ordinary tick；不得 Arm、日志、业务锁、文件、COM、分配或新线程。运行期（`Fatal::RuntimeArmed()`）且教学安全模式不是“直接退出”、未处于崩溃拉起 5 分钟抑制、意图槽为 0 时，改为只 `Fatal::Report(KnownFailureCleanup)` 并返回已有 tick，不抢 Close；由看门狗线程走 UEF 抢 CrashRestart（见“教学安全模式致命路径合同”）。

### 3. Contracts

- 管理 owner 串行 Prepare/Complete；跨线程按值传 owning Signal，共享 State/wake 持有到最后强引用。Dormant monitor 无限事件等待，无正常初始化倒计时。首次已知失败 CAS 发布同一绝对 grace=tick+15000；重复 Begin 不延长，下一普通初始化须在旧取消和实际 monitor join 后建立新 scope。
- monitor 或 Complete 以同一64位原子状态竞争 Cancelled/Expired并保留原 tick。到 grace 仍未清理时进入不可恢复 fatal，截止为原 grace+15000；已有普通 Close/Restart/UEF 截止更早时只缩短。用户接受普通结束/重启仍独立守原15秒，不因 failed cleanup 再加 grace。
- OOM/event/thread/wait、真实 monitor join 超过1000ms 或 producer stop 无法证明时 noreturn 接管，保留尚活 Host/plugin/coordinator/HWND/事件到进程死亡；不 TerminateThread、不 detach、不继续新代、不借业务正常退出恢复损坏状态。
- Window required callback/class/create/bind/group/catch 的已知失败先 Begin，再日志/promise/rollback/join。Host 启动 false/catch 先 Begin，再握手/RTS清理/GPU释放；启动 options 按值向其 owner 保活。
- 每个 presenter startup mode 的可恢复失败有局部 Dormant scope，实际失败后跨 ReleaseAttempt 和 fallback log；最后/required mode 向 outer 继承原 tick。成功及已清理可恢复失败都真 Complete 后才能下一模式，Recover/Resize/Present 不混入 startup timer。FLIP/HW-WARP/DComp→ULW/两DWM禁用不变。
- Main 首 Host 失败 scope 继续跨原 warn、StopProduct 和旧 Window.StopAndJoin，真 Complete 后且意图为空才开始新 Window/ULW scope。旧 Cancelled Signal 不会重新激活新代。
- RTS Disable返回FAILED时，沿原失败截止核实get_Enabled：仅成功读回明确FALSE可继续清理；仍启用/状态未知且plugin已加入，或Remove失败时，在CloseAll/Release/清coordinator前FailUnprovenProducerStop，不以是否存在publisher放宽。临时removedPlugin引用保留，callback gate关闭与实际drain仍必需；成功停采不代替在途callback或其它窗口producer排空，Reset时序仍须真实交错证据。
- RTS扩展/基础X/Y可恢复尝试使用独立scope，清理及日志后真实Complete/join，成功恢复Host signal；不能把旧失败deadline带入健康后端。callback关闭位/在途数同原子，等待最后lease的event通知；候选输入不发布Down。鼠标后端另由owner确认停止/终态/捕获释放，不能用RTS Shutdown冒充；详见input-and-ink的回退合同。

### 4. Validation & Error Matrix

| 情形 | 必须行为/证据边界 |
| --- | --- |
| 正常未失败初始化超过15秒 | Dormant 不自行终止 |
| Cancel 赢且旧 Begin 已赢 CAS 尚未 wake | owning State保活，旧Signal只能0；所有测试producer放行join后撤门 |
| Expired 已赢/截止已过而 Complete 到达 | 不返回下一代，按原tick fatal |
| 更早 accepted Close/Restart | failed cleanup 只取更早绝对截止 |
| RTS stop失败 | 不释放可能被callback借用的资源，不进入新代 |
| 内部driver调用未返回 | 不以外层接口存在声称有界；记录未覆盖 |

### 5. Good / Base / Bad Cases

Good：旧 Host/Window 真清理和 monitor 真取消后新 ULW 能成功呈现，超过旧 grace 仍可接受新一笔。Base：普通初始化/正常退出沿原路径。Bad：scope 用栈裸指针跨线程、仅 running=false就撤资源、join失败继续、将父测试kill或sentinel完整称产品恢复通过。

### 6. Tests Required

`launch/shutdown-cleanup-*` 的十个 primitive 覆盖expiry/allocation/monitor/join/ordinary/cancel/dormant/earlier/begin-cancel/expiry-cancel，Debug实际红→绿及精确继承身份负例；它永不进入正常wWinMain，不能替代真实Host/Window/RTS故障、正常Main ULW重建、Armed render/save及fresh UInk读者。后三类、Release三架构与Win7分别记结果。私有事件默认空，借用到真实join或死亡；只能在验真隔离child设置。

### 7. Wrong vs Correct

~~~cpp
// 错：已失败的 logger/join 在保护建立前，可永远阻塞。
LogFailure(); JoinOwner(); failure.BeginKnownFailure();
// 对：共同原 tick 跨全部该次已知失败清理，真结束后才取消。
(void)failure.BeginKnownFailure(); LogFailure(); JoinOwner(); scope.CompleteOrFatal();
~~~

## 模态弹窗归属与已确认业务（2026-10-25）

- 自绘 MessageBox 隐藏时保留 owner 的 topmost band、Z序与可见性；只有无owner的独立故障框先退出topmost。隐藏/退band均使用SWP_NOOWNERZORDER，不能把owned弹窗设为HWND_NOTOPMOST而连带降低设置/主栏链。由弹窗UI线程先恢复本框禁用的owner enabled，在前台仍属于本框时恢复可激活owner的同band顺序和前台，再隐藏；调用线程保留幂等enabled兜底和销毁前回收屏障。[SetWindowPos官方语义](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-setwindowpos)。
- EnableWindow(owner,FALSE)会发WM_CANCELMODE；这是模态输入交接，不能撤销用户随后明确确认的业务。主按钮右键退出的OK校验与CloseProgram提交在同一已接纳业务请求内执行；指针等待协程可以先取消/销毁，生命周期stop token与offSignal仍必须拦截退出。Cancel、X、失败和取消不启动退场监督。[EnableWindow官方语义](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-enablewindow)。
- 无HWND回归调用实际隐藏操作模板检查owner/ownerless与topmost组合；生产交互探针通过真实FIFO、协程和mailbox的WM_CANCELMODE取消等待，再完成模拟确认，核对一次提交/非OK拒绝/生命周期取消。关闭动作以计数器替身验证，不能在测试中真实关闭进程。
- 完整Debug|ARM64 Solution、--no-window及初始化前app/bar-input-worker；不启动GUI/隐藏HWND时，不声称已完成实际桌面Z序或弹窗点击验收。

- 2026-10-25实机反馈证明仅保留band不足：不能先隐藏活动弹窗，再由后台线程按旧ownerWasForeground快照补前台。关闭时按弹窗实际前台归属判断；不显示/还原已隐藏或最小化owner，不激活WS_EX_NOACTIVATE窗口，用户已切走或生命周期取消时不抢焦点。操作序列回归明确要求Enable→Foreground→Hide，不以最终enabled正确代替中途焦点未落到下层的证明。

## Scenario: 正常退出分阶段诊断（2026-11-01）

### 1. Scope / Trigger

用户正常菜单/设置退出却由15秒监督兜底终止时，先定位阶段，不凭0xE1430016推断helper创建失败或COM泄漏。该退出码只说明fallback截止触发；主函数末尾日志缺失也不能证明卡在某个join。

### 2. Signatures

- 开关沿用进程启动 `INKEYS_PPT_PERF=1`，默认关闭。
- `Scripts/Start-ShutdownDiagnostic.cmd` 默认20轮；对应PS1支持 `-Rounds 1..100`、`-PromptForNotes`、互斥的 `-PrepareOnly` / `-SelfTest`。前者不启动进程，后者仅固定两轮无窗口模拟child。
- native独立前缀 `[ShutdownTrace] v=1 source=native pid tid qpc frequency span event=begin|end stage result error`；`Inkeys::Shutdown::ProgressTrace`复用公开PptPerf POD/Recorder core，但有独立跨TU inline Recorder/序号与formatter/rawstderr，不动导航TLS。
- managed沿用PptPerf协议，阶段为`shutdown-managed-finally/mailbox-stop/retired-events/retired-event-retry/retired-event-wait`及`cleanup-final/cleanup-rebind`，子项`cleanup-invalidate/annotation-reset/unbind/event-deactivate/event-disconnect/event-retire/release-window/release-presentation/release-application/reset-roots/reset-pages/message-before/message-after`，各词使用完整shutdown-或cleanup-前缀。

### 3. Contracts

- 在正常wWinMain所有早期模式返回后、owner线程启动前WarmUp Recorder，不输出或取时钟。Arm前只能通过已准备的constinit原子指针捕获POD；未预热路径不初始化静态对象，返回空stamp。
- 接纳意图、BeginShutdown、Arm和发布信号的数值暂存；Arm与GetLastError紧邻，Failed原不返回截止接管先于全部输出。Arm返回且原失败守护之后才输出缓冲记录；不得为了观察削弱“先独立监督”合同。
- Arm若永不返回，前段没有持久化marker是明确限制；不通过新的日志等待/IPC/退出码/延长超时绕过。原退出顺序、join条件/次数、15秒截止和helper策略均保持。
- LastErrorGuard只分别保护诊断构造/析构或一次捕获/输出当刻，不能跨整个业务操作恢复旧错误码；业务内设定B后，诊断析构仍须保留B。默认关闭不格式化/读QPC，首次环境读取与静态准备也保持错误码。
- 仅原生stderr小型数字输出，不依赖可能已停用的IDTLogger，不创建可见控制台，不关闭借用标准句柄。输出失败不抛、不增加COM/窗口查询。
- native阶段覆盖set-off、main-shutdown及原join/组件/COM卸载、PPTLinkage/info/PptShutdown/原GetPptState等待与服务槽reset；managed只包原finally、事件断连/退役和window→presentation→application逐笔释放，actualdynamic、借用/转移、IErrorInfo与所有finally保持，无GC/FinalRelease。
- stage end只说明被包裹步骤返回，不说明进程已正常退出。必须同时核对采集manifest exit_code/exitstatus；日志缺失或未结束只能作为定位证据，不据此自动归因某资源。
- 逐轮采集并行排空stdout/stderr，先记录精确进程退出观测QPC，再有界等待流排空和离线分析；关闭耗时从该PID首个set-off开始，不等于点击时刻/程序总生命周期。main-shutdown结束后至观测退出的间隔不能直接当成某个析构或PPT阻塞。
- 进程守卫只包括归一化后本安装目录及精确installer子目录；其他worktree/类似前缀排除，空/不可读/非完全限定路径按unknown阻止启动。采集器不关闭现有进程，不改永久环境/配置，版本变化、后继实例或无关闭marker会保留本轮并停止衔接。
- 每轮保留原始流/manifest/native快照，会话更新summary.json/csv；以namespace+PID+span及QPC配对，缺段/逆序/频率不符显式标不完整，managed final可略早于native Capture且须按窗口重叠归因，旧rebind不冒充退出。原始历史记录不为修正守卫误判而改写。

### 4. Validation & Error Matrix

| 条件 | 要求 |
| --- | --- |
| 开关关闭/未预热Arm前 | 无格式化/QPC/输出/冷静态初始化，不延后监督建立 |
| 业务调用设置新LastError | 诊断前后保存该新值，不恢复业务前旧值 |
| sink抛错/标准错误句柄无效 | 不穿透业务或改变错误码，缺记录不冒充完成 |
| managed CP busy/永久拒绝 | 原退役lease/重试/返回保持，不能为日志强制释放 |
| 退出码E1430016 | 退出验收失败，分别查最后native/managed阶段，不推断helper或GC |
| 其他安装目录的同名进程 | 不阻断本目录采集；未知路径仍保守阻止启动 |
| 无set-off或进程观察句柄丢失 | 耗时/退出码未知，不能以0或shell成功冒充 |

### 5. Good / Base / Bad Cases

- Good：先Arm，后写阶段；同一次正常退出可区分main-join-ppt、Setting/Window/RP或cleanup-event-disconnect等未返回区间。
- Base：Arm前无法安全写出的数据只在返回后回放，QPC仍是实际时刻。
- Bad：在SetOffSignal首次接纳后先写文件、用一个Scope生命周期LastErrorGuard抹掉业务错误、将main-shutdown end当exit0或改长超时掩盖卡住。

### 6. Tests Required

Native无窗口helper覆盖cold flag/Recorder准备、未预热空capture、禁用零clock/sink、嵌套/异常闭合、原始错误A→业务B→析构仍B、throwingsink/invalidstderr；原PPT定向回归须通过。Managed final/rebind与servicefinally、CP成功/busy/保留lease、六种trace on/off原操作/释放/状态等价、throwingwriter/IErrorInfo/配对。完整Debug|ARM64、TLB/内嵌DLL核对、PrepareOnly无GUI不改配置；真实正常退出另由用户同一路径复测。

采集器 `-SelfTest` 覆盖14个目录范围正负例、首轮非零后第二轮继续、双路大输出、恰好两轮、PID/namespace/QPC/managed-final异常配对；PowerShell7运行与5.1语法分开验，不绕过Restricted执行策略。采集器或文档单独改动不要求重建C++，产品改动仍按原solution入口验证。

### 7. Wrong vs Correct

- Wrong：为定位Arm先输出begin，或借新诊断改变15秒超时以让采集显示exit0。
- Correct：预热后的POD捕获先留内存，原监督返回后输出，依原退出码和完整阶段链判断。

## Scenario: 隐藏设置会话退出时先停帧再排空（2026-11-05）

### 1. Scope / Trigger

从白板或其他界面退出时，设置窗口即使隐藏也有常驻会话。`main-setting` 未返回并触发15秒兜底时，须检查最终清理与待处理 Settings 帧的先后关系，不能仅因操作来自白板而归因墨迹保存。

### 2. Signatures

`Inkeys::UI::Setting::Shutdown() noexcept`、`Scheduler::Unregister(Client::Settings)`、`PostControl(ControlTask)`、`DrainSettingSessionOnRenderThread()`。

### 3. Contracts

- 最终会话清理投递前，先注销 Settings 帧回调并等待在途回调返回；注销后到达的 Hide/业务完成请求不能重新创建 resident。
- ImGui/D3D/草稿提交及协程销毁仍在渲染线程执行；主线程等待实际排空，再停止并排空业务 FIFO。共享调度器在此期间保持运行，不能把注销客户端当作停止整个管线。
- 不得在等待 `settingSessionDrained` 之后才注销回调：调度器先执行 control，随后仍可执行同批待处理帧；重建会话会将该布尔量重新置为 false，使主线程永久等待。
- 不得直接以 `!settingInitialized` 拦截首帧；Initialize 本来就要等首帧预热成功后才发布 initialized。原15秒监督和探针保持，不以增加超时掩盖竞态。

### 4. Validation & Error Matrix

| 条件 | 必须结果 |
| --- | --- |
| 最终清理后仍有 Settings 请求 | 不再进入帧回调，不重建会话，drained 不回到 false |
| Settings 回调正在执行 | 先等待该回调完成，再投递最终清理 |
| 隐藏且调度器空闲 | control 仍能唤醒并完成排空，不要求创建可见窗口 |

### 5. Good / Base / Bad Cases

Good：先停 Settings 帧再清常驻资源；Base：正常初始化和隐藏缓存保留；Bad：清理通知完成后，迟到帧又将 drained 置回 false。

### 6. Tests Required

`app/setting-business-cancellation` 覆盖真实 Scheduler/SessionState 的迟到请求与在途帧排空；旧顺序负例必须能重建 resident，生产顺序必须阻止重建。门和 sentinel 强制交错，不靠重复运行或固定 sleep 猜时序。完整 Debug|ARM64 Solution 及相关无窗口回归通过后，由用户复测白板退出；无窗口回归不替代实机退出验收。

### 7. Wrong vs Correct

Wrong：PostControl(final drain) → wait(drained) → Unregister(Settings)。
Correct：Unregister(Settings) 并排空在途帧 → PostControl(final drain) → wait(drained) → 业务 FIFO Stop。

## Scenario: 教学安全模式致命路径统一重启（C1.6a，2026-11-26）

> 2026-12-03：Freeze 窗口已在第 3 步 S4d 删除，`FailureSlot::Freeze`、`Reason::FreezeFailures`（`ThreadHang` 仍为 6）与 `SubmitFreezeSurface` 随之删除；本场景中涉及 Freeze 呈现失败分支与 `SubmitFreezeSurface` 的内容仅作历史记录，现行合同见 [canvas-freeze-boundaries.md](canvas-freeze-boundaries.md) 的“删除 Freeze 窗口后的窗口结构与定格”。

### 1. Scope / Trigger

设置“教学安全模式 → 崩溃处理方式”三档（`Application.TeachingSafetyMode`：0 提示并重启默认、1 静默重启、2 直接退出；越界回 0）对两类路径都生效：Windows 崩溃回调（UEF），以及软件内致命错误与卡死。修改 UEF、CRT 回调、`Helper/Helper.Fatal.*`、UI3 调度器或 Draw3 `Run` 的等待/工作单元、任何 UI3 客户端或 Draw3/Freeze 的呈现失败分支时适用。只做进程内拦截：`__fastfail`、栈溢出、堆损坏、被强制结束不保证重启（墨迹由 C1.6b 的非正常结束恢复兜底）。

### 2. Signatures

- `Helper/Helper.Fatal.h`（普通头，不 include `<Windows.h>`）：`Report(Reason, detail)`、`[[noreturn]] RaiseNow(Reason, detail)`、`Beat/Idle(Slot)`、`RecordFailure/RecordSuccess/ClearFailure(FailureSlot)`、`StartWatchdog/StopWatchdog/RuntimeArmed`、`RegisterCrashCore`、`ClaimCrashHandling() -> CrashClaim{First,OtherThread,SameThread}`、`InstallCrtHandlers/RestoreCrtHandlers`；纯函数 `Detail::EvaluateWatchdog(WatchdogInput)`。
- 异常码 `0xE1430100`，参数 `[0]=Reason`、`[1]=detail`；崩溃报告写 `InkeysFatalReason: <名>`。提示建窗超时退出码 `0xE1430101`。
- `MessageBox::Request::interactiveEvent`：首帧揭示（或进入系统回退框）时 `SetEvent`。
- `SubmitFreezeSurface(hwnd, info, whiteboardOwner, bool* apiFailed = nullptr)`：区分 ULW 真实失败与白板接管拒绝。

### 3. Contracts

- 所有触发都汇入同一 UEF 处理核心：`RaiseNow` 合成异常记录后直接调用已注册的核心，返回后 `TerminateProcess`；不靠 `RaiseException` 穿过 C++ 帧（`noexcept` 帧会转 terminate）。核心未注册（未安装/正常退出已撤销）直接结束；意图槽为 Close/Restart 时挂起，交给退出 owner 的 15 秒监督；另一线程已接管时挂起。
- UEF 入口先 `ClaimCrashHandling`：其他线程挂起由首个处理者结束进程，同线程递归返回 `CONTINUE_SEARCH`。三档都返回 `EXECUTE_HANDLER`，不交给 WER。提示档 `Show()` 返回 `Ok` 或 `Failed` 都重启。
- 提示档：报告截止撤销后另建 15 秒建窗截止线程（确认就绪后才 `Show`，建立失败直接按提示失败处理）；崩溃提示禁用系统回退框；截止线程与提示返回用单次 CAS 裁决，输家不得结束进程。
- `CrashHandler::Initialize` 先 `RegisterCrashCore` 再装 CRT（`SIGABRT` 覆盖 `std::terminate`、invalid parameter、purecall，`_set_abort_behavior(0, _WRITE_ABORT_MSG|_CALL_REPORTFAULT)`）；`Shutdown` 先注销核心与还原 CRT，再恢复旧 UEF。`SIGABRT` 处理器入口立即重装。
- 看门狗：启动门禁完成后启动，500 ms 周期；意图槽非 0、UEF 已接管、附加调试器时不触发；触发前重新取样复验同一原因。计时用 `QueryUnbiasedInterruptTime`（不含睡眠）。
- 卡死 = 单个工作单元 ≥ 15 s 无进展：每开始一个工作单元 `Beat`，只在真正空闲等待前 `Idle`。UI3：循环顶、每个控制任务、等待返回、帧节拍后、每个客户端回调前 Beat，`wakeEvent` 等待前 Idle。Draw3：`Run` 循环顶与 `processCommandAndReconcile` 入口 Beat，空闲分支 `BeginIdle` 后 Idle，Host 在 `Run()` 返回后 Beat。
- 持续失败 = 首次失败 ≥ 10 s 且最近一次失败在 5 s 内：只在客户端真实 API 失败分支记录，调度器 `Retry`（延期、退避、等回执、遮挡、owner 竞争）不算；共享设备丢失只计 `UiDeviceRecovery`；成功必须是真实提交（Settings 只认 `S_OK`，Draw3 以 `CommittedPresentCount()` 推进为证，PageControl 要 `pixelsSubmitted`）；隐藏/注销/退休时 `ClearFailure`。四个翻页表面各有一槽。分支清单见 C1.6a `implement.md` 附录。
- Draw3 运行期意外停止（`RuntimeArmed()` 后）：主循环直接 `RaiseNow(Draw3Stopped)`，不得先 `SetOffSignal(1)`；启动期仍走原受控退出。
- 运行期已知失败强退：见上节 publisher 规则；UEF 遇 `KnownFailureCleanup` 把提示档按静默重启处理。

### 4. Validation & Error Matrix

| 条件 | 结果 |
|---|---|
| 工作单元 14.9 s / 15 s | 不触发 / `ThreadHang` |
| 失败 9.9 s 后成功 / 持续 10 s 且 5 s 内仍失败 / 最近失败超过 5 s | 清零 / 触发 / 不触发 |
| 意图槽非 0、UEF 已接管、调试器 | 不触发 |
| 崩溃拉起后 5 分钟内 | 不再自动拉起；UEF 照常写报告、dump 与 Critical 日志。“提示”档改为“是否重启”（是/否，建窗超时按否），其他档直接退出；强退链不拉起 |
| 崩溃提示的层级 | 显示前 `Window::Service::SuspendTopmostRefresh()`（只写原子量）；提示框无所有者，MessageBox 对无所有者置顶框每 500 ms 重新置顶。不挂所有者链（所有者线程可能卡住） |
| 提示框 15 s 内未可交互 | 按提示失败重启 |

### 5. Tests Required

- `platform/fatal-watchdog`（判定边界与原子状态）。
- `launch/shutdown-fatal-entry-*`：8 个入口（主线程 RaiseNow、看门狗报告、15 s 卡死、abort、worker terminate、noexcept 违约、invalid parameter、purecall）各自写报告与 dump 并只重启一次。`launch/shutdown-supervisor-*`、`launch/shutdown-cleanup-*` 与 `app/crash-filter` 不得回归。发布版不含这些自检。
- 实机：调试页三个按钮 × 三档；5 分钟内二次触发：提示档出现“是否重启”，其他档不拉起，均有崩溃报告；无调试器。

### 6. Wrong vs Correct

- Wrong：调度器把 `Retry` 当失败计数（设置窗口被遮挡会一直 Retry）。Correct：只在客户端真实 API 失败分支记录。
- Wrong：Draw3 停止时先 `SetOffSignal(1)` 再交给 UEF（Close 先占意图槽，永远无法重启）。Correct：直接 `RaiseNow(Draw3Stopped)`。
- Wrong：在 UI3 调度线程上同步弹确认框（等待本身被判卡死）。Correct：确认框放到业务 worker。
