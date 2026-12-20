**第 3 轮结论：三项行为问题均已修复，未发现这三处改动引入新缺陷。**

- **发现 5，断触续接：已修复。** 续接先清空旧停留窗口并推进 epoch，再用新 `Down` 的坐标和时间建立窗口。对于仍符合停留条件的手绘笔画，续接后即使没有 `Move`，也能从新 `Down` 开始累计停留时间。[Draw3.DrawingController.cpp:6191](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:6191) · [Draw3.DrawingController.cpp:27209](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:27209)
- **已撤销笔画影响书写判定：已修复。** 构建任务时按 `RenderItemId` 查询所属页的历史，只有同页、同场景且仍处于 `active` 和 `visible` 状态的笔画才进入书写上下文。撤销后立即停留时，该笔画会被排除。[Draw3.DwellCorrection.inl:80](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DwellCorrection.inl:80)
- **结果等到下一次输入才处理：已修复。** `canIdle` 和普通空闲、激光 Hold 两处等待前复查均检查 `dwellWake.ready`。复查后才发布的结果仍由控制唤醒覆盖。[Draw3.DrawingController.cpp:36061](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:36061) · [Hold:36124](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:36124) · [普通空闲:36165](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:36165)
- **仅开启停留时的记录复制开销：未改动，属于已接受的取舍。** 两项识别共用同一份记录。同时开启时，停留上下文只保留共享引用。[Draw3.DrawingController.cpp:33536](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:33536)

本轮仅做只读静态审查，未构建、运行或修改文件。