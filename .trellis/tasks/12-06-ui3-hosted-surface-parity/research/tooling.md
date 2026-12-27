# 工具与命令（UI3 表面统一帧管线任务树）

工作目录：`%TEMP%\inkeys-codex\surface\`（不进仓库）。临时目录被清理时按本文重建。所有命令在 Windows 11 ARM64、VS 18 Community 上验证过（子任务 A，2026-12-07）。

## 1. 构建 `build.ps1`（Debug|ARM64，完整 Solution）

```powershell
param([string]$Config = 'Debug', [string]$Log = "$env:TEMP\inkeys-codex\surface\build-debug.log", [string]$Repo = 'D:\Project\Inkeys\Repo\Inkeys')
$saved = $env:Path
Remove-Item Env:PATH -ErrorAction SilentlyContinue
$env:Path = $saved
$env:MSBUILDDISABLENODEREUSE = '1'
$msbuild = 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\arm64\MSBuild.exe'
for ($attempt = 1; $attempt -le 3; $attempt++) {
  & $msbuild "$Repo\InkeysRepo.sln" /t:Build "/p:Configuration=$Config" /p:Platform=ARM64 /m /nologo /v:minimal /clp:ErrorsOnly`;Summary 2>&1 | Out-File -Encoding utf8 $Log
  $code = $LASTEXITCODE
  if ($code -ne 0 -and (Select-String -Path $Log -Pattern 'LNK1000|LNK1104' -Quiet) -and $attempt -lt 3) {
    Get-ChildItem "$Repo\Build\ARM64\$Config\*.ilk" -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue
    continue
  }
  break
}
"EXIT=$code" | Out-File -Append -Encoding utf8 $Log
exit $code
```

- 调用：`powershell -NoProfile -ExecutionPolicy Bypass -File "$env:TEMP\inkeys-codex\surface\build.ps1" -Log "...\build-<tag>.log"`；Release 加 `-Config Release`。日志末行 `EXIT=<code>`，首个错误用 `grep -E "error C|error LNK"` 定位。
- 完整构建约 5–10 分钟，超时至少 10 分钟。构建期间不要改源码，也不要与另一轮构建或变异并发（锁 pdb、改同一文件）。

## 2. 产品自检 `selftest.ps1`

- 参数 `-Exe`（默认 Debug 的 `Inkeys.exe`）、`-Tests`（逗号分隔）、`-OutDir`。对每个参数：先确认 `IdtMain.cpp` 里逐字存在 `L"<参数>"`，否则跳过（防止未知参数启动产品窗口）；用 `& $Exe $t 2>&1 | Out-File` 运行，打印 `exit=<code> (<秒>s)`。
- 不要用 `Start-Process`（参数尾空格会误启动产品）。
- 开窗自检（`--draw3-whiteboard-window-test` 等）会弹窗抢前台：成批运行前先问用户。

## 3. headless `headless.ps1`

- 参数 `-Mode`（`--no-window` 或 `--all`）、`-Tag`、`-Exe`（默认 Debug 的 `InkeysHeadlessTests.exe`）。在 exe 所在目录运行，输出写 `headless\<mode>-<tag>.log`，打印 exit 与耗时。
- `--no-window` 约 10 分钟；**只在失败时打印 `FAIL` 行**，验收看 `grep -c FAIL` 为 0 且 exit=0。表面管线用例前缀 `surface:`（`present_decision_tests.cpp` 的 `TestSurfaceDemandClassification`），在前 150 秒内跑到。

## 4. 门禁 `gate.ps1`

- 参数 `-Tag`、`-Tests`、`-NoHeadless`、`-Config`。依次跑 `selftest.ps1`（输出 `selftest-<tag>\`）与 `headless.ps1 --no-window`。
- A 门禁列表（各子任务在 `implement.md` 里追加自己的）：
  `--draw3-hidden-test,--draw3-layers-test,--draw3-ulw-pipeline-test,--draw3-laser-resources-test,--draw3-shape-focus-hidden-test,--ui3-shape-editor-test,--ui3-idle-capacity-test,--ui3-host-offscreen-test,--ui3-bottom-dock-transition-test,--page-control-hidden-test,--ui3-attribute-dirty-test`
- 完整一轮约 25 分钟（`--ui3-shape-editor-test` 300–480 秒、三项离屏宿主各约 150 秒）。负载高时 `--draw3-hidden-test` 的激光与落笔冻结计数偶发失败，重跑通过即可（已知抖动）。
- 最小宿主示例统计（`surface.minimal-host`）在 `--ui3-host-offscreen-test` 内，失败会使 exit 非 0。

## 5. 变异 `mutate_a.py`（A 的模板，后续子任务复制改名）

- 结构：`MUTATIONS = { 名称: (原文片段, 替换片段) }`，片段以 `T = chr(9)`、`N = chr(10)` 拼接（**不要**在 Bash heredoc 里写 Python：`\n`、`\r` 会被吃掉）；先读源文件 `decode('utf-8-sig')` 并把 CRLF 转 LF，断言每个片段唯一出现；`--check` 只校验锚点。
- 每项：写回带 BOM + CRLF 的变异源码 → 只构建 `InkeysHeadlessTests.vcxproj`（同一 MSBuild，`/p:SolutionDir=<repo>\`，环境里去掉 `PATH`）→ 运行 `InkeysHeadlessTests.exe --no-window` 150 秒 → 含 `FAIL` 且含 `surface` 的行即“被抓到”。`finally` 写回原文件并再构建一次（`restore build exit=0`）。
- 每项约 2.6 分钟。结果文件名写在脚本末尾；**只跑部分项时会覆盖同名结果文件**，先改名或另存。
- 源码改动后锚点会失效（编译失败 ≠ 被抓到）：失败项先看 `build-mut-<名>.log`。
- 等价变异要在实施记录里写明理由。

## 6. Codex 只读复审 `run-codex-review.sh`

```bash
#!/usr/bin/env bash
# 用法：run-codex-review.sh <tag> <model> <effort> <sandbox> <brief.md> [extra-brief.md ...]
set -u
DIR="$(cd "$(dirname "$0")" && pwd)"
cd "$DIR" || exit 2
TAG="$1"; MODEL="$2"; EFFORT="$3"; SANDBOX="$4"; shift 4
CODEX="$LOCALAPPDATA/Programs/OpenAI/Codex/bin/codex.exe"
WORKDIR="${CODEX_CD:-D:\\Project\\Inkeys\\Repo\\Inkeys}"
if [ "${USE_PROXY:-0}" = "1" ]; then export HTTPS_PROXY=http://127.0.0.1:7890 HTTP_PROXY=http://127.0.0.1:7890; fi
cat 00-review.md "$@" | "$CODEX" exec -C "$WORKDIR" -m "$MODEL" \
  -c "model_reasoning_effort=$EFFORT" -c service_tier=default --sandbox "$SANDBOX" \
  -o "$DIR/$TAG-report.md" - > "$DIR/$TAG.log" 2>&1
CODE=$?
echo "CODEX_EXIT=$CODE tag=$TAG" | tee -a "$DIR/$TAG.log"
exit $CODE
```

- 调用：`cd "$TEMP/inkeys-codex/surface" && USE_PROXY=1 bash run-codex-review.sh <tag> gpt-6.2-sol high read-only <brief.md>`。本机直连 WebSocket 会失败，需要 `USE_PROXY=1`，且 Bash 工具要关沙箱。每轮约 10–20 分钟。
- `00-review.md` 是通用约束（只读审查者、证据 `file:line`、阻塞/重要/建议、中文 3000 字内、末尾“总体结论：可以交付 / 修复后交付 / 需要返工”、超大文件用 `git diff` 定位不要通读）。**基线提交要改成本子任务开工时的 HEAD**（A 提交后为 `d4ac80fa`）。
- 简报（`review-<子任务>-brief.md`）写本轮改了什么、作者声称的等价性（请 Codex 逐条判定）；修复轮的简报只列上一轮问题与修法。
- 变异运行期间不要启动 Codex（源码正被改写）。门禁与 Codex 可以并行。
- Codex 报告是线索不是结论：每条都要对照代码自己核实；只出现在“违反 §7.1 同步合同的调用序列”上的问题，判断是否属于 C（多份在途计划）。

## 7. 树快照（不提交）

```bash
export GIT_INDEX_FILE="$TEMP/inkeys-codex/surface/snap.index"
git read-tree HEAD && git add -A Inkeys InkeysHeadlessTests .trellis && TREE=$(git write-tree)
unset GIT_INDEX_FILE; echo "<tag> $TREE" >> "$TEMP/inkeys-codex/surface/snapshots.txt"
```

还原单个文件：`git restore --source=<树> --worktree -- <路径>`。**不要**用 `git show 树:路径 > 文件`（会写成 LF）。

## 8. 编码与换行检查

- 改动的 `.cpp/.cppm/.h` 必须 UTF-8 BOM + CRLF；`.trellis` 下的 md 保持各自原样（多为无 BOM、LF；`prd.md` 等少数为 CRLF）。
- 检查：`python -I -c "b=open(p,'rb').read(); print(b[:3]==b'\xef\xbb\xbf', b.count(b'\r\n'), b.count(b'\n'))"`。Git Bash 里 `grep -c $'\r$'` 计数不可靠。
- 含中文的编辑用 Edit 工具；不要用 `sed -i`（会转 LF）。
