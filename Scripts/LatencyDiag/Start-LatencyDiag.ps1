[CmdletBinding()]
param(
    [ValidateSet('arm64', 'x64', 'x86', 'all')][string]$Arch = 'all',
    [switch]$BuildOnly,
    [switch]$NoBuild,
    [Parameter(ValueFromRemainingArguments = $true)][string[]]$ToolArgs
)

# 书写延迟诊断工具：编译 Scripts/LatencyDiag/LatencyDiag.cpp 与同架构的 StressLoad，产物位于已忽略的 Build/Tools/LatencyDiag/<arch>/。
# 只用于人工诊断，不进解决方案、CI 或自动测试。打包给目标机请用 Pack-LatencyDiag.ps1。
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if ($BuildOnly -and $NoBuild) { throw '-BuildOnly and -NoBuild cannot be combined.' }

$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$diagSource = Join-Path $PSScriptRoot 'LatencyDiag.cpp'
$stressSource = Join-Path $repoRoot 'Scripts/StressLoad/StressLoad.cpp'
$compatAsm = Join-Path $PSScriptRoot 'Win7CompatX86.asm'

function Get-HostArch {
    $native = $env:PROCESSOR_ARCHITEW6432
    if ([string]::IsNullOrEmpty($native)) { $native = $env:PROCESSOR_ARCHITECTURE }
    if ($native -ieq 'ARM64') { return 'arm64' }
    return 'x64'
}

function Get-VsDevCmd {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    if (-not (Test-Path $vswhere)) { throw "vswhere.exe not found: $vswhere" }
    $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if ([string]::IsNullOrWhiteSpace($vsPath)) { $vsPath = & $vswhere -latest -products * -property installationPath }
    if ([string]::IsNullOrWhiteSpace($vsPath)) { throw 'No Visual Studio installation with C++ tools was found.' }
    $vsDevCmd = Join-Path $vsPath 'Common7/Tools/VsDevCmd.bat'
    if (-not (Test-Path $vsDevCmd)) { throw "VsDevCmd.bat not found: $vsDevCmd" }
    return $vsDevCmd
}

function Invoke-Build([string]$target) {
    $outDir = Join-Path $repoRoot "Build/Tools/LatencyDiag/$target"
    $objDir = Join-Path $outDir 'obj'
    New-Item -ItemType Directory -Force -Path $objDir | Out-Null
    $vsDevCmd = Get-VsDevCmd
    $hostArch = Get-HostArch
    $diagExe = Join-Path $outDir 'LatencyDiag.exe'
    $stressExe = Join-Path $outDir 'StressLoad.exe'
    # 诊断工具按 Win7 SP1 头文件编译（新接口全部动态获取）；StressLoad 已改为动态获取 Win10 DPI 接口，用默认头文件编译。
    $common = '/nologo /std:c++20 /O2 /EHsc /MT /utf-8 /W4 /DUNICODE /D_UNICODE'
    $buildCmd = Join-Path $objDir 'build.cmd'
    # x86：STL 静态库导入的 GetSystemTimePreciseAsFileTime 需由汇编定义的导入指针替换（见 Win7CompatX86.asm）。
    $compatObj = ''
    $lines = @(
        '@echo off',
        "call `"$vsDevCmd`" -no_logo -arch=$target -host_arch=$hostArch || exit /b 1"
    )
    if ($target -eq 'x86') {
        $compatObjPath = Join-Path $objDir 'Win7CompatX86.obj'
        $lines += "ml.exe /nologo /c /coff /safeseh /Fo`"$compatObjPath`" `"$compatAsm`" || exit /b 1"
        $compatObj = " `"$compatObjPath`""
    }
    $lines += "cl.exe $common /D_WIN32_WINNT=0x0601 /DWINVER=0x0601 /Fo`"$objDir\\`" /Fe`"$diagExe`" `"$diagSource`"$compatObj /link /SUBSYSTEM:CONSOLE || exit /b 1"
    $lines += "cl.exe $common /Fo`"$objDir\\`" /Fe`"$stressExe`" `"$stressSource`"$compatObj /link /SUBSYSTEM:WINDOWS || exit /b 1"
    [IO.File]::WriteAllLines($buildCmd, $lines, [Text.Encoding]::Default)
    Write-Host "Building LatencyDiag + StressLoad ($target) ..."
    & $env:ComSpec /d /c $buildCmd
    if ($LASTEXITCODE -ne 0) { throw "LatencyDiag build failed for $target (exit $LASTEXITCODE)." }
    Write-Host "Built: $outDir"
}

$targets = if ($Arch -eq 'all') { @('arm64', 'x64', 'x86') } else { @($Arch) }
if (-not $NoBuild) { foreach ($target in $targets) { Invoke-Build $target } }
if ($BuildOnly) { return }

$runArch = if ($Arch -eq 'all') { Get-HostArch } else { $Arch }
$runDir = Join-Path $repoRoot "Build/Tools/LatencyDiag/$runArch"
$exePath = Join-Path $runDir 'LatencyDiag.exe'
if (-not (Test-Path $exePath)) { throw "LatencyDiag.exe not found: $exePath (run without -NoBuild first)." }
Write-Host 'Starting LatencyDiag in a new console window.'
if ($ToolArgs) { Start-Process -FilePath $exePath -WorkingDirectory $runDir -ArgumentList $ToolArgs }
else { Start-Process -FilePath $exePath -WorkingDirectory $runDir }
