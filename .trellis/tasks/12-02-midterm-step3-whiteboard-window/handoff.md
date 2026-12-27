# 第3步交接（规划 → 实现）

日期：2026-12-02。本文件供新对话从零接手第3步实现。规划已完成并经三轮 Codex 只读审查（处置见 §8）；**所有规划文件尚未提交**（见 §7）。

## 1. 一句话现状

第3步（独立全屏白板、环境互斥与资源释放、只抬根置顶、分层合成、主栏多实例、缓存预算）已拆为六个子任务，S1–S6 的 `prd.md`／`design.md`／`implement.md`／`implement.jsonl`／`check.jsonl` 全部写完并通过 `task.py validate`。用户决定：**先全部规划到位，再开新对话按 S1 → S6 顺序实现**。还没有任何代码改动。

## 2. 接手时的阅读顺序

1. 本文件。
2. 父任务 `prd.md`：来源、现状要点、**用户决定 D1–D17**（权威，覆盖 11-30 需求文档中相冲突的条款，例如 D8 覆盖任务栏条款）、子任务地图、跨子任务验收。
3. 要开工的子任务的 `prd.md` → `design.md`（正文即定稿，不再有修订附录）→ `implement.md`（按阶段的检查清单与回滚点）。
4. 需要现状证据时再读 `research/`：
   - 父任务：`step3-window-topmost-taskbar-current-state.md`、`step3-draw3-host-slots-resources-current-state.md`、`step3-whiteboard-ui-bar-current-state.md`、Codex 审查原文 `codex-plan-review-round{1,2,3}-20261202.md`。
   - S3：`research/s3-presentation-layers-current-state.md`；S5：`research/s4-s5-whiteboard-window-controls-current-state.md`。
   - 11-30 需求原文：`11-16-inkeys3-midterm-refactor/research/Inkeys3-C3与中期第三步-画布输入窗口和呈现-背景与需求-2026-11-30.md`；11-13 背景文档同目录（只作背景）。
5. 调查基线均为 `refactoring/draw` `8bb70ad2`；行号只供定位，开工前按当时代码复核。

## 3. 子任务与依赖

| 序 | 目录 | 要点 | 依赖 |
| --- | --- | --- | --- |
| S1 | `12-02-step3-s1-root-topmost` | 只抬根（去逐窗 `HWND_TOP`、全局连续性复核、启动门槛 `0xD201`／`0xD102`）、根置顶失败边沿日志、调试页“记录窗口快照”（延时 5 s）、改 spec 与窗口测试；在现有窗口结构上生效 | 无 |
| S2 | `12-02-step3-s2-draw3-environment-host` | 环境状态搬出 `Run()`（同名引用别名）、内容／视图／目标结构与唯一视图绑定、**每目标呈现器与可回滚切换事务 T0–T5**、分后端上屏证据、输入 owner 职责（RTS 所有者线程、触控板 DM／Win11 方案迁移）、GPU 释放与计量、三环境卸载口径（PPT 单页冷读、桌面 `desktop-live` 暂存） | S1 之后 |
| S3 | `12-02-step3-s3-layered-composition` | Draw3 单线程 D2D 与 UI3 工厂来源、层模型与 DComp 子 visual（候选／已提交命中版本）、墨迹解析／背景 under pass 边界、手动合成与 `cleanCanvas`、光标层与光标呈现策略、**目标输入路由（“已路由”接触状态）**、形状编辑迁入并删除 SelectionOverlay、两条调度时间线、waitable 与 DWM 相位、休眠与红绿蓝框 | S2 |
| S4 | `12-02-step3-s4-whiteboard-window` | 白板窗口（样式、抓手光标、状态机）、白板链选路（Win8+ DComp／HWND flip 回退／Win7 SEQUENTIAL）、背景栈、平移不变图案、切换事务产品侧、设置 owner 三态、删除 Freeze（启动权重并入 `Draw3FirstFrameCommitted`） | S2、S3 |
| S5 | `12-02-step3-s5-whiteboard-controls` | 主栏三实例（桌面／白板／设置预览）、场景事实按环境、动作身份校验、白板控件层（D10 布局）与输入路由、删除白板位置选项 | S3、S4 |
| S6 | `12-02-step3-s6-cache-budget` | 实测后与用户讨论档位数值；“存储”页；两池合并预算、逐步回收与 LRU 收敛出口；边界只裁预取余量 | S1–S5 |

- S4 完成到 S5 完成之间白板里没有控件，这段时间只以自检验证，不交实机。
- S6 第 1 步实测后**必须停下与用户讨论数值**。

## 4. 开工前要做的事（新对话）

1. `git status` 确认规划文件状态（若用户已授权提交，则先确认提交是否完成）。
2. 读 S1 的三份文件；S1 无产品问题待决，可直接按 `implement.md` §0 跑基线。
3. 按 Trellis：`python ./.trellis/scripts/task.py start .trellis/tasks/12-02-step3-s1-root-topmost`（规划已审，开工即可；父任务不 start）。
4. 每个子任务开工前复核设计里引用的行号；发现设计与代码矛盾时**停下报告**，不自行改设计。

## 5. 工作约定（用户已定或记忆中的经验）

- **分工**：Claude 写代码、修复与自审；Codex `gpt-6.2-sol` High、`-c service_tier=default`（本阶段 fast 不可用）、`--sandbox read-only` 只读审查；子代理一次一个，不并行写代码；构建与跑测由 Claude 执行。调用方式：`codex.exe exec -C <repo> -m gpt-6.2-sol -c model_reasoning_effort=high -c service_tier=default --sandbox read-only -o <report> - < <brief>`（简报用 Write 写到 `%TEMP%\inkeys-codex\<任务>\`，不进仓库；直连失败时为该进程设 `HTTPS_PROXY=http://127.0.0.1:7890`）。简报写明“已接受偏差”可显著降噪；Codex 的 P0/P1 要读码或反证实验核实后再采纳。
- **构建**：`InkeysRepo.sln` `Debug|ARM64`，ARM64 原生 MSBuild，超时 ≥ 5 分钟；偶发 `LNK1000`／`LNK1104` 重跑即可（`Inkeys.ilk` 过大时删除）。
- **源文件**：改动的 `.cpp/.cppm/.h/.inl` 必须 UTF-8 BOM + CRLF；不要用 Git Bash `sed -i` 改源码（会转 LF），用 Edit 或 `perl -pi`；`perl -i` 处理多个文件时 `$.` 跨文件累计，按行号改时一次只处理一个文件。着色器只提交 `.hlsl`，不提交 `.cso`。
- **自检启动陷阱**：产品自检参数全等匹配，参数带尾空格会误启动产品 GUI；用 `& $exe <参数> | Out-File -Encoding utf8`，先 grep 确认参数存在。窗口类测试不要并发跑。
- **基线既有不稳定**：`window_tests` 的 `topmost restore raises the complete owner tree again`、`closing minimized whiteboard clears iconic anchor without restoring canvas` 依赖桌面前台竞争，基线即不稳定；S1／S4 会改写这些用例。
- **不改**：UInk 格式；未列出的行为一律保持；不顺手修无关问题（发现就记录）。
- **提交**：每个子任务各阶段经用户授权后提交（SSH 签名，失败则停下报告，不绕过签名）；不 push。提交信息不加 AI 署名。

## 6. 最终集成待验（实现期间持续追加到父任务清单）

Win7 Aero／Basic 实际选路与任务栏逐时点；Win7 RTS 换窗口；WM_POINTER 真实路径；Win+D、Alt+Tab、Explorer 重启、任务栏右键菜单；PPT 放映中进入与最小化白板；外窗插入（Win7 与现代系统）；Wine 启动；DComp 控件开关时的 Independent Flip（PresentMon）；D2D 在 Win7 PU 的 HARDWARE 与 WARP；抓手光标与精确触控板拖动；橡皮跨档与激光抽动实测；红外屏控件触摸路由；PPT 回翻冷读耗时；低内存表现。另有父任务（11-16）既有的 Win7／兆芯／WM_POINTER 待验清单。

## 7. 未完成事项与状态

- **规划文件均未提交**：`11-16-inkeys3-midterm-refactor/prd.md`、`task.json` 有改动；`12-02-midterm-step3-whiteboard-window/` 与六个 `12-02-step3-s*` 目录为新增未跟踪。是否提交由用户决定。
- 三轮 Codex 审查结论与处置：见 §8。
- 登记到第3步之后的事项（在 11-16 父任务 `prd.md`）：PPT 翻页无法打断 PPT 动画；荧光笔多指混合；形状与画笔颜色不同步；UInk 1.2（圈选改写早层形状并可撤回、PDF／图片阅读器）。

## 8. 三轮 Codex 审查与处置（2026-12-02）

原文：`research/codex-plan-review-round1-20261202.md`（16 项：4×P0、11×P1、1×P2）、`round2`（确认轮：6 项解决、10 项部分解决，另 3×P0）、`round3`（2×P0、8×P1、1×P2）。三轮的处置都已**并入各子任务正文**（不再有修订附录）。第三轮的处置：

| 第三轮问题 | 处置（位置） |
| --- | --- |
| P0 确认可能永远停在 T4（同身份重复 `S_OK` 重置计时） | 只有当前回执身份第一次取得某项新证据才算进展；`DwmFlush` 放在每轮有界尝试里；`Unconfirmed` 只在已有完整帧呈现证据时允许；Win7 `OCCLUDED` 视为本帧未呈现（S2 §2.3） |
| P0 T5 双线程无共同提交点 | T5 拆为 T5a 窗口准备（S4：设置改挂确认、隐藏旧组、全屏、按显式环境抬根，返回回执）与 T5b 最终提交（S2：开放新准入、退休旧呈现器、释放、卸载）；新增回滚 C（按 T0 快照恢复 owner／显隐／全屏）（S2 §2.2、S4 §3.1–3.2） |
| P1 回执缺实际输出身份、PPT 意图过期 | 回执身份加入事务 ID、实际显示的输出（主／辅助 ULW）与输出修订、视口修订；事务中 PPT 翻页／结束立即作用于目标场景并使回执作废（S2 §2.2–2.3） |
| P1 新旧输入生产者不能并存 | 单实例顺序：T2 先证实旧生产者停产、再在新窗口启动；`RetargetExternal` 不清命令队列；回滚反向（S2 §2.2、§2.4） |
| P1 控件认领与导航仲裁 | 认领时预留 Down＋终态票据，失败则拒收至终态；鼠标按下唯一来源（RTS 包或指针消息，`WM_MOUSE*` 只悬停）；DM／Win11 触控板入口共用已提交命中快照（S3 §5.1、S5 §3.1） |
| P1 waitable 选路违背 D17 | waitable 只用于 DComp 画布链；HWND flip 回退无 waitable、只做相位对齐；相位来源沿用现状（S3 §6.2、S4 §2.1） |
| P1 HWND flip 滚动缺正确底图 | HWND flip 回退不用滚动矩形，平移整帧；滚动断言只针对 DComp（S3 §3.3、S4 §2.1、§6、PRD AC4） |
| P1 手动提交失败时像素与命中分离 | ULW 凡有上层块变化的轮次用一个外接矩形一次提交（不走多步）；DComp `Commit` 失败后重建完整候选批次，连续失败退休该树；画布提交预留时间，AC 加上层最长推迟 ≤ 100 ms 与超慢块注入（S3 §2.3、§3.3、§6.3） |
| P1 Shell 与系统光标入口 | 无标题栏不承诺 `Alt+Space`，以白板“更多”菜单与任务栏（含 Shift＋右键窗口菜单）为入口；模式切换与捕获变化时窗口线程主动 `SetCursor`（S4 §1.1–1.2、PRD R1） |
| P1 S6 缩容反复淘汰补入 | 待回收页停止分配、只在借用结束的安全点回收；一步按槽计；计量分预算生效／待回收／已释放（S6 §2、PRD AC2） |
| P2 门禁早于依赖、诊断入口 | S2b 用存储测试替身，S2d 再跑真实存储；S3 生命周期用测试目标、真实白板最小化在 S4 验；S4a 保留旧全屏路径到 S4c；S1 原语签名带显式环境与事务 ID（S1 §1、S2/S3/S4 implement） |

**未再开第四轮**：第三轮起问题粒度已到实现层面，收益明显下降（与以往经验一致）。第三轮报告 §4 列为“可在实施中处理”的事项（系统菜单与光标资源细节、工作单元阈值实测、Win7 Shell／触控板／PresentMon 实机、S6 档位数值、遗留调查行号）留在实施中处理；每个子任务实施阶段仍按 `implement.md` 由 Codex 逐阶段审查。若新对话开工前希望再确认一次，可用 `research/codex-plan-review-round3-20261202.md` 作为上一轮基准跑一次确认轮。
