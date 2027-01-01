# COM Contract and Lifecycle

本页以 `【直接确认】`、`【合理推断】`、`【待确认】` 和 `【历史/兼容】` 区分源码事实、修改约束和未验证风险。

## 接口事实

`【直接确认】` `PptCOM/PptCOM.cs` 声明 `[ComVisible(true)]` 的 `IPptCOMServer`，接口类型为 `InterfaceIsIUnknown`，由 `PptCOMServer` 实现。按源码声明顺序，方法为：

1. `Initialization(int* TotalPage, int* CurrentPage, int* OffSignal)`；
2. `CheckCOM()`；
3. `PptComService()`；
4. `SlideNameIndex()`；
5. `GetPptHwnd()`；
6. `GetSlideShowAnnotationTool()`；
7. `ExitSlideShowAnnotationTool()`；
8. `NextSlideShow(bool check)`；
9. `PreviousSlideShow()`；
10. `EndSlideShow()`；
11. `ViewSlideShow()`；
12. `ActivateSildeShowWindow()`；
13. `SetConsoleOutputEnabled(bool enabled)`；
14. `GetPresentationDescriptor()`。

`【直接确认】`（2026-11-16）日志扩展接口 `IPptCOMLogging`（独立 GUID、`InterfaceIsIUnknown`，由 `PptCOMServer` 实现，native 以 `QueryInterface` 取得）只有一个方法 `void SetLogCallback(long callback)`：参数为原生函数指针的 Int64 值，`0` 表示撤销。C# `ManagedLog` 用非泛型 `Marshal.GetDelegateForFunctionPointer(IntPtr, Type)`（.NET 4.0 可用）包装 `Inkeys/IdtPlug-in.cpp::PptComLogCallback(int level, int module, const wchar_t* text, int length)`（`__stdcall`），记录进入 C++ 统一日志的唯一写线程。共享常量：`level` 0..4 = Debug/Info/Warn/Error/Critical；`module` 低 8 位为托管模块号（0=PptCOM），`0x100` 位表示 PptCOM 调试通道记录（不受日志等级过滤）。native 在创建 PptCOM 并 `SetConsoleOutputEnabled` 后注册，在释放 PptCOM 前撤销；QueryInterface 失败只记 Warn，不影响联动。

> **Warning**：不要用 `IntPtr` 作为跨 COM 传递指针的参数类型。TlbExp 对 AnyCPU 程序集把 `IntPtr` 导出为 32 位 `long`，64 位进程的函数地址会被截断。改用 Int64，C# 侧按 `IntPtr.Size` 构造：32 位进程须 `new IntPtr(unchecked((int)pointer))`，否则 LargeAddressAware 的高地址经零扩展后 `new IntPtr(long)` 会溢出，回调被静默清空。

`【历史/兼容】` `ActivateSildeShowWindow` 的拼写已进入 COM 接口和 native 调用点；它不是新命名范例，也不能在无兼容计划时直接改名。

`【直接确认】` `PptCOM.csproj` 构建后调用 `TlbExp.exe` 生成 `PptCOM.tlb`；`Inkeys/IdtPlug-in.cpp` 通过 `#import "PptCOM.tlb"` 使用 `IPptCOMServerPtr`。因此接口变更会跨越 C#、TLB、native 调用和部署产物。

## Scenario: 纯值 Presentation descriptor 与 COM 所有权

### 1. Scope / Trigger

修改 PPT 文稿/页身份、SlideID 拓扑、PowerPoint/WPS dynamic 访问、descriptor 缓存、binding 恢复或 native 解析时必须应用本合同。目标是在不向 native 暴露 RCW 的前提下，为 Draw3 提供文稿、当前页和完整页拓扑的同一次快照。

### 2. Signatures

~~~csharp
// IPptCOMServer 的最后一个方法；既有 GUID 与前 13 个方法顺序不变。
string GetPresentationDescriptor();

PresentationDescriptorValue PresentationDescriptorReader.Read(
    object application, object presentation, object slideShowWindow,
    long bindingRevision);
~~~

JSON schema version 1 恰含 `schemaVersion/provider/status/fullName/presentationName/applicationProcessId/slideShowHwnd/currentPage/totalPage/currentSlideId/slideIds/bindingRevision` 12 个字段；只允许 string、数值、nullable int 和 `int[]` 进入缓存。

### 3. Contracts

- `GetPresentationDescriptor()` 把短锁 clone 与锁外 `JavaScriptSerializer` 都放在异常边界内；失败使用手写 Unavailable JSON 兜底。它不访问 Office、不返回 dynamic/RCW，也不得持锁调 COM。
- 只有既有 `PptComService` owner 读取 COM 图、执行业务命令（Next/Previous 例外见下条）、重绑及释放；公开getter只读纯值。event只推进轻量代次/唤醒（换页事件另发布纯值同场待定，见 [native-session-ui3.md](native-session-ui3.md)），不以借用事件参数覆盖长期root。稳定复核与busy恢复重试分开；短暂失败可以保留同场旧画面，但页不确定时暂停写入，不能把旧stable当新页Valid。
- `【直接确认】`（2026-12-15）**Next/Previous 直连例外**：`NextSlideShow`/`PreviousSlideShow` 在调用线程（native PPT 业务线程）直接执行，不进 owner 邮箱、不等 owner 的观察与维护。先 `Capture` 并只核对 `Matches(session)`，不因同场换页推进的 generation 作废；再在 `lock (rootGate)` 内**复核一次场次**并借用 owner 持有的放映窗口 root（为空即返回，借用 root 不释放），具名取得 `View`、`Invoke Next/Previous`，在 `finally` 中恰好释放 `View` 一次；锁内不做其他 COM 读取。busy/断连/异常只记诊断，不重试、不换访问方式；成功后锁外置观察提示并唤醒 owner。`NextSlideShow(bool check)` 的 `check` 只为 ABI 保留并被忽略。
- owner 替换或释放该放映窗口 root 时必须持同一把 `rootGate`：`FullCleanup` 的 root 释放与字段清空、Observe 的 Count=0 退役、换窗安装；锁内只做纯值提交、字段赋值与释放。Observe 的两处提交把 `ObserveWindow`（场次推进）与窗口清空/替换放在**同一次** `rootGate` 内，保证直连锁内复核通过时窗口一定属于该场次。锁顺序固定为 `rootGate` → 会话缓存 gate（直连与 owner 提交相同），事件回调只取会话 gate，`FullCleanup` 先失效 binding 再取 `rootGate`；不得在持会话 gate 时再取 `rootGate`。owner 自身的观察读取不加锁（业务线程与 owner 均为 MTA，同一 RCW 并发调用由 Office 端串行；不得把业务线程改为 STA）。直连卡在 Office 调用时，owner 清理随之等待，同一业务队列的后续命令也会等待，与 owner 自身卡在 Office 调用中的暴露相同，不能用本地超时撤销。ExitShow、ExitAnnotation、View、Activate 仍只经 owner 邮箱。
- `【直接确认】`（2026-12-16 三轮实测）Office 播放动画时，owner 的任何调用（观察、描述符、ROT、批注）只要与直连 `View.Next` 同时进行，都可能把这次 `Next` 拖到 0.2–1.1 s。`Next` 开始时 owner 空闲：0/132 次超过 200 ms；owner 有调用在进行：22/406 次超过 200 ms。只去掉每步观察无效；owner 完全静默可消除停顿，但当前实现下每步 `Next` 升至约 54 ms，页面确认也会推迟。新增连续翻页期间的 owner 调用前须评估这一影响。数据见归档任务 `12-16-ppt-longpress-next-stall-experiment` 的 `research/experiment-result.md`。
- 常规文稿/页/拓扑属性、集合和命令必须由生产 C# `dynamic` 访问；字符串 accessor 只是测试/分派边界，不能以 `InvokeMember` 充当 dynamic。只有逐成员有证据说明 dynamic 无法实现的能力才允许包装例外；busy 不触发另一访问方式重复执行有副作用命令。
- `【直接确认】`（2026-12-16 用户裁定）**为什么用 dynamic**：dynamic 是为 COM 注册损坏、PIA 类型化接口/反射无法使用时准备的，COM 完好时同样适用。目前即使 COM 损坏，也拿不到事件绑定与 HWND，所以这条后备路径并不完整。已知代价：dynamic 读 View 与直连 `View.Next` 并发时，会引发停顿（见上方 2026-12-16 实测条及任务 `12-16-ppt-longpress-owner-yield` 的 `research/slowdown-experiment.md`）。**近期不把 dynamic 换成反射或类型化访问**；等将来 PPT COM 插件化、多线程化以后，再同时提供 dynamic 与 interop（类型化/反射）两种访问方式。
- **HWND 标量例外**：用户确认历史测试中 dynamic 无法取得 HWND，PIA 元数据亦标为 FRestricted；沿用借用的类型接口标量读取，不要求普通 dynamic 前置重试。读不到时按下方“标题识别”查找；前台窗口不足以证明身份。借用窗口 RCW 不额外释放；未知窗口不阻断已确认COM场次的对象定向基础控制和页级墨迹。
- 断开判定（2027-01-01，WPS 12.1.0.29670 实测）：放映软件被强制结束后，首次调用返回 `800706BE`，之后持续返回 `800706BA`。`800706BA` 表示本机服务进程已不在，`IsDisconnectedComObject` 与事件解绑均按断开处理；`800706BE` 只说明单次调用失败，仍为 Unknown。`Application.HWND` 在首场放映后可能失效，不能用作进程锚点。
- 无句柄复测：仅进程环境变量 `INKEYS_PPT_FORCE_WINDOWLESS=1` 时 `ResolveSlideShowHwnd` 返回 0，其余读取和命令不变，用来在有句柄的软件上复现“取不到放映窗口”。
- application、active presentation 和 slide-show window 由 service owner 长期持有，reader/类型标量包装只借用，reader 不释放。`View`、`View.Slide`、`Slides` 及每个 `Slides.Item(i)` 是本次获取的 temporary；必须在 `finally` 按子到父每次恰好 `ReleaseComObject` 一次，不得 `foreach`、链式 COM 属性或 temporary `FinalReleaseComObject`。
- 禁止通过 `xx.yy.zz` 跨过中间 COM 对象；必须分别取得具名 `a = xx.yy`、`b = a.zz`，并在 `finally` 中先释放 b 再释放 a。不能因访问最终为标量就省略中间对象的显式释放。
- 每次ROT/COM对象返回都是独立acquisition，即使同identity也须单次释放或明确转移；managed赋值/as/cast只是alias。去重列表不得再次释放已释放/转移的同一笔取得；转移到root后清空临时槽。Next/Previous/Exit的View及总览Navigation也必须具名/finally释放，不能保留链式temporary。
- 无回调复测（2026-12-20）：仅进程环境变量 `INKEYS_PPT_FORCE_POLLING=1` 时，`PptCOMServer.BindEvents()` 在解绑与退役重试后跳过连接点查找和订阅，普通 Info 日志写入 `[PptCOM] events=0 polling=1 reason=forced`。未设置或其他值走原自动订阅，真实订阅失败仍按 HRESULT 记录。保留 ROT、文稿、窗口、dynamic 读页及原轮询节奏。不能据此推断已模拟类型库、接口或注册表损坏。DispatchFixtureTests.TestForcedPolling 以支持事件的真实 COM 夹具验证零获取、零 Advise、可读属性、恢复自动绑定及重绑时正常 Unadvise。
- 事件例外使用内部raw IDispatch sink和显式IConnectionPoint/cookie，不让通用CLR事件包装将入站VARIANT物化为RCW。Invoke只派发DISPID/纯值hint，长期root由owner自行取得；Find/Advise失败自动轮询。成功的CP取得只转移一次，Unadvise成功或明确服务器断连后才Release该取得。
- 失败解绑的CP/cookie/sink停用并转入静态retirement registry，由当前或后续service owner锁外重试；native重建server不能丢掉这笔所有权。首次解绑失败后，最终停止再作最多3轮显式重试，仍失败返回-1并记录未完成/保留可重试lease，不能伪称已释放；外部COM已阻塞的调用不能用本地超时撤销。
- 文稿 `FullName/Name` 不能随稳定拓扑永久缓存：相同 COM identity 可被另存或首次保存；fast 复用前必须由 owner dynamic 重新确认身份。跨放映 session 首次重新完整验证，身份 busy/失败不能把旧路径发布为可信新身份；不以单独增加 binding revision 绕过正常事件绑定生命周期。
- 当前页的 `SlideIndex` 和 `SlideID` 必须来自同一个 `View.Slide` acquisition。完整 topology 必须用 `for (1..Count) + Slides.Item(i)` 读取，校验当前 SlideIndex 顺序、正 SlideID、唯一性及当前 ID 对应；descriptor 中的数组顺序只表示本次 COM 的当前页顺序，不能把顺序变化当成 SlideID 身份变化。任一读取失败不得返回部分 `slideIds`。
- `FullCleanup` 由 owner 在旧 binding 请求失效且在途使用结束后执行：先推进 `bindingRevision`/纯值状态，再逐项解绑事件并按 window -> presentation -> application 释放持有。显式释放、root 字段清空及页码重置后，保留原有 `GC.Collect → GC.WaitForPendingFinalizers → GC.Collect` 兼容收尾；每笔取得仍须显式配平，不以 GC、循环Release或共享RCW的FinalRelease替代。取消某一事件失败不能阻断其他订阅清理。
- managed 在缓存/数组分配前限制单个 identity 的 UTF-8 长度不超过 32 KiB、页数不超过 10,000；native 再对 JSON 设置 1 MiB UTF-8 payload、32 KiB identity 和 10,000 页上限，并严格校验 schema/status/数值/唯一 SlideID。
- 有效 shared 页已变而 descriptor 仍是上一页，或 descriptor 为 `TransientBusy` 时，只有 descriptor bindingRevision 与 Bridge 当前 target 相同才可暂存旧画布且不发 ready；新 binding 首次 busy/unavailable 必须隔离，不能把 A 画布留给 B。

### 4. Validation & Error Matrix

| 条件 | descriptor/释放行为 |
|---|---|
| application/presentation/window 任一为 null | `Unavailable`；不释放借用 root |
| `View.Slide`/SlideIndex 失败 | busy HRESULT -> `TransientBusy`；其他 -> `Unavailable`；已获取 current slide/View 均释放 |
| 当前 SlideID 属性不存在 | 保留同次 SlideIndex，返回 `PageIndexFallback` |
| Slides/Item/SlideID 普通失败、ID 重复/非法 | 若页码仍自洽则 `PageIndexFallback`，`slideIds=[]`；所有 temporary 恰好释放 |
| 任一阶段 Office busy（`0x8001010A/0x800AC472/0x80010001`） | `TransientBusy`，不返回部分 topology，不破坏同 binding 的已缓存 stable 快照 |
| cleanup 与 refresh 交错 | 候选 revision 不匹配时不发布；旧 binding 快照不得复活 |
| JSON 序列化失败 | 返回同 revision 的 `Unavailable` JSON，不向 native 抛出托管异常 |

### 5. Good / Base / Bad Cases

- Good：PowerPoint/WPS 均由 owner 读取完整页拓扑，getter 并发只复制纯值；反复扫描后 temporary acquisition/release 计数一致，Office 可正常退出。
- Base：SlideID 不可用时返回 PageIndexFallback，native 用 process-local binding 隔离，既有三个 unsafe `int*` 页码槽仍原样工作。
- Bad：在 getter 中现场遍历 Office，缓存 `dynamic Slide`，使用 `presentation.Slides[i].SlideID` 链式访问，或对借用 root 执行 FinalRelease；这些都可使 Office 进程残留或提前失效。

### 6. Tests Required

- managed fake COM ledger 覆盖 PowerPoint/WPS 值差异、重复扫描、每个异常点、busy HRESULT、缺失 SlideID、重复/非法 topology、borrowed root 零释放、temporary 恰好一次且子先父后。
- 直连翻页：owner 阻塞时 Next/Previous 仍立即 Invoke 一次，View 取得与释放各一次；`FullCleanup` 等待借用结束后才释放 root。
- native parser/身份测试覆盖 Unicode 路径、provider-independent stable identity、含 binding revision 的 process-local identity、payload/string/page 上限、重复 ID、同 binding stale/busy 保留及新 binding busy 隔离。
- `PptCOM/PptCOM.csproj Release|AnyCPU` 必须重新生成 DLL/TLB；构建不自动复制，接口变更时显式同步同次产物到 Inkeys 后，再按 AGENTS 验证完整 Solution 的当前原生架构 Debug。核对 interface GUID 不变、新 getter 只在末尾追加。真实 PowerPoint/WPS 放映、busy/损坏、切文稿和进程退出必须另行设备验收。

### 7. Wrong vs Correct

~~~csharp
// Wrong：链式 temporary 无法精确释放，getter 也被 Office 阻塞。
return pptActivePresentation.Slides[index].SlideID;

// Correct：owner 显式获取 temporary，finally 从子到父释放；getter 只返回 clone。
object slides = null;
object slide = null;
try {
    slides = accessor.GetProperty(presentation, "Slides");
    slide = accessor.GetItem(slides, index);
    return GetInt32(slide, "SlideID");
} finally {
    accessor.Release(slide);
    accessor.Release(slides);
}

// Wrong：直连翻页链式取 View，temporary 不释放会让 PowerPoint 退不掉。
pptSlideShowWindow.View.Next();

// Correct：持 rootGate 借用 owner 的窗口 root，具名 View 在 finally 释放一次。
lock (rootGate) {
    object window = pptSlideShowWindow;
    if (window == null) return 0;
    object view = null;
    try {
        view = accessor.GetProperty(window, "View");
        accessor.InvokeMethod(view, "Next");
    } finally {
        accessor.Release(view);
    }
}
~~~

## `CheckCOM` 的真实作用

`【直接确认】` `PptCOMServer.CheckCOM()` 当前返回常量字符串 `20261209a`（改动后须把同次构建的 `PptCOM/bin/Release/PptCOM.dll` 同步到 `Inkeys/PptCOM.dll` 再构建 Inkeys，资源内嵌的才是新版本）。`IdtPlug-in.cpp::CheckPptCom` 会调用并保存返回值，但本轮静态搜索没有找到把它与期望版本比较、拒绝服务或选择兼容分支的代码。

因此：

- `【直接确认】` 当前存在“读取组件标识”的机制；
- `【待确认】` 何时更新常量、是否应强制匹配、如何兼容旧 DLL/TLB，尚无可追溯政策；
- 不能把“接口变更必须更新 CheckCOM”写成当前程序已执行的安全门。若维护者希望它成为版本门，需要单独设计 native 比较与失败处理。

## unsafe 状态共享 ABI

`【直接确认】` `IdtPlug-in.cpp::CheckPptCom` 把以下地址传给 managed `Initialization`：

- `reinterpret_cast<long*>(&PptInfoState.TotalPage)`；
- `reinterpret_cast<long*>(&PptInfoState.CurrentPage)`；
- `GetOffSignalInteropPointer()` 返回的独立 `LONG` 槽地址。

`PptCOMServer.Initialization` 把它们保存为 C# `int*` 字段；`PptComService` 及其事件/轮询路径之后持续写页数/页码并读取退出信号。Windows ABI 下这里依赖 native `long`/`LONG` 与 C# `int` 均为 32 位，以及这些全局对象地址在服务期内稳定。

`【直接确认】` 退出信号使用地址稳定的独立 `LONG` 槽：native 的唯一写入口 `SetOffSignal` 先以 `InterlockedExchange` 发布该槽，再以 release store 更新 C++ `offSignal`；managed 侧用 .NET Framework 4.0 的 `Thread.VolatileRead(ref *offSignal)` 读取。不得把 `IdtAtomic<int>` 包装对象强转为 ABI 指针，也不得把 managed 读取退回普通解引用。

`【直接确认】` `PptInfoStateStruct` 的 `TotalPage/CurrentPage` 仍是普通 `int`。`pptComSlotSm` 及 `Get/Set/ResetPptComSnapshot` 保护的是 `IPptCOMServerPtr` 服务槽/快照；它们不同时保护 managed 指针所写的两个页码整数。

`【待确认；风险观察，不是本轮修复范围】` 需要维护者确认跨 managed/native 线程读写 `TotalPage/CurrentPage` 所依赖的同步和可见性契约。静态扫描不足以把服务指针 mutex 描述成页码字段的同步保证。

涉及该 ABI 的 `【合理推断】` 检查项：

- 不传局部变量、可移动容器元素或宽度不同的整数地址；
- 退出槽只通过 `SetOffSignal` 写入，并在 managed 侧用 `Thread.VolatileRead` 读取；
- 服务释放/退出后不再由 managed 侧解引用；
- 改变字段类型或位置时同时检查 C# unsafe 声明、native cast 和所有读写线程；
- 若补同步，必须设计跨 CLR/native 边界都成立的协议，不能只在一侧加锁后宣称完成。

## native 服务生命周期

`【直接确认】` 主要流程可追溯到：

1. `IdtMain.cpp::wWinMain` 调用 `CoInitializeEx`，准备/激活 PptCOM manifest context 并 `LoadLibrary` DLL；
2. `IdtPlug-in.cpp::CheckPptCom` 创建服务，调用 `CheckCOM` 与 `Initialization`，再写入受保护的服务槽；
3. `GetPptState` 取得快照并运行 `PptComService`；
4. `PPTLinkageMain` 通过 `Inkeys.UI.Ppt` 租用 `Inkeys.UI.PageControl` 的四个渲染客户端，并启动 `GetPptState`、`PptInfo` 与 PPT 业务队列；`config.PlugIn.PPTHelper.Enable`（默认 true，只在启动时读取）为 false 时不启动 `GetPptState`，不加载 PptCOM 服务、不识别放映，插件页版本号为空；
5. UI3 回调只向业务队列提交请求，业务线程再通过 `NextPptSlides`、`PreviousPptSlides` 等取得服务快照并执行 COM 或模态确认（2026-12-15 起 Next/Previous 在业务线程上直连 Office，见上文直连例外）；
6. 退出路径通过 `offSignal`、服务 reset、COM/activation-context/module 清理收束。

native 调用处可见 `_com_error` 处理。`【合理推断】` 新调用应每次通过既有快照入口取得服务并处理空值/COM 失败，而不是缓存未经同步的 raw interface pointer。

`【待确认；风险观察】` PPT 相关线程中可见 detached thread，主退出也有状态等待。本轮未运行快速退出/Office 忙碌场景，不能把其生命周期称为已验证安全或已确认缺陷。

## managed 绑定、WPS 与恢复

`【直接确认】` `PptCOMServer` 用 `dynamic` 保存 application、active presentation、slide-show window。`PptCOM.cs` 包含：

- PowerPoint 与 WPS 的 ROT/COM/进程绑定分支；
- 事件与轮询更新；
- `TryGetBusyComErrorCode` 区分Office暂忙；descriptor独立约100ms重试，不受稳定3秒复核阻挡，慢维护约500ms；COM调用本身阻塞不在调度上界内；
- `FullCleanup`、`SafeRelease` 及循环对象释放；
- WPS 与 PowerPoint 均按实际 acquisition/事件连接配平；FullCleanup 显式清理后保留原三步强制 GC 收尾，不对共享 RCW 使用 FinalRelease 补漏。
- COM线程诊断不得调用会写入当前线程IErrorInfo的Marshal.GetHRForException。使用ExternalException.ErrorCode读取已知错误，普通managed异常明确未知；否则原生调用只返回HRESULT时，CLR可能重抛前序日志保存的无关异常而错误分类busy。测试人为设置ErrorInfo后须finally恢复并配平原始指针。

`【历史/兼容】` 这些分支证明代码考虑过多个 Office/WPS 版本，不证明每个组合仍在发布测试范围。

`【待确认】` 需要维护者提供实际支持的 PowerPoint/WPS 版本、Office 位数/安装方式、Windows/架构组合，以及事件和轮询各自的正式回退条件。

`【合理推断】` 修改绑定/恢复时按源码现有分类分别验证：应用暂忙、放映结束、文档切换、COM 对象失效、应用退出和重新绑定；事件绑定/解绑及 slide-show window → presentation → application 的清理依赖不能只改一半。

## 已知问题：WPS 2013 绑到第二个 COM 对象时读不到页码（暂不修）

2026-10-18 `0eb1c7c58` 起就有；用户 2027-01-01 决定暂不处理，留到恢复原本的 COM 绑定、ROT 独立成模式、加入 VSTO 并多线程化时一并解决。

- WPS 2013 在 ROT 注册两个对象：CLSID `{44720441-94BF-4940-926D-4F38FECF2A47}` 与 `…2A48`。同一份文稿从两边都能取到，但缺失成员的报错不同：`View.State` 在 2A47 上是 `RuntimeBinderException`，在 2A48 上是 `NotImplementedException`（`80004001`）；`SlideShowWindow.HWND` 分别是 `80020006` 与 `NotImplementedException`。
- `IsMissingComMember` 不认 `NotImplementedException`，读页在 `State` 处中断，从未尝试 `View.Slide`。表现为页数一直加载、画布不开放，日志 `[PptInk] state=blocked reason=page-data`。翻页和退出不受影响。
- 触发条件：一次 ROT 扫描先查 2A47（未放映，优先级 1），放映恰好在查 2A48 之前开始（优先级 3）。之后两者同为 3，不会换回。放映中重启 Inkeys 通常会连回 2A47。
- 修复时：`State` 未实现按缺成员处理（`PptCOM.cs` 两处、`PresentationDescriptor.cs` 一处）；并考虑持续读不到页时改绑同一文稿的另一个对象。2A48 上能否读 `Slide`、`SlideIndex`、`SlideID` 及结束页的表现**没有证据**，须先实测。
- 多线程化时：并行扫描会改变两个对象的先后，绑定选择不能依赖 ROT 顺序或扫描时机。

## HWND 与窗口控制

`【直接确认】` owner通过统一ResolveSlideShowHwnd解析窗口，先用已确认必要的类型标量例外，再按标题识别；GetPptHwnd只取纯值缓存。native将基本控制与窗口/墨迹能力分开，无可信窗口时不Focus、不自动接管Office笔。

**标题识别**（`SlideShowWindowEvidence`，2027-01-01 用户确认的统一模板，PowerPoint 与 WPS 共用）：

- 模板为 `<含 WPS 或 PowerPoint 的文字> - [<文稿名>]`。方括号可以没有，文稿名可以缺失，连字符两侧空格数不定。产品名和放映字样只在分隔符之前查找，文稿名里出现同样文字不算。
- 类名：`screenClass`；或进程名以 wps/wpp 开头的 `QWidget`、`Qt*WindowIcon`。PowerPoint 与 WPS 12 的编辑窗口标题是 `<文稿名> - PowerPoint`、`<文稿名> - WPS Office`，靠类名排除。
- **不能只靠模板**：WPS 2013 的编辑窗口 `WPS 演示 - [x.ppt]` 与放映窗口 `WPS演示 幻灯片放映 - [x.ppt]` 同进程、同类名、同模板。候选须有放映字样或铺满显示器（其他界面语言走后者），按优先级选：文稿名相符且有放映字样 → 文稿名相符且铺满 → 名字缺失或不符但有放映字样 → 名字缺失或不符但铺满。名字不符不拒绝，因为未保存文稿在其他语言里的标题无法预知（用户确认）。最高一级多于一个时只沿用正在使用的窗口，没有则返回 0。
- **已知缺陷：放映字样依赖界面语言**（用户 2027-01-01 决定保留，以后再改）。只认“幻灯片放映”和“Slide Show”，只影响 WPS 的 Qt 窗口；PowerPoint 靠 `screenClass`，与语言无关。其他语言的 WPS 退到“铺满显示器”判断，此时：窗口方式放映识别不到；任务栏自动隐藏且编辑窗口最大化时分不清，返回 0；两者同时出现可能误认编辑窗口。
  - 影响有限：只有 COM 读不到句柄时才走到这里（COM 损坏，或 WPS 2013 这类本来就不提供句柄的版本）。识别不到只是不交还焦点、主栏用默认位置，书写和翻页照常。名字不符也接受，所以自己的放映窗口没被认出、又有另一个符合条件的窗口时会认错：焦点交错，且该窗口关闭会提前结束本场。
  - 以后重新考虑的时机：用户计划恢复原本的 COM 绑定、把 ROT 作为独立模式、加入 VSTO 并改为多线程。届时优先从这些来源取得句柄，再决定标题识别是否还需要放映字样。
- 不使用 `Application.HWND` 取进程：实测 WPS 2013 没有该属性；PowerPoint 16 只有类型接口能读，反射返回 `80020003`、dynamic 抛 `MissingMemberException`，会与 `SlideShowWindow.HWND` 一起失效。也不读 `SlideShowWindow.Presentation`，WPS 2013 上未验证。
- 忙碌与断开仍向外抛，不转为标题识别。结果不决定能否书写；但 native 会把已取得窗口的关闭当作本场结束，所以不确定时必须返回 0。
- 开销：WPS 2013 实机（虚拟机，开着 PptCOM 诊断日志）单次约 9 ms、每轮维护约 3 次共 31 ms，都在 owner 线程且不持有 View。多线程化时应减少同一轮的重复枚举。
- 日志 `[PptCOM] show-window source=com|title class=…|none reason=…` 只在变化时输出，不写标题和文稿名。复测用 `INKEYS_PPT_FORCE_WINDOWLESS`：`1` 完全无窗口，`title` 只屏蔽 COM 句柄。

`【合理推断】` 修改窗口发现时应覆盖 PowerPoint/WPS 的类名与进程、多个演示文稿/放映窗口、不可见或已销毁窗口、句柄复用和前台窗口不等于实际放映窗口的情况。是否支持所有 Office 位数由测试矩阵决定，不能仅凭 HWND API 外推。

## 当前 native 页码与会话合同

当前生产路径、接口签名、验证矩阵和错误行为统一见 [native-session-ui3.md](native-session-ui3.md)。早期 `PublishProductPage` / `ResolvePageStateForPublication` 页码 helper 保留兼容和单元测试，不再描述新版会话 envelope 的完整生产路径。

- 旧 `IPptCOMServer` 的 14 个方法及 v1 descriptor 均保留；新 `IPptCOMSessionState` 使用独立 IID，不在旧接口中改顺序。
- native 对新版放映状态有界16ms采样、未放映100ms；旧 DLL 兼容页状态50ms。managed owner 已可被事件唤醒，500ms仍用于慢维护，不能把它写成固定端到端延迟。
- Draw3 ready 必须匹配文稿、binding/target/session revision、SlideID/index，且在成功 Present 后发布；有效页不能提前显示。UI成功提交同一目标再开放新输入。
- 新接口以明确 EndScreen 表达结束页。本次 -1/有效总数与 State=5 共享结束页合同，应用名称和标题不参与准入，兼容取页失败的范围见 native-session-ui3.md。隐藏控件或覆盖白板都不是结束会话。
- 仅主栏 EndShow 点击使用 Inkeys MessageBox 确认；PageControl 结束图标与滚轮前进只调用 NextSlideShow(false)，禁止结束键长按连发。宿主未退出时不追加 Exit。
- （2026-12-15）结束页是可绘制页，托管 Next 不再拦截从结束页离开：结束页预检、`polling` 字段与 `check` 语义均已删除，兼容宿主按自身规则处理前进，实际退出由后续场次观察确认。上一条确认与 PageControl 结束页按钮映射为“结束放映”不变。
- `PptImg` 是遗留 DibSurface 缓存；生产墨迹归 Draw3 稳定文稿/SlideID slot 及 UInk 保存事务所有。

## 接口或构建产物变更清单

以下仅在任务确实改变 COM 接口/部署时适用：

1. 保持现有 interface GUID 与方法顺序，除非明确进行破坏性版本升级并设计兼容。
2. 使用 TLB 可稳定表达且 C#/native 宽度一致的参数；unsafe 指针变化需单独审查生命周期与同步。
3. 由 `PptCOM.csproj` 重新生成 TLB，不手工修改生成包装或复制产物。
4. 明确 `CheckCOM` 是信息标识还是强制版本门，再决定常量和 native 行为；不要假装当前已有比较策略。
5. DLL/TLB 在 PptCOM 自身输出目录生成，工程间无依赖和自动复制。实现或接口变更均须手动同步新 DLL 到 `Inkeys/PptCOM.dll`；TLB 有变化时同步同次产物。拷贝保留旧时间戳时须触发资源重编译，并用 `.github/scripts/release-artifacts.ps1::Assert-EmbeddedPptCom` 核对 EXE 内嵌哈希，再按 `AGENTS.md` 用完整 `InkeysRepo.sln` 验证；发布 CI 的 artifact 交接合同见 [build-and-compatibility.md](../native-desktop/build-and-compatibility.md)。
6. PowerPoint、WPS、busy、结束/重开、切文档和 Inkeys 退出是建议验证范围；正式支持矩阵仍由维护者确认。


## Scenario: COM 生命周期控制台诊断

### 1. Scope / Trigger

用户设备出现 Office 关闭后残留、对象释放无法配平或事件解绑失败时，使用内部 PptComDiagnostics。入口跟随既有 ConsoleOutput.PptCOM / SetConsoleOutputEnabled，修改开关后重启。无需额外环境变量，不能修改 COM ABI。

`【直接确认】`（2026-11-16）控制台已移除：`SetConsoleOutputEnabled` 签名与位置不变，只设置托管侧启用标志，不再重定向 `Console.Out/Error`；全部诊断经 `ManagedLog.Channel` 写入 Inkeys 统一日志文件（`<EXE>\Inkeys\Logs`），PptCOM 内不得再出现 `Console.*` 输出。`[PptOwner]` 仍需开关 + `INKEYS_PPTCOM_TRACE=1`；`PptPerfTrace` 经 `ManagedLog.Write(Info)` 写入，只受 `INKEYS_PPT_PERF=1` 控制、不受开关影响。测试用 `ManagedLog.TestOutput` 捕获输出，不再 `Console.SetOut`。

### 2. Signatures

```csharp
PptComDiagnostics.Acquired(object value, string source, object parent = null, long call = 0, long elapsedTicks = -1);
PptComDiagnostics.Transfer(object value, string destination);
int PptComDiagnostics.Release(object value, string source);
PptComDiagnostics.Summary(string stage);
```

getter/Item、ROT 与 FindConnectionPoint 记录已有对象返回，Release 返回原 Marshal.ReleaseComObject 的计数。调用前后日志将未返回的 COM 调用定位到具体 member；不得为日志重做 getter/命令。

### 3. Contracts

- `[PptComLife] v=1` 行含 seq/pid/tid/qpc/event；启用行含模块 MVID，方便核对实际加载版本。
- obj/parent/target 是当前进程内的弱托管对象标识，不是 IUnknown 地址或提供方文稿身份。不调用 GetIUnknownForObject 做日志身份查询。
- acquire/transfer/release.begin/release.end 对应每次取得、转移与一次实际释放；transfer 不增加取得计数。remaining 是 RCW 剩余计数，不是原生 AddRef 总数，非零不授权再次 Release。
- summary 含 acquired/released/balance/outstanding/untracked_release/release_failures/dropped/output_failures；outstanding 行给出每个仍有已跟踪取得的对象及最后来源/转移信息。重绑时被选中的新 bestApp 等仍可能合法存活，不能将正 balance 一概当泄漏。
- ConditionalWeakTable 仅以弱键关联 RCW；独立待清理字典最多 4096 项且只保存纯值 Entry，不保存 RCW/委托/COM 属性。掉项、未知释放、失败输出均需显式呈现，不能宣称完整配平。
- 诊断关闭时 getter/Item/命令直接走原分派；Release 仍只调用一次原 API。诊断不额外读取 Office 属性、不增加 AddRef/Release、不输出文稿名/路径，输出失败不改变业务异常/线程 IErrorInfo。
- owner.maintenance/service.stop/service.finally/cleanup.begin/gc.begin/gc.end/service.end 只记录当前纯值快照和已有 root。状态含 generation；回滚候选后不再输出 close_binding/closed_binding，也不再使用关闭延后/最终退休策略。
- COM 事件诊断在回调中只入最多 64 条的纯值队列，由 owner 每轮最多输出 64 条，连续生产不能饿死 owner；office.event 的 event_qpc/event_tid 是通知现场，行头 qpc/tid 是实际输出现场。event_dropped 非零表示事件日志不完整，不能使控制台写入阻塞 Office 回调。
- getter/Item/命令/Release/Unadvise 的 elapsed_ticks 从 begin 输出返回后开始，到实际调用返回或抛出后立即锁存，再进行输出；frequency 为 Stopwatch.Frequency。不能拿两个输出 qpc 之差当纯 COM 执行时间。

### 4. Validation & Error Matrix

| 条件 | 诊断结果 |
| --- | --- |
| 同 RCW 重复返回 | 每次 acquire 各记一笔，分别 Release；不按 identity 去重取得 |
| getter/命令失败 | call.fail 给出原 HRESULT 与异常类型；不改 IErrorInfo、不重复调用 |
| Unadvise busy | 输出原 cookie、HRESULT 与待清理数量；仍按原策略重试并保留 lease |
| 输出流关闭/抛异常 | 吞掉诊断输出异常，output_failures 增加；COM 操作照原语义执行 |
| 日志不完整或 dropped/untracked_release 非零 | 明确视为不完整，不能据 summary 宣称全部底层对象已释放 |

### 5. Good / Base / Bad Cases

Good：控制台开启后，保留获取→转移→释放与关闭后的日志，结合 service-end 汇总定位 root/CP。
Base：控制台关闭时无新日志，原有联动行为与每次取得/释放次数保持。
Bad：日志为读取对象名称而触发 COM、使用强引用字典保活 RCW，或对 remaining 非零循环 Release。

### 6. Tests Required

真实 IDispatch 夹具覆盖重复同 identity 取得/释放、原 RCW 计数、命令恰次执行、事件 busy 与成功重试、disabled 静默、输出抛异常、弱键不保活真实 RCW、慢输出不计入调用耗时；已有线程 IErrorInfo marker 保持不变。保留既有 owner/断连/末文稿 Count0 回归，以及回调不执行控制台 I/O 的诊断测试；已撤回候选新增的关闭延后、2031直接退休和0x800706BA分类，不再将对应测试列为当前实现合同。真实 Office 退出由用户设备结果另行确认。

### 7. Wrong vs Correct

```csharp
// Wrong：为诊断额外获得 COM 指针；日志本身改变引用。
IntPtr identity = Marshal.GetIUnknownForObject(value);
// Correct：只记录已经返回的对象，不再向 Office 获取对象或属性。
PptComDiagnostics.Acquired(value, "get:View");
```

## Scenario: 长按连续翻页时 owner 让出 View（`IPptCOMNavigation`，2026-12-17）

### 1. Scope / Trigger

- PageControl 长按重复翻页时，owner 用 dynamic 读 View，与直连 `View.Next` 并发，会让 `Next` 卡 0.2–1.1 s（见上方 2026-12-16 实测条）。连续按压期间 owner 不访问 View，由翻页线程在 `Next` 之后顺序读页。这是跨 C#/C++ 的接口变更，native 侧见 [native-session-ui3.md](native-session-ui3.md) 同日条目。来源任务 `12-16-ppt-longpress-owner-yield`。

### 2. Signatures

- 独立扩展接口，IUnknown，通过 QueryInterface 取得（reg-free manifest 只声明 `clrClass`），IID `FD496327-D7D8-48D4-89A9-75F020BAA518`：

```csharp
int  BeginContinuousNavigation(long showSessionRevision, long bindingRevision, long pressId);
int  NavigateContinuous(long showSessionRevision, long bindingRevision, long pressId, bool next, bool readPage);
void EndContinuousNavigation(long pressId);
```

- `#import` 生成：`long BeginContinuousNavigation(__int64, __int64, __int64)`、`long NavigateContinuous(__int64, __int64, __int64, VARIANT_BOOL, VARIANT_BOOL)`、`HRESULT EndContinuousNavigation(__int64)`。
- `IPptCOMSessionState` 状态 JSON 新增第 8 个字段 `continuousSettledPressId`（单调不减）。native 解析器接受 7 或 8 个字段，旧 DLL 仍发 7 个。

### 3. Contracts

- 返回码：1 表示已调用 Office；0 表示场次、绑定或按压不匹配，或正在排空；-1 表示异常；-2 只出现在 Begin，表示 owner 的在途 View 读取超过 100 ms 仍未结束（准入屏障 `AdmissionWaitMilliseconds`）。
- 准入状态机 Idle / Active / Draining 由叶子锁 `viewAdmissionGate` 保护。锁序为 `rootGate` → 会话 gate → `viewAdmissionGate`；持准入锁时不调 COM，也不取 `rootGate`。
- owner 的每一次 View 访问（`ObserveBoundShow` 的 View 块、描述符刷新、批注刷新）都必须经 `TryEnterOwnerView` / `ExitOwnerView`。非 Idle 时改走让路分支（`ObserveWithoutView`、描述符与批注让路），非 View 读取照常进行。
- 结束与清除：
  - `EndContinuousNavigation` 或新按压到来时进入 Draining，在途翻页归零后回到 Idle；
  - Active 且没有在途翻页时，1 s 无活动自动排空；
  - 邮箱里的显式 owner 命令先排空再执行（`TryEnterOwnerCommand`）；
  - 场次或绑定变化时清除。
  回到 Idle 后，owner 补做一次完整观察，并发布 `continuousSettledPressId`。
- 跨页读页：`NavigateContinuous` 在 `rootGate` 内、`Next` 返回后，顺序读 `View.Slide` → `SlideIndex` / `SlideID`（具名 temporary，在 finally 中释放）。
  - 事件可信时，以“上次读页以来收到过 2013”作为读页条件。实测 2013 在 `Next` 返回后约 0.3 ms 才到，所以通常在下一拍读页，读到的就是上一步跨页后的页。
  - 事件不可信时，按 native 每次传入的 `readPage` 决定，C# 不保存这个标志。
  - 读到的样本放进交接槽，由 owner 用 `PublishContinuousPage` 提交。**偏旧的值不丢弃**（用户裁定），只在场次、绑定或按压变化时丢弃。读失败时不记录序号，下一拍重试。
- 不改变 dynamic 访问（用户裁定）。直连仍持 `rootGate`。旧 DLL 没有这个接口时，native 完全退回原有行为。

### 4. Validation & Error Matrix

| 条件 | 结果 |
| --- | --- |
| `pressId ≤ 0`、停止中、owner 命令执行中、Draining | Begin 返回 0 |
| owner View 读取超过 100 ms 未结束 | Begin 返回 -2，native 在下一次重复时重试 |
| 场次或绑定不匹配、按压不是当前按压 | Navigate 返回 0，native 结束本次按压 |
| Office 抛出异常 | 返回 -1，native 结束本次按压 |
| 旧按压的 End 丢失，新按压 Begin | 先排空旧按压；仍有在途调用时，本拍跳过 |
| 读页期间换场或换绑定 | 丢弃样本，不发布 |

### 5. Good / Base / Bad Cases

- Good：在 30 多步动画的幻灯片上按住“下一页”，连续模式内 321 次翻页没有一次超过 100 ms（修复前约 3.5% 的步骤卡 0.2–1.1 s）。事件可用时每次跨页都读页；不可用时约 330 ms 读一次。
- Base：旧 DLL 的 QueryInterface 失败，重复请求照旧走 `NextSlideShow`，忙时丢弃。
- Bad：
  - 在 2013 回调里读页：回调在换页前触发，读到的是旧页，而且与 `Next` 并发。
  - “观察代次一变就丢弃读数”：实测约 90% 的读数因此被丢掉。

### 6. Tests Required

- `PptCOM.Tests`：
  - 进入与排空；1 s 超时只在没有在途翻页时触发；Begin 屏障返回 -2；
  - 交接槽遇到新代次不丢弃，且不跨按压提交；
  - `Next` 返回后才到的 2013 会让下一拍读页；
  - 状态 JSON 为 8 个字段。
- `ppt/session`：分别解析 7 个和 8 个字段，以及托管侧 8 字段的原样包络。
- 实机：在动画页上按住翻页，回调可用与不可用两种情况下，`Next` 超过 100 ms 都为 0。

### 7. Wrong vs Correct

#### Wrong

```csharp
// 连续按压期间 owner 照常读 View：与直连 Next 并发，动画中会卡住 Next。
object view = presentationAccessor.GetProperty(window, "View");
```

#### Correct

```csharp
if (!TryEnterOwnerView(out catchUpPressId)) { ObserveWithoutView(stamp, presentation, window, total); return; } // 让路：只读非 View 对象
try { /* 取得具名 View temporary，读完在 finally 中释放 */ }
finally { ExitOwnerView(); }
```

## 调查结论与后续架构边界

2026-11-14用户实机已确认：旧PowerPoint清理中的Unadvise或CP Release可同步等待数十秒，旧进程尚在时重启Inkeys却能立即联动新文稿。当前先回退候选行为，仅保留FullCleanup三行GC与诊断；同步服务链仍存在该阻塞，不能标为已修复。证据和用户决策见 `.trellis/tasks/archive/2026-11/11-14-pptcom-release-regression/research/rollback-to-gc-and-diagnostics.md`。

用户确定后续采用多线程动态绑定，使旧绑定清理与新绑定建立可并行推进，当前尚未实施。届时必须覆盖：旧清理被闸门阻塞时新绑定仍可Active、旧回调/命令/页码不得污染新session、每笔COM取得只有一个清理所有者、失败lease不丢失及线程/待清理任务有界；不能仅以最终计数配平代替进度验收。

## 单击翻页和结束状态重读（2026-12-20）

- 新增独立 IID 1395C58E-82E0-4F4F-9906-C47D0E71EB1A，IPptCOMSessionNavigation.NavigateIfSession(long showSessionRevision, long bindingRevision, bool next) 返回 int。旧接口顺序不变，随附 DLL 和 TLB 同步。按钮和滚轮传入按压所属场次，只有旧服务返回 E_NOINTERFACE 时沿用旧入口。
- 同场同绑定复用直连路径，调用成功返回 1，失效返回 0，调用异常返回 -1，后两者均不重放。错误示例为业务检查 A 后在托管层无条件重新捕获 B。正确做法是先验证 A 的场次和绑定，在 rootGate 内再次验证后借用窗口。
- 每次连续 Next 执行前读取 State 和当前页确认仍是正页。Done、无 Slide 或无法确认页码均停止本次长按。该检查独立于 2013 和翻页后更新显示数字的采样节奏，不限制手动点击或连续回退。
- 同场同代次确认结束后，描述符独立重读暂忙仍保留 EndScreen，无可信拓扑时不开放墨迹。若已读到矛盾的正页则重新观察。回归覆盖换场前后单击、无事件长按跨页、快读和全量的忙碌与冲突。
