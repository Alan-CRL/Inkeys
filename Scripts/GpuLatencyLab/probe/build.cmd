@echo off
rem Build gpuprio_probe.exe (arm64) with the latest Visual Studio C++ tools.
set "P=%~dp0"
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set "VS=%%i"
call "%VS%\Common7\Tools\VsDevCmd.bat" -no_logo -arch=arm64 -host_arch=arm64 || exit /b 1
cd /d "%P%"
cl.exe /nologo /std:c++20 /O2 /EHsc /MT /W4 /DUNICODE /D_UNICODE gpuprio_probe.cpp /Fe:gpuprio_probe.exe
exit /b %ERRORLEVEL%
