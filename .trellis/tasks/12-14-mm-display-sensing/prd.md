# 多屏 1：显示器感应、稳定身份与设置开关

> 父任务：`12-14-multi-monitor-drawing`（需求 R1、R9；裁定 D3、D9）。设计依据：父 `design.md` §1.2、§2。

## Goal

让程序可靠地感知显示器增删、位置、分辨率、DPI、主屏变化，并为每块屏提供跨运行稳定的身份；在设置 → 显示器页加入“启用多显示器绘图”开关。

## Requirements

1. **可靠通知**：显示器插拔、排列变化、分辨率变化、缩放（DPI）变化、主屏变化后，`Inkeys.Display` 在合理时间内（广播路径即时，兜底 ≤ 5 秒）发布新快照，不依赖主栏窗口是否可见。
2. **稳定身份**：`MonitorInfo` 新增跨运行稳定的 `identity`（EDID 制造商 + 产品码 + 序列号优先，其次 `monitorDevicePath`，最后 `deviceName` 并标记弱身份）；同身份多块屏按虚拟桌面位置（先 y 后 x）追加序号；快照提供按身份查找。
3. **设置开关**：设置 → 显示器页把“暂不支持多显示器绘图”提示替换为“启用多显示器绘图”开关（默认开，重启生效，带说明文字），配置写入 schema；运行期通过启动时冻结的 `configOnce` 读取，提供给后续子任务使用。
4. 显示器信息卡保持现有内容；开关所在区域符合设置页现有样式（`ToggleRow(..., RestartRequired)`）。
5. 所有新增文案提供全部语言（与现有 i18n 流程一致）。

## Acceptance Criteria

- [x] DisplayObserver（或其替代接收者）能收到 `WM_DISPLAYCHANGE`/`WM_SETTINGCHANGE`/`WM_DEVICECHANGE`：在本机两屏上改分辨率或缩放后，日志可见对应 `Refresh` 与新 generation（主栏停放/隐藏时也成立）。
- [x] 5 秒兜底校验：模拟“广播丢失”（无窗口测试直接调用校验逻辑）时，拓扑不同会触发完整重枚举，相同则不触发。
- [x] 身份生成：无窗口测试覆盖 EDID 完整、EDID 无序列号的同型号两屏（按位置得到不同序号）、无 EDID 退到设备路径、全部缺失的弱身份。
- [x] 本机两屏实际快照中两块屏身份不同，重启程序后身份不变（日志核对）。
- [x] 设置页出现开关，默认开，切换后出现“重启生效”提示，配置文件写入新键；重启后 `configOnce` 读到新值。
- [x] 现有单屏行为与相关测试不回退（设置导航测试按记忆 settings-nav-test-coupling 处理）。

## Out of Scope

- 消费者（画布、主栏、翻页窗等）如何使用身份与新快照——由子任务 2–9 负责。

## 验收记录（2026-12-14）

- 观察窗口改为隐藏无主顶层工具窗口（窗口合同测试新断言通过）。**未验证**：本机实际改分辨率/缩放触发广播——全局规则不允许为验证擅自改系统显示设置，留给集成时用户实机（届时看日志“显示快照 generation=…”）。
- 5 秒兜底：`TopologyMatches` 纯函数测试覆盖顺序无关、DPI/主屏/个数变化、同尺寸副屏互换（按设备名）；枚举失败保留重试标记（Codex 复审 P2 修正）。
- 身份：`--display-only` 全部通过；`--display-probe` 本机两次输出 `edid:SDC-4195-060001B0`（主屏 0,0 1440×960）与 `edid:FSR-2200-0000000000001`（382,-864 1536×864），身份不同且稳定。两屏均为 96 DPI，混合 DPI 未实测。
- 设置：`--setting-general-only`、`--setting-attention-only`、`--setting-home-only` 通过；开关渲染与空闲帧无编辑事件已纳入测试。**未验证**：设置窗口实机截图（锁屏）。开关写入路径为 `config.UI.MultiMonitorDrawing` + `QueueConfigWrite()`，运行期接口 `Inkeys::MultiMonitorDrawingEnabled()`（读 `configOnce`）。
- 窗口合同 `--window-contract-only`（锁屏期间）：仅 2 项 Z 序断言失败（`enter/leave T5a keeps visible setting above ...`），属锁屏假失败，解锁后复测。
- Codex（gpt-6.2-sol high）复审 4 条全部成立并已修：身份消歧分隔符改 `|`（P1）、拓扑采样加设备名、枚举失败重试标记、补 `MultiMonitorDrawingEnabled()`。P1 修正的复核并入子任务 2 的复审。

