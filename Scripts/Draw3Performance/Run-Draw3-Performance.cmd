@echo off
setlocal
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0Run-Draw3-Performance.ps1" %*
set "diagnostic_exit=%ERRORLEVEL%"
echo.
set "diagnostic_language=zh-cn"
:scan_language
if "%~1"=="" goto language_scanned
if /I "%~1"=="-Language" if /I "%~2"=="en-us" set "diagnostic_language=en-us"
if /I "%~1"=="-Lang" if /I "%~2"=="en-us" set "diagnostic_language=en-us"
shift
goto scan_language
:language_scanned
echo Collector exit code: %diagnostic_exit%
echo Press any key to close this window.
pause >nul
exit /b %diagnostic_exit%
