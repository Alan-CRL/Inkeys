# 基线与已查到的原因（2027-01-02）

运行编号：全量 `0102-113036-6e63`；抢前台 `0102-113634-a738`、`0102-113814-0456`；空载复跑 `0102-113827-001a`（haptic 3/3）、`0102-113827-317d`（layers 10/10）。

## 语言用例（20）

断言 `design.test.cpp:3917`、`:5200` 的容差正好是 1 px，抗锯齿边缘正好外扩 1 px。x64 的 ImGui 用 `_mm_rsqrt_ss`，小程序模拟中分隔线 721/1801、图像宽度 585/1901 种尺寸会超出。与 `b23f578c0` 的说明一致；该提交可无冲突拣选。

## modeler/thin-stroke

`thin_stroke_gpu_tests.cpp:505`，半径 0.025→0.45 一例只有像素 (64,63) 超限：误差 0.5552/255，上限 0.551/255。WARP 下 0 处。

## modeler/contact

含上一条，另有 `highlighter_geometry_tests.cpp:663`：定稿点宽度不等于 `completedTail[0].r * 2`。12-23 已查明被测的是演示工程的 `stroke_geometry.cpp`，产品用 `Draw3.StrokeGeometry.cpp`，且已去掉定稿重算。

## 满载敏感的两项（原因未证实）

- haptic：`exit round did not complete`，即放行后 5 秒内既未停靠也未退出。场景每次不同：S33、W12d，此前 W7k、W12c。S33 的轨迹里有 `B21 Stop`，但它可能是超时后放开步进才执行的，不能据此判断卡在哪一段。
- layers：最近 3 次有记录的失败都停在 step 3（`QuietHover`），15 秒内未完成静止休眠这一步。
- 加压（16 个满载进程约 100 秒）：layers 从 2.8 秒变为 22.1／14.7／12.1 秒；haptic 从约 31 秒变为 52.7 秒。加压只覆盖了 haptic 的前半段，且均未复现失败。
- 假设：形状识别线程为 `THREAD_PRIORITY_BELOW_NORMAL`（`Draw3.ShapeRecognition.cpp:2847`），析构时 `join`（`:2978`）；处理器满载时它长时间得不到调度，拖住退出。layers 是否同因未知。
