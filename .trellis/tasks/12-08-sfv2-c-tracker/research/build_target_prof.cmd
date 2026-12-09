@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" arm64 >nul 2>nul
set "VCPKG=%~dp0..\..\VcpkgInstalled\Arm64\arm64-windows-static-v143"
if not exist objprof mkdir objprof
cl /nologo /utf-8 /std:c++20 /O2 /MT /EHsc /W3 /DNOMINMAX /DNDEBUG /DINKEYS_VISUAL_TARGET_STANDALONE /I"%VCPKG%\include\opencv4" /I"%VCPKG%\include" "%~dp0prof\InkeysHeadlessTests\visual_target_tests.cpp" "%~dp0prof\Inkeys\Inkeys\CV\VisualMotionTracker.cpp" /Foobjprof/ /Fe:target_prof.exe /link /LIBPATH:"%VCPKG%\lib" opencv_core4.lib opencv_imgproc4.lib opencv_video4.lib zs.lib
