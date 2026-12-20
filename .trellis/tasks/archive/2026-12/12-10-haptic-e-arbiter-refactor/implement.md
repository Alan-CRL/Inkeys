# E 执行计划（修订 r2）

阶段顺序 E0 → E1 → E2a → E2b → E3，串行。每阶段：实现 → 主 Agent 构建与测试 → 静态门禁（design §8）→ Codex（`gpt-6.2-sol`、High、`service_tier=default`、只读）独立审核 → 修复 → 复审至无阻塞 → 阶段提交（需用户授权）。

## E0 生产基线（行为零变化）

> 状态（12-11）：实现完成，未提交。可达性表经 Codex 三轮（reach r1–r3），阶段审核经六轮（stage r1–r6，`research/codex-e0-stage-review-r*.md`），处理记录在可达性表 §9.8–§9.13；r6 唯一意见（被忽略的构建输入）按 §9.13 裁定不采纳。84 场景冻结于 `InkeysHeadlessTests/data/haptic-trace/`，连跑 8 次一致；G0 v2（`scripts/g0_check.py`，清单 `g0_seams.json` 与 `.inl` 以 SHA-256 固定）PASS，14 个反例被拒绝；headless 与三项无窗口自检通过。推迟与降级见 §9.10–§9.12（P1–P3/S27/S7f/W3-a/S33 恢复在 E2a 前补录；S16/S38/N1/W7-a 在 E2b 前；W9-a 在 E3 前）。

- [x] 复核清单 §1、§3 行号。
- [x] **先交付** `research/e0-scenario-reachability.md`（design §10.1）→ Codex 审核通过后再继续。
- [x] `IHapticBackend`（定义在 `haptic_feedback` 模块内，含 `Initialize/Shutdown`）；`PenHapticFeedback` 实现；DC 类型替换。
- [x] 录制接缝：`Haptics::ITraceSink`、DC 标记、步进锁、可替换时钟、Pointer 详情替身、返回边界注入。
- [x] `--draw3-haptic-trace-test`：84 场景，基线冻结；差异逐行输出。
- [x] G0；构建、headless、相关无窗口自检；连跑 8 次一致。
- [x] Codex：G0 与基线覆盖是否完整、轨迹是否确定。

## E1 提取（行为零变化）

> 状态（12-11）：完成，未提交。仲裁器在 `Draw3.HapticArbiter.inl`（非 `.h`）；Codex e1 r1–r2 处理见 `research/e1-move-equivalence.md` 末节（r2 堆分配意见不采纳）。E1 快照 `%LOCALAPPDATA%\Temp\inkeys-codex\e1-snapshot\`，复原树 `...\e2a-work\e1-tree\`。

- [x] `Draw3.HapticArbiter.inl` + `IHapticEnvironment` 适配；DC 事件点改调仲裁器；删除 DC 的 `haptics_` 与局部触觉状态。
- [x] G1、G2（`research/e1-move-equivalence.md`）、G4、G7（`scripts/e1_gates.py`）；trace 自检与 E0 基线逐条相同。
- [x] Codex：等价性（守卫、短路、时点、顺序）。

## E2a 播放归属与服务时点

> 状态（12-11）：完成，未提交；Codex 阶段审核 r1–r4 通过（r4：approved），处理记录见 `research/e2a-transition-table.md` §7–§10。基线 89 场景（新增 W1c/W1d/W1e/W4a/W6e）。**遗留**：E2a 开工前应补录的 P1–P3、S27 原生变体（A-P）与 S7f、W3-a、S33 恢复（B-W，需开窗）尚未补录，待用户裁定（降级为代码审查或开窗补录）。

- [x] **先交付**转移表与等待契约（design §10.2）→ Codex 审核通过后再实现（table r1–r2，§6.8 r3 定稿）。
- [x] 状态机（无单独 `Decide()`：各事件方法按转移表分支）、三期限、Click 选择与门禁、`ServiceClicksAndLifecycle()` 接入全部等待 / 跳过路径、空闲等待期限。
- [x] 先新增 W1c/W1d/W1e/W6e（E1 上录制：W1c–e 轨迹与 E2a 期望不同，W6e 失败），再实现；W1–W6 场景期望更新，其余轨迹不变（G3）。
- [x] G1、G3、G5（`research/e2-callsite-mapping.md`）、G7（`scripts/e2a_gates.py`、`e2a_blocks.json`）、G8（服务点均在锁外，待 Codex 核对）。
- [x] Codex：状态机反例、白名单外零变化、等待语义与唤醒代际。

## E2b 悬停层屏蔽

> 状态（12-11 晚）：实现完成，**Codex 阶段审核 r13 通过**（r1–r13 记录在 `research/codex-e2b-stage-review-r*.md`，处理在 `research/e2b-hover-layer.md` §6–§18，§15 为跨线程时序契约），未提交。记录与前置裁定见 `research/e2b-hover-layer.md`（§0：A-P 降级为代码审查；B-W/B-H 前置 S16/S38/N1/W7-a 与真实 W8 推迟到开窗会话）。门禁 `python -I scripts/e2b_gates.py <repo> %LOCALAPPDATA%\Temp\inkeys-codex\e2b-work\e2a-tree` PASS（清单 4 块已定稿）。基线 107 个（W6e 更新，W7a–W7q、W8a 新增），连跑一致；调用点映射见 `research/e2-callsite-mapping.md` 的“E2b 增补”。

- [x] Router 共用 helper + `HitLayerReadOnly`（`Hover`/`RouteDown` 轨迹不变）；可信悬停样本通道（design §10.3）；悬停层状态与更新触发；`OnRouteResult`。
- [x] W7/W8 用例（W7a–W7q、W8a，Tier A 轨迹接缝；W8a 用 `RouteClaimedForTest` 只改触觉通知）→ 实现 → 通过；88 个 E2a 场景不变（G3，W6e 只改测试段数统计）；`INKEYS_HAPTIC_TRACE_HOVER_CANVAS=1` 对照只差 W7 命令。真实 provider 的 S16/S38 等 B-W/B-H 场景经用户裁定降级为实机清单（`research/realdevice-checklist.md`，记录见 `research/e2b-hover-layer.md` §19）。
- [x] 性能：接缝逐次记录 `hover hit` 行，W7a/W7e 证明静止样本与空唤醒 0 次、每段至多 1 次。
- [x] Codex：层判定一致性、来源可信度、开销（r13 通过）。

## E3 取消原因传播

> 状态（12-11 夜）：E3 不开窗部分完成，**Codex 阶段审核 r5 通过**，未提交。用户裁定 B（design §10.6：按取消粒度分类，窗口级批量清理只撤未激活，不实施令牌）；E3-A 单原子三态、W10 弱引用唤醒；G6 终表与处理记录见 `research/e3-teardown-tokens.md` §11（r1–r5）。基线 110 个（W9a、W9b、W10a 新增）。W9-a 真实切换链经用户裁定改为实机清单 A 组。

- [x] ~~随事件传递的原因令牌（design §10.4）~~ → 用户裁定 B（design §10.6）按取消粒度分类；`ClickSource` 单次原子提交的状态与激活时间；W10 Hard 撤销主动唤醒。
- [x] W9a/W9b/W10a 轨迹用例；状态机与 2000 轮并发交错、唤醒、`InvalidatePending`、路由器窗口级 / 源取消的 headless 用例；G6 终表（§11.1）。真实切换链 W9-a 待开窗。
- [x] Codex：设计前置审 r1–r2（令牌方案未通过 → 用户裁定 B），阶段审核 r1–r5 通过。

## 收尾

- [x] 完整门禁（12-12 晚）：构建、headless、六项无窗口自检、轨迹 117/117 均 PASS；开窗 `--page-control-hidden-test`、`--draw3-shape-focus-hidden-test`、`--draw3-hidden-test` PASS；`--draw3-whiteboard-window-test` 锁屏时两次 `sentinel remained occluded`（LogonUI 运行、DXGI 报遮挡，环境假失败），解锁后重跑 PASS。原清单：构建、headless、无窗口自检（`--ui3-input-worker-test`、`--bar-eraser-offscreen-test`、`--ui3-geometry-attribute-test`、`--ui3-shape-editor-test`、`--shape-editor-native-input-test`、`--draw3-haptic-trace-test`）、开窗自检（清空桌面后：`--draw3-whiteboard-window-test`、`--page-control-hidden-test`、`--draw3-shape-focus-hidden-test`、`--draw3-hidden-test`）。
- [x] Codex 最终全局复审（Sol High，`research/codex-final-review.md`：无阻塞、无重要）（全量 diff + 门禁结果）。
- [x] 规范 `pen-haptics.md` 更新：仲裁器所有权、优先级、期限、悬停层、原因令牌、trace 自检要求。
- [x] 用户 Surface 实机（四轮，12-12 第四轮基本通过；形状编辑拖动未在日志中出现）：问题 1、2；首笔与第二笔反馈；换工具；橡皮 / 荧光笔 / 笔尾；Pan / Selection / Laser；PPT 翻页与桌面主栏按钮；静止笔遇控件上屏 / 撤下；密集点击；接缝短震；开启“测试触控反馈”日志对照。

## 构建与运行

- 构建：`"C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\arm64\MSBuild.exe" InkeysRepo.sln -p:Configuration=Debug -p:Platform=ARM64 -m -nologo -v:minimal`（后台、≥10 分钟）。
- 自检参数为整条命令行精确匹配；开窗自检运行前清空桌面、结束后还原。

## 回退

- 逆序回退；单独回退 E2a/E2b 前须先回退 E3；E0 的 trace 自检保留作长期回归。
