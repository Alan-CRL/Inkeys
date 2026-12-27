# C2.1 实施计划

Claude 写实现，Codex（Sol，High，`service_tier=default`，只读）独立审核。

## 步骤

1. **E 换算核心**：改 `ResolveContactLengthTransform` 为 E 语义（design §2.2），更新 `Draw3.SpeedEraser.h` 声明与调用点；补纯函数测试：SP11（1693 → 127.975、1674 → 126.543）、红外型号（1270×2059 → 248.995×403.661）、设备 9（3285 → 248.315）、设备 11（12 → 0.567）、缺失/非法范围分支，数值取自 demo 自检。
2. **RTS 接入**：`PrepareAreaTransforms` 横/竖屏配对、`portrait` 标记与 `DecodeSnapshot` 对调；方向来源；`WM_DISPLAYCHANGE` → 显示修订号 → 无活动接触时重建 decoder（design §2.3）。更新 `Draw3.HiddenWindowTest.cpp` 约 2633 行的合成换算断言（旧式 300 → 30，E 下应为 300）。
3. **竖屏核对**：用 `probe-logs.zip` 日志 06 回放（`analyze_probe_log.py` 或临时脚本，脚本放 `%TEMP%`，不进仓库），确认竖屏配对与 P 一致；不符则修正 design §2.1。
4. **WM_POINTER 接入**：动态加载 API、设备属性缓存、逐帧 HID → E、退回 `rcContactRaw`、`WM_DISPLAYCHANGE` 清缓存（design §3）；补测试覆盖 E、竖屏、API 缺失退回。
5. **“触摸面积回报”日志**：`Log::Channel::ContactArea`、配置项、调试页开关与 i18n（与 C2.2 共用分区改名，见父任务）；迁移 `[TouchAreaDevice]` 设备描述（design §4）。
6. **构建与门禁**：`InkeysRepo.sln` Debug|ARM64（ARM64 原生 MSBuild，超时 ≥ 5 分钟）；跑与输入/橡皮/手掌相关的隐藏测试与 headless 测试；i18n 校验（`i18n.ps1`，需 pwsh）。
7. **Codex 审核**：Sol 只读审查 diff，对照 findings 与本设计；问题由 Claude 修正后复审。
8. **本机实测**：用户在 Surface 上打开“触摸面积回报”与画布调试框，RTS 与 WM_POINTER 各测手指与手掌；回传日志由 Claude 核对 E 与 `rcContactRaw`。
9. **收尾**：spec 更新（`draw3-integration.md` 或输入相关 spec 中的触摸面积口径）；中期总任务地图；经用户授权后提交，归档本子任务与调查父任务 `11-26-investigate-rts-contact-area`。

## 回滚点

- 步骤 1–2 与步骤 4 互相独立，可分别回退。
- 日志开关（步骤 5）与换算无耦合。

## 待最终集成实机验证

红外型号（v3.4 未在红外实跑）、竖屏、Win7 RTS、兆芯；登记到中期总任务。
