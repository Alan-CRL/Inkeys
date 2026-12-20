# 并行实施契约（2026-12-15）

本文件是四个并行子代理与主 Agent 之间的接口约定。设计依据：`../design.md`、`../prd.md`。用户已确认“上一页”也会触发 `SlideShowNextSlide`，因此 Previous 之后不需要额外标记待定（design §4.4 的补充取消）。

## 文件所有权（只改自己的文件，其余一律不碰）

| 代理 | 允许修改 | 说明 |
| --- | --- | --- |
| A | `PptCOM/PptCOM.cs` | 直连翻页、rootGate、删除项、事件改调 MarkPagePending |
| B | `PptCOM/SlideShowSession.cs`、`PptCOM.Tests/SlideShowSessionTests.cs` | MarkPagePending、删 HasPendingNavigationRequests、会话缓存测试 |
| C | `PptCOM.Tests/ManagedCompatibilityTests.cs`（必要时 `PptCOM.Tests/Program.cs` 只调整用例注册） | 改写/删除受影响测试、新增直连用例 |
| D | `.trellis/spec/ppt-interop/com-contract.md`、`.trellis/spec/ppt-interop/native-session-ui3.md` | 规范更新 |
| 主 Agent | `Inkeys/IdtPlug-in.cpp`、`Inkeys/IdtPlug-in.h`、任务文档 | 原生去掉 check |

禁止：构建、运行测试、git 操作（主 Agent 统一做）；改 COM 接口方法顺序/GUID/签名；改描述符 JSON schema；新增链式 dynamic 访问。编码：`PptCOM.cs` UTF-8 BOM + CRLF；`SlideShowSession.cs` UTF-8 无 BOM + CRLF；测试文件保持原样。含中文的修改用 Edit 工具，不用 sed/heredoc 改源码。关键逻辑加简短中文注释。

## 接口约定

### SlideShowSessionCache（B 实现，A 调用，C 可测）

```csharp
// 换页事件到达：推进 generation；若当前 Active 且有上次发布的描述符，则发布“同场忙碌”形状：
// pageStatus = "Unknown"，描述符为上次发布值的 Clone，status = "TransientBusy"，currentSlideId = null，slideIds = new int[0]，
// 其余字段（currentPage、totalPage、fullName、presentationName、slideShowHwnd、applicationProcessId、bindingRevision、provider、schemaVersion）原样保留。
// 内容与上次相同时不推进 stateRevision；非 Active / 无描述符 / 绑定不一致时只推进 generation。
public void MarkPagePending();
```

- 缓存需保存上次实际发布的描述符副本（纯值）；`Publish` 现有行为与 JSON 格式不变，建议把 content 拼接抽成私有 helper 供两处共用，保证格式逐字一致。
- `PageChanged()` 保留（其他调用点与测试仍在用）。
- 删除 `SlideShowOwnerMailbox.HasPendingNavigationRequests`。
- `SlideShowOwnerOperation` 枚举保持不变（Next/Previous 继续作诊断标签）。

### PptCOMServer（A 实现，C 测试）

```csharp
private readonly object rootGate = new object();

// 翻页直连：在调用线程上执行，不进 owner 邮箱。返回 1 = 已调用 Office；0 = 场次不匹配或无放映窗口，未调用；-1 = Office 调用抛异常。
private int NavigateSlideShow(SlideShowOwnerOperation operation);

public void NextSlideShow(bool check) { NavigateSlideShow(SlideShowOwnerOperation.Next); }   // check 保留但忽略：结束页不再拦截
public void PreviousSlideShow() { NavigateSlideShow(SlideShowOwnerOperation.Previous); }
```

`NavigateSlideShow` 行为：
1. `stamp = slideShowSession.Capture()`；`!slideShowSession.Matches(stamp.Session)` → 返回 0，不触碰 Office。
2. `lock (rootGate)`：读 `pptSlideShowWindow`，为空返回 0；`view = presentationAccessor.GetProperty(window, "View")`；`presentationAccessor.InvokeMethod(view, "Next" 或 "Previous")`；`finally { SafeRelease(view); }`。异常吞掉，结果 -1；不重试。
3. 锁外：仅当结果为 1 时 `Interlocked.Exchange(ref showObservationPending, 1)` 并 `RequestPresentationDescriptorRefresh()`。
4. 诊断：`PptPerfTrace.Begin("managed-request", operation, id, stamp)` 包住整体并 `SetResult`；内部保留 `view-get`、`invoke` 区段；不再产生 `mailbox-wait`、`owner`、`command-precheck`。沿用 `TracePptOwnerDiagnostic` 记一条 `direct id=… operation=… result=… ms=…`（开关关闭时零开销）。

root 互斥：`FullCleanup` 中“释放 window/presentation/application + 清空三个字段”，以及 `ObserveBoundShow` 中 Count=0 的“清空并释放旧窗口”、换窗安装的“替换并释放旧窗口”，三处各自包进 `lock (rootGate)`，锁内不做其他 COM 读取。

`ExecuteOwnerCommandCore`：删除 Next 预检块与 Next/Previous 的 View/Invoke/polling；若 Next/Previous 仍进入（不应发生）直接返回 0；View（SlideNavigation）与 Activate 行为不变。

删除：`polling` 字段及全部读写；`GetCurrentSlideIndex(object window)`；`DiagnoseComStatus()`；ROT 让出全套（`DeferRotScan`、`ScanActivePowerPoint` 的 `pending`/`deferred` 参数及 11 处检查点、`CanDeferRotDiscovery`、`rotScanDeferredLastPass` 及其清零、`rot-forced`/`rot-deferred` 区段）。`ScanActivePowerPoint` 新签名：`private object ScanActivePowerPoint(object targetApp, out int bestPriority, out int targetPriority)`；`GetAnyActivePowerPoint` 相应简化。删除检查点时逐个确认原 `finally` 释放路径不变。

事件：`SlideShowChange` 中 `slideShowSession.PageChanged()` 改为 `slideShowSession.MarkPagePending()`，其余两行不变。Begin/End/BeforeClose 不变。

### 原生（主 Agent）

`NextPptSlides(int check)` → `NextPptSlides()`，内部 `pptCom->NextSlideShow(false)`；在途门、等待提示等其余不变。
