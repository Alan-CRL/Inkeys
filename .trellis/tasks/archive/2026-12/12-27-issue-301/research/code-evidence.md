# issue #301 代码证据

## 关键调用链

1. `Bar.Interaction.cpp` 进入底栏拖动后，`ApplyAbsolutePointer` 累计 `result.rawPathLength`。
2. `PublishDockUpdate` 用底栏和居中轴的弹性偏移更新 `maximumElasticTravelScreen`。
3. `ShouldAllowBarBottomDockClick` 同时检查原始路径和弹性位移。释放时再次调用该函数决定 `result.allowClick`。
4. 点击结果随后由交互调用方用于收起或继续拖动，因此该布尔值直接影响“短拖动收起”。

## 代码定位

- `Inkeys/Inkeys/UI/Bar/Bar.BottomDock.cppm:526-538`
- `Inkeys/Inkeys/UI/Bar/Bar.Interaction.cpp:10678-10756`
- `Inkeys/Inkeys/UI/Bar/Bar.Interaction.cpp:10946-10949`
- `Inkeys/Inkeys/UI/Bar/Bar.Interaction.cpp:11121-11123`
- `Inkeys/Inkeys/UI/Bar/Bar.Interaction.cpp:11207-11210`
- `Inkeys/Inkeys/UI/Bar/Bar.BottomDock.cppm:631-790`
- `Inkeys/Inkeys/UI/Bar/Bar.BottomDock.cppm:804-930`

## 当前证据边界

代码证据支持“视觉吸附位移参与点击过滤”，但尚未有设备日志或专门夹具证明具体哪种模式越过阈值。实现前应先补充可重复的逻辑测试或诊断样本，避免把居中轴、DPI 缩放或真实脱离误判为同一问题。

## Threshold counterexample

在常见 `zoom = 1` 下，底栏已处于 `BottomDocked` 且抓点稳定时，单次指针移动 4 screen px：

- `rawPathLengthScreen = 4`，满足点击路径上限 20。
- `BarBottomDockDragTracker::Update` 将 `elasticOffsetDip` 变为 4，`maximumElasticTravelScreen = 4`。
- `elasticClickSlopScreen = max(2, 3 * 1) = 3`，因此 `ShouldAllowBarBottomDockClick` 返回 false。

居中底栏同样累计 `BarBottomDockCenterDragTracker` 的横向弹性位移。其捕获阈值为 40 DIP，但点击过滤仍使用统一的 3×zoom 弹性容差，因此存在相同的结构性问题。该计算无需运行 GUI 即可确认判定矛盾。

## Confirmed conclusion

问题根因已经确认：点击过滤把“输入路径长度”与“吸附模型产生的弹性视觉位移”绑定在一起，且弹性容差 3 screen px 小于允许点击的 20 screen px 路径范围。短手势一旦产生超过 3 px 的底栏或居中吸附位移，即使没有越过 20 DIP 的真实脱离阈值，也会被标记为非点击。两条轴线共用该错误判定，因此普通底栏和居中底栏都在影响范围内。

## 修复边界建议

最小修复应保留 `rawPathLengthScreen <= 20`、`modeChanged == false`、取消和直接移动失败门禁，把弹性位移从点击资格的硬拒绝条件中移除，或改成不小于真实点击路径阈值且与真实脱离状态一致的保护。不能放宽已经发生 `modeChanged` 的脱离/捕获手势，也不能改变吸附动画本身。
