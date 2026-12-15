#pragma once
#include "IdtMain.h"
#include "Inkeys/Graphics/Surface.hpp"

#include <magnification.h>
#pragma comment(lib, "magnification.lib")

extern Inkeys::Graphics::DibSurface MagnificationBackground;
extern HWND magnifierWindow, magnifierChild;

extern bool magnificationCreateReady;

extern shared_mutex MagnificationBackgroundSm;
extern RECT hostWindowRect;

LRESULT CALLBACK MagnifierHostWindowWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
bool PrepareMagnifierWindow();
void MagnifierHostCreated(HWND hwnd);
void MagnifierChildCreated(HWND hwnd);
// 多屏 9：副屏放大镜宿主与控件的创建回调（WindowSpec::secondaryCanvasCreated），失败时抛出让 Window Service 撤回。
void SecondaryMagnifierHostCreated(HWND hwnd);
void SecondaryMagnifierChildCreated(HWND hwnd);
void StopMagnifierCoordinator() noexcept;
void ShutdownMagnifierWindow();
void MagnifierThread();
// 多屏 9：定格协调线程已处理完全部请求且各屏放大镜都已确认撤下（任意线程可查询）；增删、移动副屏窗口前须为真。
bool MagnifierGroupIdleAndConcealed() noexcept;
