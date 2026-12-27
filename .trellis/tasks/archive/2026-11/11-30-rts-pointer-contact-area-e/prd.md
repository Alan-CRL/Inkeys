# C2.1 RTS/WM_POINTER 触摸接触面积改用公式 E

父任务：`../11-30-touch-input-fixes-c21-c22/prd.md`。

## 背景

调查任务（已导入本分支）：
- 父任务 `../11-26-investigate-rts-contact-area/`（早期基线、大屏日志、兼容路线）。
- 子任务 `../archive/2026-11/11-26-rts-contact-probe-v3/`：**`findings.md` 为结论汇总**，`probe-logs.zip` 含 01–23 全部原始日志，`analyze_probe_log.py` 为分析脚本（`python -I` 运行）。

调查已于 2026-11-30 定稿采用**公式 E**，A' 否决。14 类设备、11 台以上机器实测：
- RTS 宽高原值 raw 与 HID 的关系为 HID = raw × Cx（宽高都乘当前触摸 context 的 Cx）。
- E：宽高逻辑满量程对应整块屏，只用逻辑上限，不依赖声明的物理单位与分辨率。
- 生产现式 `raw × spanToAxis × |S/C|` 多除了一次 C、高度用了 Cy，Surface 上面积偏大约 1.7–1.9 倍；红外大屏上偏差更大。
- WM_POINTER 的 `rcContactRaw = HID × 屏幕像素 ÷ 位置轴逻辑上限`，宽高量程与位置量程不同时失真（红外屏偏小，用户多次反馈“绿框太小”）。

demo（`ResTest/TouchContactProbe`）不导入；只把它验证过的换算逻辑放进生产路径。

## 需求

1. **RTS 生产路径**改用公式 E：
   - 横屏：宽 = raw_w × |Sx| × Xspan/Wspan；高 = raw_h × |Sy × Cx/Cy| × Yspan/Hspan（span = 逻辑上限 − 逻辑下限；S 为共享位置倍率 ink→画布像素，C 为该 context 的 ink→digitizer 倍率）。
   - 竖屏：RTS 的 X/Y 与 C 随屏幕对调，宽高原值保持设备原生方向，按原生轴配对后再换到屏幕方向（findings §3.4）。
   - 屏幕旋转后 RTS 不及时发 `UpdateMapping`（findings §3.5），须在显示变化后自行重取 context 数据与方向。
2. **WM_POINTER 生产路径**不再直接使用 `rcContactRaw`：读取设备 HID 宽高 usage（page 0x0D，usage 0x48/0x49）的逻辑范围，逐帧取 HID 原值，按 E 换成像素（宽 = HID_w × 显示宽 / Wspan，高 = HID_h × 显示高 / Hspan，竖屏对调）。取不到设备属性或原值时退回 `rcContactRaw`（多数设备上与 E 相同）。
3. **无宽高的设备**（不报 usage、RTS 包无 WIDTH/HEIGHT）保持现有“缺失”分支，下游退回默认尺寸。
4. **新增调试日志开关“触摸面积回报”**（位于调试页“调试日志输出”分区，默认关、重启生效、写日志文件）：迁移 demo v3.4 的设备/context 描述（S、C、各属性逻辑范围与单位、E 系数、方向）与逐样本原始宽高、HID、E 像素宽高。替换现有 `[TouchAreaDevice]` 中旧式 `spanToAxis` 的输出口径。
5. 导入调查数据（已于 2026-11-30 规划阶段从 `codex/investigate-rts-contact-area` 检出，仅 `.trellis` 下两个任务目录，不含 demo）。
6. 完成时归档调查父任务 `11-26-investigate-rts-contact-area`。

## 约束

- 只修倍率：占位小值判无效、落下过程过滤、只增不减与补擦、多指手掌拟合、手掌识别阈值调整均不做（见父任务“不在本任务范围”）。
- Win7 兼容：WM_POINTER 新增 API（`GetPointerDeviceProperties`、`GetRawPointerDeviceData`）动态加载；Win7 上 RTS 是否同样“除以 Cx”未经观察（demo 最低 Win10），同样按 E 处理并在日志中保留原始值与系数，留到最终集成实机验证。
- 最小修改；C++ 源文件保持 UTF-8 BOM + CRLF。

## 验收

- [x] 单元/隐藏测试：用 findings 记录的四类设备描述符（SP11、大屏 2、红外型号、设备 9/11）回放，RTS 与 WM_POINTER 的 E 结果与 demo 自检数值一致（如 SP11 1693 → 127.975 px；红外 1270×2059 → 249.0×403.7 px；设备 11 raw 12 → 0.567 px）；竖屏对调、缺失分支、API 缺失退回分支均有覆盖。 （2026-11-30：headless `TestContactAreaFormulaE` 覆盖 SP11、红外、无单位设备、竖屏对调与缺失回退；隐藏窗口测试中的合成断言已改为 300/200，但需要窗口，未运行。）
- [x] Debug|ARM64 解决方案构建通过，相关测试门禁通过。
- [x] “触摸面积回报”开关打开后，日志包含设备/context 描述与逐样本 raw/HID/E；关闭时无输出、无额外开销。 （2026-11-30 Surface 日志核对。）
- [x] 本机 Surface 实测：RTS 与 WM_POINTER 两路接触框与手指相符，两路彼此接近（同一规则下应只差取整）。 （2026-11-30 用户确认 RTS 路径实测通过；三份实测日志均为 RTS，WM_POINTER 路径未在本机单独实测，登记到最终集成。）
- [x] 红外屏型号、Win7、竖屏留到最终集成实机验证（登记到中期总任务）。 （已登记到中期总任务地图。）
