# RTS 宽高刻度与 Pointer 面积旁路调查

以有效 WM_POINTER 原始像素框为本阶段参照。2026-11-26，核对当前工作树、Windows SDK 10.0.26100、微软接口文档以及两台设备的 schema=2 归档。此次为静态调查和离线回放。

## A　仅用 RTS 能恢复哪些结果

只取实际产生 sample 的 touch tcid，按 ID 找对应 rts_transform。S 是 demo 从首 context 取得的位置→画布倍率，C 是当前 touch context 的 ink→digitizer 倍率，均分轴使用。生产旧式是 raw×spanToAxis×|S/C|；当前 demo 是 raw×spanToAxis×|S|。另外回放候选 raw×|S/C|（省去属性分辨率比，保留 C），所用参数全来自 RTS。候选是针对现有屏幕映射的经验验证。

| 设备 | 完整轮次 | 当前 demo 面积/绿 | 候选宽/绿 | 候选高/绿 | 候选面积/绿 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 本机 100% | 10 | 0.997 | 2.782 | 2.796 | 7.710 |
| 本机 200% | 10 | 1.010 | 1.410 | 1.433 | 1.954 |
| 本机 300% | 10 | 0.995 | 0.928 | 0.928 | 0.855 |
| 大屏 300% | 4 | 40.404 | 1.070 | 0.957 | 0.979 |

逐次按压取 arrival_qpc 中间 50% 内有效主样本，各自求宽、高、逐帧宽×高中位数，再计算同轮之比和跨轮中位数。两台设备均为顺序按压。大屏 S/C=0.11719、0.06592，数值上分别对应独立从 Pointer 得到的 3840/32767 与 2160/32767。本机三档同一档位 raw×Cx≈1217，不能一律去掉 spanToAxis 后再除 C。大屏结果表明存在便于 Win7 验证的纯 RTS 算法，尚未在 Win7 实机观察过。

两台设备在按下前可见的属性确实不同。本机 X/Y/宽/高最大值分别为 27388/18258/27388/18258，分辨率均约 1000/cm；大屏为 32767/32767/18950/10660，分别为 377.1958/657.57574/100/100 每厘米。这可作为待验证特征。逻辑范围描述字段允许的跨度，单位和分辨率描述字段的度量，都没有“此宽高已转过 ink 坐标”的显式标志。按范围相等与否选择算法能拟合当前两台，但没有第三台独立验证，也缺少 API 契约。SDK tpcshrd.h 的 PROPERTY_METRICS 仅含 min、max、Units、fResolution；IInkTablet::GetPropertyMetrics 可交叉核对设备与 context 的度量，返回的也是这一类量。不能从这些接口推出未知设备的通用选择分支。[RTS 接口与倍率定义](https://learn.microsoft.com/en-us/windows/win32/api/rtscom/nf-rtscom-irealtimestylus-getpacketdescriptiondata) · [Tablet 属性度量](https://learn.microsoft.com/en-us/windows/desktop/api/msinkaut/nf-msinkaut-iinktablet-getpropertymetrics)

## B　Win8+ 在 RTS 主输入上补充触摸面积

[WindowControl 的触摸读取](../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.WindowControl.cpp#L3249) 当前受 pointerInputSelected_ 门控。[笔震动在窗口线程观察笔消息](../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.WindowControl.cpp#L3360)，QueryPointerDetails 对非笔类型先返回，只有笔进入 GetPointerCursorId；[绘制控制器](../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp#L25151) 用 cursorId、有效来源、revision 校验笔身份。该实现能复用的思路是由窗口线程观察，主输入仍走 RTS；笔控制器的绑定不能直接用作多指逐帧面积缓存。demo 的 [CanvasProc](../../../ResTest/TouchContactProbe/Window.cpp#L145) 仅在 Pointer 模式调用 HandlePointer；轮测日志对同时送达率没有观测能力。

最小验证是仅在 demo 的 RTS 阶段给同一个 HWND 增加被动日志，保持三路显示、轮换和原 WndProc 返回值。窗口线程接到 PT_TOUCH 时立即读有效 TOUCH_MASK_CONTACTAREA、正宽高的 rcContactRaw，记录消息历史、sourceDevice、pointerId、GetPointerCursorId、frameId、坐标、时间与 down/up/cancel。RTS 端记录 context 代次、tcid、cid、可选设备 contact ID 和批次。先测是否双投递，再验每次生命周期是否能唯一绑定、历史帧能对齐到什么粒度、RTS 先到或窗口消息合并时漏配多少。单指、两指交叉/抬起再按、捕获丢失都要能发现错配。只记录完整可验证匹配；出现缺失、歧义、超时或已结束时保留 RTS 来源/面积未知，不能把另一触点的框补上，不能把单个 Pointer 最新框回填整批。旁路只补面积，不另发绘制 down/up，也不能阻塞 RTS 回调等 UI 线程。

GetPointerTouchInfo 依赖窗口所属线程最近取得的 Pointer 消息；后续消息可使数据失效。GetPointerCursorId 从 pointerId 查 cursorId。RTS StylusInfo 的 cid 是 stylus 标识，不能拿来当 pointerId 调用。已有大屏 499 条 RTS 样本全部 pointer_match=true，代码表示该 cursor 在枚举表中唯一匹配触摸设备；没有逐帧匹配。额外的 device_contact_id 在四轮依次为 0、0、2、0，只能作为同一生命周期内的辅证。[Pointer 查询时序](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getpointertouchinfo) · [Pointer → cursor](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getpointercursorid) · [RTS 身份](https://learn.microsoft.com/en-us/windows/win32/api/rtscom/ns-rtscom-stylusinfo)

## Windows 7

Pointer 查询 API 最低 Windows 8。生产已有动态解析方式，Win7 保留 RTS；纯 RTS 候选可在已验证的设备上使用，没有证据的设备保留显式未校准状态。另一个可实测的像素参照是单独注册窗口的 WM_TOUCH，凭 TOUCHINPUTMASKF_CONTACTAREA 和正宽高读取 cxContact、cyContact，除 100 得物理屏幕像素。微软在 WPF/Tablet 平台文档中明确同一 HWND 启用 Tablet touch 与 WM_TOUCH 互斥，不应把它设计成已证实可用的并行补数；独立测试窗口需顺序按压。Win7 可另行评估独立触摸后端，需验证原画布的笔、触摸路由、掌触过滤和缺失面积。生产 ClassifySource 在缺现代 Pointer API 时按现有策略返回 Unknown；它与解析 RTS 包宽高是两个步骤。[TOUCHINPUT](https://learn.microsoft.com/en-us/windows/win32/api/winuser/ns-winuser-touchinput) · [微软的同窗口互斥说明](https://learn.microsoft.com/en-us/dotnet/desktop/wpf/advanced/disable-the-realtimestylus-for-wpf-applications) · [现有来源判定](../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.SpeedEraser.cpp#L147)

本机即可先验证 B 的投递与绑定，之后用同接触的宽、高分别核对 A 中两式。若不能双投递，现代系统已有独立 Pointer 后端，或在分开的采集轮次做设备校准。无需为推进静态调查要求大屏用户复测。


## 补充：优先纯 RTS，按实际出包 context 对比环境

用户确认 A 优先；B 仅在纯 RTS 难以可靠工作时作为备选。以下将每个 epoch 单独关联 tcid、rts_property、rts_transform 和 sample，避免 context 重建后串用属性。Surface 三档合计 1226 个 RTS 样本（428、417、381）均来自枚举序号 3 的 Touch，匹配 Pointer 设备 65689（Microsoft HID RID 的 000D_0004 集合，maxContacts=10）。同时枚举到 HIDSPI Device，另一 Touch context 未返回宽高。大屏 499 个 RTS 样本均来自序号 1 的 Touch，匹配 66199（HID Interface，maxContacts=40）。大屏另有同名设备 66235 和未出样本但有宽高的序号 4 Touch context，其宽高上限均为 32767；活动 context 的上限为 18950/10660。不能按产品名、首个 Touch 或机器型号选择宽高属性。

在 300% 比较，两台均启用相同 extended 请求、多点接口及首 mouse context（Sx=Sy=0.11338583），均枚举两组 Touch 与两组 Pen。活动 context 的类型和实际包来源排除了把 Pen 值当成手指宽高的解释。Surface 活动 touch context 返回 confidence，大屏返回 pressure。能力字段、枚举顺序与设备名仅记录环境。Surface 本机 pnputil 显示 MSHW0485 下独立的 Surface Touch Screen Device、Surface Touch Pen Device 和 Surface Touch Pen Processor 集合；不能据此将 PnP 集合与一次历史采样的 RID 端点直接等同。

以 (max−min)/resolution 将每个属性的**声明全量程**换算为毫米。结果为：

| 属性全量程（毫米） | Surface | 大屏 |
| --- | ---: | ---: |
| 实际出包 Touch 的 X/Y | 273.80 × 182.50 | 868.70 × 498.30 |
| 同一 Touch 的 WIDTH/HEIGHT | 273.88 × 182.58 | 1895.00 × 1066.00 |
| 首 mouse context 的 X/Y | 277.00 × 189.00 | 1900.00 × 1070.00 |
| Pointer 设备矩形 | 273.89 × 182.59 | 868.71 × 498.31 |

鼠标栏来自对应 context 的 X/Y 描述，不是 EDID 或尺量实物。宽高栏是字段最大可表示的长度，不是本次手掌尺寸，也没有保证它覆盖整块屏。Surface 的两组 touch 属性使用很接近的标尺；大屏宽高声明长度量程约为位置轴量程的 2.18 和 2.14 倍，却与鼠标 context 的声明量程接近。宽高的每厘米计数与位置轴每厘米计数也不同，现有 demo 因而额外乘上 3.772、6.576。前述约 2.2 是全量程比，不能用作修正系数。按 Windows 可见元数据定位到了刻度分歧，无法只凭日志判定固件、驱动或 Windows 哪层产生它。用户提供的四边红外可作硬件背景；公开的 HID/RTS 通用触摸标识不编码光学技术或包值是否已经转换。尚无依据按红外、有无笔或产品名分支。

A 的研究对象为实际出包的 context 和逐轴单位映射。继续用手头记录验候选、保留本机三档和大屏的反例；后续有其他设备或同机其他活动 context 的样本再独立验判据。当前可分别为两组已测环境选出纯 RTS 算法；未知环境的统一判定仍待证实。
