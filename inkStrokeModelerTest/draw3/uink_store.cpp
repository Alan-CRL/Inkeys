module;

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

module draw3.uink_store;

namespace draw3::uink
{
	namespace
	{
		static_assert(kUInkStoreMaxPageBytes == UInkReadLimits{}.maxTopLevelObjectBytes);
		static_assert(kUInkStoreMaxPageBytes <= (std::numeric_limits<DWORD>::max)());
		static_assert(UInkReadLimits{}.maxFileBytes <= (std::numeric_limits<DWORD>::max)());
		constexpr uint32_t kMaxPathSuffix = 100;

		enum Fault : unsigned
		{
			ShortWrite = 1 << 0,
			FailFlush = 1 << 1,
			FailTruncate = 1 << 2,
			FailMove = 1 << 3,
			FailReopen = 1 << 4,
			FailDeleteTemp = 1 << 5,
			FailReopenIdentity = 1 << 6,
		};
		std::atomic<unsigned> gTestFaults{ 0 };

		bool TakeFault(Fault fault) noexcept
		{
			return (gTestFaults.fetch_and(~static_cast<unsigned>(fault),
				std::memory_order_relaxed) & fault) != 0;
		}

		// 不消耗的故障：模拟持续占用（如删除临时文件一直被拒），复位前一直生效。
		bool HasFault(Fault fault) noexcept
		{
			return (gTestFaults.load(std::memory_order_relaxed) & fault) != 0;
		}

		class FileHandle
		{
		public:
			explicit FileHandle(HANDLE handle = INVALID_HANDLE_VALUE) noexcept : handle_(handle) {}
			~FileHandle() noexcept { Close(); }
			FileHandle(const FileHandle&) = delete;
			FileHandle& operator=(const FileHandle&) = delete;

			explicit operator bool() const noexcept { return handle_ != INVALID_HANDLE_VALUE; }
			HANDLE Get() const noexcept { return handle_; }

			DWORD CreateNew(const std::wstring& path) noexcept
			{
				// 读属性权限用于在替换前取得文件身份，重开后核对。
				handle_ = CreateFileW(path.c_str(), GENERIC_WRITE | FILE_READ_ATTRIBUTES, 0, nullptr,
					CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
				return *this ? ERROR_SUCCESS : GetLastError();
			}

			DWORD OpenWriter(const std::wstring& path) noexcept
			{
				if (TakeFault(FailReopen)) return ERROR_SHARING_VIOLATION;
				handle_ = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
					FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
				return *this ? ERROR_SUCCESS : GetLastError();
			}

			DWORD Close() noexcept
			{
				if (!*this) return ERROR_SUCCESS;
				if (!CloseHandle(handle_)) return GetLastError();
				handle_ = INVALID_HANDLE_VALUE;
				return ERROR_SUCCESS;
			}

		private:
			HANDLE handle_;
		};

		bool NameExists(DWORD error) noexcept
		{
			return error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS;
		}

		size_t FileNameStart(const std::wstring& path) noexcept
		{
			const size_t slash = path.find_last_of(L"\\/");
			if (slash != std::wstring::npos) return slash + 1;
			return path.size() >= 2 && path[1] == L':' ? 2 : 0;
		}

		std::wstring WithSuffix(const std::wstring& path, uint32_t suffix)
		{
			std::wstring result = path;
			const size_t dot = path.find_last_of(L'.');
			const size_t insertAt = dot != std::wstring::npos && dot > FileNameStart(path) ?
				dot : path.size();
			result.insert(insertAt, L"_" + std::to_wstring(suffix));
			return result;
		}

		// 删除一个临时文件；已不存在视为成功。
		DWORD DeleteTemp(const std::wstring& path) noexcept
		{
			if (HasFault(FailDeleteTemp)) return ERROR_SHARING_VIOLATION;
			if (DeleteFileW(path.c_str())) return ERROR_SUCCESS;
			const DWORD error = GetLastError();
			return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? ERROR_SUCCESS : error;
		}

		class TempFile
		{
		public:
			~TempFile() noexcept { (void)Cleanup(); }

			// 删除成功或确认已不存在才放弃所有权；失败时保留，析构时再试，写入器还可接管之后的重试。
			DWORD Cleanup() noexcept
			{
				file.Close();
				if (!ownsPath_) return ERROR_SUCCESS;
				const DWORD error = DeleteTemp(path_);
				if (error == ERROR_SUCCESS) ownsPath_ = false;
				return error;
			}

			// 删不掉时把路径交给写入器保管（之后的整理、重写、放弃重写与关闭时再删）；登记失败则保留所有权。
			void HandOver(std::vector<std::wstring>& leftovers) noexcept
			{
				if (!ownsPath_) return;
				try { leftovers.push_back(path_); }
				catch (...) { return; }
				ownsPath_ = false;
			}

			DWORD Create(const std::wstring& basePath)
			{
				constexpr std::wstring_view prefix = L".~";
				constexpr std::wstring_view suffix = L".tmp";
				constexpr std::wstring_view hex = L"0123456789abcdef";
				constexpr size_t markedDigits = 12;
				constexpr unsigned maxAttempts = 32;
				const size_t start = FileNameStart(basePath);
				auto target = std::wstring_view(basePath).substr(start);
				if (target.empty()) return ERROR_INVALID_NAME;

				// 叶名不得加长绝对路径。过短的目标只使用十六进制字符。
				const bool marked = target.size() >= prefix.size() + markedDigits + suffix.size();
				const size_t digits = marked ? markedDigits : (std::min)(size_t{ 8 }, target.size());
				while (!target.empty() && (target.back() == L'.' || target.back() == L' ')) target.remove_suffix(1);
				for (unsigned attempt = 0; attempt < maxAttempts; ++attempt)
				{
					const auto guid = CreateUInkGuid();
					if (!guid) return ERROR_GEN_FAILURE;
					path_.assign(basePath, 0, start);
					if (marked) path_ += prefix;
					for (size_t i = 0; i < digits; ++i)
						path_ += hex[(guid->Bytes()[i / 2] >> (i % 2 == 0 ? 4 : 0)) & 0x0f];
					if (marked) path_ += suffix;
					const auto leaf = std::wstring_view(path_).substr(start);
					// 避免短名随机到目标本身；CREATE_NEW 处理已有文件和跨进程碰撞。
					if (leaf.size() == target.size() && CompareStringOrdinal(leaf.data(),
						static_cast<int>(leaf.size()), target.data(), static_cast<int>(target.size()), TRUE) == CSTR_EQUAL)
						continue;
					const DWORD error = file.CreateNew(path_);
					ownsPath_ = error == ERROR_SUCCESS;
					if (!NameExists(error)) return error;
				}
				return ERROR_FILE_EXISTS;
			}

			DWORD Publish(const std::wstring& target, DWORD flags) noexcept
			{
				if (TakeFault(FailMove)) return ERROR_ACCESS_DENIED;
				if (!MoveFileExW(path_.c_str(), target.c_str(), flags | MOVEFILE_WRITE_THROUGH))
					return GetLastError();
				ownsPath_ = false;
				return ERROR_SUCCESS;
			}

			FileHandle file;

		private:
			std::wstring path_;
			bool ownsPath_ = false;
		};

		DWORD Seek(HANDLE handle, uint64_t offset) noexcept
		{
			if (offset > static_cast<uint64_t>((std::numeric_limits<LONGLONG>::max)()))
				return ERROR_INVALID_PARAMETER;
			LARGE_INTEGER position{};
			position.QuadPart = static_cast<LONGLONG>(offset);
			return SetFilePointerEx(handle, position, nullptr, FILE_BEGIN) ?
				ERROR_SUCCESS : GetLastError();
		}

		DWORD FileSize(HANDLE handle, uint64_t& size) noexcept
		{
			LARGE_INTEGER length{};
			if (!GetFileSizeEx(handle, &length)) return GetLastError();
			if (length.QuadPart < 0) return ERROR_INVALID_DATA;
			size = static_cast<uint64_t>(length.QuadPart);
			return ERROR_SUCCESS;
		}

		DWORD ReadExact(HANDLE handle, std::span<std::byte> bytes, uint64_t* bytesRead = nullptr) noexcept
		{
			if (bytes.empty()) return ERROR_SUCCESS;
			const auto requested = static_cast<DWORD>(bytes.size());
			DWORD read = 0;
			if (!ReadFile(handle, bytes.data(), requested, &read, nullptr)) return GetLastError();
			if (bytesRead) *bytesRead = read;
			return read == requested ? ERROR_SUCCESS : ERROR_HANDLE_EOF;
		}

		DWORD WriteExact(HANDLE handle, std::span<const std::byte> bytes) noexcept
		{
			const auto requested = static_cast<DWORD>(bytes.size());
			const DWORD length = TakeFault(ShortWrite) ? requested / 2 : requested;
			DWORD written = 0;
			if (!WriteFile(handle, bytes.data(), length, &written, nullptr)) return GetLastError();
			return written == requested ? ERROR_SUCCESS : ERROR_WRITE_FAULT;
		}

		DWORD Flush(HANDLE handle) noexcept
		{
			if (TakeFault(FailFlush)) return ERROR_WRITE_FAULT;
			return FlushFileBuffers(handle) ? ERROR_SUCCESS : GetLastError();
		}

		DWORD Truncate(HANDLE handle, uint64_t offset) noexcept
		{
			if (TakeFault(FailTruncate)) return ERROR_WRITE_FAULT;
			if (const DWORD error = Seek(handle, offset)) return error;
			return SetEndOfFile(handle) ? ERROR_SUCCESS : GetLastError();
		}

		void AddWriteDiagnostic(UInkStoreWriteResult& result, UInkDiagnosticCode code,
			const char* field, DWORD error, uint64_t offset = 0) noexcept
		{
			try
			{
				result.diagnostics.push_back(
					{ code, UInkDiagnosticSeverity::Error, offset, 0, field, error });
			}
			catch (...) {} // 分配失败时仍保留操作状态和 Win32 错误。
		}

		UInkStoreWriteResult WriteFailure(UInkDiagnosticCode code, const char* field,
			DWORD error = ERROR_SUCCESS, uint64_t offset = 0) noexcept
		{
			UInkStoreWriteResult result;
			result.systemError = error;
			result.failureStage = field;
			AddWriteDiagnostic(result, code, field, error, offset);
			return result;
		}

		template <typename Result>
		Result WithTempCleanup(TempFile& temp, Result result, std::vector<std::wstring>* leftovers = nullptr) noexcept
		{
			// 清理诊断附在主错误之后，结果中的 Win32 错误仍指向原操作。
			if (const DWORD error = temp.Cleanup())
			{
				AddWriteDiagnostic(result, UInkDiagnosticCode::IoError, "temp.cleanup", error);
				if (leftovers) temp.HandOver(*leftovers);
			}
			return result;
		}

		// 重试删除之前删不掉的临时文件；仍删不掉的保留，并在给出 report 时报告。
		void RetryLeftoverTemps(std::vector<std::wstring>& leftovers, UInkStoreWriteResult* report) noexcept
		{
			for (auto entry = leftovers.begin(); entry != leftovers.end();)
			{
				if (const DWORD error = DeleteTemp(*entry))
				{
					if (report) AddWriteDiagnostic(*report, UInkDiagnosticCode::IoError, "temp.cleanup", error);
					++entry;
				}
				else entry = leftovers.erase(entry);
			}
		}

		// 文件身份：卷序列号、文件索引与长度。卷不支持稳定文件 ID（FAT/exFAT 改名后索引会变）时不比较索引。
		struct StoreFileIdentity
		{
			DWORD volume = 0;
			uint64_t index = 0;
			uint64_t size = 0;
			bool stableIndex = false;
		};

		DWORD QueryStoreFileIdentity(HANDLE handle, StoreFileIdentity& identity) noexcept
		{
			BY_HANDLE_FILE_INFORMATION info{};
			if (!GetFileInformationByHandle(handle, &info)) return GetLastError();
			identity.volume = info.dwVolumeSerialNumber;
			identity.index = (uint64_t{ info.nFileIndexHigh } << 32) | info.nFileIndexLow;
			identity.size = (uint64_t{ info.nFileSizeHigh } << 32) | info.nFileSizeLow;
			DWORD flags = 0;
			identity.stableIndex = GetVolumeInformationByHandleW(handle, nullptr, 0, nullptr, nullptr, &flags, nullptr, 0) &&
				(flags & FILE_SUPPORTS_OPEN_BY_FILE_ID) != 0;
			return ERROR_SUCCESS;
		}

		// 按路径重开后核对是替换进去的那个文件（防止替换与重开之间路径被换掉）。
		bool IsExpectedFile(HANDLE handle, const StoreFileIdentity& expected) noexcept
		{
			StoreFileIdentity actual;
			if (TakeFault(FailReopenIdentity) || QueryStoreFileIdentity(handle, actual) != ERROR_SUCCESS) return false;
			return actual.volume == expected.volume && actual.size == expected.size &&
				(!expected.stableIndex || !actual.stableIndex || actual.index == expected.index);
		}

		UInkStoreWriteResult EncodeFailure(UInkEncodeResult& encoded, const char* stage = nullptr) noexcept
		{
			UInkStoreWriteResult result;
			result.failureStage = stage;
			result.diagnostics = std::move(encoded.diagnostics);
			return result;
		}

		UInkStoreWriteResult CopyRange(HANDLE source, HANDLE target,
			uint64_t offset, uint64_t length) noexcept
		{
			if (length == 0) return { true };
			if (const DWORD error = Seek(source, offset))
				return WriteFailure(UInkDiagnosticCode::IoError, "compact.seek", error, offset);
			std::array<std::byte, 64 * 1024> buffer;
			while (length != 0)
			{
				const auto size = static_cast<size_t>((std::min)(length, uint64_t{ buffer.size() }));
				const auto chunk = std::span(buffer).first(size);
				if (const DWORD error = ReadExact(source, chunk))
					return WriteFailure(UInkDiagnosticCode::IoError, "compact.read", error, offset);
				if (const DWORD error = WriteExact(target, chunk))
					return WriteFailure(UInkDiagnosticCode::WriteFailed, "compact.write", error, offset);
				offset += size;
				length -= size;
			}
			return { true };
		}

		UInkEncodeResult EncodeStorePage(const UInkCanvas& canvas, const UInkStreamContext& context)
		{
			UInkReadLimits limits;
			limits.maxFileBytes = kUInkStoreMaxPageBytes;
			return EncodeUInkPage(canvas, context.usesImplicitWorkspace, context.usesImplicitDevice, limits);
		}

		UInkStoreWriteResult ValidateStorePage(std::span<const std::byte> bytes,
			const UInkStreamContext& context, uint64_t offset, const UInkReadLimits& limits = {}) noexcept
		{
			// 写盘前用页读限制在内存中解码一次，保证写得进去就读得回来。
			uint64_t canvasCount = 0;
			auto decoded = DecodeUInkStream(bytes, limits, context, offset, canvasCount);
			if (decoded.status == UInkReadStatus::Complete && decoded.document &&
				canvasCount == 1 && decoded.document->canvases.size() == 1 &&
				!decoded.provenance.containsInvalidCompleteBlocks)
				return { true };

			UInkStoreWriteResult failure;
			failure.failureStage = "page.decode";
			failure.diagnostics = std::move(decoded.diagnostics);
			AddWriteDiagnostic(failure, UInkDiagnosticCode::SelfValidationFailed,
				failure.failureStage, ERROR_SUCCESS, decoded.failedObjectOffset.value_or(offset));
			return failure;
		}

		UInkStoreWriteResult ResolvePublishPath(const std::wstring& basePath, std::wstring& absolutePath)
		{
			if (FileNameStart(basePath) == basePath.size() || basePath.find(L'\0') != std::wstring::npos)
				return WriteFailure(UInkDiagnosticCode::IoError, "file.path", ERROR_INVALID_NAME);

			// 固定当前目录和相对路径的解析结果，后续文件操作共用这个绝对路径。
			std::array<wchar_t, 32768> fullPath;
			const DWORD length = GetFullPathNameW(basePath.c_str(), static_cast<DWORD>(fullPath.size()),
				fullPath.data(), nullptr);
			if (length == 0 || length >= fullPath.size())
				return WriteFailure(UInkDiagnosticCode::IoError, "file.path",
					length == 0 ? GetLastError() : ERROR_FILENAME_EXCED_RANGE);
			absolutePath.assign(fullPath.data(), length);
			return { true };
		}

		struct InitialFile
		{
			UInkHeader header;
			UInkStreamContext context;
			bool requiresSlideBinding = false;
			UInkEncodeResult prefix;
			UInkEncodeResult page;
		};

		UInkStoreWriteResult PrepareInitialFile(const UInkHeader& header,
			const std::optional<UInkHeaderExtension>& headerExtension, const UInkCanvas& firstPage,
			InitialFile& initial, const UInkReadLimits* limits = nullptr, uint64_t* headerLength = nullptr)
		{
			auto& context = initial.context;
			context.version = kUInkVersion;
			context.usesImplicitDevice = !headerExtension || headerExtension->devices.empty();
			context.usesImplicitWorkspace = !headerExtension || headerExtension->workspaces.empty();

			// 单页文件只接受一组 Workspace/Device；显式注册的 Workspace 首次保存就必须有页。
			if (firstPage.layerIndex != 0 || (!context.usesImplicitWorkspace &&
				(headerExtension->workspaces.size() != 1 ||
					firstPage.workspaceGuid != headerExtension->workspaces.front().guid)) ||
				(!context.usesImplicitDevice && std::none_of(headerExtension->devices.begin(),
					headerExtension->devices.end(), [&](const UInkDevice& device)
					{
						return firstPage.deviceGuid == device.guid;
					})))
				return WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "canvas.identity");

			initial.requiresSlideBinding = !context.usesImplicitWorkspace &&
				headerExtension->workspaces.front().workspaceType == 2;
			if (initial.requiresSlideBinding && !HasValidUInkPresentationBinding(firstPage))
				return WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "canvas.slideId");

			initial.header = header;
			initial.header.pageNum = 1;
			initial.header.deviceNum = context.usesImplicitDevice ? 1 :
				static_cast<uint32_t>(headerExtension->devices.size());
			initial.header.workspaceNum = 1;
			initial.prefix = EncodeUInkHeaderPrefix(initial.header, headerExtension);
			if (initial.prefix.status != UInkEncodeStatus::Success) return EncodeFailure(initial.prefix, "create.encode_header");

			if (headerLength)
			{
				*headerLength = initial.prefix.bytes.size();
				if (headerExtension)
				{
					auto headerBytes = EncodeUInkHeaderPrefix(initial.header, std::nullopt);
					if (headerBytes.status != UInkEncodeStatus::Success) return EncodeFailure(headerBytes, "create.encode_header");
					*headerLength = headerBytes.bytes.size();
				}
			}

			uint64_t pageLimit = kUInkStoreMaxPageBytes;
			if (limits)
			{
				const uint64_t fileLimit = (std::min)(limits->maxFileBytes, UInkReadLimits{}.maxFileBytes);
				if (initial.prefix.bytes.size() >= fileLimit)
					return WriteFailure(UInkDiagnosticCode::LimitExceeded, "file.bytes");

				auto pageLimits = *limits;
				pageLimit = (std::min)(pageLimit, fileLimit - initial.prefix.bytes.size());
				pageLimits.maxFileBytes = pageLimit;
				initial.page = EncodeUInkPage(firstPage, context.usesImplicitWorkspace, context.usesImplicitDevice,
					pageLimits);
			}
			else
				initial.page = EncodeStorePage(firstPage, context);
			if (initial.page.status != UInkEncodeStatus::Success) return EncodeFailure(initial.page, "create.encode_page");
			if (initial.page.bytes.size() > pageLimit)
				return WriteFailure(UInkDiagnosticCode::LimitExceeded, "page.bytes");

			context.headerExtension = headerExtension;
			return ValidateStorePage(initial.page.bytes, context, initial.prefix.bytes.size(),
				limits ? *limits : UInkReadLimits{});
		}

		UInkStoreWriteResult ValidateSnapshotFile(const InitialFile& initial, const UInkReadLimits& limits)
		{
			// 整读时 Header、可选扩展和页共用同一份对象数量、模型及字节预算。
			std::vector<std::byte> bytes;
			bytes.reserve(initial.prefix.bytes.size() + initial.page.bytes.size());
			bytes.insert(bytes.end(), initial.prefix.bytes.begin(), initial.prefix.bytes.end());
			bytes.insert(bytes.end(), initial.page.bytes.begin(), initial.page.bytes.end());
			auto decoded = DecodeUInkStream(bytes, limits);
			if (decoded.summary.outcome == UInkReadOutcome::Complete &&
				decoded.document && decoded.document->canvases.size() == 1)
				return { true };

			UInkStoreWriteResult failure;
			failure.failureStage = "file.decode";
			failure.diagnostics = std::move(decoded.diagnostics);
			AddWriteDiagnostic(failure, UInkDiagnosticCode::SelfValidationFailed,
				failure.failureStage, ERROR_SUCCESS, decoded.failedObjectOffset.value_or(0));
			return failure;
		}

		// 多屏 8：多个设备画布整读自检，要求完整且画布数一致。
		UInkStoreWriteResult ValidateSnapshotPages(std::span<const std::byte> prefix, std::span<const std::byte> pages,
			size_t expected, const UInkReadLimits& limits)
		{
			std::vector<std::byte> bytes;
			bytes.reserve(prefix.size() + pages.size());
			bytes.insert(bytes.end(), prefix.begin(), prefix.end());
			bytes.insert(bytes.end(), pages.begin(), pages.end());
			auto decoded = DecodeUInkStream(bytes, limits);
			if (decoded.summary.outcome == UInkReadOutcome::Complete &&
				decoded.document && decoded.document->canvases.size() == expected)
				return { true };

			UInkStoreWriteResult failure;
			failure.failureStage = "file.decode";
			failure.diagnostics = std::move(decoded.diagnostics);
			AddWriteDiagnostic(failure, UInkDiagnosticCode::SelfValidationFailed,
				failure.failureStage, ERROR_SUCCESS, decoded.failedObjectOffset.value_or(0));
			return failure;
		}

		UInkStoreWriteResult PublishEncodedFile(TempFile& temp, const std::wstring& absolutePath,
			std::span<const std::byte> prefix, std::span<const std::byte> page, std::wstring* writerPath = nullptr)
		{
			if (const DWORD error = temp.Create(absolutePath))
				return WriteFailure(UInkDiagnosticCode::IoError, "create.temp", error);
			if (const DWORD error = WriteExact(temp.file.Get(), prefix))
				return WriteFailure(UInkDiagnosticCode::WriteFailed, "create.header", error);
			if (const DWORD error = WriteExact(temp.file.Get(), page))
				return WriteFailure(UInkDiagnosticCode::WriteFailed, "create.page", error, prefix.size());
			if (const DWORD error = Flush(temp.file.Get()))
				return WriteFailure(UInkDiagnosticCode::FlushFailed, "create.flush", error);
			if (const DWORD error = temp.file.Close())
				return WriteFailure(UInkDiagnosticCode::IoError, "create.closeTemp", error);

			for (uint32_t suffix = 0; ; ++suffix)
			{
				// 先准备结果路径，确保发布成功后只需移动字符串。
				auto publishedPath = suffix == 0 ? absolutePath : WithSuffix(absolutePath, suffix);
				if (writerPath) *writerPath = publishedPath;
				const DWORD error = temp.Publish(publishedPath, 0);
				if (error == ERROR_SUCCESS)
				{
					UInkStoreWriteResult result{ true };
					result.published = true;
					result.publishedPath.swap(publishedPath);
					return result;
				}
				if (!NameExists(error) || suffix == kMaxPathSuffix)
					return WriteFailure(UInkDiagnosticCode::IoError, "create.publish", error);
			}
		}

		UInkPageRange MakeRange(const UInkCanvas& canvas, uint64_t offset,
			uint64_t length, uint64_t sequence)
		{
			UInkPageRange range{ offset, length, canvas.pageIndex, sequence };
			if (!canvas.content.empty())
			{
				std::visit([&](const auto& last)
				{
					range.nextContentId = uint64_t{ last.contentId } + 1;
					range.lastUndoId = last.undoId;
				}, canvas.content.back());
				range.lastIsClear = std::holds_alternative<UInkClear>(canvas.content.back());
			}
			return range;
		}

		std::optional<UInkGuid> KeyDevice(const UInkPageKey& key) noexcept
		{
			return key.deviceGuid ? std::optional<UInkGuid>{ UInkGuid(*key.deviceGuid) } : std::nullopt;
		}

		void SetLastPage(UInkPageDirectory& directory, const UInkPageKey& key,
			const UInkPageRange& range) noexcept
		{
			directory.lastPageGuid = UInkGuid(key.pageGuid);
			directory.lastDeviceGuid = KeyDevice(key);
			directory.nextContentId = range.nextContentId;
			directory.lastUndoId = range.lastUndoId;
			directory.lastIsClear = range.lastIsClear;
		}

		// 多屏 8：该画布是文件中最后一个 Canvas 且物理上位于文件末尾，才可原地续接（SAVE-7）。
		bool IsTailCanvas(const UInkPageDirectory& directory, const UInkPageKey& key,
			const UInkPageRange& range, uint64_t fileBytes) noexcept
		{
			return directory.lastPageGuid && *directory.lastPageGuid == UInkGuid(key.pageGuid) &&
				directory.lastDeviceGuid == KeyDevice(key) && range.offset + range.length == fileBytes;
		}

		// 多屏 8：分页文件只写一个 Workspace 的第 0 层；隐式 Device 时画布不带 deviceGuid，
		// 显式时须是 Header Extension 中登记的设备（单设备时即与首页相同，与原先锁定首页设备等价）。
		bool HasStoreIdentity(const UInkCanvas& canvas, const UInkStreamContext& context,
			const std::optional<UInkGuid>& workspaceGuid) noexcept
		{
			if (canvas.layerIndex != 0 || canvas.workspaceGuid != workspaceGuid) return false;
			if (context.usesImplicitDevice) return !canvas.deviceGuid;
			return canvas.deviceGuid && context.headerExtension &&
				std::any_of(context.headerExtension->devices.begin(), context.headerExtension->devices.end(),
					[&](const UInkDevice& device) { return device.guid == *canvas.deviceGuid; });
		}

		// Header.pageNum：同一页跨 Device 只计一次（键按 pageGuid 排序，相邻比较即可）。
		uint64_t CountPages(const std::map<UInkPageKey, UInkPageRange, UInkPageKeyLess>& pages) noexcept
		{
			uint64_t count = 0;
			const std::array<uint8_t, 16>* previous = nullptr;
			for (const auto& entry : pages)
			{
				if (!previous || *previous != entry.first.pageGuid) ++count;
				previous = &entry.first.pageGuid;
			}
			return count;
		}

		// 旧的按 pageGuid 入口：该页恰好一个画布时返回它，没有或有多个设备画布时返回 end。
		template <typename Pages>
		auto UniquePageCanvas(Pages& pages, const UInkGuid& pageGuid, bool& ambiguous)
		{
			const auto [first, last] = pages.equal_range(pageGuid.Bytes());
			ambiguous = first != last && std::next(first) != last;
			return first != last && !ambiguous ? first : pages.end();
		}

		bool PageOrder(uint32_t leftIndex, uint64_t leftSequence,
			uint32_t rightIndex, uint64_t rightSequence) noexcept
		{
			return std::tie(leftIndex, leftSequence) < std::tie(rightIndex, rightSequence);
		}

		void FailRead(UInkReadResult& result, UInkStoreReadFacts* facts, UInkReadStatus status, UInkDiagnosticCode code,
			const char* field, const UInkReadLimits& limits, DWORD error = ERROR_SUCCESS,
			uint64_t offset = 0) noexcept
		{
			if (facts)
			{
				facts->failureStage = field;
				facts->failureCode = code;
				facts->systemError = error;
			}
			result.status = status;
			result.document.reset();
			result.summary.outcome = UInkReadOutcome::Failed;
			auto& count = result.summary.diagnosticCounts[static_cast<size_t>(code)];
			if (count.count == 0) count = { code, 0, offset, 0 };
			++count.count;
			if (result.diagnostics.size() >= limits.maxDiagnostics) return;
			try
			{
				result.diagnostics.push_back(
					{ code, UInkDiagnosticSeverity::Fatal, offset, 0, field, error });
			}
			catch (...) {} // 诊断汇总在无法分配诊断列表时仍可用。
		}

		bool ReadRange(const std::wstring& path, const UInkPageRange* range, uint64_t maxBytes,
			const UInkReadLimits& limits, std::vector<std::byte>& bytes, UInkReadResult& result, UInkStoreReadFacts* facts)
		{
			using Clock = std::chrono::steady_clock;
			// 先构造计时器，让文件句柄在结束采样前析构，异常和早退也同样计时。
			struct ReadTimer
			{
				UInkStoreReadFacts* facts;
				Clock::time_point started;
				~ReadTimer() noexcept
				{
					if (facts) facts->ioMs = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
				}
			} timer{ facts, facts ? Clock::now() : Clock::time_point{} };
			const FileHandle file(CreateFileW(path.c_str(), GENERIC_READ,
				FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
			const uint64_t offset = range ? range->offset : 0;
			if (!file)
			{
				FailRead(result, facts, UInkReadStatus::IoError, UInkDiagnosticCode::IoError,
					"file.open", limits, GetLastError(), offset);
				return false;
			}
			uint64_t fileSize = 0;
			if (const DWORD error = FileSize(file.Get(), fileSize))
			{
				FailRead(result, facts, UInkReadStatus::IoError, UInkDiagnosticCode::IoError,
					"file.size", limits, error, offset);
				return false;
			}
			const uint64_t count = range ? range->length : fileSize;
			if (offset > fileSize || count > fileSize - offset)
			{
				FailRead(result, facts, UInkReadStatus::IoError, UInkDiagnosticCode::IoError,
					"page.range", limits, ERROR_HANDLE_EOF, offset);
				return false;
			}
			if (count > maxBytes)
			{
				FailRead(result, facts, UInkReadStatus::LimitExceeded, UInkDiagnosticCode::LimitExceeded,
					range ? "page.bytes" : "file.bytes", limits, ERROR_SUCCESS, offset);
				return false;
			}
			if (const DWORD error = Seek(file.Get(), offset))
			{
				FailRead(result, facts, UInkReadStatus::IoError, UInkDiagnosticCode::IoError,
					"file.seek", limits, error, offset);
				return false;
			}
			bytes.resize(static_cast<size_t>(count));
			if (const DWORD error = ReadExact(file.Get(), bytes, facts ? &facts->bytesRead : nullptr))
			{
				FailRead(result, facts, UInkReadStatus::IoError, UInkDiagnosticCode::IoError,
					"file.read", limits, error, offset);
				return false;
			}
			return true;
		}

		using GuidBytes = std::array<uint8_t, 16>;

		std::optional<GuidBytes> GuidKey(const std::optional<UInkGuid>& guid)
		{
			return guid ? std::optional<GuidBytes>{ guid->Bytes() } : std::nullopt;
		}

		void KeepLatestPages(std::vector<UInkCanvas>& canvases)
		{
			using CanvasKey = std::tuple<std::optional<GuidBytes>, std::optional<GuidBytes>,
				GuidBytes, uint32_t>;
			std::map<CanvasKey, size_t> last;
			std::vector<size_t> order;
			for (size_t index = 0; index < canvases.size(); ++index)
			{
				const auto& canvas = canvases[index];
				// 缺少有效唯一键的临时画布不能用默认值互相覆盖。
				if (canvas.pageGuid.IsZero() || canvas.temporaryLayer ||
					(canvas.temporaryWorkspace && !canvas.workspaceGuid) ||
					(canvas.temporaryDevice && !canvas.deviceGuid))
				{
					order.push_back(index);
					continue;
				}
				last.insert_or_assign(CanvasKey{ GuidKey(canvas.workspaceGuid), GuidKey(canvas.deviceGuid),
					canvas.pageGuid.Bytes(), canvas.layerIndex }, index);
			}

			order.reserve(order.size() + last.size());
			for (const auto& entry : last) order.push_back(entry.second);
			std::sort(order.begin(), order.end(), [&](size_t left, size_t right)
			{
				return PageOrder(canvases[left].pageIndex, left, canvases[right].pageIndex, right);
			});

			std::vector<UInkCanvas> unique;
			unique.reserve(order.size());
			for (const size_t index : order) unique.push_back(std::move(canvases[index]));
			canvases.swap(unique);
		}

		// 多屏 8：进行中的整文件重写。临时文件与新目录在提交前与原文件完全分开。
		struct RewriteState
		{
			TempFile temp;
			UInkHeader header;
			UInkPageDirectory directory;
			std::optional<UInkGuid> workspaceGuid;
			uint64_t headerLength = 0;
			uint64_t extensionLength = 0;
			uint64_t fileBytes = 0;
			uint64_t nextSequence = 0;
			bool requiresSlideBinding = false;
		};
	}

	struct UInkPagedFileWriter::Impl
	{
		std::wstring path;
		FileHandle file;
		UInkHeader header;
		UInkPageDirectory directory;
		std::optional<UInkGuid> workspaceGuid;
		uint64_t headerLength = 0;
		uint64_t extensionLength = 0;
		uint64_t fileBytes = 0;
		uint64_t nextSequence = 0;
		bool requiresSlideBinding = false;
		bool tailUnconfirmed = false;
		std::unique_ptr<RewriteState> rewrite;
		// 整理与重写时删不掉的临时文件：写入器保留所有权，之后的整理、重写、放弃重写与关闭时再删。
		std::vector<std::wstring> leftoverTemps;
	};

	namespace
	{
		UInkStoreWriteResult RewritingFailure() noexcept
		{
			// 重写进行中原文件不再接受写入，否则提交时这些写入会随旧文件一起丢失。
			return WriteFailure(UInkDiagnosticCode::IoError, "writer.rewriting", ERROR_BUSY);
		}
	}

	UInkPagedFileWriter::UInkPagedFileWriter() : impl_(std::make_unique<Impl>()) {}
	UInkPagedFileWriter::~UInkPagedFileWriter() noexcept { Close(); }

	UInkStoreWriteResult PublishUInkSnapshotFile(const std::wstring& basePath, const UInkHeader& header,
		const std::optional<UInkHeaderExtension>& headerExtension, const UInkCanvas& canvas,
		const UInkReadLimits& limits) noexcept
	{
		TempFile temp;
		try
		{
			std::wstring absolutePath;
			auto result = ResolvePublishPath(basePath, absolutePath);
			if (!result.success) return result;

			InitialFile initial;
			result = PrepareInitialFile(header, headerExtension, canvas, initial, &limits);
			if (!result.success) return result;
			result = ValidateSnapshotFile(initial, limits);
			if (!result.success) return result;
			return WithTempCleanup(temp, PublishEncodedFile(temp, absolutePath, initial.prefix.bytes, initial.page.bytes));
		}
		catch (const std::bad_alloc&)
		{
			return WithTempCleanup(temp,
				WriteFailure(UInkDiagnosticCode::LimitExceeded, "allocation", ERROR_NOT_ENOUGH_MEMORY));
		}
		catch (...)
		{
			return WithTempCleanup(temp, WriteFailure(UInkDiagnosticCode::WriteFailed, "create.snapshot"));
		}
	}

	UInkStoreWriteResult PublishUInkSnapshotFile(const std::wstring& basePath, const UInkHeader& header,
		const std::optional<UInkHeaderExtension>& headerExtension, std::span<const UInkCanvas> canvases,
		const UInkReadLimits& limits) noexcept
	{
		// 显式设备时每个登记设备恰好一个画布（单画布也一样），缺画布的文件读回时会静默丢掉该设备的墨迹。
		if (headerExtension && !headerExtension->devices.empty() && headerExtension->devices.size() != canvases.size())
			return WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "canvas.identity");
		if (canvases.size() == 1) return PublishUInkSnapshotFile(basePath, header, headerExtension, canvases.front(), limits);
		TempFile temp;
		try
		{
			// 每个登记的设备恰好一个画布，缺画布的文件读回时会静默丢掉该设备的墨迹。
			if (canvases.empty() || !headerExtension || headerExtension->devices.size() != canvases.size())
				return WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "canvas.identity");
			std::wstring absolutePath;
			auto result = ResolvePublishPath(basePath, absolutePath);
			if (!result.success) return result;

			InitialFile initial;
			result = PrepareInitialFile(header, headerExtension, canvases.front(), initial, &limits);
			if (!result.success) return result;
			const auto& first = canvases.front();
			std::vector<std::byte> pages(initial.page.bytes.begin(), initial.page.bytes.end());
			const uint64_t fileLimit = (std::min)(limits.maxFileBytes, UInkReadLimits{}.maxFileBytes);
			for (size_t index = 1; index < canvases.size(); ++index)
			{
				// 其余画布与首个画布同页（同 pageGuid、pageIndex、Workspace、第 0 层），设备各不相同且均已登记。
				const auto& canvas = canvases[index];
				bool duplicate = false;
				for (size_t other = 0; other < index; ++other)
					duplicate = duplicate || canvases[other].deviceGuid == canvas.deviceGuid;
				if (duplicate || !canvas.deviceGuid || canvas.layerIndex != 0 || canvas.pageGuid != first.pageGuid ||
					canvas.pageIndex != first.pageIndex || canvas.workspaceGuid != first.workspaceGuid ||
					std::none_of(headerExtension->devices.begin(), headerExtension->devices.end(),
						[&](const UInkDevice& device) { return device.guid == *canvas.deviceGuid; }))
					return WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "canvas.identity");
				const uint64_t used = initial.prefix.bytes.size() + pages.size();
				if (used >= fileLimit) return WriteFailure(UInkDiagnosticCode::LimitExceeded, "file.bytes");
				UInkReadLimits pageLimits = limits;
				pageLimits.maxFileBytes = (std::min)(kUInkStoreMaxPageBytes, fileLimit - used);
				auto page = EncodeUInkPage(canvas, initial.context.usesImplicitWorkspace,
					initial.context.usesImplicitDevice, pageLimits);
				if (page.status != UInkEncodeStatus::Success) return EncodeFailure(page, "create.encode_page");
				if (page.bytes.size() > pageLimits.maxFileBytes)
					return WriteFailure(UInkDiagnosticCode::LimitExceeded, "page.bytes");
				pages.insert(pages.end(), page.bytes.begin(), page.bytes.end());
			}
			result = ValidateSnapshotPages(initial.prefix.bytes, pages, canvases.size(), limits);
			if (!result.success) return result;
			return WithTempCleanup(temp, PublishEncodedFile(temp, absolutePath, initial.prefix.bytes, pages));
		}
		catch (const std::bad_alloc&)
		{
			return WithTempCleanup(temp,
				WriteFailure(UInkDiagnosticCode::LimitExceeded, "allocation", ERROR_NOT_ENOUGH_MEMORY));
		}
		catch (...)
		{
			return WithTempCleanup(temp, WriteFailure(UInkDiagnosticCode::WriteFailed, "create.snapshot"));
		}
	}

	std::unique_ptr<UInkPagedFileWriter> UInkPagedFileWriter::Create(const std::wstring& basePath,
		const UInkHeader& header, const std::optional<UInkHeaderExtension>& headerExtension,
		const UInkCanvas& firstPage, UInkStoreWriteResult& result) noexcept
	{
		return Create(basePath, header, headerExtension, std::span<const UInkCanvas>(&firstPage, 1), result);
	}

	std::unique_ptr<UInkPagedFileWriter> UInkPagedFileWriter::Create(const std::wstring& basePath,
		const UInkHeader& header, const std::optional<UInkHeaderExtension>& headerExtension,
		std::span<const UInkCanvas> firstPage, UInkStoreWriteResult& result) noexcept
	{
		TempFile temp;
		try
		{
			if (firstPage.empty())
			{
				result = WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "canvas.identity");
				return {};
			}
			std::wstring absolutePath;
			result = ResolvePublishPath(basePath, absolutePath);
			if (!result.success) return {};

			auto writer = std::unique_ptr<UInkPagedFileWriter>(new UInkPagedFileWriter());
			auto& state = *writer->impl_;
			const UInkCanvas& first = firstPage.front();
			InitialFile initial;
			result = PrepareInitialFile(header, headerExtension, first, initial, nullptr, &state.headerLength);
			if (!result.success) return {};

			state.header = std::move(initial.header);
			state.directory.context = std::move(initial.context);
			state.requiresSlideBinding = initial.requiresSlideBinding;
			state.extensionLength = initial.prefix.bytes.size() - state.headerLength;

			state.workspaceGuid = first.workspaceGuid;
			auto range = MakeRange(first, initial.prefix.bytes.size(), initial.page.bytes.size(), 0);
			const UInkPageKey firstKey(first.pageGuid, first.deviceGuid);
			state.directory.pages.emplace(firstKey, range);
			SetLastPage(state.directory, firstKey, range);
			state.fileBytes = range.offset + range.length;

			// 多屏 8：首页的其余设备画布紧接其后、同一次发布；与首个画布同页，设备各不相同且已登记，各自按页模式自检。
			std::vector<std::byte> combined;
			for (size_t index = 1; index < firstPage.size(); ++index)
			{
				const auto& canvas = firstPage[index];
				const UInkPageKey key(canvas.pageGuid, canvas.deviceGuid);
				if (canvas.pageGuid != first.pageGuid || canvas.pageIndex != first.pageIndex ||
					!HasStoreIdentity(canvas, state.directory.context, state.workspaceGuid) ||
					state.directory.pages.contains(key))
				{
					result = WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "canvas.identity");
					return {};
				}
				if (state.requiresSlideBinding && !HasValidUInkPresentationBinding(canvas))
				{
					result = WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "canvas.slideId");
					return {};
				}
				auto page = EncodeStorePage(canvas, state.directory.context);
				if (page.status != UInkEncodeStatus::Success)
				{
					result = EncodeFailure(page, "create.encode_page");
					return {};
				}
				if (page.bytes.size() > kUInkStoreMaxPageBytes)
				{
					result = WriteFailure(UInkDiagnosticCode::LimitExceeded, "page.bytes");
					return {};
				}
				result = ValidateStorePage(page.bytes, state.directory.context, state.fileBytes);
				if (!result.success) return {};
				if (combined.empty()) combined.assign(initial.page.bytes.begin(), initial.page.bytes.end());
				combined.insert(combined.end(), page.bytes.begin(), page.bytes.end());
				range = MakeRange(canvas, state.fileBytes, page.bytes.size(), index);
				state.directory.pages.emplace(key, range);
				SetLastPage(state.directory, key, range);
				state.fileBytes += range.length;
			}
			state.nextSequence = firstPage.size();
			const std::span<const std::byte> pageBytes = combined.empty() ?
				std::span<const std::byte>(initial.page.bytes) : std::span<const std::byte>(combined);

			result = WithTempCleanup(temp,
				PublishEncodedFile(temp, absolutePath, initial.prefix.bytes, pageBytes, &state.path));
			if (!result.success) return {};

			// 分页写入器仍需重开追加句柄。重开失败也须报告已经提交的路径。
			if (const DWORD openError = state.file.OpenWriter(result.publishedPath))
			{
				auto failure = WriteFailure(UInkDiagnosticCode::IoError, "create.reopen", openError);
				failure.published = true;
				failure.publishedPath.swap(result.publishedPath);
				result = std::move(failure);
				return {};
			}
			return writer;
		}
		catch (const std::bad_alloc&)
		{
			result = WithTempCleanup(temp,
				WriteFailure(UInkDiagnosticCode::LimitExceeded, "allocation", ERROR_NOT_ENOUGH_MEMORY));
			return {};
		}
		catch (...)
		{
			result = WithTempCleanup(temp, WriteFailure(UInkDiagnosticCode::WriteFailed, "create"));
			return {};
		}
	}

	UInkStoreWriteResult UInkPagedFileWriter::AppendPage(const UInkCanvas& canvas) noexcept
	{
		return AppendPage(std::span<const UInkCanvas>(&canvas, 1));
	}

	UInkStoreWriteResult UInkPagedFileWriter::AppendPage(std::span<const UInkCanvas> canvases) noexcept
	{
		auto& state = *impl_;
		if (IsSealed()) return WriteFailure(UInkDiagnosticCode::IoError, "writer.sealed", ERROR_INVALID_HANDLE);
		if (state.rewrite) return RewritingFailure();
		try
		{
			if (canvases.empty()) return WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "canvas.identity");
			struct StagedPage
			{
				UInkPageKey key;
				UInkPageRange range;
				std::vector<std::byte> bytes;
			};
			// 多屏 8：先逐个编码、自检全部画布，任何一个不合格都不写盘；之后在一次写入—Flush 中依次落盘。
			std::vector<StagedPage> staged;
			staged.reserve(canvases.size());
			uint64_t offset = state.fileBytes;
			uint64_t sequence = state.nextSequence;
			for (const UInkCanvas& canvas : canvases)
			{
				const UInkPageKey key(canvas.pageGuid, canvas.deviceGuid);
				if (!HasStoreIdentity(canvas, state.directory.context, state.workspaceGuid) ||
					std::any_of(staged.begin(), staged.end(), [&](const StagedPage& item) { return item.key == key; }))
					return WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "canvas.identity");
				if (state.requiresSlideBinding && !HasValidUInkPresentationBinding(canvas))
					return WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "canvas.slideId");

				auto page = EncodeStorePage(canvas, state.directory.context);
				if (page.status != UInkEncodeStatus::Success) return EncodeFailure(page, "append.encode_page");
				if (page.bytes.size() > kUInkStoreMaxPageBytes)
					return WriteFailure(UInkDiagnosticCode::LimitExceeded, "page.bytes");

				if (auto validation = ValidateStorePage(page.bytes, state.directory.context, offset);
					!validation.success) return validation;

				const auto range = MakeRange(canvas, offset, page.bytes.size(), sequence++);
				offset += range.length;
				staged.push_back({ key, range, std::move(page.bytes) });
			}

			auto& pages = state.directory.pages;
			// 同一页的画布写入后须共用 pageIndex：批内同页画布之间、以及与文件中不被本批替代的同页画布一致。
			for (const StagedPage& item : staged)
			{
				const auto conflicts = [&](const UInkPageKey& key, uint32_t pageIndex)
				{
					return key.pageGuid == item.key.pageGuid && pageIndex != item.range.pageIndex;
				};
				const bool batchConflict = std::any_of(staged.begin(), staged.end(),
					[&](const StagedPage& other) { return conflicts(other.key, other.range.pageIndex); });
				bool fileConflict = false;
				for (auto [entry, end] = pages.equal_range(item.key.pageGuid); entry != end && !fileConflict; ++entry)
					fileConflict = conflicts(entry->first, entry->second.pageIndex) &&
						std::none_of(staged.begin(), staged.end(), [&](const StagedPage& other) { return other.key == entry->first; });
				if (batchConflict || fileConflict)
					return WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "canvas.pageIndex");
			}
			// 先分配新目录项，写入后仅转移节点，避免落盘成功却无法登记。
			decltype(state.directory.pages) fresh;
			for (const StagedPage& item : staged)
				if (!pages.contains(item.key)) fresh.emplace(item.key, item.range);

			const uint64_t start = state.fileBytes;
			const HANDLE file = state.file.Get();
			if (const DWORD error = Seek(file, start))
				return WriteFailure(UInkDiagnosticCode::IoError, "append.seek", error, start);
			DWORD error = ERROR_SUCCESS;
			for (const StagedPage& item : staged)
				if ((error = WriteExact(file, item.bytes)) != ERROR_SUCCESS) break;
			auto code = UInkDiagnosticCode::WriteFailed;
			if (error == ERROR_SUCCESS)
			{
				code = UInkDiagnosticCode::FlushFailed;
				error = Flush(file);
			}
			if (error != ERROR_SUCCESS)
			{
				auto failure = WriteFailure(code, "append.page", error, start);
				if (code == UInkDiagnosticCode::FlushFailed) failure.failureStage = "append.flush";
				// 截断后立即刷盘，确认回退的末尾已持久化。多个画布一起回截，不留下其中一部分。
				const DWORD truncateError = Truncate(file, start);
				const DWORD flushError = truncateError == ERROR_SUCCESS ? Flush(file) : ERROR_SUCCESS;
				if (truncateError != ERROR_SUCCESS || flushError != ERROR_SUCCESS)
				{
					state.tailUnconfirmed = true;
					// 单独保留回滚错误，日志不依赖明细分配，也不覆盖主写入错误。
					failure.rollbackStage = truncateError ? "append.truncate" : "append.rollbackFlush";
					failure.rollbackSystemError = truncateError ? truncateError : flushError;
					AddWriteDiagnostic(failure, UInkDiagnosticCode::RollbackFailed,
						failure.rollbackStage, failure.rollbackSystemError, start);
					// 实测失败时 FileSize 保留原来的已确认长度。
					if (const DWORD sizeError = FileSize(file, state.fileBytes))
						AddWriteDiagnostic(failure, UInkDiagnosticCode::IoError,
							"append.sizeAfterRollback", sizeError, start);
					Close();
				}
				return failure;
			}

			for (const StagedPage& item : staged)
			{
				if (const auto previous = pages.find(item.key); previous != pages.end())
				{
					state.directory.supersededBytes += previous->second.length;
					previous->second = item.range;
				}
				else pages.insert(fresh.extract(item.key));
			}
			SetLastPage(state.directory, staged.back().key, staged.back().range);
			state.fileBytes = offset;
			state.nextSequence = sequence;
			return { true };
		}
		catch (const std::bad_alloc&)
		{
			return WriteFailure(UInkDiagnosticCode::LimitExceeded, "allocation", ERROR_NOT_ENOUGH_MEMORY);
		}
		catch (...)
		{
			return WriteFailure(UInkDiagnosticCode::WriteFailed, "append");
		}
	}

	namespace
	{
		// 在文件末尾写入并 Flush；失败时截断回写入前末尾，截断失败则标记尾部未确认（与 AppendPage 同一协议）。
		UInkStoreWriteResult WriteTailWithRollback(HANDLE file, uint64_t offset, std::span<const std::byte> bytes,
			const char* writeStage, const char* flushStage, uint64_t& fileBytes, bool& tailUnconfirmed) noexcept
		{
			if (const DWORD error = Seek(file, offset))
				return WriteFailure(UInkDiagnosticCode::IoError, "tail.seek", error, offset);
			DWORD error = WriteExact(file, bytes);
			auto code = UInkDiagnosticCode::WriteFailed;
			if (error == ERROR_SUCCESS)
			{
				code = UInkDiagnosticCode::FlushFailed;
				error = Flush(file);
			}
			if (error == ERROR_SUCCESS) return { true };
			auto failure = WriteFailure(code, writeStage, error, offset);
			if (code == UInkDiagnosticCode::FlushFailed) failure.failureStage = flushStage;
			const DWORD truncateError = Truncate(file, offset);
			const DWORD flushError = truncateError == ERROR_SUCCESS ? Flush(file) : ERROR_SUCCESS;
			if (truncateError != ERROR_SUCCESS || flushError != ERROR_SUCCESS)
			{
				tailUnconfirmed = true;
				failure.rollbackStage = truncateError ? "tail.truncate" : "tail.rollbackFlush";
				failure.rollbackSystemError = truncateError ? truncateError : flushError;
				AddWriteDiagnostic(failure, UInkDiagnosticCode::RollbackFailed,
					failure.rollbackStage, failure.rollbackSystemError, offset);
				if (const DWORD sizeError = FileSize(file, fileBytes))
					AddWriteDiagnostic(failure, UInkDiagnosticCode::IoError,
						"tail.sizeAfterRollback", sizeError, offset);
			}
			return failure;
		}

		// 续接块编码（编号接在 range 之后）与写前自检：用同页身份的空 Canvas 加新块在内存中解码一次
		// （解码器会重排续接编号，只记 Warning），保证写得进去就读得回来。offset 只用于诊断位置。
		UInkStoreWriteResult EncodeContinuation(const UInkCanvas& pageIdentity, std::span<const UInkContent> blocks,
			const UInkPageRange& range, const UInkStreamContext& context, uint64_t offset, UInkEncodeResult& encoded)
		{
			UInkReadLimits limits;
			limits.maxFileBytes = kUInkStoreMaxPageBytes;
			encoded = EncodeUInkContentBlocks(blocks, range.nextContentId, range.lastUndoId,
				range.lastIsClear, limits);
			if (encoded.status != UInkEncodeStatus::Success) return EncodeFailure(encoded, "content.encode");
			if (encoded.bytes.size() > kUInkStoreMaxPageBytes - (std::min)(range.length, kUInkStoreMaxPageBytes))
				return WriteFailure(UInkDiagnosticCode::LimitExceeded, "page.bytes");

			auto probe = EncodeStorePage(pageIdentity, context);
			if (probe.status != UInkEncodeStatus::Success) return EncodeFailure(probe, "content.encode_probe");
			probe.bytes.insert(probe.bytes.end(), encoded.bytes.begin(), encoded.bytes.end());
			uint64_t canvasCount = 0;
			auto decoded = DecodeUInkStream(probe.bytes, UInkReadLimits{}, context, offset, canvasCount);
			if (decoded.status != UInkReadStatus::Complete || !decoded.document || canvasCount != 1 ||
				decoded.document->canvases.size() != 1 ||
				decoded.document->canvases.front().content.size() != blocks.size() ||
				decoded.provenance.containsInvalidCompleteBlocks)
			{
				UInkStoreWriteResult failure;
				failure.failureStage = "content.decode";
				failure.diagnostics = std::move(decoded.diagnostics);
				AddWriteDiagnostic(failure, UInkDiagnosticCode::SelfValidationFailed,
					failure.failureStage, ERROR_SUCCESS, offset);
				return failure;
			}
			return { true };
		}

		// 读写共用一个句柄，但每次读、写前都显式定位，互不依赖文件位置（不能复用 CopyRange）。
		DWORD CopyWithinFile(HANDLE file, uint64_t source, uint64_t length, uint64_t target,
			const char*& stage) noexcept
		{
			std::array<std::byte, 64 * 1024> buffer;
			uint64_t copied = 0;
			while (copied < length)
			{
				const auto size = static_cast<size_t>((std::min)(length - copied, uint64_t{ buffer.size() }));
				const auto chunk = std::span(buffer).first(size);
				DWORD error = ERROR_SUCCESS;
				if ((error = Seek(file, source + copied)) != ERROR_SUCCESS) { stage = "relocate.seekSource"; return error; }
				if ((error = ReadExact(file, chunk)) != ERROR_SUCCESS) { stage = "relocate.read"; return error; }
				if ((error = Seek(file, target + copied)) != ERROR_SUCCESS) { stage = "relocate.seekTarget"; return error; }
				if ((error = WriteExact(file, chunk)) != ERROR_SUCCESS) { stage = "relocate.write"; return error; }
				copied += size;
			}
			return ERROR_SUCCESS;
		}

		// 多屏 8：多段写入失败后截回写入前末尾并 Flush；截断失败标记尾部未确认（协议同 WriteTailWithRollback）。
		void RollbackTail(HANDLE file, uint64_t start, UInkStoreWriteResult& failure,
			uint64_t& fileBytes, bool& tailUnconfirmed) noexcept
		{
			const DWORD truncateError = Truncate(file, start);
			const DWORD flushError = truncateError == ERROR_SUCCESS ? Flush(file) : ERROR_SUCCESS;
			if (truncateError == ERROR_SUCCESS && flushError == ERROR_SUCCESS) return;
			tailUnconfirmed = true;
			failure.rollbackStage = truncateError ? "tail.truncate" : "tail.rollbackFlush";
			failure.rollbackSystemError = truncateError ? truncateError : flushError;
			AddWriteDiagnostic(failure, UInkDiagnosticCode::RollbackFailed,
				failure.rollbackStage, failure.rollbackSystemError, start);
			if (const DWORD sizeError = FileSize(file, fileBytes))
				AddWriteDiagnostic(failure, UInkDiagnosticCode::IoError, "tail.sizeAfterRollback", sizeError, start);
		}
	}

	UInkStoreWriteResult UInkPagedFileWriter::AppendContent(const UInkCanvas& pageIdentity,
		std::span<const UInkContent> blocks) noexcept
	{
		auto& state = *impl_;
		if (IsSealed()) return WriteFailure(UInkDiagnosticCode::IoError, "writer.sealed", ERROR_INVALID_HANDLE);
		if (state.rewrite) return RewritingFailure();
		try
		{
			if (!pageIdentity.content.empty() || blocks.empty())
				return WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "content.request");
			if (!HasStoreIdentity(pageIdentity, state.directory.context, state.workspaceGuid))
				return WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "canvas.identity");
			if (state.requiresSlideBinding && !HasValidUInkPresentationBinding(pageIdentity))
				return WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "canvas.slideId");
			// SAVE-7：只能续接文件中最后一个 Canvas；它在物理上也必须位于文件末尾。多屏 8 起按 (pageGuid, deviceGuid) 定位。
			const UInkPageKey key(pageIdentity.pageGuid, pageIdentity.deviceGuid);
			const auto page = state.directory.pages.find(key);
			if (page == state.directory.pages.end() ||
				!IsTailCanvas(state.directory, key, page->second, state.fileBytes) ||
				page->second.pageIndex != pageIdentity.pageIndex)
				return WriteFailure(UInkDiagnosticCode::InvalidObjectOrder, "content.notLastCanvas");
			UInkPageRange& range = page->second;

			UInkEncodeResult encoded;
			if (auto checked = EncodeContinuation(pageIdentity, blocks, range, state.directory.context,
				state.fileBytes, encoded); !checked.success) return checked;

			const uint64_t offset = state.fileBytes;
			auto written = WriteTailWithRollback(state.file.Get(), offset, encoded.bytes,
				"content.write", "content.flush", state.fileBytes, state.tailUnconfirmed);
			if (!written.success)
			{
				if (state.tailUnconfirmed) Close();
				return written;
			}

			range.length += encoded.bytes.size();
			range.nextContentId += blocks.size();
			std::visit([&](const auto& last) { range.lastUndoId = last.undoId; }, blocks.back());
			range.lastIsClear = std::holds_alternative<UInkClear>(blocks.back());
			SetLastPage(state.directory, key, range);
			state.fileBytes += encoded.bytes.size();
			return { true };
		}
		catch (const std::bad_alloc&)
		{
			return WriteFailure(UInkDiagnosticCode::LimitExceeded, "allocation", ERROR_NOT_ENOUGH_MEMORY);
		}
		catch (...)
		{
			return WriteFailure(UInkDiagnosticCode::WriteFailed, "content");
		}
	}

	UInkStoreWriteResult UInkPagedFileWriter::AppendContent(std::span<const UInkContentAppend> parts) noexcept
	{
		auto& state = *impl_;
		if (IsSealed()) return WriteFailure(UInkDiagnosticCode::IoError, "writer.sealed", ERROR_INVALID_HANDLE);
		if (state.rewrite) return RewritingFailure();
		try
		{
			if (parts.empty()) return WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "content.request");
			auto& pages = state.directory.pages;
			struct StagedPart
			{
				const UInkContentAppend* part = nullptr;
				decltype(UInkPageDirectory::pages)::iterator page;
				bool relocate = false;
				uint64_t copyOffset = 0;
				uint64_t blockOffset = 0;
				UInkEncodeResult encoded;
			};
			std::vector<StagedPart> staged;
			staged.reserve(parts.size());
			for (const UInkContentAppend& part : parts)
			{
				if (!part.pageIdentity || !part.pageIdentity->content.empty() || part.blocks.empty())
					return WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "content.request");
				const UInkCanvas& identity = *part.pageIdentity;
				if (!HasStoreIdentity(identity, state.directory.context, state.workspaceGuid))
					return WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "canvas.identity");
				if (state.requiresSlideBinding && !HasValidUInkPresentationBinding(identity))
					return WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "canvas.slideId");
				// 各段画布须已在文件中（新设备画布由 L4 改用整页写入）。
				const UInkPageKey key(identity.pageGuid, identity.deviceGuid);
				const auto page = pages.find(key);
				if (page == pages.end() || page->second.pageIndex != identity.pageIndex)
					return WriteFailure(UInkDiagnosticCode::InvalidObjectOrder, "content.unknownCanvas");
				if (std::any_of(staged.begin(), staged.end(), [&](const StagedPart& item) { return item.page == page; }))
					return WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "canvas.identity");
				StagedPart item;
				item.part = &part;
				item.page = page;
				// 位于文件末尾的画布原地续接，必须最先写；其余画布随后搬到末尾再续接。
				if (IsTailCanvas(state.directory, key, page->second, state.fileBytes))
					staged.insert(staged.begin(), std::move(item));
				else staged.push_back(std::move(item));
			}

			uint64_t offset = state.fileBytes;
			for (StagedPart& item : staged)
			{
				const UInkPageRange& range = item.page->second;
				item.relocate = !IsTailCanvas(state.directory, item.page->first, range, state.fileBytes);
				if (item.relocate)
				{
					if (range.length == 0 || range.length > kUInkStoreMaxPageBytes ||
						range.offset > state.fileBytes || range.length > state.fileBytes - range.offset)
						return WriteFailure(UInkDiagnosticCode::LimitExceeded, "relocate.range");
					item.copyOffset = offset;
					offset += range.length;
				}
				item.blockOffset = offset;
				if (auto checked = EncodeContinuation(*item.part->pageIdentity, item.part->blocks, range,
					state.directory.context, offset, item.encoded); !checked.success) return checked;
				offset += item.encoded.bytes.size();
			}

			// 全部段在一次写入—Flush 中落盘：[末尾画布的新块] [画布副本 + 新块]…；任一失败整体截回起点。
			const uint64_t start = state.fileBytes;
			const HANDLE file = state.file.Get();
			DWORD error = ERROR_SUCCESS;
			const char* stage = nullptr;
			auto code = UInkDiagnosticCode::WriteFailed;
			for (const StagedPart& item : staged)
			{
				if (item.relocate && (error = CopyWithinFile(file, item.page->second.offset, item.page->second.length,
					item.copyOffset, stage)) != ERROR_SUCCESS) break;
				if ((error = Seek(file, item.blockOffset)) != ERROR_SUCCESS) { stage = "content.seek"; break; }
				if ((error = WriteExact(file, item.encoded.bytes)) != ERROR_SUCCESS) { stage = "content.write"; break; }
			}
			if (error == ERROR_SUCCESS && (error = Flush(file)) != ERROR_SUCCESS)
			{
				stage = "content.flush";
				code = UInkDiagnosticCode::FlushFailed;
			}
			if (error != ERROR_SUCCESS)
			{
				auto failure = WriteFailure(code, stage, error, start);
				RollbackTail(file, start, failure, state.fileBytes, state.tailUnconfirmed);
				if (state.tailUnconfirmed) Close();
				return failure;
			}

			// 落盘后才更新目录：搬过的画布旧页段计入被替代字节；最后写的画布成为最后 Canvas。
			for (StagedPart& item : staged)
			{
				UInkPageRange& range = item.page->second;
				if (item.relocate)
				{
					state.directory.supersededBytes += range.length;
					range.offset = item.copyOffset;
					range.writeSequence = state.nextSequence++;
				}
				const auto blocks = item.part->blocks;
				range.length += item.encoded.bytes.size();
				range.nextContentId += blocks.size();
				std::visit([&](const auto& last) { range.lastUndoId = last.undoId; }, blocks.back());
				range.lastIsClear = std::holds_alternative<UInkClear>(blocks.back());
			}
			SetLastPage(state.directory, staged.back().page->first, staged.back().page->second);
			state.fileBytes = offset;
			return { true };
		}
		catch (const std::bad_alloc&)
		{
			return WriteFailure(UInkDiagnosticCode::LimitExceeded, "allocation", ERROR_NOT_ENOUGH_MEMORY);
		}
		catch (...)
		{
			return WriteFailure(UInkDiagnosticCode::WriteFailed, "content");
		}
	}

	UInkStoreWriteResult UInkPagedFileWriter::RelocatePage(const UInkGuid& pageGuid) noexcept
	{
		auto& state = *impl_;
		if (IsSealed()) return WriteFailure(UInkDiagnosticCode::IoError, "writer.sealed", ERROR_INVALID_HANDLE);
		if (state.rewrite) return RewritingFailure();
		try
		{
			bool ambiguous = false;
			const auto page = UniquePageCanvas(state.directory.pages, pageGuid, ambiguous);
			if (ambiguous) return WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "relocate.ambiguousDevice");
			if (page == state.directory.pages.end())
				return WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "relocate.unknownPage");
			const UInkPageKey key = page->first;
			return RelocatePage(key);
		}
		catch (const std::bad_alloc&)
		{
			return WriteFailure(UInkDiagnosticCode::LimitExceeded, "allocation", ERROR_NOT_ENOUGH_MEMORY);
		}
		catch (...)
		{
			return WriteFailure(UInkDiagnosticCode::WriteFailed, "relocate");
		}
	}

	UInkStoreWriteResult UInkPagedFileWriter::RelocatePage(const UInkPageKey& key) noexcept
	{
		auto& state = *impl_;
		if (IsSealed()) return WriteFailure(UInkDiagnosticCode::IoError, "writer.sealed", ERROR_INVALID_HANDLE);
		if (state.rewrite) return RewritingFailure();
		try
		{
			const auto page = state.directory.pages.find(key);
			if (page == state.directory.pages.end())
				return WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "relocate.unknownPage");
			UInkPageRange& range = page->second;
			if (IsTailCanvas(state.directory, key, range, state.fileBytes)) return { true };
			if (range.length == 0 || range.length > kUInkStoreMaxPageBytes ||
				range.offset > state.fileBytes || range.length > state.fileBytes - range.offset)
				return WriteFailure(UInkDiagnosticCode::LimitExceeded, "relocate.range");

			const HANDLE file = state.file.Get();
			const uint64_t target = state.fileBytes;
			const char* stage = nullptr;
			DWORD error = CopyWithinFile(file, range.offset, range.length, target, stage);
			if (error == ERROR_SUCCESS && (error = Flush(file)) != ERROR_SUCCESS) stage = "relocate.flush";
			if (error != ERROR_SUCCESS)
			{
				auto failure = WriteFailure(UInkDiagnosticCode::WriteFailed, stage, error, target);
				const DWORD truncateError = Truncate(file, target);
				const DWORD flushError = truncateError == ERROR_SUCCESS ? Flush(file) : ERROR_SUCCESS;
				if (truncateError != ERROR_SUCCESS || flushError != ERROR_SUCCESS)
				{
					state.tailUnconfirmed = true;
					failure.rollbackStage = truncateError ? "relocate.truncate" : "relocate.rollbackFlush";
					failure.rollbackSystemError = truncateError ? truncateError : flushError;
					AddWriteDiagnostic(failure, UInkDiagnosticCode::RollbackFailed,
						failure.rollbackStage, failure.rollbackSystemError, target);
					Close();
				}
				return failure;
			}

			state.directory.supersededBytes += range.length;
			range.offset = target;
			range.writeSequence = state.nextSequence++;
			SetLastPage(state.directory, key, range);
			state.fileBytes = target + range.length;
			return { true };
		}
		catch (const std::bad_alloc&)
		{
			return WriteFailure(UInkDiagnosticCode::LimitExceeded, "allocation", ERROR_NOT_ENOUGH_MEMORY);
		}
		catch (...)
		{
			return WriteFailure(UInkDiagnosticCode::WriteFailed, "relocate");
		}
	}

	UInkStoreCompactResult UInkPagedFileWriter::Compact() noexcept
	{
		auto& state = *impl_;
		if (IsSealed()) return { WriteFailure(UInkDiagnosticCode::IoError, "writer.sealed", ERROR_INVALID_HANDLE) };
		if (state.rewrite) return { RewritingFailure() };
		RetryLeftoverTemps(state.leftoverTemps, nullptr);
		TempFile temp;
		try
		{
			// 多屏 8：pageNum 是不同 pageGuid 的个数，同一页跨 Device 只计一次；单设备时即目录项数。
			const uint64_t pageCount = CountPages(state.directory.pages);
			if (pageCount > (std::numeric_limits<uint32_t>::max)())
				return { WriteFailure(UInkDiagnosticCode::LimitExceeded, "header.pageNum") };
			UInkHeader header = state.header;
			header.pageNum = static_cast<uint32_t>(pageCount);
			const auto unixSeconds = std::chrono::duration_cast<std::chrono::seconds>(
				std::chrono::system_clock::now().time_since_epoch()).count();
			header.time = unixSeconds > 0 ? static_cast<uint64_t>(unixSeconds) : 0;
			// Device 和 Workspace 注册表始终固定，创建时已计算其统计。
			auto prefix = EncodeUInkHeaderPrefix(header, std::nullopt);
			if (prefix.status != UInkEncodeStatus::Success) return { EncodeFailure(prefix, "compact.encode_header") };

			UInkPageDirectory next;
			std::vector<decltype(state.directory.pages)::const_iterator> order;
			order.reserve(state.directory.pages.size());
			for (auto page = state.directory.pages.cbegin(); page != state.directory.pages.cend(); ++page)
				order.push_back(page);
			std::sort(order.begin(), order.end(), [](const auto left, const auto right)
			{
				return PageOrder(left->second.pageIndex, left->second.writeSequence,
					right->second.pageIndex, right->second.writeSequence);
			});

			if (const DWORD error = temp.Create(state.path))
				return { WithTempCleanup(temp,
					WriteFailure(UInkDiagnosticCode::IoError, "compact.temp", error), &state.leftoverTemps) };
			if (const DWORD error = WriteExact(temp.file.Get(), prefix.bytes))
				return { WithTempCleanup(temp,
					WriteFailure(UInkDiagnosticCode::WriteFailed, "compact.header", error), &state.leftoverTemps) };
			const HANDLE source = state.file.Get();
			const HANDLE target = temp.file.Get();
			// 整理层没有活动页来源，保留原扩展块的 currentPageIndex。
			auto extension = CopyRange(source, target, state.headerLength, state.extensionLength);
			if (!extension.success) return { WithTempCleanup(temp, std::move(extension), &state.leftoverTemps) };

			uint64_t offset = prefix.bytes.size() + state.extensionLength;
			uint64_t sequence = 0;
			for (const auto page : order)
			{
				// 原样复制并保留 pageIndex：PPT 顺序绑定用它作幻灯片序号，连续性由 L4 负责。
				UInkPageRange range = page->second;
				auto copy = CopyRange(source, target, range.offset, range.length);
				if (!copy.success) return { WithTempCleanup(temp, std::move(copy), &state.leftoverTemps) };
				range.offset = offset;
				range.writeSequence = sequence++;
				next.pages.emplace(page->first, range);
				SetLastPage(next, page->first, range);
				offset += range.length;
			}
			if (const DWORD error = Flush(target))
				return { WithTempCleanup(temp,
					WriteFailure(UInkDiagnosticCode::FlushFailed, "compact.flush", error), &state.leftoverTemps) };
			// 替换前取得新文件的身份，重开后核对。
			StoreFileIdentity expected;
			if (const DWORD error = QueryStoreFileIdentity(target, expected))
				return { WithTempCleanup(temp,
					WriteFailure(UInkDiagnosticCode::IoError, "compact.identity", error), &state.leftoverTemps) };
			if (const DWORD error = temp.file.Close())
				return { WithTempCleanup(temp,
					WriteFailure(UInkDiagnosticCode::IoError, "compact.closeTemp", error), &state.leftoverTemps) };
			// 写句柄未共享删除权限，必须先关闭旧句柄，再替换并重新打开。
			if (const DWORD error = state.file.Close())
				return { WithTempCleanup(temp,
					WriteFailure(UInkDiagnosticCode::IoError, "compact.closeSource", error), &state.leftoverTemps) };
			const DWORD moveError = temp.Publish(state.path, MOVEFILE_REPLACE_EXISTING);
			if (moveError != ERROR_SUCCESS)
			{
				UInkStoreCompactResult failure{ WriteFailure(UInkDiagnosticCode::IoError, "compact.publish", moveError) };
				if (const DWORD openError = state.file.OpenWriter(state.path))
				{
					failure.reopen = UInkStoreCompactReopen::Failed;
					failure.reopenSystemError = openError;
					AddWriteDiagnostic(failure, UInkDiagnosticCode::IoError, "compact.reopenSource", openError);
				}
				else
				{
					failure.reopen = UInkStoreCompactReopen::Succeeded;
				}
				return WithTempCleanup(temp, std::move(failure), &state.leftoverTemps);
			}

			// 替换成功是提交点。即使重开失败并封闭写入器，目录也必须指向新文件。
			state.directory.pages.swap(next.pages);
			state.directory.supersededBytes = 0;
			state.directory.lastPageGuid = next.lastPageGuid;
			state.directory.lastDeviceGuid = next.lastDeviceGuid;
			state.directory.nextContentId = next.nextContentId;
			state.directory.lastUndoId = next.lastUndoId;
			state.directory.lastIsClear = next.lastIsClear;
			state.header = header;
			state.headerLength = prefix.bytes.size();
			state.fileBytes = offset;
			state.nextSequence = sequence;
			if (const DWORD error = state.file.OpenWriter(state.path))
				return { WriteFailure(UInkDiagnosticCode::IoError, "compact.reopen", error),
					true, UInkStoreCompactReopen::Failed, error };
			if (!IsExpectedFile(state.file.Get(), expected))
			{
				// 按路径重开的不是替换进去的文件：封闭写入器，不往别的文件上续写。
				(void)state.file.Close();
				return { WriteFailure(UInkDiagnosticCode::IoError, "compact.reopenIdentity", ERROR_FILE_INVALID),
					true, UInkStoreCompactReopen::Failed, ERROR_FILE_INVALID };
			}
			return { { true }, true, UInkStoreCompactReopen::Succeeded };
		}
		catch (const std::bad_alloc&)
		{
			return { WithTempCleanup(temp, WriteFailure(UInkDiagnosticCode::LimitExceeded, "allocation", ERROR_NOT_ENOUGH_MEMORY), &state.leftoverTemps) };
		}
		catch (...)
		{
			return { WithTempCleanup(temp, WriteFailure(UInkDiagnosticCode::WriteFailed, "compact"), &state.leftoverTemps) };
		}
	}

	UInkStoreWriteResult UInkPagedFileWriter::BeginRewrite(const UInkHeader& header,
		const std::optional<UInkHeaderExtension>& headerExtension) noexcept
	{
		auto& state = *impl_;
		if (IsSealed()) return WriteFailure(UInkDiagnosticCode::IoError, "writer.sealed", ERROR_INVALID_HANDLE);
		if (state.rewrite) return RewritingFailure();
		RetryLeftoverTemps(state.leftoverTemps, nullptr);
		try
		{
			auto rewrite = std::make_unique<RewriteState>();
			auto& context = rewrite->directory.context;
			context.version = kUInkVersion;
			context.usesImplicitDevice = !headerExtension || headerExtension->devices.empty();
			context.usesImplicitWorkspace = !headerExtension || headerExtension->workspaces.empty();
			// 与 Create 相同：分页文件只写一个 Workspace；Device 按新扩展登记（重写时设备 GUID 由 L4 保持不变）。
			if (!context.usesImplicitWorkspace && headerExtension->workspaces.size() != 1)
				return WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "canvas.identity");
			context.headerExtension = headerExtension;
			if (!context.usesImplicitWorkspace)
			{
				rewrite->workspaceGuid = headerExtension->workspaces.front().guid;
				rewrite->requiresSlideBinding = headerExtension->workspaces.front().workspaceType == 2;
			}

			// pageNum 先写 0，提交时按实际页数改写；Header 各计数是定宽 uint32，改写不改变长度。
			rewrite->header = header;
			rewrite->header.pageNum = 0;
			rewrite->header.deviceNum = context.usesImplicitDevice ? 1 :
				static_cast<uint32_t>(headerExtension->devices.size());
			rewrite->header.workspaceNum = 1;
			auto prefix = EncodeUInkHeaderPrefix(rewrite->header, headerExtension);
			if (prefix.status != UInkEncodeStatus::Success) return EncodeFailure(prefix, "rewrite.encode_header");
			auto headerOnly = EncodeUInkHeaderPrefix(rewrite->header, std::nullopt);
			if (headerOnly.status != UInkEncodeStatus::Success) return EncodeFailure(headerOnly, "rewrite.encode_header");
			rewrite->headerLength = headerOnly.bytes.size();
			rewrite->extensionLength = prefix.bytes.size() - rewrite->headerLength;

			if (const DWORD error = rewrite->temp.Create(state.path))
				return WithTempCleanup(rewrite->temp, WriteFailure(UInkDiagnosticCode::IoError, "rewrite.temp", error),
					&state.leftoverTemps);
			if (const DWORD error = WriteExact(rewrite->temp.file.Get(), prefix.bytes))
				return WithTempCleanup(rewrite->temp, WriteFailure(UInkDiagnosticCode::WriteFailed, "rewrite.header", error),
					&state.leftoverTemps);
			rewrite->fileBytes = prefix.bytes.size();
			state.rewrite = std::move(rewrite);
			return { true };
		}
		catch (const std::bad_alloc&)
		{
			return WriteFailure(UInkDiagnosticCode::LimitExceeded, "allocation", ERROR_NOT_ENOUGH_MEMORY);
		}
		catch (...)
		{
			return WriteFailure(UInkDiagnosticCode::WriteFailed, "rewrite");
		}
	}

	UInkStoreWriteResult UInkPagedFileWriter::RewriteCanvas(const UInkCanvas& canvas) noexcept
	{
		auto& state = *impl_;
		if (!state.rewrite) return WriteFailure(UInkDiagnosticCode::IoError, "rewrite.inactive", ERROR_INVALID_FUNCTION);
		auto& rewrite = *state.rewrite;
		UInkStoreWriteResult result;
		try
		{
			result = [&]() -> UInkStoreWriteResult
			{
				const UInkPageKey key(canvas.pageGuid, canvas.deviceGuid);
				if (!HasStoreIdentity(canvas, rewrite.directory.context, rewrite.workspaceGuid) ||
					rewrite.directory.pages.contains(key))
					return WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "canvas.identity");
				// 同一页的各设备画布共用 pageIndex：与已写入的同页画布不一致即放弃整次重写（与写入顺序无关）。
				for (auto [entry, end] = rewrite.directory.pages.equal_range(canvas.pageGuid.Bytes()); entry != end; ++entry)
					if (entry->second.pageIndex != canvas.pageIndex)
						return WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "canvas.pageIndex");
				if (rewrite.requiresSlideBinding && !HasValidUInkPresentationBinding(canvas))
					return WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "canvas.slideId");
				auto page = EncodeStorePage(canvas, rewrite.directory.context);
				if (page.status != UInkEncodeStatus::Success) return EncodeFailure(page, "rewrite.encode_page");
				if (page.bytes.size() > kUInkStoreMaxPageBytes)
					return WriteFailure(UInkDiagnosticCode::LimitExceeded, "page.bytes");
				if (auto validation = ValidateStorePage(page.bytes, rewrite.directory.context, rewrite.fileBytes);
					!validation.success) return validation;

				const auto range = MakeRange(canvas, rewrite.fileBytes, page.bytes.size(), rewrite.nextSequence);
				rewrite.directory.pages.emplace(key, range);
				if (const DWORD error = WriteExact(rewrite.temp.file.Get(), page.bytes))
					return WriteFailure(UInkDiagnosticCode::WriteFailed, "rewrite.page", error, range.offset);
				SetLastPage(rewrite.directory, key, range);
				rewrite.fileBytes += range.length;
				++rewrite.nextSequence;
				return { true };
			}();
		}
		catch (const std::bad_alloc&)
		{
			result = WriteFailure(UInkDiagnosticCode::LimitExceeded, "allocation", ERROR_NOT_ENOUGH_MEMORY);
		}
		catch (...)
		{
			result = WriteFailure(UInkDiagnosticCode::WriteFailed, "rewrite");
		}
		// 任一画布写不进去即放弃整次重写：缺页的新文件不得提交，原文件与目录保持不变。
		if (!result.success)
		{
			result = WithTempCleanup(rewrite.temp, std::move(result), &state.leftoverTemps);
			state.rewrite.reset();
		}
		return result;
	}

	UInkStoreCompactResult UInkPagedFileWriter::CommitRewrite() noexcept
	{
		auto& state = *impl_;
		if (!state.rewrite)
			return { WriteFailure(UInkDiagnosticCode::IoError, "rewrite.inactive", ERROR_INVALID_FUNCTION) };
		// 不论结果如何，提交后都不再处于重写状态；未发布的临时文件随之删除。
		const std::unique_ptr<RewriteState> owned = std::move(state.rewrite);
		auto& rewrite = *owned;
		TempFile& temp = rewrite.temp;
		try
		{
			if (IsSealed())
				return { WithTempCleanup(temp, WriteFailure(UInkDiagnosticCode::IoError, "writer.sealed", ERROR_INVALID_HANDLE), &state.leftoverTemps) };
			if (rewrite.directory.pages.empty())
				return { WithTempCleanup(temp, WriteFailure(UInkDiagnosticCode::InvalidFieldValue, "rewrite.empty"), &state.leftoverTemps) };
			const uint64_t pageCount = CountPages(rewrite.directory.pages);
			if (pageCount > (std::numeric_limits<uint32_t>::max)())
				return { WithTempCleanup(temp, WriteFailure(UInkDiagnosticCode::LimitExceeded, "header.pageNum"), &state.leftoverTemps) };
			UInkHeader header = rewrite.header;
			header.pageNum = static_cast<uint32_t>(pageCount);
			auto headerBytes = EncodeUInkHeaderPrefix(header, std::nullopt);
			if (headerBytes.status != UInkEncodeStatus::Success)
				return { WithTempCleanup(temp, EncodeFailure(headerBytes, "rewrite.encode_header"), &state.leftoverTemps) };
			const HANDLE target = temp.file.Get();
			DWORD error = headerBytes.bytes.size() == rewrite.headerLength ? Seek(target, 0) : ERROR_INVALID_DATA;
			if (error == ERROR_SUCCESS) error = WriteExact(target, headerBytes.bytes);
			if (error != ERROR_SUCCESS)
				return { WithTempCleanup(temp, WriteFailure(UInkDiagnosticCode::WriteFailed, "rewrite.header", error), &state.leftoverTemps) };
			if (const DWORD flushError = Flush(target))
				return { WithTempCleanup(temp, WriteFailure(UInkDiagnosticCode::FlushFailed, "rewrite.flush", flushError), &state.leftoverTemps) };
			// 替换前取得新文件的身份，重开后核对。
			StoreFileIdentity expected;
			if (const DWORD identityError = QueryStoreFileIdentity(target, expected))
				return { WithTempCleanup(temp, WriteFailure(UInkDiagnosticCode::IoError, "rewrite.identity", identityError),
					&state.leftoverTemps) };
			if (const DWORD closeError = temp.file.Close())
				return { WithTempCleanup(temp, WriteFailure(UInkDiagnosticCode::IoError, "rewrite.closeTemp", closeError), &state.leftoverTemps) };
			// 与 Compact 相同：先关闭旧句柄，再原子替换并重新打开。替换前崩溃留下完整旧文件，替换后是完整新文件。
			if (const DWORD closeError = state.file.Close())
				return { WithTempCleanup(temp, WriteFailure(UInkDiagnosticCode::IoError, "rewrite.closeSource", closeError), &state.leftoverTemps) };
			const DWORD moveError = temp.Publish(state.path, MOVEFILE_REPLACE_EXISTING);
			if (moveError != ERROR_SUCCESS)
			{
				UInkStoreCompactResult failure{ WriteFailure(UInkDiagnosticCode::IoError, "rewrite.publish", moveError) };
				if (const DWORD openError = state.file.OpenWriter(state.path))
				{
					failure.reopen = UInkStoreCompactReopen::Failed;
					failure.reopenSystemError = openError;
					AddWriteDiagnostic(failure, UInkDiagnosticCode::IoError, "rewrite.reopenSource", openError);
				}
				else
				{
					failure.reopen = UInkStoreCompactReopen::Succeeded;
				}
				return WithTempCleanup(temp, std::move(failure), &state.leftoverTemps);
			}

			// 替换成功是提交点：目录、上下文与 Header 一并换成新文件的。即使重开失败并封闭写入器也指向新文件。
			state.directory.pages.swap(rewrite.directory.pages);
			state.directory.supersededBytes = 0;
			state.directory.lastPageGuid = rewrite.directory.lastPageGuid;
			state.directory.lastDeviceGuid = rewrite.directory.lastDeviceGuid;
			state.directory.nextContentId = rewrite.directory.nextContentId;
			state.directory.lastUndoId = rewrite.directory.lastUndoId;
			state.directory.lastIsClear = rewrite.directory.lastIsClear;
			std::swap(state.directory.context, rewrite.directory.context);
			state.header = header;
			state.headerLength = rewrite.headerLength;
			state.extensionLength = rewrite.extensionLength;
			state.fileBytes = rewrite.fileBytes;
			state.nextSequence = rewrite.nextSequence;
			state.workspaceGuid = rewrite.workspaceGuid;
			state.requiresSlideBinding = rewrite.requiresSlideBinding;
			if (const DWORD openError = state.file.OpenWriter(state.path))
				return { WriteFailure(UInkDiagnosticCode::IoError, "rewrite.reopen", openError),
					true, UInkStoreCompactReopen::Failed, openError };
			if (!IsExpectedFile(state.file.Get(), expected))
			{
				// 按路径重开的不是替换进去的文件：封闭写入器，不往别的文件上续写。
				(void)state.file.Close();
				return { WriteFailure(UInkDiagnosticCode::IoError, "rewrite.reopenIdentity", ERROR_FILE_INVALID),
					true, UInkStoreCompactReopen::Failed, ERROR_FILE_INVALID };
			}
			return { { true }, true, UInkStoreCompactReopen::Succeeded };
		}
		catch (const std::bad_alloc&)
		{
			return { WithTempCleanup(temp, WriteFailure(UInkDiagnosticCode::LimitExceeded, "allocation", ERROR_NOT_ENOUGH_MEMORY), &state.leftoverTemps) };
		}
		catch (...)
		{
			return { WithTempCleanup(temp, WriteFailure(UInkDiagnosticCode::WriteFailed, "rewrite"), &state.leftoverTemps) };
		}
	}

	UInkStoreWriteResult UInkPagedFileWriter::AbortRewrite() noexcept
	{
		auto& state = *impl_;
		UInkStoreWriteResult result{ true };
		// 先重试之前留下的临时文件，再删本次的；删不掉的由写入器保管并报告。
		RetryLeftoverTemps(state.leftoverTemps, &result);
		if (state.rewrite)
		{
			if (const DWORD error = state.rewrite->temp.Cleanup())
			{
				AddWriteDiagnostic(result, UInkDiagnosticCode::IoError, "temp.cleanup", error);
				state.rewrite->temp.HandOver(state.leftoverTemps);
			}
			state.rewrite.reset();
		}
		if (!result.diagnostics.empty())
		{
			result.success = false;
			result.failureStage = "temp.cleanup";
		}
		return result;
	}

	bool UInkPagedFileWriter::IsRewriting() const noexcept { return impl_->rewrite != nullptr; }

#ifdef DRAW3_TESTING
	bool UInkPagedFileWriter::OverwriteByteForTesting(uint64_t offset, std::byte value) noexcept
	{
		if (IsSealed() || offset >= impl_->fileBytes) return false;
		const HANDLE handle = impl_->file.Get();
		return Seek(handle, offset) == ERROR_SUCCESS &&
			WriteExact(handle, std::span(&value, 1)) == ERROR_SUCCESS &&
			Flush(handle) == ERROR_SUCCESS;
	}
#endif

	void UInkPagedFileWriter::Close() noexcept
	{
		// 关闭即放弃未提交的重写，临时文件一并删除（删不掉的仍由写入器保管，析构时再试）。
		(void)AbortRewrite();
		(void)impl_->file.Close();
	}
	const std::wstring& UInkPagedFileWriter::Path() const noexcept { return impl_->path; }
	const UInkPageDirectory& UInkPagedFileWriter::Directory() const noexcept { return impl_->directory; }
	bool UInkPagedFileWriter::IsSealed() const noexcept { return impl_->tailUnconfirmed || !impl_->file; }
	bool UInkPagedFileWriter::IsTailUnconfirmed() const noexcept { return impl_->tailUnconfirmed; }
	uint64_t UInkPagedFileWriter::SupersededBytes() const noexcept { return impl_->directory.supersededBytes; }
	uint64_t UInkPagedFileWriter::FileBytes() const noexcept { return impl_->fileBytes; }

	UInkReadResult ReadUInkPage(const std::wstring& path, const UInkPageDirectory& directory,
		const UInkGuid& pageGuid, const UInkReadLimits& limits, UInkStoreReadFacts* facts) noexcept
	{
		bool ambiguous = false;
		const auto page = UniquePageCanvas(directory.pages, pageGuid, ambiguous);
		if (page != directory.pages.end()) return ReadUInkPage(path, directory, page->first, limits, facts);
		if (facts) *facts = {};
		UInkReadResult result;
		try
		{
			result.sourcePath = path;
		}
		catch (...) {} // 路径只用于日志，复制失败不影响失败结果。
		// 多屏 8：一页有多个设备画布时旧入口无法确定读哪一个，须改用按键的重载。
		if (ambiguous)
			FailRead(result, facts, UInkReadStatus::IoError, UInkDiagnosticCode::InvalidFieldValue,
				"page.device", limits);
		else
			FailRead(result, facts, UInkReadStatus::IoError, UInkDiagnosticCode::IoError,
				"page.directory", limits, ERROR_NOT_FOUND);
		return result;
	}

	UInkReadResult ReadUInkPage(const std::wstring& path, const UInkPageDirectory& directory,
		const UInkPageKey& key, const UInkReadLimits& limits, UInkStoreReadFacts* facts) noexcept
	{
		if (facts) *facts = {};
		UInkReadResult result;
		uint64_t offset = 0;
		try
		{
			result.sourcePath = path;
			const auto page = directory.pages.find(key);
			if (page == directory.pages.end())
			{
				FailRead(result, facts, UInkReadStatus::IoError, UInkDiagnosticCode::IoError,
					"page.directory", limits, ERROR_NOT_FOUND);
				return result;
			}
			const auto& range = page->second;
			offset = range.offset;
			if (facts) facts->rangeStart = offset;
			std::vector<std::byte> bytes;
			if (!ReadRange(path, &range, (std::min)(limits.maxFileBytes, kUInkStoreMaxPageBytes),
				limits, bytes, result, facts)) return result;

			uint64_t canvasCount = 0;
			result = DecodeUInkStream(bytes, limits, directory.context, offset, canvasCount);
			result.sourcePath = path;
			if (result.document && (canvasCount != 1 || result.document->canvases.size() != 1 ||
				result.document->canvases.front().pageGuid != UInkGuid(key.pageGuid) ||
				result.document->canvases.front().deviceGuid != KeyDevice(key)))
			{
				const auto status = result.status == UInkReadStatus::Complete ?
					UInkReadStatus::RecoveredInvalidTail : result.status;
				FailRead(result, facts, status, UInkDiagnosticCode::InvalidObjectOrder,
					"page.canvas", limits, ERROR_SUCCESS, offset);
			}
			return result;
		}
		catch (const std::bad_alloc&)
		{
			FailRead(result, facts, UInkReadStatus::LimitExceeded, UInkDiagnosticCode::LimitExceeded,
				"allocation", limits, ERROR_NOT_ENOUGH_MEMORY, offset);
			return result;
		}
		catch (...)
		{
			FailRead(result, facts, UInkReadStatus::IoError, UInkDiagnosticCode::DecodeFailed,
				"page.read", limits, ERROR_SUCCESS, offset);
			return result;
		}
	}

	UInkReadResult ReadUInkStoreFile(const std::wstring& path, const UInkReadLimits& limits,
		uint64_t* canvasCountBeforeDeduplication, UInkStoreReadFacts* facts) noexcept
	{
		if (facts) *facts = {};
		if (canvasCountBeforeDeduplication) *canvasCountBeforeDeduplication = 0;
		UInkReadResult result;
		try
		{
			result.sourcePath = path;
			std::vector<std::byte> bytes;
			if (!ReadRange(path, nullptr, (std::min)(limits.maxFileBytes, UInkReadLimits{}.maxFileBytes),
				limits, bytes, result, facts)) return result;

			uint64_t recognizedCanvases = 0;
			result = DecodeUInkStream(bytes, limits, recognizedCanvases);
			result.sourcePath = path;
			if (!result.document) return result;
			if (result.document->canvases.empty())
			{
				const auto status = result.status == UInkReadStatus::Complete ?
					UInkReadStatus::RecoveredInvalidTail : result.status;
				FailRead(result, facts, status, UInkDiagnosticCode::InvalidObjectOrder, "file.canvas", limits);
				return result;
			}
			// 报告解码器识别到的 Canvas 数（含字段无效被丢弃的），调用方据此区分结构错误与单项损坏。
			if (canvasCountBeforeDeduplication)
				*canvasCountBeforeDeduplication = recognizedCanvases;
			KeepLatestPages(result.document->canvases);
			return result;
		}
		catch (const std::bad_alloc&)
		{
			FailRead(result, facts, UInkReadStatus::LimitExceeded, UInkDiagnosticCode::LimitExceeded,
				"allocation", limits, ERROR_NOT_ENOUGH_MEMORY);
			return result;
		}
		catch (...)
		{
			FailRead(result, facts, UInkReadStatus::IoError, UInkDiagnosticCode::DecodeFailed, "file.read", limits);
			return result;
		}
	}

	UInkReadResult ReadUInkStoreFilePrefix(const std::wstring& path, uint64_t prefixBytes,
		const UInkReadLimits& limits, UInkStoreReadFacts* facts) noexcept
	{
		if (facts) *facts = {};
		UInkReadResult result;
		try
		{
			result.sourcePath = path;
			WIN32_FILE_ATTRIBUTE_DATA attributes{};
			if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attributes))
			{
				FailRead(result, facts, UInkReadStatus::IoError, UInkDiagnosticCode::IoError,
					"file.attributes", limits, GetLastError());
				return result;
			}
			const uint64_t fileSize = (static_cast<uint64_t>(attributes.nFileSizeHigh) << 32) | attributes.nFileSizeLow;
			UInkPageRange prefix{};
			prefix.length = (std::min)(prefixBytes, fileSize);
			std::vector<std::byte> bytes;
			// 文件仍可能在读之间被截短：ReadRange 再次核对实际长度，越界按 I/O 失败处理。
			if (!ReadRange(path, &prefix, (std::min)(limits.maxFileBytes, UInkReadLimits{}.maxFileBytes),
				limits, bytes, result, facts)) return result;
			result = DecodeUInkStream(bytes, limits);
			result.sourcePath = path;
			if (!result.document) return result;
			if (result.document->canvases.empty())
			{
				const auto status = result.status == UInkReadStatus::Complete ?
					UInkReadStatus::RecoveredInvalidTail : result.status;
				FailRead(result, facts, status, UInkDiagnosticCode::InvalidObjectOrder, "file.canvas", limits);
				return result;
			}
			KeepLatestPages(result.document->canvases);
			return result;
		}
		catch (const std::bad_alloc&)
		{
			FailRead(result, facts, UInkReadStatus::LimitExceeded, UInkDiagnosticCode::LimitExceeded,
				"allocation", limits, ERROR_NOT_ENOUGH_MEMORY);
			return result;
		}
		catch (...)
		{
			FailRead(result, facts, UInkReadStatus::IoError, UInkDiagnosticCode::DecodeFailed, "file.read", limits);
			return result;
		}
	}

	void SetUInkStoreTestFaultInjection(const UInkStoreTestFaultInjection& faults) noexcept
	{
		gTestFaults.store((faults.shortWrite ? ShortWrite : 0u) |
			(faults.failFlush ? FailFlush : 0u) |
			(faults.failTruncate ? FailTruncate : 0u) |
			(faults.failMove ? FailMove : 0u) |
			(faults.failReopen ? FailReopen : 0u) |
			(faults.failDeleteTemp ? FailDeleteTemp : 0u) |
			(faults.failReopenIdentity ? FailReopenIdentity : 0u), std::memory_order_relaxed);
	}

	void ResetUInkStoreTestFaultInjection() noexcept
	{
		SetUInkStoreTestFaultInjection({});
	}
}
