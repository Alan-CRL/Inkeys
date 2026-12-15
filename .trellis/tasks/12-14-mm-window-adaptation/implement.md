# 多屏 2 · 执行计划

1. 开工核对：画布窗口创建与几何（`IdtMain.cpp:4170-4330`、`Window.cpp:4718-4741`、`Window.cpp:3108-3200`）、Draw3 `WM_SIZE`/`WM_DPICHANGED` 处理（`Draw3.WindowControl.cpp:~4075-4099`）、白板几何（`Window.Whiteboard.inl:16-23, 239-251`）、翻页窗布局（`PageControl.cpp:943-968, 1985-2010`）、ULW 回写现场（第3步 S3 记录与自检规避位置）。修订写入 `design.md`。
2. 放映屏共享查询 + `CanvasHostMonitor`。
3. 画布窗口对随所属屏重定位（含工作区事务接入）。
4. PPT 进入/退出移屏。
5. 翻页窗布局屏切换。
6. ULW 回写修复，移除夹具规避。
7. `WM_DPICHANGED` → `Refresh`。
8. 无窗口测试：翻页窗布局屏选择、ULW 尺寸代次过滤（若为纯逻辑可测）。
9. 构建；跑相关专项（工作区切换、PPT 会话、白板窗口、ULW 自检）。
10. 本机两屏：改分辨率/缩放、互换主屏、PPT 副屏放映（若本机无 PowerPoint/WPS，用现有 PPT 会话夹具并标注“真实放映未验证”）；截图核对。
11. 自审 → Codex 复审 → 修复 → 树快照；勾选验收。

风险：工作区事务与移屏交错；进入 PPT 时首帧位置——以“事务内完成移屏、首帧前就位”为验收点。
