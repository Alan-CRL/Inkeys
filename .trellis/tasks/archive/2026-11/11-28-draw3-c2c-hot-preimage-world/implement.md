# C2c 实施计划

**前置**：C2a、C2b 已完成并归档。分工、Codex 模型与 `service_tier`、简报固定约束、构建配置、每步门禁全部沿用 C2a `implement.md` 开头的约定；新增像素 pass 时的门禁补充沿用 C2b `implement.md`。

## 步骤

- [x] **S0 开工核对**（Sol，只读；2026-11-29 完成，报告 `research/s0-kickoff-check.md`，定案见 design §8）
  对照 `design.md` 核对 C2b 合入后的代码：
  - 热前像全部采集点、匹配点、丢弃点（R4 清单）。
  - 撤回事务（C2b 运动中路径）与就绪表的接口。
  - 合成池与热前像池的纹理页结构、槽位引用持有者（节点、热前像瓦片、SRV/RTV）、pin 机制。
  - C2b 预绘队列与静止判定的入口。

  发现矛盾即停止，由 Claude 修订设计。
- [x] **S1 诊断**（Sol；2026-11-29 完成，基线 `research/baseline-s1-20261129.md`）
  design §5 的撤回分类计数与整理统计（整理部分先留接口）。Claude 构建 Release，测平移后撤回的基线（现状一律冷路径）。
- [x] **S2 画布坐标热前像 + 混合恢复**（2026-11-29 完成 S2a–S2d；实测后追加 S2e 覆盖口径、S2f 恢复保底，见 `research/checkpoint-s2-20261129.md`）（2026-11-29 起 Astra 不可用，改由 Sol High 按子步实施；拆分见 `research/s0-kickoff-check.md` 末节与 design §8）
  - **S2a**：换采集计划、`HotTile`（设备栅格 128 瓦片 + 有效采集矩形）与读前补齐；保留旧匹配门槛与平移丢弃，旧路径照常可跑。门禁：静止笔/橡皮、Redo、焦点、负坐标裁剪；更新 `TestVisibleTileIndexAndHotScreenRects` 投影断言（注意该工程链接的是副本，产品实现要用产品探针验证）。
  - **S2b**：拆分查找、环形贴回与消费 API，先接静止成功提交。门禁：跨双缝源盒、原点不变、取消与成功消费；C2b 运动测试保持旧行为。
  - **S2c**：静止与运动的混合 Undo 共用 256 域计划与回滚（design §8.2–§8.4）；同一步删除平移丢弃与视口匹配。门禁：真前像下四类计数、`Replace`、失败保留票据、滚动像素与整帧一致、Resize/翻页/Clear 后不命中、静止全热不引入深拷贝。
  - **S2d**：运动 Redo 补隐藏态并做环形采集，候选提交后 re-arm。门禁：Undo→Redo→Undo、失败取消、补齐失败降级、同批 FIFO、原点不变。
  - 共同门禁：像素对照覆盖混合恢复、负坐标、往返平移、完全在屏外、缺块时连续撤回与重做、焦点项、`Replace`，含半透明墨迹与橡皮交界；`RunShapeRendererTests` 的 WARP 像素对照通过。
- [x] **S3 驻留范围 + 静止淘汰**（Sol；2026-11-29 完成）
  design §4.1–§4.2、§4.3 第 1–2 点与 §4.4：四向余量参数；按优先级淘汰；静止后批量淘汰驻留范围外的条目；取消范围外预绘；运动中不整理。门禁：`TestPoliciesAndUndoBudget`、`TestCompositionLru`（`ink_history_tests.cpp:49`、`:472`）补充驻留范围、pin、预算断言；淘汰可在一批之内让出；余量参数改变时驻留范围随之变化；部分淘汰后 `UndoCachePlanner` 槽数与 `usedSlotCount_` 同步；预绘建根时递归子节点计入额度。
- [x] **S4 纹理整理与释放**（2026-11-29 完成 S4a–S4c；实测后追加 S4d 模式切换不停惯性，见 `research/checkpoint-s4-20261129.md`）（改由 Sol High 按子步实施）
  - **S4a**：两池支持稳定页号与释放已空页（更新增长、策略重排与驻留遍历），不迁移活槽也能回收空页，释放后可再增长。
  - **S4b**：合成池单槽迁移与空闲调度。多页夹具验证 Add/Retain 等价、pin 不动、零新纹理、输入一步内让出。
  - **S4c**：热池单槽迁移与联合统计。验证 pending 跳过、迁移后热贴回、设备重置、页与字节下降。
  - 共同门禁：`RunWhiteboardStorageProductionTest` 增加整理与迁移后的像素一致性；整理中途设备丢失时整体废弃；Release 实测整理期间任何一帧不超过 1 个帧间隔。
- [x] **S5 终审与收尾**（2026-11-29：Sol 终审 `research/review-c2c-20261129.md`，5 项修复、2 项登记；spec 已更新；待提交授权）
  Sol 只读终审（Astra 不可用；逐条对照 `prd.md` 验收，并逐条核对 C2d `prd.md` 的缩放就绪约束）→ 修复 → 完整构建与全部相关自检（含 `RunMode`、`CheckPresentationPersistence`、`RunShapeFocusHiddenTest`）→ Release 实测平移后撤回耗时与整理前后显存。**实机检查点**：请用户确认平移后撤回的体验。更新 spec（`memory-resource-lifecycle.md`、`draw3-integration.md`），提交需用户授权；Win7、WARP 登记到最终集成清单。

## 回滚点

S1 不改行为。S2、S3、S4 分开提交，可单独撤回；S4 出问题时可以关闭整理，只保留淘汰。
