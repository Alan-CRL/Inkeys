# Draw3 RTS 启动回退：实施与验证记录

日期：2026-10-18。用户已批准 design.md；代码修正与当前授权内的自动验证完成。任务保留现场验收项，不执行 commit / push。

## 交付行为

- Extended 的 PacketDescription、InputConfiguration 或 Enable 失败，完整安全清理后使用新实例尝试一次 BasicXY；包含现场 SetDesired 成功但 Enable=0x80070057 的路径。
- RTS 安全失败后由 Host 选择 Win32Mouse。正常 RTS 与窗口鼠标绘制互斥，旧 Draw2 不重新加入产品编译。
- 每个 RTS attempt 独立监督并完成取消/join；候选 Down 发布门、callback 关闭/排空和 COM 强引用覆盖旧实例清理。Disable/Remove/drain 无法证明停产时保留既有致命边界，不继续降级。
- 鼠标使用真实 Coordinator；owner 线程负责捕获、取消和队列停止屏障，producer 排空先于最终保存、drawing join 和下一代 Reset。
- InputReady 保持进度 ordinal/权重，记录实际输入模式和 RTS profile/stage/HRESULT；Host→ULW 日志描述已修正。

## 最终自动验证

| 验证 | 实际结果 | 证据 |
|---|---|---|
| InkeysRepo.sln，Debug / ARM64，ARM64 原生 MSBuild | 退出 0，Build succeeded，0 Error(s)，200 Warning(s)，耗时 00:01:54.16 | TestResults/draw3-rts-startup-build-05.log |
| InkeysHeadlessTests.exe --no-window | 退出 0，最终 PASS animation correctness | TestResults/draw3-rts-startup-headless-02.log |
| 新 RTS 测试确实运行 | [Draw3RtsStartup] PASS (production orchestration/gates; no COM provider or HWND) | 同上第12行 |
| 新鼠标测试确实运行 | PASS Draw3 mouse input lifecycle and stop interleaving | 同上第13行 |
| 独立全范围静态检查 | 无剩余阻塞缺陷 | research/code-review.md |
| git diff --check --ignore-submodules=all | 退出 0 | 根代理最终检查 |
| 格式及工程 XML | 21 个源码/测试/规范文件 UTF-8 可解码，已有文件 BOM 保持、全部纯 CRLF；3 个项目/filters XML 解析通过 | 根代理字节检查 |

构建从 vswhere 查找当前 VS 安装，再选择 MSBuild/Current/Bin/arm64/MSBuild.exe；本机实际使用 VS 18 Community 的 ARM64 MSBuild 和 v143 14.44.35207。命令使用 /m:1 /p:Configuration=Debug /p:Platform=ARM64 /nodeReuse:false。未更换 SDK/toolchain、未修改依赖版本或现有构建系统；工程改动仅登记本任务新增头和测试。

最终 headless EXE 的修改时间为19:52:38，已包含 Take 辅助消费修正；第二轮实际运行该二进制，后续最终 solution 未重新链接它。最终产品 EXE 于19:55:41生成，包含 WindowControl 普通头直接 include 修正。

SHA-256：

- Build/ARM64/Debug/Inkeys.exe：95019A4A3DC52754BA14FC4A8562A168E30AB60D7855EBDB04D20A2E18AE5942
- Build/ARM64/Debug/InkeysHeadlessTests.exe：707DCCAFD31D637A40F4B8E64DE14A1BE6D4FE7865F13421D446BDA2DBD75539

最终200条 warning 主要来自既有数值转换和第三方 ink_stroke_modeler/hashlib++ 等代码；未为清理 warning 扩大任务范围。日志中的诊断正文和结尾汇总会重复，不能按文本出现次数计算 warning 数。

## 执行中问题及处理

1. build-01：/m:2 在 vcpkg task 后约5分钟退出1，日志无源码错误，尚未进入本次源码编译；使用 /m:1 收集明确诊断。
2. build-02：vcpkg 自身 files.cpp(338) Value was null / MSB3073；headless 编译另报 MSVC C1902。均为 runner/构建环境问题，未修改产品源码应付这些错误。
3. build-03：解除 runner 限制后 C1902 消失，headless 编译/链接成功；仅删除 PATH 会让 vcpkg 失去系统工具搜索路径，依赖阶段仍失败。
4. build-04：在同一 PowerShell invocation 先保存现有 Path，Remove-Item Env:PATH 后仅写回一份 Env:Path，并设置 MSBUILDDISABLENODEREUSE=1；vcpkg 正常，17个既定版本依赖从已有二进制缓存恢复。没有修改源码/项目文件或升级依赖来规避环境问题。此轮真实产品编译发现 WindowControl.cpp 缺少普通头的直接 include；只补1行后 build-05通过。
5. headless-01：RTS测试通过；鼠标测试 Take 将 SetAdmissionBlocked 发出的 nullptr General ControlWake 当作没有Down，报告一次失败。实现代理按真实 ingress 合同修正测试辅助函数：AcknowledgeControlWake 后继续非阻塞读取。首轮实际已经继续执行既有SpeedEraser套件，根代理曾误以为停滞并主动中断，因此该轮不计通过。第二轮完整通过，生产鼠标逻辑未为此改动。

## 覆盖及证据限度

- RTS 用例调用生产共享编排、真实 FailedCleanupDeadline 和 Coordinator，覆盖 Extended 成功、属性/配置/Enable失败、两档失败、公共Create失败、异常继承原截止、旧监督取消、callback gate关闭排空及候选Down禁止发布。COM边界的返回值由故障注入提供。
- 鼠标用例调用真实生产 MouseInputState 和 Coordinator，覆盖左右键/接管/迟到Up、负坐标/未知能力、启动/选择/页边界隔离、缺按键取消、失捕获后外窗Up丢失、控制唤醒消费、Stop交错和下一代次。
- Host三模式选择、进度和日志接线以及真实 WindowController owner 消息已编译并静态审查；没有执行三模式实际首帧或实际窗口队列/SetCapture。不能将纯逻辑测试升级为真实硬件验证。
- 未运行真实 RTS provider、Disable/Remove故障 child、provider15秒 expiry 或隐藏HWND harness；未启动主程序或任何GUI/Computer Use。

## 现场待验（当前授权范围外）

1. 必现设备：Extended失败后最终是否BasicXY成功，或Win32Mouse进入首帧并可真实绘制；保留每档stage/HRESULT/input_mode日志。
2. 正常设备：RTS压力/多点正常，WM_MOUSE没有重复笔画；兼容模式的左右键、窗外Up、失捕获/失活、页面切换、退出/重新启动。
3. 系统提升的Pen/Touch鼠标流可用性，以及桌面/PPT撤销、重做、清屏、最终保存。

通用进程自动重启一次不在本任务批准范围。现场E_INVALIDARG的底层驱动/能力触发原因尚未证明；开发者本机一次偶发失败也不能凭本日志认定同源。
