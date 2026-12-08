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

## 实施记录（2026-12-05）

- C0 基线：HEAD `ac139c8f`，C 门禁 12 项 + `--bar-eraser-offscreen-test` + headless `--no-window` 全部通过（快照 `texture-c-base`）。
- C1／C7 诊断：`InkRenderer::DrawObjects()` 单调计数 `{d2dTargetBitmaps, renderTargetViews}`，`[Draw3Diag][layers]` 行末输出差值。**偏离 design §7**：计数放在渲染器，没有放进 `LayerDiagnostics`，因为创建发生在渲染器，手动合成与 DComp 共用；基线在绑定渲染器、开启诊断时重取。
- C2 普通纹理位图：`D2DTargetBitmap` + `BindD2DTarget`。手动块与后备缓冲随所有者保存；后备缓冲位图在 `ReleaseSizeDependentResources`（早于 `ResizeBuffers`）与 `CreateSizeDependentResources` 开头释放；`D2DERR_RECREATE_TARGET` 时渲染器立即释放自有缓存。资源身份由位图持有表面引用保证，不用裸指针。
- C2b：**DComp 图集缓存不启用**。依据 `IDCompositionSurface::BeginDraw` 文档“不应缓存取回的表面指针”，见 `research/atlas-cache.md`，没有写可行性用例。因此桌面 DComp 路径每次更新仍新建 1 张位图（光标图集分支为 1 个 RTV），计数断言只覆盖手动合成路径。
- C3 手动块单位图：`ManualTile::target`（`TARGET`，不带 `CANNOT_DRAW`），绘制与 `DrawBitmap` 共用。
- C4 光标 RTV：手动块 `ManualTile::rtv`、对齐临时纹理 `alignedScratchRTV`（只经 `ReleaseAlignedScratch` 与纹理一起释放）。**踩坑**：WRL `ComPtr` 的 `operator&` 转成 `ComPtr*` 时先清空原指针，最初写成 `&member` 导致缓存从不命中。门禁的计数断言抓到后，改为 `std::addressof`，并写入规范。
- C5 状态指示器：外形、遮挡遮罩、环平移几何、进度段、渐隐画刷、胶囊内侧外形缓存，键按像素几何逐值比较，计数 `drawObjectsCreated_`；调试框画刷 `InkRenderer::DebugFrameBrush`。
- C6 ClearState：Release 自检中位数 2.9–11.7 µs，低于 20 µs 判据，**不改**，见 `research/clearstate-timing.md`。局限：用自检代替了设计要求的三种手动场景各 10 秒。
- C8 测试：layers（临时纹理 RTV 同一对象；手动预热单位图；轮换重画计数不增；原生光标块 RTV 不增）；D2D 互操作（后备缓冲位图同代次命中、重建后恰好重建一次；带 HWND 时 flip 交换链 D2D 画过后 `Resize` 成功）；状态指示器（连续帧不新建；平移后缓存绘制与清空重画逐像素一致）。
- 变异：去掉代次失效、手动块不传缓存、RTV 不回写、Release 不释放后备缓冲位图（只有新增的交换链缩放用例能抓到）、状态指示器外形不命中、进度段不比原点、环平移不比原点、手动原生光标不传 RTV，结果见下条。
- 变异结果：8/8 被抓到（`mutate_c.py` + `run-mutations-c.sh`，每次跑完源码逐字还原并重新构建）。“Release 不释放后备缓冲位图”最初没被抓到（本机没有 Win7 手动合成交换链模式），于是新增交换链缩放用例，之后被抓到。Release 构建（无插桩）通过。
- 门禁：Debug C 门禁 14 项（含 `--bar-eraser-offscreen-test`、`--draw3-whiteboard-pattern-test`）+ headless 通过（快照 `texture-c-c3`）。`--ui3-shape-editor-test` 等三项 UI3 用例耗时波动大（基线那次偏快），与 B 阶段的历史耗时一致，不是回归。审查修复后的最终 Debug 门禁（快照 `texture-c-final`）：13 项与 headless 通过；`--draw3-hidden-test` 的“frozen pen model…remain fixed”失败 1 次（该轮中途机器挂起约 1.7 小时，属输入时序断言，与 C 无关），单独重跑 5 次全部通过。
- Codex 只读审查（`gpt-6.2-sol` high default，`review-c-report.md`）结论“修复后交付”，无阻塞：
  1. D2D 重建后旧缓存仍存活：渲染器自有缓存立即释放，块缓存按代次重建，已记入规范；
  2. 环境切换时诊断差值串会话：基线在绑定时重取，残余口径问题记入规范；
  3. 手动重画断言漏掉原生光标与单位图：已补；
  4. 状态指示器缺键失效的像素用例：已补；
  5. C6 样本范围小于设计要求：已如实记录；
  6. 交换链自检恢复顺序：已改为先释放第二个渲染器，再恢复主渲染器。
- 实机验收（用户 2026-12-05）：通过，授权提交。C 与 A、B 一样保持 in_progress，等整棵树收尾时一起归档。
