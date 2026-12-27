# 执行与验证顺序

接手先读 [design.md](design.md) 与 prd 末尾三节「用户裁定」。旧执行计划见 [research/superseded-implement-v1.md](research/superseded-implement-v1.md)，已作废。

源码按仓库约定保存为 UTF-8 BOM + CRLF。改动用 Edit；不要用 `sed -i`，也不要用 `git show > 文件`。

1. **撤回调度实验**（design §3）。从 HEAD 对照逐处删除实验代码，保留落笔自动收起、真实间隔与期限拆分、`WhiteboardPacing` 诊断，同步删除对应的无窗口用例。
   - 检查：构建通过，`git diff` 中只剩保留项。
2. **控件无条件准入，DComp 先交墨迹**（design §1）。
   - `PrepareWorkUnit` 让白板 Controls 批次直接准入。
   - `prepareLayerSubmit` 在 DComp 画布轮次里延后控件；`Present1` 之后准备控件并 `SubmitLayers()`。
   - 手动合成维持呈现前准备。
   - 仅上层轮次按控件期限执行。
3. **空唤醒核实**：按用户裁定移出本次范围（design §4），不加计数，不改代码；实现中若顺带发现原因，只记录、只报告。
4. **白板呈现方式**（design §2）。依次完成配置字段、启动选路与 `forceWhiteboardSequential` 接线、Sequential 失败回退 HWND flip、设置行与 Win7 警告、20 种语言文案及键头生成、规范更新。
5. **构建与验证。**
   - 用 ARM64 原生 MSBuild 构建 `InkeysRepo.sln` 的 `Debug|ARM64`，同一 PowerShell 会话规范化 Path 并设 `MSBUILDDISABLENODEREUSE=1`，超时至少 5 分钟。
   - 无窗口跑 `InkeysHeadlessTests.exe --no-window --composition-clock-only` 以及受影响的选路与设置专项。
   - 窗口类自检（`--draw3-whiteboard-window-test`、`--ui3-host-offscreen-test` 等）已获用户同意，可以直接跑（用户挂机）。
6. **用户实测。** `INKEYS_WHITEBOARD_PACING=1` 启动。
   - 「自动」下：绘制属性展开后落笔收起、绘制中主动展开、纯书写。
   - 「手动合成」（重启生效）下重复以上三项。
   - 对照 UI 间隔、画布提交间隔 P95/P99、首次墨迹提交延迟。观感以用户为准。

## 追加：M0 + M1（2026-12-17 晚）

1. M1：修改 `AddChangedBounds` 的块损伤计算（design §6），只改输出损伤口径，不改光栅、受理与重试路径。补一个无窗口用例：局部更新的输出损伤只包含块内损伤，移动、显隐、整块、重试时仍为整块；并验证局部更新后合成结果与整块合成逐像素一致（若已有手动合成像素对照自检可复用，优先复用）。
2. M0：在 `WhiteboardPacingDiagnostics` 与 `PresentManual` 中增加 design §6 列出的计数与计时，写进 `[WhiteboardPacing]` 汇总行，更新 `ui3-render-diagnostics.md`。
3. 规范：`draw3-integration.md` 分层合成一节与 `whiteboard.md` 手动链说明更新输出损伤口径。
4. 构建 `Debug|ARM64`，跑 `--composition-clock-only` 及受影响的无窗口专项、完整 `--no-window`，以及 `--draw3-layers-test`、`--draw3-whiteboard-window-test`（开窗自检可直接跑）。
5. 用户实测：手动合成下，鼠标在画布空白处、主栏附近、主栏上方各悬停移动约 10 秒，与「自动」对照。

## 追加：光标缩放与白板系统光标（2026-12-17）

1. 修复自绘箭头并在光标层对齐热点。先跑 ARM64 Debug 构建和 `--draw3-renderer-upload-test`。本机默认指针下，100%／125%／150%／200% 的系统位图分别为 32／32／48／64 px。普通与 Win7 guarded 着色器的 GPU 读回均为零像素差异。
2. 离屏检查通过后，移除白板鼠标自绘箭头，由白板窗口采用与桌面相同的系统光标判断。验证移动模式、触摸接管、专用工具和白板窗口实际光标策略。
