@echo off
setlocal
set "DiagShell="
for /f "delims=" %%P in ('where pwsh.exe 2^>nul') do if not defined DiagShell set "DiagShell=%%P"
if not defined DiagShell if exist "%ProgramFiles%\PowerShell\7\pwsh.exe" set "DiagShell=%ProgramFiles%\PowerShell\7\pwsh.exe"
if not defined DiagShell set "DiagShell=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
rem Manual latency diagnostic tool; respect the selected host's execution policy.
echo LatencyDiag PowerShell: %DiagShell%
"%DiagShell%" -NoLogo -NoProfile -File "%~dp0Start-LatencyDiag.ps1" %*
set "DiagExit=%ERRORLEVEL%"
if not "%DiagExit%"=="0" (
  echo.
  echo LatencyDiag build or start failed. See the message above.
  pause
)
exit /b %DiagExit%
