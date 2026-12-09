# 后台识别任务 — 交接

写于 2026-12-09，规划阶段结束、尚未开工时。接手者先读本文件，再读同目录的 `prd.md`、`design.md`、`implement.md`。

## 1. 现在的状态

- 分支 `feature/recognition`，工作树 `D:\Project\Inkeys\Repo\Inkeys-draw`（是一个 git worktree，所有命令都在这个目录下运行）。
- 已提交（带签名，未 push）：
  - `2572d633` 识别器重写、多图形、形状纠正开关、诊断写日志文件、日志回放入口。
  - `f8959473` 三角形与四边形子类。
- 未提交，全是文档，没有代码改动：
  - 本任务目录 `.trellis/tasks/12-09-recognition-background-worker/`（全部）。
  - `.trellis/tasks/12-09-recognition-accuracy-intent/` 下的 `research/` 与 `implement.md` 末尾的两段研究记录。
  - 父任务 `.trellis/tasks/12-09-shape-recognition-completion/` 的 `prd.md`（任务表）与 `task.json`。
  - 这些文档随最后那一次提交一起提交。
- 本任务状态是 planning，没有执行 `task.py start`。Trellis 的当前任务指针已指向本任务。
- `Build/ARM64/Debug/` 下的 `Inkeys.exe` 与 `InkeysHeadlessTests.exe` 是用 `f8959473` 的代码构建的。
- 这份交接是写给**另一个会话里的接手者**的，假定对方没有本次对话的上下文。

## 2. 为什么有这个任务

分支上有一个严重回归：自由书写时识别占住绘制线程 230–773 ms（Debug），期间报点丢失，整笔变成直线或断成大折线。原因是重写识别器时把回找上限提到 20 笔，而闭合预检对手写过于宽松，每次抬笔都做满 4 次完整评估。证据在 16:04 的日志里（§6）。

用户的决定全部记在 `prd.md` 的 Decisions（D1–D12）。最要紧的几条：

- 识别整体移到后台线程；提交时复制笔画记录；动态分组，不限 4 次。
- 尺寸门槛按“大屏触摸 / 桌面绘制”模式分档，大屏约 15 cm。
- 直线识别与拉直现在不做，但本任务的结构将来不能被它推翻。
- “用原始笔迹再识别”（四边形 + 第五笔 → 五边形）按用户提出的做法并入本任务最后一步。

## 3. 接手后怎么开始

1. 读本文件全文，再读 `prd.md`、`design.md`、`implement.md`。`research/` 下的三份记录是设计依据，遇到细节再查。
2. 等用户在新会话里明确说开始。用户已经确认了全部方案（§3a），但“认可方案”与“批准开工”在这位用户这里是两回事。
3. 开始时执行 `python ./.trellis/scripts/task.py start`，然后按 `implement.md` 的顺序做。第 0 步是复核几处关键代码位置，不要跳过。
4. 每改一次识别规则，前后各回放三份日志并对照（§6、§7）。每一步允许出现的差异写在 `implement.md` 里；出现别的差异就停下来查原因，不要为了让对照通过去改基线。

## 3a. 用户已经确认的事（2026-12-09）

设计是一份完整、前后一致的文档，经过三轮 Codex 审阅并吸收了全部意见（§9）。`design.md` §11 的九项方案用户已全部确认：

- 一组笔画的上下文（设备模式、显示信息）取最新一笔的。
- 大屏档的最小短边不套用 480 DIP 的上限。
- 容差下限的夹限沿用 4–48 DIP。
- **授权运行不开窗的离屏自检**（原话：“授权不开窗离屏自检，其他都按默认”）。范围只限不创建可见窗口的那一类；会开窗的自检、启动产品窗口仍未授权。
- 中途不停下来让用户实测，全部做完后一次实测。
- 全部做完后一次提交。
- 三个阶段结束各请 Codex 复审一轮，后台运行，不为此等用户。
- 某个阶段走不通就停掉该阶段，做完其余的，如实报告。
- 贴边比例过滤标定不出“零误伤”的值就删掉这一项。

用户更早确认的需求与取舍在 `prd.md` 的 D1–D14。

设计依据的代码事实来自只读探索与 Codex 的阅读，没有逐行复核。行号以 `f8959473` 为准。

## 3b. 关于离屏自检

- 我没有运行过它，也没有查清具体的入口与参数。Codex 第二轮报告说仓库里有离屏的软件渲染路径，位置在 `Draw3.DrawingController.cpp` 的 `10572–10582`、`17843–18024`、`20220–20241` 一带；控制器里另有若干 `Run…ProductionProbe` / `Run…ProductionTest` 形式的探针。接手后先读这些位置，确认哪一个可以在不创建可见窗口的前提下运行、通过什么参数启动。
- 确认不了“不开窗”就不要运行，把这部分验证改列为用户实机确认，并在实施记录里写明。
- 启动自检时的已知陷阱：自检参数是全等匹配，用 `Start-Process` 传参时多一个尾随空格会被当成普通启动，把产品主窗口开出来。用 `& <exe> <参数> | Out-File <日志>` 的写法。
- 用户在用这台机器时不要成批重复运行任何可能抢前台的自检。

## 4. 协作约定（用户明确说过的）

- 与用户用简体中文交流。
- 未经当次明确授权不提交、不 push。本任务用户同意“全部做完后一次提交”，提交前仍要向用户确认（签名用 1Password，需要用户在场）。提交信息用英文、沿用仓库的 `feat(draw3): …` 风格，不加任何 AI 署名（不写 Co-Authored-By、Generated with 之类）；签名失败就停下报告，不关闭签名、不绕过。
- 用户的全局规则在 `C:\Users\alan-\.claude\CLAUDE.md`，项目规则在仓库根的 `AGENTS.md` 与 `.trellis/workflow.md`。
- 不启动产品窗口，不运行会开窗的自检；实机验证由用户做。不开窗的离屏自检已授权（§3a、§3b）。
- Claude 写实现，Codex 只做独立审阅。目前可用的是 `gpt-6.2-sol`，High，`service_tier=default`；Astra 与 Fast 不可用（以用户最近一次说明为准）。
- 子代理一次只用一个。
- 测试只覆盖行为合同，不为覆盖率补用例；全量无窗口测试放在最后跑一次。
- 诊断数据一律写日志文件的调试通道，不建控制台、不写标准输出。用户因此丢过一次实测数据。
- 规划阶段不改代码；用户认可方案不等于批准实现。

## 5. 构建、测试、回放

```
pwsh -NoProfile -File .trellis/.runtime/shape-recognition/build.ps1 -Targets "Inkeys;InkeysHeadlessTests" -Log build.log
Build/ARM64/Debug/InkeysHeadlessTests.exe --shape-recognition-only
Build/ARM64/Debug/InkeysHeadlessTests.exe --shape-recognition-replay <日志文件> <输出文件>
Build/ARM64/Debug/InkeysHeadlessTests.exe --no-window
```

- `build.ps1` 用本机 ARM64 原生 MSBuild 构建 `InkeysRepo.sln` 的 `Debug|ARM64`，日志末尾有 `EXIT=<退出码>`。脚本副本在 `research/tools/build.ps1`；`.trellis/.runtime/` 被 git 忽略，可能不存在，届时从副本恢复。
- 只改测试或识别器时可以只构建 `InkeysHeadlessTests`，但交给用户实测前必须连 `Inkeys` 一起构建。
- 当前基线：`--shape-recognition-only` 为 `assertions=284 failed=0`，日志落盘用例 `failures=0`。

## 6. 用户的实测日志

目录 `Build/ARM64/Debug/Inkeys/Logs/`（不入库）。三份都来自同一台平板：长边 280 mm，约 0.196 mm/DIP，缩放 200%，桌面绘制模式。

| 日志 | 内容 | 抬笔数 |
|---|---|---|
| `2026-12-09T14-56-36.log` | 矩形、圆、三角形、大量手绘五边形；开了 Cursor 通道 | 121 |
| `2026-12-09T16-00-53.log` | 鼠标类输入画的各种四边形、圆 | 45 |
| `2026-12-09T16-04-20.log` | 屏幕笔与手指的小矩形；16:05:34 起连续手写；开了 InputTrace 通道 | 78 |

在 `f8959473` 上回放得到的基线（改规则后对照用）：

| 日志 | 识别结果 | 识别耗时合计 / 单次最长 |
|---|---|---|
| 14-56-36 | 椭圆 2、四边形 3、矩形 7、正多边形 15、斜矩形 1、三角形 4、未纠正 89 | 1450 ms / 270 ms |
| 16-00-53 | 椭圆 2、四边形 8、矩形 2、正多边形 1、未纠正 32 | 607 ms / 90 ms |
| 16-04-20 | 椭圆 1、四边形 3、矩形 6、斜矩形 1、未纠正 67 | 11190 ms / 1022 ms |

耗时是 Debug 构建下回放测得的，只用于前后对比。16-04-20 的 11 秒几乎全部花在手写段上，是前置过滤要消掉的部分。

回放的局限：它按日志里每次抬笔“收集到的笔画”独立重建，不带之前的纠正结果，也不带被隔断的无关笔画；没有进入完整评估的抬笔沿用上一条已知的输入方式与标尺。它验证的是识别与分组，不验证落地。

16-04-20 里几个有代表性的抬笔：

- 第 14 次：小矩形被认成椭圆（矩形因太小被否决，椭圆量出来刚好够大）。统一尺寸后应为不纠正。
- 第 16 次：矩形质量 0.948，被认成直角梯形。恢复矩形优先后应为矩形。
- 第 12 次：小方块被认成菱形，原因同第 14 次。
- 第 49–78 次：手写，全部应当不纠正，且识别耗时应降到可以忽略。

## 7. 分析脚本

在 `research/tools/`（副本）与 `.trellis/.runtime/shape-recognition/`（原件）。都用 `python -I` 运行。

| 脚本 | 用途 |
|---|---|
| `analyze_run.py <日志> summary` / `models [抬笔号…]` | 每次抬笔的结果、耗时；各模型的指标 |
| `compare_runs.py <甲> <乙>` | 逐次抬笔对照两份数据集（原日志与回放输出、或两次回放），列出变化 |
| `render_strokes.py <日志> <png> 抬笔号…` | 把原始笔迹画成拼图，用来确认用户画的是什么 |
| `render_outline.py <日志> <回放输出> <png> 抬笔号…` | 笔迹与规整后的轮廓叠图。脚本里把像素乘 0.5 当作 DIP，只适用于 200% 缩放 |
| `input_trace_stats.py <日志> [起始时刻]` | 按笔统计 InputTrace：报点数、相邻报点最大间隔、处理延迟。用来确认丢点 |

原日志里带点列，喂给前两个脚本前可以先用 `grep` 去掉 `record=stroke_points` 与 `record=stroke_fit_points` 行以加快速度。

## 8. 关键代码位置

以 `f8959473` 为准，实施前复核。`DC` 指 `Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp`。

| 内容 | 位置 |
|---|---|
| 识别器 | `Inkeys/Inkeys/CV/ShapeRecognition.cppm`、`.cpp`（`EvaluateInkShapes`、`ResolveShapeRecognitionThresholds`、`Normalize`） |
| 回找、修正计划、数据集 | `Draw3.ShapeRecognition.cppm`、`.cpp`（`BuildShapeCorrectionPlan`、`SuffixLooksClosed`、`ResolveShapeRecognitionContext`、`BuildCorrectionStroke`、`FormatShapeRecognitionDatasetDiagnostics`） |
| 触发与同步识别 | `DC:32936` 的 `attemptPendingShapeRecognition`，每帧在 `DC:34512` 调用 |
| 落地 | `DC:30583` 的 `applyShapeCorrection`；只接受普通笔迹来源（`DC:30627`）；失败回滚会清空操作层（`DC:30732`） |
| 笔画提交 | `DC:6265` 的 `CommitRuntimeStoredStrokeCpu`；来源记录在 `DC:6381` 附近；`retireEndedContacts` 在同一帧稍后清空 `ActiveStroke` |
| 新一笔提交前固化条件组 | `DC:6098` 的 `SolidifyLatestConditionalGroup` |
| 历史对象 | `Draw3.InkHistory.cppm:224`（`UndoLastVisible`、`SetRenderOnlyWhenLatest`、`ClearLatestConditionalGroup`、`Revision`、`ContentStamp`） |
| 后台线程的模板 | `Draw3.PagedInkStore.cpp`（队列、`Run`、`Complete`、`Wake`、`Take`）；唤醒回调 `DC:29040`；完成项在 `processCanvasCommands` 里、`active.empty()` 时消费 |
| 设备模式 | 配置 `Drawing.PaintDevice`（0 大屏触摸，1 普通设备）；`Draw3.Host.cpp:3731` 转成 `SpeedEraser::DeviceMode`；`window_.SpeedEraserDeviceModeSnapshot()`；按笔画锁存于 `runtime->speedEraserDeviceMode` |
| 笔速橡皮的场景权重 | `Draw3.SpeedEraser.cpp:70`（长边 320 mm、1200 mm、下限 0.25）与 `:394` 起 |
| 物理尺寸 | `Inkeys/Inkeys/Display/Display.cpp`（EDID）；`CaptureShapeRecognitionScale` |
| 测试与回放 | `InkeysHeadlessTests/draw3_shape_recognition_tests.cpp`（`RunVariantTests`、`RunDraw3ShapeRecognitionReplay`、`CanvasFixture`） |

线程与提交路径的更多细节在 `../12-09-recognition-accuracy-intent/research/background-recognition.md`。

## 9. Codex 的三轮审阅

都是 gpt-6.2-sol，High，`service_tier=default`，只读，每轮约 15 分钟。原始报告在 `research/`。

| 轮次 | 审的是什么 | 结论 | 报告 |
|---|---|---|---|
| 1 | 最初的计划 | 修订后再开工；15 条经源码确认 | `codex-plan-review.md` |
| 2 | 改写后的完整设计 | 还不足以一次连续实施；再识别的单组改写可以复用现有撤回与重做，缺口在事务的提交与恢复、输入与提案的先后、唤醒与停机 | `codex-design-review.md` |
| 3 | 第二轮修订后的设计 | 多数已闭合；剩下 A–L 共 12 处“可以在设计里写死”；唯一需要用户决定的事在开工前 | `codex-design-review3.md` |

三轮的意见都已写进 `design.md`。第三轮的 A–L 写入之后没有再请它确认。

值得记住的几处，是我写错后被它纠正的：

- 我对用户说过再识别“现有的撤回机制不用改”。第一轮指出它牵涉撤回登记、热前像与存储；后来的只读核实表明可以用现有的基本操作拼出来，但要在候选画布与候选运行态上做成事务。
- “入库时还有别的画布接触”这个标志挡不住“后续接触已经取消并退休”的情形。改为在一笔的真实结束边界读取交互代次。
- 通用的“来源必须是可见的普通笔迹”校验会把再识别的提案挡掉。改为按提案类型分流。
- 只轮询“形状纠正”的布尔值，关了又开可能看不到。改为值与版本合成一个原子量。
- 用“每批 50 ms”限制日志写入并不能保证不阻塞，而改成非阻塞写入又会丢用户要的数据。改为数据集只在没有识别任务时写。

调用方式：

```
codex.exe exec -C <仓库> -m gpt-6.2-sol -c model_reasoning_effort=high -c service_tier=default --sandbox read-only -o <报告> - < <提示词>
```

直连出现 Reconnecting 时加环境变量 `HTTPS_PROXY=http://127.0.0.1:7890`、`HTTP_PROXY=http://127.0.0.1:7890`。

## 10. 改代码时容易踩的坑

- 源文件必须是 UTF-8 带 BOM、CRLF。Git Bash 的 `sed -i` 会把 CRLF 改成 LF，改源码用 Edit 工具或 `perl -pi`。
- 成段替换用 Python 脚本：按字节读入、把 `\n` 换成 `\r\n` 后匹配、断言恰好匹配一次再写回。脚本本身用 Write 工具落盘；Git Bash 的 heredoc 会吃掉反斜杠。
- Python 字符串里的 Windows 路径要用原始字符串。
- 任务目录下的 Markdown 是 LF、无 BOM；`.trellis/spec/` 下的是 CRLF、无 BOM。
- `near` 是 windows.h 的宏，不能当标识符。
- 输出日志片段时先截短；带点列的行很长。
- 识别线程里不要读 `InkCanvas` 与 `CanvasRuntimeHistory`。

## 11. 本任务之外、但相关的遗留

- 原稿持久化（`12-09-recognition-source-persistence`）未规划。保存时只导出可见项，纠正前的原稿不落盘。日志里见过纠正之后 `[UInkWrite] … reason=append_base_mismatch`，本任务第 8 步要看清它。
- 直线识别与拉直：用户有一份早期研究备忘录 `D:\Personal\Downloads\Inkeys3_Line_Recognition_Early_Research.md`。本任务只留接口（design §8）。
- 结果到达时下一笔已经落下则不纠正；用户接受。要覆盖这种情况得让落地不碰操作层。
- 一组里混有不同输入方式时目前按鼠标档处理；混有不同设备模式时怎么取尚未定，倾向按最新一笔。
- 未验证：Win7、兆芯、Release 构建、大屏实机。

## 12. 交给用户实机确认时要告诉他的

全部做完后，请用户开启“设置 → 软件调试”里的“图形识别诊断日志”与输入跟踪（InputTrace）两个通道（下次启动生效），然后：

- 连续手写一段，确认不再出现不能落笔、整笔变直线、中途丢点；把日志交回，用 `input_trace_stats.py` 核对处理延迟。
- 画各种图形，留意画完到纠正出现的时间、有没有漏纠正；手指与屏幕笔分别试。
- 把设置里的绘制设备切到“大屏触摸”，确认小图形不被纠正；有大屏的话核对 15 cm 量级的门槛手感。
- 一边一笔画五边形：前四笔先变成四边形，第五笔之后变成五边形；撤回两次、重做两次；关掉再打开文件后只剩五边形。
- 关闭“形状纠正”、退出程序前后不再有纠正出现。

日志在 `<程序所在目录>\Inkeys\Logs\`，本机是 `Build/ARM64/Debug/Inkeys/Logs/`。
