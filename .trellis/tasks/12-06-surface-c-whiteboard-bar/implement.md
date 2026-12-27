# C 执行计划

前置：A、B 已提交；父 Q2 已确认。

- [ ] C0 拆分清单 `research/c0-external-split.md`；基线快照 `surface-c-base`。
- [ ] C1 尺寸档切换抽成桌面/宿主共用入口；桌面门禁全绿。
- [ ] C2 宿主分支改走管线，删除自写分类；宿主离屏用例（快照重发、工具按钮内移动、属性面板悬停）。
- [ ] C3 删除非宿主外部帧分支，迁移相关测试到宿主路径。
- [ ] C4 Draw3 独立准入信号、修订确认链、空批次收尾；`--draw3-layers-test` 新断言。
- [ ] C5 `bar.hosted.partial-damage-matches-full` 扩展场景；变异 3 项。
- [ ] C6 规范：`whiteboard.md` §3.1（三块判定改为管线计划、准入信号）、`ui3-layers.md` §4（Draw3 图层呈现适配）。
- [ ] C7 审查、Release 构建；**用户实机（A+B+C 合并）**：U1、U2 复现步骤、红/绿框、悬停观感、尺寸档切换、三处光源；白板开窗自检需先问用户。授权后提交。

门禁：A 门禁 + `--draw3-whiteboard-window-test`（开窗，先问）、`--draw3-environment-retarget-test`、`--page-control-hidden-test` + headless `--no-window`。
回滚点：C2、C4 各存快照。
