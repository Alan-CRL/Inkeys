# Research: 抬笔尾段修正现状与上游核查（C2.4 规划起点）

- Date: 2026-12-01
- Baseline: `refactoring/draw`，HEAD `29e3718c`
- 性质：只读代码阅读 + 只读 `gh api` 查询；未构建、未回放、未实机。标注“推断”的条目均未验证。

## 1. 上游 ink-stroke-modeler 是否有新修复

2026-12-01 用 `gh api repos/google/ink-stroke-modeler/commits` 查询：`main` 仍是 `f2388813`（2026-08-02，Add a Bazel lockfile），与 2026-10-12 那次调查时相同。

本地运行源码的上游基线是 `2cd45e86`（2025-08-27，Estimate angular traversal more consistently，见 `Inkeys/additional/ink_stroke_modeler/README.md`）。该提交之后上游只有 9 个提交，标题全部是 Bazel/CI、版权声明、README、删除未用变量，没有算法改动。

结论：上游没有新版本可用来解决本问题，10-12 的结论不变（详见归档任务 `archive/2026-10/10-12-draw3-curved-pen-up-research/research/upstream-status-and-diff.md`）。上游 README 仍写 Google Ink 已迁到另一套平滑实现，那是另一个库、另一套接口，不是补丁。

## 2. 当前修正链路（代码事实）

入口：`Draw3.StrokeGeometry.cpp` 的 `FinalizeStoredStroke`（约 915 行）。只在抬笔定稿时、对 `realPoints` 的副本执行，活动笔迹不回写。

1. `FitCompletedPenGeometry`（约 781 行）取尾窗：抬笔前 160 ms 内的模型点（最多 512 点），原始输入取抬笔前 80 ms（最多 64 点）。
2. 调本地扩展 `ReconstructAdaptiveTerminalTail`（`Inkeys/additional/ink_stroke_modeler/terminal_tail_reconstructor.cc` 约 1137 行）。
3. 通过后再做：来源映射检查、L1 内笔宽公切线检查、与稳定前缀的相交检查，然后走原有笔锋 taper 与公切线。

`ReconstructAdaptiveTerminalTail` 的判定与求解：

| 环节 | 现行做法 | 位置 |
|---|---|---|
| 触发 | 只在末端 35% 弧长内找一个方向突变顶点，角度须大于 20°（`activation_angle`）；向前只合并近似共线（小于 4°）的末边 | 1179–1190 |
| 可见性 | 抬笔回拉向量相对入射方向的横向距离须不小于 `visibility_distance`（`clamp(直径×0.1, 0.5, 1)` 像素） | 1215–1221 |
| 原始输入支持 | 原始折线与模型尾段吻合则不改 | 1192–1224 |
| 修改范围 | 初值 `max(6, 突变段长×4)`；有可信原始点提示时再加长；拟合被拒则 ×1.6 扩窗，最多 8 次，最后一次直接用整个尾窗 | 1227–1294 |
| 曲线 | 从入口点到真实 Up 的**单条三次贝塞尔**；入口位置固定、入口方向取 `ref[start-1]→ref[start]` 的弦方向；P1 只沿入口方向滑动，P2 自由，对入口到可靠点之间的模型点做最小二乘 | `RunLocal` 680 起 |
| 发布检查 | 曲率（按可见横向量归一）、总转角、反曲、抄近路、相邻反向重叠、自交；任一不过则扩窗重试或拒绝 | `SampleAdaptive` 503 起 |
| 改动起点 | 通过后，入口点之后的所有点都换成曲线采样点（`changed_begin = start + 1`） | 514 |

## 3. 三个现象对应的可疑环节（推断，待回放验证）

1. **交接点转折过大**：入口只保证位置和方向连续，方向还是用最后一条弦估的，曲率不连续；原轨迹在入口处是弧线，而一条三次贝塞尔从这里起要同时满足到达 Up，入口附近容易出现“弧线突然变直/变向”的观感。
2. **改动太长**：范围不是按“需要多少”求的，而是“拒绝就扩窗”；一旦第一档没过，会按 1.6 倍逐级放大直到整个 160 ms 尾窗，并且窗内全部点都被替换，没有“只在末端混合、越靠前改得越少”的渐变。
3. **小折线残留**：触发条件较窄（35% 弧长、20°、可见横向量 0.5–1 像素、原始输入支持即不改）；另外任何一项发布检查失败且扩窗用尽时整笔保持原样。哪一条是主因要看实际日志的 `decision/reason`。

## 4. “墨迹在真实笔迹外侧”的初步核对（解析估算，未回放）

位置模型是弹簧-阻尼：加速度 = (锚点 − 位置)/`spring_mass_constant` − `drag`×速度。产品参数 `11/32400` 与 `72`，对应固有角频率约 54.3 rad/s、阻尼比约 0.663（与 10-12 调查一致）。

匀速圆周（角速度 ω = 速度/半径）稳态下：

- 径向增益在 ω/ωn 小于约 0.5 时略大于 1，但幅度很小（峰值约 +0.7%，半径 100 像素只偏外约 0.7 像素）；更快更急的圈增益小于 1，是**向内收缩**（上游“loop contraction”名字的来历）。
- 相位滞后明显：ω/ωn = 0.28（例如 1500 像素/秒、半径 100 像素）时滞后约 22°，即笔尖沿弧落后约 38 像素。

所以按这个估算，稳态下“外偏”量很小，更大的量来自：转弯**进入瞬间**的惯性外冲（瞬态），以及抬笔时笔尖还落后一段弧、随后被拉向静止的 Up 点而走近似弦线。这与“外侧的平滑笔迹立即以折线抬起”的现象相容，但各部分占比没有数据。

待验证方式：C2.3 时已把真实 modeler 编成临时 DLL 用 Python 回放（当时放在 `%TEMP%\inkeys-c23\mdl\`，是否还在未确认），可用同样办法回放“匀速圆弧中途抬笔”，同时输出原始输入、模型点、抬笔追加段，直接量外偏与滞后。

## 5. 调试着色现状

`Draw3.StrokeGeometry.cpp:36` 的 `kDebugCompletedTailVisibility` 是编译期常量，当前为 `false`。置为 `true` 时，`FinalizeStoredStroke` 把实际发布且位置改变的起始段索引交给 `InkStroke`（瞬态字段，不进文档格式），`DrawStoredStroke`（约 1230 行）把该段之后的 RGB 取反。只标“已修改”的段，不标“检测到但被拒绝/未触发”的情况。

另有环境变量 `INKEYS_DRAW3_TAIL_TRACE=1` 的尾段记录（写到进程 TEMP 的 `Inkeys-Draw3-tail-<pid>.log`，含 `decision/reason`、尾窗模型点、原始点、定稿点），可用于离线回放。

## 6. 既有约束（来自 `.trellis/spec/native/terminal-tail-reconstruction.md`）

- 13 个上游运行源文件与 18 个头文件保持逐字节一致，修正逻辑只在本地扩展 `terminal_tail_reconstructor.*` 与 Draw3 调用方。
- 真实 Up 点为硬终点；活动 `realPoints` 与 `committedIndex` 不回写；失败原子保留原样。
- 工作量有硬上限（点数、匹配、检查、细分深度）。
- 现有回归：真实 8 笔、2484 日志第 55 笔、33568 日志 26 笔等，输出须保持或有意更新。
