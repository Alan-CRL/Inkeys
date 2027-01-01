@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" amd64 >nul
set OUT=%~dp0..\..\..\..\..\Build\owner-probe
if not exist "%OUT%" mkdir "%OUT%"
set "PATH=%PATH%;C:\Program Files (x86)\Microsoft Visual Studio\Installer"
cl /nologo /std:c++20 /utf-8 /EHsc /O2 /Zi "%~dp0%1.cpp" /Fe:"%OUT%\%1.exe" /Fd:"%OUT%\%1.pdb" /Fo:"%OUT%\%1.obj"
