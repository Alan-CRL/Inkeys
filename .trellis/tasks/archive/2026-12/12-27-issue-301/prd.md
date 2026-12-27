# 调查 issue #301

## Goal
修复底栏/居中底栏模式中短距离手势被吸附动画误判为拖动，确保主栏可以正常收起。

## Background
GitHub issue #301 反馈：主栏进入底栏或居中底栏模式后，拖动窗口小于一定 DIP 应被视为点击并收起。但果冻效果的吸附会使该判定失效，最终仍按拖动位置处理。

## Confirmed facts

- issue #301 标题为“底栏模式中点击抖动抑制不生效，导致收起不方便”，标签为 BUG、紧急优先级。
- `Inkeys/Inkeys/UI/Bar/Bar.BottomDock.cppm:526-538` 的 `ShouldAllowBarBottomDockClick` 只有在原始路径 `rawPathLengthScreen <= 20.0` 且最大弹性位移不超过 `max(2.0, 3.0 * zoom)` 时才允许点击。
- `Inkeys/Inkeys/UI/Bar/Bar.Interaction.cpp:10678-10756` 在拖动过程中以 `elasticOffsetDip` 和居中轴的 `elasticOffsetDip` 累计 `maximumElasticTravelScreen`。
- `Bar.Interaction.cpp:10946-10949`、`:11121-11123` 在输入过程中以该判定决定是否启动真实拖动状态，`:11207-11210` 在释放时再次决定 `allowClick`。
- `BarBottomDockDragTracker` 和 `BarBottomDockCenterDragTracker` 会在吸附、脱离和恢复阶段产生弹性偏移，代码路径位于 `Bar.BottomDock.cppm:804-930` 与 `:631-790`。
- 在 `zoom = 1`、单次移动 4 screen px 的可复现计算中，原始路径满足 20 px 点击上限，但弹性位移超过 3 px 容差，函数必然返回 false。
- 居中底栏也累计横向弹性位移，且其 40 DIP 捕获阈值与统一 3×zoom 点击容差形成同样的结构性矛盾。
- 当前仓库没有发现直接覆盖 `ShouldAllowBarBottomDockClick` 的 headless 单元测试。现有底栏输入回归主要在 `Bar.MultiTarget.Test.cpp`，覆盖拖动会话、发布和释放状态。
- 现有规范要求主按钮只有实际越过既有拖动阈值后才触发 Dragging，底栏弹性或居中脱离的视觉变化不能直接替代真实脱离判断，见 `.trellis/spec/native-desktop/mouse-hook-and-autocollapse.md` 的 Contracts 与 Validation。

## Confirmed root cause

点击过滤把输入路径长度与吸附模型产生的弹性视觉位移绑定在一起。允许点击的原始路径范围是 20 screen px，但弹性容差只有 3×zoom screen px。短手势一旦产生超过该弹性容差的吸附位移，即使没有越过真实脱离阈值，也会被标记为非点击。普通底栏和居中底栏共用该错误判定。

## Acceptance criteria

1. 普通底栏和居中底栏的短手势不因吸附视觉位移而失去点击资格。
2. 原始路径超过 20 screen px、模式已变化、手势取消或直接移动失败时仍拒绝点击。
3. 纯逻辑测试覆盖 4 px、20 px、失败、取消和模式变化边界。
4. 主工程 `InkeysRepo.sln` 的 `Debug | ARM64` 构建通过。

## Out of scope

- 不改变自动收起配置、全局鼠标 Hook 或其他非底栏点击行为。
- 不重构底栏布局、弹簧模型、窗口呈现协议。

## Implementation result

已采用推荐方案，移除弹性视觉位移对点击资格的硬门禁，保留原始路径和真实状态门禁。
