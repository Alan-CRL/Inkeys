# C 执行计划

前置：A、B 已完成并合入（规划审核建议严格按 A → B → C → D 合入：B 与 C 都改层位图与调试绘制，C 与 D 都动状态指示器）。命令见父任务 `research/tooling.md`。

## 步骤

- [ ] C0 基线：构建 + 门禁，存快照 `texture-c-base`。
- [ ] C1 诊断计数（design §7）。
- [ ] C2 普通纹理位图随所有者保存（手动块、scratch、后备缓冲；后备缓冲位图在 `ResizeBuffers` 前释放）。构建 + `--draw3-layers-test`、`--draw3-hidden-test`、`--draw3-renderer-pixel-test`，以及窗口尺寸变化相关用例。
- [ ] C2b DComp 图集缓存可行性用例：同一图集多块、不同偏移、图集重分配下，跨 `EndDraw` 复用派生位图／RTV 的读回结果。通过才启用图集缓存，否则 DComp 路径保持每次新建，结论写入 `research/atlas-cache.md`。
- [ ] C3 手动块单位图（§2）。构建 + `--draw3-ulw-pipeline-test`、`--draw3-layers-test`。
- [ ] C4 光标 RTV 缓存（§3）。构建 + `--draw3-laser-resources-test`、`--draw3-hidden-test`。
- [ ] C5 状态指示器缓存（§4）与调试画刷（§5）。构建 + 主栏相关自检。
- [ ] C6 ClearState 计时与结论（§6），Release 构建实测；按判据决定是否改。
- [ ] C7 失效验证：设备丢失、环境切换、层释放；变异：去掉“设备代次变化清空”应被抓到。
- [ ] C8 收尾门禁（Debug + Release，全量）；规范更新 `memory-resource-lifecycle.md`（缓存失效规则）、`ui3-render-diagnostics.md`（新计数）。
- [ ] C9 独立审查：Claude 读 diff → Codex（Sol High，read-only）→ 修复。
