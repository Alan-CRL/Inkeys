# 后续执行与验证

## 已完成的调查

- [x] 按两场放映关联末张、Next、State、Slide、Unknown 和 2014，详见 research/diagnosis.md。
- [x] 用随附 DLL 在七页无窗口夹具复现同一错误及退出被拒绝，验证标准结束页和真实退出对照。
- [x] 核对 Inkeys2 标签的轮询、事件、绘制和退出路径，并在 Inkeys3 模拟非末页、无 Next 的同码异常。

## 实施与回归范围

1. 用现有 ServerHarness 与描述符夹具重放 7/7 取页失败、非末张无 Next、直接读到 -1、State=5、有效真实页回退、放映归零。核对同一轮产生 -1/N、Active/EndScreen、无第二轮等待，并验证快读和全量读取结果同义。与先前独立记录的三项诊断断言失败分开报告。
2. 调整 PptCOM/PptCOM.cs 的当前页生成和 PptCOM/PresentationDescriptor.cs 的读页解释。保留 busy、断连和场次校验，核对 COM 释放配平。只在证据显示现有消费方不兼容时调整下游。
3. 回归总数缺失、初始 -1/-1、SlideIndex 抛错、暂停和黑白屏、换窗换场、普通跳页、事件和轮询、长按松手和 WPS。验证结束页不依赖页序，原始页与描述符不一致时暂停写入。
4. 验证同场主栏退出确认和取消、结束页控件直接退出、旧请求拒绝，独立画布与回退页不串墨。实机观察隐藏尾页、外部翻页、菜单及恢复，未验证项单列。回退时保持托管源码和随附产物同版。

5. 复现 R5 的三种情况，分别为 View.Slide 抛 0x80004005、结束页已识别但画布尚未就绪、已有命令尚未返回。沿 PageControl 命中、业务队列、场次检查、PreviousSlideShow 和 View.Previous 验证实际调用次数。检查持续等待时可重试、同一在途请求不重复、普通前进不误退出、回退任意实际页后恢复、旧回执失效、跨场拒绝。右键菜单仅在后续实测观察。

## 验证入口

- 通过 vswhere 定位已安装的 ARM64 MSBuild。每次 MSBuild 在同一 PowerShell 调用先保存有效 Path，Remove-Item Env:PATH -ErrorAction SilentlyContinue，若路径丢失恢复有效值，设置 $env:MSBUILDDISABLENODEREUSE='1'。构建至少预留 5 分钟。
- 用 MSBuild 构建 PptCOM.Tests/PptCOM.Tests.csproj /p:Configuration=Release，运行 PptCOM.Tests/bin/Release/PptCOM.Tests.exe。按实际 CLR 架构运行 PptCOM.Tests/Build-DispatchFixture.ps1 -Architecture x64 或 arm64，再以 --dispatch-fixture 和对应 NativeDispatchFixture.dll 绝对路径运行测试。
- 若修改托管代码，按互操作规范重建 Release PptCOM，同步 Inkeys/PptCOM.dll 并核验哈希，TLB 有变化时同步同次产物。用 MSBuild 构建 InkeysRepo.sln /p:Configuration=Debug /p:Platform=ARM64，核验内嵌 DLL。
- 分别执行 Build/ARM64/Debug/InkeysHeadlessTests.exe --ppt-session-only 和 --page-control-only。检查 git diff --check 和范围。实机 Office 验收单列，GUI 需另获授权。

## 2026-12-20 实施结果

- 同步修改托管观察与描述符，普通 PowerPoint 取 Slide 的兼容错误保留 Active，发布 -1/N 和 EndScreen。原生 Pending 将当前操作与稳定显示数字分开，等待时允许手动回退与前进，保留在途防重、长按及工作区保护。
- Release 托管测试通过。ARM64 单独运行 IDispatch 夹具 48 项全部通过。x64 组合运行修改前 47 项中有 3 项诊断断言失败，修改后 48 项中仍为同三项，涉及 RCW 汇总和连接点解绑诊断。未改变这些断言。
- ARM64 原生 MSBuild 构建 InkeysRepo.sln Debug ARM64 退出 0。已同步随附 DLL，TLB 未变，Assert-EmbeddedPptCom 确认 EXE 内嵌 DLL 与 Release 产物一致。--ppt-session-only、--page-control-only 和 --state-mode-production-test 均退出 0。
- 指定 ccs-xxy-codex/gpt-6.2-sol 独立复审了内联关键代码。复核其提出的 Pending(-1,-1) 可能阻断 Next 的疑点，UI 的 PublishPageState 只更新自己的 pageState，派发读取单独的 PptInfoState 原始槽。现场合法 -1/N 仍能转发手动 Next，真实关闭 -1/-1 仍拒绝，未放宽关闭保护。
- 真实 PowerPoint 的隐藏页、跳转、遥控器、回退墨迹与右键菜单待实测。本轮未启动交互窗口，未提交或推送。

## 2026-12-20 最终验收与归档

初版提交 66033045，后续修复见[结束页控制子任务](../12-20-ppt-end-screen-controls/implement.md)，提交 fc6d2e99。用户反馈当前环境实测通过，同意结束本次任务。原 Win7 机器暂不可用，未确认该机根因或修复效果。后续可对照默认模式和强制轮询，核对实际事件订阅、结束页识别、双向翻页、书写和退出。
