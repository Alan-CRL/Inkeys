# 底栏收纳（2026-12-22，任务 12-22-bar-bottom-stow）

## 1. Scope / Trigger

修改主栏停靠 Y、收纳凸起、主栏外形轮廓、步骤提示条定位，或桌面与白板主栏的命中优先级时适用。

## 2. Signatures

- 纯函数在 `Bar.BottomDock.cppm`：`IsBarStowAvailable`、`ResolveBarStowTabTarget`、`ResolveBarStowUnit`、`ResolveBarStowEdgeScreenY`、`ResolveBarStowOffsetPx`、`ResolveBarStowTabGeometry`。
- 外形：`UiShapeClass::topTab`（`UiTopTab`，`UI3.Primitive.cppm`），高度接近 0 时图元走原圆角矩形路径。
- 控件：`BarStowTab`（`Bar.StowTab.cpp`），`BarUISetClass::{ToggleStow, PresentedStowHit}`，目标状态 `BarContentState::stowed`。
- 推进：`AdvanceBarStow`、`BarStowTabReserveDip`（`Bar.RenderLoop.cpp`），桌面与白板共用。
- 自动展开与收起：判据 `BarStowAutomation`（`Bar.AutoCollapse.cppm`，挂在 `BarStowTab::automation`），推进 `AdvanceBarStowAutomation`（`Bar.Interaction.cpp`）。
- 配置：`config.UI.Bar.Stow.{Enable,HoverExpand,HoverLeaveStow,StrokeStow}`，默认 `true/false/true/false`；设置位于“窗口 → 窗口行为 → 底栏收起”。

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
- **自动展开与收起**：`BarStowAutomation` 只由交互 worker 读写，每个主栏实例一份。用户的收展一律走 `ToggleStow(byHover)`；直接改写 `barState.stowed`（场景切换、折叠、关闭功能）不算用户展开，`Sync` 会作废旧记录，因此不会触发 1 分钟内的落笔收起。
- **悬停展开**：必须先在半圆外出现过，再以不同的屏幕坐标进入。不得只看“当前在半圆内”：点击收起时凸起从光标下滑走，触摸落笔收起时凸起会扫过停放的光标，都会误展开。悬停展开后 500 ms 内的按下是确认展开，按点击展开处理，不能反向收起，并占用 `Stow` 的双击合并窗口。触摸不算悬停。
- **离开收起**：桌面按真实光标与 `IsAutoCollapsePointerHit` 判断；白板由宿主经 `NotifyMousePosition` 上报真实鼠标位置，鼠标移动和控件画面受理后各报一次（主栏移开时静止的鼠标也要重判），进出边沿不得合并。上报须区分凸起与主栏范围：前者用于悬停展开，后者用于离开计时，否则移入正在下沉的主栏本体也会展开。不得改用路由悬停消息判断：它只在命中主栏时投递，且后一条会覆盖前一条。按住主栏期间视为仍在范围内。
- **落笔收起**：只认 `AcceptedStrokeBegin`，按 `workspace` 分给桌面或白板；1 分钟按受理时刻计算，不按 worker 处理时刻，早于本次展开的笔迹不算；先于折叠策略执行，已收纳的主栏不会再被折叠。另一指按住主栏时不收起。
- **关闭功能**：`IsBarStowAvailable` 返回假，凸起缩回并展开。白板的渲染副本与输入侧分离，输入侧也必须同步清除 `stowed`，否则重新开启时会突然收起。旧画面残留的凸起命中不得再提交收起。
- 白板每次进入都从展开状态开始（`WhiteboardControlsHost::Resume`），会话中途换发输入注册不重置；与桌面状态互不影响。`HostedBarFrame::visibleBody` 供图形编辑器避让，必须随收纳位移，主体完全沉入后只取凸起宽度。

## 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 任务栏在收展中途升降 | 位置连续，窗口底边不越过收起线 |
| 收展中途再次点击 | 从当前值反向；300 ms 内的第二击按双击合并 |
| 悬浮、折叠、离开底栏 | 清除收纳目标，凸起缩回 |
| 收纳中关闭“允许收起” | 主栏展开、凸起缩回；重新开启后保持展开 |
| 主栏过窄 | 凸起先收窄，再平滑缩没 |
| 柔光遮罩创建失败 | 退回主体遮罩，外形与硬光不受影响 |

## 5. Good / Base / Bad Cases

- Good：任务栏降下与收起同时发生，两个端点各自移动，进度不重置。
- Base：没有凸起的图元输出与改动前一致。
- Bad：用独立悬浮按钮叠在主栏上，半透明处会叠色并出现内部描边。

## 6. Tests Required

运行方式见 [testing.md](testing.md)，日常用 `python Tests/run.py` 自动选择；单独跑时：

- `python Tests/run.py bar dock,collapse`：`Tests/bar/bottom_dock.test.cpp` 的 `TestStowGeometry`，`Tests/bar/auto_collapse_interaction.test.cpp` 的 `BarStowAutomation`。
- `python Tests/run.py app/bar-bottom-dock-transition`：收纳按缩放与尺寸各占一个分片，要跑全部分片才完整。
- `python Tests/run.py app/bar-host-offscreen`：`bar.hosted.stow.*`；`app/bar-idle-capacity`：首帧之后不增长。
- `python Tests/run.py app/visual-bar`：`bar-stow*` 画面与基准图比较，有变化要逐张看图后再采用。
- `app/draw3-whiteboard-window` 覆盖真实白板窗口中的凸起，会抢前台，须先取得用户同意。

## 7. Wrong vs Correct

```cpp
// Wrong：把含收纳位移的 Y 当作停靠基线。
state.displayCenterY.SetDirect(mainButton->y.val * zoom);

// Correct：收纳位移非零时保留原基线。
if (state.stowOffsetPx == 0.0) state.displayCenterY.SetDirect(mainButton->y.val * zoom);
```
