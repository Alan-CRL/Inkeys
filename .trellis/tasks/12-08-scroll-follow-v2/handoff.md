# 交接说明：滚动跟随第二版

写于 2026-12-08，2026-12-09 实现完成后更新了第 1、2、8 节，供对话压缩后或新会话接手。工作目录 `D:\Project\Inkeys\Repo\Inkeys-draw`，分支 feature/move，基线提交 `dffe05d7`。

## 0. 暂停说明（2026-12-09）

用户决定到此暂停：实机效果基本满足要求，当前分支 feature/move 之后会由用户合入 dev，这条线日后再重启继续开发。合并由用户自己做；本轮没有推送。

重启时从这里接手：

- 提交：`c13bb4da`（代码、测试、四份规范）、`d86777c7`（任务记录）、`48e9271e`（归档 A、C、D、E）以及记录本节的这一次提交。
- 仍然开启的任务就是待办清单：B 的 `research/review.md`“实屏验证”一节（资源计数一项、另外两种后端的实屏运行），F 的 `research/results.md`（设备与真实应用验证、需要用户决定的事）。父任务等这两个收掉再归档。
- 合入 dev 之后若代码有变动，先跑 `InkeysHeadlessTests --no-window` 和 `Inkeys.exe --scroll-follow-protocol-test` 确认没有退化，再跑 `--visual-target-v2-only`（它的退出码取决于必须成立的条件）。
- 下一步的产品方向见第 1 节末尾：视觉跟随作为辅助，配合浏览器插件与 Word COM 的精确坐标做纠偏。那部分还没有任务，重启时先做需求与设计。
- 评测用的脚本和独立构建在 `Build/ScrollFollow/` 下，这个目录被 git 忽略、不随仓库走；需要的几份已经复制在各任务的 `research/` 里（`build_target_o2.cmd`、`evald.py`、探针源码）。

## 1. 现在到哪了（2026-12-09 更新）

用户在 12-09 凌晨批准开工 A–F，并要求每个部分让 Codex 审核（gpt-6.2-sol，High，默认服务等级；Astra 与 fast 不可用）。开窗测试“随时可以跑，遇到锁屏就记为待验并继续”。**没有授权提交或推送，全部改动都在工作区。**

各子任务的状态：

| 子任务 | 实现 | Codex 审查 | 验证 |
| --- | --- | --- | --- |
| A 评测基线 | 完成 | 一轮 | 通过 |
| B 取帧管线 | 完成 | 两轮＋收尾轮 | 定向测试通过；实屏测试跑到 20 轮启停，最后一项未过，见下 |
| C Tracker | 完成 | 与 D 合并两轮＋收尾轮 | 通过；有未达标项，见 C 的 `research/results.md` |
| D 丢失与重定位 | 完成 | 同上 | 通过；有未验证项，见 D 的 `research/results.md`、`review.md` |
| E 运动模型 | 完成 | 一轮＋收尾轮 | 定向测试与复算通过；实机观感未验证 |
| F 设备验证与收尾 | 只做了不需要人在场的部分 | 收尾轮 | 见 F 的 `research/results.md` |

Trellis 状态：A、C、D、E 已于 2026-12-09 归档（在 `.trellis/tasks/archive/2026-12/` 下）；B 是 in_progress；F 与父任务没有执行过 `task.py start`，仍是 planning。下文提到 A、C、D、E 的 `research/` 时，路径都在归档目录里。

用户实机结果（2026-12-09，提交 `c13bb4da` 之后）：整体效果基本满足要求，当前架构基本满意，现阶段基本没有问题。据此 A、C、D、E 归档。B、F 和父任务保持开启：

- B 留着一项没查清：实屏取帧测试 20 轮启停后的资源计数（USER 在 60 与 61 之间来回），以及强制回读、强制 1:1 回调两种后端的实屏运行。
- F 是设备与真实应用验证的清单，大部分还没做（内屏、x64、Win10、延迟分布、长时间运行）。

用户同时说明了定位（2026-12-09）：视觉滚动跟随暂时不作为独立的“自由移动”功能开放，而是辅助。未来会开放浏览器插件和 Word COM，由它们用精确坐标驱动画布移动；它们在极端场景可能不准，视觉后端全程辅助并纠正，防止漂移。届时要新做的是两个来源的融合规则、时间对齐、单位换算，以及给 Tracker 一个可选的外部预测位移；现在不动。

最终一次回归（收尾轮修改之后的构建）：

- 完整解决方案 Debug | ARM64 构建通过。
- `--visual-target-only`（28 例）、`--scroll-follow-debug-only`、`--freeze-capture-only`、`--scroll-follow-only`、`Inkeys.exe --scroll-follow-protocol-test`、`--scroll-follow-persistence-test` 通过。
- /O2 评测：28 例通过；第二版场景组必须成立的条件 0 违反。摘要在 D 的 `research/eval_d4_periodic_continuity.txt`。
- `--visual-motion-tracker-only`：failures=0（收尾轮两处小改之前的构建）。
- `--no-window` 全量：通过（退出码 0，无 FAIL；含 Tracker 矩阵与 28 例）。在“周期内容改回靠连续性跟”之后的最终构建上重跑过，同样通过。

四项目标的结论：

| 目标 | 结论 |
| --- | --- |
| 帧率 | 取帧：外接 1920×1080@75 上产品进程实测交付 59.4 帧/秒（Debug、不含 Tracker）；内屏 2880×1920@60 上只有独立探针的数字（55–58 Hz）。出结果频率（连上 Tracker）没有实测；离线评测里原尺寸有先验的帧中位约 30–60 毫秒，即大约 15–30 次/秒，没有达到 60 |
| 跟手 | 运动模型已接入，复算里匀速偏差约 0（原来 40–160 像素）。测量到呈现的延迟分布、实机观感都没有量 |
| 丢失恢复 | 离线评测：极快滚动后回到丢失点、回到途中较早的一处，都在返回后第 2 帧恢复，错误提交 0。真实桌面没有验证 |
| 复杂场景 | 视频区、固定元素多：60 Hz 两种尺寸达标，10 Hz 的视频区两例在原尺寸下正确帧 79% 与 91%。白文档少字：原尺寸 60 Hz 达标（200/200），10 Hz 与 960×540@60 Hz 不达标。旧 28 例无退化。错误提交为 0，循环正文场景除外 |
| 回退 | 回调不可用时改用回读的代码路径有假后端测试；没有在回调真的不可用的设备上跑过 |

## 2. 接下来做什么

1. 等用户看过结果。需要用户决定的事列在 F 的 `research/results.md` 末尾：运动模型的观感；实屏测试的资源计数一项；是否提交。纯周期内容一项用户已决定：靠连续性跟。
2. 机器空闲时重跑实屏测试（每条都会短暂出现全屏测试窗口，不要在用户使用机器时反复跑）：

```
set INKEYS_SCROLL_FOLLOW_CAPTURE_EXPECT=CallbackHalf
Inkeys.exe --freeze-capture-live-test

set INKEYS_SCROLL_FOLLOW_CAPTURE_BACKEND=callback
set INKEYS_SCROLL_FOLLOW_CAPTURE_EXPECT=Callback
Inkeys.exe --freeze-capture-live-test

set INKEYS_SCROLL_FOLLOW_CAPTURE_BACKEND=readback
set INKEYS_SCROLL_FOLLOW_CAPTURE_EXPECT=Readback
Inkeys.exe --freeze-capture-live-test
```

   先跑回读那一条：它若也出现 USER 计数来回 ±1，就与回调后端无关。
3. F 里剩下的项都要设备或人在场：内屏、x64、Win10、真实应用、输入方式、延迟分布、长时间运行。
4. 提交须用户明确授权。提交信息不加任何 AI 署名；签名失败就停下报告，不绕过。

## 3. 用户在本轮定下的事

需求原话在父任务 `prd.md` 的“用户原始需求”。结论在同文件的“已裁定”表。要点：

- 留在 Mag。用户明确不想放弃 Mag，担心桌面复制加自身遮罩会遮掉太多线索。取帧用缩放回调，PrintWindow 作回退。
- 不用 `WDA_EXCLUDEFROMCAPTURE`，不用桌面复制，不用 WGC 抓目标窗口。
- 不用输入信号（滚轮、触摸）做预测。
- 丢失期间墨迹保持原位，不提示，不设时限，采集降到 10 Hz。
- 区域小时照常跟随，不加面积规则。
- 验收数字由 Claude 在 A 的基线出来后定，并报告用户。
- 60 FPS 是期望，不是硬指标。

唯一仍要当场找用户的情况：B 第一步实测出的采集频率上限低于 30 Hz。

用户的工作方式（本轮再次体现）：

- 认可方案不等于批准实现。规划阶段只写文档；为调查做的临时探针可以，但产物要清理。
- 会弹窗的运行先问，不成批重复。本轮的三次开窗探针，第一、二次有明确同意，第三次（跨线程）是我依据前面的同意直接跑的，事后已告知。以后每次开窗仍应先问。
- 先量现有路径，再提替换。我第一轮没量 Mag 的上限就倾向桌面复制，被用户质疑后才去量，结果 Mag 完全够用。
- 用户可见文字用简体中文。

## 4. 代码里的关键位置

| 内容 | 位置 |
| --- | --- |
| 取帧后端：设源、重绘、PrintWindow、预热 | `Inkeys/IdtMagnification.cpp:273` `FreezeCaptureBackend`；`Update` 在 `:287`，`Read` 在 `:302` |
| 排除列表每轮重建 | `Inkeys/IdtMagnification.cpp:188` `SubmitFilter` |
| 测试里已有的回调写法（直通加计数） | `Inkeys/IdtMagnification.cpp:858` `ProbeScalingCallback` |
| 采集调度状态机与常量 | `Inkeys/Inkeys/Graphics/FreezeCapture.cpp:13`（50 ms 周期、10 ms 等待、800 ms 首帧）、`:242` `Pump` |
| 采集回调里同步跑 Tracker | `Inkeys/Inkeys/Business/ScrollFollow.cpp:195` `Frame()` |
| 业务状态机，暂停即停采集 | `ScrollFollow.cpp:360` `Tick()`，`:455` |
| 控制线程 16 ms 一拍 | `ScrollFollow.cpp:334` |
| Tracker 主流程 | `Inkeys/Inkeys/CV/VisualMotionTracker.cpp:1092` `Measure`，`:1404` `Process` |
| 恢复窗 1 秒或 24 帧后暂停 | `VisualMotionTracker.cpp:1025`、`:1419` |
| 区域函数（按像素变化外接矩形） | `VisualMotionTracker.cpp:921` `SupportedRegion` |
| 只保留一张旧关键帧 | `VisualMotionTracker.cpp:1514` |
| Draw3 应用跟随目标 | `Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:31189` `applyFollowTarget` |
| 视口提交与 L2 搬移（与白板共用） | `Draw3.DrawingController.cpp:30324` `beginViewportRefresh` |
| 跟随通道协议 | `Inkeys/Inkeys/Drawing/Draw3/Draw3.ScrollFollow.h` |
| 评测夹具 | `InkeysHeadlessTests/visual_target_tests.cpp`；命令行分发在 `animation_tests.cpp:1766` 起 |
| 窗口线程分组 | `Inkeys/Inkeys/Window/Window.cpp:77` `UsesSettingThread`；Mag 窗口属于 Overlay 组，与 Drawpad、主栏同一线程 |

Tracker 算法自 `c97fad15`（10-24）以来没有改过。

现有规范：`.trellis/spec/native-desktop/scroll-follow-capture.md`、`scroll-follow-tracking.md`、`scroll-follow-product.md`、`scroll-follow-debug-window.md`。第二版会改变其中几条（不登记回调、不加 CV 线程、超时锁存暂停且不重定位），清单在父任务 `design.md` 第 8 节。规范在对应子任务验收后才改。

## 5. 探针得到的事实

全部在外接 1920×1080、60 Hz 主屏上测得，机器是 Snapdragon X Elite、Adreno X1-85、Windows 11 build 26300，探针为 /O2。**内屏 2880×1920 没有测。**

| 事实 | 数字 |
| --- | --- |
| 桌面复制交付帧率与读回 | 58 FPS；整帧读回约 1 ms（仅作参照，不采用） |
| Mag 只设源、不取像素 | 约 67 次/秒，中位 15.5 ms |
| 缩放回调取像素 | 约 56–75 次/秒；回调内拷贝 0.6–0.8 ms |
| 设源后直接 PrintWindow | 约 17 FPS |
| 产品现有顺序（设源、重绘、等 10 ms、PrintWindow） | 约 79 ms 一帧 |
| 回调整帧与 PrintWindow 逐像素比较 | 4 次均 0 个不同像素 |
| 回调在哪个线程 | Mag 窗口所属线程；设源返回时已完成 |
| 跨线程登记与注销回调 | 可以 |
| 倍率 0.5、0.25 | 支持，回调直接给缩小后的整屏图 |
| 同步重绘与 10 ms 等待 | 对画面新鲜度没有贡献 |
| PrintWindow 耗时与窗口大小 | 1080p 下基本无关，只抓一小块不提速 |
| BitBlt 子窗口、`DwmGetDxSharedSurface` | 拿不到当前画面，不可用 |
| WGC 抓 Mag Host（关边框） | 可用，设源到像素进内存约 31 ms |
| 排除列表 | 必须在目标窗口显示之后提交才生效 |

10 月留下的产品实测（Debug | ARM64，内屏）：Update 46.9 ms（其中重绘 34.5）、PrintWindow 60.7 ms、像素整理 29.5 ms（Debug 的逐像素循环）、Tracker 粗匹配 98 ms 加验证 118 ms；锁定后 2.57 Hz，静止未锁定 7.5 Hz。Tracker 单独 /O2、原尺寸输入：中位 227 ms。

由探针引出的设计约束：设源一次约 15–18 ms，期间 Mag 窗口所属线程被占用，而它也是 Drawpad、主栏窗口的所属线程。采集不能零间隔连打。B 的第一步就是量这个线程的消息延迟。

## 6. 设计的骨架

- 三个各自独立节拍的环节：采集（原 MagnifierThread）→ 最新帧单槽 → 追踪（新线程）→ 测量 → 运动模型（控制线程）→ `Follow::Channel` → Draw3（不变）。
- Tracker 分两条路：有运动先验的帧走轻量路径、少量线索即可；无先验的帧保留现有严格条件。旧的 6、10、20 Hz 场景落在无先验路径上，直接当回归门。
- 四类证据（支持、固定、变异、中立）；区域从支持格出发、穿过中立格、遇固定格停下。
- 普通失配进入可恢复的 `Lost`，`Paused` 只留给严重故障；关键帧圈上限 16 张；重定位要连续两帧一致。
- 桌面跟随与白板平移共用同一条渲染路径，见 `research/05-canvas-move-path.md`。一个待核实的差异：“是否正在移动”的信号不含跟随，每帧发布后会每帧触发一次“转入静止”，归入 E。

C、D、E 的设计是方向性的，参数都是起始值。A 的基线出来后先修订 C 的设计，再实现。

## 7. 环境上踩过的坑

- **Bash heredoc 会把 Tab 变成空格。** 给含 Tab 的源码打补丁时，匹配会失败且 `str.replace` 不报错。做法：用 Edit 工具直接改；或用 Write 工具写一个脚本文件再执行。
- **`learn.microsoft.com` 抓取被拦。** 接口的引入版本可以查本机 SDK 头文件：`C:\Program Files (x86)\Windows Kits\10\Include\10.0.26100.0\`。
- **探针构建**：`call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" arm64` 后用 `cl /std:c++20 /O2 /EHsc /DNOMINMAX`；从 Bash 调用批处理要写成 `cmd //c ".\\x.cmd"`。用到 WinRT 时加 `windowsapp.lib`。脚本样例在 `research/probes/build_*.cmd`。路径里的版本号是本机实际安装，换机器要用 vswhere 重新定位。
- **`Build/` 被 git 忽略。** 探针在 `Build/ScrollFollow/` 下编译运行，跑完把源码和日志拷进任务的 `research/probes/`，再删掉临时产物。
- **当前主屏不是内屏。** 系统报告的主屏是外接 1920×1080（125% 缩放）。探针已声明每显示器 DPI 感知，用的是物理像素。
- **Debug 产品的耗时不能当性能结论。** 耗时一律用 /O2 独立构建量。
- **建子任务用 `--no-start`**，否则会话的当前任务会被切到新子任务。目前当前任务指向父任务。
- **`Draw3.ProductLiveTest.inl` 实屏夹具被宏关闭**，12-08 合并后没有移植。`--freeze-capture-live-test` 仍可用。
- 任务文档用 LF 即可（仓库 `core.autocrlf=true`）；源码必须保持 UTF-8 BOM 与 CRLF。
- Trellis 里的开发者名是 `codex`，这是既有配置，不代表由 Codex 执行。

## 8. 还没做、还没验证的（2026-12-09 更新）

已经有答案的（调查阶段留下的问题）：

- 登记回调期间普通定格是否正常：实屏测试里采集结束后的还原与随后的定格交接通过。
- Mag 窗口所属线程在采集运行时的消息延迟：探针量过，见 B 的 `research/owner-thread-latency.md`。
- 回调后端的首帧：照样只预热不交付。
- Mag 的 0.5 倍缩小：比例精确为 2，缩放核在色块边界上不是严格的 2×2 均值。

仍然没有做的，完整清单在 F 的 `research/results.md`，要点：

- 实屏测试整体通过；强制回读、强制 1:1 回调在实屏上的运行；内屏上修复后的实屏运行。
- x64、Win10 上回调是否触发。
- 真实应用、各种输入方式、延迟分布、30 分钟运行。
- E 的实机观感；发布频率提高后绘制线程一侧的开销（设计里的 5a 步）。
- D 的“丢失期间采集降到 10 Hz”；丢失到恢复的墙上时间；关键帧圈内存。
- 调试窗口的新增显示；产品设置里运动模型开关的入口。
- `--visual-target-v2-only` 没有纳入 `--no-window`（Debug 下耗时长）。

已知限制（不是待办，是现在的行为）：

- 纯周期内容靠连续性跟（用户决定）；滚动一跳、速度变化接近整数个周期时会接错且无从察觉。
- 白文档少字在低帧率和小输入下不达标。
- 循环正文上的极快滚动有错误提交。
- 两处相似内容里，正确的那一处不在关键帧圈里时会按错的一处恢复。
- 运动模型急停过冲约 30 像素；等间隔跳动会被外推。

## 9. 文件

父任务 `.trellis/tasks/12-08-scroll-follow-v2/`：

- `prd.md` 需求、约束、已裁定、任务树
- `design.md` 整体设计；`implement.md` 顺序、门、验证方式
- `research/01-current-pipeline-cost.md` 现状耗时
- `research/02-capture-backends.md` 取帧后端对比（含被否决的桌面复制与 WGC，留作记录）
- `research/03-tracker-directions.md` 算法方向
- `research/04-mag-capture-probe.md` 三轮 Mag 探针结果
- `research/05-canvas-move-path.md` 与白板平移的关系
- `research/probes/` 探针源码、构建脚本、日志

子任务：`12-08-sfv2-a-eval-baseline`、`-b-capture-pipeline`、`-c-tracker`、`-d-lost-recovery`、`-e-motion-model`、`-f-device-validation`，各有 `prd.md`、`design.md`（F 没有）、`implement.md` 和两份上下文清单。

初版的记录在 `10-21-scroll-follow-v1` 任务树和 `10-23-scroll-follow-visual-tracking`，其中 `research/delivery.md`、`validation.md` 有完整的实测与失败历史。
