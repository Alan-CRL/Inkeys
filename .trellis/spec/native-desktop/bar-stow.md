# 底栏收纳（2026-12-22，任务 12-22-bar-bottom-stow）

## 1. Scope / Trigger

修改主栏停靠 Y、收纳凸起、主栏外形轮廓、步骤提示条定位，或桌面与白板主栏的命中优先级时适用。

## 2. Signatures

- 纯函数在 `Bar.BottomDock.cppm`：`IsBarStowAvailable`、`ResolveBarStowTabTarget`、`ResolveBarStowUnit`、`ResolveBarStowEdgeScreenY`、`ResolveBarStowOffsetPx`、`ResolveBarStowTabGeometry`。
- 外形：`UiShapeClass::topTab`（`UiTopTab`，`UI3.Primitive.cppm`），高度接近 0 时图元走原圆角矩形路径。
- 控件：`BarStowTab`（`Bar.StowTab.cpp`），`BarUISetClass::{ToggleStow, PresentedStowHit}`，目标状态 `BarContentState::stowed`。
- 推进：`AdvanceBarStow`、`BarStowTabReserveDip`（`Bar.RenderLoop.cpp`），桌面与白板共用。

## 3. Contracts

- **停靠基线与收纳位移分开**：`displayCenterY` 只表示停靠中心，`stowOffsetPx` 只叠加到主按钮 Y。任何用主按钮 Y 或 `presented.mainCenterScreenY` 反推停靠中心的代码都必须扣除（已呈现值用 `presented.stowOffsetPx`）。漏扣会让主栏每次收展后逐渐偏移。同一帧内改写停靠中心后，必须用 `UpdateBarStowOffset` 重算位移；旧位移加新基线会让凸起跳动（退出放映首帧曾下沉约 43 px）。
- **收起线**：有任务栏垫底时为停靠线，否则为屏幕底边，5 DIP 停靠间隙不参与截断。收起线与停靠中心在同一帧以相同时长、曲线重定向。
- **截断靠缩短窗口**：桌面把候选视口底边裁到收起线，绘制不加裁剪层，命中随视口自动一致。白板由客户区底边自然截断。
- **sink** = 根部圆角 + max(投影外扩, 柔光外扩) + 描边。少算任何一项，收起后凸起两侧会残留横向光带。
- **首帧预留**：凸起可能出现时，动画包络按 `BarStowTabReserveDip` 预留高度，包括折叠后展开与换档。只在凸起已有几何时预留会造成首帧之后再次扩窗。锚点扫掠（含换档扫掠）须叠加 `stowOffsetPx`，否则收纳中位图会二次扩容。
- **单一轮廓**：清底、投影、填充、描边和高光共用一条合并路径。柔光分两张遮罩：主体九宫格避开凸起根部；展开时凸起使用只与圆角、描边、模糊半径有关的小遮罩，有收纳进度时（`dome`）轮廓不能分片拉伸，改用 `PrepareTopTabDomeMask` 在同一张位图上重画；凸起的宽和高都会随收展变化，位图边长向上取整到 64，不得逐帧新建位图。规范形必须以 `D2D1_FIGURE_BEGIN_FILLED` 起始，空心图形的 `GetBounds` 为空，遮罩会静默退回主体遮罩并在根部留下亮线。
- **收起外形**：顶部圆角随进度从 7 连续变到 24 DIP，宽度同时由 72 收窄到 48，圆角等于半宽时即为正半圆；圆角与根部小弧竖向放不下时直接外切。主栏上沿沉过收起线后，根部小弧由 `footLift` 停在收起线上，其下竖边被窗口裁掉。圆角半径必须不大于小弧所在线以上的高度。
- **命中**：一律用 `HitTestStowTab`，它同时检查圆角和收起线；直接对 `tab` 做 `HitTestButton` 会把收起线以下也算作命中。
- **层级**：绘制属性或取色器可见时，主栏轮廓先画凸起区域的补集，浮层画完后在该区域补画同一轮廓。不得把主栏整体挪到浮层之后，否则会盖住状态指示器的扇形。
- **输入优先级**：底栏提示、步骤提示条、凸起（含不绘制的扩展区）、状态指示器、面板、按钮。悬停提示也要让位于凸起。目标为收纳或位移非零时，主栏其余输入全部拦下。面板内已开始的手势（滚动条拖动、按住按钮）滑过凸起时仍归面板，见 `PointerCaptured`。指针被捕获后窗口裁剪不再生效，命中必须自行截到收起线。按下入队时即按当时画面判定凸起是否盖住按钮。
- **按钮底板**：悬停、按下底板与可点范围同为圆角矩形，覆盖凸起和扩展区（上、左、右让出 `BarStowTabButtonInsetDip`），箭头展开时在底板正中；收起后底板与半圆同心、圆心在收起线上，箭头中心高出收起线 `BarStowTabStowedIconRiseDip`。点击后窗口会移动，系统补发的 `WM_MOUSEMOVE` 必须经 `HoverStillSuppressed` 按屏幕坐标过滤，不得直接重播悬停。按下时须立即结束悬停并保留透明度，否则悬停淡出与按压会争用同一底板，颜色与其他按钮不一致。
- **显隐时机**：拖动期间锁存起拖时的状态，松手后按最终模式求值；折叠立即撤销。`FoldBarAutomatically` 在收纳时不折叠。
- **步骤提示条继承主栏**：`left_`、`top_` 只保存相对锚点的偏移，锚点取本帧主栏与凸起位置，合成后的实际位置再夹回工作区。不得恢复为对绝对坐标 `SetTar`。
- **主光**：收纳时锚点为凸起中心与收起线，锚点编号 `Stow`；共享光照订阅者随之变化。
- 白板每次进入都从展开状态开始（`WhiteboardControlsHost::Resume`），会话中途换发输入注册不重置；与桌面状态互不影响。`HostedBarFrame::visibleBody` 供图形编辑器避让，必须随收纳位移，主体完全沉入后只取凸起宽度。

## 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 任务栏在收展中途升降 | 位置连续，窗口底边不越过收起线 |
| 收展中途再次点击 | 从当前值反向；300 ms 内的第二击按双击合并 |
| 悬浮、折叠、离开底栏 | 清除收纳目标，凸起缩回 |
| 主栏过窄 | 凸起先收窄，再平滑缩没 |
| 柔光遮罩创建失败 | 退回主体遮罩，外形与硬光不受影响 |

## 5. Good / Base / Bad Cases

- Good：任务栏降下与收起同时发生，两个端点各自移动，进度不重置。
- Base：没有凸起的图元输出与改动前一致。
- Bad：用独立悬浮按钮叠在主栏上，半透明处会叠色并出现内部描边。

## 6. Tests Required

- `InkeysHeadlessTests --no-window` 中的 `TestStowGeometry`。
- `--ui3-bottom-dock-transition-test`；只跑收纳时设环境变量 `INKEYS_UI3_BOTTOM_DOCK_CASE=stow`。
- `--ui3-host-offscreen-test` 的 `bar.hosted.stow.*`，`--ui3-idle-capacity-test`（首帧之后不增长）。
- `--ui3-golden-dump <目录>` 中的 `bar-stow*` 场景需要看图，自检通过不代表外观正确。

## 7. Wrong vs Correct

```cpp
// Wrong：把含收纳位移的 Y 当作停靠基线。
state.displayCenterY.SetDirect(mainButton->y.val * zoom);

// Correct：收纳位移非零时保留原基线。
if (state.stowOffsetPx == 0.0) state.displayCenterY.SetDirect(mainButton->y.val * zoom);
```
