; x86 only. The static MSVC STL (xtime.obj) imports GetSystemTimePreciseAsFileTime (Windows 8+),
; which makes the tools fail to load on Windows 7. Defining the import pointer here first stops the
; linker from taking it from kernel32.lib; it points to InkeysCompatSystemTimePrecise in the tool
; source, which falls back to GetSystemTimeAsFileTime on Windows 7. x64/arm64 define it in C++.
.686
.model flat

EXTERN _InkeysCompatSystemTimePrecise@4:PROC

PUBLIC __imp__GetSystemTimePreciseAsFileTime@4

.data
__imp__GetSystemTimePreciseAsFileTime@4 DD _InkeysCompatSystemTimePrecise@4

END
