# Draw3 与 UI3 联合性能诊断包 v5

## 启动与语言

双击 **`Run-Draw3-Performance.cmd`** 即可开始一轮手动诊断，默认使用简体中文（`zh-cn`）。启动后请等待 Inkeys 窗口出现，在软件中手动书写并复现问题，从 Inkeys 正常退出，然后继续等待 CMD 窗口生成报告。诊断期间请保持 CMD 窗口开启。

需要英文输出时，在命令行中使用 `-Language en-us` 启动。`-Lang en-us` 也可作为简写。

```cmd
Run-Draw3-Performance.cmd -Language en-us
```

语言只影响诊断包的提示、人工观察文件和采集会话记录，诊断参数和结果字段保持原有格式，便于后续分析工具读取。`report.md` 仍使用现有的中文技术分析模板。

## 兆芯专项（仅 x64）

1. 完整解压到独立可写目录，退出所有 Inkeys，双击 **Run-Zhaoxin.cmd**，等同于运行 `Run-Draw3-Performance.cmd -ZhaoxinProbe -Zip`。包内没有 Inkeys/Config/main.json 时仅首次初始化 Draw3 硬件加速（兼容一），其余使用程序默认值。硬件设备强制兼容上传，硬件初始化失败可回退 WARP，WARP 不启用兼容上传。
2. 如需其他模式，先打开同目录 Inkeys.exe，修改绘图加速和兼容选项，正常退出后再双击专用 CMD。已有配置不会被脚本覆盖。对照普通上传时选硬件加速并关闭兆芯兼容。不同轮次尽量保持动作一致。
3. 手动绘制并纠正独立圆和相交圆，记下异常出现的顺序。正常退出，等待离屏探针和压缩结束，回传 Inkeys-Draw3-Diagnostics 下本轮 ZIP。默认不自动书写、不加压、不跑资源矩阵。
4. report.md 区分启动偏好与 Host 实际路径。draw3-settings.json 只记录启动前和退出后保存的 Draw3 选项（RenderAcceleration 为 0 自动、1 硬件、2 软件、3 兼容一），不复制完整配置。ordinary-logs 保存本轮统一日志，缺失原因见 ordinary-log-index.json。压缩失败请手动压缩完整结果目录。

## 手动书写与结果收集

1. 将匹配设备的 x64 或 ARM64 包完整解压到本地可写的短路径。正常退出所有已运行的 Inkeys，再双击 **`Run-Draw3-Performance.cmd`**。先收集硬件快照，随后按原有 SuperTop/UIAccess 流程启动软件。请保留 CMD 窗口。
2. **按平时习惯手动书写**。采集在后台进行，无需开启调试日志或其他调试设置。默认不自动输入、不施加压力、不跑资源矩阵或兆芯探针，不更改帧率、硬件加速或兼容选项，也不会自动上传。
3. 建议每轮 **30–45 秒**。先慢写、快速转弯、连续抬落笔，再空闲几秒后重新落笔。采集容量固定，满后保留前段并记录丢样。若问题出现在后段，请另起一轮，优先复现该动作。
4. 从 Inkeys **正常退出**，再等待 **3–5 分钟**（性能较低的机器可能更久），直到 CMD 显示退出码，期间请勿关闭窗口。采集器核实最终进程的身份和退出记录后生成中文技术分析 `report.md` 与机器可读的 `summary.json`。强制关闭可能丢失尚未导出的样本。默认结果在 CMD 同目录的 `Inkeys-Draw3-Diagnostics\draw3-时间戳` 中，每轮单独保存，结束后打包为同名 ZIP（见下文）。
5. 解压 ZIP 后可在 `observations.txt` 补记大致时刻、工具、显示分辨率与缩放、动作和体感。请检查设备信息、用户路径、普通日志等可能敏感的内容，按需分享**本轮完整 ZIP**。手动修改观察记录后应重新压缩，避免旧 ZIP 遗漏补充内容。

## 复现建议

- **绘制时主栏收起卡顿**。确认“自动收起 → 绘制时收起主栏”的当前策略。选“非底栏模式时”需要让主栏悬浮，底栏和居中底栏都不会触发。需要复现任意位置的收起时，可手动选“任何时候”。展开主栏后落笔，保持连续绘制，再展开并重复几次。另记空闲后第一笔、手动收起及未触发收起等对照。诊断脚本不会代改这些选项。
- **兆芯纠正后有重复纹理**。在 x64 设备上确认“绘制 → 智能绘图 → 形状纠正”已开启。用普通笔画一个圆，抬笔等纠正完成，再画一个与前一圆交叠的圆并等待纠正。在重叠处继续画线或闭合图形，每次抬笔后观察，记下首次出现重复方块的纠正序号和位置。可在空白画布上另测两个不相交的圆。追踪实际设备、纠正和瓦片合成记录时，请同时保留本轮原始文件。

## 可选后测

在解压目录的命令提示符中运行，每条命令都启动新一轮**手动**采集。仅在确认产品已正常退出后，才执行指定的离屏后测。两项可同时选择，先跑兆芯探针，再跑资源矩阵。

```cmd
Run-Draw3-Performance.cmd -ZhaoxinProbe -Zip
Run-Draw3-Performance.cmd -ResourceProbes -Zip
```

- `-ZhaoxinProbe` 仅用于 x64 包，探针目标环境为 Windows 10/11 x64。它在独立临时目录运行 `zhaoxin-probe.exe --no-pause`，限时 60 秒，逐个测试硬件适配器，再测试 WARP。核对 `zhaoxin-probe.txt` 中的适配器、驱动类型和逐项读回。A1/A2 检查单片写入与采样，B0/B1/B2 检查整组清除，C1 检查逐片清除，D1/D2 分别按整组与逐片清除重复合成。若只有硬件整组清除出现异常，应结合产品合成记录进一步验证。离屏结果无法单独确认产品故障根因。
- `zhaoxin-status.json` 保留状态与进程退出码。探针退出码 0 表示已运行项通过，1 表示像素不符，2 表示设备创建失败或测试中止。缺少原始报告、只测到 WARP、超时或被跳过时不能判定硬件通过。标准输出重定向时可能为空，请以探针写出的原始中文报告为准。
- `-ResourceProbes` 启用 v3 的 56 组硬件/WARP 资源对照，最长 8 分钟。旧开关 `-SkipResourceProbes` 仍有效，同时传入时优先跳过矩阵。未选矩阵时只记录跳过原因。
- 若要比较兆芯普通上传与兼容上传，请保持硬件加速开启，手动切换兼容选项后正常退出并由 CMD 重启，分别采集位置、工具、动作相近的两轮。核对实际适配器、请求配置及最终采用的 `dynamic_map` 或 `default_update_subresource`。WARP 和非兆芯硬件单独标注。上传策略对照与多切片清除探针验证的是不同环节。

## 可选自动测量与 GPU 压力

请另开一轮，先用 CMD 启动 Inkeys，只保留这个实例。进入绘制模式，选**普通笔**，在空白区域准备好画布，再单独双击同目录的 **`LatencyDiag.exe`** 并按提示操作。它会自动移动鼠标、画圆、截屏测量延迟，临时调整可用的 GPU 调度和电源节流选项，按原流程启动同目录 `StressLoad.exe` 进行 GPU 压力对照。若提示日志等级，可输入 `n` 保持当前等级继续，部分调试统计可能缺失。自备负载和 WPR 跟踪按需选择。无人值守阶段请勿干预鼠标、键盘或触摸屏，需中止时在工具控制台按 Ctrl+C。

只测自动输入、不施加压力时，可在同目录运行 `LatencyDiag.exe --no-stress --no-user-load --no-wpr`。工具结束后再从 Inkeys 正常退出。自动测量另存 `LatencyDiag-<机器名>-<时间>` 及可用的 ZIP，与 CMD 的结果目录分开。长时间自动运行可能耗尽手动采集容量，分享时请标明测试类型，并分别检查两份结果中的日志和可选轨迹。

## 输出位置与离线分析

可指定与清单 SHA256 完全相同的 EXE 及输出位置。

```cmd
Run-Draw3-Performance.cmd "D:\My Inkeys\Inkeys.exe" -OutputRoot "D:\Draw3 Results" -Zip
```

`-LaunchTimeoutSeconds 180` 控制最终握手等待，`-CaptureTimeoutSeconds 0` 表示等用户正常退出。指定等待上限后超时只结束采集，不终止或接管软件。若产品仍运行、没有正常退出证明、无法确认最终进程已停止或仍有同名产品，后测跳过。可在产品正常退出且文件导出齐全后重新离线分析。CMD 退出码 0 表示采集、分析及已选择的后测均返回成功，1 表示启动或采集脚本出错，2 表示采集、分析或所选后测有未完成或异常项。请同时查看各项状态文件。

分析完成后自动把本轮结果目录压缩为同名 ZIP。只有确认软件已退出、ZIP 可打开且文件数一致时才删除原目录；缺少 Archive 模块或压缩失败时保留目录并写入 `zip-status.json`，仍可手动压缩。`-Zip` 保留兼容，显式指定时缺少 Archive 模块按失败返回。

用户采集器和分析器以 **Windows PowerShell 2.0 / Win7 已有 .NET API** 为兼容目标，无需 Python、Excel、WMF 升级或 JSON/Archive cmdlet。JSON 使用随脚本编译的严格解析器，拒绝重复身份键；硬件用 System.Management/WMI。开发端 `Build-Package.ps1` 和测试脚本需要 PowerShell 5.1 或更新版本。当前 Windows PowerShell 5.1 / pwsh 的离线测试不代表真实 Win7 PowerShell 2.0 或低性能目标机验证。

使用随包分析器重新读取本轮或旧版结果。

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\Analyze-Draw3-Performance.ps1 -CaptureRoot "D:\Draw3 Results\draw3-..."
```

## 主要文件及判读

| 文件 | 内容 |
|---|---|
| `collector-session.json` / `diagnostic-manifest.json` | 本轮参数、EXE、脚本和工具的架构、版本与 SHA256 |
| `hardware.json` / `hardware-*.json` | 测试前 OS/CPU/RAM/GPU 驱动/显示/电源快照及逐项缺失、错误、超时 |
| `launch.json` / `completion.json` / `collector-status.json` | 最终进程 PID/创建时间/EXE、真实导出状态和启动器退出码 |
| `diagnostic-session.json` / `diagnostic-events.csv` | 本轮 QPC 频率、导出与掉样统计、主栏收起请求、绘制动作、纠正和瓦片合成记录 |
| `ui3-frames.csv` / `ui3-batches.csv` | 渲染回调与整批执行、空闲分段、动画及主栏实际提交、各阶段耗时与失败信息 |
| `zhaoxin-status.json` / `zhaoxin-probe.txt` | 仅显式选择后记录后测状态，取得报告时按原始 UTF-8 BOM 字节复制 |
| `host-NNNN/session.json` / `initialization.json` | 每代 Host 的 QPC 频率、固定预算、seen/retained/dropped、真实设备/presenter/初始化结果 |
| `host-NNNN/frames.csv` / `input-events.csv` / `gpu.csv` | 原始 CPU 阶段、RTS callback 批次/内容 proof 和按真实图形工作候选采样的 GPU 命令流区间 |
| `host-NNNN/input-lifecycle.csv` / `admission-events.csv` | 每次 Down 的真实出队、接纳/拒绝/重连等处理结果及版本；各来源输入门禁变化 |
| `host-NNNN/resources.csv` / `graphics-calls.csv` / `slow-graphics-calls.csv` / `graphics-groups.csv` | 资源描述/设备代次、Map/写入/Unmap/绑定/复制/清理/Draw/Present 细项、独立慢前缀及全程有界分组 |
| `graphics-call-summary.csv` / `top-long-graphics-calls.csv` / `frame-graphics-summary.csv` | 全程分组总量/最大值、有限明细分布、最慢 100 调用、逐帧 leaf 与明细区间并集/未归因残差 |
| `resource-probes/matrix.json` / `cNNN/*` / `resource-probe-comparison.csv` | 后测固定 profile、原始 request/start/result/stage、父进程退出/超时/双流账目、逐 case 原始 CSV 与可比 HW/WARP 结果；短 ordinal 目录避免重复长 case 名 |
| `resource-upload-pairs.csv` | v3 同 backend 的优化普通动态 / DEFAULT 兼容成对负载，CPU measure 比值、独立 GPU 命令区间、drain 和不可比原因 |
| `summary.json` / `report.md` / `top-long-frames.csv` | 有效分母、分位数、完整性问题及最慢 100 帧相关因素 |
| `bootstrap.stdout.txt` / `bootstrap.stderr.txt` / `ordinary-logs` | 原启动器双流及本轮普通日志辅助证据；不作为最终 owner 唯一证明 |

核对主栏收起卡顿时，先确认有绘制或擦除触发的收起请求，再看请求到首次真实提交、动画内相邻提交间隔和两次回调之间的时间。慢帧表中有请求编号的行可关联到对应起笔，未关联行也可能来自手动收起。每批使用当时的 30 或 60 帧目标。动画末帧计入，空闲后的首次唤醒单列。UI3 回调结束不等于主栏提交成功。结合统一时钟可以查找同一时间段发生的 Draw3 工作，仅凭时间重叠无法判定因果。

使用 Pointer 或 Win32 鼠标时，仍能分析起笔、收起、帧和瓦片。只有 RTS 路径能够提供 RTS 回调到呈现的延迟，其他路径显示“不适用”。每轮只收集最终进程对应的统一日志，缺失、空文件、超过 16 MiB 或会话身份不符时，报告会注明证据不完整。

`complete` 表示数据完整性验证完成，不代表性能通过。容量掉样、缺失文件、非法时间、失败握手会给出 `incomplete` 或 `failed`；无有效帧为 `no_data`。分析逐行读 CSV，最多 16 Host、65536 帧、262144 输入/GPU 行、每分布 262144 数值。达到分析界限也标部分证据，不无限缓存 CSV。百分位只对保留的有限有效样本计算；最近秩方法 `ceil(N×p)`，至少 1000 个有效样本才报告 P99。

帧的 geometry、ingress/Modeler、上传和 present/ULW 子段存在嵌套，不能求和。`prior_*` 单列 frame.start 之前的首笔/初始化工作，不加入 frame_work 或 owner CPU；down/consumed 计数已包含携入 prior，不能重复求和。慢帧表按 `max(frame_work, 各有效 prior 阶段, 活动间隔, 成功呈现间隔)` 排序，保留首笔慢和低工作时间的间歇卡顿线索；`diagnostic_peak_ms` 排序值不是总耗时。工作时间、连续活动帧间隔和成功呈现间隔分别统计，空闲后的第一帧不与前一轮连接；deadline/idle wait 记录在工作结束后的前一帧，不能仅凭当前帧的工作时间判定间隔异常原因。GPU v2 优先每代 frame 域前 8 个真实图形工作候选，再每 8 个候选稀疏采样；prior 前置工作独立按前 4 个、再每 16 个候选采样，不占用 frame 首批机会。固定 8 个非阻塞 query 槽；Map/绑定等候选仍可能没有 Draw。报告要求同帧/epoch、实际 Draw 数、完整 marker 和有效频率后才统计绘制阶段；空循环、缺 marker、pending/disjoint/query_failed 保持不可用。惰性开启会标记截取边界，命令流区间含 CPU 提交空隙，不能称为 shader 纯执行时间。分析器仍兼容 v1，每 32 loop 的旧数据按 CPU Draw 事实过滤，并明确缺少细项和逐阶段覆盖。RTS Down/Move/Up 与实际工具分别统计，`effective_tool` 来自实际准入工具，未准入为 unknown；批次包数保留，但生产既有策略只消费其最后包。消费延迟与有真实内容 proof 的成功呈现延迟分开，API 前 Map/Copy 准备失败与无 API 的 noop 分开，失败/noop/过期身份/无贡献不算完成，Laser/橡皮等不支持项保持不可用。

排查“整笔落笔失败”时可结合包 4 起增加的证据。`input-lifecycle.csv` 在所有准入检查之前记录真实出队，随后保留明确处理结果；`admission-events.csv` 记录基础/快捷操作/致命状态等门禁来源及接纳版本变化。`input-events.csv` 追加具体失效原因编号。`published_not_consumed` 仍表示没有初始化消费凭据，不能直接当成未出队；请结合生命周期文件区分已出队拒绝、已接纳和无出队证据。采集缺行、容量满或会话未正常导出时只能作为部分证据，不能把缺记录认定为丢笔。复现时记下大致动作和时刻，并回传整个目录。

以下为包 4 起保留的字段。`invalidation_reason=0` 表示无失效，`4294967295`（UINT32_MAX）表示时钟区间非法；其余值是 `ContentMetricInvalidationReason` 枚举值加 1，当前依次为 1=Cancelled、2=InitRejected、3=ReconnectSuperseded、4=ContentSuperseded、5=SceneSuperseded、6=Fatal、7=Stopped、8=ProducerOverflow。`gate_flags` 是出队时的状态快照，按位组合：bit0（1）=接纳门禁关闭、bit1（2）=选择模式、bit2（4）=加载/恢复未完成、bit3（8）=触摸平移中、bit4（16）=笔输入抑制到抬起。具体处理结果以同一行的 `disposition` / `reason` 为准。

实际性能优先看 `render_frame_work`（`draw_calls>0`）、`primary_render_frame_work`、`ink_render_frame_work` 和真实 API 呈现帧的分布；全部循环 P50 可能被空循环拉低，不能取倒数声称实际 FPS。输出目标、工具 mask、设备 epoch 分组见 `render_groups`。输入中的已发布未消费属于生产链观测，不能称为诊断丢包；采集容量掉样单列。

新增调用存储为完整前缀 8192 条、独立 ≥1 ms 慢前缀 4096 条、2048 个固定分组、512 次资源创建尝试。完整/慢前缀可能包含同一次调用，离线按 call_serial 去重；后者不是完整全程 top-N，满后同样停止保留。全程分组继续维护 count/total/min/max/fail/bytes，容量满的分组另计。明细 P50/P95 只代表有选择偏向的保留样本，不能称为全会话分位数。逐帧固定 leaf 统计在明细饱和后继续；原始细项区间并集仅解释已保留、非嵌套且 accounting_valid 的片段，prior、跨帧未知、父子 span 不重复相加，非法计量时不报告精确残差。void API 没有 HRESULT，不补造 S_OK；未注册资源和缺失描述显式列出。

可选资源矩阵采用 `draw3-resource-v3-fixed`，包括 28 个固定 profile × HW/WARP，共 56 个串行独立进程。前 40 项保留 v2 的资源/工作量语义，覆盖 3.2 MB/小 InkData、4.8 MB Highlighter、48 B 常量、DISCARD/合法 NO_OVERWRITE、DEFAULT、旧大小合成、2/3/6 Draw、1080p clear/copy 和小 staging readback；其中旧大合成只用于历史定位，不能冒充优化后的普通方案。新增 16 项为墨迹/荧光笔 × 64×64/3840×2160 × 优化普通/兼容 × HW/WARP；两侧使用相同 shader、实际写入字节和两次 Draw，均有独立 256 B 动态合成 buffer，只写 32 B 全目标矩形。墨迹普通路径按能力使用合法 NO_OVERWRITE 追加，否则 DISCARD；荧光笔普通路径与生产相同逐批 DISCARD；兼容路径局部 UpdateSubresource，偏移为 0。两侧都在主绘制后复制 operator add，再执行小资源合成，主几何/完整目标合成相同。每 case 冷轮 1 次、warmup 1 次、measure 4 次；原生预算仍 8 秒，父进程单项 20 秒、矩阵总上限 480 秒。预算耗尽后剩余项记 skipped，不重跑或改变工作量。

只有本轮成功创建并持有的 probe worker 可以被超时终止；终止后最多等待 3 秒确认退出，未确认则停止后续矩阵。父进程并行持续排空 stdout/stderr，每流只保留前 1 MiB，之后继续读并记录丢弃字节；单个原始文件上限 4 MiB、调用最多 4096 行、矩阵磁盘预算 64 MiB。每个 case 使用独占新目录，并严格核验 session/case/PID/FILETIME/EXE/目录/backend/profile/工作量和真实退出码，单项 unsupported/failed/timeout/crash 不掩盖产品采集状态。产品退出后重新校验 EXE SHA 并在后测期间持有只读文件句柄，防更新替换 EXE 后收到未知参数。

矩阵使用独立离屏资源及内嵌 301/302 shader 合同，不复用产品 Host/文档/RTS，独立测试不会临时改写产品配置或当前运行的上传策略。冷轮与 warmup 不从原始数据中丢弃。同为 48B 常量资源，`production_field_stores` 实际写 36B，memcpy/volatile 写 48B（包含 padding）；`case_definition.write_bytes` 保留准确字节数，跨写法不能声称完全等写入量。只有完整且身份/同 profile/大小/写入量/迭代/shader 身份匹配的 HW/WARP measure 数据才给 CPU 调用区间比值，GPU 未就绪不补零；WARP 更快只能提示 backend 敏感，不能直接证明驱动 bug。矩阵专有的一次 Flush/有界 drain 成本独立记录，不能当作生产路径行为或 shader 忙时。若不支持该路径，原始失败/阶段/adapter/flags 仍有诊断价值。v3 成对结果只接受两侧实际 adapter、shader 身份、尺寸、字节和工作量都匹配的完整样本，CPU 合计比值单列，不将其当成完整 4K 产品胜者；GPU measure 和 drain 分别报告，缺样/不支持不填 0。

成功 Present 返回证明软件提交过程到达完成边界，不能证明原始输入坐标的像素已物理显示，也不是触笔到光子延迟。报告给出瓶颈候选及对应阶段/因素，WARP、ULW Map/拷贝、Modeler、大脏区等相关现象不能单独认定某个 CPU/GPU 型号为根因。`disabled_path_contract` 只记录正常模式的静态隔离合同，本包报告没有正常模式性能实测。

## 开发者打包

包版本为 5，能力标记为 `INKEYS_DRAW3_DIAGNOSTICS_V5`。capture schema 为 2，本轮新增的四个 UI3 与事件文件均为 schema 1。启动、完成身份 schema 仍为 1，独立资源 probe revision/profile 为 3。

从脚本目录为已构建的 **Release EXE** 分别生成 x64 和 ARM64 诊断包。每种架构需要事先提供 `Build/Tools/LatencyDiag/<架构>/` 下的两个工具和 Windows Kits 10 对应的 D3D Redist DLL，x64 还需保留仓库中的兆芯探针。

```powershell
.\Build-Package.ps1 -ExePath ..\..\Build\x64\Release\Inkeys.exe
.\Build-Package.ps1 -ExePath ..\..\Build\ARM64\Release\Inkeys.exe
.\Test-Draw3-Performance.ps1
```

打包器只复制指定文件。两种架构均含 Inkeys.exe、两个 CMD 入口、采集器、分析器、公共脚本、README、清单、LatencyDiag.exe、StressLoad.exe 与 d3dcompiler_47.dll，共 11 项。x64 另含 zhaoxin-probe.exe，共 12 项。`Run-Zhaoxin.cmd` 在 ARM64 包中仍保留统一入口，但兆芯探针仅支持 x64，ARM64 环境会由采集器明确拒绝该专项。打包与启动前静态核对 PE 架构、正式入口与能力字面量，清单分别记录主程序、脚本和工具的 SHA256。打包器不会试运行 EXE，不改常规发布 ZIP。正式交付仍需核对构建来源与实际运行结果。
