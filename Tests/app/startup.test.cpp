#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../../Inkeys/IdtMain.h"
#include "../../Inkeys/IdtConfiguration.h"
#include "../../Inkeys/IdtOther.h"
#include "../../Inkeys/IdtPlug-in.h"
#include "../../Inkeys/IdtState.h"
#include "../../Inkeys/EmbeddedResourceFile.h"
#include "../../Inkeys/resource.h"
#include "../../Inkeys/SuperTop/IdtSuperTop.h"
#include "../../Inkeys/Inkeys/Drawing/Draw3/Draw3.HiddenWindowTest.h"
#include "../../Inkeys/Inkeys/Drawing/Draw3/Draw3.Product.h"
#include "../support/Fixture.h"

#include <array>
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <shellapi.h>
#include <shlobj.h>

import Inkeys.Drawing.Draw3.drawing_controller;
import Inkeys.Helper.CrashHandler;
import Inkeys.Other.Config;
import Inkeys.UI.Setting;
import Inkeys.UI.Bar;

using namespace Inkeys;

// 启动、配置与系统集成的自检。原先写在主程序入口里，靠命令行参数触发。
namespace
{
	LONG WINAPI CrashFilterLifecycleSentinel(EXCEPTION_POINTERS*)
	{
		return EXCEPTION_CONTINUE_SEARCH;
	}

	int RunCrashFilterLifecycleTest() noexcept
	{
		// 仅显式无窗口测试进程触碰 UEF；退出前恢复进入测试时的原处理器。
		const auto original = SetUnhandledExceptionFilter(nullptr);
		const auto originalPureCall = _get_purecall_handler();
		const auto originalInvalidParameter = _get_invalid_parameter_handler();
		const auto originalAbort = signal(SIGABRT, SIG_GET);
		CrashHandler::Initialize();
		CrashHandler::Initialize();
		// 教学安全模式：CRT 三个入口必须改为交给处理核心，重复初始化不得覆盖首次保存的旧值。
		const bool crtInstalled = _get_purecall_handler() != nullptr
			&& _get_invalid_parameter_handler() != nullptr
			&& signal(SIGABRT, SIG_GET) != SIG_DFL && signal(SIGABRT, SIG_GET) != SIG_ERR;
		const auto installed = SetUnhandledExceptionFilter(nullptr);
		SetUnhandledExceptionFilter(installed);
		CrashHandler::Shutdown();
		CrashHandler::Shutdown();
		const bool crtRestored = _get_purecall_handler() == originalPureCall
			&& _get_invalid_parameter_handler() == originalInvalidParameter
			&& signal(SIGABRT, SIG_GET) == originalAbort;
		if (!crtInstalled || !crtRestored)
		{
			SetUnhandledExceptionFilter(original);
			std::fputs("[CrashFilter] FAIL: CRT fatal entries were not installed or restored\n", stderr);
			return 1;
		}
		const auto afterNull = SetUnhandledExceptionFilter(CrashFilterLifecycleSentinel);
		if (!installed || afterNull != nullptr)
		{
			SetUnhandledExceptionFilter(original);
			std::fputs("[CrashFilter] FAIL: null previous filter was not restored\n", stderr);
			return 1;
		}

		CrashHandler::Initialize();
		const auto installedWithSentinel = SetUnhandledExceptionFilter(nullptr);
		SetUnhandledExceptionFilter(installedWithSentinel);
		CrashHandler::Shutdown();
		const auto afterSentinel = SetUnhandledExceptionFilter(original);
		if (!installedWithSentinel ||
			installedWithSentinel == CrashFilterLifecycleSentinel ||
			afterSentinel != CrashFilterLifecycleSentinel)
		{
			std::fputs("[CrashFilter] FAIL: non-null previous filter was not restored\n", stderr);
			return 1;
		}
		std::fputs("[CrashFilter] PASS: install and shutdown restore both previous filters\n", stderr);
		return 0;
	}

	int RunDesktopShortcutTest() noexcept
	{
		namespace fs = std::filesystem;
		const auto root = fs::temp_directory_path() / (L"inkeys-shortcut-shell-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
		const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		if (FAILED(initialized)) return 1;
		struct Scope { fs::path root; ~Scope() { std::error_code ec; fs::remove_all(root,ec); CoUninitialize(); } } scope{root};
		try
		{
			int failures=0;
			auto check=[&](bool value,const char* name, std::source_location where = std::source_location::current()) { (void)Inkeys::Testing::Record(value, name, where);  if (!value) { ++failures; std::fprintf(stderr,"[DesktopShortcutShell] FAIL: %s\n",name); } };
			const auto exe=GetCurrentExePath();
			using Kind = Inkeys::Business::DesktopShortcut::Kind;
			for (auto kind : {Kind::App,Kind::Whiteboard})
			for (bool correct : {false,true}) for (bool create : {false,true})
			{
				const auto directory=root/(std::to_wstring(static_cast<int>(kind))+std::to_wstring(correct)+std::to_wstring(create)); fs::create_directories(directory);
				const auto selected=directory/L"Selected.lnk", old=directory/L"Old.lnk";
				check(shortcutAssistant.SetShortcut(L"Selected",correct,create,directory.wstring(),kind),"independent missing-file guarantee succeeds");
				check(fs::exists(selected)==create,"only creation switch fills a missing shortcut");
				check(shortcutAssistant.CreateShortcut(old.wstring(),exe,kind),"create real ShellLink fixture");
				check(shortcutAssistant.SetShortcut(L"Selected",correct,create,directory.wstring(),kind),"apply frozen guarantee request");
				check(fs::exists(old)==!correct && fs::exists(selected)==(correct||create),"correction unifies old names independently");
				check(shortcutAssistant.CreateShortcut(selected.wstring(),(directory/L"Other.exe").wstring(),kind),"create wrong-target fixture");
				check(shortcutAssistant.SetShortcut(L"Selected",correct,create,directory.wstring(),kind),"apply target correction");
				check(shortcutAssistant.MatchesShortcut(selected.wstring(),exe,kind)==(correct||create),"each enabled guarantee repairs selected wrong target");
				check(!shortcutAssistant.SetShortcut(L"../invalid",true,true,directory.wstring(),kind),"invalid path does not perform shell operations");
			}
			const auto caseDirectory=root/L"case-only"; fs::create_directories(caseDirectory);
			const auto lower=caseDirectory/L"inkeys.lnk";
			check(shortcutAssistant.CreateShortcut(lower.wstring(),exe)
				&& shortcutAssistant.SetShortcut(L"Inkeys",true,false,caseDirectory.wstring())
				&& fs::exists(lower) && shortcutAssistant.IsShortcutPointingToDirectory(lower.wstring(),exe),
				"case-only selection cannot create and then delete the same Windows file");
			const auto unicodeDirectory=root/L"unicode-case"; fs::create_directories(unicodeDirectory);
			const auto unicodeLower=unicodeDirectory/L"ä.lnk";
			check(shortcutAssistant.CreateShortcut(unicodeLower.wstring(),exe)
				&& shortcutAssistant.SetShortcut(L"Ä",true,false,unicodeDirectory.wstring())
				&& fs::exists(unicodeLower) && shortcutAssistant.IsShortcutPointingToDirectory(unicodeLower.wstring(),exe),
				"Unicode case-only names cannot delete the same Windows file");
			const auto mixed=root/L"categories"; fs::create_directories(mixed);
			const auto appOld=mixed/L"OldApp.lnk", boardOld=mixed/L"OldBoard.lnk", custom=mixed/L"CustomArguments.lnk";
			auto fixture=[&](const fs::path& path,const std::wstring& arguments,int icon) {
				IShellLinkW* link=nullptr; IPersistFile* file=nullptr;
				HRESULT result=CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,IID_IShellLinkW,reinterpret_cast<void**>(&link));
				if (FAILED(result)) return false;
				result=link->SetPath(exe.c_str());
				if (SUCCEEDED(result)) result=link->SetArguments(arguments.c_str());
				if (SUCCEEDED(result)) result=link->SetIconLocation(exe.c_str(),icon);
				if (SUCCEEDED(result)) result=link->QueryInterface(IID_IPersistFile,reinterpret_cast<void**>(&file));
				if (SUCCEEDED(result)) { result=file->Save(path.c_str(),TRUE); file->Release(); }
				link->Release(); return SUCCEEDED(result);
			};
			check(shortcutAssistant.CreateShortcut(appOld.wstring(),exe)
				&& shortcutAssistant.CreateShortcut(boardOld.wstring(),exe,Kind::Whiteboard)
				&& fixture(custom,L"-Whiteboard"+std::wstring(1100,L' ')+L"-Other",0),"create two categories and long unknown arguments");
			check(shortcutAssistant.ClassifyShortcut(custom.wstring(),exe)==ShortcutAssistantClass::Classification::NotOurs,
				"long argument suffix cannot be truncated into a whiteboard classification");
			check(shortcutAssistant.SetShortcut(L"App",true,false,mixed.wstring())
				&& !fs::exists(appOld) && fs::exists(boardOld) && fs::exists(custom),"application correction preserves whiteboard and unknown argument links");
			check(shortcutAssistant.SetShortcut(L"Board",true,false,mixed.wstring(),Kind::Whiteboard)
				&& !fs::exists(boardOld) && fs::exists(mixed/L"App.lnk") && fs::exists(custom)
				&& shortcutAssistant.MatchesShortcut((mixed/L"Board.lnk").wstring(),exe,Kind::Whiteboard),
				"whiteboard correction preserves application and reads back its exact arguments/icon");
			const auto board=mixed/L"Board.lnk";
			check(shortcutAssistant.CreateShortcut(board.wstring(),exe)
				&& shortcutAssistant.SetShortcut(L"Board",true,false,mixed.wstring(),Kind::Whiteboard)
				&& shortcutAssistant.MatchesShortcut(board.wstring(),exe,Kind::Whiteboard),"wrong category at selected name is corrected");
			check(fixture(board,L"-Whiteboard",0) && !shortcutAssistant.MatchesShortcut(board.wstring(),exe,Kind::Whiteboard)
				&& shortcutAssistant.SetShortcut(L"Board",true,false,mixed.wstring(),Kind::Whiteboard)
				&& shortcutAssistant.MatchesShortcut(board.wstring(),exe,Kind::Whiteboard),"whiteboard wrong icon is corrected despite matching arguments");
			check(fixture(board,L"  -whiteboard  ",0)
				&& shortcutAssistant.ClassifyShortcut(board.wstring(),exe)==ShortcutAssistantClass::Classification::Whiteboard
				&& shortcutAssistant.SetShortcut(L"Board",true,false,mixed.wstring(),Kind::Whiteboard)
				&& shortcutAssistant.MatchesShortcut(board.wstring(),exe,Kind::Whiteboard),"whiteboard trim/case classification is normalized to canonical contents");
			check(shortcutAssistant.CreateShortcut((mixed/L"board.lnk").wstring(),exe,Kind::Whiteboard)
				&& shortcutAssistant.SetShortcut(L"BOARD",true,false,mixed.wstring(),Kind::Whiteboard)
				&& fs::exists(board),"case-only whiteboard name never deletes its own selected link");
			const auto wrongExe=mixed/L"Different.exe";
			check(shortcutAssistant.ClassifyShortcut(board.wstring(),wrongExe.wstring())==ShortcutAssistantClass::Classification::NotOurs,
				"target classification requires exact executable identity rather than a substring");
			std::fprintf(stderr,"[DesktopShortcutShell] %s: real ShellLink operations in isolated temporary directories\n",failures ? "FAIL" : "PASS");
			return failures ? 1 : 0;
		}
		catch (...) { std::fputs("[DesktopShortcutShell] FAIL: isolated test exception\n",stderr); return 1; }
	}


	int RunConfigBoundaryTest() noexcept
	{
		const char* stage = "setup";
		try
		{
			// 仅在仓库忽略目录放隔离配置，精确参数返回后绝不进入产品启动链。
			const auto root = Inkeys::Testing::ArtifactDirectory() /
				("config-boundary-" + std::to_string(GetCurrentProcessId()));
			std::filesystem::create_directories(root / "Inkeys" / "Config");
			globalPath = root.wstring() + L"\\";
			const auto mainConfig = root / "Inkeys" / "Config" / "main.json";
			const auto writeBytes = [](const std::filesystem::path& path,
				const std::string& bytes)
				{
					std::ofstream file(path, std::ios::binary | std::ios::trunc);
					file.write(bytes.data(), bytes.size());
					return file.good();
				};
			const auto readBytes = [](const std::filesystem::path& path)
				{
					std::ifstream file(path, std::ios::binary);
					return std::string(std::istreambuf_iterator<char>(file),
						std::istreambuf_iterator<char>());
				};
			stage = "main malformed";
			if (!writeBytes(mainConfig, "{broken")) return 1;
			Inkeys::Config isolatedConfig;
			const bool badMainRead = isolatedConfig.ReadAll();
			const bool badMainWrite = isolatedConfig.Write();
			if (badMainRead || badMainWrite || readBytes(mainConfig) != "{broken")
			{
				std::fputs("[ConfigBoundary] FAIL: malformed existing file was overwritten\n", stderr);
				return 1;
			}
			for (const char* nonObject : { "[]", "1", "\"x\"" })
			{
				Inkeys::Config nonObjectConfig;
				if (!writeBytes(mainConfig, nonObject)) return 1;
				stage = "non-object main read";
				const bool mainRead = nonObjectConfig.ReadAll();
				stage = "non-object main write";
				const bool mainWrite = nonObjectConfig.Write();
				if (mainRead || mainWrite || readBytes(mainConfig) != nonObject)
				{
					std::fputs("[ConfigBoundary] FAIL: non-object JSON was accepted\n", stderr);
					return 1;
				}
			}
			stage = "deeply nested";
			const std::string deeplyNested = "{\"unknown\":" +
				std::string(80, '[') + "0" + std::string(80, ']') + "}";
			Inkeys::Config deepConfig;
			if (!writeBytes(mainConfig, deeplyNested) || deepConfig.ReadAll() ||
				deepConfig.Write() || readBytes(mainConfig) != deeplyNested)
			{
				std::fputs("[ConfigBoundary] FAIL: deeply nested JSON replaced the last file\n", stderr);
				return 1;
			}
			stage = "near limit";
			std::string nearLimit = "{\"unknown\":\"";
			nearLimit.append(16 * 1024 * 1024 - 128, 'x');
			nearLimit += "\"}";
			Inkeys::Config nearLimitConfig;
			if (!writeBytes(mainConfig, nearLimit) ||
				!nearLimitConfig.ReadAll() || nearLimitConfig.Write() ||
				readBytes(mainConfig) != nearLimit)
			{
				std::fputs("[ConfigBoundary] FAIL: expanded JSON replaced the last readable file\n", stderr);
				return 1;
			}
			stage = "single instance startup preference";
			for (const char* value : { "false", "true", "0", "1", "\"true\"", "null", "[]", "{}" })
			{
				const std::string json=std::string("{\"Config\":{\"AllowMultipleInstances\":")+value+"}}";
				Inkeys::Config policy;
				if (!writeBytes(mainConfig,json) || !policy.ReadMini({"Config.AllowMultipleInstances"},true)
					|| policy.Config.AllowMultipleInstances != (strcmp(value,"true")==0) || readBytes(mainConfig)!=json) return 1;
			}
			Inkeys::Config emptyPolicy;
			if (!writeBytes(mainConfig,"{}") || !emptyPolicy.ReadMini({"Config.AllowMultipleInstances"},true)
				|| emptyPolicy.Config.AllowMultipleInstances) return 1;
			const std::string legacyPolicy=R"({"Config":{"AllowMultipleInstances":true},"UI":{"Bar":{"ButtonLayout":[]}}})";
			if (!writeBytes(mainConfig,legacyPolicy) || !emptyPolicy.ReadMini({"Config.AllowMultipleInstances"},true)
				|| !emptyPolicy.Config.AllowMultipleInstances || readBytes(mainConfig)!=legacyPolicy) return 1;
			emptyPolicy.Config.AllowMultipleInstances=false;
			Inkeys::Config restoredPolicy;
			if (!emptyPolicy.Write() || !restoredPolicy.ReadMini({"Config.AllowMultipleInstances"},true)
				|| restoredPolicy.Config.AllowMultipleInstances) return 1;
			stage = "eraser cursor configuration";
			{
				Inkeys::Config appearance;
				auto& eraser = appearance.Drawing.Eraser;
				const std::array fields{ &eraser.Shape, &eraser.CursorPattern, &eraser.CursorTheme };
				const std::array names{ "Shape", "CursorPattern", "CursorTheme" };
				const auto upload = appearance.GetUploadInfo();
				for (size_t index = 0; index < fields.size(); ++index)
				{
					const std::string path = std::string("Drawing.Eraser.") + names[index];
					if (fields[index]->load() != 0 || !writeBytes(mainConfig, "{}")) return 1;
					*fields[index] = 1;
					if (!appearance.ReadMini({path}) || fields[index]->load() != 0) return 1;
					// 布尔/浮点/超宽整数不能经过窄化伪装成合法外观值。
					for (const char* raw : { "0", "1", "2", "-1", "3", "99", "true", "1.0", "\"1\"", "null", "[]", "{}",
						"4294967296", "4294967297", "18446744073709551615", "-4294967296", "-4294967295" })
					{
						const std::string json = std::string("{\"Drawing\":{\"Eraser\":{\"") + names[index] + "\":" + raw + "}}}";
						const int expected = strcmp(raw,"1") == 0 ? 1 : index != 2 && strcmp(raw,"2") == 0 ? 2 : 0;
						*fields[index] = 99;
						if (!writeBytes(mainConfig,json) || !appearance.ReadMini({path}) || fields[index]->load() != expected) return 1;
						*fields[index] = 99;
						if (!appearance.ReadAll() || fields[index]->load() != expected) return 1;
					}
				}
				eraser.Shape=2; eraser.CursorPattern=2; eraser.CursorTheme=1;
				Inkeys::Config frozen; frozen=appearance;
				eraser.Shape=0; eraser.CursorPattern=0; eraser.CursorTheme=0;
				Inkeys::Config restored;
				if (!frozen.Write() || !restored.ReadAll() || restored.Drawing.Eraser.Shape.load()!=2 ||
					restored.Drawing.Eraser.CursorPattern.load()!=2 || restored.Drawing.Eraser.CursorTheme.load()!=1 ||
					frozen.GetUploadInfo()!=upload) return 1;
				// 手掌独立形状：缺键为 -1（跟随），只接受 -1..2 的窄整数。
				auto& palmShape = appearance.Drawing.PalmEraser.Shape;
				if (palmShape.load() != -1) return 1;
				for (const char* raw : { "-1", "0", "1", "2", "3", "-2", "true", "1.0", "\"1\"", "null", "4294967297" })
				{
					const std::string json = std::string("{\"Drawing\":{\"PalmEraser\":{\"Shape\":") + raw + "}}}";
					const int expected = strcmp(raw,"0") == 0 ? 0 : strcmp(raw,"1") == 0 ? 1 : strcmp(raw,"2") == 0 ? 2 : -1;
					palmShape = 99;
					if (!writeBytes(mainConfig,json) || !appearance.ReadMini({"Drawing.PalmEraser.Shape"}) || palmShape.load() != expected) return 1;
				}
				stage = "palm eraser size configuration";
				auto& palm = appearance.Drawing.PalmEraser;
				const std::array sizeFields{ &palm.SizeMode, &palm.SizeMethodCircle, &palm.SizeMethodRectangle,
					&palm.SizeMethodSquare, &palm.SizeMultiplierPercent };
				const std::array sizeNames{ "SizeMode", "SizeMethodCircle", "SizeMethodRectangle", "SizeMethodSquare", "SizeMultiplierPercent" };
				for (size_t index = 0; index < sizeFields.size(); ++index)
				{
					const std::string path = std::string("Drawing.PalmEraser.") + sizeNames[index];
					const int defaultValue = index == 4 ? 100 : 0;
					if (sizeFields[index]->load() != defaultValue || !writeBytes(mainConfig, "{}")) return 1;
					*sizeFields[index] = 99;
					if (!appearance.ReadMini({path}) || sizeFields[index]->load() != defaultValue) return 1;
					// 覆盖全部合法枚举、倍率两端和相邻越界值，以及不能窄化的原始类型。
					for (const char* raw : { "0", "1", "2", "3", "4", "-1", "24", "25", "100", "300", "301",
						"true", "false", "1.0", "100.0", "\"1\"", "null", "[]", "{}", "4294967296", "4294967297",
						"4294967396", "18446744073709551615", "-4294967296", "-4294967295" })
					{
						const std::string json = std::string("{\"Drawing\":{\"PalmEraser\":{\"") + sizeNames[index] + "\":" + raw + "}}}";
						const int expected = index == 4 ? (strcmp(raw,"25") == 0 ? 25 : strcmp(raw,"300") == 0 ? 300 : 100)
							: strcmp(raw,"1") == 0 ? 1 : strcmp(raw,"2") == 0 ? 2 : index != 0 && strcmp(raw,"3") == 0 ? 3 : 0;
						*sizeFields[index] = 99;
						if (!writeBytes(mainConfig,json) || !appearance.ReadMini({path}) || sizeFields[index]->load() != expected) return 1;
						*sizeFields[index] = 99;
						if (!appearance.ReadAll() || sizeFields[index]->load() != expected) return 1;
					}
				}
			}
			stage = "canvas cache configuration";
			{
				using Limits = Inkeys::CanvasCacheCustomLimits;
				Inkeys::Config canvasCache;
				auto& cache = canvasCache.Storage.CanvasCache;
				const int automatic = static_cast<int>(Inkeys::CanvasCacheTier::Auto);
				const int custom = static_cast<int>(Inkeys::CanvasCacheTier::Custom);
				if (!writeBytes(mainConfig, "{}") || !canvasCache.ReadAll()
					|| cache.Tier.load() != automatic || cache.CustomUndoMB.load() != 64 || cache.CustomCompositionMB.load() != 192)
				{
					std::fputs("[ConfigBoundary] FAIL: missing canvas cache keys did not use defaults\n", stderr);
					return 1;
				}
				cache.Tier = custom;
				cache.CustomUndoMB = Limits::UndoMinMB;
				cache.CustomCompositionMB = Limits::CompositionMaxMB;
				if (!canvasCache.Write() || !canvasCache.ReadAll()
					|| cache.Tier.load() != custom || cache.CustomUndoMB.load() != Limits::UndoMinMB
					|| cache.CustomCompositionMB.load() != Limits::CompositionMaxMB)
				{
					std::fputs("[ConfigBoundary] FAIL: canvas cache preferences did not round-trip\n", stderr);
					return 1;
				}
			}
			stage = "touch reconnect configuration";
			// 旧配置缺键默认开启；关闭及重新开启都必须经真实 main.json 写入/读取恢复。
			Inkeys::Config reconnectDefaults;
			if (!reconnectDefaults.Experimental.Inkeys3.Draw3.InterruptedStrokeReconnect ||
				!writeBytes(mainConfig, "{}") || !reconnectDefaults.ReadAll() ||
				!reconnectDefaults.Experimental.Inkeys3.Draw3.InterruptedStrokeReconnect)
			{
				std::fputs("[ConfigBoundary] FAIL: touch reconnect default was not enabled\n", stderr);
				return 1;
			}
			// 适用设备（触摸 / 笔尾）旧配置缺键时默认都开启，且各自独立往返。
			if (!reconnectDefaults.Experimental.Inkeys3.Draw3.InterruptedStrokeReconnectTouch ||
				!reconnectDefaults.Experimental.Inkeys3.Draw3.InterruptedStrokeReconnectPenTail)
			{
				std::fputs("[ConfigBoundary] FAIL: touch reconnect device defaults were not enabled\n", stderr);
				return 1;
			}
			for (const bool enabled : { false, true })
			{
				reconnectDefaults.Experimental.Inkeys3.Draw3.InterruptedStrokeReconnect = enabled;
				reconnectDefaults.Experimental.Inkeys3.Draw3.InterruptedStrokeReconnectTouch = enabled;
				reconnectDefaults.Experimental.Inkeys3.Draw3.InterruptedStrokeReconnectPenTail = !enabled;
				Inkeys::Config restoredReconnect;
				if (!reconnectDefaults.Write() || !restoredReconnect.ReadAll() ||
					restoredReconnect.Experimental.Inkeys3.Draw3.InterruptedStrokeReconnectTouch.load() != enabled ||
					restoredReconnect.Experimental.Inkeys3.Draw3.InterruptedStrokeReconnectPenTail.load() == enabled ||
					restoredReconnect.Experimental.Inkeys3.Draw3.InterruptedStrokeReconnect.load() != enabled)
				{
					std::fputs("[ConfigBoundary] FAIL: touch reconnect preference did not round-trip\n", stderr);
					return 1;
				}
			}
			stage = "PPT idle fade scopes";
			Inkeys::Config idleDefaults;
			if (!writeBytes(mainConfig,"{}") || !idleDefaults.ReadAll()
				|| !idleDefaults.PlugIn.PPTHelper.IdleFadeBottomPair
				|| !idleDefaults.PlugIn.PPTHelper.IdleFadeMiddlePair
				|| idleDefaults.PlugIn.PPTHelper.IdleFadeMainBar) return 1;
			for (int mask=0;mask<8;++mask)
			{
				idleDefaults.PlugIn.PPTHelper.IdleFadeBottomPair=(mask&1)!=0;
				idleDefaults.PlugIn.PPTHelper.IdleFadeMiddlePair=(mask&2)!=0;
				idleDefaults.PlugIn.PPTHelper.IdleFadeMainBar=(mask&4)!=0;
				idleDefaults.PlugIn.PPTHelper.IdleFadeSeconds=15;
				idleDefaults.Experimental.Inkeys3.UI3.BackgroundOpacity=45;
				idleDefaults.Experimental.Inkeys3.UI3.ContentOpacity=55;
				Inkeys::Config full,mini;
				if (!idleDefaults.Write() || !full.ReadAll() || !mini.ReadMini({"PlugIn.PPTHelper"},true)) return 1;
				for (auto* restored:{&full,&mini})
					if (restored->PlugIn.PPTHelper.IdleFadeBottomPair.load()!=((mask&1)!=0)
						|| restored->PlugIn.PPTHelper.IdleFadeMiddlePair.load()!=((mask&2)!=0)
						|| restored->PlugIn.PPTHelper.IdleFadeMainBar.load()!=((mask&4)!=0)
						|| restored->PlugIn.PPTHelper.IdleFadeSeconds!=15) return 1;
				if (full.Experimental.Inkeys3.UI3.BackgroundOpacity!=45
					|| full.Experimental.Inkeys3.UI3.ContentOpacity!=55) return 1;
			}
			for (const char* invalid:{"0","1","\"false\"","null","{}","[]"})
			{
				const auto json=std::string("{\"PlugIn\":{\"PPTHelper\":{\"IdleFadeBottomPair\":")+invalid
					+",\"IdleFadeMiddlePair\":"+invalid+",\"IdleFadeMainBar\":"+invalid+"}}}";
				Inkeys::Config value;
				if (!writeBytes(mainConfig,json)||!value.ReadAll()||!value.PlugIn.PPTHelper.IdleFadeBottomPair
					||!value.PlugIn.PPTHelper.IdleFadeMiddlePair||value.PlugIn.PPTHelper.IdleFadeMainBar) return 1;
			}
			stage = "performance and general drawing preferences";
			Inkeys::Config drawingDefaults;
			if (!writeBytes(mainConfig, "{}") || !drawingDefaults.ReadAll() ||
				drawingDefaults.UI.FrameRate != 60 || drawingDefaults.Drawing.FrameRate != 120 ||
				!drawingDefaults.Drawing.MultiTouchEnabled ||
				drawingDefaults.Drawing.InkPredictionMode != 2 || drawingDefaults.Drawing.Laser.MultiTouchEnabled ||
				drawingDefaults.Drawing.Particles.Enabled || drawingDefaults.Drawing.Particles.Direction != 0 ||
				drawingDefaults.Drawing.Particles.Limit != 1 ||
				!drawingDefaults.Drawing.Particles.LaserTrail || !drawingDefaults.Drawing.Particles.LaserDissolve ||
				!drawingDefaults.Drawing.Particles.ClearDissolve || !drawingDefaults.Drawing.Laser.ClickWaveEnabled ||
				!drawingDefaults.Drawing.MultiTouchTools.Pen ||
				!drawingDefaults.Drawing.MultiTouchTools.Highlighter || !drawingDefaults.Drawing.MultiTouchTools.Eraser ||
				!drawingDefaults.Drawing.MultiTouchTools.Shape || drawingDefaults.UI.DesktopCanvasNonFullscreen) return 1;
			for (const int frameRate : { 30, 60, 120, 240 })
				for (const int prediction : { 0, 1, 2 })
				{
					drawingDefaults.UI.FrameRate = frameRate == 30 ? 30 : 60;
					drawingDefaults.Drawing.FrameRate = frameRate;
					drawingDefaults.Drawing.InkPredictionMode = prediction;
					drawingDefaults.Drawing.MultiTouchEnabled = false;
					drawingDefaults.Drawing.Laser.MultiTouchEnabled = true;
					drawingDefaults.Drawing.Particles.Enabled = prediction == 1;
					// 预测只有三档，在 240 FPS 轮次偏移一档以覆盖极致档。
					const int limit = prediction + (frameRate == 240 ? 1 : 0);
					drawingDefaults.Drawing.Particles.Direction = prediction == 2 ? 1 : 0;
					drawingDefaults.Drawing.Particles.Limit = limit;
					drawingDefaults.Drawing.Particles.LaserTrail = prediction == 0;
					drawingDefaults.Drawing.Particles.LaserDissolve = prediction == 2;
					drawingDefaults.Drawing.Particles.ClearDissolve = prediction != 2;
					drawingDefaults.Drawing.Laser.ClickWaveEnabled = prediction == 1;
					Inkeys::Config restoredDrawing;
					if (!drawingDefaults.Write() || !restoredDrawing.ReadAll() ||
						restoredDrawing.UI.FrameRate.load() != drawingDefaults.UI.FrameRate.load() ||
						restoredDrawing.Drawing.FrameRate != frameRate || restoredDrawing.Drawing.InkPredictionMode != prediction ||
						restoredDrawing.Drawing.MultiTouchEnabled || !restoredDrawing.Drawing.Laser.MultiTouchEnabled ||
						restoredDrawing.Drawing.Particles.Enabled.load() != (prediction == 1) ||
						restoredDrawing.Drawing.Particles.Direction.load() != (prediction == 2 ? 1 : 0) ||
						restoredDrawing.Drawing.Particles.Limit.load() != limit ||
						restoredDrawing.Drawing.Particles.LaserTrail.load() != (prediction == 0) ||
						restoredDrawing.Drawing.Particles.LaserDissolve.load() != (prediction == 2) ||
						restoredDrawing.Drawing.Particles.ClearDissolve.load() != (prediction != 2) ||
						restoredDrawing.Drawing.Laser.ClickWaveEnabled.load() != (prediction == 1)) return 1;
				}
			// 全局关闭不清除激光子偏好；类型错误和超宽整数不能变成合法的离散选项。
			for (const char* invalid : { "true", "false", "30.0", "\"60\"", "-1", "0", "90", "4294967326", "18446744073709551615" })
			{
				const auto json = std::string("{\"UI\":{\"FrameRate\":") + invalid +
					"},\"Drawing\":{\"FrameRate\":" + invalid + "}}";
				Inkeys::Config invalidDrawing;
				if (!writeBytes(mainConfig, json) || !invalidDrawing.ReadAll() ||
					invalidDrawing.UI.FrameRate != 60 || invalidDrawing.Drawing.FrameRate != 120) return 1;
			}
			for (const char* invalid : { "true", "false", "1.0", "\"2\"", "-1", "3", "4294967298", "18446744073709551615" })
			{
				Inkeys::Config invalidPrediction;
				if (!writeBytes(mainConfig, std::string("{\"Drawing\":{\"InkPredictionMode\":") + invalid + "}}") ||
					!invalidPrediction.ReadAll() || invalidPrediction.Drawing.InkPredictionMode != 2) return 1;
			}
			stage = "canvas particle limit validation";
			for (const char* invalid : { "true", "false", "\"1\"", "\"0\"", "1.5", "0.0", "-1", "4",
				"4294967296", "4294967298", "18446744073709551615", "null", "{}", "[]" })
			{
				Inkeys::Config invalidLimit;
				if (!writeBytes(mainConfig, std::string("{\"Drawing\":{\"Particles\":{\"Limit\":") + invalid + "}}}") ||
					!invalidLimit.ReadAll() || invalidLimit.Drawing.Particles.Limit != 1) return 1;
			}
			stage = "whiteboard theme preference";
			Inkeys::Config themeConfig;
			if (!themeConfig.SetWhiteboardThemeDefault(0xE5E7EB,2) || !themeConfig.Write()) return 1;
			Inkeys::Config restartedTheme;
			if (!restartedTheme.ReadAll()) return 1;
			const auto rememberedTheme=restartedTheme.Drawing.Whiteboard.DefaultTheme.load();
			if (rememberedTheme.backgroundRgb!=0xE5E7EB || rememberedTheme.pattern!=2 ||
				Inkeys::Drawing::Draw3::RunWhiteboardThemePreferenceProductionTest({rememberedTheme.backgroundRgb,
					static_cast<Inkeys::Drawing::Draw3::WhiteboardPattern>(rememberedTheme.pattern)})!=0)
			{
				std::fputs("[ConfigBoundary] FAIL: persisted theme did not initialize a fresh whiteboard Controller\n",stderr);
				return 1;
			}
			stage = "pen haptic configuration";
			Inkeys::Config hapticDefaults;
			if (!hapticDefaults.Drawing.Haptics.Drawing || !hapticDefaults.Drawing.Haptics.Buttons ||
				!writeBytes(mainConfig, "{}") || !hapticDefaults.ReadAll() ||
				!hapticDefaults.Drawing.Haptics.Drawing || !hapticDefaults.Drawing.Haptics.Buttons)
			{
				std::fputs("[ConfigBoundary] FAIL: pen haptic defaults were not enabled\n", stderr);
				return 1;
			}
			for (const bool drawing : { false, true }) for (const bool buttons : { false, true })
			{
				hapticDefaults.Drawing.Haptics.Drawing = drawing;
				hapticDefaults.Drawing.Haptics.Buttons = buttons;
				Inkeys::Config restoredHaptics;
				if (!hapticDefaults.Write() || !restoredHaptics.ReadAll() ||
					restoredHaptics.Drawing.Haptics.Drawing.load() != drawing ||
					restoredHaptics.Drawing.Haptics.Buttons.load() != buttons)
				{
					std::fputs("[ConfigBoundary] FAIL: independent pen haptic preferences did not round-trip\n", stderr);
					return 1;
				}
			}
			stage = "Draw3 device preferences";
			Inkeys::Config deviceDefaults;
			constexpr int automaticAcceleration = static_cast<int>(Inkeys::Draw3RenderAccelerationPreference::Automatic);
			if (deviceDefaults.Experimental.Inkeys3.Draw3.RenderAcceleration.load() != automaticAcceleration ||
				!deviceDefaults.Experimental.Inkeys3.Draw3.EnableZhaoxinCompatibility ||
				!writeBytes(mainConfig, "{}") || !deviceDefaults.ReadAll() ||
				deviceDefaults.Experimental.Inkeys3.Draw3.RenderAcceleration.load() != automaticAcceleration ||
				!deviceDefaults.Experimental.Inkeys3.Draw3.EnableZhaoxinCompatibility)
			{
				std::fputs("[ConfigBoundary] FAIL: Draw3 device preferences did not default to automatic/compatible\n", stderr);
				return 1;
			}
			// 画布渲染加速四档：自动 / 硬件加速 / 软件加速 / 硬件加速（兼容一）。
			for (const int acceleration : { 0, 1, 2, 3 })
				for (const bool compatibility : { false, true })
				{
					deviceDefaults.Experimental.Inkeys3.Draw3.RenderAcceleration = acceleration;
					deviceDefaults.Experimental.Inkeys3.Draw3.EnableZhaoxinCompatibility = compatibility;
					Inkeys::Config restoredDevice;
					if (!deviceDefaults.Write() || !restoredDevice.ReadAll() ||
						restoredDevice.Experimental.Inkeys3.Draw3.RenderAcceleration.load() != acceleration ||
						restoredDevice.Experimental.Inkeys3.Draw3.EnableZhaoxinCompatibility.load() != compatibility)
					{
						std::fputs("[ConfigBoundary] FAIL: Draw3 device preferences did not round-trip\n", stderr);
						return 1;
					}
					Inkeys::Config copiedDevice;
					copiedDevice = restoredDevice;
					Inkeys::Config miniDevice;
					if (!miniDevice.ReadMini({ "Experimental.Inkeys3.Draw3.RenderAcceleration",
						"Experimental.Inkeys3.Draw3.EnableZhaoxinCompatibility" }) ||
						miniDevice.Experimental.Inkeys3.Draw3.RenderAcceleration.load() != acceleration ||
						miniDevice.Experimental.Inkeys3.Draw3.EnableZhaoxinCompatibility.load() != compatibility ||
						copiedDevice.Experimental.Inkeys3.Draw3.RenderAcceleration.load() != acceleration ||
						copiedDevice.Experimental.Inkeys3.Draw3.EnableZhaoxinCompatibility.load() != compatibility)
						return 1;
					const auto uploadInfo = restoredDevice.GetUploadInfo();
					if (uploadInfo.find("RenderAcceleration") != std::string::npos ||
						uploadInfo.find("EnableZhaoxinCompatibility") != std::string::npos) return 1;
				}
			// 加速档只接受精确整数 0..3；兆芯兼容只接受布尔值；非法值均回到默认。
			const std::pair<const char*, const char*> invalidDeviceValues[]{ { "4", "0" }, { "-1", "1" },
				{ "true", "\"false\"" }, { "\"1\"", "null" }, { "null", "{}" }, { "{}", "[]" }, { "[]", "0" } };
			for (const auto& [acceleration, compatibility] : invalidDeviceValues)
			{
				Inkeys::Config invalidDevice;
				const std::string invalidJson = "{\"Experimental\":{\"Inkeys3\":{\"Draw3\":{" +
					std::string("\"RenderAcceleration\":") + acceleration +
					",\"EnableZhaoxinCompatibility\":" + compatibility + "}}}}";
				if (!writeBytes(mainConfig, invalidJson) || !invalidDevice.ReadAll() ||
					invalidDevice.Experimental.Inkeys3.Draw3.RenderAcceleration.load() != automaticAcceleration ||
					!invalidDevice.Experimental.Inkeys3.Draw3.EnableZhaoxinCompatibility)
				{
					std::fputs("[ConfigBoundary] FAIL: invalid Draw3 device preferences were accepted\n", stderr);
					return 1;
				}
			}
			stage = "palm eraser configuration";
			{
				using PalmSettings = Inkeys::Drawing::Draw3::PalmEraser::Settings;
				struct RestorePalmDeviceDefault final
				{
					bool previous = Inkeys::ConfigDetail::GetDefaultLargeScreenDevice();
					~RestorePalmDeviceDefault() { Inkeys::ConfigDetail::SetDefaultLargeScreenDevice(previous); }
				} restorePalmDefault;
				const auto palmSnapshot = [](const Inkeys::Config& value)
				{
					const auto& saved = value.Drawing.PalmEraser;
					PalmSettings result;
					result.enabled = saved.Enabled.load(); result.thresholdPercent = saved.ThresholdPercent.load();
					result.recognitionWindowMs = saved.RecognitionWindowMs.load();
					result.parallelWriting = saved.ParallelWriting.load();
					result.sizeMode = saved.SizeMode.load();
					result.sizeMethods = { saved.SizeMethodCircle.load(), saved.SizeMethodRectangle.load(), saved.SizeMethodSquare.load() };
					result.sizeMultiplierPercent = saved.SizeMultiplierPercent.load();
					result.tools = { saved.Tools.Pen.load(), saved.Tools.HardPen.load(), saved.Tools.Highlighter.load(),
						saved.Tools.Laser.load(), saved.Tools.Eraser.load(), saved.Tools.Shape.load(), saved.Tools.Brush.load() };
					return result;
				};
				const auto requirePalm = [](bool condition, const char* check)
				{
					if (!condition) std::fprintf(stderr, "[ConfigBoundary] FAIL: PalmEraser %s\n", check);
					return condition;
				};
				for (const bool largeScreen : { false, true })
				{
					Inkeys::ConfigDetail::SetDefaultLargeScreenDevice(largeScreen);
					PalmSettings defaults; defaults.enabled = largeScreen;
					Inkeys::Config fresh, mini;
					if (!requirePalm(writeBytes(mainConfig, "{}") && fresh.ReadAll()
						&& mini.ReadMini({ "Drawing.PalmEraser" }) && palmSnapshot(fresh) == defaults
						&& palmSnapshot(mini) == defaults, "frozen device defaults/ReadMini")) return 1;
					// 缺省大屏即使没有 EDID 仍开启，并用用户确认的100×100系统DIP阈值。
					Inkeys::Drawing::Draw3::SpeedEraser::DisplayScale noEdid;
					noEdid.monitor = 1; noEdid.pixelWidth = 1920; noEdid.pixelHeight = 1080;
					noEdid.logicalOutputKnown = true;
					const auto fallbackScale = Inkeys::Drawing::Draw3::PalmEraser::ResolvePreviewScale(noEdid);
					Inkeys::Drawing::Draw3::PalmEraser::State fallbackState;
					fallbackState.Begin(palmSnapshot(fresh), fallbackScale,
						Inkeys::Drawing::Draw3::PalmEraser::ToolCategory::Pen, 1000, 1000);
					(void)fallbackState.Observe({100,100,100,100,
						Inkeys::Drawing::Draw3::SpeedEraser::ContactAreaUnits::CanvasPixels}, 1050);
					if (!requirePalm(fallbackScale.available && fallbackScale.estimated
						&& fallbackState.active == largeScreen, "EDID loss preserves frozen device default and DIP recognition")) return 1;
					for (const int window : { 100, 150, 250, 500 }) for (const int percent : { 1, 9, 10, 24, 25, 100, 400 })
					{
						auto& saved = fresh.Drawing.PalmEraser;
						saved.Enabled = !largeScreen; saved.ThresholdPercent = percent;
						saved.RecognitionWindowMs = window; saved.ParallelWriting = window != 250;
						saved.SizeMode = window % 3;
						saved.SizeMethodCircle = percent % 4; saved.SizeMethodRectangle = (percent + 1) % 4;
						saved.SizeMethodSquare = (percent + 2) % 4; saved.SizeMultiplierPercent = 25 + percent % 276;
						const std::array fields{ &saved.Tools.Pen, &saved.Tools.HardPen, &saved.Tools.Highlighter,
							&saved.Tools.Laser, &saved.Tools.Eraser, &saved.Tools.Shape, &saved.Tools.Brush };
						for (size_t index = 0; index < fields.size(); ++index) *fields[index] = (index + window + percent) % 2 == 0;
						const auto expected = palmSnapshot(fresh);
						Inkeys::Config restored, partial;
						partial.UI.FrameRate = 30;
						if (!requirePalm(fresh.Write() && restored.ReadAll()
							&& partial.ReadMini({ "Drawing.PalmEraser" }) && palmSnapshot(restored) == expected
							&& palmSnapshot(partial) == expected && partial.UI.FrameRate == 30,
							"valid values and seven tools roundtrip")) return 1;
						Inkeys::Config copied, assigned; copied = restored; assigned = restored;
						if (!requirePalm(palmSnapshot(copied) == expected && palmSnapshot(assigned) == expected
							&& restored.GetUploadInfo().find("PalmEraser") == std::string::npos,
							"copy/assignment/NoUpload")) return 1;
						copied.ResetToDefaults();
						if (!requirePalm(palmSnapshot(copied) == defaults, "reset and Brush default")) return 1;
					}
					// 类型和宽整数必须在窄化前拒绝，不能把低32位误读为100或150。
					for (const char* key : { "ThresholdPercent", "RecognitionWindowMs" })
						for (const char* invalid : { "true", "false", "250.0", "\"250\"", "-1", "0", "401",
							"4294967396", "4294967446", "18446744073709551615", "null", "{}", "[]" })
						{
							const auto json = std::string("{\"Drawing\":{\"PalmEraser\":{\"") + key + "\":" + invalid + "}}}";
							Inkeys::Config invalidAll, invalidMini;
							if (!requirePalm(writeBytes(mainConfig, json) && invalidAll.ReadAll()
								&& invalidMini.ReadMini({ "Drawing.PalmEraser" }) && palmSnapshot(invalidAll) == defaults
								&& palmSnapshot(invalidMini) == defaults, "strict integer type/range fallback")) return 1;
						}
					for (const char* invalid : { "0", "1", "\"false\"", "null", "{}", "[]" })
					{
						const auto json = std::string("{\"Drawing\":{\"PalmEraser\":{\"Enabled\":") + invalid
							+ ",\"ParallelWriting\":" + invalid + ",\"Tools\":{\"Brush\":" + invalid + "}}}}";
						Inkeys::Config invalidAll, invalidMini;
						if (!requirePalm(writeBytes(mainConfig, json) && invalidAll.ReadAll()
							&& invalidMini.ReadMini({ "Drawing.PalmEraser" }) && palmSnapshot(invalidAll) == defaults
							&& palmSnapshot(invalidMini) == defaults, "strict bool fallback")) return 1;
					}
				}
			}
			stage = "taskbar scale device defaults";
			struct RestoreDeviceDefault final
			{
				bool previous = Inkeys::ConfigDetail::GetDefaultLargeScreenDevice();
				~RestoreDeviceDefault() { Inkeys::ConfigDetail::SetDefaultLargeScreenDevice(previous); }
			} restoreDeviceDefault;
			for (const bool largeScreen : { false, true })
			{
				Inkeys::ConfigDetail::SetDefaultLargeScreenDevice(largeScreen);
				// 大屏设备默认任务栏基础量 1，其余设备默认关闭 0。
				const int defaultMode = largeScreen ? 1 : 0;
				Inkeys::Config scaleDefaults;
				if (scaleDefaults.UI.Bar.UseTaskbarHeightAsScaleBase.load() != defaultMode)
					return 1;
				for (const char* value : { "missing", "-1", "3", "1.0", "2.0", "\"1\"", "\"false\"", "4294967297", "null", "{}", "[]" })
				{
					const std::string document = std::string(value) == "missing" ? "{}"
						: "{\"UI\":{\"Bar\":{\"UseTaskbarHeightAsScaleBase\":" + std::string(value) + "}}}";
					if (!writeBytes(mainConfig, document)) return 1;
					scaleDefaults.UI.Bar.Zoom2 = 1.5;
					scaleDefaults.UI.Bar.UseTaskbarHeightAsScaleBase = 2;
					if (!scaleDefaults.ReadMini({ "UI.Bar.UseTaskbarHeightAsScaleBase" }) ||
						scaleDefaults.UI.Bar.UseTaskbarHeightAsScaleBase.load() != defaultMode ||
						scaleDefaults.UI.Bar.Zoom2.load() != 1.5) return 1;
					scaleDefaults.UI.Bar.UseTaskbarHeightAsScaleBase = 2;
					if (!scaleDefaults.ReadAll() ||
						scaleDefaults.UI.Bar.UseTaskbarHeightAsScaleBase.load() != defaultMode) return 1;
				}
				struct ScaleModeCase final
				{
					const char* json;
					int expected;
				};
				for (const auto& test : { ScaleModeCase{ "false", 0 }, ScaleModeCase{ "true", 2 },
					ScaleModeCase{ "0", 0 }, ScaleModeCase{ "1", 1 }, ScaleModeCase{ "2", 2 } })
				{
					const std::string document = "{\"UI\":{\"Bar\":{\"UseTaskbarHeightAsScaleBase\":"
						+ std::string(test.json) + "}}}";
					if (!writeBytes(mainConfig, document) || !scaleDefaults.ReadAll() ||
						scaleDefaults.UI.Bar.UseTaskbarHeightAsScaleBase.load() != test.expected) return 1;
					scaleDefaults.UI.Bar.UseTaskbarHeightAsScaleBase = (test.expected + 1) % 3;
					if (!scaleDefaults.ReadMini({ "UI.Bar.UseTaskbarHeightAsScaleBase" }) ||
						scaleDefaults.UI.Bar.UseTaskbarHeightAsScaleBase.load() != test.expected) return 1;
					Inkeys::Config frozenScale;
					frozenScale = scaleDefaults;
					scaleDefaults.UI.Bar.UseTaskbarHeightAsScaleBase = (test.expected + 1) % 3;
					if (!frozenScale.Write()) return 1;
					Inkeys::Config restoredScale;
					if (!restoredScale.ReadAll() ||
						restoredScale.UI.Bar.UseTaskbarHeightAsScaleBase.load() != test.expected ||
						!restoredScale.ReadMini({ "UI.Bar.UseTaskbarHeightAsScaleBase" }) ||
						restoredScale.UI.Bar.UseTaskbarHeightAsScaleBase.load() != test.expected) return 1;
					const auto scaleUpload = restoredScale.GetUploadInfo();
					restoredScale.UI.Bar.UseTaskbarHeightAsScaleBase = (test.expected + 1) % 3;
					if (restoredScale.GetUploadInfo() != scaleUpload) return 1;
				}
				scaleDefaults.UI.Bar.UseTaskbarHeightAsScaleBase = 2;
				scaleDefaults.ResetToDefaults();
				if (scaleDefaults.UI.Bar.UseTaskbarHeightAsScaleBase.load() != defaultMode) return 1;
			}
			stage = "fresh file";
			globalPath = (root / "fresh").wstring() + L"\\";
			Inkeys::Config freshConfig;
			const bool freshCreated = freshConfig.Write() &&
				std::filesystem::exists(root / "fresh" / "Inkeys" / "Config" / "main.json");
			if (!freshCreated)
			{
				std::fputs("[ConfigBoundary] FAIL: first-run file creation was blocked\n", stderr);
				return 1;
			}
			std::fputs("[ConfigBoundary] PASS: bounded reads, first-run creation, touch reconnect, Draw3 and device-based UI scale defaults\n", stderr);
			return 0;
		}
		catch (...)
		{
			std::fprintf(stderr,
				"[ConfigBoundary] FAIL: isolated test exception at %s\n", stage);
			return 1;
		}
	}

	int RunDdbDisabledPreservationTest() noexcept
	{
		try
		{
			const auto root = Inkeys::Testing::ArtifactDirectory() /
				("ddb-disabled-" + std::to_string(GetCurrentProcessId()));
			const auto directory = root / "DesktopDrawpadBlocker";
			std::filesystem::create_directories(directory);
			const auto sentinel = directory / "user-data.txt";
			std::ofstream file(sentinel, std::ios::binary | std::ios::trunc);
			file << "preserve";
			file.close();
			pluginPath = root.wstring() + L"\\";
			Inkeys::config.PlugIn.DesktopDrawpadBlocker.Enable = false;
			StartDesktopDrawpadBlocker();
			std::ifstream after(sentinel, std::ios::binary);
			const std::string content(std::istreambuf_iterator<char>{ after },
				std::istreambuf_iterator<char>{});
			if (content != "preserve")
			{
				std::fputs("[DdbDisabled] FAIL: unknown file was removed\n", stderr);
				return 1;
			}
			std::fputs("[DdbDisabled] PASS: unknown directory contents preserved\n", stderr);
			return 0;
		}
		catch (...)
		{
			std::fputs("[DdbDisabled] FAIL: isolated test exception\n", stderr);
			return 1;
		}
	}

	int RunPptComResourceVerificationTest() noexcept
	{
		try
		{
			const auto root = Inkeys::Testing::ArtifactDirectory() /
				("pptcom-resource-" + std::to_string(GetCurrentProcessId()));
			std::filesystem::create_directories(root);
			const auto file = root / "PptCOM.dll";
			if (!PublishEmbeddedResourceFileAtomically(file.wstring(),
				L"DLL", MAKEINTRESOURCE(222))) return 1;
			const HANDLE verified = OpenVerifiedEmbeddedResourceFile(
				file.wstring(), L"DLL", MAKEINTRESOURCE(222));
			if (verified == INVALID_HANDLE_VALUE) return 1;
			const HANDLE writer = CreateFileW(file.c_str(), GENERIC_WRITE,
				FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
			const bool writeBlocked = writer == INVALID_HANDLE_VALUE;
			if (writer != INVALID_HANDLE_VALUE) CloseHandle(writer);
			ACTCTX actCtx = {};
			actCtx.cbSize = sizeof(actCtx);
			actCtx.dwFlags = ACTCTX_FLAG_RESOURCE_NAME_VALID | ACTCTX_FLAG_HMODULE_VALID;
			actCtx.lpResourceName = MAKEINTRESOURCE(221);
			actCtx.hModule = GetModuleHandleW(nullptr);
			const HANDLE activation = CreateActCtxW(&actCtx);
			ULONG_PTR cookie = 0;
			const bool active = activation != INVALID_HANDLE_VALUE &&
				ActivateActCtx(activation, &cookie) != FALSE;
			const HMODULE loaded = active ? LoadLibraryW(file.c_str()) : nullptr;
			if (loaded) FreeLibrary(loaded);
			if (active) DeactivateActCtx(0, cookie);
			if (activation != INVALID_HANDLE_VALUE) ReleaseActCtx(activation);
			CloseHandle(verified);
			const HANDLE publicationLock = CreateFileW(file.c_str(), GENERIC_READ,
				FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
			const bool atomicFailurePreserved = publicationLock != INVALID_HANDLE_VALUE &&
				!PublishEmbeddedResourceFileAtomically(file.wstring(),
					L"DLL", MAKEINTRESOURCE(222));
			if (publicationLock != INVALID_HANDLE_VALUE) CloseHandle(publicationLock);
			const HANDLE stillVerified = OpenVerifiedEmbeddedResourceFile(
				file.wstring(), L"DLL", MAKEINTRESOURCE(222));
			if (stillVerified != INVALID_HANDLE_VALUE) CloseHandle(stillVerified);
			const std::wstring resourcePath = file.wstring();
			const DWORD originalAttributes = GetFileAttributesW(file.c_str());
			// 仅本测试新建的私有文件设只读；生产助手不修改 attributes。
			const bool correctReadonlySet = originalAttributes != INVALID_FILE_ATTRIBUTES &&
				SetFileAttributesW(file.c_str(), originalAttributes | FILE_ATTRIBUTE_READONLY) != FALSE;
			const HANDLE correctReadonly = correctReadonlySet
				? EnsureVerifiedEmbeddedResourceFile(resourcePath, L"DLL", MAKEINTRESOURCE(222))
				: INVALID_HANDLE_VALUE;
			BY_HANDLE_FILE_INFORMATION readonlyInfo = {};
			const bool correctReadonlyVerified = correctReadonly != INVALID_HANDLE_VALUE &&
				GetFileInformationByHandle(correctReadonly, &readonlyInfo) != FALSE &&
				(readonlyInfo.dwFileAttributes & FILE_ATTRIBUTE_READONLY) != 0;
			if (correctReadonly != INVALID_HANDLE_VALUE) CloseHandle(correctReadonly);
			const bool correctReadonlyRestored = correctReadonlySet &&
				SetFileAttributesW(file.c_str(), originalAttributes) != FALSE;
			std::ofstream corrupted(file, std::ios::binary | std::ios::trunc);
			corrupted << "untrusted";
			corrupted.close();
			const HANDLE rejected = OpenVerifiedEmbeddedResourceFile(
				file.wstring(), L"DLL", MAKEINTRESOURCE(222));
			if (rejected != INVALID_HANDLE_VALUE) CloseHandle(rejected);
			const bool wrongReadonlySet = originalAttributes != INVALID_FILE_ATTRIBUTES &&
				SetFileAttributesW(file.c_str(), originalAttributes | FILE_ATTRIBUTE_READONLY) != FALSE;
			const HANDLE wrongReadonly = wrongReadonlySet
				? EnsureVerifiedEmbeddedResourceFile(resourcePath, L"DLL", MAKEINTRESOURCE(222))
				: INVALID_HANDLE_VALUE;
			if (wrongReadonly != INVALID_HANDLE_VALUE) CloseHandle(wrongReadonly);
			const HANDLE preservedFile = CreateFileW(file.c_str(), GENERIC_READ,
				FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
			std::array<char, 9> preservedBytes = {};
			DWORD preservedCount = 0;
			LARGE_INTEGER preservedSize = {};
			const bool wrongReadonlyPreserved = wrongReadonlySet && wrongReadonly == INVALID_HANDLE_VALUE &&
				preservedFile != INVALID_HANDLE_VALUE && GetFileSizeEx(preservedFile, &preservedSize) != FALSE &&
				preservedSize.QuadPart == static_cast<LONGLONG>(preservedBytes.size()) &&
				ReadFile(preservedFile, preservedBytes.data(), static_cast<DWORD>(preservedBytes.size()), &preservedCount, nullptr) != FALSE &&
				preservedCount == preservedBytes.size() && std::memcmp(preservedBytes.data(), "untrusted", preservedBytes.size()) == 0;
			if (preservedFile != INVALID_HANDLE_VALUE) CloseHandle(preservedFile);
			const bool wrongReadonlyRestored = wrongReadonlySet &&
				SetFileAttributesW(file.c_str(), originalAttributes) != FALSE;
			if (!writeBlocked || !loaded || !atomicFailurePreserved ||
				stillVerified == INVALID_HANDLE_VALUE ||
				rejected != INVALID_HANDLE_VALUE)
			{
				std::fputs("[PptComResource] FAIL: load, corruption or concurrent writer contract\n", stderr);
				return 1;
			}
			if (!correctReadonlyVerified || !correctReadonlyRestored || !wrongReadonlyPreserved || !wrongReadonlyRestored)
			{
				std::fprintf(stderr, "[PptComResource] FAIL: readonly correct=%d restored=%d wrong_preserved=%d restored=%d\n",
					correctReadonlyVerified, correctReadonlyRestored, wrongReadonlyPreserved, wrongReadonlyRestored);
				return 1;
			}
			std::fputs("[PptComResource] PASS: embedded bytes verified under read lock; correct readonly reuse and wrong readonly preservation\n", stderr);
			return 0;
		}
		catch (...)
		{
			std::fputs("[PptComResource] FAIL: isolated test exception\n", stderr);
			return 1;
		}
	}
}

INKEYS_SUITE("crash-filter", "[pure][startup][alone][nohook]", RunCrashFilterLifecycleTest);
INKEYS_SUITE("desktop-shortcut", "[pure][config][shortcut][alone]", []
	{
		const int queue = Inkeys::UI::Setting::RunBusinessCancellationProductionTest();
		return queue ? queue : RunDesktopShortcutTest();
	});
INKEYS_SUITE("config-boundary", "[pure][config][alone]", RunConfigBoundaryTest);
INKEYS_SUITE("ddb-disabled-preserve", "[pure][config][alone]", RunDdbDisabledPreservationTest);
INKEYS_SUITE("pptcom-resource", "[pure][ppt][alone]", RunPptComResourceVerificationTest);
INKEYS_SUITE("supertop-token-failure", "[pure][startup][alone]", RunSuperTopTokenFailureTest);

TEST_CASE("超级置顶只接力一次，接力后仍无权限时记为失败", "[pure][startup]")
{
	constexpr bool enabled = true, tokenReady = true, uiAccess = true, relayed = true;
	CHECK(DecideSuperTopStartup(enabled, tokenReady, !uiAccess, !relayed) == SuperTopStartup::Relay);
	CHECK(DecideSuperTopStartup(enabled, tokenReady, !uiAccess, relayed) == SuperTopStartup::Failed);
	CHECK(DecideSuperTopStartup(enabled, tokenReady, uiAccess, relayed) == SuperTopStartup::Skip);
	CHECK(DecideSuperTopStartup(enabled, tokenReady, uiAccess, !relayed) == SuperTopStartup::Skip);
	// 用户没有开启时，即使带着接力参数也不能改动设置。
	CHECK(DecideSuperTopStartup(!enabled, tokenReady, !uiAccess, relayed) == SuperTopStartup::Skip);
	CHECK(DecideSuperTopStartup(enabled, !tokenReady, !uiAccess, relayed) == SuperTopStartup::Skip);
}
