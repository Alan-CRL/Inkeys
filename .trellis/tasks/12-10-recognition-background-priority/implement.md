# 识别线程优先级与接触暂停 — 实施计划

前提：用户说开始后 `task.py start`。源文件保持 UTF-8 BOM + CRLF（含中文用 Edit）；诊断只走日志；不开窗自检；提交前向用户确认（签名需在场）。

1. [x] 识别线程：`SetPaused`、`CancelJob` 通知、轮询内暂停等待与暂停计时、任务带优先级并按需 `SetThreadPriority`、线程启动设 BELOW_NORMAL；结果与数据集带 `pause_us`。
2. [x] 检查点加密（design §4）：`ThrowIfCancelled`、`evaluate` 内三处、三个拟合函数逐边、贴边循环、直线判定 1–2 处。
3. [x] 配置与下发：`Drawing.RecognitionPriority`、Bridge/IdtState/Product/Host、`WindowController::SetRecognitionPriority / RecognitionPriority`。
4. [x] 绘制线程：每轮发布暂停、低档接触期间不发任务、任务填优先级、outcome 行带 `pause_us`。
4a. [x] 平移不作废（design §5a）：先核对热前像在视口变化后的匹配/回退；再把平移、惯性、视口变化改为不阻断的代次推进，图形焦点保持阻断；暂停条件加 `canvasPan.Active()`；补测试（平移后落地、平移中新笔延后落地、焦点仍作废）。
5. [x] 设置页下拉框与 20 种语言文案，`Scripts/i18n.ps1 sync`。
6. [x] 测试：线程协议暂停用例；回放解析器按需适配 `pause_us`。
7. [x] 验证：`InkeysRepo.sln` Debug|ARM64；`--shape-recognition-only`；三份用户日志回放与基线一致（`.trellis/.runtime/line-recognition/recog.ps1 -Tag`，对照 `compare_runs.py`）；设置界面相关测试；最后一次全量 `--no-window`。
8. [x] 规范：`draw3-integration.md` 识别合同补充档位、暂停与 `pause_us`；改写“平移推进交互代次并作废”与延后资格里“平移”一项。

回滚点：配置“标准”即现行行为；1–2、3–5 可分别回退。

## 实施记录（2026-12-10）

- 热前像核对（implement 4a 第一步）：规范 C2c 写明热前像按画布身份、`RenderItemId`、`rasterKey`、`afterState` 匹配，不含视口，平移不丢弃；缩放改变 `rasterKey` 时自动隔离、走冷重画。平移后落地不会贴回错位像素，无需改动。
- 与设计的偏离：`compute_us` / `elapsed_us` 保持墙钟时间（含暂停），另加 `pause_us`；纯计算 = compute − pause。避免把暂停计数穿进 `RecognizeJob`。
- 暂停条件用识别服务已有的 `navigationActive`（含 `canvasPan.Active()` 与其它导航），比只看平移更宽。
- 设置：按用户中途要求，新分组“形状识别”（`SettingsUI.Draw.ShapeRecognitionSection`，20 种语言）放在“交互和手势”页的“触摸”与“橡皮擦”之间，顺序直线拉直 → 形状纠正 → 后台识别优先级；两个开关从“效果”页移来，i18n 键位置不动。说明文字按用户要求只保留第一句；改 zh-CN 源文后 `i18n.ps1 sync` 会给其它语言加“[[Need translation: …]]”前缀，已逐一换成对应译文。
- `advanceCanvasInteraction` 第二个参数改名 `nonBlocking`（原 `strokeContact`），平移、惯性、视口变化传 `true`，图形焦点单独传阻断。
- 文案：按用户要求把“直线拉直”的说明改为“抬笔时根据绘制意图智能拉直直线。”（20 种语言；中文补了句号，与其它说明一致）；“形状纠正”说明不变。
- 验证：`InkeysRepo.sln` Debug|ARM64 构建通过；识别断言 329/329（新增暂停、暂停中取消、暂停中停止 3 条）；三份形状日志回放与基线一致；10:50 日志回放 161 次形状判定、129 次直线判定与改动前逐条一致；最终构建上全量 `--no-window` 通过（NOWINDOW_EXIT=0）。未实机：暂停对书写流畅度的实际效果、平移停下后落地、设置页外观。

### 实机（2026-12-10 13:48 白板、14:17 桌面两份日志，用户确认“基本通过”）

- 14:17（桌面，无平移）：46 个提案全部落地（直线 20、普通 16、多组再识别 6、延后 4），无作废、无重试。暂停时长与接触时长吻合（提案 2 暂停 2.24 s = 两次落笔 0.68 + 1.56 s）。开头几个椭圆计算 1.6–5.8 s 是多个大圆叠加、每次 11–13 个组合、3500–5600 点的 Debug 计算量（每个组合 180–290 ms，与改动前 12:40 日志同点数任务约 190 ms 相当），不是低优先级饿死。
- 13:48（白板，多次平移，视口版本 1→459）：105 个提案中 96 落地（86 个延后落地），整场 `new_interaction` 为 0，平移期间等待的提案停下后照常落地（例：提案 19 等待 0.55 s 后 `applied_deferred`）。提交前复查拦住的几次下一帧重试成功。
- 9 条直线以 `content_changed` 作废：多指连续快速书写时，来源笔画在轮到它之前被识别窗口（20 条）挤出（一批 15 s 内来了 24 笔且一直有接触，另一批 2.5 s 内 30 笔）。“标准”档同样要等全部抬起才落地，结果相同，属原有窗口上限，不是本任务引入；用户未要求处理。
