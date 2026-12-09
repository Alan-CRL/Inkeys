# 验证记录

## 改前基线（2026-12-09 实机日志 `2026-12-09T09-00-14.log`）

| 事件 | elapsedMs | 其中 Draw3 事务 |
| --- | --- | --- |
| enter tx=7 | 2001 | 1234 |
| close tx=8 | 2620 | 1360 |
| enter tx=11 | 1608 | 844 |
| close tx=12 | 2387 | 1141 |
| enter tx=15 | 2108 | 1093 |
| close tx=16 | 2370 | 1359 |

Draw3 提交到窗口事件结算之间固定 249–252 ms（进入）或 507+249 ms（关闭：销毁前、后各一轮）。

## 改后（2026-12-09）

- 构建：`InkeysRepo.sln Debug|ARM64` 通过（仅既有 hashlib++ C4267、DiagnosticOutput C4702 警告）。
- `Inkeys.exe --state-mode-production-test`：exit 0（含新断言 `handoff-hides-old-group-right-before-showing-new-group`）。
- `Inkeys.exe --draw3-environment-retarget-test`：exit 0（DComp、ULW）。
- `InkeysHeadlessTests.exe --no-window`：exit 0，无 FAIL（`WhiteboardWindowHandoffOrder` 已按新顺序改模型：T3 后只有新组可见、设置不留在会被最小化的白板上、离开方向必抬根）。
- `Inkeys.exe --draw3-whiteboard-window-test`：exit 0（2026-12-09 用户同意弹窗后运行）。测试侧随新顺序调整：
  - `exercise` 的正向交接不再要求“至少一组可见”，改为“两组不得同时可见”（回滚恢复不检查）；
  - `waitResult` 区分换窗重建（仍要求任何时刻有可见窗口）与重建失败后的普通离开（只要求两组不同时可见）；
  - 顺带修正两条早已过时的光标断言（12-09 控件区系统光标任务 df5e574f 改了行为但没跑这个自检）：控件上应为 `SystemDefault` 且光标层无瓦片，原断言仍要求画布光标／移动模式抓手。
  - 自检内 Draw3 事务 125–282 ms（小窗口、夹具紧密 Tick，不代表实机）。
- 实机（2026-12-09，用户确认通过：无重叠、无空白帧、设置窗口正常）。日志 `2026-12-09T18-13-49.log`、`2026-12-09T18-31-00.log`：

  | 事件 | elapsedMs（改前 → 改后） |
  | --- | --- |
  | enter | 1608–2108 → 123–348 |
  | close | 2370–2620 → 132–287 |

  Draw3 事务 109–328 ms；窗口事件结算比 Draw3 提交只晚 1–44 ms，原先固定的 250／500 ms 间隔消失。
