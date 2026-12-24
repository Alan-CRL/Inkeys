# S4：产品静态库分层与 CI 适配

父任务：`.trellis/tasks/12-22-test-architecture-rebuild`。需求编号、裁定与总体设计以父任务的 `prd.md`、`design.md` 为准，本文只写本阶段范围。

依赖：S1、S3，且两者已稳定。对应 R10、R1。

## 范围

- 新建 `Inkeys/InkeysBase.vcxproj` 与 `Inkeys/InkeysApp.vcxproj` 两层静态库（划分见 `design.md` §3.1），源文件不移动；`Inkeys.vcxproj` 保留入口、资源、着色器、清单与链接设置。
- 依赖链接器指令才生效的文件留在 exe 工程，已知有 `Draw3.Win7Compat.cpp`，迁移前全量排查同类。
- 5 个 `*_TESTING` 宏与 `INKEYS_ENABLE_UI3_PRESENTATION_HARNESS` 收敛为一个开关，发布构建关闭。
- 消除 9 个重名符号（清单见 `design.md` §3.1）。
- 测试程序改为引用静态库并按领域拆分，删除重复的产品源码清单。
- CI：入口仍为 `Inkeys/Inkeys.vcxproj`，只构建、不运行测试。

## Acceptance Criteria

- [x] 测试工程不再编译任何产品源文件；纯逻辑测试只依赖 `InkeysBase`，改动叶子模块后构建它们不会触发 `InkeysApp`。
- [x] 改动叶子模块后，纯逻辑测试的构建时长不高于迁移前（基线见 `research/baseline-timing.md`）。  
  → 改叶子模块后，纯逻辑测试只重编基础库。
- [x] 迁移前后，Win32、x64、ARM64 三个 Release 产物的导入表、延迟加载表、内嵌资源逐项一致；不含测试入口。  
  → 资源与延迟加载逐项一致；导入函数减少 18 个，全部是自检专用，没有新增，见 §7。
- [x] 按 CI 相同命令行在本地构建三个架构通过，`Inkeys.pdb` 与内嵌 `PptCOM.dll` 检查通过。  
  → 见 §7。
- [x] 新增一个产品源文件后，产品与测试都能用到它，只需登记一次。
- [ ] 本阶段单独成一个提交，可整体回退。  
  → 提交待用户在场签名。S3 的 C++ 部分与本阶段合为一个可整体回退的提交，原因见 `design.md`。
- [ ] Win7 启动列为待实机项，完成前不宣称已验证。  
  → 待实机。
