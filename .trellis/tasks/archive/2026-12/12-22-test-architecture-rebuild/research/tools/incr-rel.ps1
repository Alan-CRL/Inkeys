$ErrorActionPreference='Stop'; $repo='D:\Project\Inkeys\Repo\Inkeys-draw'; $w="$env:TEMP\inkeys-test-arch"
function B($name,$target,$extra,$touch){ foreach($f in $touch){ (Get-Item "$repo\$f").LastWriteTime=Get-Date }
  $log="$w\increl-$name.log"; $sw=[Diagnostics.Stopwatch]::StartNew(); & powershell -NoProfile -ExecutionPolicy Bypass -File "$w\build.ps1" -Target $target -Config Release -Jobs 8 -Log $log -Extra $extra | Out-Null; $c=$LASTEXITCODE
  $n=(Select-String -Path $log -Pattern '^\s+\S+\.(cpp|cppm)$').Count; "{0,-34} exit={1} {2,6:N1}s compiled={3}" -f $name,$c,$sw.Elapsed.TotalSeconds,$n }
$h='WholeProgramOptimization=false'; $p='WholeProgramOptimization=false EnableUi3PresentationHarness=true'
B 'O2-sync-prod' 'Inkeys\Inkeys.vcxproj' $p @()
B 'O2-sync-headless' 'InkeysHeadlessTests\InkeysHeadlessTests.vcxproj' $h @()
B 'O2-one-test-file' 'InkeysHeadlessTests\InkeysHeadlessTests.vcxproj' $h @('InkeysHeadlessTests\bar_logo_tests.cpp')
B 'O2-leaf-module-prod' 'Inkeys\Inkeys.vcxproj' $p @('Inkeys\Inkeys\UI\Bar\Bar.StatusIndicatorModel.cppm')
B 'O2-leaf-module-headless' 'InkeysHeadlessTests\InkeysHeadlessTests.vcxproj' $h @()
B 'O2-impl-cpp-prod' 'Inkeys\Inkeys.vcxproj' $p @('Inkeys\Inkeys\UI\UI3\UI3.Progress.cpp')
B 'O2-DrawingController-prod' 'Inkeys\Inkeys.vcxproj' $p @('Inkeys\Inkeys\Drawing\Draw3\Draw3.DrawingController.cpp')
