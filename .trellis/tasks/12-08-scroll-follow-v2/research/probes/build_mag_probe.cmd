@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" arm64 >nul 2>nul
cl /nologo /utf-8 /std:c++20 /O2 /EHsc /W3 /DUNICODE /D_UNICODE mag_probe.cpp /Fe:mag_probe.exe /link user32.lib gdi32.lib Magnification.lib dwmapi.lib d3d11.lib dxgi.lib winmm.lib windowsapp.lib
