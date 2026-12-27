@echo off
setlocal
echo Draw3 + UI3 diagnostics v5. Draw manually, exit Inkeys normally, then wait for the report.
echo Keep this window open. No automatic input or stress load is started by this script.
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0Run-Draw3-Performance.ps1" %*
set "diagnostic_exit=%ERRORLEVEL%"
echo.
echo Collector exit code: %diagnostic_exit%
pause
exit /b %diagnostic_exit%
