# 多显示器绘图基础支持 · 执行计划

> 本文件是父任务的执行与集成计划；各子任务的具体步骤在其 `implement.md`。设计依据见 `design.md`，需求与裁定见 `prd.md`。

## 1. 子任务顺序与依赖

| 顺序 | 子任务 | 依赖 | 交付 |
|---|---|---|---|
| 1 | `12-14-mm-display-sensing` | — | 可靠拓扑通知、稳定显示器身份、按屏快照 API、设置开关 |
| 2 | `12-14-mm-window-adaptation` | 1 | 现有窗口随显示器变化自适应；单绘图面与翻页控件跟随放映屏；ULW 尺寸回写修复 |
| 3 | `12-14-mm-bar-cross-monitor` | 1 | 主栏跨屏拖动、换屏缩放、主屏变化/显示器移除迁移 |
| 4 | `12-14-mm-page-device-canvases` | 1 | 多设备画布模型、页级分组撤回、全设备清空；单屏行为不变 |
| 5 | `12-14-mm-per-monitor-surfaces` | 2、4 | 每屏画布窗口与 Draw3 目标、按屏输入与参数、PPT 只在放映屏、开关关闭单绘图面 |
| 6 | `12-14-mm-whiteboard-per-monitor` | 5 | 每屏白板、同步翻页、各屏独立平移、控件只在主屏 |
| 7 | `12-14-mm-cross-monitor-strokes` | 5、6 | 越界接触在另一屏绘制、抬笔拆段与分组撤回、跨屏橡皮/纠正拆分、多笔识别按最后一笔 |
| 8 | `12-14-mm-uink-multi-display` | 4、5、7 | UInk 按设备保存/恢复、身份匹配、私有分组字段、拓扑变换（运行中与读回） |
| 9 | `12-14-mm-per-monitor-freeze` | 5 | 每屏定格 |

子任务 3 与 4 互不依赖，但为控制并发与审查负担，按上表顺序串行执行。

## 2. 每个子任务的固定流程

1. `task.py start <子任务>`；按其 `implement.jsonl` 读规范与调查。
2. **开工核对**：按子任务 `design.md` 逐条对照当前代码（行号会漂移），发现设计与现状矛盾时，按既有裁定与规范选最保守等价方案并记入子任务 `design.md` 的“开工核对修订”节；确需用户裁定的记入父任务 `handoff.md` 的“待裁定”，继续做其余部分（用户 2026-12-14 中途说明）。
3. Claude 实现（主 Agent 直接改；必要时一次一个 Claude 实现子代理，见并发约束）。
4. 构建与最小相关测试（§4），修到全绿。
5. Claude 独立自审 diff（编码、CRLF、BOM、最小修改、spec 一致）。
6. **Codex 独立复审**：`gpt-6.2-sol` + high + `service_tier=default`，`--sandbox read-only`；简报与 diff 放 `%LOCALAPPDATA%\Temp\inkeys-codex\mm\<子任务>\`，写明“只报行为缺陷、已接受偏差清单、不要报测试覆盖类意见”。逐条读码核实后修复；有 P0/P1 修复时再复审一轮。
7. 存树快照（diff + 未跟踪文件清单）到同目录作回滚点；子任务 `prd.md` 验收逐项勾选（未能验证的写明“未验证”及原因）。
8. 不提交；进入下一个子任务。

## 3. 并发与协作约束

- 子代理（Claude 子代理与 Codex 进程合计）同时运行不超过 2 个。
- Codex 只做独立复审，不写代码；Astra 与 fast 不可用。
- Codex 无法起进程（构建/测试/git），构建与测试一律由主 Agent 运行；Codex 联网失败时按记忆 codex-delegation-experience 的代理做法重跑。
- 源文件改动一律 UTF-8 BOM + CRLF；Git Bash 下不用 `sed -i` 改源码（会去 CRLF）。

## 4. 构建与验证命令

- 构建：Visual Studio 安装目录下 ARM64 原生 `MSBuild.exe`，`InkeysRepo.sln /m /p:Configuration=Debug /p:Platform=ARM64`，超时 ≥ 10 分钟，后台运行并检查退出码与首个错误；`LNK1000`（`Inkeys.ilk` 过大）删 ilk 重链。
- 无窗口测试：`InkeysHeadlessTests.exe --no-window`（完整约 5 分钟以上，后台落盘）；子任务内只跑相关专项。
- 产品自检：`Inkeys.exe --draw3-*-test` 等（用 `& exe | Out-File`，参数全等匹配，见记忆 inkeys-selftest-launch-pitfall）；开窗自检只跑必要次数，跑前后用 `Get-Process LogonUI` 判断锁屏，锁屏期间结果作废。
- 外观验收：只抓目标窗口（`PrintWindow`），逐项看；两块显示器都要看到。
- 全量门禁（完整 `InkeysHeadlessTests` + 相关自检全集 + ARM64 Release 构建）只在全部子任务完成后跑一次。

## 5. 集成与收尾

1. 全部子任务完成后：全量门禁；双屏人工路径自测（能开窗时）：桌面两屏书写、鼠标跨屏、跨屏撤回、清空、白板两屏、PPT 副屏放映、主栏跨屏与 DPI 切换、插拔/改分辨率/改缩放、定格、重启后恢复与身份匹配、开关关闭。
2. Codex 最终整体复审一次（只报行为缺陷）。
3. 更新 spec：`uink-storage.md`（多设备、私有分组字段合同）、`draw3-integration.md`（多目标、页级分组历史）、`whiteboard.md`、`pen-width.md`、`rendering-and-ui.md`（窗口与主栏）、`input-and-ink.md`、`canvas-freeze-boundaries.md`、`settings-*`。
4. 提交：统一放最后，按“代码 / 任务记录”分批，提醒用户在场签名；不 push。
5. 向用户报告：完成项、未验证项（Win7、WARP、兆芯、ULW、x64、真实触摸副屏、不同刷新率组合、三屏以上），以及 `handoff.md` 中的待裁定项。

## 6. 回滚点

- 每个子任务结束时的树快照（§2.7）。
- 子任务 4 是第一处大规模改动 Draw3 数据模型的地方：它结束时单屏全部相关回归必须与基线一致，否则不进入 5。
