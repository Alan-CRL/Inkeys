# S2 实施计划

分工（2026-12-02 用户确认）：Claude 写代码、修复与自审；Codex `gpt-6.2-sol` High、`service_tier=default`、`--sandbox read-only` 只读审查。子代理一次一个；构建与跑测由 Claude 执行。依赖：S1 完成后开工（不依赖 S1 代码）。

源文件规则：改动的 `.cpp/.cppm/.h/.inl` 保持 UTF-8 BOM + CRLF；不用 `sed -i` 改源码；新增源文件注册 `Inkeys.vcxproj`/`.filters`（headless 需要时同步）。

## 0. 基线

- [ ] 完整构建 `InkeysRepo.sln` `Debug|ARM64`；基线门禁记录到 `research/baseline-gates.md`（design §7 回归清单），已有失败写明为基线既有。

## 1. S2a 环境状态与视图绑定（回滚点 R1）

- [ ] 新增 `DrawingEnvironments`，控制器成员化；`Run()` 开头建立同名引用别名；尾部按原析构顺序显式重置，核对退出、崩溃、Host 重启路径。
- [ ] `CanvasView`／`ViewTransform`／`PresentationTarget`；绑定唯一更新点（切页、恢复、平移、Resize、DPI、换目标）；`resolveCanvasFrameView()` 与形状场景坐标改读变换（design §1.2）。
- [ ] C3 遗留取法逐处收口。
- [ ] 非零窗口原点 + 非零视口端到端断言；grep 确认无“当前视图／当前目标”单例全局。
- [ ] 门禁 → 自审 → Codex → 提交。

## 2. S2b 每目标呈现器与切换事务（回滚点 R2）

- [ ] 呈现器会话状态归属目标（交换链／DComp 树／ULW staging、读回熔断、帧延迟门、交接屏障），控制器持有 active 与 retiring。
- [ ] 目标表与 `RegisterEnvironmentTarget`／`UnregisterEnvironmentTarget`。
- [ ] 切换事务 T0–T5b（T5a 等产品侧窗口准备回执）、回滚 A／B／C、安全失败分类（design §2.2）；事务 ID 与产品侧握手接口（供 S4）。S2b 阶段的“保存旧场景／卸载”用测试替身，S2d 落地后再跑真实存储门禁。
- [ ] 分后端上屏证据与三态结果（design §2.3）。
- [ ] 输入 owner 职责逐项（design §2.4）：“先证实旧生产者停产、再启新生产者”的单实例顺序、`RetargetExternal` 不清命令队列、RTS 所有者线程与 COM、指针生产者停产握手、消息转发接口、Host 过滤与样式回调按主／辅助 HWND、旧代排空、准入在 T5 开放。
- [ ] headless 事务状态机；新自检 `--draw3-environment-retarget-test`（DComp、ULW）。
- [ ] 门禁 → 自审 → Codex → 提交。

## 3. S2c GPU 释放与计量（回滚点 R3）

- [ ] 提交后释放旧目标呈现会话、两池 `Release`、概览丢弃；renderer `SizeDependentBytes()`。
- [ ] 计量区分已释放引用与 DComp 待退休；按目标字节、两池水位、命中／缺失计数（供 S6）。
- [ ] 自检断言释放与返回后首帧整帧正确。
- [ ] 门禁 → 自审 → Codex → 提交。

## 4. S2d CPU 卸载（回滚点 R4）

- [ ] `EvaluateUnload` 统一判定与 headless 全组合。
- [ ] PPT 逐页卸载、触发点、去掉历史分支阻止、离开环境逐页卸载（design §4.1）。
- [ ] PPT 单页冷读状态机与回执核对；准入门；合成缓存按内容修订与栅格版本复用；A→B→A、加载中离开、未确认邻页、跨 Clear 用例；冷翻页基准增加 PPT 场景。
- [ ] 白板离开时卸载当前页；白板槽与存储首次进入时创建；实测持久化根为空时白板行为。
- [ ] 桌面暂存（`desktop-live`，方案 a）：停放槽补写与按“槽身份 + Clear 代次 + 修订”结算；开关关闭不登记；运行期保留 Clear 留档路径；五类用例（design §4.3）。
- [ ] 恢复开关关闭时的崩溃重启自检（design §4.5）。
- [ ] 改写白板驱逐与 PPT 驻留既有用例。
- [ ] 门禁 → 自审 → Codex → 提交。

## 5. S2e 诊断与规范（回滚点 R5）

- [ ] `[Draw3Diag][environment]`、`[Draw3Diag][unload]`；事务 ID 与场景身份字段（design §6）。
- [ ] 更新 `draw3-integration.md`（环境宿主、视图绑定、切换事务、卸载口径）、`whiteboard.md:24`、`uink-storage.md`（桌面暂存）。
- [ ] 全量门禁；`git diff --check`；BOM + CRLF 核对；父任务地图登记 S2 状态与最终集成待验项（Win7 RTS 换窗口、Win7Dwm 真实路径、DComp 退休时序、PPT 回翻冷读耗时、低内存表现）。
- [ ] 经用户授权后提交。
