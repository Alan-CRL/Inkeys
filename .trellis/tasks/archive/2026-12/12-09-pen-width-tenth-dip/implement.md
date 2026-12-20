# 实施清单：笔宽 0.1 DIP

## 顺序

1. **策略层**（`Inkeys/Inkeys/Business/PenWidthPolicy.hpp`）
   - [ ] 新增 `WidthStepDip`、`QuantizeDip`、`QuantizeDipUp`。
   - [ ] `PresetDip`、`Resolve` 输出量化值。
2. **状态 setter**（`Inkeys/IdtState.cpp` `SetPenWidthSelectionImpl`）
   - [ ] 写入 `ExplicitDip` 前量化。
3. **量程**（`Bar.Layout.cppm` `GetBarThicknessSliderRange`）
   - [ ] 画笔下限 `QuantizeDipUp`。
4. **滑块**（`Bar.Interaction.cpp` `PublishThicknessSliderCandidate`）
   - [ ] 候选量化后 clamp。
5. **轮盘**
   - [ ] `StepFineDialDip` 步长 0.1（`Bar.I18nFormat.cppm`）。
   - [ ] `ResolveThicknessFineDialUnitTravel` 固定行程（新增常量 `BarThicknessFineDialTravelMultiplier=3.5`、`BarThicknessFineDialReferenceSpanDip=29`）。
   - [ ] 刻度循环改 tenths、长/中/短刻度、端点比较、可见上限 128（`Bar.DrawAttribute.cpp`）。
   - [ ] 物理阈值重新标定（`Bar.Interaction.cpp` 565–580 行常量）。
6. **显示**
   - [ ] `FormatWidthDipDecimal` / `FormatWidthDipDecimalText`。
   - [ ] Size 读数三处、滑块浮窗、宽度预留改用小数版本；预设按钮保持整数。
7. **测试更新**（只改受新规则影响的断言，不额外补覆盖）
   - [ ] `InkeysHeadlessTests/animation_tests.cpp` 的 `StepFineDialDip` 用例改为 0.1 步进。
   - [ ] `Bar.Interaction.cpp` 内 Bar 粗细自检（4480–4800 行附近：12.25、11.75、`FormatWidthDipNumber(3.1)` 等）按量化值更新；新增一条 Size 小数显示断言。
   - [ ] `IdtState.cpp` `RunPenWidthStateProductionTest` 与 headless `--pen-width-only` 中的小数期望（如 1.939393）改为量化值。
   - [ ] `Draw3.DrawingController.cpp` 中引用笔宽小数的自检按需更新。
8. **spec**：`.trellis/spec/native-desktop/pen-width.md` 第 3、5、6 节。

## 验证命令

- 构建：ARM64 原生 MSBuild，`InkeysRepo.sln -p:Configuration=Debug -p:Platform=ARM64 -m`（超时 ≥ 5 分钟）。
- `Build/ARM64/Debug/InkeysHeadlessTests.exe --pen-width-only`，最后全量 `--no-window` 一次。
- `Inkeys.exe` 无窗口的笔宽/Bar 自检（`--draw3-pen-width-test` 等现有入口）；开窗类自检不在用户用机时跑。
- 编码：改动的 .cpp/.cppm/.h/.hpp 保持 UTF-8 BOM + CRLF；`git diff --check`。

## 审查与回滚点

- 第 1–4 步完成后先跑 `--pen-width-only`，确认策略与 setter 无回归，再做轮盘。
- 轮盘手感常量（3.5、阈值）需用户实机确认，可单独调整。
- 每块可独立回退：策略量化 / setter / 轮盘 / 显示。
