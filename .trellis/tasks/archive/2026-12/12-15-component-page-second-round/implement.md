# 组件页第二轮 · 执行计划

## 0. 开工前

- [x] 用户批准进入实现（规划阶段不改代码；临时测量可改，测完还原）。
- [x] `python ./.trellis/scripts/task.py start .trellis/tasks/12-15-component-page-second-round`。
- [x] 读 `research/current-state.md` 与 `design.md`；改代码前跑一遍 `trellis-before-dev` 读相关 spec（`native-desktop/settings-component-editor.md`、`rendering-and-ui.md` 绘制属性一节）。

## 1. 顺序

1. [x] **R2 闪烁诊断（在 R1 之前）**：按 design §2.1 加临时诊断 → 构建 → 问用户时间 → 开窗跑点击脚本（design §2.2）→ 读日志定位 → 向用户汇报根因与修复方案（若超出组件页先说明）→ 修复 → 同脚本复测 → 移除诊断，`git diff` 只剩修复。
2. [x] **R6 形状放下位置**（design §6）：`AdvanceVisuals` 加 `joining` 参数，预览传入，删除无效的按钮几何直设。
3. [x] **R5 预览笔型展开入口**（design §5）：`DrawAttributeTargets::penTypeExtension`，预览关闭。
4. [x] **R4 末端空位**（design §4）：`BuildPanelLineGaps` 有抓起项时末端延伸一格。
5. [x] **R3 颜色行优先**（design §3）：身份表 → 默认顺序 → 槽位公式 → 插入线改用网格 → 删除 `BuildPanelPairGaps` → 配置字段改名。
6. [x] **R1 布局与命中**（design §1）：列表伸到底边、底部留白、`ClaimOverlayHover` 改为本体与非空命中都挡住列表。若第 1 步的根因落在列表尺寸计算里，R1 完成后用诊断脚本复测一次（临时加回、测完移除）。
7. [x] **测试同步与必要新增**（design §7）。
8. [x] **构建与自检**（见下）。
9. [x] **开窗核验**（先问用户时间）：截图核对布局、主栏两侧卡片可点、默认颜色外观与改前截图一致（改前先截一张）、颜色/笔型/粗细/页签/形状的拖放与末端空位、预览无展开三角；抓图看外观，不只看自检。
10. [x] **Codex 独立复审**（见下），按结论修复并复核，直到无未处理的阻断/重要问题（预计 2–3 轮，第 3 轮起按收益裁定）。
11. [ ] 交用户实机验收（AC1–AC7）。

第 2–6 步改动的文件互不重叠的部分可以顺序快速推进；`Bar.ContentInstance.cpp` 被第 2、3、4、5 步共同修改，按顺序串行，不并行。

12. [x] **R7 静止跳过重复提交**（design §10）：提交缓存放行预乘回调、预览修订号进提交键；`setting_design_tests` `CheckFrameSubmission` 补用例；开窗静置核对日志；同步 `rendering-and-ui.md` 合同表。

## 2. 验证命令

- 构建：`InkeysRepo.sln`，`Debug|ARM64`，Visual Studio 安装目录中的 ARM64 原生 `MSBuild.exe`（不硬编码 VS 版本），超时 ≥ 5 分钟；检查退出码与首个错误。PowerShell 中构建时注意 `Path`/`PATH` 重复键问题（`Remove-Item Env:PATH`、`$env:MSBUILDDISABLENODEREUSE='1'`，保留原有效路径）。
- 无窗口自检（只跑受影响的子集；全量门禁只在最后跑一次）：
  - `Inkeys.exe --ui3-host-offscreen-test`（`Bar.Host.Test.cpp`：预览面板拖放、`preview.match.panel.draw.*`、`preview.surface.*`、envelope 与外按收起用例）。
  - `Inkeys.exe --ui3-attribute-dirty-test`（绘制面板顺序与脏区）。
  - `Inkeys.exe --bar-eraser-offscreen-test`（含面板配置读写用例 `Bar.EraserAttribute.Test.cpp`）。
  - `Inkeys.exe --ui3-geometry-attribute-test`（形状面板，确认实栏不受 `joining` 参数影响）。
  - golden 门禁（颜色默认外观不变应保持逐字节一致）。
  - `InkeysHeadlessTests.exe --no-window`（最后一次全量）。
  - 自检参数先 grep 核实再跑（参数全等匹配，用 `& exe | Out-File`，避免误启动产品主窗）。
- 编码检查：改动的 `.cpp/.cppm/.h` 保持 UTF-8 BOM + CRLF；`git diff --stat` 无整文件差异；扫描新增的私有区图标字符。

## 3. Codex 复审

- 模型 `gpt-6.2-sol`，`-c model_reasoning_effort=high -c service_tier=default`，`--sandbox read-only`。Astra 与 Fast 不可用。
- 简报用 Write 落盘到 `$TEMP/inkeys-codex/12-15-component-page-second-round/`，不进仓库；内容：PRD 与 design 路径、导出的 diff、作者陈述、已接受偏差、逐题作答的重点问题（每条给 问题/无问题/无法确认 + file:line）。写明“允许只读 shell 命令读文件，不得构建、运行或修改；一次只执行一条命令；不要扫 Vcpkg 等第三方目录”。
- 重点问题：
  1. R2 修复是否真正消除诊断证实的机理，有无其他触发路径。
  2. R1 `ClaimOverlayHover` 改写悬停后，列表卡片拖动、触摸滚动、点外部收起、More 规则、四种拖放是否仍正确；本体矩形与呈现几何的坐标换算是否一致。
  3. R3 身份与默认顺序拆开后，是否还有把默认列表下标当身份用的地方（含实栏白板、测试）；配置改名的全部引用。
  4. R4 候选带延伸是否会让非末尾位置误判为末尾，或越出面板。
  5. R5 实栏是否保持原状；预览菜单、帮助浮窗等由 `extensionVisible` 派生的状态是否都收住。
  6. R6 `joining` 在取消回位、放到末尾、跨页签、连续快速放下等情况下是否正确；实栏不受影响。
- 网络：直连失败时用 `HTTPS_PROXY/HTTP_PROXY=http://127.0.0.1:7890` 并在不受沙箱限制的 Bash 中运行；先用小提问探测模型是否满载。
- 每条意见读码核实后再采纳，严重度按实际影响重判；“本次引入 / 既有”分开写。

## 4. 收尾（用户实机通过后）

- [ ] 用户授权后统一签名提交（1Password 签名需在场），提交信息不加 AI 署名。
- [x] 更新 spec：`settings-component-editor.md`（§3.1 放下位置实现方式、§3.2 插入线行优先与末端空位、§3.3 新布局与命中、预览无笔型展开入口）、`rendering-and-ui.md:1691`（颜色槽行优先与默认顺序、身份表、配置字段名）。
- [ ] 12-01 任务与本任务一起按父任务安排归档。

## 5. 约束

- 只改必要行；不顺手重构、不改动画系统。
- 不在用户用机时循环开窗；成批开窗前先问时间。
- 诊断数据只写日志，不建控制台、不写 stdout。
- 全部完成并实机后统一提交，中间阶段不停下请求提交。

## 6. 执行记录（2026-12-15）

- 闪烁根因与诊断见 `research/current-state.md` §2.1；诊断代码已用 `git restore` 移除，只留修复。
- 构建：`InkeysRepo.sln` `Debug|ARM64`（`Inkeys;InkeysHeadlessTests`）通过。
- 自检：`--ui3-host-offscreen-test` checks=1145 failures=0；`--ui3-attribute-dirty-test` violations=0；`--ui3-geometry-attribute-test` failures=0；`--bar-eraser-offscreen-test` 退出码 0；`InkeysHeadlessTests.exe --no-window` 退出码 0、无 FAIL。golden 门禁未单独运行（实栏默认外观由 AttributeDirty 新断言覆盖）。
- 开窗核验：列表伸到底边、主栏浮在列表上、滚到底最后一项在主栏上方、默认颜色外观不变、颜色行优先拖放、笔型拖到末端空位、预览无笔型展开入口；拖动后已拖回默认顺序。帧首认领（复审第 2 轮修正）构建后未能开窗复核（屏幕已锁定），留给实机。
- 复审：三轮，见 `research/review-20261215.md`。
- R7（并入）：组件页静置实测跳过 60/60 帧（与首页一致），悬停、点击、开面板照常提交（截图核对）；`InkeysHeadlessTests --no-window` 通过；Codex 第 4 轮 S1–S3 无问题，两条低级意见（测试白名单漏检、规范未同步）已修。临时计数均按备份还原并重建。
- 待办：用户实机 AC1–AC7、AC10（含触摸甩动列表时点主栏）；实机通过后统一签名提交并归档。

## 收尾

- 2026-12-17：第二轮实机发现的问题已转入 `12-15-component-page-third-round` 并修正，用户实机验证通过，本任务随之结束归档（代码 7eb8cbbc，未推送）。
