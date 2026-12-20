# F 执行计划

前置：A–E 已提交。

- [ ] F0 映射表 `research/f0-preview-mapping.md`；基线快照 `surface-f-base`。
- [ ] F1 主光锚点与笔色光改用主栏共享入口（行为不变）。
- [ ] F2 悬停/按压改为状态 + 对账对象。
- [ ] F3 预览帧编排改走管线 + `TexturePresenter`；设置宿主改按管线计划重画。
- [ ] F4 逐像素用例、变异 2 项、检索验收。
- [ ] F5 规范：`settings-component-editor.md` §3.1（预览是管线上的一个表面）。
- [ ] F6 审查、Release；用户实机（组件页）；授权后提交。

门禁：`--ui3-host-offscreen-test`（`preview.*`）、组件页相关自检（以 `IdtMain.cpp` 实际参数为准，F0 列出）+ headless `--no-window`。
