import Inkeys.Text.Split;
import Inkeys.UI.RenderPipeline;

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "IdtPerformanceLaunch.h"
#include "IdtPerformanceTimeline.h"
#include "../Inkeys/Log/Log.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <locale>
#include <optional>
#include "IdtSingleInstance.h"
#include "../Inkeys/Drawing/Draw3/Draw3.Performance.h"
#include <json/json.h>
#include <objbase.h>
#include <shellapi.h>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string_view>
#include <vector>

#pragma comment(lib, "Shell32.lib")

namespace Inkeys::Launch::Timeline
{
	namespace
	{
		struct Event
		{
			std::int64_t qpc;
			const char* name;
			std::uint64_t related;
			unsigned tool, workspace;
			std::int64_t tileX, tileY;
			std::uint64_t items;
		};
		constexpr std::size_t Capacity = 16384;
		std::unique_ptr<Event[]> events;
		std::atomic<bool> enabled{ false };
		std::atomic<std::uint64_t> seen{ 0 };
		thread_local std::uint64_t correctionId = 0;
		std::int64_t frequency = 0, steadyAnchor = 0, qpcAnchor = 0, calibrationSpan = 0;
		bool configured = false;

		std::int64_t Qpc() noexcept
		{
			LARGE_INTEGER value{};
			return QueryPerformanceCounter(&value) ? value.QuadPart : 0;
		}

		// 保留校准区间宽度。用相对差换算，避免把 steady_clock 的纳秒戳直接当成 QPC。
		std::int64_t ToQpc(std::int64_t ticks) noexcept
		{
			using Period = std::chrono::steady_clock::period;
			return ticks ? qpcAnchor + std::llround(double(ticks - steadyAnchor) * Period::num * frequency / Period::den) : 0;
		}
	}

	std::uint64_t Record(const char* event, std::uint64_t related, unsigned tool, unsigned workspace,
		std::int64_t tileX, std::int64_t tileY, std::uint64_t items) noexcept
	{
		if (!enabled.load(std::memory_order_acquire)) return 0;
		const auto index = seen.fetch_add(1, std::memory_order_relaxed);
		if (index >= Capacity) return 0;
		events[index] = { Qpc(), event, related, tool, workspace, tileX, tileY, items };
		return index + 1;
	}

	Correction::Correction(std::uint64_t items) noexcept
		: id_(Record("correction_begin", 0, 0, 0, 0, 0, items)), previous_(correctionId)
	{
		correctionId = id_;
	}
	void Correction::Finish(bool applied, bool deferred) noexcept
	{
		correctionId = previous_;
		if (id_) Record(applied ? "correction_applied" : deferred ? "correction_deferred" : "correction_failed", id_);
		id_ = 0;
	}
	Correction::~Correction() { if (id_) Finish(false, false); }
	void Tile(const char* path, std::int64_t x, std::int64_t y, std::uint64_t items) noexcept
	{
		if (enabled.load(std::memory_order_relaxed)) Record(path, correctionId, 0, 0, x, y, items);
	}
}

namespace Inkeys::Launch
{
	namespace
	{
		constexpr wchar_t kCaptureArgument[] = L"--draw3-performance";
		constexpr wchar_t kOwnerFile[] = L"\\.draw3-performance-owner.lock";

		std::string Utf8(const std::wstring& value)
		{
			if (value.empty()) return {};
			const int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
				value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
			if (!count) throw std::runtime_error("invalid UTF-16");
			std::string result(count, '\0');
			if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
				static_cast<int>(value.size()), result.data(), count, nullptr, nullptr))
				throw std::runtime_error("UTF-8 conversion failed");
			return result;
		}

		bool ValidAbsoluteDirectory(const std::wstring& path) noexcept
		{
			// 旧 SuperTop 使用 * / ? 括定参数，路径不能含这些字符或末尾反斜杠。
			if (path.empty() || path.size() >= MAX_PATH || path.back() == L'\\'
				|| path.back() == L'/' || path.find_first_of(L"*?\"<>|") != path.npos)
				return false;
			const bool drive = path.size() > 3 && ((path[0] >= L'A' && path[0] <= L'Z')
				|| (path[0] >= L'a' && path[0] <= L'z')) && path[1] == L':' && path[2] == L'\\';
			const bool unc = path.size() > 2 && path[0] == L'\\' && path[1] == L'\\';
			if (!drive && !unc) return false;
			if (path.find(L':', drive ? 2 : 0) != path.npos || path.find(L'/') != path.npos)
				return false;
			size_t offset = drive ? 3 : 2, components = 0;
			while (offset < path.size())
			{
				const size_t end = path.find(L'\\', offset);
				const size_t length = (end == path.npos ? path.size() : end) - offset;
				if (!length || path[offset + length - 1] == L'.'
					|| path[offset + length - 1] == L' ') return false;
				for (size_t index = offset; index < offset + length; ++index)
					if (path[index] < 32) return false;
				++components;
				if (end == path.npos) break;
				offset = end + 1;
			}
			return drive || components >= 3; // UNC 必须包含 server/share/session。
		}

		bool UniqueExistingDirectory(const std::wstring& path)
		{
			const DWORD attributes = GetFileAttributesW(path.c_str());
			if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
			for (const wchar_t* name : { kOwnerFile, L"\\launch.json", L"\\completion.json",
				L"\\diagnostic-session.json", L"\\diagnostic-events.csv", L"\\ui3-frames.csv", L"\\ui3-batches.csv" })
				if (GetFileAttributesW((path + name).c_str()) != INVALID_FILE_ATTRIBUTES) return false;
			for (const wchar_t* pattern : { L"\\host-*", L"\\launch-failure-*.json" })
			{
				WIN32_FIND_DATAW found{};
				HANDLE search = FindFirstFileW((path + pattern).c_str(), &found);
				if (search != INVALID_HANDLE_VALUE) { FindClose(search); return false; }
			}
			return true;
		}

		bool WriteNewJson(const std::wstring& path, const Json::Value& value) noexcept
		{
			try
			{
				Json::StreamWriterBuilder builder;
				builder["indentation"] = "  ";
				const std::string bytes = Json::writeString(builder, value) + "\r\n";
				const std::wstring temporary = path + L".tmp-" + std::to_wstring(GetCurrentProcessId());
				HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr,
					CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
				if (file == INVALID_HANDLE_VALUE) return false;
				DWORD written = 0;
				bool success = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()),
					&written, nullptr) != FALSE && written == bytes.size() && FlushFileBuffers(file) != FALSE;
				CloseHandle(file);
				// 不覆盖已有握手；完整 JSON 落盘后原子发布，避免脚本读取半个文件。
				if (success) success = MoveFileExW(temporary.c_str(), path.c_str(),
					MOVEFILE_WRITE_THROUGH) != FALSE;
				if (!success) DeleteFileW(temporary.c_str());
				return success;
			}
			catch (...) { return false; }
		}

		std::wstring NewSessionName()
		{
			GUID guid{};
			if (FAILED(CoCreateGuid(&guid))) return {};
			wchar_t guidText[40]{};
			if (!StringFromGUID2(guid, guidText, ARRAYSIZE(guidText))) return {};
			SYSTEMTIME time{};
			GetSystemTime(&time);
			wchar_t prefix[64]{};
			swprintf_s(prefix, L"%04u%02u%02u-%02u%02u%02u-%lu-", time.wYear,
				time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond,
				static_cast<unsigned long>(GetCurrentProcessId()));
			return std::wstring(prefix) + std::wstring(guidText + 1, 36);
		}
	}

	void PerformanceLaunch::StartTimeline() noexcept
	{
		using namespace Timeline;
		if (!finalOwner_) return;
		timelineRequested_ = true;
		try
		{
			LARGE_INTEGER hz{};
			if (!QueryPerformanceFrequency(&hz) || hz.QuadPart <= 0) return;
			frequency = hz.QuadPart;
			const auto before = Qpc();
			steadyAnchor = std::chrono::steady_clock::now().time_since_epoch().count();
			calibrationSpan = Qpc() - before;
			if (before <= 0 || calibrationSpan < 0) return;
			qpcAnchor = before + calibrationSpan / 2;
			events = std::make_unique<Event[]>(Capacity);
			enabled.store(true, std::memory_order_release);
			configured = UI::RenderPipeline::ConfigureRawCapture();
		}
		catch (...) { configured = false; }
	}

	static bool WriteTimeline(const std::filesystem::path& root, DWORD pid, int frameRate,
		const std::optional<UI::RenderPipeline::RawCaptureReport>& raw, bool& dropped) noexcept
	{
		using namespace Timeline;
		namespace Pipeline = UI::RenderPipeline;
		try
		{
			const bool available = raw && raw->sealed;
			const auto count = seen.load(std::memory_order_relaxed);
			const auto retained = (std::min<std::uint64_t>)(count, Capacity);
			// 业务事件与调度器各自有界，任何一方耗尽都不能把另一方丢掉。
			const auto open = [&](const wchar_t* name, const char* header)
			{
				std::ofstream stream;
				stream.exceptions(std::ios::badbit | std::ios::failbit);
				stream.imbue(std::locale::classic());
				// 此工程使用 MSVC C++20，独占创建以保留已存在的现场证据。
				stream.open(root / name, std::ios::binary | std::ios::_Noreplace);
				stream << header << "\r\n";
				return stream;
			};
			auto actions = open(L"diagnostic-events.csv", "id,qpc,event,related,tool,workspace,tile_x,tile_y,items");
			for (std::uint64_t i = 0; i < retained; ++i)
			{
				const auto& e = events[i];
				actions << i + 1 << ',' << e.qpc << ',' << e.name << ',' << e.related << ',' << e.tool << ','
					<< e.workspace << ',' << e.tileX << ',' << e.tileY << ',' << e.items << "\r\n";
			}
			actions.close();
			auto batches = open(L"ui3-batches.csv", "batch,start_qpc,end_qpc,valid,work,executed,device_lost,recovery,target_fps");
			if (available) for (const auto& b : raw->batches)
				batches << b.batchSerial << ',' << ToQpc(b.beginTicks) << ',' << ToQpc(b.endTicks) << ',' << b.validTime
					<< ',' << b.work << ',' << b.executed << ',' << b.deviceLost << ',' << b.recoveryAttempted << ',' << b.targetFps << "\r\n";
			batches.close();
			auto frames = open(L"ui3-frames.csv", "batch,serial,client,epoch,segment,backend,result,valid,start_qpc,end_qpc,previous_qpc,commit_status,commit_qpc,previous_commit_qpc,attempted,committed,failed,deferred,animated,folded,fold_active,bar_width,bar_opacity,raw_dt_ms,used_dt_ms,present_lock_ms,draw_ms,get_dc_ms,ulw_ms,release_dc_ms,end_draw_ms,wake_ms,display_ms,layout_ms,animation_ms,lighting_ms,dirty_ms,resources_ms,light_slices,light_misses,light_creates,light_failures");
			constexpr const char* clients[] = { "Bar", "StartupPreview", "PptBottomLeft", "PptBottomRight", "PptMiddleLeft", "PptMiddleRight", "Settings" };
			static_assert(std::size(clients) == static_cast<size_t>(Pipeline::Client::Count));
			static_assert(static_cast<size_t>(Pipeline::FrameStage::Count) == 13);
			if (available) for (const auto& c : raw->callbacks)
			{
				const auto& f = c.frame;
				const auto& light = f.light;
				const bool failed = f.presentFailed || f.callbackException || c.result == Pipeline::FrameResult::DeviceLost
					|| FAILED(f.resourceResult) || FAILED(f.getDcResult) || FAILED(f.releaseDcResult) || FAILED(f.endDrawResult)
					|| (f.ulwAttempted && f.ulwError);
				frames << c.batchSerial << ',' << c.callbackSerial << ',' << clients[static_cast<size_t>(c.client)]
					<< ',' << c.contextEpoch << ',' << c.activitySegment << ',' << (c.backend == Pipeline::Backend::Warp ? "warp" : "hardware")
					<< ',' << static_cast<int>(c.result) << ',' << c.validTime << ',' << ToQpc(c.startTicks) << ',' << ToQpc(c.endTicks)
					<< ',' << ToQpc(c.previousActiveCallbackTicks) << ',' << static_cast<int>(c.barCommitStatus)
					<< ',' << ToQpc(f.barCommitTicks) << ',' << ToQpc(c.previousTrueBarCommitTicks) << ',' << f.presentAttempted
					<< ',' << f.presentCommitted << ',' << failed << ',' << (f.presentDeferred || f.backoffSkipped)
					<< ',' << f.animationAdvanced << ',' << f.folded << ',' << f.foldActive << ',' << f.barWidth << ',' << f.barOpacity
					<< ',' << f.rawDtSeconds * 1000 << ',' << f.animationDtSeconds * 1000;
				for (double ms : f.stageMs) frames << ',' << ms;
				frames << ',' << light.slices << ',' << light.roundedParentMiss + light.geometryParentMiss
					<< ',' << light.roundedParentCreate + light.geometryParentCreate
					<< ',' << light.roundedParentFailure + light.geometryParentFailure << "\r\n";
			}
			frames.close();
			Json::Value info;
			info["schema_version"] = 1;
			info["session_id"] = Utf8(root.filename().wstring());
			info["pid"] = Json::UInt(pid);
			info["qpc_frequency"] = Json::Int64(frequency);
			info["clock_uncertainty_qpc"] = Json::Int64(calibrationSpan);
			info["ui_available"] = available;
			info["ui_fps"] = frameRate == 30 ? 30 : 60;
			info["events_seen"] = Json::UInt64(count);
			info["events_retained"] = Json::UInt64(retained);
			info["events_dropped"] = Json::UInt64(count - retained);
			info["callbacks_seen"] = Json::UInt64(available ? raw->callbackSeen : 0);
			info["callbacks_retained"] = Json::UInt64(available ? raw->callbackRetained : 0);
			info["callbacks_dropped"] = Json::UInt64(available ? raw->callbackDropped : 0);
			info["batches_seen"] = Json::UInt64(available ? raw->batchSeen : 0);
			info["batches_retained"] = Json::UInt64(available ? raw->batchRetained : 0);
			info["batches_dropped"] = Json::UInt64(available ? raw->batchDropped : 0);
			info["invalid_callbacks"] = Json::UInt64(available ? raw->invalidCallbacks : 0);
			info["invalid_batches"] = Json::UInt64(available ? raw->invalidBatches : 0);
			info["invalid_commits"] = Json::UInt64(available ? raw->invalidBarCommitStamps : 0);
			info["unverified_commits"] = Json::UInt64(available ? raw->unverifiedBarCommits : 0);
			dropped = count != retained || (available && (raw->callbackDropped || raw->batchDropped));
			const bool exported = WriteNewJson((root / L"diagnostic-session.json").wstring(), info) && available;
			Log::Info(Log::Module::UI3, "performance.timeline callbacks={} events={} dropped={} exported={}",
				available ? raw->callbackSeen : 0, count, dropped, exported);
			return exported;
		}
		catch (...) { Log::Warn(Log::Module::UI3, "performance.timeline export failed"); return false; }
	}

	void PerformanceLaunch::ExportTimeline(int frameRate) noexcept
	{
		using namespace Timeline;
		namespace Pipeline = UI::RenderPipeline;
		if (!timelineRequested_) return;
		// 主线程已停止输入、绘制及 UI 调度线程，所有写入槽均已发布。
		enabled.store(false, std::memory_order_release);
		try
		{
			const auto raw = configured ? Pipeline::TakeRawCapture() : std::nullopt;
			timelineExported_ = WriteTimeline(outputDirectory_, processId_, frameRate, raw, timelineDropped_);
		}
		catch (...) { timelineExported_ = false; }
	}

	PerformanceLaunch::~PerformanceLaunch()
	{
		if (ownerLock_ != INVALID_HANDLE_VALUE) CloseHandle(ownerLock_);
	}

	PerformanceArgumentResult PerformanceLaunch::ParseArguments(int count, wchar_t* const* arguments) noexcept
	{
		try
		{
			int captureIndex = -1;
			for (int index = 1; index < count; ++index)
			{
				const std::wstring_view argument(arguments[index]);
				constexpr int prefixLength = static_cast<int>(ARRAYSIZE(kCaptureArgument) - 1);
				if (argument.size() < prefixLength || CompareStringOrdinal(argument.data(),
					prefixLength, kCaptureArgument, prefixLength, TRUE) != CSTR_EQUAL) continue;
				if (argument == L"--draw3-performance-test" || argument == L"--draw3-performance-launch-test")
				{
					if (index == 1 && count == 2) return argument == L"--draw3-performance-test"
						? PerformanceArgumentResult::Probe : PerformanceArgumentResult::LaunchProbe;
					errorReason_ = "probe_requires_exact_arguments";
					return PerformanceArgumentResult::Invalid;
				}
				if (argument != kCaptureArgument || captureIndex != -1)
				{
					errorReason_ = "invalid_or_duplicate_performance_argument";
					return PerformanceArgumentResult::Invalid;
				}
				captureIndex = index;
			}
			if (captureIndex == -1) return PerformanceArgumentResult::None;
			if (captureIndex + 1 >= count || !ValidAbsoluteDirectory(arguments[captureIndex + 1]))
			{
				errorReason_ = "absolute_session_directory_required";
				return PerformanceArgumentResult::Invalid;
			}
			for (int index = 1; index < count; ++index)
			{
				if (index == captureIndex || index == captureIndex + 1) continue;
				const std::wstring_view argument(arguments[index]);
				// SuperTop 最终进程带启动交接参数，实际身份仍交由 Adopt 完整校验。
				if (argument.starts_with(HandoffPrefix) && argument.size() > ARRAYSIZE(HandoffPrefix) - 1) continue;
				if (argument != L"-SuperTopComplete" && argument != L"-Whiteboard" && argument != L"-WarnTry"
					&& argument != L"-CrashTry" && argument != L"-Restart")
				{
					errorReason_ = "unexpected_performance_argument";
					return PerformanceArgumentResult::Invalid;
				}
			}
			if (!UniqueExistingDirectory(arguments[captureIndex + 1]))
			{
				errorReason_ = "session_directory_missing_or_reused";
				return PerformanceArgumentResult::Invalid;
			}
			outputDirectory_ = arguments[captureIndex + 1];
			return PerformanceArgumentResult::Capture;
		}
		catch (...) { errorReason_ = "performance_argument_validation_failed"; return PerformanceArgumentResult::Invalid; }
	}

	bool PerformanceLaunch::CreateConfiguredDirectory(const std::wstring& executableDirectory) noexcept
	{
		if (Enabled()) return true; // 显式目录优先，不更改持久化性能开关。
		try
		{
			const auto root = std::filesystem::path(executableDirectory) / L"log" / L"Draw3Performance";
			std::error_code error;
			std::filesystem::create_directories(root, error);
			const std::wstring name = NewSessionName();
			const std::wstring directory = (root / name).wstring();
			if (error || name.empty() || !ValidAbsoluteDirectory(directory)
				|| !CreateDirectoryW(directory.c_str(), nullptr))
			{
				errorReason_ = "configured_session_directory_failed";
				return false;
			}
			outputDirectory_ = directory;
			configured_ = true;
			return true;
		}
		catch (...) { errorReason_ = "configured_session_directory_failed"; return false; }
	}

	bool PerformanceLaunch::ReadProcessIdentity() noexcept
	{
		try
		{
			FILETIME creation{}, exit{}, kernel{}, user{};
			if (!GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user)) return false;
			SYSTEMTIME time{};
			if (!FileTimeToSystemTime(&creation, &time)) return false;
			wchar_t text[40]{};
			swprintf_s(text, L"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ", time.wYear,
				time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond, time.wMilliseconds);
			processStartTime_ = text;
			processStartFiletime_ = std::to_wstring((static_cast<ULONGLONG>(creation.dwHighDateTime) << 32)
				| creation.dwLowDateTime);
			processId_ = GetCurrentProcessId();
			if (executablePath_.empty())
			{
				wchar_t module[MAX_PATH]{};
				const DWORD length = GetModuleFileNameW(nullptr, module, ARRAYSIZE(module));
				if (!length || length >= ARRAYSIZE(module)) return false;
				executablePath_.assign(module, length);
			}
			HANDLE token = nullptr;
			if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
			{
				DWORD value = 0, bytes = 0;
				uiAccessKnown_ = GetTokenInformation(token, TokenUIAccess, &value,
					sizeof(value), &bytes) != FALSE;
				uiAccess_ = value != 0;
				CloseHandle(token);
			}
			return true;
		}
		catch (...) { return false; }
	}

	Json::Value PerformanceLaunch::Identity(const char* status) const
	{
		Json::Value value(Json::objectValue);
		value["schema_version"] = 1;
		value["session_id"] = Utf8(std::filesystem::path(outputDirectory_).filename().wstring());
		value["final_pid"] = static_cast<Json::UInt>(processId_);
		value["process_start_time"] = Utf8(processStartTime_);
		value["process_start_filetime_utc"] = Utf8(processStartFiletime_);
		value["status"] = status;
		value["output_directory"] = Utf8(outputDirectory_);
		value["exe_path"] = Utf8(executablePath_);
		value["software_version"] = Utf8(version_);
		value["edition_date"] = Utf8(editionDate_);
		value["process_architecture"] = Utf8(architecture_);
		value["source"] = configured_ ? "experimental_option" : "command_line";
		value["ui_access"] = uiAccessKnown_ ? Json::Value(uiAccess_) : Json::Value();
		return value;
	}

	bool PerformanceLaunch::BeginFinalProcess(const std::wstring& executablePath,
		const std::wstring& version, const std::wstring& editionDate,
		const std::wstring& architecture) noexcept
	{
		if (!Enabled()) return true;
		if (finalOwner_ || ownerLock_ != INVALID_HANDLE_VALUE)
		{
			errorReason_ = "session_already_owned";
			return false;
		}
		try
		{
			executablePath_ = executablePath;
			version_ = version;
			editionDate_ = editionDate;
			architecture_ = architecture;
			if (!ReadProcessIdentity()) { errorReason_ = "process_identity_failed"; return false; }
			ownerLock_ = CreateFileW((outputDirectory_ + kOwnerFile).c_str(), GENERIC_WRITE,
				FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (ownerLock_ == INVALID_HANDLE_VALUE) { errorReason_ = "session_owner_reservation_failed"; return false; }
			if (!WriteNewJson(outputDirectory_ + L"\\launch.json", Identity("started")))
			{
				errorReason_ = "launch_handshake_write_failed";
				return false;
			}
			finalOwner_ = true;
			return true;
		}
		catch (...) { errorReason_ = "launch_handshake_failed"; return false; }
	}

	void PerformanceLaunch::NoteFailure(const char* reason, DWORD code) noexcept
	{
		if (!Enabled() || failureReason_) return;
		failureReason_ = reason;
		failureCode_ = code;
	}

	void PerformanceLaunch::SetLogFile(const std::wstring& path)
	{
		if (Enabled()) logFile_ = path;
	}

	void PerformanceLaunch::Disable() noexcept
	{
		if (ownerLock_ != INVALID_HANDLE_VALUE) CloseHandle(ownerLock_);
		ownerLock_ = INVALID_HANDLE_VALUE;
		outputDirectory_.clear();
		finalOwner_ = false;
	}

	bool PerformanceLaunch::WriteBeforeFinalFailure() noexcept
	{
		if (!Enabled() || finalOwner_ || completed_) return false;
		completed_ = true;
		try
		{
			if (GetFileAttributesW((outputDirectory_ + L"\\launch.json").c_str()) != INVALID_FILE_ATTRIBUTES
				|| !ReadProcessIdentity()) return false;
			Json::Value value = Identity("failed_before_final");
			value.removeMember("final_pid");
			value["pid"] = static_cast<Json::UInt>(processId_);
			value["reason"] = failureReason_ ? failureReason_ : (std::strcmp(errorReason_, "none") == 0
				? "startup_stopped_before_final" : errorReason_);
			value["win32_error"] = static_cast<Json::UInt>(failureCode_);
			return WriteNewJson(outputDirectory_ + L"\\launch-failure-"
				+ std::to_wstring(processId_) + L".json", value);
		}
		catch (...) { return false; }
	}

	bool PerformanceLaunch::Complete(const Drawing::Draw3::PerformanceExportStatus& capture,
		int exitCode, bool normalShutdown, bool restarting) noexcept
	{
		if (!finalOwner_ || completed_) return false;
		completed_ = true;
		try
		{
			const bool exported = (!timelineRequested_ || timelineExported_) && capture.enabled && capture.hostRuns > 0
				&& capture.exportedHostRuns == capture.hostRuns && capture.failedHostRuns == 0
				&& capture.unavailableHostRuns == 0;
			const bool dropped = timelineDropped_ || capture.framesDropped > 0 || capture.inputsDropped > 0
				|| capture.receiptsDropped > 0 || capture.proofOverflow > 0
				|| capture.lifecycleDropped > 0 || capture.admissionDropped > 0;
			const bool failed = failureReason_ || !normalShutdown || exitCode != 0 || capture.runFailedHostRuns > 0;
			const char* status = failed ? "failed" : (exported && !dropped ? "completed" : "incomplete");
			const char* reason = failureReason_ ? failureReason_ : (!normalShutdown ? "startup_did_not_complete"
				: (exitCode != 0 || capture.runFailedHostRuns > 0 ? "runtime_failed"
					: (!exported ? "capture_or_export_unavailable" : (dropped ? "capacity_exhausted"
						: (restarting ? "restart_requested" : "normal_exit")))));
			Json::Value value = Identity(status);
			value["exit_code"] = exitCode;
			value["reason"] = reason;
			value["startup_failure_code"] = static_cast<Json::UInt>(failureCode_);
			value["normal_shutdown"] = normalShutdown;
			value["timeline_exported"] = timelineExported_;
			value["timeline_dropped"] = timelineDropped_;
			value["export_succeeded"] = exported;
			value["capture_complete"] = exported && !dropped;
			value["samples_dropped"] = dropped;
			// 基础采集完成与调用明细前缀覆盖分别报告，不能用前者冒充全程细项齐全。
			value["graphics_detail_complete"] = exported && capture.graphicsCallsDropped == 0
				&& capture.graphicsGroupCallsDropped == 0 && capture.resourcesDropped == 0
				&& capture.graphicsSiteCollisions == 0;
			value["log_file"] = Utf8(logFile_);
			Json::Value& result = value["export_status"];
			result["enabled"] = capture.enabled;
#define INKEYS_PERFORMANCE_STATUS(jsonName, member) result[jsonName] = static_cast<Json::UInt64>(capture.member)
			INKEYS_PERFORMANCE_STATUS("host_runs", hostRuns);
			INKEYS_PERFORMANCE_STATUS("exported_host_runs", exportedHostRuns);
			INKEYS_PERFORMANCE_STATUS("failed_host_runs", failedHostRuns);
			INKEYS_PERFORMANCE_STATUS("startup_failed_host_runs", startupFailedHostRuns);
			INKEYS_PERFORMANCE_STATUS("run_failed_host_runs", runFailedHostRuns);
			INKEYS_PERFORMANCE_STATUS("unavailable_host_runs", unavailableHostRuns);
			INKEYS_PERFORMANCE_STATUS("frames_seen", framesSeen);
			INKEYS_PERFORMANCE_STATUS("frames_retained", framesRetained);
			INKEYS_PERFORMANCE_STATUS("frames_dropped", framesDropped);
			INKEYS_PERFORMANCE_STATUS("inputs_seen", inputsSeen);
			INKEYS_PERFORMANCE_STATUS("inputs_retained", inputsRetained);
			INKEYS_PERFORMANCE_STATUS("inputs_dropped", inputsDropped);
			INKEYS_PERFORMANCE_STATUS("receipts_seen", receiptsSeen);
			INKEYS_PERFORMANCE_STATUS("receipts_retained", receiptsRetained);
			INKEYS_PERFORMANCE_STATUS("receipts_dropped", receiptsDropped);
			INKEYS_PERFORMANCE_STATUS("lifecycle_seen", lifecycleSeen);
			INKEYS_PERFORMANCE_STATUS("lifecycle_retained", lifecycleRetained);
			INKEYS_PERFORMANCE_STATUS("lifecycle_dropped", lifecycleDropped);
			INKEYS_PERFORMANCE_STATUS("admission_seen", admissionSeen);
			INKEYS_PERFORMANCE_STATUS("admission_retained", admissionRetained);
			INKEYS_PERFORMANCE_STATUS("admission_dropped", admissionDropped);
			INKEYS_PERFORMANCE_STATUS("proof_overflow", proofOverflow);
			INKEYS_PERFORMANCE_STATUS("payload_budget_bytes", payloadBudgetBytes);
			INKEYS_PERFORMANCE_STATUS("graphics_calls_seen", graphicsCallsSeen);
			INKEYS_PERFORMANCE_STATUS("graphics_calls_retained", graphicsCallsRetained);
			INKEYS_PERFORMANCE_STATUS("graphics_calls_dropped", graphicsCallsDropped);
			INKEYS_PERFORMANCE_STATUS("slow_graphics_calls_seen", slowGraphicsCallsSeen);
			INKEYS_PERFORMANCE_STATUS("slow_graphics_calls_retained", slowGraphicsCallsRetained);
			INKEYS_PERFORMANCE_STATUS("slow_graphics_calls_dropped", slowGraphicsCallsDropped);
			INKEYS_PERFORMANCE_STATUS("resources_seen", resourcesSeen);
			INKEYS_PERFORMANCE_STATUS("resources_retained", resourcesRetained);
			INKEYS_PERFORMANCE_STATUS("resources_dropped", resourcesDropped);
			INKEYS_PERFORMANCE_STATUS("graphics_group_calls_dropped", graphicsGroupCallsDropped);
			INKEYS_PERFORMANCE_STATUS("graphics_site_collisions", graphicsSiteCollisions);
#undef INKEYS_PERFORMANCE_STATUS
			return WriteNewJson(outputDirectory_ + L"\\completion.json", value);
		}
		catch (...) { return false; }
	}

	int RunPerformanceLaunchProbe() noexcept
	{
		try
		{
			wchar_t temporary[MAX_PATH]{};
			if (!GetTempPathW(ARRAYSIZE(temporary), temporary)) return 1;
			const std::wstring root = std::wstring(temporary) + L"Inkeys Performance Probe " + NewSessionName();
			if (!CreateDirectoryW(root.c_str(), nullptr)) return 1;
			struct Cleanup final
			{
				std::wstring root;
				std::vector<std::wstring> directories;
				~Cleanup()
				{
					// 只删除本测试创建的确切文件/空目录，不递归移动或删除未知路径。
					for (const auto& directory : directories)
					{
						for (const wchar_t* name : { kOwnerFile, L"\\launch.json", L"\\completion.json",
							L"\\diagnostic-session.json", L"\\diagnostic-events.csv", L"\\ui3-frames.csv", L"\\ui3-batches.csv" })
							DeleteFileW((directory + name).c_str());
						DeleteFileW((directory + L"\\launch-failure-" + std::to_wstring(GetCurrentProcessId()) + L".json").c_str());
						RemoveDirectoryW(directory.c_str());
					}
					DeleteFileW((root + L"\\blocked").c_str());
					RemoveDirectoryW(root.c_str());
				}
			} cleanup{ root, {} };
			const auto parse = [](PerformanceLaunch& launch, const std::wstring& command)
				{
					int count = 0;
					LPWSTR* arguments = CommandLineToArgvW(command.c_str(), &count);
					if (!arguments) return PerformanceArgumentResult::Invalid;
					const auto result = launch.ParseArguments(count, arguments);
					LocalFree(arguments);
					return result;
				};
			const auto read = [](const std::wstring& path)
				{
					Json::Value value;
					std::ifstream file{ std::filesystem::path(path), std::ios::binary };
					Json::CharReaderBuilder builder;
					std::string errors;
					if (!file || !Json::parseFromStream(builder, file, &value, &errors))
						throw std::runtime_error("probe JSON missing");
					return value;
				};
			PerformanceLaunch disabled;
			if (parse(disabled, L"Inkeys.exe") != PerformanceArgumentResult::None
				|| disabled.Enabled() || disabled.OwnsFinalProcess()) return 1;
			// 实验输出无法创建目录时允许放弃本次采集，保留普通产品启动能力。
			PerformanceLaunch optionalFailure;
			HANDLE blocked = CreateFileW((root + L"\\blocked").c_str(), GENERIC_WRITE,
				0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (blocked == INVALID_HANDLE_VALUE) return 1;
			CloseHandle(blocked);
			if (optionalFailure.CreateConfiguredDirectory(root + L"\\blocked")) return 1;
			optionalFailure.Disable();
			if (optionalFailure.Enabled() || !optionalFailure.BeginFinalProcess(L"", L"", L"", L"")) return 1;
			for (const auto* command : { L"Inkeys.exe --draw3-performance", L"Inkeys.exe --draw3-performance relative",
				L"Inkeys.exe --DRAW3-PERFORMANCE relative",
				L"Inkeys.exe --draw3-performance=bad", L"Inkeys.exe --draw3-performance-test extra",
				L"Inkeys.exe other --draw3-performance-launch-test" })
			{
				PerformanceLaunch invalid;
				if (parse(invalid, command) != PerformanceArgumentResult::Invalid || invalid.Enabled()) return 1;
			}
			for (unsigned test = 0; test < 17; ++test)
			{
				const std::wstring directory = root + L"\\诊断 空格-" + std::to_wstring(test);
				if (!CreateDirectoryW(directory.c_str(), nullptr)) return 1;
				cleanup.directories.push_back(directory);
				const std::wstring command = L"Inkeys.exe --draw3-performance \"" + directory + L"\"";
				PerformanceLaunch launch;
				if (parse(launch, command) != PerformanceArgumentResult::Capture) return 1;
				if (!launch.CreateConfiguredDirectory(root + L"\\unused")
					|| launch.OutputDirectory() != directory) return 1;
				for (const auto& extra : { std::wstring(L" extra"), std::wstring(L" --draw3-performance \"") + directory + L"\"" })
				{
					PerformanceLaunch invalid;
					if (parse(invalid, command + extra) != PerformanceArgumentResult::Invalid) return 1;
				}
				// 复用产品 Split 的两层括定格式，验证带空格/中文路径经 SuperTop 仍是同一 argv。
				const auto tokens = Inkeys::Split::Run(command, L'*');
				std::wstring forwarded;
				for (size_t index = 1; index < tokens.size(); ++index) forwarded += tokens[index] + L" ";
				const auto helper = Inkeys::Split::Run(L"-CmdLine=?" + forwarded + L"? -UiAccess=1", L'?');
				if (helper.size() != 2) return 1;
				const size_t first = helper[0].find(L'?'), last = helper[0].rfind(L'?');
				PerformanceLaunch finalArguments;
				if (parse(finalArguments, L"Inkeys.exe -SuperTopComplete " + helper[0].substr(first + 1, last - first - 1)
					+ L" -Whiteboard " + HandoffPrefix + L"Local\\Inkeys.Handoff.{00000000-0000-0000-0000-000000000001}")
					!= PerformanceArgumentResult::Capture || finalArguments.OutputDirectory() != directory) return 1;
				if (test == 0)
				{
					const auto existing = std::filesystem::path(directory) / L"ui3-frames.csv";
					std::ofstream(existing) << "reserved";
					PerformanceLaunch collision;
					if (parse(collision, command) != PerformanceArgumentResult::Invalid || std::filesystem::file_size(existing) != 8) return 1;
					if (!DeleteFileW(existing.c_str())) return 1;
				}
				if (test == 3)
				{
					launch.NoteFailure("already_running", ERROR_ALREADY_EXISTS);
					if (!launch.WriteBeforeFinalFailure()
						|| GetFileAttributesW((directory + L"\\completion.json").c_str()) != INVALID_FILE_ATTRIBUTES) return 1;
					const auto failure = read(directory + L"\\launch-failure-" + std::to_wstring(GetCurrentProcessId()) + L".json");
					if (failure["status"].asString() != "failed_before_final" || failure.isMember("final_pid")) return 1;
					PerformanceLaunch rejectedRetry;
					if (parse(rejectedRetry, command) != PerformanceArgumentResult::Invalid) return 1;
					continue;
				}
				if (!launch.BeginFinalProcess(L"", L"probe", L"probe", L"probe") || !launch.OwnsFinalProcess()) return 1;
				if (launch.BeginFinalProcess(L"", L"probe", L"probe", L"probe") || !launch.OwnsFinalProcess()) return 1;
				const auto identity = read(directory + L"\\launch.json");
				if (identity["final_pid"].asUInt() != GetCurrentProcessId() || identity["exe_path"].asString().empty()
					|| identity["process_start_filetime_utc"].asString().empty()) return 1;
				if (finalArguments.BeginFinalProcess(L"", L"probe", L"probe", L"probe")) return 1;
				PerformanceLaunch reused;
				if (parse(reused, command) != PerformanceArgumentResult::Invalid) return 1;
				if (test == 16)
				{
					// 独立调度器只执行内存回调，不启动产品窗口、设备或真实鼠标输入。
					namespace Pipeline = UI::RenderPipeline;
					if (Timeline::Record("stroke") != 0) return 1;
					launch.StartTimeline();
					if (!Timeline::configured || !Pipeline::ConfigureRawCapture(0)) return 1;
					const auto stroke = Timeline::Record("stroke", 0, 1);
					if (stroke != 1 || Timeline::Record("fold_draw", stroke) != 2) return 1;
					Timeline::Correction correction(1);
					Timeline::Tile("tile_pool", -2, 3, 2);
					correction.Finish(true, false);
					Timeline::Tile("tile_single", 1, 0, 1);
					Pipeline::Scheduler scheduler;
					std::atomic_int calls{ 0 };
					if (!scheduler.ConfigureRawCapture(2) || !scheduler.Register(Pipeline::Client::Bar,
						[&](const Pipeline::FrameContext& context)
						{
							if (auto* f = Pipeline::CurrentFrameDiagnostics())
							{
								f->barSampled = f->animationAdvanced = f->presentAttempted = f->presentCommitted = true;
								f->ulwAttempted = f->ulwSucceeded = f->folded = f->foldActive = true;
								f->epoch = context.epoch.generation;
								f->presentAttemptFrameSerial = calls.load() + 1;
								Pipeline::StampBarCommit(f, true, f->presentAttemptFrameSerial, f->epoch);
							}
							return ++calls < 3 ? Pipeline::FrameResult::Continue : Pipeline::FrameResult::Idle;
						}) || !scheduler.Start([](auto time)
						{
							Pipeline::FrameContext context;
							context.frameTime = time;
							context.epoch.generation = 1;
							return context;
						})) return 1;
					scheduler.Request(Pipeline::Client::Bar);
					for (int wait = 0; wait < 500 && calls.load() < 3; ++wait) Sleep(10);
					scheduler.Stop();
					Timeline::enabled.store(false);
					const auto raw = scheduler.TakeRawCapture();
					launch.timelineExported_ = WriteTimeline(directory, GetCurrentProcessId(), 60, raw, launch.timelineDropped_);
					if (!raw || raw->trueBarCommits < 3 || !launch.timelineExported_ || !launch.timelineDropped_
						|| Timeline::Record("stroke") != 0) return 1;
					const auto info = read(directory + L"\\diagnostic-session.json");
					if (info["events_retained"].asUInt() != 6 || info["callbacks_retained"].asUInt() != 2
						|| !info["callbacks_dropped"].asUInt() || info["invalid_commits"].asUInt()) return 1;
					std::ifstream eventFile(std::filesystem::path(directory) / L"diagnostic-events.csv");
					const std::string csv{ std::istreambuf_iterator<char>(eventFile), std::istreambuf_iterator<char>() };
					if (csv.find(",tile_pool,3,0,0,-2,3,2") == std::string::npos
						|| csv.find(",tile_single,0,") == std::string::npos) return 1;
				}
				Drawing::Draw3::PerformanceExportStatus capture{};
				capture.enabled = true;
				capture.hostRuns = capture.exportedHostRuns = 2;
				capture.startupFailedHostRuns = 1; // 首代 DComp 失败不等于导出失败。
				capture.framesSeen = capture.framesRetained = 10;
				capture.graphicsCallsSeen = capture.graphicsCallsRetained = 10;
				capture.slowGraphicsCallsSeen = capture.slowGraphicsCallsRetained = 2;
				capture.resourcesSeen = capture.resourcesRetained = 2;
				if (test == 1) { capture.framesSeen = 11; capture.framesDropped = 1; }
				if (test == 2) { capture.failedHostRuns = 1; capture.exportedHostRuns = 1; }
				if (test == 4) { capture.receiptsSeen = 2; capture.receiptsRetained = 1; capture.receiptsDropped = 1; }
				if (test == 5) capture.proofOverflow = 1;
				if (test == 6) capture.runFailedHostRuns = 1;
				if (test == 7) launch.NoteFailure("startup_failed", 0xD201u);
				if (test == 8) { capture.inputsSeen = 2; capture.inputsRetained = 1; capture.inputsDropped = 1; }
				if (test == 9) { capture.graphicsCallsSeen = 11; capture.graphicsCallsDropped = 1; }
				if (test == 10) { capture.slowGraphicsCallsSeen = 3; capture.slowGraphicsCallsDropped = 1; }
				if (test == 11) { capture.resourcesSeen = 3; capture.resourcesDropped = 1; }
				if (test == 12) capture.graphicsGroupCallsDropped = 1;
				if (test == 13) capture.graphicsSiteCollisions = 1;
				// 新输入证据掉样必须影响整轮完整性，不能只报告图形明细。
				if (test == 14) { capture.lifecycleSeen = 2; capture.lifecycleRetained = 1; capture.lifecycleDropped = 1; }
				if (test == 15) { capture.admissionSeen = 2; capture.admissionRetained = 1; capture.admissionDropped = 1; }
				if (!launch.Complete(capture, 0, test != 7, false) || launch.Complete(capture, 0, true, false)) return 1;
				const auto completion = read(directory + L"\\completion.json");
				const char* expected = test == 0 || (test >= 9 && test < 14) ? "completed" : (test == 6 || test == 7 ? "failed" : "incomplete");
				if (completion["status"].asString() != expected
					|| completion["timeline_dropped"].asBool() != (test == 16)
					|| completion["process_start_filetime_utc"] != identity["process_start_filetime_utc"]
					|| completion["exe_path"] != identity["exe_path"]
					|| completion["capture_complete"].asBool() != (test == 0 || test == 6 || test == 7 || (test >= 9 && test < 14))
					|| completion["graphics_detail_complete"].asBool() != (test != 2 && test != 9 && test != 11 && test != 12 && test != 13)
					|| completion["export_status"]["lifecycle_dropped"].asUInt64() != capture.lifecycleDropped
					|| completion["export_status"]["admission_dropped"].asUInt64() != capture.admissionDropped
					|| completion["export_status"]["graphics_calls_seen"].asUInt64() != capture.graphicsCallsSeen
					|| completion["export_status"]["slow_graphics_calls_dropped"].asUInt64() != capture.slowGraphicsCallsDropped
					|| completion["export_status"]["graphics_site_collisions"].asUInt64() != capture.graphicsSiteCollisions
					|| completion["exit_code"].asInt() != 0) return 1;
			}
			std::fputs("[Draw3PerformanceLaunch] PASS: exact argv, SuperTop forwarding, exclusive identity, UI3 timeline, correction tiles and truthful completion\n", stderr);
			return 0;
		}
		catch (...) { std::fputs("[Draw3PerformanceLaunch] FAIL: exception\n", stderr); return 1; }
	}
}
