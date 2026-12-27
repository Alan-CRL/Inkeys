# 实施计划

前提：用户批准规划摘要后才 `task.py start`。Claude 写代码；源文件保持 UTF-8 BOM + CRLF（用 Edit，不用 sed）；不开窗自检；提交等用户实机后统一确认。

## 步骤

1. [ ] 基线：在改动前跑识别断言与回放，保存为 `baseline`。
   - 构建 `InkeysRepo.sln` Debug|ARM64，目标 `InkeysHeadlessTests`。
   - 跑 `InkeysHeadlessTests --shape-recognition-only`。
   - 对 12-10 以来含 `record=line ` 的全部日志跑 `--shape-recognition-replay`。
2. [ ] `LineRecognition.cpp`：`TierParameters` 加 `bowLimit` 并在 `kTiers` 三档填值；圆弧段加单侧弯曲上限否决，附中文注释（design §1）。
3. [ ] 测试 `InkeysHeadlessTests/draw3_shape_recognition_tests.cpp`，在浅弧用例附近新增两条：
   - 约 8% 单侧弯曲 + 钟形速度 → `Arc`；
   - 约 8% 单侧弯曲 + 末段修正形态 → `Arc`。
   - 原 4.5% 用例与停留浅弧用例保持通过。
4. [ ] 验证：
   - 构建；
   - 识别断言全部通过；
   - 回放对照 `baseline`：只允许“单侧弯曲且偏离/弦超过上限”的已拉直笔画变成 `reason=arc`，逐条列出，并核对 prd 验收条目中的 pen_up；
   - `git diff --check`，以及改动文件的 BOM/CRLF 检查。
5. [ ] 更新规范 `.trellis/spec/native-desktop/draw3-integration.md`（design §5）。
6. [ ] 实机交给用户：慢速、正常速度画弧不拉直；直线照常拉直。之后按用户授权提交、归档。

## 回放与脚本

- 构建脚本沿用 `.trellis/.runtime/arrow/build.ps1`（ARM64 原生 MSBuild）。
- 回放脚本新建在 `.trellis/.runtime/arc/`（不入库），输出 `<Tag>-replay-<日志名>.log`。
- 对照用 Python 比较两次回放里每个 `logged_pen_up_id` 的 `accepted/reason`。

## 风险

- 标签未知的旧日志笔画可能翻转。按试算有两笔：10-50 pu161（0.062，笔）、22-33 pu73（0.051，笔）。回放后列给用户，必要时实机复核。
- 大屏档没有样本，0.065 是保守值。

## 实施记录（2026-12-11）

- 代码：`LineRecognition.cpp` 中，`TierParameters` 新增 `bowLimit`（0.05 / 0.065 / 0.065）；圆弧段在可豁免的圆弧否决之前加单侧弯曲上限。实现时补了峰值位置窗口 0.3–0.7，见 design §1。原因是现有用例“4.5° 偏向、75% 处修正、偏离 5.9%”的峰在 0.75，按 12-09 的裁定应当拉直。
- 测试：新增两条断言，即 8% 单侧弯曲、弦长 200（偏离 16 在容差 17.7 内）分别以钟形速度和两段运动画出，都按 `Arc` 否决。
- 构建 `InkeysHeadlessTests` Debug|ARM64 通过，只有既有警告。识别断言 432/432，基线为 430/430。
- 回放 20 份日志（`.trellis/.runtime/arc/recog.ps1`，对照脚本 `compare.py`）：去掉会话号与耗时后，非直线输出完全一致。单笔直线判定 1652 次，结论变化 27 次：
  - 20 次由拉直改为 `arc`。其中 17 次是已知弧线：15:56 pu2–5；17:18 pu137、138、142、143、145、147、148；13:01 pu79/81/82；15:09 pu33/80；15:22 pu6。另 3 次标签未知：10-50 pu16（0.053）、10-50 pu161（0.062）、22-33 pu73（0.051）。
  - 7 次只是否决原因由 `deviation` 改为 `arc`。
  - 12-10 12:40 的触摸直线（0.058–0.061）不受影响。
- 规范已更新：`.trellis/spec/native-desktop/draw3-integration.md` 直线拉直条目的“圆弧”一项。
- Codex 独立复审（gpt-6.2-sol，high，default，只读；报告 `%LOCALAPPDATA%\Temp\inkeys-codex\arc-review\report.md`）：无 P0/P1，P2 两项均已处理。
  - prd R1 没写峰位窗口：已补 0.3–0.7 及取舍。
  - 第二条新断言没锁定修正证据：已补 `features.correction > 0` 断言。
  - 复审后识别断言 433/433。
  - 疑点留给实机：10-50 pu161 是否本是直线；大屏没有样本。

## 第二版（18:49 实机后，2026-12-11）

- 已提交第一版 `ff4fc419`（签名，未推送）。
- 用户裁定：
  - 上限各档统一为 0.07；
  - 单笔判定的旧圆弧规则直区放宽到 0.045；
  - 两条圆弧规则只对单侧、单峰的笔画生效（多段弯曲、两侧波动不受限）。
- 代码：
  - `LineRecognition.cpp` 新增常量 `kBowFreeRatio`、`kBowLimit`、`kBowHumpHysteresis`，删除 `TierParameters::bowLimit`；
  - 圆弧段计算 `bowHumps`，两条规则改为基于 `arcLike`；
  - `LineRecognition.cppm` 的特征结构新增 `bowHumps`；
  - `Draw3.ShapeRecognition.cpp` 数据集日志新增 `bow_humps`。
- 测试：
  - 新增“单侧双峰、偏离/弦 > 0.07、钟形速度仍拉直”；
  - 原“4.5% 平台速度浅弧按描弧否决”改为 5.5%。
  - 识别断言 434/434。
- 回放 21 份日志，对照第一版：
  - 非直线输出一致；
  - 已知弧线全部仍否决；
  - 新增拉直 9 笔，偏离/弦全部 ≤ 0.062：10-50 pu16、156、158、161，12-40 pu166、183，22-33 pu73，15-09 pu34、43，17-18 pu130；
  - 其余只是否决原因变化（arc 改为 speed_profile 或 deviation）。
  - 18:49 日志：pu5、12、17 改为拉直；pu10 改由速度剖面否决；pu1、9（单峰，0.076）仍按圆弧否决。
- `Inkeys.exe` 已重新构建。
- Codex 第 2 轮复审（报告 `report2.md`）：P1 两项、P2 两项，全部处理，见 design §7。
  - 识别断言 436/436。
  - 回放 21 份日志，对照第一版：非直线输出一致；已知弧线中只有 15:22 pu6 改为拉直，其余变化同上一条。
  - 18:49 日志结论不变：pu5、12、17 拉直，pu10 由速度剖面否决，pu1、9 按圆弧否决。
- Codex 第 3 轮复审（报告 `report3.md`）：P1 一项（平滑混入区间外样本）、P2 一项（方向初始化漏计），都已修正，见 design §8。
  - 修正后，换向计数单独去掉首尾 15%，避免起笔外翻的弧线被放行。
  - 识别断言 436/436；回放与只看峰数的那一轮完全一致。
  - `Inkeys.exe` 已重新构建。
- Codex 第 4 轮复审（报告 `report4.md`）：第 3 轮的两项已解决，新提 P2 一项，未采纳。
  - Codex 的担心：一笔前约 12% 是直段，随后以约 19° 接入一段弧（偏离/弦约 7.7%）。去掉首尾 15% 后，换向会被抹掉，整笔按圆弧否决。
  - 不采纳的理由：这种笔画本身就不是直线，不拉直正确，不属于“非圆弧却被挡住”。区分“端部直段接入”与“起笔卷曲”需要另加端部直段的判据，现有数据里没有这类样本，留作已知限制。
- 待实机：慢速、正常速度画弧不拉直；慢速仔细画直线（含略弯、有波动的）拉直。

## 实机结论（2026-12-11）

用户实机测试第二版：“基本满意”。第二版签名提交后归档。
