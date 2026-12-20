# 交接：E 触觉仲裁器重构（12-10）

接手先读本文件，再按顺序读：`prd.md` → `design.md`（r2 + §10 补充契约，§10 优先于前文冲突处）→ `implement.md` → `research/haptic-callsite-inventory.md` → `research/codex-plan-review-r1.md`、`r2.md`。

## 1. 当前状态

> **12-12 晚（收尾完成、归档）**：收尾三项完成（门禁见 `implement.md` 收尾段；Codex 终审无阻塞无重要 `research/codex-final-review.md`；规范 `pen-haptics.md` 补仲裁器架构）。`--draw3-whiteboard-window-test` 锁屏时遮挡假失败，解锁后重跑 PASS。父任务与 A–E 已归档。后续两项（DecodePointer、锁屏切换卡 T2）按用户裁定在形状纠正分支合入后再做。
>

> **12-12 晚（第四轮实机基本通过，日志 `2026-12-12T17-47-49.log`）**：A–E 全部代码已签名提交 `b79a4769`（未 push），任务记录随后单独提交。形状编辑拖动在该日志中未出现（未实测到）。待办：任务树归档（A–D、E、父任务）、后续登记（DecodePointer 路由缺口、锁屏后 PPT→白板切换卡 T2 的事务诊断）。
>

> **12-12 午后（追加裁定）**：已实现进入 FineDial 即震、激光笔 InkContinuous、形状编辑拖动书写波形（见 `research/realdevice-1212-weak-click.md` §7）；构建与自检通过，Sol r5/r6，**未提交**。下一步：用户按清单第 00 组 Q1–Q8 实机。
>

> **12-12 午（第三轮实机后）**：用户称震动与强度正常；按裁定已取消进入白板补发（整套删除，含 W11 场景）、主按钮与粗细滑块改为抬笔即震。构建、轨迹 117/117、headless、ui3-input-worker、e2b 门禁通过，Sol r3/r4 审查，**未提交**。下一步：用户按 `research/realdevice-checklist.md` 第 00 组（Q1–Q4）实机；通过后收尾（规范其余部分、全量门禁、Codex 终审、提交）。详见 `research/realdevice-1212-weak-click.md` §6。
>

> **12-12 上午（第二轮实机）**：日志 `2026-12-12T09-00-49.log`，用户反馈“基本都震、偶尔变弱”。只读调查见 `research/realdevice-1212-weak-click.md`（Astra 报告 `research/codex-weak-click-1212-astra.md`）。结论：Click 已是文档中“不需接触屏幕”的交互波形；与文档不符的是 Click 后总补 Stop（最短 +94 ms）。建议 S1 记录波形 Duration + S2 后端 Detach 仅在有连续波形时才 Stop。**用户已确认，S1+S2 已实施（只改 `Draw3.HapticFeedback.cpp`），构建/轨迹/headless 通过，Sol r1–r2 审查通过，未提交**；下一步用户第三轮实机，再定 S3（强弱）。记录见该文件 §5。
>

> **12-12 凌晨（第一轮实机后修正）**：用户第一轮 Surface 实机（日志 `2026-12-11T21-22-42.log`）反馈变差。核对结论与本轮修正见 `research/realdevice-1211-fixes.md`（Astra 诊断 `research/codex-realdevice-1211-review.md`，Sol 审查 `research/codex-fix-1211-r*.md`）。修正：进入白板补发点击（白板激活时、仅桌面 / PPT 进入）、切换期间保持归属、门禁关闭与准入封口后补登记悬停范围（候选方案，需可信 Canvas 命中才预设）。Codex Sol r1–r8，r8 按有界契约 APPROVE。轨迹 123/123，E2b 门禁重冻 PASS，**全部未提交**。**下一步**：用户按 `research/realdevice-checklist.md` 第 0 组实机；通过后再调按钮强弱（用户裁定先保证都震）。**后续登记**：C（锁屏后 PPT→白板切换中二次点击，事务卡 T2 83 秒、按钮无效窗口丢失，与触觉无关，需先补切换事务诊断）——本任务之后处理，与 DecodePointer 后续任务并列。
>

> **12-11 深夜（开窗测试）**：开窗回归自检通过（`--draw3-hidden-test`、`--draw3-shape-focus-hidden-test`、`--draw3-whiteboard-window-test`，最小化桌面后运行，结束已恢复）。用户裁定 B-W/B-H 触觉轨迹场景降级，改为 Surface 实机清单 `research/realdevice-checklist.md`。**剩余**：用户按清单实机 → 收尾（规范 `pen-haptics.md`、全量门禁、Codex 终审）→ 提交（需授权与签名在场）。之后按用户要求做后续任务“修复 DecodePointer 漏掉 Pointer 取消”（卡片 task_53e4a831）。
>

> **12-11 夜更新（优先于下方旧记录）**：E0、E1、E2a、E2b、E3（不开窗部分）均完成并获 Codex 批准，**全部未提交**。E3 按用户裁定 B 实施（design §10.6），记录见 `research/e3-teardown-tokens.md` §11。基线 110 个已冻结；E2b 门禁 PASS（E3 未改 DC）；headless、`--ui3-input-worker-test`、`--page-control-hidden-test`、`--draw3-layers-test` 通过。**剩余**：① 用户在场时开窗录制 B-W/B-H（S7f、W3-a、S33 恢复、S16、S38、N1、W7-a 白板部分），并覆盖真实 W8 与 W9-a（“进入白板”按下震动链路）；② 收尾：规范 `pen-haptics.md` 更新、全量门禁、Codex 终审、Surface 实机；③ 提交（需用户授权与签名在场）。后续登记：`DecodePointer` 两处原有路由缺口。E3 前快照在 `%LOCALAPPDATA%\Temp\inkeys-codex\e3-work\e2b-snapshot\`。
>

> **12-11 晚更新（优先于下方旧记录）**：用户裁定“先实现，开窗等我”。E2b 实现完成，**Codex r13 批准**，**未提交**；记录见 `research/e2b-hover-layer.md`（§0 前置裁定，§15 跨线程时序契约，§18 批准）。基线 107 个已冻结在 `InkeysHeadlessTests/data/haptic-trace/`；门禁 `scripts/e2b_gates.py` PASS；layers 与 headless 通过。E2a 快照（`arbiter-e2a.inl`、`dc-e2a.cpp`、`tests-e2a.inl`、`e2a-tree`）在 `%LOCALAPPDATA%\Temp\inkeys-codex\e2b-work\`。待用户在场：清空桌面后开窗录制 B-W/B-H（S7f、W3-a、S33 恢复、S16、S38、N1、W7-a 白板部分），并用真实 provider 覆盖 W8。之后进入 E3（其前置 W9-a 同为开窗场景）。
>

> **12-11 上午更新（优先于下方旧记录）**：E0、E1、E2a 实现均完成、**均未提交**（用户偏好全部阶段完成并实机后统一提交）。E2a 实现记录在 `research/e2a-transition-table.md` §7，调用点映射 `research/e2-callsite-mapping.md`，门禁 `python -I scripts/e2a_gates.py <repo> %LOCALAPPDATA%\Temp\inkeys-codex\e2a-work\e1-tree`。仓库基线 `InkeysHeadlessTests/data/haptic-trace/` 已是 E2a 的 88 个场景。E1/E2a 轨迹对照：`%LOCALAPPDATA%\Temp\inkeys-codex\e2a-work\e1-traces\`、`e2a-traces\`。E2a 已获 Codex 批准（r4）。下一步 E2b，开工前需用户裁定：A-P/B-W 补录（含 E2b 前置 S16/S38/N1/W7-a，多为开窗 B-W/B-H 夹具）。注意：上次会话中断时 `Draw3.HapticArbiter.inl` 曾被写成截断的半成品（已从 E1 快照恢复后重写），接手先 `file` 检查该文件是 BOM+CRLF 且完整。
>

> **12-11 更新**：任务已 `start`（in_progress）。**E0 已完成、未提交**（详见 `implement.md` E0 段落与可达性表 §9.8–§9.13）。E0 快照（diff + 未跟踪文件）在 `%LOCALAPPDATA%\Temp\inkeys-codex\e0-snapshot\`，E1 审核以它为基准做 diff-of-diff。下一步：用户授权后提交 E0（代码 `feat(draw3)` + 任务记录 `chore(task)`），再开始 E1。轨迹自检：`Build/ARM64/Debug/Inkeys.exe --draw3-haptic-trace-test`（约 5 分钟；`INKEYS_HAPTIC_TRACE_UPDATE=1` 重录、`INKEYS_HAPTIC_TRACE_ONLY=<ID>` 单跑、`INKEYS_HAPTIC_TRACE_DIR` 改目录）；G0：`python -I .trellis/tasks/12-10-haptic-e-arbiter-refactor/scripts/g0_check.py <repo>`（`--self-test` 反例；改接缝后 `--freeze` 并人工审阅后更新脚本内两个 SHA-256）。

- 任务 `12-10-haptic-e-arbiter-refactor`，父任务 `12-09-whiteboard-pager-pen-haptics`（其下 A–D 已实现）。状态 **planning**。
- 规划已完成并交用户终审；用户 12-10 回复“先写 handoff，压缩对话然后开始”——即压缩后开始实施。开工第一步：`python ./.trellis/scripts/task.py start .trellis/tasks/12-10-haptic-e-arbiter-refactor`，然后按 implement.md 从 **E0 的前置交付物**（可达性表）开始。
- 分支 `refactoring/draw`，HEAD `ed2c8292`。已提交（签名、未 push）：
  - `da0e783f` feat(ui3)：按钮笔震动“动作执行即震”A–D 全部代码、测试、规范。
  - `ed2c8292` chore(task)：A–D 任务记录。
- **未提交**（规划与调查产物，开工后随 E0 或单独 chore 提交）：
  - `.trellis/tasks/12-10-haptic-e-arbiter-refactor/`（整个目录）
  - `.trellis/tasks/12-09-whiteboard-pager-pen-haptics/research/realdevice-issues.md`、`research/codex-fixplan-review.md`
  - `.trellis/tasks/12-09-whiteboard-pager-pen-haptics/task.json`（新增子任务 E 的挂接）
- A–D 子任务（`12-10-haptic-a/b/c/d`）仍为 in_progress、未归档；等 E 完成并实机后一起收尾归档。

## 2. 要解决的问题（用户 Surface 超薄触控笔 2 实测）

1. 桌面主栏“进入白板”按钮按下不震。根因（已复核）：切换关闸 `sealPresentationContacts`（DC 27744-27782）无条件 Detach 截断已发出 Click；`WM_CANCELMODE`/隐藏经 `ObservePenHapticPointer`（`Bar.Haptics.Pointer.cpp:37-46`）以 `keepCompleted=false` 作废已激活凭据；环境泵期间触觉段被跳过致 Click 过期。
2. 白板中偶发一次极强、之后微弱或被打断。根因（已复核）：笔 `WM_POINTERENTER`（WC 3766）即排范围请求，触觉段（DC 33859-33887）的身份检查只看画布 `active`，控件认领的接触不在其中 → 以系统强度 `TickContinuous` 预设书写波形；白板控件与图形编辑浮条在同一画布窗口内未隔离；笔点按钮时由笔固件播放书写波形；Click 消费先 Detach（StopFeedback）截断它，再播 0.5 Click。

详见父任务 `research/realdevice-issues.md`。

## 3. 用户决策（必须遵守）

- 父任务 D1–D4：震动在按钮动作开始执行瞬间；禁用只看 UI3 按钮自身状态，业务结果不影响；能力封装在 UI3；PPT 长按连续翻页只首次震。
- U1 保留悬停预设，在控件上方屏蔽：悬停（in-air）阶段按所在层处理，按下时以真实路由复核，接缝才改判。
- U2 做完整仲裁器重构。
- U3 验收特别注意防回归，至少静态分析层面确保。
- U4 Codex 独立审核只用 `gpt-6.2-sol` + `-c model_reasoning_effort=high -c service_tier=default`（Astra 与 fast 均不可用）。

## 4. 方案要点（详见 design.md）

- 阶段：E0 生产基线（录制缝 + 真实 Run 下的轨迹基线）→ E1 提取（环境接口原位读取，轨迹逐条不变）→ E2a 播放归属与服务时点 → E2b 悬停层屏蔽 → E3 取消原因令牌。串行，每阶段单独提交与 Codex 审核。
- 前置交付物：E0 的 `research/e0-scenario-reachability.md`、E2a 的转移表与等待契约，均需 Codex 审过再实现。
- 防回归：生产路径轨迹基线；白名单 W1–W10 按“场景 + 命令位置 + 触发条件”放行；静态门禁 G0–G8。
- Codex r2 结论仍为“纸面不足以静态闭合”，剩余细节已写入 design §10，由上述前置交付物闭合。

## 5. 协作与工程约定（已验证）

- 分工：Claude（主 Agent + trellis-implement 子代理）写代码，Codex 只读审核；子代理不并行写同一文件；改 `Bar.Interaction.cpp` 等大文件时串行。
- 构建：Git Bash 下 `"/c/Program Files/Microsoft Visual Studio/18/Community/MSBuild/Current/Bin/arm64/MSBuild.exe" InkeysRepo.sln -p:Configuration=Debug -p:Platform=ARM64 -m -nologo -v:minimal`（用 `-p:` 不用 `/p:`；后台运行，约 6–10 分钟；LNK1000 删 `Build/ARM64/Debug/Inkeys.ilk` 重跑）。
- 测试：`Build/ARM64/Debug/InkeysHeadlessTests.exe --no-window`；无窗口自检 `Inkeys.exe --ui3-input-worker-test`、`--bar-eraser-offscreen-test`、`--ui3-geometry-attribute-test`（约 4 分钟）、`--ui3-shape-editor-test`（约 5 分钟）、`--shape-editor-native-input-test`。参数为整条命令行精确匹配，写错会启动产品主窗。
- 开窗自检：`--draw3-whiteboard-window-test`、`--page-control-hidden-test`、`--draw3-shape-focus-hidden-test`、`--draw3-hidden-test`。用户在用机时，需征得同意后先 `(New-Object -ComObject Shell.Application).MinimizeAll()` 清空桌面，跑完 `UndoMinimizeAll()`；否则白板窗口自检稳定报 `sentinel remained occluded`（假失败）。
- Codex 调用：简报用 Write 写到 `%LOCALAPPDATA%\Temp\inkeys-codex\haptics-review\`，`cat brief.md | codex.exe exec -C "D:\Project\Inkeys\Repo\Inkeys" -m gpt-6.2-sol -c model_reasoning_effort=high -c service_tier=default --sandbox read-only -o report.md -`；需 `HTTPS_PROXY/HTTP_PROXY=http://127.0.0.1:7890` 且 Bash 关沙箱；后台运行约 10–20 分钟。后续轮次给 diff-of-diff 与上一轮报告、裁定理由。
- 文件：改动的 `.cpp/.cppm/.h/.inl` 必须 UTF-8 BOM + CRLF；用 Edit 工具，禁止 `sed -i` 与 `git show > file`；改签名后全仓（含 `InkeysHeadlessTests`）搜索调用点。
- 提交：用户授权后才提交；代码与任务记录分两次（`feat/fix(...)` + `chore(task): ...`）；1Password SSH 签名需用户在场；提交信息不得含 AI 署名。`%G?` 显示 N 是本机未配置 allowedSigners，用 `git cat-file -p <commit> | grep gpgsig` 确认已签名。
- 诊断：`[PenHaptics]` 走日志 Haptics 通道（需设置→实验选项“测试触控反馈”并重启），不得新建控制台或写 stdout。

## 6. 已知风险与实机项

- 接缝短震；悬停预设在空中是否已震；首笔延迟；蓝牙下发时序——只能实机确认。
- E0 需要测试专用 Pointer 详情提供者与多处不可达分支钩子，工作量较大；可达性表先交 Codex 审。
- 最终实机清单见 prd.md 验收最后一条。
