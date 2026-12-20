# 实施与验证计划

评审[设计稿](smart-drawing-preview.html)后再进入实施。已获批准并实施。

- [x] S1 复查绘制子页枚举、入口、页头、返回、路由和滚动记录。用原有详情机制替换旧的四行，避免增设侧栏节点。
- [x] S2–S5（含 S3a）迁移原配置行及写回，复用内联控件，绘制对照图、补边再识别、乱序拼矩形、重叠圆弧三页轮播、图形集和停留过程。保留各项独立性。核对现有文案键的其他使用位置，按既有流程完成各语言同步。
- [x] 核对虚线两侧均为三段。检查轮播顺序、首尾循环、自动切换、圆点仅指示当前页、关闭动效时的直接切换和滚出视口时的行为。核对三页高度一致，整段圆弧重描和乱序拼边在窄窗可辨识。
- [x] S6 通过无窗口设置测试核对路由、返回、开关组合、优先级、长翻译、窄宽布局、主题、缩放和收起时的高度。特别检查详情提前返回造成的旧值覆盖、图例被误当作控件以及不同页面共用滚动位置。
- [x] 执行 `pwsh -File Scripts/i18n.ps1 check` 和 `git diff --check`。动态定位 Visual Studio 原生 ARM64 MSBuild，在同一 PowerShell 调用按仓库要求规范化 PATH 并确认搜索路径有效，设置 MSBUILDDISABLENODEREUSE=1。运行 `MSBuild.exe InkeysRepo.sln /m /p:Configuration=Debug /p:Platform=ARM64`，允许至少 5 分钟，核对退出码与首个错误。运行 `.\Build\ARM64\Debug\InkeysHeadlessTests.exe --no-window`。
- [x] 核对设置相关规范、原始编码、换行和差异范围。未经明确要求不启动 GUI。若需回退，仅还原本任务的导航、行布局、翻译及相关测试，原设置键无需迁移。

## 验证记录

- Debug | ARM64 解决方案构建通过。首次主程序和后续测试程序链接各出现一次 LNK1104，核对目标文件状态并沿用原配置重试后通过。修正了图示高度的类型转换警告。
- InkeysHeadlessTests.exe --no-window 通过。新增 CheckSmartDrawing 复用多语言设置控件测试，覆盖宽窄布局、深浅色、三页等高与循环、裁剪停计、独立折叠和优先级保持。CheckDrawingSubpageScroll 增加智能绘图的滚动隔离与恢复。
- 20 种语言资源同步及检查、Trellis 校验、Git 差异和检出格式检查通过。未启动交互式 GUI，未进行实机手写或视觉验收。
