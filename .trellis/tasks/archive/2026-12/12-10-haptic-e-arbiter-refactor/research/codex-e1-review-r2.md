**E1 approved — no。** r1 的活动笔划读取顺序、`Run()` 退出时的 Click 凭据释放、Site 20 位置均已修复。G4 现在比较完整的 `return` 表达式，G7 也能拦截 r1 所指出的 DC `.cpp` 改动。门禁覆盖仍有缺口。

逐块核对了清单中的 16 块。在 `trace_ == nullptr` 时，#1–3 的后端配置、#4 的退出清理、#5–6 的门禁和状态读取、#7–13 的接触与 seal、#14 的帧内连续反馈和 Click、#15–16 的掌触与退出 Stop，均保留 E0 的调用条件和顺序。#2 有一个实际差异：`make_unique<HapticArbiter>` 新增了一次无条件堆分配，失败时会中断 DC 构造，即使没有触觉后端。最小修复是将仲裁器作为 DC 的值成员构造。 [Draw3.DrawingController.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:23298)

**行为改动可以通过 v2 gates。** 只读内存验证中，在仲裁器加入 `!trace_` 条件以跳过生产 Click，gates 仍 PASS，因为脚本根本不读取 `.inl`。把 `.cppm` 的生产触觉时钟改为恒 `0` 也 PASS。最小门禁修复是保留 16 块比对，并将审核过的 `.cppm`、仲裁器 `.inl` 和 E0 基准内容纳入哈希校验。 [e1_gates.py](/D:/Project/Inkeys/Repo/Inkeys/.trellis/tasks/12-10-haptic-e-arbiter-refactor/scripts/e1_gates.py:55) · [Draw3.HapticArbiter.inl](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:221) · [Draw3.DrawingController.cppm](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cppm:362)

当前 gates 实跑 PASS，三份现有日志各有 84 条一致的 PASS 记录。本轮未改文件或重编译。