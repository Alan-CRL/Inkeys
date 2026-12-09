/*
 * @file		IdtPlug-in.h
 * @brief		IDT plugin linkage | 智绘教插件联动
 * @note		PPT linkage components and other plugins | PPT联动组件和其他插件等
 *
 * @author		AlanCRL
 * @qq			2685549821
 * @email		alan-crl@foxmail.com
*/

#pragma once
#include "IdtMain.h"
#include "Inkeys/Graphics/Surface.hpp"

#include "SuperTop/IdtToken.h"

// All function and variable descriptions should be in the corresponding cpp file.
// 所有的函数和变量说明应该在对应的 cpp 文件中。

// --------------------------------------------------
// PPT 联动插件

// -------------------------
// ppt 信息

struct PptImgStruct
{
	bool IsSave;
	map<int, bool> IsSaved;
	map<int, Inkeys::Graphics::DibSurface> Image;
};
extern PptImgStruct PptImg;
struct PptInfoStateStruct
{
	int CurrentPage, TotalPage;
};
extern PptInfoStateStruct PptInfoStateBuffer;
extern PptInfoStateStruct PptInfoState;

// 线程安全地取得 PptCOM 版本串（未加载时为空，失败时以 "Error: " 开头）。
wstring GetPptComVersion();

// -------------------------
// Ppt 主项

void NextPptSlides(int check);
void PreviousPptSlides();
void EndPptShow();
void FocusPptShow();
// 初始化前无窗口生产探针，焦点/COM sink 仅在本次探针中替换。
int RunPptFocusProductionTest() noexcept;
// 可信会话生命周期，不等同于分页控件可见或一次 COM 页数读数。
bool PptSessionActive();

void PPTLinkageMain();

bool IsPowerPointRunAsAdminSet();
// PowerPoint 是否被设置为以管理员身份运行；运行时探测结果，不进入配置。
extern IdtAtomic<bool> pptRunAsAdminDetected;

// --------------------------------------------------
// 其他插件

void StartDesktopDrawpadBlocker();
bool LaunchVerifiedDesktopDrawpadBlocker(bool runAsAdmin);

#include "Inkeys/Business/DesktopShortcut.h"

Inkeys::Business::DesktopShortcut::NameOptions CaptureDesktopShortcutNames(Inkeys::Business::DesktopShortcut::Kind kind = Inkeys::Business::DesktopShortcut::Kind::App);
std::wstring GetDesktopShortcutDirectory();

class ShortcutAssistantClass
{
public:
	bool SetShortcut();
	bool SetShortcut(const std::wstring& name, bool correct, bool create, const std::wstring& desktopDirectory,
		Inkeys::Business::DesktopShortcut::Kind kind = Inkeys::Business::DesktopShortcut::Kind::App, const std::wstring& targetExePath = {});
	enum class Classification { NotOurs, App, Whiteboard };
	Classification ClassifyShortcut(const std::wstring& shortcutPath, const std::wstring& targetExePath);
	bool MatchesShortcut(const std::wstring& shortcutPath, const std::wstring& targetExePath,
		Inkeys::Business::DesktopShortcut::Kind kind = Inkeys::Business::DesktopShortcut::Kind::App);
	bool IsShortcutPointingToDirectory(const std::wstring& shortcutPath, const std::wstring& targetDirectory);
	bool CreateShortcut(const std::wstring& shortcutPath, const std::wstring& targetExePath,
		Inkeys::Business::DesktopShortcut::Kind kind = Inkeys::Business::DesktopShortcut::Kind::App);
};
extern ShortcutAssistantClass shortcutAssistant;
