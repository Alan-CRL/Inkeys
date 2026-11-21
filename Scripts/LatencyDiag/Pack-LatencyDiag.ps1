[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][ValidateSet('arm64', 'x64', 'x86')][string]$Arch,
    # 可选：一份 Inkeys 构建输出目录（含 Inkeys.exe），整体复制到包内 Inkeys\ 下，便于在目标机直接运行同一构建。
    [string]$InkeysDir,
    [switch]$NoBuild
)

# 打包诊断工具到 Build/Tools/LatencyDiag/package-<arch>/：LatencyDiag.exe、同架构 StressLoad.exe、
# d3dcompiler_47.dll（StressLoad 运行时编译着色器；Win7 未必自带）与使用说明。只读源码，不修改仓库文件。
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $NoBuild) { & (Join-Path $PSScriptRoot 'Start-LatencyDiag.ps1') -Arch $Arch -BuildOnly }
$buildDir = Join-Path $repoRoot "Build/Tools/LatencyDiag/$Arch"
$packageDir = Join-Path $repoRoot "Build/Tools/LatencyDiag/package-$Arch"
foreach ($name in 'LatencyDiag.exe', 'StressLoad.exe') {
    if (-not (Test-Path (Join-Path $buildDir $name))) { throw "$name not found in $buildDir" }
}
if (Test-Path $packageDir) { Remove-Item -LiteralPath $packageDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $packageDir | Out-Null
Copy-Item (Join-Path $buildDir 'LatencyDiag.exe'), (Join-Path $buildDir 'StressLoad.exe') $packageDir

$kitsRoot = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10/Redist/D3D'
$compiler = Join-Path $kitsRoot "$Arch/d3dcompiler_47.dll"
if (Test-Path $compiler) { Copy-Item $compiler $packageDir }
else { Write-Warning "d3dcompiler_47.dll not found at $compiler; StressLoad may fail on systems without it." }

if ($InkeysDir) {
    if (-not (Test-Path (Join-Path $InkeysDir 'Inkeys.exe'))) { throw "Inkeys.exe not found in $InkeysDir" }
    $target = Join-Path $packageDir 'Inkeys'
    New-Item -ItemType Directory -Force -Path $target | Out-Null
    # 不复制调试符号、增量链接文件和日志/配置，避免把本机状态带到目标机。
    Get-ChildItem -LiteralPath $InkeysDir -Force | Where-Object {
        $_.Name -notmatch '\.(pdb|ilk|exp|lib|iobj|ipdb)$'
    } | ForEach-Object {
        if ($_.PSIsContainer -and $_.Name -eq 'Inkeys') {
            $sub = Join-Path $target 'Inkeys'
            New-Item -ItemType Directory -Force -Path $sub | Out-Null
            Get-ChildItem -LiteralPath $_.FullName -Force | Where-Object { $_.Name -notin @('Logs', 'Config', 'Cache') } |
                Copy-Item -Destination $sub -Recurse -Force
        }
        else { Copy-Item -LiteralPath $_.FullName -Destination $target -Recurse -Force }
    }
}

$readme = @'
Inkeys handwriting latency diagnostic
=====================================

Measures the visible handwriting latency of Inkeys on this PC, compares the GPU scheduling tiers and the
power-throttling option, and collects logs. All questions are asked at the start; the rest runs unattended
(usually 5-15 minutes). The tool does not change the Inkeys configuration, the registry, or install anything.

Steps
1. Start Inkeys (if this package has an Inkeys folder, run Inkeys\Inkeys.exe). Keep only one Inkeys instance.
2. In Inkeys: Settings > Logs and configuration > Log level = Debug (the first option; applies immediately).
3. Switch Inkeys to drawing mode and select the normal pen (not highlighter, eraser or shapes).
4. Double-click LatencyDiag.exe and answer the questions. On Windows 10/11 you may record a WPR trace
   (one administrator approval at the start).
5. When the unattended part starts, do not touch the mouse, keyboard or screen until DONE is shown.
6. Send back the LatencyDiag-<computer>-<time> folder (or the zip next to it; if no zip was made, zip the
   folder yourself), then clear the test ink on the Inkeys canvas.

Press Ctrl+C at any time to abort: the mouse button is released and Inkeys settings are restored.

---

Inkeys 书写延迟诊断包：测量本机 Inkeys 书写的可见延迟，对比“GPU 调度优先级”三档与“关闭电源节流”的效果并收集日志。
所有询问都在开头完成，之后无人值守运行（通常 5–15 分钟）。
1. 启动 Inkeys（包内有 Inkeys 文件夹时可直接运行其中的 Inkeys.exe），只保留一个实例。
2. Inkeys 设置 → 日志与配置 → 日志输出等级 选“调试”（立即生效）。
3. 切换到绘制模式，选择普通笔。
4. 双击 LatencyDiag.exe 回答问题；Windows 10/11 可选录制 WPR 轨迹（开头授权一次管理员权限）。
5. 进入无人值守阶段后不要动鼠标、键盘或触摸屏幕，直到显示 DONE。
6. 把 LatencyDiag-<机器名>-<时间> 文件夹（或同名 zip；没有 zip 时请自行压缩该文件夹）发回，并清空画布上的测试墨迹。
'@
[IO.File]::WriteAllText((Join-Path $packageDir 'README.txt'), ($readme -replace "`r?`n", "`r`n"), (New-Object Text.UTF8Encoding($true)))
Write-Host "Package ready: $packageDir"
