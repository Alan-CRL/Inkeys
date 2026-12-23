param([string]$Src,[string]$Out,[string]$Main,[string[]]$Platforms=@('Win32','x64','ARM64'),[int]$Jobs=5,[string]$ToolArch='arm64',[string]$Repo='')
$ErrorActionPreference='Stop'
$saved=$env:Path; Remove-Item Env:PATH -ErrorAction SilentlyContinue; $env:Path=$saved; $env:MSBUILDDISABLENODEREUSE='1'
$vs=& "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -prerelease -property installationPath
$repo=if($Repo){$Repo}else{(Resolve-Path "$Src\..\..\..").Path}
function Link($p,$t){ if(-not(Test-Path $p)){ New-Item -ItemType Junction -Path $p -Target $t | Out-Null } }
if((Get-ChildItem "$Src\Vcpkg" -ErrorAction SilentlyContinue).Count -eq 0){ Remove-Item "$Src\Vcpkg" -ErrorAction SilentlyContinue }
Link "$Src\Vcpkg" "$repo\Vcpkg"
New-Item -ItemType Directory -Force "$Src\VcpkgInstalled" | Out-Null
Link "$Src\VcpkgInstalled\Arm64" "$repo\VcpkgInstalled\Arm64"
Link "$Src\VcpkgInstalled\Win64" "$repo\VcpkgInstalled\Win64"
Link "$Src\VcpkgInstalled\Win32" "$Main\VcpkgInstalled\Win32"
$ErrorActionPreference='Continue'
foreach($p in $Platforms){
  $sw=[Diagnostics.Stopwatch]::StartNew()
  $log="$Out\$p.log"
  & "$vs\MSBuild\Current\Bin\arm64\MSBuild.exe" "$Src\Inkeys\Inkeys.vcxproj" /p:Configuration=Release "/p:Platform=$p" /p:PlatformToolset=v143 "/p:PreferredToolArchitecture=$ToolArch" /p:EnableUi3PresentationHarness=false /p:VcpkgManifestInstall=false /p:UseMultiToolTask=true /p:EnforceProcessCountAcrossBuilds=true "/p:MultiProcMaxCount=$Jobs" /nologo /verbosity:minimal 2>&1 | Out-File -Encoding utf8 $log
  $c=$LASTEXITCODE
  "$p EXIT=$c SECONDS=$([int]$sw.Elapsed.TotalSeconds)" | Tee-Object -Append -FilePath "$Out\summary.txt"
  if($c -eq 0){
    New-Item -ItemType Directory -Force "$Out\$p" | Out-Null
    Copy-Item "$Src\Build\$p\Release\Inkeys.exe","$Src\Build\$p\Release\Inkeys.pdb" "$Out\$p\"
    Remove-Item -Recurse -Force "$Src\Inkeys\Cache\$p"
  }
}
