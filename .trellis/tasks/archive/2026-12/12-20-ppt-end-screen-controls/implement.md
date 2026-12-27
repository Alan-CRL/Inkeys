# 实施及验证顺序

基线 66033045 已含父任务改动。子任务通过规划评审后启动，保留父任务关联与其余工作区变更。

1. [ ] 先补能暴露 R1、R2 的测试。用实际 Draw3 普通准备状态经过投影、PageControl 点击、业务排队、模拟 COM 调用，覆盖结束页等待及就绪两种状态、无总数、500 ms 前后、滚轮、回退未完成或已完成时旧图标再次按下。断言调用次数、方向及无额外 Exit。
2. [ ] 修复分页交互和等待外观，分离结束图标与执行动作，检查 IdtPlug-in.cpp 的控制页覆盖、在途释放和主栏独立确认。保留真实失败提示、长按限制和白板隔离。补 R3 的取消、确认、换场、断连与旧请求回归。
3. [ ] 针对 R3、R4 先用 ManagedCompatibilityTests 和 DispatchFixtureTests 重放 7/7、5/7、State=5 缺总数、HWND 忙碌、State 缺失或异常、RPC 失败、快读与全读冲突。再收窄 PptCOM.cs、PresentationDescriptor.cs 的失效处理。核对实际发布快照及导航调用，涵盖 WPP、未知名称和空名称。
4. [ ] R5 单独核验提示环区域、正常箭头与故障态。回归结束页独立书写、回退、重新进入及过期回执。更新受影响的互操作规范，明确分页 Next 与主栏 Exit 的区别。
5. [ ] 验证构建、测试及资源，记录命令、退出码和未覆盖的实机行为。基线离屏另有 45 次网格及预览失败，x64 组合夹具有 3 项诊断失败，逐项对照，禁止以放宽断言掩盖失败。

## 验证入口

每次 MSBuild 在同一 PowerShell 调用中按仓库规则规范化 Path，设置 MSBUILDDISABLENODEREUSE=1，动态定位原生 ARM64 MSBuild。完整构建至少预留五分钟。

- 托管改动后构建 PptCOM.Tests/PptCOM.Tests.csproj /p:Configuration=Release /p:Platform=AnyCPU，运行 PptCOM.Tests/bin/Release/PptCOM.Tests.exe。用 Build-DispatchFixture.ps1 分别生成 arm64、x64 夹具，使用 --dispatch-fixture 和相应 DLL 绝对路径。同步 Release DLL，核实 TLB 是否变化。
- 构建 InkeysRepo.sln /p:Configuration=Debug /p:Platform=ARM64。运行 Build/ARM64/Debug/InkeysHeadlessTests.exe 的 --ppt-session-only 和 --page-control-only，另运行同目录 Inkeys.exe 的 --state-mode-production-test 和 --bar-eraser-offscreen-test。后者实际执行 PageControl 的离屏像素断言。
- 用 InkeysRepo.sln /p:Configuration=Release /p:Platform=x64 验证实测配置，使用 Assert-EmbeddedPptCom 比对随附 DLL 与内嵌资源，记录 EXE 与 DLL 哈希，运行 git diff --check。
- 实机待测项包括纯 dynamic、WPS 或其他兼容宿主、隐藏尾页、外部跳转、回退和退出、右键菜单、笔迹隔离。保留 PptGate 与生命周期记录，区分按钮命中、请求发出、宿主行为与画布可写。未经授权不启动交互 GUI。

## 2026-12-20 最终验收与归档

- 已完成 R1–R5 对应的实现与回归检查，提交 fc6d2e99。画布准备期间可尝试上下翻页，结束页前进只请求 Next，主栏退出独立核验场次。连续前进逐次核实真实页，回调待定时仅保留同场显示数字，换场或无总数结束页不沿用旧数字。
- 用户反馈右键菜单翻页正常，最新 x64 Release 实测包 retest-52A4B62B 在当前环境实测通过。EXE SHA256 为 62B75F5D645D92DD5132E4FBDB9AEB57EF714378D3454940032DE270CA06AC43。未逐项确认每个宿主或测试模式。
- Release AnyCPU 托管测试通过，ARM64 IDispatch 夹具 49 项通过。ARM64 Debug 和 x64 Release 完整构建与内嵌 DLL 校验通过。页码、放映场次、状态模式测试均退出 0。x64 组合测试保留基线 3 项 COM 诊断失败。此前离屏测试仍有 45 项网格预览断言失败，加载相关的 24 项失败已消除。
- INKEYS_PPT_FORCE_POLLING=1 可跳过事件订阅，保留 COM 发现和动态读取。该模式无法复现注册表或类型库损坏。用户决定原 Win7 机器留待后续复测，本次归档不将该环境记为通过。
