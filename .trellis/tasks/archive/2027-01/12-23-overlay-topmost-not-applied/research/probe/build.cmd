@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" arm64 >nul
set OUT=%~dp0..\..\..\..\..\Build\topmost-probe
if not exist "%OUT%" mkdir "%OUT%"
cl /nologo /std:c++20 /utf-8 /EHsc /O2 "%~dp0%1.cpp" /Fe:"%OUT%\%1.exe" /Fo:"%OUT%\%1.obj"
