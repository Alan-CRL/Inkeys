# 实施

- [x] `UpdateRuntimeContactModel` 空档压缩、输出还原、重新定锚清偏移
- [x] 断触接续改走同一函数；接续判据换算时间
- [x] 停住纠正转换与合成收尾的时间轴
- [x] 更新“普通 Fixed 必须失败”的旧断言
- [x] 新增 `app/draw3-idle-model-gap` 生产探针
- [x] 隐藏窗口临时复现（跑完还原）
- [x] 既有回归：pen-taper、palm-eraser、eraser-hidden、hidden、laser、shape、speed-eraser
- [x] 更新规范
- [x] codex/gpt-6.3-astra high 首轮复审，6 条意见处理 5 条、驳回 1 条
- [x] ccs-xxy-api/gpt-6.3-astra high 复核：修复后可合入；阈值提前两步、隐藏用例撤销超时误判、三处测试缺口均已处理
- [x] 用户实机确认（2027-01-02 长按测试通过）

## 验证记录（2027-01-01）
- `python Tests/run.py --all`（0101-211309-0ff8）：通过 248，失败 22，不稳定 1，待审批 2。22 项失败的用例与失败条数同改动前最近一次运行一致（设置页版面 20、模型演示工程 2）。
- 不稳定项 `app/draw3-layers` 改动前同日两次全量也是首次失败、复跑通过；单独连跑 10 轮通过。
- 变异检查：同时撤掉空档压缩和 `LeavePenModelClock` 的已接受时刻修正，`draw3-idle-model-gap` 与 `draw3-idle-hold-hidden` 均失败。
- 未自动覆盖：真实停留纠正入口（临时隐藏窗口复现通过）。

## 复核中断前提出的边界
“停留纠正后的图形仍为 `useDisplayTime=true`，接续路径会按普通笔处理”。核对后不可达：`deferUp` 要求 `!shape.active`，停留纠正也跳过 `awaitingReconnect` 的笔，图形不会进入接续。未改代码。

## 复核后的修改
- 压缩阈值改为与库内判定相同，不再提前两步。四档帧率、三种预测、全部工具、Move/Up 在 1998/1999/2000/2001 步处逐值对照。
- 长按后 Up 与短停对照比较终态；转换用例增加“失败尝试已加大偏移”。
- 隐藏用例撤销超时直接判失败，并要求最终无可撤销内容。
- 未处理（留作后续增强）：真实停留纠正入口的自动用例。
- 最终全量（0101-214304-6e6f）：{"waiting": 2, "passed": 247, "failed": 23, "flaky": 1}；与改动前对比的新增或变化失败：['app/draw3-haptic-trace', 'app/draw3-layers']。
- 上述 `app/draw3-haptic-trace` 失败（退出步骤超时，用时 179 秒，平时约 50 秒）：该轮与另一工作树的全量测试重叠。改动前同日 0101-123036 也有 2 条检查未通过；本次改动后的前两轮全量通过，复测结果见 tests.db。`app/draw3-layers` 同前，属既有不稳定。
