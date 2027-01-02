# Research: 面板包络 7 种现有算法的迁移前后差异（D1/D2/D8）

- **Query**：design §1 要把 7 种"动画峰值 / 包络"算法收口到 UI3（`UiCurveSweep`、`UiPredictProgressRange`、`UiPanelEnvelope`）。逐项给出现有算法、统一后的结果、数值差异、是否影响像素/布局、钉住现值的测试，供用户在迁移前确认。
- **Scope**：internal（只读调查，未改任何源码）
- **Date**：2026-12-05
- **基线**：工作区当前树（`refactoring/draw`，HEAD `f07c3c0f` + 本会话未提交改动，含新文件 `UI3.PanelMotion.cppm`）。design 中的行号已过时，以下行号均为本次重新定位的结果。
- 数值由代码公式算出（Python 复算，脚本未入库）；"例子"里凡是来自假设的输入都会注明。

---

## 0. 结论速览

1. **最关键的"变小"风险**：预览绘制面板的 `peak²`（站点 3）是"单次中途反向"的**静态**上界；若统一函数按"当前段 / 当前相位"**逐帧**计算，在发生反向之前会比现在小（大尺寸例：相机内容宽 423.14 → 409.60 DIP，上方越界 226.11 → 215.84 DIP）。相机"只增不减"，所以反向那一刻相机会再扩一次——缩放或上方预留在动画中途跳变，**像素可见**，违反 `preview.*.envelope.*` 的"开合全程缩放不变"合同。
2. **现有算法彼此不一致，统一后必然有一侧变**：同一种"开合 0→1，Back 曲线"的面板，预览绘制面板取 `peak²`=1.091426，预览橡皮/图形面板取相位网格 `{1−peak, 0, 1, peak}`（上界 peak=1.044713，下界 −0.044713），预览 More 只取 `peak`。三者无论统一成哪个值，至少有两处数值会变。
3. **状态指示器 `EnterPeakScale=1.12` 不能直接"由曲线极值推导"**：曲线推导值是 `Lerp(0.35,1,peak)=1.029064`；但 1.12 还隐含覆盖了胶囊宽度弹簧的过冲（阻尼 0.72，过冲约 3.84%），以及同心弧的若干余量。替换成 1.029 后预留**变小**，`status_indicator_tests.cpp:470` 的"每帧越界都在预留之内"压力用例有失败风险。另外，代码显示 1.12 只流向窗口 viewport（`OverflowBounds`），**不参与任何元素的位置布局**（见 §4.6），与 design 中"布局预留"的说法不同。
4. **主栏宽度 ×1.06**（站点 5）是在已含 Back 极值的 `UiPredictRange` 上**再乘**一次。去掉后横向容量变小（大尺寸默认 380 宽主栏展开：1397.04 → 1349.83 DIP），只影响纹理容量，不影响像素。
5. **粗细弹窗**（站点 7）与 More（站点 4）的几何不是 `UiResolveSurfacePose` 的形状（前者 compact=0、绕锚点纯缩放；后者宽高分别插值、非等比），直接套 `UiPanelEnvelope` 会产生小差异，需要额外参数才能做到"相同"。
6. **桌面主栏按段计算**（站点 1，基准）对绘制面板用的是"中心区间 + 最大尺寸"的**独立区间**合成，比按姿态精确求值宽松很多（例：底边多出约 82 DIP）。如果保持站点 1 不变，验收标准里的"同一面板桌面与预览包络相同"做不到（见 §8）。

---

## 1. 曲线常数（`UI3.Animation.cppm`）

| 量 | 公式 / 位置 | 数值 |
|---|---|---|
| Back 系数 | `constexpr double back = 1.1;`（`UI3.Animation.cppm:77`、`:103`） | 1.1 |
| EaseInBack | `(b+1)t³ − b t²`（`:124–125`） | 最小值 **−0.044713**，位于 t=0.349206 |
| EaseOutBack | `1 + (b+1)s³ + b s²`，s=t−1（`:126–132`） | 最大值 **peak = 1.044713**，位于 t=0.650794 |
| EaseInOutBack | c2=b×1.525（`:133–143`） | [−0.048775, 1.048775] |
| `UiGetCurveExtrema` | `:74–99`，EaseInBack→{m,1}，EaseOutBack→{0,1−m}，其余→{0,1} | 同上 |
| peak² | 预览绘制面板 `Bar.ContentInstance.cpp:801–803` | **1.091426** |
| 1−peak | 橡皮相位网格 `Bar.EraserAttributeMotion.cppm:22` | −0.044713 |
| ×1.06 | `Bar.RenderLoop.cpp:9005–9006` | 1.06 |
| 状态指示器 1.12 | `Bar.StatusIndicatorModel.cppm:50` | 1.12 |
| 状态胶囊曲线推导 | `Lerp(EnterScale=0.35, 1, OutBack(appear))`（`:1238`） | 1.029064 |

**状态指示器自带的曲线副本**（`Bar.StatusIndicatorModel.cppm:90–91`）：`OutBack = 1+2.1s³+1.1s²`、`InBack = 2.1t³−1.1t²`，与 UI3 的 EaseOutBack/EaseInBack（b=1.1，b+1=2.1）**逐项相同**。`OutSine/InSine/InOutSine`（`:87–89`）也与 UI3 相同。唯一差别在非有限输入：状态指示器的 `Clamp01` 把 NaN/Inf 映射成 0，而 UI3 的 `clamp(progress,0,1)` 遇到 NaN 仍返回 NaN。D8 只替换曲线时，有限输入的数值没有差异。

### 1.1 值的推进方式（决定"反向"时能到多高）

- `UiValueClass::SetTar`（`UI3.Animation.cppm:523–569`）每次改目标都从当前值 `startV=val` 开一段新的动画，`progress=0`。
- `UiAdvanceAnimation(UiValueClass&)`（`UI3.Animation.cpp:121–183`）：`val = startV + (tar − startV)·curve(...)`。对 Back 曲线，`UiApplyCurveRange`（`UI3.Animation.cppm:150–165`）在续接相位时**重建完整剩余段**（`if (UiIsBackCurve(curve)) return UiApplyCurve(curve, localProgress);`），所以即使 `continueTimelinePhase` 为真，剩余段的极值形状仍是完整的 Back 曲线。
- 面板开合 `UiPanelMotion::Retarget`（`UI3.PanelMotion.cppm:56–66`）：打开用 EaseOutBack 到 1，关闭用 EaseInBack 到 0，都从当前几何值出发。

由此可以直接推出 0..1 面板的几何进度 g 能到达的范围：

| 情形 | g 的范围 |
|---|---|
| 从静止 0 打开 | [0, peak] = [0, 1.044713] |
| 从静止 1 关闭 | [0, peak] —— EaseInBack 的负段让值先**上升**到 1×(1−m) |
| 在打开峰值处反向关闭（单次反向） | 起点 g0=peak，最大值 g0·peak = **peak² = 1.091426** |
| 关闭中途反向再打开 | 起点 s，取值在 [s+(1−s)·peak, s] 与 [s, s+(1−s)·peak] 之间；s>1 时最大值就是 s |
| 多次精确卡在峰值处反向 | 可以叠到 peak³=1.140226 ……，**没有静态上界**；peak² 只是"单次反向"的上界 |
| 任何情形下 g<0 | **不会出现**（打开段 EaseOutBack ≥0，关闭段 EaseInBack ≤1 ⇒ g ≥ 0） |

所以橡皮网格里的相位 `1−peak = −0.044713` 实际到不了，是保守的对称猜测；而 `peak²` 是真实可达的（单次反向）。

---

## 2. 姿态几何（`UI3.PanelMotion.cppm`）

- `UiResolveSurfacePose(panel, anchor, g, compactWidth)`（`:32–43`）：
  `c = clamp(compactWidth / max(1, W), 0.01, 1)`；`scale = max(0.001, c + (1−c)·g)`；中心 `= anchorCenter + (panelCenter − anchorCenter)·g`。
  呈现矩形的左边 = `cx − (W/2)·scale`，其余各边同理：**每条边都是 g 的仿射函数**（不触发 0.001 下限时）。因此任意区间 [gmin, gmax] 上的包络 = g=gmin 与 g=gmax 两个矩形的并集。
- `UiComposeSurfacePose(parent, child)`（`:30–31`）：`{ps·cs, px + cx·ps, py + cy·ps}`。子面板矩形的每条边都是 (g_child, g_parent) 的**双线性**函数，所以箱形 [cmin,cmax]×[pmin,pmax] 上的极值必然落在 4 个角点。
- 推论：橡皮网格 `{0, 1, peak, 1−peak}` 中，0 和 1 位于 [1−peak, peak] 内部，对包络没有贡献；网格结果与"[1−peak, peak] 区间（父子都取这个区间）的角点"**完全相同**。
- 不符合这个形状的面板：
  - **More**（`Bar.ContentInstance.cpp:95–175` `PositionContentMore`）：显示宽 `60 + (W−60)p`、显示高 `30 + (H−30)p`，宽高各自插值；只有 W/H=2 时才等比。内容用另一个倍率 `BarMorePanelCompactScale=0.16`。
  - **粗细弹窗**（`Bar.WindowGeometry.cppm:94–125` `ResolveBarThicknessPreviewEnvelope`）：`edge = anchor + (targetEdge − anchor)·s`，即绕锚点**纯缩放**，相当于 compact=0；而 `UiResolveSurfacePose` 把 compact 下限钳在 0.01。
  - **预览绘制面板**（`Bar.ContentInstance.cpp:813–819`）：60/370 = 30/185 = 0.162162，宽高插值**恰好等比**，与 `UiResolveSurfacePose(compact=60)` 完全一致。

---

## 3. 两种相位语义

| 名称 | 实现 | 含义 |
|---|---|---|
| **完整段**（baseline） | `UiPredictRange` → `UiResolveAnimationRange`（`UI3.AnimationRange.cppm:40–65`、`:91–101`） | 当前段 `startV→(middleV)→tar` 整段的曲线极值，**包含已经走过的部分**；值已到终点时只返回当前值（`:49`）。逐帧调用：反向之后新段从反向点开始，自然覆盖反向回弹（≤ peak²）。 |
| **从当前相位续接** | design 中的 `UiCurveSweep(curve, phase)` / `UiPredictProgressRange`（**尚不存在**，全仓 grep 无结果） | 只看从当前进度到终点的剩余段，必然 ⊆ 完整段；越过峰值以后范围会缩小。 |
| **静态"可能反向"上界** | 预览绘制面板 `peak²`、橡皮网格、More `peak`、状态指示器 1.12 | 与当前是否在动、是否已反向**无关**的常量包络。 |

**关键点**：`peak²` 不是"续接"语义能算出来的。续接语义只覆盖**已经发生**的反向；`peak²` 预留的是**还没发生**的反向。design 里写的"`UiCurveSweep` 替代 peak²"，只有在两种实现方式下才成立：(a) 逐帧动态计算（反向那一帧才变大）；(b) 显式传入"假设在峰值反向"的起点。对预览相机这种静态、只增不减的消费者，(a) 会引起中途跳变，只有 (b) 能与现状一致。

---

## 4. 逐项分析

### 4.1 站点 1：桌面主栏按段计算（基准）

- **位置**：`Bar.RenderLoop.cpp:7870–8400` `PredictMainBarAnimationEnvelope`；值域在 `:7875` `ValueRange = UiPredictRange`；矩形由 `UiResolveAnimatedRect`（`UI3.AnimationRange.cppm:67–88`）生成，`Bar.WindowGeometry.cppm:47–51` 保留了 `ResolveBarWindow*` 旧名作别名。
- **限定的量 / 消费者**：`predictedEnvelope` → `viewportController.Resolve(...)` 得到窗口 viewport（`:9719–9740` 一带）。只决定 HWND/纹理范围，**不改像素**（只要不小于实际内容）。
- **数学**：对每个根 Surface，`centerX/centerY` 取"父中心区间 + 子偏移区间"的**区间和**（`AddRanges`，`:7939–7945`），宽高取 `ValueRange(w/h).maximum`，再按 `center.min − maxW/2 … center.max + maxW/2` 拼成矩形（`UiResolveAnimatedRect`）。绘制属性面板见 `:8134–8136`，弹出子层见 `AddInheritedVisual`（`:8146–8190`）。居中吸底时有同相收紧（`:8057–8111`，D10 不进 UI3）。
- **语义**：完整段、逐帧。反向后的新段（例如从 peak 开始的 EaseInBack）会在反向那一帧被纳入。
- **独立区间的放宽程度**（绘制面板，大尺寸；假设锚点 x=−75、dx=+70，与 §4.3 相同）：开合进度 p∈[0, peak]：
  - 精确（按姿态）：左 −193.80，下 55.00（p=0 时 40+15）。
  - 独立区间：左 = 锚点 + min(x) − maxW/2 = −75 + 0 − 191.93 = **−266.93**；下 = 40 + 0 + maxH/2 = 40 + 95.97 = **135.97**。上边和右边两种方法相同（极值出现在同一个 p）。
  - 即独立区间在锚点一侧多出约 73 DIP（水平）和 81 DIP（下方）。只影响窗口，不影响像素。
- **统一后**：design 规定"作为基准，不变"。若 `UiPredictRange` 原样保留，差异为 0。
- **测试**：`InkeysHeadlessTests/animation_tests.cpp:129–147` `TestPredictRange`（静止值只贡献当前值；在途段 = 整段 × 曲线极值；中点关键帧两段都计入）。

### 4.2 站点 2：橡皮弹层相位网格 `ResolveEraserPopupEnvelope`

- **位置**：`Bar.EraserAttributeMotion.cppm:17–33`。
- **调用方（仅 2 处，均在预览中，且都不传父级）**：
  - `Bar.ContentInstance.cpp:1556`：预览**图形属性**面板 `PreviewGeometryPanel::Extent`（`CompactWidth=60`，`:1440`）。design 表格写成"橡皮"，实际这一处是图形面板。
  - `Bar.ContentInstance.cpp:1840`：预览**橡皮**面板 `PreviewEraserPanel::Extent`（compact = `BarDrawAttributeCompactWidth`=60）。
  - **桌面橡皮/撤回/图形属性不调用它**：桌面用逐帧当前包络 `BarEraserAttributePanel::Bounds()`（`Bar.EraserAttribute.cpp:794–797`，取 `CandidateBounds` 并集）。
- **限定的量 / 消费者**：预览相机的 `hooks.extent`（`:1348`、`:1739`、`:2054`）→ `Bar.ContentInstance.cpp:3353–3357`：`envelope = max(envelope, 2·max(−left, right))`（相机内容宽度），`panelTop = max(panelTop, −top)`（上方越界）。**直接决定预览缩放和上方预留，像素可见。**
- **数学**：`phases = {0, 1, peak, 1−peak}`，子 × 父两层循环；没有父级时只循环子相位，等价于 g∈[−0.044713, 1.044713] 的两端。
- **语义**：静态，不随当前状态变化；上界取 peak（**不覆盖**单次反向的 peak²），下界取一个实际到不了的负值。
- **统一后**（`UiPanelEnvelope(panel, anchor, progress, parent)`）：
  - (A) progress 取"从 0 打开的完整段" [0, peak]：上/左/右边与现状**相同**；靠锚点一侧（向上弹层时是下边）**变小**，因为去掉了 g=−0.0447 的角。
  - (B) progress 取"单次反向上界" [0, peak²]：上/左/右边**变大**，下边变小。
  - (C) 逐帧动态：反向之前等于 (A)，反向之后扩到 peak²，相机会在中途增长。
- **数值例**（直接用 headless 夹具 `eraser_attribute_tests.cpp:369` 的矩形：panel {200,300,558,380}，358×80；anchor {344,390,414,460}；compact 60）：

  | progress 区间 | 包络 [l, t, r, b] | 宽 × 高 |
  |---|---|---|
  | 现状网格 {−0.0447…1.0447} | [193.338, 294.711, 564.662, 434.016] | 371.325 × 139.305 |
  | (A) [0, peak] | [193.338, 294.711, 564.662, 431.704] | 371.325 × 136.993 |
  | (B) [0, peak²] | [186.378, 289.185, 571.622, 431.704] | 385.245 × 142.519 |
  | 仅目标 [0, 1] | [200, 300, 558, 431.704] | 358 × 131.704 |

  (A) 相对现状：只有下边 −2.312（相机不读下边，见下）；(B) 相对现状：左右各 +6.960、上 +5.526、下 −2.312。
- **相机实际读到的量**：只用 left/right/top（`:3355–3356`），不用 bottom。因此对相机而言，(A) 与现状**相同**，(B) **变大**（内容宽度 +13.92 DIP 量级、越界 +5.5 DIP 量级）。
- **父子**：两个预览调用都不传父级。预览橡皮的"自动粗细"箭头在预览中不可点（`Bar.Host.Test.cpp:2155` `automatic-arrow-inert`），子菜单不会打开。用夹具里的 menu {390,200,572.5,290}、automatic {430,305,532.5,375} 做双线性对照：

  | 父 × 子区间 | 子菜单包络 |
  |---|---|
  | 网格 × 网格 | [380.077, 185.182, 582.543, 431.107] |
  | [0,peak]² | [380.385, 185.182, 582.543, 427.480] |
  | [0,peak²]² | [379.905, 169.256, 593.252, 427.480] |
  | 子 [0,peak]、父固定 1（父已展开后再开子菜单） | [387.261, 194.402, 575.239, 354.795] |

  当父子区间相同时，网格结果与 `UiPanelEnvelope` 的角点结果在数学上**完全相同**（见 §2）；差异只来自所取的区间。
- **是否可见**：是，预览相机（缩放受宽度限制时影响缩放；越界超过 `overflowTop` 时影响上方预留，见 `:3363–3365`）。
- **钉住的测试**：`ResolveEraserPopupEnvelope` 本身**没有单元测试**。间接合同：`Bar.Host.Test.cpp:2345` `CheckPreviewEraserEnvelope`、`:1962` `CheckPreviewGeometryEnvelope`（开合全程绘制矩形 ⊆ `frame.bounds`，且缩放/主栏/锚点逐帧不变；只测完整开、完整关，**不测中途反向**）。`Bar.EraserAttribute.Test.cpp:2371–2372`、`2378–2390`、`2463–2481` 的过冲断言测的是**桌面**橡皮的逐帧 `Bounds()` 覆盖与真实过冲像素，与本函数无关。

### 4.3 站点 3：预览绘制面板 `peak²`

- **位置**：`Bar.ContentInstance.cpp:797–823` `PreviewDrawPanel::Extent`。
- **限定的量 / 消费者**：同站点 2（相机内容宽度、上方越界），**像素可见**。
- **数学**：`peak = openingPeak²`；`panelAt(p)`：宽 `60+(W−60)p`、高 `30+(H−30)p`、中心 `(cx + dx·p, ay + panel.y·p)`；返回 `target(p=1) ∪ panelAt(peak²)`，四周外扩 `shadow = SurfaceShadowOutsetDip 8 + dirtyAntialiasPadding 3 = 11`。
- **动画实际怎么走**：`Bar.ContentInstance.cpp:1044–1055`：`visibilityChanged` 时 `timeline.Restart`，值曲线打开用 EaseOutBack、关闭用 EaseInBack，各 UiValue（w/h/x/y）从当前值续接。所以"在打开峰值处反向"时 p 的最大值正好是 peak²（§1.1）。
- **语义**：静态"单次反向上界"。不含 p<1 一侧的下界，因为相机不读下边。
- **统一后**：
  - 若 `UiPanelEnvelope(panel, anchor, [0, peak²])`（compact=60，等比）：与现状**数值相同**（上界相同；下界 0 只影响下边）。
  - 若用 `UiCurveSweep` / 续接语义：**变小**，反向时相机扩张。
- **数值例**（大尺寸，W=370、H=185、`panel.y = −(40+92.5+10) = −142.5`、ay=40；**假设**绘制按钮为默认第 2 列，中心 x=−75，主栏 380 宽 ⇒ `PreviewPanelShift` 得 dx=+70）：

  | p | 面板矩形 | 相机内容宽 `2·max(−l,r)+2·11` | panelTop `−t+11` |
  |---|---|---|---|
  | 1 | [−190, −195, 180, −10] | 402.000 | 206.000 |
  | peak（续接语义 / More 同款） | [−193.80, −204.84, 190.06, −12.91] | **409.601** | **215.837** |
  | peak²（现状） | [−197.77, −215.11, 200.57, −15.94] | **423.142** | **226.114** |

  续接语义比现状：内容宽 −13.54 DIP，上方越界 −10.28 DIP。
- **是否可见**：是。内容宽只在 `inputs.width / cameraWidth < targetHeight / barHeight` 时决定缩放（`:3362`）；上方越界只在 `panelTop − overflowTop/zoom > moreReserve` 时加高上方预留（`:3364`）。宿主空间宽裕时可能看不出差别。
- **测试**：`Bar.Host.Test.cpp:2442` `CheckPreviewDrawEnvelope`（开、关全程绘制 ⊆ bounds，缩放逐帧不变 `:2560–2569`）；spec `settings-component-editor.md:123` 提到的 `preview.draw.panel-keeps-camera`。**没有**测试钉住 peak² 这个具体数值，也没有中途反向用例。

### 4.4 站点 4：预览 More `reserveFor`

- **位置**：`Bar.ContentInstance.cpp:3307–3336`（`peak` 在 `:3314`，`reserveFor` 在 `:3315–3323`，宽度在 `:3333–3334`）。
- **限定的量 / 消费者**：`moreReserve`（主栏上方常驻预留）、`bottomReserve`（下方一行预留）、`moreEnvelope`（More 宽 → 相机宽，以及 `:3392–3393` 的即时 zoom 夹取）。**像素可见**（预览块高度、主栏位置、缩放）。
- **数学**：`anchorHalf` 大尺寸 = (More 为 twoTwo ? 70 : 32.5)/2 + 12；小尺寸 = barHeight/2 + attachedGap。`distance = (anchorHalf + H/2)·peak`，`height = 30 + (H−30)·peak`，`reserve = max(0, distance + height/2 − barHeight/2) + 11`。宽度 `60 + (W−60)·peak`，再加 22。
- **动画实际怎么走**：`ApplyMainBarMoreTargets`（`Bar.MainContent.cpp:512–524`）：打开 EaseOutBack、关闭 EaseInBack，从当前值续接。**单次反向能到 peak²**，但这里只预留 peak。
- **反向时的实际表现**：`PositionContentMore` 在预览中传入 `viewportMargin = shadow`（`:3442–3443`），`:167–172` 会把面板中心夹回纹理内（`[margin + h/2, H_tex − margin − h/2]`），所以超出预留时**位置被夹住**，而不是被裁掉。纹理高为 `overflowTop + extentPixels`，`overflowTop` 区域也可用。
- **语义**：静态"完整开段"（peak），不覆盖反向。
- **统一后**：
  - 若与绘制面板统一成 [0, peak²]：**变大** ⇒ 上方预留、预览块高度、缩放**常驻改变**（不只在反向时），像素可见，需要用户确认。
  - 若统一成 [0, peak]：数值相同（前提是 `UiPanelEnvelope` 支持宽高分别插值；用等比 `UiResolveSurfacePose` 会有差异，见下）。
- **数值例**（单位 DIP；H 为 More 面板高：一行 = 5·2+32.5 = 42.5，两行 80，三行 117.5）：

  | 档位 / anchorHalf | H | p=1 | peak（现状） | peak² | Δ(peak²−peak) |
  |---|---|---|---|---|---|
  | 大，twoTwo 47 | 42.5 | 60.500 | **63.831** | 67.311 | +3.480 |
  | 大，twoTwo 47 | 80 | 98.000 | **103.008** | 108.240 | +5.232 |
  | 大，twoTwo 47 | 117.5 | 135.500 | **142.185** | 149.168 | +6.983 |
  | 大，oneOne 28.25 | 42.5 | 41.750 | **44.243** | 46.847 | +2.604 |
  | 小，26.25 | 42.5 | 58.500 | **60.903** | 63.414 | +2.511 |
  | 小，26.25 | 80 | 96.000 | **100.080** | 104.343 | +4.263 |

  （默认 More 按钮是否为 twoTwo 未逐一核实，两种都列出。）
- **非等比造成的差异**（若用等比 `UiResolveSurfacePose(compact=60)` 近似 More）：p 处的高度，实际是 `30+(H−30)p`，等比近似是 `H·(c+(1−c)p)`，c=60/W，两者相差 `(Hc−30)(1−p)`。例：W=200、H=42.5、p=peak 时实际 43.059、等比 43.830（+0.771）；p=peak² 时 43.643 对 45.220（+1.577）。W=150、H=80 时等比反而小 0.09–0.18。**符号随尺寸变化**，所以等比近似可能让包络变小。
- **测试**：`Bar.Host.Test.cpp:2886–2903`（More 首帧、中帧、**反向帧**（`input.time −= 20ms`）主栏位姿不变）、`:2907–2990` `CheckPreviewReplica` 的 `more-{narrow,roomy}-{body-stable,region-stable,scale-stable,fits-height,overshoot}`（窄宿主宽度 = 主栏 ×1.08 + 40）。这些用例要求开合全程缩放和裁框不变；若改成 peak² 并且预留常驻变大，测试仍应通过（因为是常驻），但截图基准中预览块的高度/位置会变。

### 4.5 站点 5：主栏宽度经验系数 ×1.06

- **位置**：`Bar.RenderLoop.cpp:9001–9010`。
  ```cpp
  const auto mainBarWidthRange = ValueRange(mainBar->w);
  double mainBarMaximumWidth = max(state.mainButtonBaseSize, max(abs(mainBarWidthRange.minimum), abs(mainBarWidthRange.maximum)));
  if (UiIsBackCurve(mainBar->w.activeCurve) || (mainBar->w.hasMiddleV && UiIsBackCurve(mainBar->w.activeMiddleCurve)))
      mainBarMaximumWidth *= 1.06;
  const double horizontalCapacityDip = mainBarMaximumWidth + state.mainButtonBaseSize / 2.0 + state.sizeMetrics.mainButtonGap
      + max({ BarDrawAttributeExpandedWidth / 2.0, BarGeometryAttributeExpandedWidth / 2.0, 207.5 }) + 24.0;
  ```
- **限定的量 / 消费者**：`requestedWidth = ceil(horizontalCapacityDip · max(frameZoom, displayCapacityZoom))·2` → `state.capacitySize.cx = max(旧值, requestedWidth)`（`:9027`，只增不减），超过时触发 `capacityEpochChanged`（`:9012–9013`）。只是**纹理容量**，不改像素。
- **数学 / 语义**：`UiPredictRange`（完整段，已含 Back 极值）之后，只要当前段是 Back 曲线就再乘 1.06。是"完整段"之上的经验裕量，注释 `:9002` 写明"仅对完整曲线极值加固定裕量"。
- **曲线**（`Bar.MainContent.cpp:173–190`）：展开 EaseOutBack、折叠 EaseInBack、布局变宽 EaseOutBack、变窄 EaseOutCubic；换边时用关键帧 {EaseInCubic → 折叠宽, EaseOutBack → 目标}（`:207`）。
- **统一后**（只用 `UiPredictRange`）：**变小**，减少量是 6% × 宽度上限 × 2。
- **数值例**（`capacityDip` 为乘 2 之后的总宽，zoom=1）：

  | 场景 | 宽度上限 | 有 ×1.06 | 无 ×1.06 | Δ |
  |---|---|---|---|---|
  | 大尺寸静止 380 | 380 | 1323.000 | 1323.000 | 0 |
  | 大尺寸 80→380 展开段 | 393.414 | **1397.038** | 1349.828 | −47.21 |
  | 大尺寸展开峰值处反向折叠 | 407.428 | 1426.747 | 1377.855 | −48.89 |
  | 小尺寸 42.5→305 展开段 | 316.737 | **1186.983** | 1148.974 | −38.01 |
  | 小尺寸反向 | 328.999 | 1212.978 | 1173.498 | −39.48 |

  反向的情况已经被逐帧 `UiPredictRange` 覆盖（新段起点 = 峰值），×1.06 不是反向所必需的。
- **去掉后是否仍覆盖内容**：容量是以主按钮为中心的对称半宽 = 主栏宽上限 + 主按钮半宽 + 间距 + max(185, 167.5, 207.5) + 24。主栏本身由 `UiPredictRange` 精确覆盖；属性面板的 Back 半宽（如绘制面板 383.86/2 = 191.93 + 阴影 8 + AA 3 = 202.9）仍在 207.5+24 之内。从代码上看不出 1.06 还在保护其他东西。只有当前段是 Back 时才乘，所以它也不是面板过冲的保护。
- **是否可见**：否（容量）。可能带来的副作用：首次展开时容量更小 ⇒ 之后其他情形（例如反向）若需要更大容量，会多触发一次扩容（epoch）。
- **测试**：未找到断言 1.06 或横向容量具体数值的测试（`InkeysHeadlessTests` 中 grep `horizontalCapacityDip`/1.06 无相关结果；`status_indicator_tests.cpp:640` 的 `1.06` 是时间值，无关）。`.trellis/tasks/09-22-ui3-animation-stutter-investigation/research/geometry_probe.cpp:45–51` 记录了 1.06 的历史来源（当时范围只取端点、不含 Back 过冲，靠 1.06 兜底）。

### 4.6 站点 6：状态指示器 `EnterPeakScale = 1.12` 与自带 Back 曲线

- **位置**：常量 `Bar.StatusIndicatorModel.cppm:50`；曲线副本 `:90–91`；预留 `:1335–1367`。
- **1.12 实际流向**（按调用链核实）：
  - `out.reserveBounds`（`:987`，注释"越界几何的动画峰值包络（首帧即预留）"）只在两处被读取：
    1. `BarStatusIndicatorPanel::OverflowBounds()`（`Bar.StatusIndicator.cpp:253–258`）= `reserveBounds ∪ overflowBounds` → `Bar.RenderLoop.cpp:9614–9615` 并入 `visibleContentBounds` → `currentContentBounds`（`:9669`）→ 窗口 viewport/容量。
    2. 测试（见下）。
  - `visibleContentBounds` 在并入之前已经缓存（`:9568`），也已经算出状态指示器的 `baseBounds`（`:9594–9595`）。因此 1.12 **不会反馈到任何元素的位置、z 序或溢出标志**。
  - 结论：从代码看，1.12 是**窗口包络（viewport）预留**，不是布局预留。如果 design 所说的"布局预留"另有所指（例如产品意图上的视觉余量），代码中没有找到对应的使用点。
- **它包住了什么**：
  - 胶囊：`Box({cx, edgeY + dir·layer·4}, fullWidth, 30)`，以 `{cx, edgeY}` 为轴心放大 1.12（`:1341–1343`）；只对 Expanded/Collapsing/Morphing 且非小尺寸的条目生效（`:1338–1339`），**不含 Dismissing**。
  - 同心弧：`pad = FanSize/2·1.12 + 2 = 17.68`，`half = CapsuleMaxWidth/2·1.12 + 2 = 91.6`（`:1355–1359`）。
  - 最后裁到工作区（`:1362–1367`）。
- **实际几何的峰值**（同一轴心）：
  - 出现缩放：`Lerp(0.35, 1, OutBack(appear))`（`:1238`），`appear` 线性推进、只增不减（`:477–478`，`StepStatusIndicatorProgress` `:148–155`）⇒ 峰值 **1.029064**，不可能反向。
  - 胶囊宽度是**弹簧** `e.width`（Slot：ω=18，ζ=0.72，`:81`、`:727–732`、`:158–183`），阶跃过冲约 **3.84%**，例如 30→160 时过冲约 +5.0 DIP。后排条目的宽度跟随队首宽度（`:727`），可能比自身 `fullWidth` 宽。
  - Dismissing：`scale *= 1 − InBack(vanish)`（`:1241`），最高 ×1.044713，且 appear 已冻结（Dismissing 不推进 appear），最坏 1.029064 × 1.044713 = 1.0751；但 Dismissing 条目**不在 reserve 里**，只靠逐帧 `overflowBounds` 覆盖。
  - 同心弧方块：`size = Lerp(18, 28, OutBack(k))`，峰值 28.447（半宽 14.224）；弧上选中胶囊 `w = Lerp(size, fullWidth, OutBack(select))`，fullWidth=160 时约 165.9（半宽 82.9），`h = Lerp(size, 30, Clamp01(s)) ≤ 30`（`:1294–1296`）。
- **"由曲线极值推导"后的数值**（D8 / design §1 的要求）：

  | 预留项 | 现状（1.12） | 只按曲线推导 | Δ |
  |---|---|---|---|
  | 胶囊 160 宽，层 0，宽 | 179.20 | 164.65 | −14.55 |
  | 胶囊高（层 0，绕 edgeY 上下） | ±16.80 | ±15.436 | −1.36 |
  | 胶囊 30 宽（最窄） | 33.60 | 30.87 | −2.73 |
  | 同心弧 pad | 17.68 | max(14.224, 15)+2 = 17.00 | −0.68 |
  | 同心弧 half（CapsuleMaxWidth） | 91.60 | ≈84.9（含选中胶囊 Back） | −6.7 |

  宽度弹簧过冲不来自任何 UI3 曲线：30→160 的过冲宽度 ≈165 > 164.65（推导值），说明只用曲线推导**覆盖不了现有动画**。
- **是否可见**：预留只影响窗口 viewport，**不改像素**。但 viewport 小于实际内容时，会在播放中逐帧扩窗（注释 `Bar.StatusIndicator.cpp:255` "避免边播放边扩窗裁切"），存在裁切或抖动风险。
- **D8 只替换曲线副本**：有限输入下**完全相同**，无风险（§1）。
- **测试**：
  - `InkeysHeadlessTests/status_indicator_tests.cpp:331`：胶囊落在 `reserveBounds` 内。
  - `:432–471`：4 组主按钮尺寸 × 上下 × 1..25 条目的压力用例，每帧检查 `reserveBounds ∪ base ⊇ overflowBounds`（向内缩 1 DIP），文本宽 `(n·37)%220`。**这是钉住 1.12 是否够用的主用例**，换成 1.029 后有失败风险（未实际运行）。
  - `:1146`：小尺寸没有胶囊预留。
  - `Bar.StatusIndicator.cpp:773`：自检中 `OverflowBounds` 非空。

### 4.7 站点 7：粗细弹窗（Thickness Preview Popup）

- **位置**：`Bar.RenderLoop.cpp:8191–8367`；`popupCurve = UiGetCurveExtrema(EaseOutBack)` 在 `:8271–8272`；`maximumPopupScale` 在 `:8296–8299`；几何函数 `Bar.WindowGeometry.cppm:94–125`。（design 中的 `:9474、9535` 已过时。）
- **限定的量 / 消费者**：并入 `predictedEnvelope`（窗口 viewport），**不改像素**。
- **数学**：
  - `maximumPopupScale = reserveThicknessInteractionEnvelope ? popupCurve.maximum(=peak 常量) : max(1e-6, UiPredictRange(drawAttributeThicknessPreviewPopupProgress).maximum)`。
  - 矩形：目标弹窗各边绕锚点（滑块拇指中心）按 `maximumPopupScale` 缩放（compact=0）；只算 s=max 这一端，**不并入 s=0 的锚点**。
  - 对 normalized × fineDial 两个区间的端点做 2×2 枚举（`:8360–8364`）。
  - 外扩 `fullPopupOutsetDip = max(maximumPopupScale + pointLight, shadow)`（`:8306–8309`）：把 scale 当作 DIP 宽度（≈1.04 DIP，对应 1 DIP 描边乘以倍率），实际通常由 shadow 8 决定。
- **弹窗进度曲线**：`Bar.RenderLoop.cpp:3845–3856`：显示 EaseOutBack、隐藏 EaseInBack，phase 0，从当前值续接 ⇒ 单次反向最高 peak²。
- **语义**：Target 模式为完整段、逐帧（反向后自动覆盖 peak²）；Interaction 模式为静态 peak。
- **统一后**（调用"同一个函数"）：
  - Target 模式按完整段迁移：**相同**。若改用续接语义（`UiPredictProgressRange`）：越过峰值后变小（只是更紧，仍覆盖剩余段），属于悄悄换语义，design 禁止。
  - Interaction 模式：若统一为 `max(静态 peak, 完整段)`，在"关闭中途回升段（s∈(peak, peak²]）被用户重新按住"这个边角情形下**变大**（现状只有 peak，可能偏小）；其余情况相同。
  - 若复用 `UiResolveSurfacePose`（compact 钳到 ≥0.01）：s=peak 时的缩放是 0.01+0.99×1.044713 = 1.044266，比现状小 0.000447 × 尺寸 —— 100 DIP 宽的弹窗每侧约 −0.022 DIP，取整后偶尔差 1 px（**变小**，但量极小）。要完全相同，`UiPanelEnvelope` 需要支持 compact=0 / 点锚点。
  - 若 `UiPanelEnvelope` 按仿射区间两端求并（含 g=0 的锚点）：在锚点一侧**变大**（现状不含锚点点位）。
- **测试**：spec `rendering-and-ui.md:744–745` 的合同（交互首帧预留完整量程、程序化动画预留当前→目标段与回弹）。直接钉住 `ResolveBarThicknessPreviewEnvelope` 数值的测试未在本次检索中找到（`maximumPopupScale` 只出现在 RenderLoop 中），**未穷尽**。

### 4.8 相关但不在 7 项清单中的同类代码（供参考，design D10 已列为不进 UI3）

- 吸附目标指示器 `Bar.RenderLoop.cpp:9214–9217`：`max(拖动中 ? peak : 0, UiPredictRange(bottomDockTargetIndicatorProgress).maximum)`，与站点 7 同一模式。
- 桌面 More：`PositionContentMore` 对 More 面板的 x/y/w/h 都用 `SetDirect`（`Bar.ContentInstance.cpp:173–176`），所以桌面 `AddInheritedVisual(MorePanel)`（`Bar.RenderLoop.cpp:8377–8379`）通过 `UiPredictRange` 拿到的只是**当前帧**的矩形，再加 `morePanelParentX` 的半宽变化补偿；横向容量常量 207.5 可能是给 More 的固定预留（未核实来源）。桌面 More 与预览 More 的包络算法本来就不同。

---

## 5. 汇总表

| # | 站点 | 现有算法 | 统一后 | 差异（例） | 可见？ | 建议（供用户决定） |
|---|---|---|---|---|---|---|
| 1 | 桌面主栏 `PredictMainBarAnimationEnvelope` | 完整段 `UiPredictRange` + 独立区间合成，逐帧 | 原样 | 0 | 否（窗口） | 原样迁移，作为基准。注意与 #3 的"同一面板同包络"冲突（§8） |
| 2 | 预览图形/橡皮 `ResolveEraserPopupEnvelope` | 静态网格 g∈[−0.0447, 1.0447]（父×子角点） | `UiPanelEnvelope` + 选定区间 | 取 [0,peak]：相机不变（只少了不读的下边 2.3）；取 [0,peak²]：左右各 +6.96、上 +5.53（例） | **是**（相机） | 取 [0,peak] 视为等同迁移；取 peak²（与 #3 对齐）需用户确认，属于"变大" |
| 3 | 预览绘制 `peak²` | 静态 [_, peak²]，覆盖单次反向 | 静态 [0,peak²]：相同；续接/逐帧：变小 | 续接：内容宽 −13.54，越界 −10.28 | **是**（相机） | 只能按静态 peak² 迁移；**禁止**用逐帧续接替代（会中途跳相机） |
| 4 | 预览 More `reserveFor` | 静态 peak，宽高分别插值 | [0,peak]：相同（需支持非等比）；[0,peak²]：变大 | peak²：上方预留 +2.5~+7.0；等比近似 ±0.1~1.6 | **是**（预留、缩放） | 保持 peak 并支持非等比 = 等同迁移；改 peak² 需用户确认（常驻变大） |
| 5 | 主栏宽度 ×1.06 | 完整段 × 1.06 | 完整段 | 容量 −47.2（大）/ −38.0（小）DIP | 否（容量） | 可迁移，属于"变小"，需用户确认（仅容量，可能多一次扩容） |
| 6 | 状态指示器 1.12 + Back 副本 | 常量 1.12（viewport 预留）；曲线副本 | 曲线：相同；1.12 改推导值 1.029 | 胶囊宽 −14.6、高 ±1.4、弧 half −6.7 | 否（viewport），但有逐帧扩窗风险 | 曲线副本可直接换成 UI3（等同）；**1.12 建议保留**（推导值覆盖不了宽度弹簧过冲），若要改需先跑 `status_indicator_tests` |
| 7 | 粗细弹窗 | Target：完整段；Interaction：静态 peak；绕锚点纯缩放 | 完整段 + 同函数 | Target：0；Interaction 边角情形变大；compact 钳制每侧约 −0.02 | 否（窗口） | 完整段语义 + compact=0 支持 = 等同迁移 |

---

## 6. 统一后会让包络**变小**的项（裁切风险，最重要）

1. **#3 预览绘制面板**：若用续接 / 逐帧语义替代 peak²，反向之前相机内容宽 423.14 → 409.60、越界 226.11 → 215.84 DIP；反向时相机必须再扩 ⇒ 缩放或上方预留中途跳变（像素可见）。若相机不扩，回弹会越出预览块（靠 `overflowTop` 区承接或被纹理裁掉）。
2. **#6 状态指示器 1.12 → 1.029**：胶囊预留宽 179.2 → 164.65（160 宽胶囊）；宽度弹簧过冲约 165 > 164.65 ⇒ 预留不再包住实际帧，逐帧扩窗或裁切；`status_indicator_tests.cpp:470` 有失败风险。
3. **#5 主栏 ×1.06 去除**：容量 −38~−49 DIP；从代码看主栏与面板仍被覆盖，属于"可接受的变小"候选，但需用户确认。
4. **#2 网格 → [0,peak]**：只有靠锚点一侧（向上弹层时为下边）变小 2.3 DIP，相机不读这一侧，桌面也不调用该函数 ⇒ 无实际风险。
5. **#4 More 用等比姿态近似**：某些 W/H 组合下高度近似偏小（例 W=150、H=80 时 −0.09~−0.18 DIP）⇒ 需要非等比支持。
6. **#7 compact 钳到 0.01**：每侧约 −0.02 DIP（100 DIP 弹窗），取整后偶发 1 px。

此外，**现状本身偏小**（不是统一引起的，但统一时会碰到）：#2（网格上界 peak）与 #4（peak）都**不覆盖**单次反向（peak²）。#4 靠 `viewportMargin` 夹住位置，#2 在反向时可能越出相机静态包络。多次在峰值处反向（peak³…）时，任何静态包络都覆盖不了。

---

## 7. design 要求的逐帧场景：现状与统一后的解析对照

| 场景 | #1 主栏 | #2 网格（预览图形/橡皮） | #3 peak² | #4 More | #5 ×1.06 | #6 状态指示器 | #7 粗细弹窗 |
|---|---|---|---|---|---|---|---|
| **中途反向** | 逐帧完整段，反向帧起覆盖到 peak²；统一后相同 | 现状静态上界 peak，**反向到 peak² 时越界**；统一为 [0,peak²] 可覆盖但常驻变大；逐帧则相机跳 | 现状恰好覆盖单次反向；静态迁移相同，逐帧迁移会跳 | 现状不覆盖（位置被 `viewportMargin` 夹住）；peak² 迁移会常驻变大 | 反向由完整段覆盖，×1.06 只是额外裕量 | appear 不可反向；Dismissing 中缩放 ≤1.0751，不在 reserve 内（现状与统一后相同） | Target 相同；Interaction 在回升段重新按住时现状偏小，统一后变大 |
| **父子联动** | 子弹层用"父区间 + 子区间"独立相加（保守） | 函数支持父级，但两个预览调用都不传；父子区间相同时网格 = 双线性角点，**完全相同** | 无子层 | 无 | 无 | 无 | 弹窗锚在面板上，父面板区间在 #1 中处理 |
| **换边** | 主栏宽关键帧 {EaseInCubic, EaseOutBack} 两段都计入；×1.06 因 `activeMiddleCurve` 是 Back 而生效 | 预览固定向上（`below=false`、`lockSide`），**不适用** | 同左（`:1041` 固定向上） | 预览 `side=false`，不适用 | 适用：[80, 393.41]×1.06 = 417.02 | 方向翻转由 `orientation_` 弹簧驱动，reserve 按当前方向计算 | 不适用 |
| **预览相机重置** | 不适用 | 静态 ⇒ `ResetCamera` 后结果与当前动画状态无关；若改逐帧，重置时刻会影响相机（不确定性） | 同左 | 同左（`reserveFor` 静态） | 不适用 | 不适用 | 不适用 |

`ResetCamera`：`Bar.ContentInstance.cpp:3015–3019`（清零 + snap）；尺寸档变化：`:3324–3328`；只增不减：`:3361`、`:3365`。

---

## 8. 与 design / prd 假设不一致之处（需主 Agent 或用户裁定）

1. design §1 表格中"橡皮弹层相位网格（预览 `:1556、1840` 也调用）"：实际上**只有**预览调用，`:1556` 是**图形**面板、`:1840` 是橡皮面板；桌面橡皮走逐帧 `Bounds()`。
2. design 写"`1.12` 是状态指示器的布局预留"：代码中它只流向 `OverflowBounds` → 窗口 viewport，没有参与布局（§4.6）。
3. prd D8"峰值缩放由曲线极值推导，不再手写常量"：曲线推导值（1.029）小于现有预留且不覆盖宽度弹簧过冲，直接执行会让预留变小（§4.6、§6）。
4. prd 验收"同一面板在桌面与预览上的包络相同"：桌面绘制面板用 #1 的独立区间 + 逐帧完整段，预览用 #3 的静态 peak² + 精确姿态，两者在算法和语义上都不同；在"#1 作为基准不变"的前提下无法相同。桌面 More（当前帧）与预览 More（静态 peak）同样不同。
5. design "`UiCurveSweep` 替代 peak²"：续接语义算不出未发生的反向，需要明确是"静态假设反向"还是"逐帧动态"（§3）。

---

## Files Found

| File Path | Description |
|---|---|
| `Inkeys/Inkeys/UI/UI3/UI3.Animation.cppm` | 曲线公式、`UiGetCurveExtrema`、`UiApplyCurveRange`、`UiValueClass::SetTar` |
| `Inkeys/Inkeys/UI/UI3/UI3.Animation.cpp` | `UiAdvanceAnimation(UiValueClass&)`、`ApplyAnimationCurve` |
| `Inkeys/Inkeys/UI/UI3/UI3.AnimationRange.cppm` | `UiPredictRange`、`UiResolveAnimationRange`、`UiResolveAnimatedRect` |
| `Inkeys/Inkeys/UI/UI3/UI3.PanelMotion.cppm` | `UiResolveSurfacePose`、`UiComposeSurfacePose`、`UiPanelMotion`、`UiResolvePanelFrame`（本会话新增，未跟踪） |
| `Inkeys/Inkeys/UI/Bar/Bar.EraserAttributeMotion.cppm` | `ResolveEraserPopupEnvelope` |
| `Inkeys/Inkeys/UI/Bar/Bar.ContentInstance.cpp` | 预览绘制 `Extent`（797–823）、图形 `Extent`（1550–1559）、橡皮 `Extent`（1835–1843）、相机（3307–3393）、`PositionContentMore`（95–） |
| `Inkeys/Inkeys/UI/Bar/Bar.RenderLoop.cpp` | `PredictMainBarAnimationEnvelope`（7870–8400）、粗细弹窗（8191–8367）、×1.06（9001–9010）、状态 overflow（9614–9615） |
| `Inkeys/Inkeys/UI/Bar/Bar.WindowGeometry.cppm` | 旧名别名（47–51）、`ResolveBarThicknessPreviewEnvelope`（94–125） |
| `Inkeys/Inkeys/UI/Bar/Bar.MainContent.cpp` | 主栏批次曲线（173–207）、More 目标（512–524）、主栏底板目标（450–510） |
| `Inkeys/Inkeys/UI/Bar/Bar.StatusIndicatorModel.cppm` | 常量（46–66）、曲线副本（85–91）、弹簧（158–183）、布局与 reserve（1160–1367） |
| `Inkeys/Inkeys/UI/Bar/Bar.StatusIndicator.cpp` | `OverflowBounds`（253–258） |
| `Inkeys/Inkeys/UI/Bar/Bar.Main.cpp`、`Bar.Layout.cppm`、`Bar.Metrics.cppm`、`UI3.Metrics.cppm`、`UI3.Material.cppm`、`UI3.Envelope.cppm` | 尺寸常量（绘制 370×185 / 60×30，图形 335×100 / 60，More 60×30、间距 12、内边距 5，阴影 8，AA 3） |
| `InkeysHeadlessTests/animation_tests.cpp` | `TestPredictRange`（129–147） |
| `InkeysHeadlessTests/eraser_attribute_tests.cpp` | 面板动效过冲与父子姿态（354–401），数值例取自 369 行的夹具 |
| `InkeysHeadlessTests/status_indicator_tests.cpp` | 331、432–471、1146 |
| `Inkeys/Inkeys/UI/Bar/Bar.EraserAttribute.Test.cpp` | 桌面橡皮过冲（2370–2390、2463–2481、2515） |
| `Inkeys/Inkeys/UI/Bar/Bar.Host.Test.cpp` | 预览包络（1962、2345、2442）、More 反向帧（2886–2903）、replica（2907–2990）、箭头不可点（2155） |

## Related Specs

- `.trellis/spec/native-desktop/settings-component-editor.md:43–45`：预览相机合同（静态包络含回弹峰值与阴影、只增不减、`ResetCamera`、越界绘制）；`:120`、`:123`：相关测试名；`:137`：禁止"用正在动画的宽度或 More 进度适配相机"——直接约束 #3/#4 不能改成逐帧语义。
- `.trellis/spec/native-desktop/rendering-and-ui.md:742–745`：窗口包络合同（首帧保守扫掠包络、居中吸底同相收紧、粗细弹窗预留规则）。

## Caveats / Not Found

- 预览绘制面板例子中的锚点 x=−75 是按默认 A1 第 2 列（2×2 按钮、列宽 75）推算的，**未在运行时核实**；More 按钮默认是否为 twoTwo 也未核实，所以两种都列了。
- 状态指示器中"宽度弹簧过冲是否真会让 `status_indicator_tests:470` 失败"是解析推断，**未运行测试**。
- 未找到直接钉住 `ResolveBarThicknessPreviewEnvelope` 数值、横向容量数值或 `ResolveEraserPopupEnvelope` 数值的测试；检索基于 grep，可能不完整。
- 207.5（横向容量常量）的来源未核实。
- 设计中的 `UiCurveSweep` / `UiPredictProgressRange` / `UiPanelEnvelope` 尚不存在，"统一后"的数值是按 design 描述的语义推算出的几种可能实现，不是实际代码的输出。
- 逐帧对照（design 要求的"另做逐帧对照"）在这里只做了解析分析，没有运行时采样；需要在迁移前用实际帧序列补测（尤其是 #3 的中途反向）。
