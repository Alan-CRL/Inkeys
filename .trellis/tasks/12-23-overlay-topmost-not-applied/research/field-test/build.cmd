@echo off
rem 32 位、静态运行库、v143 工具集：保证 Win7 SP1 不装任何组件也能运行。
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" arm64_x86 -vcvars_ver=14.44 >nul
cl /nologo /std:c++20 /utf-8 /EHsc /O2 /MT /W4 /D_WIN32_WINNT=0x0601 "%~dp0TopmostCheck.cpp" /Fe:"%~dp0TopmostCheck.exe" /Fo:"%TEMP%\TopmostCheck.obj" /link /SUBSYSTEM:CONSOLE,6.01
