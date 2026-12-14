param(
    [string]$Targets = 'Inkeys',
    [string]$Log = 'build.log'
)
# 用本机 ARM64 原生 MSBuild 构建 InkeysRepo.sln 的指定目标（Debug|ARM64），日志写到同目录。
$ErrorActionPreference = 'Continue'
$env:MSBUILDDISABLENODEREUSE = '1'
$root = 'D:\Project\Inkeys\Repo\Inkeys-draw'
$msbuild = 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\arm64\MSBuild.exe'
$logPath = Join-Path $PSScriptRoot $Log
& $msbuild (Join-Path $root 'InkeysRepo.sln') "-t:$Targets" '-p:Configuration=Debug' '-p:Platform=ARM64' '-m' '-nologo' '-v:minimal' 2>&1 |
    Out-File -Encoding utf8 $logPath
$code = $LASTEXITCODE
"EXIT=$code" | Out-File -Encoding utf8 -Append $logPath
exit $code
