@echo off
rem Build zhaoxin-probe.exe (x64, static CRT, no extra DLLs) from this folder.
rem Works on x64 and ARM64 Windows hosts with Visual Studio C++ x64 tools installed.
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (echo Visual Studio not found & exit /b 1)
set "VCARGS=x64"
if /i "%PROCESSOR_ARCHITECTURE%"=="ARM64" set "VCARGS=arm64_amd64"
call "%VSDIR%\VC\Auxiliary\Build\vcvarsall.bat" %VCARGS% >nul 2>&1 || exit /b 1
pushd "%~dp0"
if not exist build mkdir build
fxc /nologo /T vs_4_0 /E VSMain /Vn g_VSMain /Fh build\vs_main.h probe.hlsl >nul || goto fail
fxc /nologo /T ps_4_0 /E PSFill /Vn g_PSFill /Fh build\ps_fill.h probe.hlsl >nul || goto fail
fxc /nologo /T ps_4_0 /E PSCompose /Vn g_PSCompose /Fh build\ps_compose.h probe.hlsl >nul || goto fail
fxc /nologo /T ps_4_0 /E PSCopy /Vn g_PSCopy /Fh build\ps_copy.h probe.hlsl >nul || goto fail
cl /nologo /utf-8 /std:c++17 /EHsc /O2 /MT /W4 /Ibuild /Fobuild\ /Fe:zhaoxin-probe.exe zhaoxin-probe.cpp /link /SUBSYSTEM:CONSOLE || goto fail
popd
echo Build succeeded: %~dp0zhaoxin-probe.exe
exit /b 0
:fail
popd
echo Build failed.
exit /b 1
