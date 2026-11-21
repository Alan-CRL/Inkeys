# 书写延迟诊断包（LatencyDiag）

在目标机上自动测量 Inkeys 书写的可见延迟：对比 GPU 调度档位（标准/均衡/高性能）与电源节流开关，在无负载、GPU 压力（StressLoad）和可选的自备负载（PPT 放映、录屏等）下各测一轮，并收集环境信息与 Inkeys 日志；Windows 10 及以上可选录制 WPR GPU 轨迹。手动工具，不进解决方案、CI。

## 构建与打包

- `Start-LatencyDiag.cmd` / `Start-LatencyDiag.ps1 [-Arch arm64|x64|x86|all] [-BuildOnly]`：用 vswhere + VsDevCmd 编译 `LatencyDiag.cpp` 和同架构的 `Scripts/StressLoad/StressLoad.cpp`，产物在已忽略的 `Build/Tools/LatencyDiag/<arch>/`。
- `Pack-LatencyDiag.ps1 -Arch <arch> [-InkeysDir <Inkeys 构建输出目录>]`：打包到 `Build/Tools/LatencyDiag/package-<arch>/`（含 `d3dcompiler_47.dll` 与英文使用说明），可选附带一份 Inkeys 构建。
- 支持 Win7 SP1 / Win10 / Win11，x86 / x64 / arm64。

## 输出

`LatencyDiag-<计算机名>-<时间>/`：`report.txt`（环境 + 各格 p50/p90/max）、`results.csv`（逐次截屏）、`env.json`、`console.txt`、Inkeys 日志副本、StressLoad 状态与帧耗时，以及可选的 `trace-gpu.etl`。结束后自动打成 zip。

## 注意

- 不得使用 `std::filesystem`、`std::thread` 等会引入 Win8+ 导入的 STL 设施：新版 MSVC STL 静态库会导入 `CreateFile2` / `CopyFile2` / `GetSystemTimePreciseAsFileTime`。x64/arm64 用 C++ 定义 `__imp_GetSystemTimePreciseAsFileTime` 转到兼容实现；x86 的导入符号带 `@4` 修饰，必须由 `Win7CompatX86.asm` 定义。打包前用 `dumpbin /imports` 确认没有 Win8+ 导入。
- 安全：每个圆环落笔前（包括按下前的最后一刻）确认点下方是覆盖大半屏幕的 Inkeys 画布窗口；Ctrl+C 与按下互斥；关闭控制台时同步结束压力工具并恢复 Inkeys 的调度状态。不修改 Inkeys 配置、不写注册表。
- 更高完整性级别的前台窗口（如 Windows 安全验证框）会让 `SendInput` 被 UIPI 静默丢弃，结果表现为 noInk。
- 已知测量局限（2026-11-21 实机回收）：高性能（REALTIME）档在 Intel 核显上会让 GDI 截屏（csrss 上下文）排队到秒级，这时延迟值会出现负数或随时间线性增长，应结合 `elapsedMs` 剔除；Win10 上 `wpr -stop` 可能报 `0x80010106` 失败，失败后需在该机用管理员执行 `wpr -cancel`。
