@echo off
rem usage: build_target_old.cmd out.exe   (run from Build\ScrollFollow) - builds the fixture against the tracker snapshot in oldbuild\
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" arm64 >nul 2>nul
set "VCPKG=%~dp0..\..\VcpkgInstalled\Arm64\arm64-windows-static-v143"
if not exist objold mkdir objold
cl /nologo /utf-8 /std:c++20 /O2 /MT /EHsc /W3 /DNOMINMAX /DNDEBUG /DINKEYS_VISUAL_TARGET_STANDALONE /DINKEYS_VISUAL_TARGET_OLD_TRACKER /I"%VCPKG%\include\opencv4" /I"%VCPKG%\include" "%~dp0oldbuild\InkeysHeadlessTests\visual_target_tests.cpp" "%~dp0oldbuild\Inkeys\Inkeys\CV\VisualMotionTracker.cpp" /Foobjold/ /Fe:%1 /link /LIBPATH:"%VCPKG%\lib" opencv_core4.lib opencv_imgproc4.lib opencv_video4.lib zs.lib
