@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" arm64 >nul
cl /nologo /utf-8 /std:c++20 /O2 /EHsc /W3 /DNOMINMAX dda_probe.cpp /Fe:dda_probe.exe /link d3d11.lib dxgi.lib
