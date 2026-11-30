# RTS 与 WM_POINTER 接触框偏差调查

2026-11-26，调查基线为本地 refactoring/draw 的 8fcd03e7。比较对象是手指接触框的完整宽、高（px）及两者乘积（px²）。本机反馈来自相似触摸，大屏反馈尚无 Pointer 对照。

## 生产路径与历史修复

| 路径 | 在本提交中实际执行的操作 |
| --- | --- |
| WM_POINTER | Draw3.WindowControl.cpp:1435 检查 TOUCH_MASK_CONTACTAREA 并取 rcContactRaw。Draw3.MouseInput.h:190 计算 right-left、bottom-top，生产调用使用默认比例 1。空矩形作缺失处理。系统已给出原始屏幕像素框，此处未发现额外缩小。 |
| RTS | Draw3.RealtimeStylus.cpp:879、924 按当前 tcid 实际返回的 GUID 顺序和 PROPERTY_METRICS 建 decoder；:511、1037 预计算逐轴变换并用于实际包。文件前部 DecodeContactSize 的简单乘法仅由测试入口调用。 |
| 换算 | Draw3.SpeedEraser.cpp:559 起先按宽高各自的单位和分辨率折成相应位置轴计数，再乘 abs(S/C)。C 是当前 tcid 的 ink→digitizer，S 是 Draw3.RealtimeStylus.cpp:1836、1853 从枚举首个 tcid 的同一 API 取得的倍率。结果标为 CanvasPixels。 |
| 下游 | Draw3.PalmEraser.cpp:157 起在识别窗口内保留最大的 W×H，并按当前定尺设置处理。用最后看到的橡皮直径与某一帧 Pointer 宽度比较，会混入峰值及定尺策略。 |

以上生产文件均位于 Inkeys/Inkeys/Drawing/Draw3/。97f351b6 已处理宽高与位置轴分辨率不同的设备。ba76c4ec 又补上除以 C，保留既有位置路径。上次归档记载 Surface Pro 11 实测仍略偏大，用户当时认为合理；没有记录与 WM_POINTER 的配对宽高，也没有完成异常大屏的验证。参见[前次验收](../archive/2026-11/11-06-palm-eraser-phase1-coordinate-size/validation.md)。

**可以静态确定的问题**：API 给出的 S 的目标空间是首设备的数字化器坐标。当前代码用它承担目标显示器像素映射，没有验证两者相等。固定触摸设备和显示映射，仅把首设备倍率改为两倍，就能让同一个包的宽高各变两倍、面积变四倍。触摸设备本身排第一时 S/C 等于 1，此时换算直接将触摸位置轴计数用作像素。偏大还是偏小取决于实际像素映射；设备排列、倍率和目标屏之间的关系需要在反馈机器上核实。坐标实测准确且映射线性时，相同 S/C 用于长度可能恰好正确。

Microsoft 定义 WIDTH/HEIGHT 为接触宽高，各自的 fResolution 为每物理单位的计数。WPF 的 WISP 源码也先取 value/resolution，再换算单位；其固定 96 DPI 属历史布局行为。Pointer 的 rcContactRaw 已是屏幕像素。上述契约没有保证相似的两次触摸逐帧得到相同框。[RTS 倍率](https://learn.microsoft.com/en-us/windows/win32/api/rtscom/nf-rtscom-irealtimestylus-getpacketdescriptiondata) · [包属性](https://learn.microsoft.com/en-us/windows/win32/tablet/packetpropertyguids-constants) · [属性度量](https://learn.microsoft.com/en-us/windows/win32/api/tpcshrd/ns-tpcshrd-property_metrics) · [WPF 实现](https://source.dot.net/PresentationCore/System/Windows/Input/Stylus/Wisp/WispStylusTouchDevice.cs.html) · [Pointer 接触框](https://learn.microsoft.com/en-us/windows/win32/api/winuser/ns-winuser-pointer_touch_info)

## 历史样本对上述假设的约束

[设备记录](../archive/2026-09/09-12-speed-eraser-physical-scale/validation-contact-area-metadata-20260914.md)给出 raw 1374×1578、宽高约 1000 counts/cm，对应约 13.74×15.78 mm。位置轴范围为 27388×18258，轴分辨率约 1000.29218、1000.43835 counts/cm，C 约 0.718845、0.718819。raw 来自先前用户样本，描述符来自隐藏窗口，未采集同帧 Pointer。

| 算术回放的条件 | 现公式宽×高 |
| --- | --- |
| 采用记录中隐藏窗口的 S = 0.0377952754 | 72.26×83.01 px |
| 假设可见窗口的 S = 192/2540 | 144.53×166.01 px |
| 独立交叉计算，假设设备全范围映射到 2880×1920，取位置轴计数乘显示像素跨度/位置轴计数跨度 | 144.53×166.01 px |

后两行吻合。若本机实际满足这些条件，替换 S/C 的来源几乎不会改变这个样本。仅凭历史元数据不能把本机差异归因于首设备倍率，更不能用一个统一系数缩小所有设备。历史隐藏窗口和假设可见窗口的两倍差距也不能当作已测得的 RTS/Pointer 差距。

## 最小解决方案与判别方法

1. 先对每个反馈设备独立建立标尺。Draw3.RealtimeStylus.cpp:403 起已有按 cursor 枚举和匹配 Pointer 设备的慢路径，调用 GetPointerDeviceRects；当前保存屏幕矩形而未缓存设备物理矩形尺寸。在唯一匹配、有效且轴向已核实的直接触屏上，以当前设备的物理范围和映射屏幕像素范围计算预期宽高。轴向一致时，每轴 lengthHM = rawSpan / spanResolution × (厘米取 1000，英寸取 2540)，expectedPx = lengthHM × mappedDisplayExtentPx / deviceExtentHM。对宽高分别做，不引入位置平移。90°/270° 屏先核对轴交换，局部映射先核对有效区间。此式依赖两个 API 描述同一物理范围。[GetPointerDeviceRects](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getpointerdevicerects)
2. 在本机与大屏分别记录同屏同位置、固定接触物的轻压/重压静止段，多次切换两后端采样；能对齐同一硬件帧时优先比较该帧，否则比较各组稳定段中位数和波动。记录两轴 raw、分辨率与单位、S/C、tcid/cursor/代次、设备矩形、屏幕矩形及方向、RTS convertedPx、Pointer mask 和 rcContactRaw 宽高。取识别/定尺前的宽高，同时算宽比、高比与面积比。缺失字段单列。
3. 若独立标尺与 Pointer 吻合，而现公式差值与 S/C 的倍率偏差吻合，则只替换 RTS 接触长度系数来源。在设备/映射变化时重建缓存，逐包只乘两次。保留笔迹位置、识别阈值及橡皮定尺。无可靠匹配、元数据异常或 Win7 缺少该 API 时，保留原始值并标记映射可信度；可信映射缺失时让面积辅助跳过该样本，正常书写仍可用。Win7 如需维持面积功能，应先独立验证其 RTS 设备到目标窗口的标尺。
4. 若两种像素计算已吻合而 Pointer 仍系统性偏小，则分别核对 RTS 原始物理尺寸、Pointer 原始框及可用 HID 宽高/描述符，区分驱动上报、系统后端处理与抽样阶段差异。若两个后端都比实物大，优先核对设备上报的接触包围框和标尺；若仅橡皮显大，再查峰值与定尺设置。现有材料不足以判定驱动错误或 Windows 对接触框作了固定比例处理。
5. 后续回归至少覆盖固定目标屏时交换首 tcid、两轴倍率不同、旋转和缺失映射，断言宽高独立于无关设备顺序；再用本机/大屏记录回放。InkeysHeadlessTests/speed_eraser_tests.cpp:1933 起传入构造的倍率，能验证数学运算，无法判定真实设备选取得到的标尺。

本次在独立 worktree 静态核对生产源文件、提交及官方 API，并对历史数字作算术复算。没有修改产品源码或运行编译、测试、GUI 和设备采样。
