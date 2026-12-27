# 低报点率下如何保留弯道和停笔手感

2026-12-19 记录，基线 dfa7b9f3。接手先读 [任务目标](../prd.md) 和 [方案](../design.md)。本页记录历史、实测范围和复算方式。原始 [尖角调查](investigation.md) 的高速度 Python 近似实验和 60 Hz 真实模型实验是两个样例，勿混用数字。现场已知的是低报点率远控可复现，抬笔后保留。未收到对应日志，没有首个坏提交的证据。

## 为什么需要处理按住不动

| 阶段 | 从 Git 核对的行为 |
| --- | --- |
| f9c9ee70 以前的单鼠标循环 | 未冻结时每帧按递增时间送同坐标 Move，视觉稳定就冻结。无硬钉点。 |
| f9c9ee70 迁移多接触后至 23dcb728 之前 | 新快照才推进模型。空帧反复 Predict，模型落后时也可能因显示相同而冻结。 |
| 2026-09-20 的 23dcb728 | 恢复停笔时的同点 Move，解决笔尖落后和续画抽动。 |
| 同日 c88d8989、d4456c21 | 先加终点限制和钉点以避免前冲回摆，再加恢复过滤以阻止旧惯性破坏续画。 |
| 2026-12-01 的 d7eb5e65、0ff9aa02 | C2.3 S1 把开始收敛的门槛调整为自适应。C2.4 让普通笔在抬笔时改用 Move，单独处理停住和运动中抬笔。 |

可用 `git show <提交> -- Inkeys/Inkeys/Drawing/Draw3` 复核，早期循环在 `git show f9c9ee70^:inkStrokeModelerTest/draw3/drawing_controller.cpp`。旧的 [停笔实测](../../09-19-draw3-low-speed-stop-convergence/research/dwell-appearance-and-resume.md) 明确要求笔锋随显示时间消退、长按有界、续画不抽动。

仓库内置模型的 stroke_modeler.h 第 62–106 行及 params.h 第 113–117 行说明 Update 收到输入后自动分步，min_output_rate 约束输出采样。没有固定频率喂点的要求。时间递增的同点 Move 会改变位置和速度，Predict 不会推进。不能因预测结果为空就停止显示更新，真实点、追赶和笔锋老化均可独立变化。Draw3.StrokeGeometry.cpp 第 2743–2757、2863–2881 行还会检查位置、速度、端点及连续三帧的视觉稳定。

## 对照方法

[restore_probe.cpp](restore_probe.cpp) 链接本机当前工作树已有的 ARM64 Debug ink_modeler 对象。模型用 96 DPI、固定倾角，三种预测模式和产品四档参数，压力在部分样例中改变。工具只调用库，不链接 Draw3 控制器。没有 Up、接续、真实驱动、L0/L1 提交、宽度估算器或光栅。所有测试均为合成输入。它验证模型级恢复及不做恢复的后果，不能据此宣布产品修复。

- 圆弧用半径 60 px，正反方向，角速度 6、20、30 rad/s。12 个移动预热，输入频率取画布 FPS 与 60 的较小值。改变下一输入间隔，模拟上一包提前 3 ms，按已预热的门槛临时补同点。在每个样例运行三份相同模型，一份只喂真实点，一份 Save 后临时收敛并 Restore，另一份保留自然推进。前两份比较恢复后连续四批 Result 全字段及 Predict 向量，包含位置、速度、加速度、时间和笔属性。禁用预测时比较空预测向量。模型已停稳也可恢复。没有按历史 S2 的 60 ms 截止。
- 连续稀疏输入每条 3 秒，椭圆，33、50、80、120 ms 基础间隔，分别固定或叠加 0、14、−8、0、32、−4 ms。逐帧只取最新点，重算 16 个有效间隔的中位数，排除达到 50 ms 的间隔，覆盖起笔、重复保存和恢复。按每个消费批次比结果，包含 Down。使用浮点模拟帧，50 ms 边界用 1 ns 容差。保存次数和恢复次数可能因末段尚未恢复而不同。
- 直角用 120 FPS、1500 px/s，横向到原点后隔一段时间才收到第一个纵向位置 (0,12.5)，比较折线离原点最近距离。自然推进经过原点仍可能前冲，距离为零不代表没有折返。
- 长按用 1000 px/s 直线急停，到达条件为位置误差和速度乘帧间隔均不超过 0.05 px。记录自然推进到达时刻，跳过其余静止时间，模拟压缩后再送一帧。另一路恢复到最后实报，将 10 秒原样送进模型。未执行控制器十秒循环、窗口冻结或 GPU 测试。

## 关键结论和反例

1. 共 486 组圆弧，378 组触发临时收敛，包含 288 组间隔大于 60 ms、162 组临时模型已停稳。恢复后 1512 批正式输出和对应预测全部一致。96 条连续低频轨迹又覆盖 2577 次恢复，其中 330 次已停稳，4857 批比较无差异。由此可见模型停稳只说明同点积分已完成，不能证明最后一个采样位置就是用户意图的角点。
2. 120 FPS、60 Hz、20 rad/s、正方向、Kalman 示例，80 ms 断档时只喂真实点的最大有符号转角约 +5.47°，保留同点推进出现 −101.71°，恢复后回到 +5.47°。即使没有强制钉点，直接保留所有同点 Move 仍会带来反向折返。转角取绝对值最大的相邻线段方向变化，极短线段也可能转角很大，不能仅据角度断言可见程度。此前 [三点样例](investigation.md) 中钉点则可独立产生反向折角。二者可以同时存在。
3. 300 ms 缺口的同一圆弧，真实点基线本身已有约 −150° 的局部转角，缺少约 6 rad 的运动。算法无法从首尾点唯一还原几乎整圈。恢复只能消除合成停笔额外引入的变化。
4. 同样的时间和输入点可能表示连续画弧，也可能是故意停住后转向。50 ms 直角样例按真实点直接续画离角点最近 3.074 px，保留同点推进可经过角点。圆弧样例 80 ms 的真实点基线与临时停点最近仍有 4.289 px，因此撤回可见尾段也可能发生跳动。这个距离不是屏幕逐帧跳动实测。
5. 只保留自然推进的四档直线测试都存在约 1.19–2.09 px 的前冲。120 FPS 刚停时模型落后 22.36 px，158.33 ms 达到双阈值。10 秒原样续画在 60、120、240 FPS 超出 2000 点上限，30 FPS 也一次生成 1800 点。压缩长静止后的首批仅 3–7 点。不能无条件恢复并把暂停时长全交给模型。
6. 数字与旧回放略有差别。新探针预热 12 包、使用双精度秒计算相邻时间，并取最后一批预热至续画后四批。旧回放预热 6 包并按文本传入时间，浮点值靠近 ceil 分步边界时可改变采样个数。各样例只在同组对照。

## 复算

仓库根 PowerShell，要求已存在相应 Debug ARM64 模型对象和静态依赖。探针仅在临时目录产生可执行文件。本次编译和运行退出码 0。开发环境脚本报告 vswhere.exe 不在 PATH，已通过 Visual Studio 安装目录找到开发脚本并完成链接。若对象缺失，遵循仓库的 solution 构建规则，不改工具链配置。

```powershell
$ErrorActionPreference = 'Stop'
$root = (Get-Location).Path
$src = Join-Path $root '.trellis/tasks/archive/2026-12/12-19-draw3-inward-turn-spike/research/restore_probe.cpp'
$obj = (Get-ChildItem "$root/Inkeys/Cache/ARM64/Debug/ink_modeler_*.obj").FullName
$pkg = Join-Path $root 'VcpkgInstalled/ARM64/arm64-windows-static-v143'
$libs = (Get-ChildItem "$pkg/lib/absl*.lib").FullName
$devshell = Get-ChildItem 'C:/Program Files/Microsoft Visual Studio/*/*/Common7/Tools/Launch-VsDevShell.ps1' | Select-Object -First 1
& $devshell.FullName -Arch arm64 -HostArch arm64 -SkipAutomaticLocation
$dir = New-Item -ItemType Directory -Path (Join-Path $env:TEMP ("Inkeys-turn-" + [guid]::NewGuid()))
Set-Location -LiteralPath $dir.FullName
& cl.exe /nologo /std:c++20 /EHsc /MT /utf-8 "/I$root/Inkeys/additional" "/I$pkg/include" $src $obj $libs /link /OUT:restore_probe.exe advapi32.lib bcrypt.lib dbghelp.lib ws2_32.lib
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& .\restore_probe.exe
exit $LASTEXITCODE
```

## 2026-12-19 运行结果

```text
sparse_paths=96 restores=2577 short_history_saves=1986 after_stop=330 batches=4857 diff=0
right_angle_gap=25 direct_miss=5.264 natural_miss=5.264
right_angle_gap=50 direct_miss=3.074 natural_miss=0.000
right_angle_gap=80 direct_miss=2.064 natural_miss=0.000
right_angle_gap=120 direct_miss=1.408 natural_miss=0.000
right_angle_gap=200 direct_miss=0.859 natural_miss=0.000
right_angle_gap=300 direct_miss=0.577 natural_miss=0.000
fps=30 lag=19.683 natural_overshoot=1.191 reached_ms=133.333 temporary_count=27 compressed_resume=7 uncompressed_10s_ok=1 outputs=1800
fps=60 lag=21.111 natural_overshoot=1.506 reached_ms=150.000 temporary_count=43 compressed_resume=5 uncompressed_10s_ok=0 outputs=0
INVALID_ARGUMENT: Input events are too far apart; requested 2400 > 2000 samples.
fps=120 lag=22.361 natural_overshoot=1.908 reached_ms=158.333 temporary_count=74 compressed_resume=4 uncompressed_10s_ok=0 outputs=0
INVALID_ARGUMENT: Input events are too far apart; requested 3600 > 2000 samples.
fps=240 lag=23.056 natural_overshoot=2.092 reached_ms=162.500 temporary_count=115 compressed_resume=3 uncompressed_10s_ok=0 outputs=0
INVALID_ARGUMENT: Input events are too far apart; requested 4800 > 2000 samples.
gap=50 baseline_turn=4.127 natural_turn=17.678 restored_turn=4.127 endpoint_distance=2.659
gap=60 baseline_turn=4.642 natural_turn=10.650 restored_turn=4.642 endpoint_distance=3.265
gap=80 baseline_turn=5.474 natural_turn=-101.706 restored_turn=5.474 endpoint_distance=4.289
gap=120 baseline_turn=7.256 natural_turn=-109.165 restored_turn=7.256 endpoint_distance=5.797
gap=200 baseline_turn=16.050 natural_turn=134.422 restored_turn=16.050 endpoint_distance=6.117
gap=300 baseline_turn=-150.242 natural_turn=-149.727 restored_turn=-150.242 endpoint_distance=0.570
cases=486 saved=378 by_mode=126,126,126 beyond60=288 settled=162 restored_batches=1512 result_diff=0 prediction_diff=0 largest=145
```
