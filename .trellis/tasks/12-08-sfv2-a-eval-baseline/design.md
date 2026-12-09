# A：设计

## 落点

- `InkeysHeadlessTests/visual_target_tests.cpp`：现有夹具，已有 `Document()`、`Background()`、`Image()`、`RunCase()` 和按环境变量选单例的机制。新场景组加在这里，复用同一套统计与输出。
- `InkeysHeadlessTests/animation_tests.cpp`：命令行分发处，新增入口 `--visual-target-v2-only`，写法与 `--visual-target-only` 相同。
- 不新增源文件，不改工程文件。

## 场景生成

现有 `Image()` 把“文档按相机位置取一块”贴到带固定文字的背景上。新场景需要三种它做不到的合成，以小的可选参数或并列的生成函数实现，不改动现有 28 例走的路径：

| 场景 | 合成方式 |
| --- | --- |
| 白文档少字 | 文档大部分为白，只在稀疏的几处放 2–4 行文字；窗格占屏幕约 70% |
| 视频区（固定） | 贴好文档后，在窗格内一块固定屏幕位置上覆盖逐帧变化的纹理 |
| 视频区（随内容） | 逐帧变化的纹理画在文档坐标里，随相机移动 |
| 固定元素多 | 窗格内叠加吸顶条、侧栏和两三个悬浮块，位置固定在屏幕上 |
| 极快滚动后返回 | 相机序列：慢滚 → 连续多帧每帧跳过一个视口以上，持续 2 秒 → 回到起跳前的位置 → 慢滚 |
| 高帧率 | 60 Hz 时间戳，速度 0.25、1、3 视口每秒，另加每帧 0.25 像素的小步 |
| 高帧率周期内容 | 周期文字文档，60 Hz，每帧位移远小于周期 |

逐帧变化的纹理用固定种子的哈希噪声生成，保证可复现。

## 判定

本任务只记录，不设通过门槛。沿用现有的每场景统计。另外记录两项供 C 使用：

- Tracker 报告的支持范围（`TrackerDebugSnapshot::targetSupport`）与真实窗格的面积比。
- 第一次拒绝的原因分布。

极快滚动后返回的场景，现有 Tracker 预期在 1 秒后暂停且不恢复。基线里如实记为“暂停，未恢复”。

## 耗时测量

现有夹具支持 `INKEYS_VISUAL_TARGET_STANDALONE` 宏独立编译。10 月的独立构建脚本当时放在被忽略的 `Build/` 目录，已经不在。本任务在任务目录的 `research/` 下重新写一个构建脚本：用 vswhere 找 ARM64 原生工具链，/O2 编译夹具加 `VisualMotionTracker.cpp`，链接 vcpkg 已装好的 OpenCV 静态库。脚本和产物不进产品工程。

分阶段耗时直接读 `MotionStatistics` 里已有的 `preprocessMs`、`coarseMatchMs`、`verificationMs`、`opticalFlowMs`、`fitMs`、`refillMs`，不加新的计时代码。原尺寸一组复用 `visual_motion_tracker_tests.cpp` 里 `NativeRoiCase` 的做法生成 2880×1808 输入。

测量时不并行跑构建或其他测试。

## 不做

- 不改 Tracker。
- 不把新场景加进全量门禁。等 C、D 让它们通过后，由那两个子任务负责纳入。
- 不做真实应用录制。真实录制属于 F。
