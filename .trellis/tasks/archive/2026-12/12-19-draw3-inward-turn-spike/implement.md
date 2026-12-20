# 实施与验收记录

2026-12-19，当前工作树 bugfix/draw，基线 dfa7b9f3。产品方案见[设计与边界](design.md)。GitHub 的 refactoring/draw、本地基线和远端跟踪引用均核对为 dfa7b9f3651919701d948ff4a66a80338f904fec。原始问题、证据及反例保留在[现场调查](research/investigation.md)与[模型复算](research/restore-results.md)。

## 实施位置

- Draw3.InkPrediction.cppm 提供每笔单独的 PenSettlingPreview、长停条件和模型时间预算。
- Draw3.StrokeGeometry.cpp 实现试算、同位笔状态处理、恢复或接纳、停止平面判断、L0 尾段复用，以及生产几何自检。
- Draw3.DrawingController.cpp 在空帧首次推进前启动试算，在真实输入和终态处理前解决快照。InputTrace 增加 restored，光标采用可见尾段。复用禁用预测的普通笔时隔离旧模型。
- Draw3.DwellCorrection.inl 为停留纠正读取受限几何和对应运动样本。转形状前处理快照。
- 现行规范见[普通笔停笔模型收敛与冻结](../../../../spec/native/runtime-and-rendering.md#scenario-普通笔停笔模型收敛与冻结)和[笔锋与停笔](../../../../spec/native-desktop/input-and-ink.md#scenario-draw3-笔锋长度约束与停笔重平滑)。

## 生产验证

使用 Visual Studio 安装中的原生 ARM64 MSBuild，在同一 PowerShell 进程规范化 PATH 并防止节点复用。构建 InkeysRepo.sln，Debug | ARM64。最终增量构建退出 0，7 个警告均来自随附模型头文件，0 个错误。未更改工具链、项目配置或外部库。下列命令在仓库根目录执行。

| 命令 | 结果 |
| --- | --- |
| `Build\ARM64\Debug\Inkeys.exe --draw3-pen-taper-test` | 退出 0，768,103 条断言，0 失败 |
| `Build\ARM64\Debug\Inkeys.exe --draw3-parked-desktop-exit-test` | 退出 0，含 Draw3GeneralOptions 实际模型生命周期与对象复用 |
| `Build\ARM64\Debug\InkeysHeadlessTests.exe --no-window` | 两轮均退出 0，PASS animation correctness |

- 288 组圆弧由 30/60/120/240 FPS、Disabled/StrokeEnd/Kalman、固定宽度/硬件压感/模拟压感和 1/8/16/33/50/80/120/200 ms 标称报点间隔组合而成。16 ms 及以上加入周期抖动。每帧消费到达的最新位置。模拟画布消费节奏，未接入实际驱动或远控软件。
- 相同真实输入、参数和时间戳的一路只处理真实输入，另一路经历空帧。每批比较模型结果、下一批预测、正式点坐标、半径、时间、采集数量和模型边界数，并检查移动抬笔后的内存 Stored。共 2,358 次恢复，其中 2,250 次已钉点、315 次已冻结。两类可重叠。
- 108 组真停笔，54 组续画，最长停稳 166.667 ms。验证十秒按住、同向/直角/反向续画、同位与移动 Up、接续清理、249/250/251 ms、原地变压、第一帧预测消失或超前、钉点切换以及四档 15 秒停帧。数字对应模型与 L0 中心线，未测硬件到屏幕延迟。
- 独立探针的 486 组模型对照和无 Up 反折样例另见[复算结果](research/restore-results.md)。独立探针与主产品测试分别统计。

## 指定模型复审与修复

codex/ccs-xxy-codex/gpt-6.2-sol 首轮未能读取工作树，后续根据提供的关键源码片段完成静态复审。复审未独立读取完整 diff，也没有运行构建和回放。以下由主会话对照完整工作树验证。新增回归用例在修复前共出现 7 条失败。

1. 确认停顿时原地变压缺少原始尾窗记录。已在模型边界前补记真实样本，避免重复 Update。确认和撤回均只记录一次。
2. 249 ms 压力变化后 251 ms 续画，同批消费和隔一帧消费可能导致不同分类。已在每次更新后重新计算停稳，两个调度用例均通过。
3. 预测带横向偏差时，原有平面容差可放行越线 0.04 px 的点。试算和预测均按严格停止平面截断，钉点切换帧不再倒走。另测运动预测已越线的单次校正。
4. 复核对象池时确认从启用预测切到禁用预测存在旧快照残留。控制器的实际落笔路径现在隔离旧快照，测试覆盖 Kalman/StrokeEnd 切到 Disabled。外部模型源码未改。

另行检查了延迟到达的物理 Up。先试算到 255 ms，再收到 250 ms 的同位或异位 Up，确认分支记录的模型边界不得超过这份实际事件的时间。真实尾窗保留 250 ms，模型时间仍严格递增。

## 远控实测与验收

2026-12-19，用户在远控场景实测后确认，急弯中出现且抬笔后仍保留的向心 V 形尖角问题已解决，同意归档。修复提交为 `c40bc548`。此前 ARM64 Release 解决方案构建通过，Release 版 `--draw3-pen-taper-test` 共 768,103 条断言，0 失败。

现场反馈覆盖原始故障。未收到具体报点间隔、帧率或逐项测试记录，无法据此确定首个回归提交，也未单独确认断触接续、停留纠正及磁盘重载。若再次出现尖角，可按[取证说明](research/investigation.md)对齐 point、StopSettle、物理 Up 与接续事件，检查 restored 标记。
