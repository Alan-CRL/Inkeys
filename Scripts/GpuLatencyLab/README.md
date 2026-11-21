# GPU 压力书写延迟实验脚本（GpuLatencyLab）

2026-11 定位“GPU 压力下 Draw3 书写拖尾”时在开发机上使用的实验脚本，保存在这里以便复现。它们是一次性实验工具，不是产品代码，也不进解决方案、CI：

- 很多脚本假设开发机为 ARM64，Inkeys 构建位于 `Build/ARM64/Debug`，压力工具位于 `Build/Tools/StressLoad/arm64`（`Scripts/Start-StressLoad.ps1 -BuildOnly` 生成）；
- 屏幕坐标（主栏“绘制”按钮、画圆圆心）按 2880×1920 的开发机写死，换机器需要修改；
- 仓库根目录由脚本位置推算，可用环境变量 `INKEYS_REPO` 覆盖；临时文件写到 `%TEMP%\inkeys-gpu-latency\`。

面向目标机的自动化诊断请使用 `Scripts/LatencyDiag`。

## tools/ 画圆测延迟与外部调度实验

- `lag.py`：SendInput 按住左键沿圆周注入，首圈内截屏，检测红色墨迹尖端与注入位置的角度差 → 可见延迟（JSON 输出）。
- `gpuprio.py`：外部调用 `D3DKMTSetProcessSchedulingPriorityClass` 设置进程 GPU 调度类；`throttle.py`：外部设置电源节流 `off|on|default`。
- `fg.py`：`focus <窗口类>` 把指定窗口切到前台 / `who` 查看前台；`mouse.py`、`shot.py`、`shot.ps1`、`start_draw.py`：鼠标、截屏与进入绘制模式的辅助脚本。
- `exp*.py`：各轮实验编排（压力档位矩阵、调度类映射、QoS 探针、WPR 场景、饥饿后恢复等）。会重启 Inkeys、改写其 `Config/main.json` 中的 `EnableWaitableWait` 后还原。
- `obs_run.py`、`exp-obs*.py`、`obsws.py`：OBS 录屏对照。先把 `%APPDATA%\obs-studio\plugin_config\obs-websocket\config.json` 备份为 `%TEMP%\inkeys-gpu-latency\obs-websocket-config.json.bak`；脚本临时开启 websocket（随机密码），结束后原样还原，并删除本段测试录像。
- `analyze.py`、`prio.py`：解析 xperf 导出的 DxgKrnl 事件（包排队/执行、ChangePriority）。

## wpr/ 轨迹录制与解析

- `record.cmd`：需管理员（UAC）运行，`wpr -start GPU -filemode`，等待 `stop.flag` 后写出 `trace.etl`（工作目录 `%TEMP%\inkeys-gpu-latency\wpr`）。提权批处理必须保持纯 ASCII。
- 导出：`xperf -i trace.etl -o dxg.csv -a dumper -provider "{802ec45a-1e99-4b83-9920-87c98277ba9d}" -add_fieldnames`。xperf 必须在有控制台的前台运行，后台运行会以 0 退出且不产出 CSV。
- `wprparse.py dxg.csv out.pkl` → `wprsum.py out.pkl`（各进程优先级变化、按 Inkeys 书写段统计 GPU 包）、`longwait.py out.pkl <ms>`（长等待包）、`csrss.py out.pkl <ms> <进程名前缀>`（单进程时间线；GDI 截屏的 GPU 工作记在 csrss.exe）。
- `an2.py`、`prio2.py`：诊断包轨迹的分桶统计与 ChangePriority 时间线。
- `lat.py <Inkeys 日志>`：汇总 `[Draw3Diag][latency]` 每秒统计；`clean.py <results.csv>`：剔除 LatencyDiag 结果中截屏卡顿和已画完的无效样本。

## probe/ 优先级探针

- `gpuprio_probe.cpp`（设备级 `SetGPUThreadPriority` 实验）、`qos_probe.cpp`（不同窗口状态下的 QoS / GPU 优先级）。`build.cmd`、`build-qos.cmd` 在脚本所在目录编译 arm64 版本。

## dev/ 诊断包开发测试件

- `harness/harness.cpp`：直接包含 `Scripts/LatencyDiag/LatencyDiag.cpp`，单独调用环境采集、日志解析、帧统计与打包函数，不启动 Inkeys、不注入输入。编译：在 VS 开发者命令行中于该目录执行 `cl /nologo /std:c++20 /O2 /EHsc /MT /utf-8 /W4 /DUNICODE /D_UNICODE /D_WIN32_WINNT=0x0601 /DWINVER=0x0601 harness.cpp /link /SUBSYSTEM:CONSOLE`。
- `run_stress.py <StressLoad.exe> <输出目录> <秒数>`：带 `--status-file/--frame-log` 运行 StressLoad，并验证 WM_CLOSE 正常退出。
