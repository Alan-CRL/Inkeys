param([string]$Target,[string]$Config='Debug',[string]$Log,[int]$Jobs=4,[string]$Extra='')
$saved=$env:Path; Remove-Item Env:PATH -ErrorAction SilentlyContinue; $env:Path=$saved; $env:MSBUILDDISABLENODEREUSE='1'
$repo='D:\Project\Inkeys\Repo\Inkeys-draw'
$vs=& "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -prerelease -property installationPath
$a=@("$repo\$Target",'/t:Build',"/p:Configuration=$Config",'/p:Platform=ARM64',"/p:SolutionDir=$repo\","/m:2",'/p:UseMultiToolTask=true','/p:EnforceProcessCountAcrossBuilds=true',"/p:MultiProcMaxCount=$Jobs",'/nologo','/v:minimal','/clp:Summary;PerformanceSummary')
if($Extra){$a+=$Extra.Split(' ')|%{'/p:'+$_}}
$sw=[Diagnostics.Stopwatch]::StartNew(); & "$vs\MSBuild\Current\Bin\arm64\MSBuild.exe" @a 2>&1 | Out-File -Encoding utf8 $Log; $c=$LASTEXITCODE
"EXIT=$c SECONDS=$([math]::Round($sw.Elapsed.TotalSeconds,1))" | Tee-Object -Append -FilePath $Log; exit $c
