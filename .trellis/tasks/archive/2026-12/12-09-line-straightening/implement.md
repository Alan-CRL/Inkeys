# 直线拉直 — 实施计划

前提：`design.md` §9 已于 2026-12-10 确认；用户明确说“开始”后才 `task.py start`。实施期间遵守：Claude 写代码，Codex 只读审核；源文件保持 UTF-8 BOM + CRLF（改源码用 Edit，不用 sed）；诊断只走日志通道；不开窗自检除非用户授权；提交前向用户确认（签名需在场）。

接手先读：`prd.md` → `design.md`（§11、§12 优先于前文）→ `research/motion-data-lifecycle.md` → 后台识别任务的 `handoff.md`（构建、回放命令、日志基线）。

## 阶段 A：运动数据采集（无行为变化）

1. [ ] `Draw3.InkPrediction.cppm`：`ActiveStroke` 加 `motionCapture` / `inputCapture` 两个向量与截断标志；`Reset` 时清空保留容量。
2. [ ] `DC` 五个 Modeler Update 挂接点追加样本（落笔、普通 Move 增量、门禁/终点 `modelScratch`、断触续接（插值桥单独标记）、停笔收敛）；确认抬笔补帧（`StrokeGeometry.cpp:3296` 一带）不采集。
3. [ ] `DC` 每帧消费快照处、落笔、续接、抬起各追加输入样本。
4. [ ] `Draw3.ShapeRecognition.cppm`：`RecognitionMotionBlock` 升格式 2（两类样本、`qpcOrigin`、频率、视口已换算、真实起止点、截断/阶段统计）；`submitRecognitionRecord` 改为复制采集向量并加视口；仅直线开关开启时复制。
5. [ ] 日志 v7 的运动块分段输出；回放读取 v7 运动块，v5/v6 标记为只有几何。
6. [ ] 验证：构建 `InkeysRepo.sln` Debug|ARM64；`--shape-recognition-only` 通过；三份用户日志回放的形状结果与基线一致。采集完整性：先找现有无窗口输入注入夹具覆盖四种结束情形，找不到就列入实机日志核对。

回滚点：A 完成后可单独回退，不影响现有功能。

## 阶段 B：直线判定与接入

0. [ ] 调度权移到绘制线程（design §12.1、§13.1–13.4）：窗口、组、游标搬到绘制线程；识别线程改为按任务计算，每个任务都交回终态并唤醒；投递返回接收/拒收；每个任务恰好结算一次；改写版本在换入时推进；记录预算按窗口 + 在途任务计；数据集日志留在后台。现有形状纠正的回放基线必须不变。

1. [ ] 新模块 `Inkeys/Inkeys/CV/LineRecognition.cppm/.cpp`（加进 `Inkeys.vcxproj` 与 `InkeysHeadlessTests.vcxproj`）：输入/输出结构、尺度换算、§3.3 几何特征、§3.4 运动特征与 `I`、§3.5 端点、§3.6 流程、§3.7 参数表（集中在一处常量表，按三档；单位按 §12.6）。
2. [ ] `CV::ShapeType::Line`；`Draw3.ShapeRecognition` 构造 `PresetKind::Line` 替换图形；`ShapeGroupRecognition` 支持直线结果。
3. [ ] 开关：`Other.Config` 配置项、`IdtState` / `Draw3.Host` 下发、`WindowController` 合成快照（替换现有 `ShapeCorrectionSnapshot` 的用法）、设置页 ToggleRow、20 种语言文案并运行 i18n 脚本（需 pwsh）重新生成键。
4. [ ] 线程仲裁（图形优先 → 直线）；书写语境 W1/W2 从窗口取最近 8 笔；落地校验按提案种类检查开关位。
5. [ ] 诊断 `[LineRecognition]` 行；回放 `--line-features` 导出特征表。
6. [ ] 无窗口测试：合成笔迹各类各一组（design §8）；仲裁与开关组合。
7. [ ] 验证：Solution 构建；识别相关无窗口测试；三份用户日志回放形状结果不变。

回滚点：开关关闭即不生效；仲裁保证形状纠正不变。

## 阶段 C：延后落地与多组再识别（两者共用候选画布事务）

1. [ ] 资格日志（design §12.4、§13.7）：按带代次的接触键登记与结算；续接转移归属；画布命令、平移、焦点、加载、换页登记为失效事件。
2. [ ] 候选事务的公共部分（design §11.1–11.3、§12.2–12.3、§13.5–13.6）：逐项模拟回退、`Append` 后缀与两道下限校验、令牌取回退终点的 `beforeStates`、激光检查（场景内最近一次激光终结序号 + 待分号终结）、新递增序号、整页保存边界。
3. [ ] 延后落地（design §4.4）：撤回后来各笔 → 纠正或再识别 → 不带标记原样恢复；同时作用于形状纠正；窗口按 `originId` 重映射（§13.3），游标回到第一条被恢复的记录（§13.2）。
4. [ ] 多组再识别（design §5、§11.1）：后缀起点规则、段列表、锚点规则；保持现有单组情形的行为不变。
5. [ ] 无窗口测试：延后落地各例（design §8）；三条拉直线 + 第四笔 → 矩形，撤回 / 重做两次；登记已初始化 / 未初始化；前提不满足不修改。现有单组再识别用例保持通过。
6. [ ] 验证：Solution 构建；识别与历史相关无窗口测试；最后一次全量 `--no-window`。

回滚点：延后落地与多组再识别可分别回退（design §10）。

## 阶段 D：实机、采样与标定（需要用户）

1. [ ] 写样本单 `research/calibration-sheet.md`（design §7 的类别、每类数量、绘制顺序、每种设备一轮）。
2. [ ] 用户实机：开关、直线、端点、撤回/重做/保存重开、逐边多边形；同时按样本单采样（开诊断日志）。
3. [ ] 离线标定：回放导出特征表，统计与消融（脚本在 `.trellis/.runtime/line-recognition/`，不入库）；只改 §3.7 常量表与必要的规则；结果写 `research/calibration-round1.md`。
4. [ ] 回放全部样本与形状纠正的历史日志：形状结果不变；直线误拉直为 0。
5. [ ] 用户第二轮实机确认。
6. [ ] 规范更新（`.trellis/spec/native-desktop/draw3-integration.md` 的识别合同：运动块、直线、多组再识别），经用户授权后提交。

## 复审

A、B、C 结束时各一轮 Codex 只读审核：`codex exec -C <工作树> -m gpt-6.2-sol -c model_reasoning_effort=high -c service_tier=default --sandbox read-only`（Astra 与 fast 不可用）。在后台运行，处理意见后继续，不为此停下等用户；简报写明只报行为缺陷，不报测试覆盖类意见。Claude 先自审 diff，再交 Codex；Codex 结论要经代码或测试核实后再采纳，未采纳项写进实施记录。

## 实施记录（2026-12-10）

构建与验证脚本在 `.trellis/.runtime/line-recognition/`（不入库）：`build.ps1`（日志写到脚本目录）、`recog.ps1 -Tag <名>`（识别断言 + 三份用户日志回放）；对照用 `../shape-recognition/compare_runs.py baseline-replay-*.log <名>-replay-*.log`。基线（HEAD 2e80ea7a）：断言 302/302，三份回放 121/45/78 次抬笔。

### 阶段 A（已完成并验证）

- 开关：`Drawing.LineStraightening`（默认开）、Bridge/IdtState/Product/Host 下发；`WindowController::SetRecognitionSwitches` 一次原子发布两位 + 版本并唤醒，`RecognitionSwitchSnapshot()` 取代 `ShapeCorrectionSnapshot()`（位 0 形状、位 1 直线、其余版本）。设置页在“形状纠正”后加开关行；20 种语言文案已加，`Scripts/i18n.ps1 sync` 重新生成键。
- 采集：`ActiveStroke` 加 `motionCapture`（建模流）与 `inputCapture`（物理事件流），落笔时按“直线开关开且是普通笔/硬笔”打开、预留容量。挂接：落笔 Update、续接 Update（段号加一，输出标 ReconnectBridge）、`completeModelUp`、普通 Move/Up 的 Update、停笔推进（Settle）；物理事件在 `consumeLatestSnapshot` 去重之后记录，合成终态标 `synthetic`。抬笔补帧（Save/Restore 之间）不采集。
- 记录：`RecognitionMotionBlock` 格式 2（两类样本、`qpcOrigin`、频率、视口，坐标已加落笔视口）。数据集 `format_version=7`：`motion_meta`、`motion_modeled`、`motion_input`、`motion_points`（末尾那笔完整点列，画布 px）。
- 验证：断言 302/302；三份回放 changed 0。

### 阶段 B0（已完成并验证）

- `RecognitionScheduler`（绘制线程独占）：窗口、组、按 `originId` 的游标、单一在途任务、改写版本；`AcceptRecord` / `NextJob` / `Settle` / `ApplyLanding`（按原稿身份匹配，支持 `restored` 后来各笔）。记录总量超过 32 MB 时整组淘汰。
- `RecognizeJob`：纯函数，闭合图形优先、再识别的后缀起点规则沿用（仍只允许最近一个组，多组在阶段 C）。
- `ShapeRecognitionWorker`：只接任务，一次一个，每个任务交回终态（Proposal / NoProposal / Cancelled / Failed）并唤醒；`CancelJob` 按编号取消；线程故障时交回 Failed。数据集格式化与写日志留在识别线程。
- 绘制线程：`resetRecognition` 统一重置；取结果只认当前在途任务与当前改写版本；作废、失败、无提案都结算并立即发下一个任务；`Running()` 为假时清空窗口不再发任务。
- 测试：线程协议测试改写为调度器 + `RecognizeJob` 同步用例，加线程终态、拒收第二个任务、取消后仍交回终态、淘汰后游标前移。断言 303/303；三份回放 changed 0；停止汇合 14 ms。

### 阶段 B（进行中）

- `Inkeys.CV.LineRecognition`（新模块，已加进两个工程）：按 design §3、§11.7、§12.6 实现；`CV::ShapeType::Line`；`RecognizeJob` 在闭合图形没有胜出时对末尾那笔判定，构造 `PresetKind::Line` 替换图形，提案 `kind = Line`；落地校验按种类检查开关位。
- 与设计的偏离（初值调整，标定时再看）：
  - `k_mean` 由 0.45/0.5 改为 0.7（桌面·间接/屏幕笔）与 0.75（手指、大屏）：单侧弯曲的平均偏离约为峰值的 2/3，0.45 会把容差内的自然弯线也否决。
  - 端点抖动的“停住点”改为“抖动上限路程内最后一个静止样本（帧间位移 < 半个噪声死区）”，不再用“速度降到峰值 15%”：钟形速度末段本来就逐渐降下来，按速度比取到的点会早于真正停住的位置。起端对称。
  - 回放不另设 `--line-features` 开关：`--shape-recognition-replay` 对格式 7 的块输出 `[LineRecognitionReplay]` 与 `record=line` 行，标定脚本直接解析。
- 诊断：`record=line`（全部特征）与 `record=line_context`（判定上下文与书写语境用到的前几笔）。
- 测试：直线判定 18 条合成用例 + 端到端提案 + 数据集往返回放。

### Codex 代码审核第 1 轮（A+B，报告 `research/codex-code-review-ab.md`）

第一次简报写了“沙箱不能启动进程”，Codex 理解为连读文件也不行，没有审；改为明确允许只读 shell 命令后重跑。直连 chatgpt.com 超时，经 `HTTPS_PROXY=http://127.0.0.1:7890` 完成。8 项 P1 + 1 项 P2，逐条核对代码后全部属实并修正：停止在等待锁下同步、已接收任务交回取消；重置后等被取消的任务交回终态再发新任务（`recognitionDrainingJob`）；两条落地路径在补图块之后再复查一次；建模失败（普通移动与终点更新）标记采集截断；同位置的抬起在长间隔后到达时视为停住、抬笔速度为 0；端部小钩用修正后的端点；修正证据只在与折点同位置时放宽速度谷折角门槛；显著峰改为一遍滞回扫描；回放校验小整数字段。

### 阶段 C（已完成并验证）

- 提案改为按段描述参与笔画（`RecognitionProposalSegment`：普通笔画 / 被代表的组，可多组）；后缀起点放开到任何普通笔画或任何组的首条。
- `RecognitionScheduler::CollectFollowers`：末尾仍在窗口、窗口内容戳接到当前历史、其后都是普通笔画时给出后来各笔。
- 延后资格：`advanceCanvasInteraction(qpc, strokeContact)`，只有画布笔画接触传 `true`，其余推进记为 `recognitionBlockingInteraction`；提案之后有阻断即作废。没留下笔画的接触不阻断。通过后以当前交互代次作为落地的预期代次。
- 激光：`lastLaserTerminalSequence` 记录每次激光终结编号；事务在有待编号的激光终结或激光序号不早于改写区间起点时拒绝（会话里没有激光时序号为 0，不参与比较）。
- `applyRecognitionTransaction` 取代 `applyShapeReRecognition`：逐项回退（后来各笔 → 各段；组先撤代表项再撤显露的原稿；第一段是组时保留其原稿）、令牌取最后弹出项的前状态、参与笔画带条件标记重追加、追加 R、后来各笔原样恢复、全部重新登记取新序号、来源记录转移、补图块后复查、失败用原状态重建。落地后 `ApplyLanding` 带 `reappended` 与 `restored`，游标回到第一笔被恢复的笔，递归由调度器自然完成。没有后来各笔的普通提案仍走 `applyShapeCorrection`。
- 测试：多组分段提案、延后落地后游标回退、延后落地与多组再识别两种历史语义。断言 326/326；三份回放 changed 0。
- 未验证（需实机）：真实绘制线程上的事务落地、合成重建与整页保存、断触续接与多指同时抬起下的延后落地。

### Codex 代码审核第 2 轮（A–C，报告 `research/codex-code-review-c.md`）

4 项 P1 采纳并修正：延后落地要求提案全部来源仍在窗口（`CollectFollowers` 改收来源列表）；识别服务记录画布视口，视口变化记为阻断（覆盖同一帧开始又结束的触控板平移）；栅格提交失败时记一次阻断；端点抖动段不参与偏离与折角（与往复共用有效区间）。另自查修正：激光序号为 0（会话中没有激光）时不参与比较；通过延后资格后以当前交互代次作为落地预期，没留下笔画的接触不再使普通落地作废。

未采纳 1 项（P2，停钟恢复跨界积分）：每个建模样本都带生成时的 `modelTimeOffset`，“模型时间 + 偏移”就是真实相对时间，时间轴没有被压缩；超过 0.2 s 的间隔本来就跳过，短停顿按真实低速计入，物理上正确。

### 实机第 1 轮（2026-12-10 10:50 日志，构建为阶段 C、未含审核第 2 轮修正）

用户反馈三点，按日志核实与处理：

1. 物理抖动的直线没被拉直：主要被“端部小钩”（末端 6% 与主体夹角 ≥ 20°，横向偏移其实只有几 DIP）和过宽的“速度谷”（起止段本来就慢）判成折角；另有快速连续画的几条线互相被当成书写，速度尖刺把显著峰数抬高后被判成圆弧。处理：端部小钩只有横向偏移超过 max(2×抖动上限, 0.3×容差) 才否决；速度谷改用显著谷（两峰之间、不高于较低峰 60%）；书写语境只把短于最短可拉直长度的笔画当字迹；真实速度与 Modeler 速度先做 5 点中值滤波（不跨段），去掉输入时间戳抖动造成的单帧尖刺（实机见过 3 万 px/s）。
2. 多指同时画两个矩形只纠正了后一个：日志显示前一个的延后落地在提交前复查时失败（`superseded_before_commit`）后被作废。处理：复查改为返回具体拦截条件并写诊断；复查没过时保留提案、下一帧重试（最多 5 次）；替换图形改为复制，重试时仍可用（事务与普通落地两条路径）。
3. 快速、接近匀速的横线被拉直：直区原本不看速度剖面。处理：全局要求速度剖面不是“平”的（峰均比低于门槛且没有修正证据时否决，新原因 `speed_profile`），不看峰的个数（慢而仔细地画线常有多次子运动，#157 曾被误伤后已改）。仅靠峰均比分不开用户说的快速横线与正常直线（#108、#99 快而峰均比 1.9），待用户在对照图上指认后再定区分特征。

回放这份日志：129 次直线判定中 13 次结论变化，拉直数 42 → 52；识别断言 326/326。对照图 `research/realdevice-20261210-1050.png`（标注为原日志结论）。

另：全量 `--no-window` 有 1 项稳定失败 `[SettingDesign] actual Vietnamese Caption accents retain full glyph quads…`（第一帧 kind=0、U+1EE8 找不到字形四角）。推测是新增越南语文案改变了字体图集烘焙时机，暴露该测试无预热的脆弱性；尚未在基线上对照验证，未改测试。

### 实机第 2 轮（2026-12-10 11:16 日志）

用户确认：快速横线没有问题；分别画“矩形的一笔”和“无意义的线”，判定正确（日志里拉直 6、出锋否决 14）。延后落地重试生效：提案 7 第一次提交前被 `pending_input` 拦住，下一帧重试后落地。发现普通落地（`applyShapeCorrection`）内部复查失败仍会直接作废（一条直线提案 `superseded_before_commit`），已补：普通落地返回失败且复查不再成立时同样保留提案重试（最多 5 次）。

### Codex 代码审核第 3 轮（实机修正，报告 `research/codex-code-review-r.md`）与重试上限

4 项全部采纳：激光接触按阻断处理（落笔时当前工具是激光则 `strokeContact=false`），纠正不会排到激光之后；均值平滑与峰谷不跨续接分段，只保留前后两峰同段的谷；折角逐个候选判定（常规门槛，或附近有显著谷且修正证据不在此处时的较低门槛），不再只看最大角；普通落地只有确实被复查拦住（回调里记下）才保留重试，栅格写入失败等照常作废。

用户质疑“最多重试 5 次”：采纳并去掉上限。复查没过只说明准备期间来了新输入或命令，提案保持待落地，下一帧重新走正式校验（暂缓 / 延后 / 失效作废 / 落地）。复查能拦住的每种情况都会被正式校验先处理，不存在每帧都在复查处失败的状态，因此不会死循环；而次数上限在连续书写时反而会丢掉结果。

验证：识别断言 326/326；10:50 日志回放 13 处变化、拉直 42 → 52（与前一版一致）。

### 越南语界面测试稳定失败的处理

全量 `--no-window` 中 `[SettingDesign] actual Vietnamese Caption accents retain full glyph quads…` 稳定失败（第一帧 kind=0，U+1EE8 找不到字形四角）。对照实验：只把新增的越南语文案换成 ASCII 仍失败；把 20 个语言文件全部换回 HEAD 版本则全量通过（实验后逐个核对校验和已还原）。结论：新增的其它语言文案改变了字体图集已烘焙的字形，暴露该测试“在字形首次烘焙的那一帧比对 UV”的脆弱性。处理：测试在正式测量前为三种控件各渲染一帧预热（只改 `InkeysHeadlessTests/setting_design_tests.cpp`），之后全量 `--no-window` 通过。
