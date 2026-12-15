# 多屏 1 · 执行计划

1. 开工核对：`Display.cpp` 刷新入口、DisplayObserver 创建（`Window.cpp:1727-1732`、`IdtMain.cpp:4371-4379`）、Window Service 对顶层窗口的策略、设置显示器页与重启开关模式、schema 层级；把核对结论写入 `design.md` “开工核对修订”。
2. DisplayObserver 改为隐藏顶层窗口；确认广播分支可达（日志）。
3. 5 秒拓扑校验（纯函数 + 定时器接入）。
4. 身份生成与去重（纯函数 + 快照字段 + `FindByIdentity` + 语义比较）。
5. 配置键、`MultiMonitorDrawingEnabled()`、设置页开关与文案（全部语言）。
6. 无窗口测试：身份、拓扑校验；更新受影响的设置测试。
7. 构建 `InkeysRepo.sln` Debug|ARM64；跑相关 `InkeysHeadlessTests` 专项（display、setting）。
8. 本机两屏验证：改缩放/分辨率看日志；设置页截图核对开关与说明。
9. 自审 → Codex 复审 → 修复 → 树快照；勾选 `prd.md` 验收。

回滚点：本子任务结束快照。风险：DisplayObserver 变为顶层窗口后被 Z 序策略或 Alt+Tab 看到——开工核对确认样式，自检里检查窗口不可见、不在任务栏。
