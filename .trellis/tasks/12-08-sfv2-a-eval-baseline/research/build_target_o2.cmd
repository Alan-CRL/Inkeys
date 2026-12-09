@echo off
rem usage: build_target_o2.cmd fixture.cpp out.exe   (run from Build\ScrollFollow)
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" arm64 >nul 2>nul
set "VCPKG=%~dp0..\..\VcpkgInstalled\Arm64\arm64-windows-static-v143"
set "TRACKER=%~dp0..\..\Inkeys\Inkeys\CV\VisualMotionTracker.cpp"
if not exist obj mkdir obj
cl /nologo /utf-8 /std:c++20 /O2 /MT /EHsc /W3 /DNOMINMAX /DNDEBUG /DINKEYS_VISUAL_TARGET_STANDALONE /I"%VCPKG%\include\opencv4" /I"%VCPKG%\include" /I"%~dp0..\..\InkeysHeadlessTests" %1 "%TRACKER%" /Foobj/ /Fe:%2 /link /LIBPATH:"%VCPKG%\lib" opencv_core4.lib opencv_imgproc4.lib opencv_video4.lib zs.lib
