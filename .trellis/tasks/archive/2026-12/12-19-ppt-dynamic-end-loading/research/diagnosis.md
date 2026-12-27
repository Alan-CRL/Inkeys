# 结束放映页调查记录

基线为 bugfix/draw 的 566ce5b8。附件只作只读分析，未复制进仓库。实验使用本地夹具，未运行 Office。

## 2026-12-20 对照 Inkeys2 20261019a

本地标签解析为 7a2e07837813566069f7e0c922c7806acc4c82a2。与发布准备提交 3bfc8cfc 相比，PptCOM 目录、智绘教/IdtPlug-in.cpp 和智绘教/PptCOM.dll 无差异。以下旧版行号均按标签定位，可用 git show 20261019a:PptCOM/PptCOM.cs 核查。

- 第 1461–1488 行直接读动态 View.Slide.SlideIndex 和 Slides.Count。第 1175–1258 行在放映活动时周期或强制轮询。非 busy 的当前页异常仅写当前页 -1，保留已读的总页数 N。第 222–225 行的 busy 列表不含 0x80004005。第 1221 行的页号比较决定额外轮询，未限制第 1232 行异常处理。第 552–570 行的换页回调也会写 -1。真实结束第 607–614 行同时清空两项。
- 智绘教/IdtPlug-in.cpp:2319、2335 依总数区分场次，1584、1611、3628–3645 用 -1 显示占位和退出按钮。578–586 与 PptCOM/PptCOM.cs:1582–1591 最终调用 View.Exit。旧版 Next 的预检见 1512–1568，不能用它解释未收到换页回调时的周期读页结果。智绘教/IdtDrawpad.cpp:1654–1657、1801–1804 比较页码和总数处理换页，不具备 Inkeys3 的描述符与 UI 回执合同。
- Inkeys3 在 10ea1e0d 的 PresentationDescriptor.cs 已以 State=5 分类。0eb1c7c5 的 PptCOM.cs:1189–1195、1229 已在观察时对其他状态读取 Slide 并将异常降为 Unknown。沿用到当前的关键差异是页异常影响整场控制资格。12 月的直连翻页改动并非这一分支的起点。

对发布标签中的智绘教/PptCOM.dll 做内存加载，用三页动态替身、独立页码槽调用 SlideShowChange。未调用 Next，正常第 2 页为 2/3，令 View.Slide 抛 0x80004005 后为 -1/3，polling=1。此时调用 EndSlideShow 成功触发替身 Exit 一次。恢复到第 1 页后为 1/3，显式发送结束事件后为 -1/-1。此实验验证旧版事件处理和退出入口。现场两次越过放映终点时没有 2013，相关轮询由标签源码核对。

在 Inkeys3 随附 DLL 上用现有 ServerHarness 从 2/3 开始，不发 Next，向 view.Slide 连续注入两次同码异常。两轮均为 raw=2/3、Unknown/Unknown/Unavailable，退出执行器返回 0，未调用 Exit。随后给出有效第 1 页，观察恢复为 Active/Valid 及 1/3。另测 State=5 加同码错误得到 Active/EndScreen 和 -1/3，窗口数归零得到 Inactive。两个版本使用不同入口，验证的是相同页输入下各自状态处理。没有启动 Office，未实测隐藏页或外部遥控器。

Microsoft Learn 的 Common HRESULT Values 将 E_FAIL 定义为未指定的失败。SlideShowView.CurrentShowPosition 的定义是当前放映中的相对位置，自定义放映不保证与文稿索引一致，文档没有规定结束页返回 N+1。故重复失败只能作为兼容推断。若普通页和结束页给出完全相同的观察，现有字段不足以严格区分。

## 补充日志确认的故障链

2026-12-19T23-54-46.log 共 6326 行，构建号同为 3.0.0-dev.14163。两场都从第 7 张继续前进，Next 已返回，随后的观察反复失败。日志行号按原文件从 1 开始。

| 证据 | 第一场 | 第二场 |
| --- | --- | --- |
| 最后一次成功取得 SlideIndex=7 | 1456 | 5173 |
| Next 完成 | 1479，23:54:54.737，2.36 ms | 5188，23:55:13.121，2.52 ms |
| 放映窗口数为 1、幻灯片数为 7 | 1487、1495 | 5196、5204 |
| 同一 View 的 State=1，随后 Slide 抛 COMException 0x80004005 | 1501、1503，23:54:54.742 | 5210、5212，23:55:13.126 |
| 非 busy，随后维护记录为 Unknown | 1506、1591 | 5215、5300 |
| 至放映结束通知前 | 29 次失败，最后一次在 3816 | 11 次失败，最后一次在 6021 |
| 2014 事件、返回桌面、Inactive | 3825、3828、3904 | 6030、6033、6102 |

按每次失败的 View 对象编号配对前一个 State，并核对本轮放映窗口、两次 Count 及错误分类。40 次均为 State=1、窗口数 1、总页数 7、busy=0，各场的窗口对象分别保持 28、571。单次 Slide 失败最多 0.314 ms。从首次失败到 2014 回调按 QPC 分别约 14.20 秒、4.96 秒。期间的 28 和 10 条 owner.maintenance 全部为 Unknown。第一场第 2981、3250 行的白板往返晚于首次失败，第二场没有白板往返。

全文件 90 次 State 均成功返回 1，14 次 Next 均已返回，没有 Exit 调用。第 117 行 cp.advise.end 成功，存在 2013、2011、2014 等事件，不能认定为纯轮询。两次末张前进后直到 2014 都没有新的 2013，不能等待下一次换页事件才重试。第 6291 行服务汇总 dropped、event_dropped、output_failures 均为 0。没有 PptGate、PptPerf 或原生按钮轨迹，无法确认具体点击、拦截位置及最终由谁退出。只凭这两份日志也不能确认注册故障导致 State=1。

## 按现场返回值重放

Windows PowerShell 加载 Inkeys/PptCOM.dll，核对 Server 实际程序集路径。用下文的 ServerHarness 将 Slides 扩至 7 张，当前页为 7，窗口数 1。保留 State=1 并仅在 view.Slide 注入 COMException(0x80004005)。三次观察与刷新均保持 raw=7/7、revision=3、Unknown/Unknown/Unavailable。每次退出执行器检查均返回 0，Invoked 为空。解除注入后同场恢复 Active/Valid。将 State 改为 5 且保持 Slide 故障，得到 -1/7、Active/EndScreen/StableSlideIds，退出执行器调用一次 view.Exit。窗口数归零后转为 Inactive。该实验覆盖托管观察、发布与退出执行器，未模拟鼠标或实际 PowerPoint。

## 首份附件的证据范围

2026-12-19T22-04-28.log 第 3–4 行为 3.0.0-dev.14163、win64、Windows 10.0.19045。不能据此确定 Office 版本、注册状态、事件订阅结果、具体操作时刻或二进制与本地一致。

- 第 101/124、134/154、187 行记录 22:06:02.317、22:06:29.337、22:06:50.893 三次从桌面进入 PPT。前两段分别于 22:06:27.340 和 22:06:49.240 返回桌面。未记录是哪种操作触发。
- 第 201–206 行在第三段出现 uiReady=true、inputReady=true，22:06:54.468 恢复 selection-output。第 220/240、260/280 行记录两次白板往返。第 243 行 22:07:16.195 在白板返回后显示 selection-output 等待、uiReady=false、inputReady=false，未看到配对的 ready。该行没有放映页身份，不能定位为首次卡住。
- 第 308、310、324、336 行记录 22:09:00.917 再入白板、主栏解绑时 env=ppt、22:09:05.707 程序关闭。第三段未见 PPT 到桌面的提交。白板隐藏控件与退出放映含义不同。
- 全文没有 PptCOM、PptGate、PptPerf、PptSync 记录。UI3Diag 有与白板切换重叠的翻页控件失败计数，未携带本次页面回执。Draw3Diag 的 unload.loading 是缓存保留计数，不能用来识别控件等待原因。

## 代码如何同时阻断绘制和退出

1. PptCOM/PresentationDescriptor.cs:123–149 的 View、State、Slide 逐成员走 dynamic。HWND 有单独的类型接口例外。PptCOM/PptCOM.cs:1812–1839 即使没有事件也会维护绑定并重新观察。
2. PptCOM/PptCOM.cs:1604–1623 的放映窗口 Count=0 表示真实结束。仍在放映时，1654–1671 读 State=5 后跳过 Slide，1699–1709 写 raw=-1/N 并按变化请求描述符。缺失成员按 1504–1515 分类，State 缺失或非 5 还需有效 SlideIndex。非断连读取异常或非法页走 1713–1726 或 1670–1671 的 ObserveUnknown，保留旧 raw。
3. PptCOM/PptCOM.cs:1550–1554、593–600 把生命周期降为 Unknown，下一次刷新发布 Unknown/Unknown/Unavailable，绕开描述符读页。只修 PresentationDescriptor.cs:371–412 会漏掉这一条路径。重复失败可以保持同一状态版本，重新取得有效证据后可自动恢复。
4. Inkeys/IdtPlug-in.cpp:1547–1561、1586–1609、1666–1689 要求 Active 才开放控制。旧 token 仍可存在，但 IsCurrentPptSession 在 126–130、2097、2143 会拒绝命令。托管端 PptCOM/PptCOM.cs:324–330 和 PptCOM/SlideShowSession.cs:192–197、548–567 也拒绝未通过场次校验的退出。由此可能在调用 Office 之前就失败。
5. 同场且已有目标时，Inkeys/IdtPlug-in.cpp:1758–1778 暂停写入，1886–1913 保留旧数字并置 Pending。Inkeys/Inkeys/UI/Ppt/Ppt.cpp:142–150 在可见、非连续翻页且无其他故障覆盖时产生 pagePreparing。Inkeys/Inkeys/UI/PageControl/PageControl.cpp:1134–1160 将其显示成等待。导航请求未返回与画布 Recovering 也可以产生相似显示。
6. 若生命周期仍是 Active，要区分另一条路径。PresentationDescriptor.cs:568–648 独立重读 State 并校验所有 SlideID。已知 EndScreen 且总数可信、拓扑失效时可能只有基础控制。Inkeys/Inkeys/Business/PptSession.cpp:14–32 要求 raw 和描述符一致。有效场次的 HWND=0 单独不足以解释退出也失效。核对非零窗口归属、可信目标、Present 和 UI 回执后再判断。

## 无窗口对照

使用 Windows PowerShell 进程先加载 Inkeys/PptCOM.dll（SHA256 前缀 106FA5BB7CE3），再从现有 PptCOM.Tests/bin/Release/PptCOM.Tests.exe 反射构造 ManagedCompatibilityTests.ServerHarness。核对实际 Server 程序集位置。将 FakeGraph 应用名称和 Caption 设为 Microsoft PowerPoint，窗口集合数为 1，普通页用 Slides.Items[2]。逐次调用 Observe、RefreshPresentationDescriptorIfNeeded(false)、GetSlideShowState(0)、Command(ExitShow,false)，并检查 Invoked。命令执行在替身对象上，不测试原生按钮或 Office 退出结果。

| 同一场次的输入 | raw | 生命周期 / 页 / 描述符 | 退出 |
| --- | --- | --- | --- |
| 末张，随后移除 State 但保留合法 Slide | 3/3 | Active / Valid / StableSlideIds | 调用 view.Exit |
| 移除 State 和 Slide，连续观察三轮 | 3/3 | Unknown / Unknown / Unavailable，三轮 revision 均为 3 | 均返回 0，无调用 |
| State=1，Slide 不可读 | 3/3 | 同上 | 返回 0 |
| 恢复 State=5，仍无 Slide | -1/3 | Active / EndScreen / StableSlideIds | 调用 view.Exit |
| State getter 注入 busy 或类型库错误 | -1/3 | Unknown / Unknown / Unavailable | 返回 0，清除故障后恢复 |
| 返回末张，再将窗口数置 0 | 3/3 → -1/-1 | Active / Valid → Inactive / Unknown | 真实结束后拒绝旧命令 |

另用 Build-DispatchFixture.ps1 生成 ARM64 与 x64 夹具。ARM64 PowerShell 在随附 DLL 上调用 DispatchFixtureTests 的 Scope 和 Read，先读普通页，再用夹具 Exit 设置模拟 State=5，并令随后 Slide 读取失败。WithTypeInfo 和 NoTypeInfo 均得到 EndScreen、StableSlideIds、3 个 ID。夹具拒绝 PowerPoint 窗口 IID，Read 使用零窗口解析器。TypeInfoFailure 在普通页已得到 Unknown/Unavailable。无类型信息和损坏类型库是不同条件。夹具模拟状态由 NativeDispatchFixture.cpp:248 设置，不能证明真实提供方的返回值。

## 本次验证边界

- 现有托管测试单独运行通过。现有 ARM64 Debug 的 --ppt-session-only 和 --page-control-only 均退出 0。
- ARM64 PowerShell 新进程单独执行 DispatchFixtureTests.Run，随附 DLL 下 47 项零失败。
- 直接执行现有测试 EXE 的 CLR 是 x64，首次传 ARM64 夹具报 Win32=193。改用 x64 夹具后，组合运行 47 项中有 3 项诊断断言失败，见 DispatchFixtureTests.cs:740、792、796，涉及 RCW 汇总、Unadvise 和连接点计数。测试目录 DLL 哈希前缀 AF1721D740FE 与随附 DLL 不同。进程架构、测试顺序和 DLL 均有差别，原因待隔离。没有证据把这些失败归到结束页。
- 仅构建测试夹具，未重建产品或替换 DLL，未启动 GUI。以上结果不等同于故障机实测。

## 2026-12-20 菜单加载与退出准入

现有附件只确定两段从 7/7 前进后的 Slide 失败。右键菜单单独出现时的成员、返回码及恢复过程仍未确定。Office 忙碌、读取失败以及单纯等待页面准备都可能显示相似提示。Microsoft Learn 的 SlideShowView.State 没有单独的菜单状态，Threading support in Office 说明 Office 可能延迟或拒绝调用，GUITHREADINFO 中的菜单标志需要实测其在 PowerPoint 的覆盖情况。

主栏 ConfirmEndShow 与翻页控件 EndShow 共享原生业务线程的场次校验。Inkeys/IdtPlug-in.cpp:126–130、1689、2097、2143–2150 在派发时和确认后核验当前控制资格。PptCOM/PptCOM.cs:324–330、PptCOM/SlideShowSession.cs:192–197、548–567 再验证 Active、请求和身份。生命周期 Unknown 可导致确认框尚未出现就丢弃请求。没有原生点击轨迹时，无法断言某次物理点击在哪一层被拦截。

用 Windows PowerShell 预加载 Inkeys/PptCOM.dll，逐例新建现有 ServerHarness，从同一场有效页开始。pagePending 经 SlideShowChange 触发，descriptorBusy 仅在强制刷新描述符时注入 view.Slide 忙碌。其余故障走 owner 观察和刷新，最后调用测试入口 Command(ExitShow,false)。Busy 为模拟 0x8001010A，EFail 为 0x80004005。以下为测试记录，attempts 列为执行器访问的成员。替身未打开 PowerPoint 或右键菜单。

- valid Active/Valid/StableSlideIds session=1 exit=1 attempts=window.HWND,window.View,view.Exit invoked=view.Exit
- pagePending Active/Unknown/TransientBusy session=1 exit=1 attempts=window.HWND,window.View,view.Exit invoked=view.Exit
- descriptorBusy Active/Unknown/TransientBusy session=1 exit=1 attempts=window.HWND,window.View,view.Exit invoked=view.Exit
- slideBusy Unknown/Unknown/Unavailable session=1 exit=0 attempts= invoked=
- slideEFail Unknown/Unknown/Unavailable session=1 exit=0 attempts= invoked=
- stateBusy Unknown/Unknown/Unavailable session=1 exit=0 attempts= invoked=
- identityBusy Unknown/Unknown/Unavailable session=1 exit=0 attempts= invoked=
- exitBusy Active/Valid/StableSlideIds session=1 exit=-1 attempts=window.HWND,window.View,view.Exit invoked=

## 2026-12-20 等待期间回退

右键菜单的实际表现留到实测。检查点包括 Inkeys/Inkeys/UI/Ppt/Ppt.cpp:142–150、Inkeys/Inkeys/UI/PageControl/PageControl.cpp:1028–1054、1158–1160、Inkeys/IdtPlug-in.cpp:126–130、1689 和 PptCOM/PptCOM.cs:2336–2385。需分清页面准备、已有命令未完成和整个放映资格失效。前两份日志未记录原生点击命中，不能从缺少 Previous 调用推断按钮一定在 UI 层禁用。

Windows PowerShell 在进程中先加载 Inkeys/PptCOM.dll，再用现有 ManagedCompatibilityTests.ServerHarness 创建独立场次，调用公开的 PreviousSlideShow() 并记录 FakeAccessor。pagePending 使用 SlideShowChange，slideEFail 在 owner 观察时令 view.Slide 抛 0x80004005，descriptorEFail 只在描述符刷新时注入同一异常，done 设 State=5 并保留 Slide 故障，closed 将放映窗口数置零。只验证托管派发，未操作原生 UI 或 Office。

- valid Active/Valid/StableSlideIds raw=2/3 calls=window.View,view.Previous invoked=view.Previous
- pagePending Active/Unknown/TransientBusy raw=2/3 calls=window.View,view.Previous invoked=view.Previous
- slideEFail Unknown/Unknown/Unavailable raw=2/3 calls= invoked=
- descriptorEFail Active/Unknown/Unavailable raw=2/3 calls=window.View,view.Previous invoked=view.Previous
- done Active/EndScreen/StableSlideIds raw=-1/3 calls=window.View,view.Previous invoked=view.Previous
- closed Inactive/Unknown/Unavailable raw=-1/-1 calls= invoked=

## 2026-12-20 09:58 实测复盘

测试盘 EXE 的 SHA256 前缀为 58EE84D5，和上一版 x64 Release 完整哈希相同，内嵌 DLL 前缀 27ECB26A。2026-12-20T09-58-16.log 第 4394–4407 行首次出现 State=1、Slide E_FAIL，随后读取应用 Name 和 Caption，直接释放窗口和文稿，进入 Unknown。共 22 次均为窗口数 1、总数 7，且均出现同样的查询与 Unknown。日志只有 scalar，没有名称原文，不能断定实际软件品牌。

首版额外要求解析后的 provider 等于 PowerPoint，导致兼容读页已经生成 -1 仍被丢弃，快速和全量描述符也存在同一限制。原用例固定英文名称，还把 WPP 失败写成了期望值。新增名称与标题冲突、WPP、空名称回归后，在首版得到 18 个失败断言。现已去除三处名称依赖，保留 provider 元数据用途和已有忙碌、断连、临时黑白屏、异常阶段保护。

新 DLL 前缀 D75972BF。七页模拟重放中 Microsoft PowerPoint、WPP、Presentation、空名称均从 7/7 同轮进入 Active/EndScreen 和 -1/7，保留七个 SlideID，回退与退出均派发，恢复 5/7 后能识别真实关闭。托管测试通过，ARM64 独立 IDispatch 48/48；x64 组合测试仍是已有的三项诊断断言失败。新版 x64 Release 的内嵌 DLL 已核验。故障机及右键菜单仍待实测。
