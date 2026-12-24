$ErrorActionPreference='Stop'; $repo='D:\Project\Inkeys\Repo\Inkeys-draw'; $w="$env:TEMP\inkeys-test-arch"
function B($name,$target,$touch){ foreach($f in $touch){ (Get-Item "$repo\$f").LastWriteTime=Get-Date }
  $log="$w\incr-$name.log"; $sw=[Diagnostics.Stopwatch]::StartNew(); & powershell -NoProfile -ExecutionPolicy Bypass -File "$w\build.ps1" -Target $target -Config Debug -Jobs 8 -Log $log | Out-Null; $c=$LASTEXITCODE
  $n=(Select-String -Path $log -Pattern '^\s+\S+\.(cpp|cppm)$').Count; "{0,-34} exit={1} {2,6:N1}s compiled={3}" -f $name,$c,$sw.Elapsed.TotalSeconds,$n }
B 'sln-to-head' 'InkeysRepo.sln' @()
B 'sln-noop' 'InkeysRepo.sln' @()
B 'one-test-file(headless-only)' 'InkeysHeadlessTests\InkeysHeadlessTests.vcxproj' @('InkeysHeadlessTests\bar_logo_tests.cpp')
B 'one-test-file(sln)' 'InkeysRepo.sln' @('InkeysHeadlessTests\bar_logo_tests.cpp')
B 'leaf-module(sln)' 'InkeysRepo.sln' @('Inkeys\Inkeys\UI\Bar\Bar.StatusIndicatorModel.cppm')
B 'impl-cpp(sln)' 'InkeysRepo.sln' @('Inkeys\Inkeys\UI\UI3\UI3.Progress.cpp')
B 'wide-module(sln)' 'InkeysRepo.sln' @('Inkeys\Inkeys\UI\UI3\UI3.Metrics.cppm')
B 'DrawingController(sln)' 'InkeysRepo.sln' @('Inkeys\Inkeys\Drawing\Draw3\Draw3.DrawingController.cpp')
