#requires -Version 5.1
param(
    [Parameter(Mandatory=$true)][string]$ExePath,
    [string]$OutputDirectory='',
    [string]$ToolDirectory='',
    [string]$CompilerPath=''
)
$ErrorActionPreference='Stop'
$scriptDirectory=Split-Path -Parent $MyInvocation.MyCommand.Path
. (Join-Path $scriptDirectory 'Performance.Common.ps1')
$ExePath=[IO.Path]::GetFullPath($ExePath)
if (-not [IO.File]::Exists($ExePath)) { throw 'EXE 不存在' }
# 只检查已构建文件，不运行旧 EXE 探测能力，避免未知参数启动 GUI。
$architecture=Get-PerfExeArchitecture $ExePath
Test-PerfV5Capability $ExePath
$repoRoot=Split-Path -Parent (Split-Path -Parent $scriptDirectory)
if (-not $ToolDirectory) { $ToolDirectory=Join-Path $repoRoot "Build/Tools/LatencyDiag/$architecture" }
if (-not $CompilerPath) { $CompilerPath=Join-Path ${env:ProgramFiles(x86)} "Windows Kits/10/Redist/D3D/$architecture/d3dcompiler_47.dll" }
$probePath=Join-Path $repoRoot '.trellis/tasks/12-21-draw3-zhaoxin-shape-correction-tiles/research/zhaoxin-probe/zhaoxin-probe.exe'
# 仅按白名单读取构建产物，不能把工具目录中的上轮结果、配置、符号文件带到现场。
$sources=@{}; $toolHashes=@{}
foreach ($name in @(Get-PerfPackageTools $architecture)) {
    $path=Join-Path $ToolDirectory $name
    if ($name -eq 'd3dcompiler_47.dll') { $path=$CompilerPath }
    if ($name -eq 'zhaoxin-probe.exe') { $path=$probePath }
    $path=[IO.Path]::GetFullPath($path)
    if (-not [IO.File]::Exists($path)) { throw ('缺少诊断工具或运行依赖: '+$path) }
    if ([IO.Path]::GetFileName($path) -ne $name) { throw ('工具文件名不符: '+$path) }
    if ((Get-PerfExeArchitecture $path) -cne $architecture) { throw ('诊断工具或运行依赖架构错误: '+$path) }
    $sources[$name]=$path; $toolHashes[$name]=Get-PerfSha256 $path
}
if (-not $OutputDirectory) { $OutputDirectory=Join-Path $scriptDirectory '..\..\Build\Draw3PerformancePackages' }
$OutputDirectory=[IO.Path]::GetFullPath($OutputDirectory)
[void][IO.Directory]::CreateDirectory($OutputDirectory)
$packageName='Draw3Performance-v5-'+$architecture
$packageId=$packageName+'-'+[DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss')+'-'+[Guid]::NewGuid().ToString('N')
# 目录名不带时间和哈希，避免解压后握手文件超过 260 字符；只有 ZIP 名保留 7 位用于区分。
$folder=Join-Path $OutputDirectory $packageName
if ([IO.Directory]::Exists($folder)) { throw ('包目录已存在，请先移走以保留其中的诊断结果: '+$folder) }
[void][IO.Directory]::CreateDirectory($folder)
[IO.File]::Copy($ExePath,(Join-Path $folder 'Inkeys.exe'),$false)
foreach ($name in $sources.Keys) {
    $target=Join-Path $folder $name
    [IO.File]::Copy($sources[$name],$target,$false)
    Test-PerfPackageTool $target $architecture $toolHashes[$name]
}
$hashes=@{}
foreach ($name in @(Get-PerfPackageScripts $architecture)) {
    [IO.File]::Copy((Join-Path $scriptDirectory $name),(Join-Path $folder $name),$false)
    $hashes[$name]=Get-PerfSha256 (Join-Path $folder $name)
}
Write-PerfJson (Join-Path $folder 'diagnostic-manifest.json') @{
    schema_version=1;capture_schema=2;diagnostic_package_version=5;package_revision=5;capability_marker='INKEYS_DRAW3_DIAGNOSTICS_V5';
    package_id=$packageId;created_utc=[DateTime]::UtcNow.ToString('o');command_line='--draw3-performance';
    resource_probe_command='--draw3-resource-probe';resource_probe_list_command='--draw3-resource-probe-list';resource_probe_schema=1;probe_revision=3;resource_probe_profile='draw3-resource-v3-fixed';
    probe_limits=@{case_timeout_seconds=20;matrix_timeout_seconds=480;case_count=56;native_budget_ms=8000;call_capacity=4096;stdout_bytes=1048576;stderr_bytes=1048576;raw_file_bytes=4194304;matrix_disk_bytes=67108864};
    exe_sha256=(Get-PerfSha256 (Join-Path $folder 'Inkeys.exe'));exe_architecture=$architecture;exe_file_version=[Diagnostics.FileVersionInfo]::GetVersionInfo($ExePath).FileVersion;script_sha256=$hashes;tool_sha256=$toolHashes;
    raw_schemas=(Get-PerfRawSchemas);
    entry_check='PE / V5 与资源 V3 标记 / CLI 字面量静态匹配，未执行 EXE';user_powershell_minimum='2.0';package_builder_powershell_minimum='5.1'
}
$zipPath=$folder+'-'+$packageId.Substring($packageId.Length-32,7)+'.zip'
Compress-Archive -LiteralPath $folder -DestinationPath $zipPath -ErrorAction Stop
Write-Host ('诊断包目录: '+$folder)
Write-Host ('诊断包 ZIP: '+$zipPath)
