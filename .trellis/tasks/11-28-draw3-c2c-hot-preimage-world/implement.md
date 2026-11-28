# C2c 实施计划

**前置**：C2a、C2b 已完成并归档。分工、Codex 模型与 `service_tier`、简报固定约束、构建配置、每步门禁全部沿用 C2a `implement.md` 开头的约定；新增像素 pass 时的门禁补充沿用 C2b `implement.md`。

## 步骤

- [ ] **S0 开工核对**（Sol，只读）
  对照 `design.md` 核对 C2b 合入后的代码：
  - 热前像全部采集点、匹配点、丢弃点（R4 清单）。
  - 撤回事务（C2b 运动中路径）与就绪表的接口。
  - 合成池与热前像池的纹理页结构、槽位引用持有者（节点、热前像瓦片、SRV/RTV）、pin 机制。
  - C2b 预绘队列与静止判定的入口。

  发现矛盾即停止，由 Claude 修订设计。
- [ ] **S1 诊断**（Sol）
  design §5 的撤回分类计数与整理统计（整理部分先留接口）。Claude 构建 Release，测平移后撤回的基线（现状一律冷路径）。
- [ ] **S2 画布坐标热前像 + 混合恢复**（Astra）
  design §2–§3：`HotTile` 改为世界 128 瓦片坐标 + 有效采集矩形；匹配键去掉视口与尺寸；采集前 `EnsureReady`；删除平移相关丢弃；按 256 写域分流的混合恢复；运动中撤回优先拷回（计入脏矩形）；事务与回滚。门禁：
  - 像素对照：混合恢复、负坐标、往返平移、完全在屏外、缺块时连续撤回与重做、焦点项、`Replace`，含半透明墨迹与橡皮的交界。
  - 拖动、惯性、`TranslateViewport` 后撤回命中（计数）；Resize、翻页（含 PPT 同 lane）、Clear 后不命中。
  - 票据在提交时才消费；失败时已写写域全部回滚，回滚失败置 `Missing`；计数只统计已提交的结果。
  - 更新 `TestVisibleTileIndexAndHotScreenRects`（`inkStrokeModelerTestTests/ink_history_tests.cpp:421`）的投影断言；`RunShapeRendererTests` 的 WARP 像素对照通过。
- [ ] **S3 驻留范围 + 静止淘汰**（Sol）
  design §4.1–§4.2、§4.3 第 1–2 点与 §4.4：四向余量参数；按优先级淘汰；静止后批量淘汰驻留范围外的条目；取消范围外预绘；运动中不整理。门禁：`TestPoliciesAndUndoBudget`、`TestCompositionLru`（`ink_history_tests.cpp:49`、`:472`）补充驻留范围、pin、预算断言；淘汰可在一批之内让出；余量参数改变时驻留范围随之变化；部分淘汰后 `UndoCachePlanner` 槽数与 `usedSlotCount_` 同步；预绘建根时递归子节点计入额度。
- [ ] **S4 纹理整理与释放**（Astra）
  design §4.3 第 3–4 点：选存活最少的页，逐槽迁移到其他页空闲槽，更新全部引用，页空后释放；不新分配；pin 不动；每步可让出；设备丢失时整体重置。门禁：
  - `RunWhiteboardStorageProductionTest`（`Draw3.DrawingController.cpp:13926`）增加局部整理与迁移后的像素拷回或重放一致性。
  - 用确有可释放整页的夹具：整理前后应用持有的纹理字节数下降；整理过程中分配计数为零；未提交票据与 pin 的槽未被移动；整理中途设备丢失时整体废弃。
  - 整理期间任何一帧不超过 1 个帧间隔（Release 实测）。
- [ ] **S5 终审与收尾**
  Sol 只读终审（逐条对照 `prd.md` 验收，并逐条核对 C2d `prd.md` 的缩放就绪约束）→ 修复 → 完整构建与全部相关自检（含 `RunMode`、`CheckPresentationPersistence`、`RunShapeFocusHiddenTest`）→ Release 实测平移后撤回耗时与整理前后显存。**实机检查点**：请用户确认平移后撤回的体验。更新 spec（`memory-resource-lifecycle.md`、`draw3-integration.md`），提交需用户授权；Win7、WARP 登记到最终集成清单。

## 回滚点

S1 不改行为。S2、S3、S4 分开提交，可单独撤回；S4 出问题时可以关闭整理，只保留淘汰。
