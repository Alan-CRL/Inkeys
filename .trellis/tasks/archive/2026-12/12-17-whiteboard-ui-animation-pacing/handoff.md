# 白板 UI 动画与画布调度：交接

更新于 2026-12-17 20:10。任务 `whiteboard-ui-animation-pacing` 处于 `in_progress`，分支 `refactoring/draw`，未 push。用户要求先提交，后续事项交给其他 agent。接手先读本页，再按需查阅 [prd.md](prd.md)（末尾各节「用户裁定」为用户原话）、[design.md](design.md)、[implement.md](implement.md) 和 `research/`。

## 一、已完成并经用户实测（已签名提交）

| 提交 | 内容 |
| --- | --- |
| `2e4272d31` | 白板控件到期即画：不再按画布预算顺延、不走 50 ms 保底。DComp 画布轮次先 `Present1` 交墨迹，再单独提交控件；需要整树重建时不拆分。手动合成在呈现前一起合成。撤回同线程调度实验，保留落笔自动收起、按真实间隔推进的动画、`WhiteboardPacing` 诊断。性能页新增「白板呈现方式」（自动 / DirectComposition / 手动合成，重启生效；手动合成即普通窗口 + Win7 同款 Sequential 链，Win8+ 失败回退 HWND flip）。 |
| `1ff588310` | 任务文档。 |
| `8131e3ef2` | 手动合成按块内局部损伤合成（M1），以及 `[WhiteboardPacing]` 的 `manual*` 量化字段（M0）。 |

实测数据：
- 书写中 UI 间隔 P95 中位数，DComp 29.0 ms，手动合成 19.5 ms（改前 40.7–67.3 ms）。
- 手动合成悬停（20:03 会话）：只有光标的提交，每次约 1.5–2.5 千像素，合成约 0.2 ms，`Present1` 约 0.3–0.6 ms。
- 用户确认卡顿问题已解决。

验证命令与注意事项见 implement.md；完整无窗口测试要用改名副本跑（见第三节）。

## 二、后续事项（交给其他 agent，均未开工）

按建议优先级排列。详细原因、代码位置与方案见 [research/cursor-issues.md](research/cursor-issues.md)。

1. **白板里鼠标应显示系统光标（用户已确认是问题，本轮故意保留以便观察）。**
   - 现状：白板绘制态下，`ResolveCursorPresentation`（`Draw3.PenCursor.cpp`）对不在控件上的指针一律返回 `Canvas`，白板窗口隐藏系统光标（`IdtMain.cpp` 的 `whiteboardCursor` 回调）。光标层以 `canvasMouseArrow = workspace == Whiteboard`（`Draw3.DrawingController.cpp` 中 `ResolvePrimaryDrawingCursorVisual` 的调用处）自绘鼠标箭头。
   - 来源：第 3 步 `47462b63c`，为父任务 D15「光标层盖住控件」而加。12-09 已改为指针在控件上时用系统光标，这条理由已不存在。
   - 建议：白板与桌面同一策略。复用 `ShouldHideSystemDrawingCursor`：不需要隐藏时返回 `SystemDefault`，并去掉 `canvasMouseArrow`。笔、数位板以及鼠标的其它样式保持自绘。同步 `draw3-cursors.md`、`whiteboard.md`，并在父任务 `12-02-midterm-step3-whiteboard-window` 的 D15 下补一条用户更新。动工前先向用户确认。
2. **自绘箭头比系统光标大（0.6 mm 对比 0.5 mm）。**
   - 原因：自绘箭头按显示缩放连续放大（本机 125%），系统光标按离散尺寸，`GetSystemMetricsForDpi(SM_CXCURSOR, 120) = 32`，即不放大。
   - 修好第 1 项后鼠标不再受影响，剩下屏幕笔和数位板选「鼠标」样式时的自绘箭头。建议按 `SM_CXCURSOR(dpi)/32` 整像素缩放；是否跟随 Windows「鼠标指针大小」由用户决定。会改动 `draw3-cursors.md` 中的箭头倍率与测试预期。
3. **UInk 追加失败 `append_base_mismatch`（与本任务无关，建议另开任务）。**
   - 18:29:33、18:32:31 各出现一次，分别紧跟连续翻页和形状纠正点击之后。页面因未确认被保留，应当未丢数据。原始日志在 `Build/ARM64/Debug/Inkeys/Logs/2026-12-17T18-27-00.log`、`2026-12-17T18-30-47.log`。
4. **纯书写时控件每秒 2–3 次空规划（用户裁定留待以后统一处理）。**
   - 次数与落笔次数接近。已排除的来源见 design.md §4。查找时建议在 `WhiteboardPacing` 中记录触发 `Prepare` 的原因。
5. **可选 M2：手动合成「仅上层」轮次里光标不等控件光栅。** 用户实测已满意，暂不需要；以后观察到手动合成下悬停在动画中的主栏附近仍卡时再考虑。

## 三、环境注意

- 另一个会话（`Inkeys-draw` 工作树，OpenCode 手掌橡皮任务）跑自己的测试前会按名字结束 `InkeysHeadlessTests`。完整 `--no-window` 用改名副本跑（如 `Build\ARM64\Debug\wbpacing-headless.exe`，跑完删除），开窗自检若退出码为 -1 就重跑。
- 白板开窗自检末段在锁屏时会报 `sentinel remained occluded`，属于已登记的遮挡情况，解锁后重跑即可。
- 构建：`pwsh -File "$env:TEMP\inkeys-codex\mm\build.ps1"`，前后各跑一次 `touch-stale.sh`。生成文件 `Inkeys/IdtI18nKeys.g.h` 以生成器输出为准（无 BOM），其它改动的源码一律 UTF-8 BOM + CRLF。
- 实测时设置 `INKEYS_WHITEBOARD_PACING=1`，日志在 `Build/ARM64/Debug/Inkeys/Logs`。

## 四、协作记录

- 实现：Codex `ccs-xxy-codex/gpt-6.2-sol` High（第一轮）、`ccs-xxy-codex-2/gpt-6.3-astra` High（M0/M1）。
- 独立复审：Codex `ccs-xxy-codex/gpt-6.2-sol` High。两轮各发现 1 个重要问题（整树重建时卡住；局部损伤全在客户区外时无法提交），均已修复并补用例。
- 被取代的方案（分线程生产、DComp 跨设备子树、旧同线程预算调度）见 `research/architecture-decoupling.md` 与 `research/superseded-*`，仅供参考。
