# 设计：PPT 翻页回到直连，去掉结束页拦截与多余排队

更新：2026-12-15（用户第二轮方向）。调查依据见 [research/investigation.md](research/investigation.md)。

## 1. 用户方向（2026-12-15，权威）

1. 回到 Inkeys2 那种简单直接的翻页：按下就调用 Office，不排在页面观察后面。
2. 结束放映页现在可以绘制，Inkeys 不再需要拦截“翻过结束页导致退出放映”。Inkeys2 时期“翻页后页码对上才允许 Next”的逻辑（结束页预检、`polling`、`check`）全部去掉。
3. 唯一要守住的是墨迹不落错页，修改时顺带检查。
4. 顺带去掉多余内容；涉及 dynamic 时照既有规定逐笔释放，防止 PowerPoint 进程退不掉。

理解边界：这里的“拦截退出”指托管侧 Next 的结束页保护。主栏“结束放映”按钮的确认对话框、结束页上翻页按钮变成“结束放映”这两处行为保持不变；如需一并改，另行说明。

## 2. 改后链路

```
翻页控件按下
 → QueuePptUiBusinessCommand（在途门、等待提示保留）
 → 业务线程 DispatchPptFocusBusinessAction（场次、白板往返 epoch 检查保留）
 → NextPptSlides() → pptCom->NextSlideShow(false)
 → PptCOM 直连：在调用线程上
      核对场次 Matches(session)
      lock(rootGate)：取 owner 持有的放映窗口 → View（取得）→ Invoke Next/Previous → finally 释放 View
      置观察提示 + 唤醒 owner（纯值）
 → owner 稍后照常观察、刷新描述符、发布新页
```

每次按下 3 次跨进程往返（View 取得、Next、View 释放），比 Inkeys2 的 7 次还少；不等 owner 手里的观察或维护。

## 3. 托管侧（PptCOM）

### 3.1 直连翻页

`NextSlideShow(bool check)`、`PreviousSlideShow()` 改为在调用线程执行，不再进 owner 邮箱：

- 接口签名、方法顺序、GUID 不变；`check` 参数保留但忽略（注释说明原因）。
- 先 `slideShowSession.Capture()` 并 `Matches(stamp.Session)`；不匹配直接返回。不再因同场 generation 变化作废（同场换页事件不影响“从当前位置往后翻”）。
- `lock (rootGate)` 内读取 `pptSlideShowWindow`；为空直接返回。用 `presentationAccessor.GetProperty(window, "View")` 取得 View，`InvokeMethod(view, "Next"/"Previous")`，在 `finally` 里 `presentationAccessor.Release(view)`。禁止链式 `window.View.Next()`（临时 View 不释放会让 PowerPoint 退不掉，见 `com-contract.md:57`）。
- 异常（busy、断连、结束后对象失效）全部吞掉，只在诊断开关下记一条；不重试。
- 锁外置 `showObservationPending = 1` 并 `RequestPresentationDescriptorRefresh()`（只写纯值并唤醒 owner）。
- 保留 `PptPerfTrace` 的 `managed-request`、`view-get`、`invoke` 区段，去掉 `mailbox-wait`、`owner`、`command-precheck`；`Scripts/analyze-ppt-navigation.py` 对缺失邮箱区段只记备注，不算错误。

### 3.2 root 互斥

直连在业务线程上借用 owner 持有的放映窗口 RCW；owner 替换或释放这个 RCW 时必须等借用结束。只需要在三处释放/替换点加 `lock (rootGate)`：

| 位置 | 现状 |
| --- | --- |
| `FullCleanup`（`PptCOM.cs:552-560`） | 释放 window → presentation → application 并清空字段 |
| `ObserveBoundShow` Count=0（`:1397-1400`） | 清空并释放旧窗口 |
| `ObserveBoundShow` 换窗安装（`:1458-1463`） | 安装新窗口、释放旧窗口 |

锁内只做“字段赋值 + 释放”，不做其他 COM 读取。owner 的观察读取不加锁（两线程都在 MTA，同一 RCW 并发调用合法，Office 端自己串行）。Office 卡死时直连卡在锁内，owner 的清理会跟着等——与现在 owner 自己卡在 Office 调用里等价，不新增退出风险，但写进规范。

线程模型前提：业务线程与 owner 都在 MTA（主线程 `COINIT_MULTITHREADED`，其他线程未初始化 STA）。实现时在直连入口用 `CoGetApartmentType` 断言一次（Debug 日志），避免以后有人把业务线程改成 STA 导致跨套间调用。

### 3.3 删除

| 删除项 | 位置 | 理由 |
| --- | --- | --- |
| Next 结束页预检与 `polling == 1` 重复预检 | `ExecuteOwnerCommandCore` `:1926-1942` | 用户裁定不再拦截 |
| `polling` 字段及其维护 | `:164`、`:1468-1469`、`:1510`、`:1961` | 只为上项服务 |
| `GetCurrentSlideIndex(object window)` | `:1798-1806` | 只被预检使用（`GetCurrentSlideIndexFromView` 保留，Observe 在用） |
| `ExecuteOwnerCommandCore` 的 Next/Previous 分支 | `:1926-1962` | 翻页不再进邮箱；`SlideShowOwnerOperation.Next/Previous` 枚举值保留，只作诊断区段的操作标签 |
| `HasPendingNavigationRequests` 与 ROT 让出：`CanDeferRotDiscovery`、`rotScanDeferredLastPass`、`DeferRotScan` 及扫描器内 11 处检查点、`pending`/`deferred` 参数 | `SlideShowSession.cs:303-316`；`PptCOM.cs:961-969`、`:988-1139`、`:1239-1276` | 只为“翻页在邮箱里时让 ROT 让路”存在，翻页移出后恒为假。检查点都是取得之前的提前 `return null`，删除不改变 `finally` 释放 |
| `DiagnoseComStatus()` | `:2012` 起 | 从未被调用；内含链式 dynamic 读取，属于规定禁止的写法 |

保留：其余 owner 命令（ExitShow、ExitAnnotation、View、Activate）仍走邮箱；观察、描述符、批注工具、ROT 维护的顺序不变；所有取得仍逐笔释放，不用 GC/FinalRelease 代替。

## 4. 防墨迹错页

### 4.1 现状

原生只在“raw 页码 == 描述符页码且 pageStatus 为 Valid”时信任当前页（`IdtPlug-in.cpp:1219-1223`）。raw 页码和描述符都由 owner 观察后才更新；Office 已换页、owner 还没观察到的这段时间里，旧页仍被信任，这时落笔会写到旧页上。动画期间这段时间是 0.2–0.8 s。控件翻页、键盘、翻页笔都有这个窗口（现状问题，不是本次引入）。

### 4.2 改法：换页事件到达即标记页面待定

- `SlideShowSessionCache` 新增 `MarkPagePending()`：`++generation`；若当前为 Active 且有上次发布的描述符，就发布一份“同场忙碌”形状的状态：lifecycle 不变，`pageStatus = "Unknown"`，描述符为上次发布值的副本，`status = "TransientBusy"`、`currentSlideId = null`、`slideIds = []`，窗口句柄与进程号保留（与 `PresentationDescriptor.cs:451-456` 的既有 busy 形状一致）。为此缓存需要保存上次发布的描述符副本（纯值）。
- `SlideShowNextSlide`（DISPID 2013）事件处理 `SlideShowChange` 把 `PageChanged()` 换成 `MarkPagePending()`。PowerPoint 在**切换到下一张幻灯片之前**触发这个事件；只推进动画、不换页时不触发。
- owner 随后照常观察、刷新描述符，发布新页的 Valid；`Publish` 的 generation 检查保证换页前就开始的观察结果不会覆盖待定状态。

### 4.3 原生侧不用改

收到这份状态后，原生按现有“同场 busy”路径处理（已有逻辑，均在 `IdtPlug-in.cpp`）：

- `ResolvePptControlPage` 对 TransientBusy 返回未知页（`PptSession.cpp:19-21`）→ 不是基础控制 → 走“同场同绑定，只暂停输入、保留墨迹目标”（`:1407-1415`），不撤画布；
- 页码显示保留旧值，页面模式为 Pending（`:1532-1538`）；
- raw 页码未被改写，`PptInfoState.CurrentPage > 0`，后续翻页照常派发（`:850-853`）；
- owner 发布新页 Valid 后，按原路径发布新目标并解除暂停（`:1440-1472`）。

效果：控件、键盘、翻页笔换页时，从事件到达起旧页就不再接受墨迹，错页窗口从 0.2–0.8 s 缩到事件送达的延迟；点出动画（不换页）不会暂停墨迹，也不会闪“等待”。

### 4.4 不覆盖的情况（记录，不在本次处理）

- 没有事件的轮询模式（事件接口不可用、部分 WPS）：仍靠 owner 观察，窗口与现状相同。
- 用户已确认（2026-12-15）“上一页”同样触发 `SlideShowNextSlide`，Previous 返回后不需要额外标记待定。

## 5. 原生侧

- `NextPptSlides(int check)` 改为 `NextPptSlides()`，固定传 `false`（`IdtPlug-in.cpp:659-683`、`IdtPlug-in.h:46`、调用点 `:853`）。
- 在途门 `pptUiPageCommandOutstanding` **保留**：直连后一条命令只有约 3 次往返（动画中 50–180 ms），门只会合并 0.2 s 内的连按，起到限速作用，避免 Office 卡住后积压一串翻页；若实机仍觉得连按被吞，再改成计数上限。
- 等待提示（加载环）、白板往返 epoch 检查、`RequestShapeEditorFocusLoss()`、翻页后的 `FocusPptSession`、结束页按钮映射为“结束放映”：保持不变。

## 6. 规范更新

- `ppt-interop/com-contract.md:54`：owner 独占的例外——Next/Previous 在调用线程直连，借用放映窗口 root 须持 `rootGate`，临时 View 在 `finally` 释放；owner 替换/释放该 root 须持同一把锁。
- `ppt-interop/native-session-ui3.md:200`：“先观察再处理邮箱”只约束仍走邮箱的命令；删除 Next(check)/`polling` 结束页保护的描述，写明“结束页可绘制，Next 不再拦截退出”。
- `native-session-ui3.md` 加一条：`SlideShowNextSlide` 事件即发布同场待定（TransientBusy 形状），原生按同场 busy 只暂停输入。
- `native-session-ui3.md:304`、`:310` 诊断与测试描述里的邮箱区段相应调整。

## 7. 风险与回退

- 直连与 owner 并发调用同一 Office：两边都在 MTA，COM 由 Office 端串行，合法；唯一风险是 RCW 释放竞争，由 `rootGate` 覆盖。
- 去掉结束页预检后，原生页码落后时按 Next 会让 PowerPoint 按自身规则在结束页上再前进一步而退出放映：用户已接受。
- 回退点：托管与原生改动各自一个提交；规范单独一个提交。

## 8. 不做

- 不改 COM 接口、TLB、描述符 JSON schema。
- 不改其他 owner 命令、观察内容、ROT 发现逻辑本身。
- 不用模拟键盘翻页；不处理轮询模式下的错页窗口。
