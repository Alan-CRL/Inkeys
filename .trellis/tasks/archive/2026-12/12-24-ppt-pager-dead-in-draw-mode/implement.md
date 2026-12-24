# 执行计划

1. IdtState：归属退避、归属恢复日志、状态循环空转日志。
2. Window：无变化判定；归属失败明细日志。
3. PageControl：输入发布版本、按下判定、命中遮挡、未决日志与重新提交。
4. 用例：`app/setting-owner-retry`、`app/page-control-canvas-interference`（补穿透命令与“普通翻页不关点击”）；更新 `bar/page_control` 中 PPT 锁定时穿透的旧断言。
5. 验证：两个用例由红转绿 → 相关领域 → 全量一次。
6. 更新规范：rendering-and-ui.md 候选合同、native-session-ui3.md、errors-logging-and-resources.md。
7. Codex gpt-6.2-sol 独立复审，处理意见后重跑受影响用例。

回退点：四项各自独立。未经授权不提交。
