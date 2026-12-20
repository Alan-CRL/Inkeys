# C2.1 技术设计

依据：`../archive/2026-11/11-26-rts-contact-probe-v3/findings.md` §3–§6；demo 实现见调查分支 `codex/investigate-rts-contact-area` 的 `ResTest/TouchContactProbe/TouchContactProbe.cpp`（`ResolveScale`、`ResolvePointerScale`、`PointerE`、自检 `closeTo` 数值），仅作对照，不导入。

## 1. 现状

| 路径 | 位置 | 现式 |
| --- | --- | --- |
| RTS | `Draw3.RealtimeStylus.cpp` `PrepareAreaTransforms` → `Draw3.SpeedEraser.cpp` `ResolveContactLengthTransform` / `ConvertContactArea` | `spanToCanvas = spanToAxis × |S/C|`，`spanToAxis` 由声明单位与分辨率求得；宽用 (Sx, Cx)、高用 (Sy, Cy)；要求单位齐全否则判缺失 |
| WM_POINTER | `Draw3.WindowControl.cpp` 约 1442 行 → `Draw3.MouseInput.h` `PointerInput::ContactArea` | 直接取 `rcContactRaw` 宽高 |
| 设备缓存 | `WindowController::PointerDeviceFor`，`pointerDevices_` 只在停止输入与销毁时清空 | 旋转、分辨率变化后不更新 |
| 诊断 | `[TouchAreaDevice]`（`Channel::TouchArea`，“输入与橡皮诊断”开关） | 输出旧式 `spanToAxis` |

下游（速度橡皮触摸面积辅助、手掌橡皮、画布调试框）只消费 `ContactSnapshot::contactSize`（画布像素）与 `contactAreaUnits`，接口不变。

## 2. RTS：公式 E

### 2.1 换算

记 span(m) = m.nLogicalMax − m.nLogicalMin；S = 共享位置倍率（ink→画布像素，`positionScaleX/Y`）；C = 该 context 的 `contactScaleX/Y`（ink→digitizer）。HID = raw × C_原生X。

- **横屏**（屏幕方向 = 设备原生方向）：
  - 宽 = raw_w × |Sx| × span(X)/span(W)
  - 高 = raw_h × |Sy × Cx/Cy| × span(Y)/span(H)
- **竖屏**（显示相对原生旋转 90°/270°）：RTS 的 X/Y 属性、S、C 已换到屏幕方向，宽高原值与宽高属性仍是原生方向。原生 X = 屏幕竖直，原生 C_X = 屏幕 Cy：
  - 屏幕竖直长度 = raw_w × |Sy| × span(Y)/span(W)
  - 屏幕水平长度 = raw_h × |Sx × Cy/Cx| × span(X)/span(H)
  - `contactSize = {屏幕水平长度, 屏幕竖直长度}`
  - **2026-11-30 已用日志 06（SP11 竖屏）核对**：竖屏 touch context 的 X 为 0–18258、Y 为 0–27388，C 为 (0.7188189, 0.7188451)，正是横屏 (Cx, Cy) 对调；宽高属性仍为 W 0–27388、H 0–18258。按上式包 1693×1674 得屏幕竖直 128.0 px、水平 126.5 px，与 Pointer 每 HID 计数的像素（竖直 2880/27388、水平 1920/18258）一致；若沿用横屏配对，宽会算成 85.3 px。Pointer 竖屏 HID 890×841 → 水平 88.4、竖直 93.6 px，与 `rcContactRaw` 88×94 一致。

### 2.2 代码改动

- `ResolveContactLengthTransform`（`Draw3.SpeedEraser.h/.cpp`）改为 E 语义：入参改为位置轴与宽高的逻辑范围、本轴 S、HID 还原系数 C_raw、本轴 C_axis；`spanToCanvas = |S × C_raw / C_axis| × span(axis)/span(size)`。不再要求声明单位与分辨率（设备 11 的宽高 usage 没有单位，E 仍有定义）；保留逻辑范围、倍率非法与非有限值的失败状态。`spanToAxis` 字段改存 span(axis)/span(size)，供日志使用；`unitConverted/resolutionAdjusted` 若无其他使用者则删除，否则保留为日志字段。
- `PrepareAreaTransforms` 按 §2.1 选择横/竖屏配对；`RtsContextDecoder` 增加 `portrait` 标记，`DecodeSnapshot` 在竖屏时对调输出宽高。`ConvertContactArea` 的逻辑范围检查保持（按原生宽高属性）。
- 方向来源：画布窗口所在显示器的 `EnumDisplaySettingsExW(...).dmDisplayOrientation`（DMDO_90 / DMDO_270 为竖屏）；Win7 可用。以 DMDO_DEFAULT 为原生方向。

### 2.3 显示变化后重建

findings §3.5：旋转后 RTS 不及时发 `UpdateMapping`。做法：
- Host 已在窗口过程处理 `WM_DISPLAYCHANGE`（`Draw3.Host.cpp` 约 4484 行），在此递增 RTS 的“显示修订号”（原子量）。
- RTS 插件在下一次 `StylusDown`（或包回调）时发现修订号变化且没有活动接触，按 `UpdateMapping` 同一路径执行 `ResetDecoderLifecycleState` + `RebuildCurrentContextDecoders`，重取 S、C、属性与方向。有活动接触时推迟到全部抬起后。
- 实现时确认写锁（`RtsStateWriterGuard`）与回调闸门在该路径可用；若插件内无法安全重建，改为在窗口线程标记、在 RTS 回调线程消费。

## 3. WM_POINTER：HID 原值按 E

- `PointerDrawingApi` 增加动态加载的 `GetPointerDeviceProperties` 与 `GetRawPointerDeviceData`（Win8+；缺失时为空）。
- `PointerDevice` 增加：宽高两个 `POINTER_DEVICE_PROPERTY`（page 0x0D、usage 0x48/0x49）、`eScaleW/eScaleH`、`portrait`。`PointerDeviceFor` 首次描述设备时：
  - `eScaleW = (竖屏 ? 显示高 : 显示宽) / span(W)`，`eScaleH = (竖屏 ? 显示宽 : 显示高) / span(H)`；显示宽高取 `displayRect`；`portrait` 取 `POINTER_DEVICE_INFO.displayOrientation`（DISPLAYCONFIG_ROTATION）为 ROTATE90 / ROTATE270（审核修正：原写法按 ORIENTATION_PREFERENCE 掩码会把 180° 当竖屏、漏掉 270°）。
- 逐帧（触摸、`TOUCH_MASK_CONTACTAREA` 有效）：`GetRawPointerDeviceData(pointerId, 1, 2, usages, values)` 取最新帧 HID；w = HID_w × eScaleW，h = HID_h × eScaleH，竖屏对调；`rawContactSize` 记 HID 原值。生产路径每条消息只处理最新帧，与只能取最新帧的 API 一致。
- 退回：API 缺失、设备无宽高 usage、调用失败或 HID ≤ 0 时，沿用 `rcContactRaw`（现有 `PointerInput::ContactArea`）。
- `WM_DISPLAYCHANGE` 时把 `pointerDevices_` 标记为失效，下一包原位重新描述（审核修正：清空会让随后的 `WM_POINTERDEVICECHANGE` 因“未知设备”取消所有设备的接触）。逐帧读 HID 前要求 `TOUCH_MASK_CONTACTAREA`。

## 4. “触摸面积回报”日志

- `Log::Channel` 新增 `ContactArea`（名称 "ContactArea"）；配置 `Experimental.Inkeys3.ConsoleOutput.ContactArea`（默认 false、NoUpload）；调试页“调试日志输出”分区新增开关“触摸面积回报”，接线方式照现有 `TouchArea` 开关（启动时读配置置通道掩码、重启生效）。
- 输出（全部门控在通道开关后，关闭时不格式化）：
  - RTS context：`[ContactArea] rts-context tcid gen kind Sx Sy Cx Cy portrait`，X/Y/W/H 各属性的逻辑范围、单位、分辨率，E 系数 `e_per_raw_w/h`。
  - Pointer 设备：`[ContactArea] pointer-device device product rotation displayRect`，宽高 usage 的 logical/physical/unit/exponent，`e_per_hid_w/h portrait`。
  - 逐样本（Down/Move/Up）：`backend tcid/device cid phase raw_w raw_h e_w_px e_h_px units`；Pointer 另记 `rcContactRaw` 宽高便于核对。
- **实现调整（2026-11-30）**：现有 `[TouchAreaDevice]` 仍留在“输入与橡皮诊断”通道（它由该开关的限频机制驱动，迁移会牵动 Host 的 touchAreaTrace 链），只把换算字段改为 E 口径（`formula=E portrait axisSpanPerSizeSpan spanToCanvasPx`）；新通道另记 RTS context（每次发布 Touch decoder）、Pointer 设备（每台设备一次，显示变化后重记）与逐样本 raw/E。逐样本日志放在绘制线程的 `traceInputConsumption`，两种后端共用，记录的是实际被消费的报点。

## 5. 兼容与风险

- 红外型号若 E 判断有误，只影响该型号，差固定约 2.2 倍（findings §4）；日志保留原值与系数便于复核。
- Win7：RTS 是否同样需要 ×Cx 未观察；WM_POINTER 在 Win7 不可用，不受影响。
- 设备 11 类“报了宽高 usage 却只填固定值”的设备，E 下得到很小的固定尺寸，属已知范围外问题（占位值判无效留到中期后）。
- 手掌识别阈值不变；Surface 上面积约缩小为原来的 0.5–0.6 倍，红外屏变大，手掌识别灵敏度会随之变化，实机再评估。
