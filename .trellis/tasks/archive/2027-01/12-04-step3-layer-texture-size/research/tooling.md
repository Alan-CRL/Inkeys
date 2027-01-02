# 工具与命令（纹理尺寸任务树）

工作目录：`%TEMP%\inkeys-codex\texture\`（不进仓库）。脚本复制自第3步的 `%TEMP%\inkeys-codex\step3\`，默认日志路径已改为 texture。临时目录被清理时，按下文内容重建即可。

## 构建（Debug|ARM64，完整 Solution）

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File "$env:TEMP\inkeys-codex\texture\build.ps1" -Log "$env:TEMP\inkeys-codex\texture\build-<tag>.log"
```

- 内容：规范化 `Path`／`PATH`，`MSBUILDDISABLENODEREUSE=1`，用 VS 18 的 ARM64 原生 MSBuild 构建 `InkeysRepo.sln`；遇 `LNK1000`／`LNK1104` 删 `.ilk` 重试（最多 3 次）；日志末尾 `EXIT=<code>`。
- Release：加 `-Config Release`。超时至少 10 分钟；不要与 Codex 或另一轮构建并发（会锁 pdb）。

## 产品自检（`Inkeys.exe --xxx`）

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File "$env:TEMP\inkeys-codex\texture\selftest.ps1" -Tests "--draw3-hidden-test,--draw3-layers-test" -OutDir "$env:TEMP\inkeys-codex\texture\selftest-<tag>"
```

- 脚本只运行 `IdtMain.cpp` 中逐字存在的参数（防止误启动产品）。不要用 `Start-Process`（参数尾空格会误启动产品）。
- **开窗自检**（`--draw3-whiteboard-window-test` 等会弹窗抢前台）：成批运行前先问用户是否在用机；锁屏时会假失败。

## headless

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File "$env:TEMP\inkeys-codex\texture\headless.ps1" -Mode --no-window -Tag <tag>
```

- `--no-window` 约 5 分钟；`--all` 含窗口用例（窗口合同里有 5 条已登记的环境相关失败，见第3步父任务 prd）。

## 门禁组合

- **A 门禁**：`--draw3-hidden-test,--draw3-layers-test,--draw3-ulw-pipeline-test,--draw3-laser-resources-test,--draw3-shape-focus-hidden-test,--ui3-shape-editor-test,--ui3-idle-capacity-test,--ui3-host-offscreen-test,--ui3-bottom-dock-transition-test` + headless `--no-window`；白板相关再加 `--draw3-whiteboard-window-test`（开窗，先问用户）。
- **B 门禁**：A 门禁 + `--page-control-hidden-test,--ui3-attribute-dirty-test,--draw3-environment-retarget-test`。
- **C 门禁**：A 门禁 + `--draw3-renderer-pixel-test,--draw3-renderer-commit-failure-test,--draw3-environment-retarget-test`。
- **D 门禁**：`--bar-eraser-offscreen-test,--ui3-geometry-attribute-test,--ui3-attribute-dirty-test,--page-control-hidden-test,--ui3-host-offscreen-test,--ui3-idle-capacity-test` + headless `--no-window`。
- **全量门禁**：IdtMain 中全部 `--draw3-*`、`--ui3-*`、`--page-control-hidden-test`、`--bar-eraser-offscreen-test` 等自检（基准、benchmark 类除外）+ headless `--all`；Debug 与 Release 各一次。

## 树快照（不提交）

```bash
export GIT_INDEX_FILE="$TEMP/inkeys-codex/texture/snap.index"
git read-tree HEAD && git add -A Inkeys InkeysHeadlessTests Scripts .trellis && TREE=$(git write-tree)
unset GIT_INDEX_FILE; echo "<tag> $TREE" >> "$TEMP/inkeys-codex/texture/snapshots.txt"
```

还原单个文件：`git restore --source=<树> --worktree -- <路径>`（按 autocrlf 还原 CRLF）。**不要**用 `git show 树:路径 > 文件`（会写成 LF）。

## Codex

```bash
cd "$TEMP/inkeys-codex/texture" && bash run-codex.sh <tag> gpt-6.2-sol high read-only <brief.md>
```

- 脚本把 `00-common.md` 与简报拼接后交给 `codex exec`（`service_tier=default`），报告写 `<tag>-report.md`，日志 `<tag>.log`。
- `00-common.md` 当前是“只读审核”约束；若让 Codex 写代码，换成第3步 `step3\00-common.md` 那份“实现者”约束（改路径）。
- codex-cli 0.174.0；fast 最近一次说明不可用（`default`）；Astra 可用性开工时问用户。
- Codex 沙箱通常不能启动进程（不能构建、不能跑测），构建与测试由主 Agent 做。

## 编码与换行

- 改动的 `.cpp/.cppm/.h/.inl` 必须 UTF-8 带 BOM + CRLF。
- 改含中文的文件用 Edit 工具；Git Bash 的 `sed -i` 会把 CRLF 改成 LF；`perl -CSD` 内嵌中文会乱码；Bash heredoc 会吃掉反斜杠（`\t`、`\n`），含转义的脚本用 Write 落盘再执行。
- 改完用 `file <路径>` 确认 “with CRLF line terminators”。

## A 阶段新增的脚本与踩坑（2026-12-05）

工作目录新增（丢失时按说明重建）：

- `gate.ps1 -Tag <tag> [-Tests "--a,--b"] [-NoHeadless] [-Config Release]`：默认跑 A 门禁 9 项非开窗自检 + headless `--no-window`。从 Git Bash 调用：`powershell -NoProfile -ExecutionPolicy Bypass -File "C:/Users/alan-/AppData/Local/Temp/inkeys-codex/texture/gate.ps1" -Tag x`（用正斜杠绝对路径；`$(cygpath -w "$TEMP")\\...` 拼接会丢反斜杠）。日志 `selftest-<tag>\<test>.log`、`headless\no-window-<tag>.log`。
- `mutate.py <id>` + `run-mutations.sh <id...>`：逐个变异（逐字替换、必须恰好命中一次）→ 构建 → `--draw3-layers-test` → 还原（备份 `tp.bak`／`pl.bak`）→ 最后重建；结果 `mutation-results.txt`。B 的变异照此加条目即可；跑完用 `cmp` 确认源码逐字还原。
- `run-codex-review.sh <tag> gpt-6.2-sol high read-only <brief.md>`：拼接 `00-review.md`（只读**代码审查**约束，结论“可以交付实机／修复后交付／需要返工”）与简报；`00-common.md` 仍是规划审核约束。A 的简报 `review-a-brief.md` 可作模板（“作者陈述 + 已做变异 + 重点审查的事务路径”）。
- `verify_move.py`：从 `git show HEAD:` 取原段、去一级缩进，与新函数体做 unified diff，核对“原样搬移”。B3 拆观察段可照改。
- `withdrawal_dbg.py add|remove`：给某个测试函数的每个 `return false;` 临时加编号输出定位失败步骤，用完 `remove`。

踩坑：

- **构建期间不要改源码**：MSBuild 增量依据时间戳，编译开始后改动的文件可能被判定为已最新而漏编。等构建结束再改。
- **门禁或自检在跑时不要构建**：会替换正在运行的 exe／锁文件。
- Windows PowerShell 5.1 按 ANSI 读无 BOM 的 `.ps1`：中文注释会吞掉下一行。脚本里只写英文注释。
- `perl -pe` 替换串里的 `\n` 会变成真实换行（打断 C++ 字符串字面量）；含转义的批量改动用 Write 落盘的 Python 脚本。
- `--draw3-hidden-test` 的 “completed laser maps to the drawing kind / cancelled stroke …” 两条偶发失败（`WaitUntil` 时序，多见于与其他自检并发时），单独重跑通过；新增断言须连跑几次查稳定性。
- `--ui3-shape-editor-test` 单项约 6 分钟；完整 A 门禁约 15–20 分钟；Release 全量构建约 6 分钟。
