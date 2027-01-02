# S1 实施计划

分工（2026-12-02 用户确认）：Claude 写代码、修复与自审；Codex `gpt-6.2-sol` High、`service_tier=default`、`--sandbox read-only` 只读审查。子代理一次一个，不并行写代码；构建与跑测由 Claude 执行。开工时间：S1–S6 全部规划并审阅之后。

源文件规则：改动的 `.cpp/.cppm/.h/.inl` 保持 UTF-8 BOM + CRLF；不用 `sed -i` 改源码；i18n 改动用 `Scripts/i18n.ps1`（需 pwsh）检查 20 份语言文件键集合一致。

## 0. 基线

- [ ] `InkeysRepo.sln` `Debug|ARM64` 完整构建（ARM64 原生 MSBuild，超时 ≥ 5 分钟）。
- [ ] 基线门禁记录到 `research/baseline-gates.md`：`InkeysHeadlessTests.exe --no-window`、`--window-contract-only`（连跑两次，记录既有不稳定用例）；`Inkeys.exe --draw3-hidden-test`、`--config-boundary-test`、PPT 系列与白板存储自检（沿用合并任务的选定 41 项清单）。
  - 产品自检用 `& $exe <参数> | Out-File`，参数不得带尾随空格。

## 1. 根置顶原语与日志

- [ ] 新增 `RootRaiseTrigger`、`RootRaiseOutcome`、`RaiseEnvironmentRoot` 与边沿记录器（design §1、§4）；`Command` 携带 trigger，同步／异步入口与各调用方传入原因。
- [ ] 无窗口测试：band 选择、flags、边沿记录器。

## 2. 替换置顶与相对校正路径

- [ ] `RefreshOverlayGroup`、白板分支、`ApplyBand`、`PromotePpt`、回滚三处改用新原语（design §2 表）。
- [ ] `WorkspaceNativePolicyMatches` 删除 Z 序／owner 读回部分。
- [ ] `PrepareSettingZOrder` 与 `Show(Setting)` 去掉读回补抬。
- [ ] 删除不再使用的 `ZOrderPolicy` 函数、`GroupMatches`、owner 修复与对应策略测试；确认无其他路径依赖刷新修复 owner。
- [ ] 删除或收敛 `Window.Legacy.cpp`、`Ppt.cpp` 的重复失败快照日志（design §4）。
- [ ] 门禁：完整构建；headless 全量；`--window-contract-only` 两次。

## 3. 启动门槛

- [ ] `PrepareDraw3WindowTopmost` 只保留身份校验；首帧后刷新失败不退出（design §3）。
- [ ] 启动决策测试：根置顶失败不阻止启动。
- [ ] 核对依赖 `InitialTopmostRefresh` 里程碑或 `[Draw3Topmost] result=ready` 的自检并按新语义调整。
- [ ] 门禁：完整构建；`--draw3-hidden-test`、`--config-boundary-test`、合并任务选定清单。

## 4. 窗口合同测试改写

- [ ] `window_tests.cpp` 真实 HWND 用例按 design §6 改写；`whiteboard_ui_tests.cpp` `TestWindowContracts` 中与连续性相关的断言同步。
- [ ] 门禁：`--window-contract-only` 连跑两次，区分既有不稳定用例。

## 5. 一次性窗口快照

- [ ] `Window::Service::CaptureDiagnosticSnapshot()`（design §5），不读外部窗口标题。
- [ ] 设置调试页按钮、5 秒延时后台采集、合成 Draw3 运行快照字段写 `[WindowSnapshot]` 一行；i18n 20 份。
- [ ] 门禁：完整构建；`Scripts/i18n.ps1 check`；设置页相关 headless（`setting_design_tests` 导航用例若受影响，按记忆先单跑导航函数定位）。

## 6. 规范与收尾

- [ ] 更新 `canvas-freeze-boundaries.md`、`rendering-and-ui.md`、日志清单（design §7）。
- [ ] 全量门禁：完整构建、headless 全量、`--window-contract-only`、基线产品自检清单；`git diff --check`；改动源文件 BOM + CRLF 核对。
- [ ] 自审 diff（如启用 Codex 则审查后修复）；父任务地图更新 S1 状态与最终集成待验项（Win7／现代系统外窗插入、Wine 启动、Setting 在绘制态的层级）。
- [ ] 经用户授权后提交；回滚点：§2 与 §3 可分别提交，便于单独 `git revert`。
