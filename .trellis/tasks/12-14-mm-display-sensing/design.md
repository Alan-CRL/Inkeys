# 多屏 1 · 设计

## 1. 通知来源

- 现状：DisplayObserver 以 `HWND_MESSAGE` 创建（`Window.cpp:1727-1732`；规格 `IdtMain.cpp:4371-4379`），`Display.cpp:1034-1036` 的广播分支实际收不到；完整重枚举只靠主栏 HWND 转发（`Bar.Interaction.cpp:3919-3927`）。5 秒定时器只走任务栏快路径（`Display.cpp:1484-1487`）。
- 改为：DisplayObserver 改成**隐藏的普通顶层窗口**（`WS_POPUP`，`WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE`，从不显示，不登记进置顶/穿透策略），保留现有 owner 线程、WinEvent hook 与定时器职责。若 Window Service 对顶层窗口有统一策略，按“诊断/服务窗口”类处理，不参与工作区事务。
- 兜底：5 秒定时器在任务栏快路径后追加轻量拓扑校验：`EnumDisplayMonitors` + `GetMonitorInfoW` + DPI（Win7 走现有回退）与当前快照比较个数、bounds、DPI、主屏；不同则 `Refresh(Display)`。校验函数设计为纯函数（输入两组 {bounds, dpi, primary} 列表）便于无窗口测试。
- `WM_DPICHANGED`：后续每屏窗口（子任务 2、5）收到时调用 `Refresh(Display)`；本子任务只提供入口与约定（写入 spec 的显示快照合同）。

## 2. 稳定身份

- 在 `EnumerateSnapshot()`（`Display.cpp:669-760`）完成 DisplayConfig 映射与 EDID 解析后，为每块屏计算 `identity`：
  1. EDID 可解析：`"edid:" + 制造商3字母 + 产品码(4hex) + 序列号(8hex，0 时省略)`；EDID 描述符里的文本序列号（0xFF 描述符）若存在优先替代数字序列号。
  2. 否则 `monitorDevicePath`（去掉实例易变部分前先核对实际字符串格式，开工核对时记录本机样例）。
  3. 否则 `"weak:" + deviceName`，`identityStrength = Weak`。
- 去重：同 `identity` 出现多次时，按 `bounds` 先 top 后 left 排序，依次追加 `"#1"`、`"#2"`……（第一个不加）。
- `Snapshot::FindByIdentity(std::wstring_view)`；`EqualMonitor`（`Display.cpp:192-224`）把 `identity` 纳入语义比较。
- 纯函数 `ResolveMonitorIdentities(span<const IdentityInput>) -> vector<std::wstring>` 便于测试。

## 3. 设置开关

- 配置键：在 `Other.Config.cppm` 的 `INKEYS_CONFIG_SCHEMA` 中加入显示器相关分组下的布尔键（命名按 schema 现有风格，例如 `Display.MultiMonitorDrawing`，开工核对时以 schema 实际层级为准），默认 `true`。
- 页面：`Setting.Pages.cpp:2104` 的显示器页函数现不接收草稿与事件参数；采用“直写配置 + `QueueConfigWrite()`”模式或接入 draft，二者选与同类重启开关一致者（参照 r1 §6.2 的现有 `RestartRequired` 开关）。若放进 `GeneralDraft`，新字段加在末尾。
- 文案：新增标题与说明（例如“启用多显示器绘图 / 在每块显示器上绘图与显示白板；关闭后只在主显示器（放映时为放映屏）绘图。重启后生效”），按 i18n 流程补全全部语言（`Scripts/i18n.ps1` 需 pwsh 7）。
- 运行期读取：提供 `bool MultiMonitorDrawingEnabled()`（读 `configOnce`），供子任务 2、5–9 使用。

## 4. 测试

- 无窗口：身份生成、拓扑校验纯函数。
- 设置：现有 setting 设计/导航测试中与显示器页相关的用例同步更新。
- 本机：两屏改缩放/分辨率，看日志 generation 递增与身份不变。

## 开工核对与实现修订（2026-12-14）

- 身份消歧序号改为 `|2`、`|3`（设备路径本身含 `#`，EDID 文本序列号中的 `|` 先替换为 `_`）；身份格式：`edid:<制造商>-<产品码4hex>[-<文本序列号>|-<数字序列号8hex>]`、`path:<小写设备路径>`、`name:<设备名>`（弱）、回退快照 `fallback:primary`（弱）。
- `TopologySample` 增加设备名，逐屏对应比较；完整枚举失败置 `enumerationRetryPending`，5 秒定时器据此补做完整刷新。
- 配置键 `UI.MultiMonitorDrawing`；运行期接口 `Inkeys::MultiMonitorDrawingEnabled()`（`Other.Config.cppm`）。
- 主程序显示订阅每次语义变化写一行 `Window` 模块 Info 日志“显示快照 generation=…”（身份、几何、DPI、主屏）。
- 测试程序新增 `--display-only`（显示纯函数测试）与 `--display-probe`（本机真实枚举并打印身份）。
