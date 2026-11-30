# 本机阶段结论与异常大屏接手说明

更新于 2026-11-26。任务保持 `in_progress`。本机三路轮测和 demo 修正已完成；下一阶段等异常大屏的真实日志与使用者反馈，目前没有该设备的对照数据。用户本次只要求保存上下文。

## 从哪里继续

- 使用本任务的独立 worktree `C:\Users\alan-\.codex\worktrees\rts-contact-area\Inkeys-draw`，分支 `codex/investigate-rts-contact-area`，基于本地 `refactoring/draw` 的 `8fcd03e71dfbf94f2c3af92f0d3f0be88bbb584e`。该基分支另有开发者工作。任务记录与 demo 当前保存在本工作树的未提交文件中，只检出基线提交无法恢复本阶段工件。
- demo 的修正只影响测试程序。生产转换仍在 [Draw3.SpeedEraser.cpp](../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.SpeedEraser.cpp)，RTS 调用方仍在 [Draw3.RealtimeStylus.cpp](../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.RealtimeStylus.cpp)。历史提交 `97f351b6` 处理不同属性分辨率，`ba76c4ec` 补除当前 context 的倍率。最初的 [静态报告](report.md) 记录了当时的假设；本页记录之后的实测。
- 给用户轮测时分发 `Build/TouchContactProbe/TouchContactProbe-{ARM64,x64,Win32}.zip` 中对应架构的包。EXE 与 WPF DLL 放在同一目录，每进程写一份同目录 `Logs` 日志。见 [采集步骤与字段](../../../ResTest/TouchContactProbe/README.md)。v143 的 ARM64 Debug 和三架构 Release 均已构建并通过无窗口自检，RTS 自检含三档实机样本。
- 启动后在同一画布位置依次用**绿色 Pointer、蓝色原生 RTS、红色 WPF/WISP** 采集，每完成一次按下和抬起切换一路；多指同时接触时等全部抬起。三次按压组成一轮，可以比较稳定段；它们来自三个不同的接触生命周期。

## 本机为何去掉 ÷C

设 S 为首个 RTS 设备的共享位置倍率，C 为当前触摸设备的 ink→digitizer 倍率；两者均逐轴使用。spanToAxis 按宽高与相应位置轴各自的单位和分辨率把长度转换为轴计数。生产旧式为 `raw × spanToAxis × |S/C|`。新版 demo 以 `raw × spanToAxis × |S|` 计算接触框。两者计算同一包，位置 X/Y 的转换保持原样。识别阶段的 W×H、定尺阶段的 √(W×H) 和多触点归并都是后续步骤。

本机三档测到同一设备映射（deviceRectHM 为 27389×18259，displayRectPx 为 2880×1920）。Pointer 直接取有效 rcContactRaw；在有 HID 宽高的记录上，按设备矩形复算与 Pointer 接触框的轴长相差约 1 px 以内到略高于 1 px。因此本机用绿框作为像素参照，真实手指皮肤面积未经独立测量。

下面是 schema=2 中反复出现的 HID 宽度 1217 档位。WPF 的 RawStylusPoint.Width 也报告 1217。RTS 的原始值随窗口 DPI 改变，表中的每个 RTS raw 乘回对应 Cx 均约为 1217。三组是相同数值档位的对照。

| 系统缩放 / 窗口 DPI | Sx | Cx | RTS raw 宽 | 蓝框新宽 px | 绿框宽 px | 红框宽 px |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 100% / 96 | 0.037795275 | 0.35942256 | 3386 | 128.01 | 127–128 | 46.00 |
| 200% / 192 | 0.07559055 | 0.7188451 | 1693 | 128.01 | 127–128 | 91.99 |
| 300% / 288 | 0.11338583 | 1.0782677 | 1129 | 128.05 | 127–128 | 137.99 |

这支持本机 RTS 宽高包值已包含与 C 相关的缩放，旧式再除一次会引入约 `1/(Cx×Cy)` 的面积倍率。微软把 C 定义为 ink→digitizer；所核对的原生示例只演示 X/Y，尚无所有设备的 WIDTH/HEIGHT 都采用同一包值尺度的官方保证。首设备 S 也没有 API 保证一定等于目标屏幕像素映射。[微软 RTS API](https://learn.microsoft.com/en-us/windows/win32/api/rtscom/nf-rtscom-irealtimestylus-getpacketdescriptiondata)

红框是实际验证过运行时类型的 WPF/WISP。它用宽高属性值除以自身 Resolution、转成英寸，再乘 96 得到 WPF 逻辑长度；demo 用窗口的 DPI 矩阵转成像素。1217 档位对应约 46 DIP，随矩阵 1、2、3 分别画成 46、92、138 px。本机按设备物理范围推算的水平映射密度约 267 PPI，两种标尺交会在 Windows 缩放约 278%。WPF 另有 Pointer 栈；不能把它和此处实测的 WISP 混用。[WPF 宽高实现](https://source.dot.net/PresentationCore/System/Windows/Input/Stylus/Wisp/WispStylusTouchDevice.cs.html)

## 三轮实验及统计口径

每次接触先取从 down 到 up 的 arrival_qpc 时间区间中间 50%，对其中有效 sample 的 box_px2（逐帧 W×H）取中位数。三路实验再在同一 round 内算相对 Pointer 的面积比，最后取完整轮次的中位数。各路发布频率不同，全文件逐帧平均会让较长按压权重增加。WPF 的 wpf_intermediate 可能包含末点，不重复计数。

1. **最初的先后双路采集。** Pointer 10 次、RTS 23 次，各自等权统计的典型面积为 10,454 和 20,908 px²。Pointer HID 宽 811/1217 与 RTS raw 宽 1128/1693 乘回 C≈0.719 对应。RTS 的 rect_w_px/rect_h_px 与旧公式虽很接近，却同样依赖对 RTS raw 单位的解释，不能独立验证该前提。
2. **schema=1 三路轮测。** 每档 29 个完整轮次。蓝框当时显示旧式；no_div_c_* 是同包候选值。125%/200%/300% 的旧蓝/绿为 **4.947 / 1.961 / 0.872**，候选蓝/绿为 **0.999 / 1.013 / 1.014**，红/绿为 **0.197 / 0.517 / 1.176**。三个缩放共 3,525 个有效 RTS 包，直接用新公式回放与原日志候选轴长相差不到 0.001 px。
3. **schema=2 修正后复测。** 蓝框及 w_px/h_px、box_px2 正式使用省去 ÷C 的值，no_div_c_* 保留同口径，legacy_div_c_* 同包记录旧式。每档 10 个完整轮次，第 11 轮 Pointer 无样本，已排除。三组正常结束，无序号缺口。表中每项均为同轮面积比的中位数。

| 缩放 | 新蓝 / 绿 | 同包旧蓝 / 绿 | 红 / 绿 |
| --- | ---: | ---: | ---: |
| 100% | 0.997 | 7.716 | 0.131 |
| 200% | 1.010 | 1.956 | 0.477 |
| 300% | 0.995 | 0.856 | 1.124 |

各档新蓝框都是 5 轮大于绿框、5 轮小于绿框，未见同方向的系统偏差；单轮面积比仍可在约 0.72–1.33 间波动。用户在前期反馈本机 Pointer 最贴手；最新结论是新蓝与绿在本机数据上吻合，异常大屏尚待验证。

**原始证据。** [本机基线日志包](local-baseline-logs.zip) 已收录最初双路文件 `touch-134401253104998051-12612.log` 与最终三份 `100%.log`、`200%.log`、`300%.log`。压缩包 SHA-256 为 `8a0decd1bc203bf5bd1e7bcbe40e57fe2cd874edc91c48ce1561530a00cbf644`。中间阶段三份 `125% 屏幕缩放.log`、`200% 屏幕缩放.log`、`300% 屏幕缩放.log` 本次在工作树内未找到，保留上述当时的分析与 [RTS 自检中的实测样本](../../../ResTest/TouchContactProbe/Rts.cpp)。注意区分两批同缩放日志。

## 收到异常大屏数据后

1. 先记录硬件型号、触控技术（若已知）、分辨率、方向、Windows 缩放，以及用户认为最贴手的颜色、做的是单指按压还是手掌侧滚。检查 session_begin 的 schema、synthetic 和实际 window_dpi；按 mode_begin 的 round、leg、epoch 分组，核对真实 WISP、有效宽高、取消和缺失轮次。
2. 先分析单指。按上面的稳定段口径分别算宽比、高比、面积比。以 Pointer HID 原值和设备物理/显示矩形核对绿框；以相同重复原始值档位核对 WPF RawStylusPoint 与 RTS raw×C，并比较新蓝、同包旧蓝。独立检查 rts_transform 中首 tcid、S/C、各轴单位与分辨率；跨设备与旋转时先核对 cursor 匹配、矩形轴向。不要套本机的 0.719、267 PPI 或固定缩放补偿。
3. 若新蓝持续贴近绿且符合用户观感，该机支持修正方向；若新蓝与绿均偏大，先查设备上报外框和映射；若只有蓝偏离，优先查该机 RTS 原值、设备匹配与首设备 S。若用户看到的大橡皮和三个原始框表现不同，再查识别窗口峰值与板擦定尺。保留异常结果再决定是否将 demo 修正迁入生产。
4. 手掌拆点单独采集。先录两根真实手指，再录一个手掌压下、侧滚、移动、抬起并标注真实手掌数；用 frameId 或 RTS 批内顺序、设备与触点 ID、时间、位置、宽高和置信度重建生命周期。三个后端是先后几次按压，跨后端 ID 或硬件时钟不能直接配对。单个外框的 √(W×H) 不能把多个触点归回同一手掌。当前还没有大屏样本支持选择合并阈值或拟合算法。
