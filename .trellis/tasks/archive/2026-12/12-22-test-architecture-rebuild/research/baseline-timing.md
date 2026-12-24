# 耗时实测（2026-12-22，本机 12 核 ARM64，15.6 GB 内存）

**环境说明**：系统日志显示 22:42 起机器进入熄屏待机，会话处于锁屏，本文全部数据都在这种状态下取得。各组之间状态相同，可以互相比较；绝对值需在正常使用状态下复核。

测法：不改源码，外部采样器每 50 ms 读取主线程调用栈，按测试函数汇总。采样时机器上另有 VS 与其他进程，数值用于看分布，不作为性能指标。

## 1. `InkeysHeadlessTests.exe --no-window`（Debug）

- 二进制：22:08 在 `feature/hotkeys` 上构建，不是 HEAD（72f31250）。该次有 1 条失败（`[SettingSessionState] opening state is resolved before titlebar items…`），断言文字在 HEAD 中已不存在；HEAD 重建后全部通过，见下。
- 总时长 473 秒，单进程、主线程串行。

| 组 | 秒 | 占比 |
| --- | ---: | ---: |
| `RunSettingDesignTests` | 361 | 76% |
| `RunSpeedEraserTests` | 62 | 13% |
| `RunStatusIndicatorTests` | 12 | 3% |
| `RunStartupPreviewStateTests` | 9 | 2% |
| `RunDraw3ShapeRecognitionTests` | 8 | 2% |
| 其余约 70 组合计 | 约 21 | 4% |

- `RunSettingDesignTests` 内部：主页 WARP 探针 135 秒，其中性能基准 `Benchmark`、`BenchmarkFixedSubmission` 共 104 秒；`CheckHomeFeedbackContent` 56 秒；`CheckHomeBrandDesign` 37 秒；`CheckPalmEraserPage` 33 秒；`CheckCursorPageControls` 23 秒。
- 编译器插桩（`/JMC` 的 `__CheckForDebuggerJustMyCode`、`/RTC1` 的 `_RTC_*`）直接占 191 秒，即 40%。

### 同一份测试开优化、无插桩（Release，`/O2`，关闭 LTCG，HEAD 72f31250）

- 全部通过，HEAD 在无窗口全量上是绿的。总时长 177 秒，是 Debug 的 37%，没有改任何用例。
- 其中主页性能基准 107 秒，几乎全是等待帧完成；去掉后剩约 70 秒，仍是单进程串行。
- `RunSpeedEraserTests` 62 → 5.5 秒；`RunStatusIndicatorTests` 12 → 1.2 秒；`CheckHomeFeedbackContent` 56 → 13 秒。
- 全新构建该工程 460 秒（限 4 个编译进程，与其他负载并行），链接 7 秒。

## 2. 产品自检（Debug，`feature/hotkeys` 二进制）

隐藏桌面三个并行，67 项累计 2512 秒（串行时长之和），36 项不到 1 秒，52 项不到 10 秒。

| 用例 | 秒 | CPU 秒 | 主要去处 |
| --- | ---: | ---: | --- |
| `--ui3-shape-editor-test` | 743 | 536 | `ShapeEditorSurface::Advance` 491 秒 |
| `--ui3-geometry-attribute-test` | 445 | 313 | 单个 lambda 288 秒；169 万次检查 |
| `--ui3-attribute-dirty-test` | 209 | 189 | |
| `--ui3-host-offscreen-test` | 205 | 168 | `CheckMatchingDrawPanel` 63 秒、`RunScene` 62 秒 |
| `--bar-eraser-offscreen-test` | 198 | 81 | |
| `--ui3-bottom-dock-transition-test` | 185 | 133 | |
| `--ui3-workspace-centering-test` | 184 | 166 | |
| `--draw3-eraser-hidden-test` | 119 | 20 | 主要在等真实时间 |
| `--draw3-hidden-test` | 17 | 5 | 约九成在等真实时间 |

### 隐藏桌面的适用边界

| 用例 | 隐藏桌面 | 普通桌面 |
| --- | --- | --- |
| `--draw3-pan-scroll-swapchain-test` | 失败，单独复跑仍失败；`Present1` 返回 `0x087A0001`（`DXGI_STATUS_OCCLUDED`） | 通过 |
| `--draw3-haptic-trace-test` | 失败；白板呈现器 `0x80004005` | 通过 |
| `--draw3-environment-retarget-test` | 失败 | 通过 |
| `--draw3-layers-test` | 失败 | 通过 |
| `--draw3-whiteboard-window-test` | 失败 | 未跑，会抢前台，需用户允许 |
| 其余 62 项 | 通过 | |

- 结论：非活动桌面不会被合成，真实交换链在上面拿不到正常的呈现结果。只需要窗口与消息的用例可以放隐藏桌面，需要真实呈现的必须留在用户桌面。
- `--bar-eraser-offscreen-test` 用 `feature/hotkeys` 二进制时有 45 条“点阵预览”断言失败，用 HEAD 二进制在隐藏桌面上通过，与桌面无关，因此计入通过。
- 前四项在普通桌面上，机器确认处于锁屏时（23:35，HEAD 优化版）复跑仍全部通过。
- 两次运行记录到的前台切换次数都是 0，但当时会话已锁屏，不能证明它们在用户使用电脑时不抢前台，需在解锁状态下复核。

### 开优化、带测试代码的产品（Release，`/O2`，关闭 LTCG，HEAD 72f31250）

- 从头构建 772 秒（限 5 个编译进程，内存紧张时与其他任务并行）。
- 62 项（不含 4 项需要真实呈现的和白板窗口）隐藏桌面 7 个并行：**总时长 157 秒**；各项时长之和 839 秒。同范围在 Debug 下串行约 42 分钟。
- 总时长由最长单项决定（`--ui3-shape-editor-test` 157 秒）。

| 用例 | Debug 秒 | 优化后秒 |
| --- | ---: | ---: |
| `--ui3-shape-editor-test` | 743 | 157 |
| `--draw3-eraser-hidden-test` | 119 | 109（主要在等真实时间） |
| `--ui3-geometry-attribute-test` | 446 | 103 |
| `--ui3-host-offscreen-test` | 205 | 93 |
| `--ui3-idle-capacity-test` | 分支版本不同，不可比 | 83 |
| `--ui3-workspace-centering-test` | 184 | 57 |
| `--ui3-attribute-dirty-test` | 209 | 49（失败，`exit 9`，见下） |
| `--bar-eraser-offscreen-test` | 198 | 48 |
| `--ui3-bottom-dock-transition-test` | 185 | 46 |

- `--ui3-attribute-dirty-test` 三次运行都返回 `9`。标准输出没有说明原因；真正的明细在 `Build/ARM64/<配置>/Build/ui3-attribute-dirty/results.log`，日志里也没有提示这个路径：
  - `n.anim.geometry.item0.release`：整窗被替换（`replaced=1 reasons=4`）。
  - `n.anim.geometry.item57.press`、`n.anim.geometry.item57.release`：呈现过，但脏区为空。
  - 以往记录把 `exit 9` 当作“重跑即可”的偶发，优化版三次相同，不能再按偶发处理。
  - HEAD 的 Debug 版跑一次通过（214 秒，动画帧 206，未通过步骤 0）；优化版动画帧 158。说明该用例的结果随运行速度变化：可能是用例按 Debug 速度写的假设，也可能是只在优化后才出现的产品问题。发布版同样是优化构建，所以要查清，不能直接放宽断言。
- `--draw3-hidden-test` 稳定失败 1 条：`same-position Up preserves settled endpoint, radius and point count`，单独复跑两次相同。HEAD 的 Debug 构建在隐藏桌面和普通桌面上也都失败同一条，因此是 HEAD 已有的失败，与优化、隐藏桌面无关；`feature/hotkeys` 的程序能通过。只登记，不在本任务修复。

## 3. Catch2 3.14.0（ARM64，MSVC 14.44 或 14.52，由 vcvars 默认选择）

- 编译 Catch2 本体 26 秒（一次性）；单个测试文件约 5 秒（当时机器满载）。
- 100 万次 `CHECK`：`/O2` 0.029 秒；`/Od /JMC /RTC1` 0.174 秒。

## 4. 构建耗时（Debug|ARM64，HEAD，8 个编译进程）

只改文件时间戳后构建整个解决方案。“重编单元”按编译输出行计数，模块接口单元可能计两次。

| 场景 | 秒 | 重编单元 |
| --- | ---: | ---: |
| 从 `feature/hotkeys` 切到 HEAD（接近全量） | 337 | 450 |
| 无改动 | 5.8 | 0 |
| 改一个测试文件，只构建测试工程 | 8.9 | 2 |
| 改一个测试文件 | 11.1 | 2 |
| 改一个实现文件 `UI3.Progress.cpp` | 17.8 | 4（产品、测试各编一次） |
| 改 `Draw3.DrawingController.cpp`（4 万行） | 25.5 | 2 |
| 改叶子模块接口 `Bar.StatusIndicatorModel.cppm` | 134 | 47，其中产品侧 44 |
| 改公共模块接口 `UI3.Metrics.cppm` | 207 | 132 |

优化配置（Release，关闭 LTCG，8 个编译进程，产品与测试分别构建）：

| 场景 | 秒 | 重编单元 |
| --- | ---: | ---: |
| 改一个测试文件，只构建测试工程 | 6.3 | 2 |
| 改一个实现文件 `UI3.Progress.cpp`，只构建产品 | 8.7 | 2 |
| 改 `Draw3.DrawingController.cpp`，只构建产品 | 51 | 2 |
| 改叶子模块接口，只构建**产品** | 170 | 44 |
| 改叶子模块接口，只构建**测试** | **9.5** | 3 |

- 最后两行是静态库必须分两层的直接证据：同一处改动，只等测试侧 9.5 秒，等产品侧要 170 秒。
- 改实现文件或测试文件已经很快，瓶颈是**模块接口改动经 `Bar.cppm` 连锁重编**，静态库本身不能消除它。静态库省下的是产品与测试重复编译的部分，并让测试程序可以拆小。
- 因此静态库分两层：纯逻辑测试不等待产品侧连锁重编。缩短 `Bar.cppm` 的连锁属于产品结构调整，不在本任务范围。

