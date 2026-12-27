# 设计：笔宽 0.1 DIP 量化与轮盘固定间距

## 1. 量化放在哪里

单一真值放在策略层 `Business/PenWidthPolicy.hpp`：

```cpp
inline constexpr double WidthStepDip = 0.1;
// 四舍五入到 0.1 DIP，结果至少 0.1；非法输入原样交给 IsValidDip 判定。
inline double QuantizeDip(double value) noexcept;
// 下限类边界向上取到 0.1（例如 1 画布像素 ÷ 系统缩放）。
inline double QuantizeDipUp(double value) noexcept;
```

- `PresetDip` 返回前量化（大屏分辨率换算的结果在这里取到 0.1；普通设备与激光本来就是整数，不受影响）。
- `Resolve` 对显式值也量化，`resolvedWidthDip` 永远是 0.1 网格上的值。这样旧数据、恢复的记忆、未经 setter 的路径也一致，`CanvasWidthPx` 只乘一次系统缩放。
- `SetPenWidthSelectionImpl`（`IdtState.cpp`）写入 `ExplicitDip` 前量化，保证选择身份本身是干净值；`IsValidSelection` 用量化后的值判断。
- 量化函数统一用 `std::round(v * 10.0) / 10.0`。预设和显式值用同一个表达式，严格 double 比较（`IsBarThicknessPresetSelected`）自然相等。

## 2. 量程

`GetBarThicknessSliderRange`（`Bar.Layout.cppm`）：

- 画笔基础下限 `BarThicknessSliderHardPenMinCanvasPx / scale` 改为 `QuantizeDipUp(...)`；荧光 16～100 不变。
- `include(...)` 纳入的当前值与预设都已是量化值，不再额外处理。

## 3. 滑块

`Bar.Interaction.cpp` 的 `PublishThicknessSliderCandidate`：先 `QuantizeDip(targetWidth)` 再 clamp 到量程。绝对位置与相对拖动两条路径都经过这里，提交时 `SetPenWidthIfRevision` 再量化一次（候选存成 float 会带来 1e-7 级误差，setter 量化后恢复为干净 double）。

## 4. 轮盘

### 4.1 步进

`StepFineDialDip`（`Bar.I18nFormat.cppm`）：步长从 1 改为 `WidthStepDip`。起点先量化，步数 = 按绝对值半步向上取整（保持现在的对称规则），结果量化后再 clamp。因为起点已在 0.1 网格上，所有候选、惯性落点、回弹目标都落在网格上。

### 4.2 固定间距

`ResolveThicknessFineDialUnitTravel` 改为与当前值无关：

```
每 1 DIP 行程 = 轨道行程 × BarThicknessPreviewTouchDragTravelScale(3) × BarThicknessFineDialTravelMultiplier(3.5) ÷ BarThicknessFineDialReferenceSpanDip(29)
```

- `29` 取画笔基础量程 1～30 DIP 的跨度作为固定参考，不再调用 `GetBarThicknessSliderRange`，因此不受工具、当前值、DPI 下限变化影响。
- `3.5` 是用户选定的“约 3～4 倍”，作为单独常量，便于实机微调。
- 绘制（`RenderLoop` 的 `dial.unitTravel`）和交互（`Bar.Interaction.cpp` 7065 行附近）都调用同一函数，改一处两边一致。

### 4.3 刻度绘制（`Bar.DrawAttribute.cpp` 约 2413–2640 行）

- 刻度循环从“整数 DIP”改为“整数个 0.1”（int tenths）：`firstTenth = ceil(min×10)`，`θ = (tenth/10 − visualValue) × angularStep`。
- 长刻度 + 标签：`tenth % 10 == 0`；中刻度：`tenth % 5 == 0`；量程端点仍按长刻度。端点比较改用 tenth 整数，避免浮点误差。
- 标签仍是整数文本（`GetThicknessFineDialLabelLayout(tick)` 传整数 DIP）。
- `BarThicknessFineDialVisibleTickLimit` 由 64 提高到 128（按固定间距估算可见窗口约 40～50 格，留余量），标签候选数组随之扩大但标签只在整数处产生。

### 4.4 物理参数

实现时核实：回弹、静止判定、橡皮筋、释放/最大速度常量全部以**屏幕 DIP** 定义，使用前都除以 `unitTravelScreen` 换算成值域，随新行程自动换算，无需改动（静止距离 0.15 屏幕 DIP 远小于 0.1 DIP 一格约 5 屏幕 DIP 的格距）。

## 5. 显示

`Bar.I18nFormat.cppm` 新增：

```cpp
// 一位小数，整数省去 .0；只做展示，不回写状态。
FormatWidthDipDecimal(double widthDip);
FormatWidthDipDecimalText(std::wstring_view format, double widthDip);
```

- “Size”读数：`Bar.State.cpp` 的 `ThicknessDisplayUpdate`、`Bar.DrawAttribute.cpp` 约 2873 行、`Bar.RenderLoop.cpp` 约 2465 行改用小数版本。
- 滑块浮窗数字（`Bar.DrawAttribute.cpp` 约 3219 行）改用小数版本；测量缓存键随文字变化。
- 粗细读数宽度预留（`Bar.RenderLoop.cpp` 约 8396 行）用小数版本测量最大值文字（例如 “100” 与 “99.9” 取较宽者），避免读数变宽时挤压布局。
- 预设按钮数字（1218、2812、2851 行）继续用整数版 `FormatWidthDipNumber`。
- 动画中的中间值同样按一位小数显示。

格式化实现：`std::round(v*10)` 得整数 tenths，`tenths % 10 == 0` 时输出整数，否则输出 `整数部分.小数位`；不使用本地化小数点（与现有数字显示保持一致，全部用 `.`）。

## 6. 兼容与风险

- 记忆文件里的旧小数值在 `Resolve` 时量化，无需迁移；保存时写入量化后的值。
- 量化可能让极少数显式值改变 ≤0.05 DIP，属于预期。
- 画笔下限向上取整保证不低于 1 画布像素。
- 回滚：策略层量化、setter 量化、轮盘、显示四块相互独立，可分别回退。

## 7. spec 更新

`pen-width.md` 第 3 节 Slider/FineDial/显示的合同句改为本设计；补充“所有粗细量化到 0.1 DIP”“轮盘每 1 DIP 行程固定”的合同与测试要求。
