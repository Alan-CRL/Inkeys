# 执行与验证顺序

实施和复审时，按需从 .trellis/spec/native-desktop/ 原文件查阅超出自动加载长度的规范。检索 draw3-integration.md、draw3-cursors.md 中的合成、白板与光标规则，ui-pointer-session.md 的触控和主栏路由，rendering-and-ui.md 的设置窗口及设备生命周期。涉及冲突的 settings-component-editor.md、whiteboard.md 和 configuration-i18n-and-assets.md 按需对照两端原文。

1. [x] 收到本版计划的实施确认后，执行下列检查。核对任务、分支、工作区及预演，若新增改动影响原方案先更新计划。确认无覆盖风险后执行 task.py start。

```powershell
python .trellis/scripts/task.py validate .trellis/tasks/12-17-merge-draw2-into-draw
git status --short --branch
git rev-parse HEAD refactoring/draw2
git merge-base HEAD refactoring/draw2
git merge-tree --write-tree --name-only HEAD refactoring/draw2
```

2. [x] 在 refactoring/draw 执行 `git merge --no-ff --no-commit refactoring/draw2`。核对 MERGE_HEAD 与预期来源。用 `git ls-files -u` 和各路径的 :1:、:2:、:3: 对照祖先、目标、来源。预演退出码 1 表示有冲突，实际合并报错时检查原因及合并状态。
3. [x] 按 design.md 先统一 R2 的声明、调用、历史处理及两侧断言，再处理 R3 的三个冲突块和 R1 文档。核对 R4 自动合并和配置兼容性。必要时补最小回归用例，保留原编码、换行和关键中文注释。仅将本次解决的路径加入索引。
4. [x] 检查下列结果。无未合并路径，变更中无遗留冲突标记。对照 HEAD 和 MERGE_HEAD 逐项审查差异，区分源分支已有问题与合并造成的问题。

```powershell
git ls-files -u
git diff --check
git diff --cached --check
git diff --cached --stat HEAD
git diff --cached --stat MERGE_HEAD
pwsh -File .\Scripts\i18n.ps1 check
```

5. [x] 使用 Visual Studio ARM64 原生 MSBuild 构建 InkeysRepo.sln 的 Debug|ARM64，允许至少 5 分钟。同一 PowerShell 进程先规范化 PATH，逐项记录退出码。失败先定位首个有效错误，区分环境与源码。构建成功后运行无窗口测试。

```powershell
$locator = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$msbuild = & $locator -latest -products '*' -find 'MSBuild\Current\Bin\arm64\MSBuild.exe' | Select-Object -First 1
if (-not $msbuild) { throw '未定位 ARM64 MSBuild，请核对本机 VS 安装路径' }
$buildPath = $env:Path
Remove-Item Env:PATH -ErrorAction SilentlyContinue
if (-not $env:Path) { $env:Path = $buildPath }
if (-not $env:Path) { throw '构建环境缺少有效 PATH' }
$env:MSBUILDDISABLENODEREUSE = '1'
& $msbuild .\InkeysRepo.sln /m /p:Configuration=Debug /p:Platform=ARM64
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
.\Build\ARM64\Debug\InkeysHeadlessTests.exe --no-window
exit $LASTEXITCODE
```

6. [x] 核对 Draw3 损伤、设置组件及手掌反馈、Bar、配置用例实际执行情况。对 GUI、真实触控与 PPT 放映等无法由无窗口测试证明的行为单列说明。记录修复与复验结果。
7. [x] R5 最后通过 T3 原生 delegate_task 新建独立只读 review，使用共享工作区查看未提交结果。目标 providerInstanceId 为 codex，model 为 ccs-xxy-codex/gpt-6.2-sol。以 `Active task: .trellis/tasks/12-17-merge-draw2-into-draw` 开头，提供两端提交、候选索引树（git write-tree）、未暂存差异、验收项及验证证据。要求独立检查两侧差异、自动合并遗漏和测试有效性，报告位置、触发条件、影响和证据。禁止修改或递归委派。指定模型不可用时报告，不自行替换。
8. [x] 主会话逐条核实，修复确认的合并问题并重跑受影响检查。若候选发生实质变化，用同一指定模型发起新的独立复审覆盖最终差异。核对最终状态、残余风险和未验证项，保持未提交，等待用户另行授权提交。

## 执行记录（2026-12-17）

目标 1d5740215，来源 21448a2ad，暂存树 0420bd3af59c875b72a4c9331f34820ca8e91787。五处冲突文件均已解决。未合并路径和未暂存的跟踪文件均为空，工作区与暂存区差异检查通过。保留合并状态，未创建提交。

- Draw3 在通用分块判断中合并编辑器未上屏的局部损伤，预绘与就地更新均保留整块回退。补测局部光栅不可用时的输出。
- 设置页保留底部预览、插件目录与图标、手掌反馈及设备清理。索引涵盖两侧记录，会话 205–212 均保留，未引入新重复编号。
- ARM64 原生 MSBuild 构建 InkeysRepo.sln Debug|ARM64 通过，332 个警告，0 个错误。20 语言检查、完整 --no-window 和下列四项离屏测试均退出 0。
- shape-p34-ui  scenes=552 commits=8102 checks=346929 failures=0
- shape-p2-ui  Geometry UI checks=1692202 frames=144 failures=0
- ui3-host  checks=1183 failures=0
- ui3-attribute-dirty  SUMMARY hr=0x0 steps=89 frames=4190 compared=4169 violations=0 prodViolations=0 purity=0 shadowFrames=10830

指定模型 model:codex/ccs-xxy-codex/gpt-6.2-sol 分两次审阅合并代码摘录及自动合并差异和测试证据，未发现可证实的合并回归。其本地读取工具在命令执行前失败，未能自行核对完整暂存树。主会话已核对最终树及两侧差异。真实窗口中预绘与备用纹理连续拒收后恢复、长插件列表与触摸交互、设备重建和实际 PPT 放映尚未实机验证。

用户确认提交后，已创建双亲合并提交 26e8e74b94d363356bb4608f422e64d07147d5bd。提交树与验证版本一致。
