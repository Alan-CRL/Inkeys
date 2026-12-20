# S2 验收记录（实施中，2026-12-02 起）

实现：S2a、S2b-1、S2b-2 由 Codex `gpt-6.2-astra` High 编写；S2c 由 `gpt-6.2-sol` High；主 Agent 审查、修正、构建与测试。未提交（树快照登记在 `%TEMP%\inkeys-codex\step3\snapshots.txt`）。

## S2a 环境状态搬出 `Run()` 与视图绑定 —— 通过

- 新模块 `Draw3.Environments.cppm`（`DrawingEnvironments`、`CanvasContentRef`、`CanvasView`、`ViewTransform`、`EnvironmentTarget`、`PresentationTarget`、`UpdateCanvasViewBinding`、`TargetPointToContent`、`HitCanvasView`）与 `Draw3.CanvasCommand.cppm`（从窗口控制模块拆出的纯数据声明，供 headless 编译）。`Run()` 内以同名引用别名接到 `environments_`，退出清理改为作用域对象按原析构顺序执行。
- 主 Agent 修正：MSVC 内部错误 C1001——模块接口的内联函数里对 `CanvasContentIdentity`（头文件中带隐藏友元 `= default ==`）使用 `!=`，导入方在调用处崩溃；改为逐字段比较 `SameCanvasContent`／`SameEnvironmentTarget`。
- 门禁：32 项 Draw3／形状自检全部 exit 0；`--no-window` exit 0（新增 `EnvironmentResetPreservesAliases`、`ViewBindingTracksContentAndTransform`）。

## S2b-1 每目标呈现器、目标表、输入换窗口 —— 通过

- `Draw3.EnvironmentTarget.h`：`EnvironmentTargetTable`（Host 成员）、`PresentationSessions<Session>`（active 地址稳定 + retiring）。`TransparentPresentationController` 的会话状态整体随目标；`RetargetExternal` 不清命令队列；准入开关与旧代排空为独立步骤；DPI／显示消息过滤与样式回调按活动目标主／辅 HWND。S2a 的临时字段与 Draw3 对窗口内部头的依赖已去掉，桌面目标代次在 `IdtMain.cpp` 启动处由窗口服务提供。
- 主 Agent 修正：一个自检调用点漏改（`state.presentation` → `state.sessions`）。
- 门禁：32 项自检全部 exit 0；`--no-window` exit 0（新增目标表、会话退休、换窗保留命令、准入与排空四组用例）。

## S2b-2 切换事务、上屏证据、换目标自检 —— 通过

- `Draw3.EnvironmentTransaction.h`：不依赖 D3D／窗口的事务核心（T0–T5b、回滚 A／B／C、安全失败、分后端证据、无进展预算、回执身份）；执行层在 Host／绘制循环；产品握手接口 `BeginEnvironmentSwitch`／`ReplyEnvironmentSwitch`／`UpdateEnvironmentPresentation`／`QueryEnvironmentSwitch`。生产路径尚无调用方发起目标变化（S4 接入）。
- 主 Agent 裁定并落实：
  1. **RTS 所有者线程请求通道**：允许在产品主循环（`Host::Start` 线程）消费输入 owner 请求——`IdtMain.cpp` 主循环的 `sleep_for(100 ms)` 换成 `Draw3::ServiceInputOwnerRequests(100 ms, closing)`（无请求时仍等满 100 ms，不空转）。
  2. **T5a 派发后的回滚一律恢复 T0 快照**：`Transaction::Revert` 在 `windowPreparationDispatched_` 之后把任何回滚升级为回滚 C（原实现在回执作废、退回 T4 后失败时只按回滚 B 隐藏新窗口）。新增用例 `RetargetFailureAfterInvalidatedWindowPreparationRestoresSnapshot`。
  3. **同一环境换新一代窗口**（运行期重建白板窗口）的登记方式：目标表目前拒绝替换活动槽；留到 S4b 有实际用例时实现“事务暂存下一代目标、T5b 替换登记”。
- 门禁：新自检 `--draw3-environment-retarget-test` DComp 与 ULW 两轮均 PASS；**变异验证**（让“隐藏准备失败”不回滚）被该自检抓到（exit 1）。32 项自检 exit 0；`--no-window` exit 0。
- 观察：`--draw3-hidden-test` 十次运行中一次失败于 `same-run re-entry loaded A from the real paged worker`（PPT lane 驱逐后的再进入，依赖保存回执先于再进入到达；空闲状态连跑 9 次全过）。该场景的驱逐口径将由 S2d 改写，届时一并复核。另：在与构建同时运行的高负载下，`--draw3-hidden-test` 的 `ULW used a real dirty-rect present`、`--page-control-hidden-test` 的 `[PageDirectNative]` 各出现过一次失败，空闲重跑均通过——**门禁不要与构建并发**。

## S2c 非活动环境 GPU 释放与计量 —— 通过

- T5b 提交后归还热前像池、合成缓存池与概览纹理；旧目标呈现会话随退休释放；renderer 尺寸相关纹理在 T2 按新目标重建。计量（`EnvironmentSwitchStatus`）：按目标的呈现表面字节、renderer `SizeDependentBytes()`、两池水位与命中／缺失、概览字节、DComp 待退休、显存查询（不可用时为空值而非 0）。字节数取自真实纹理描述。
- 已接受：T5b 归还的是全局共享的两池，新目标首帧期间预热的页也会被释放，之后按需重建（切换不频繁，符合“返回时首帧整帧”）。
- 门禁：`--draw3-environment-retarget-test`（扩展了资源归零与返回后像素断言）、`--draw3-pan-shift-test`（新增扩缩容字节断言）等 22 项自检全部 exit 0；`--no-window` exit 0。

## S2d CPU 卸载口径 —— 通过（Astra 实现 + 一轮修复）

- 统一判定 `EvaluateUnload`（六类结果，headless 枚举 384 种组合）；PPT 逐页保存与卸载、四态单页冷读、快翻取消、去掉历史分支对卸载的阻止；白板离开时当前页卸载、白板槽与存储 worker 首次进入才创建；桌面离开时写 `desktop-live` 完整记录、确认后卸载、返回冷读并装入已确认的 Clear 留档作为跨 Clear 撤回点；恢复开关关闭时不逐笔追加、不做写前登记、不登记恢复会话。
- 首轮门禁：31 项自检中 `--draw3-hidden-test`（27 种断言失败，耗时 634 s）与 `--draw3-parked-ppt-retained-test`（2 条）失败。交回 Astra 逐条判定：
  - 5 条 PPT redo 续接断言属于 D3 改变的预期 → 测试拆为“驻留页（完整 redo 链照常可用）”与“真实冷读页（旧 redo 消失、画笔与橡皮可逐笔撤回、可跨最近一次 Clear）”两组，断言意图保留；
  - 22 条（热／冷重排、冷 lane 再进入、选择态翻页显示及其连带）是**产品回退**：上一版遇到“重排会改写冷页元数据”就返回 `ProtectedConflict`。**主 Agent 裁定：冷页重排不能以冲突收场**；改为先定向读回需要改写元数据的冷页（复用单页冷读，核对槽代次、场次、读取代次、旧页元数据、确认修订与 Clear 边界），全部就绪后再提交新拓扑并写回。UInk 1.1 格式未改。`ProtectedConflict` 只保留给原有的真正拓扑冲突；
  - 2 条停放保留用例是夹具指向了历史版本的记录（离场 Full 追加了新版本）→ 改为损坏最新记录，原“部分页可显示、降级页不驱逐”断言保留。
- 主 Agent 裁定接受的例外：启动时实际收到旧白板崩溃恢复数据才提前创建白板槽与 worker（普通启动按首次进入创建，AC5）。
- 断言审计：`Draw3.HiddenWindowTest.cpp` 断言文本 982 → 1002（移除 3、新增 23）；`Draw3.PresentationStorageTests.inl` 190 → 209（移除 7、新增 26）；移除项均为“整槽驱逐／卸载后 redo 仍在”的旧口径。
- 修复后门禁：`--draw3-hidden-test` exit 0（24 s）、`--draw3-parked-ppt-retained-test`、新增 `--draw3-disabled-recovery-crash-test` 等 20 项 Draw3 自检全部 exit 0；`--no-window` exit 0。
- 未实测：白板持久化根为空时的行为只有静态依据与用例（`KeepPersistenceOff`）；`--draw3-cold-flip-benchmark` 的 PPT 场景尚未跑数（留到 S6 实测一起做）。

## S2e 诊断与规范 —— 通过（S2 全部阶段完成，未提交）

- `[Draw3Diag][environment]`（事务终态一行，含 `tx`、场景身份、`released={…}`、`vramMiB`、耗时、结果；目标不变的桌面⇄PPT 换槽也记一行）与 `[Draw3Diag][unload]`（离开／翻页／回执的卸载汇总与保留原因）；格式化为纯函数并有无窗口用例。更新 `draw3-integration.md`、`whiteboard.md`、`uink-storage.md`、`errors-logging-and-resources.md`。
- 门禁：`--draw3-environment-retarget-test`、`--draw3-hidden-test` 等自检 exit 0，日志实际输出已抽看；`--no-window` exit 0（与 S5a-2 同批）。
- 观察：`--draw3-environment-retarget-test` 的 `first complete frame after return contains identical ink pixels` 在机器高负载时失败过一次（空闲连跑 6 次通过）——S2d 之后返回白板是冷读，该断言比较的首帧可能早于冷读完成。测试侧修正（先等冷读就绪再比较）并入 S3b 派发。

## 遗留给后续子任务

- S4：产品侧选择态穿透由 `IdtState.cpp` 按固定窗口角色发起（`SyncDrawpadClickThrough`），白板目标没有辅助窗口，需在产品协调层按目标跳过。
- S4b：同环境下一代窗口的登记（见上）。
- 最终集成：Win7 RTS 换窗口、Win7Dwm 真实路径、`DXGI_STATUS_OCCLUDED`、真实触控板换窗、DComp 退休超时后会话计数归零、T5a 等回执时关闭 Host 的最终保存。
