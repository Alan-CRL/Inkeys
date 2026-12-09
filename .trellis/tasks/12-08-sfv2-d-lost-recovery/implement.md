# D：执行计划

前置：C 已完成。

## 步骤

1. 读 C 完成后的 `VisualMotionTracker.cpp/.h`、`ScrollFollow.cpp` 的 `Tick()`、`scroll-follow-product.md`。按 C 的实际数据结构修订 `design.md`。
2. Tracker：`Lost` 状态；恢复窗到期改为进入 `Lost`。先只做到“不再暂停、保持等待”，跑旧回归集，确认原来断言“暂停且不恢复”的用例按新语义更新。
3. Tracker：关键帧圈的入圈、淘汰与内存上限。
4. Tracker：重定位，先只对最后可信参考帧；跑“极快滚动后返回”场景。
5. Tracker：缩略图筛选与关键帧圈重定位；两帧确认。
6. 业务层：`State::Lost`、不停采集、节拍切换、结束流程。更新业务控制测试里“恢复超时即暂停”的用例。
7. 调试窗口显示。
8. 把已通过的场景纳入 `--no-window`。
9. 收尾：全量一次；更新两份规范。

## 需要改写的现有断言

以下用例现在断言“超时后暂停且不自动恢复”，本任务会改变其预期，改写时在本任务 `research/` 下逐条记录旧预期与新预期：

- `ScrollFollow.cpp` 的 `RunScrollFollowControlTests` 中 “recovery timeout pauses actual Business” 与 “Paused never auto-recovers”。
- `visual_target_tests.cpp` 的 `IdentityCases` 中关于超时的用例。
- `visual_motion_tracker_tests.cpp` 中连续拒绝后暂停的用例。

严重故障导致暂停的用例不改。

## 审查要点

- 是否存在任何路径让未经两帧确认的结果被发布。
- `Lost` 期间结束会话、切换工具、定格、场景退役，各自是否仍走现有的结束屏障。
- 关键帧圈在长时间往返滚动下是否有界。
- 严重故障与普通丢失的分界是否与规范一致。

## 回退点

Tracker 侧把“进入 `Lost`”改回“锁存 `Paused`”即恢复旧行为；业务层的 `Lost` 分支随之不可达。
