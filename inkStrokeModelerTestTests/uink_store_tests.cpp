#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

import draw3.uink_store;

namespace
{
	using namespace draw3::uink;

	struct TestState
	{
		const char* name;
		int failures = 0;

		bool Check(bool condition, const char* expression, int line)
		{
			if (!condition)
			{
				++failures;
				std::cerr << "UInk store FAILED " << name << ':' << line << ": " << expression << '\n';
			}
			return condition;
		}
	};

#define STORE_CHECK(expression) state.Check(!!(expression), #expression, __LINE__)
#define STORE_REQUIRE(expression) do { if (!STORE_CHECK(expression)) return; } while (false)

	class TestHandle
	{
	public:
		explicit TestHandle(HANDLE handle) : handle_(handle) {}
		~TestHandle() { if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_); }
		TestHandle(const TestHandle&) = delete;
		TestHandle& operator=(const TestHandle&) = delete;
		explicit operator bool() const { return handle_ != INVALID_HANDLE_VALUE; }
		HANDLE Get() const { return handle_; }

	private:
		HANDLE handle_;
	};

	class TempDirectory
	{
	public:
		TempDirectory()
		{
			std::array<wchar_t, 32768> temp{};
			const DWORD length = GetTempPathW(static_cast<DWORD>(temp.size()), temp.data());
			const auto id = CreateUInkGuid();
			if (length == 0 || length >= temp.size() || !id) return;
			const std::string suffix = FormatUInkGuid(*id);
			std::wstring candidate = std::wstring(temp.data(), length) + L"Inkeys-UInkStore-" +
				std::wstring(suffix.begin(), suffix.end());
			if (CreateDirectoryW(candidate.c_str(), nullptr)) path_ = std::move(candidate);
		}

		~TempDirectory() { (void)Clean(); }
		TempDirectory(const TempDirectory&) = delete;
		TempDirectory& operator=(const TempDirectory&) = delete;
		explicit operator bool() const { return !path_.empty(); }
		std::wstring At(const wchar_t* name) const { return path_ + L"\\" + name; }

		std::vector<std::wstring> Files() const
		{
			std::vector<std::wstring> files;
			WIN32_FIND_DATAW entry{};
			const HANDLE listing = FindFirstFileW(At(L"*").c_str(), &entry);
			if (listing != INVALID_HANDLE_VALUE)
			{
				const std::unique_ptr<void, decltype(&FindClose)> search(listing, FindClose);
				do
				{
					if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0)
						files.push_back(At(entry.cFileName));
				} while (FindNextFileW(search.get(), &entry));
			}
			std::sort(files.begin(), files.end());
			return files;
		}

		bool Clean() noexcept
		{
			if (path_.empty()) return true;
			try
			{
				// 只清理本次测试成功创建的唯一目录。
				for (const auto& file : Files()) DeleteFileW(file.c_str());
			}
			catch (...) { return false; }
			if (!RemoveDirectoryW(path_.c_str())) return false;
			path_.clear();
			return true;
		}

	private:
		std::wstring path_;
	};

	class ScopedCurrentDirectory
	{
	public:
		ScopedCurrentDirectory() : length_(GetCurrentDirectoryW(
			static_cast<DWORD>(original_.size()), original_.data())) {}
		~ScopedCurrentDirectory() { (void)Restore(); }

		bool Set(const std::wstring& path)
		{
			if (length_ == 0 || length_ >= original_.size() || !SetCurrentDirectoryW(path.c_str()))
				return false;
			changed_ = true;
			return true;
		}

		bool Restore()
		{
			if (!changed_) return true;
			if (!SetCurrentDirectoryW(original_.data())) return false;
			changed_ = false;
			return true;
		}

	private:
		std::array<wchar_t, 32768> original_;
		DWORD length_;
		bool changed_ = false;
	};

	struct ScopedFaults
	{
		explicit ScopedFaults(const UInkStoreTestFaultInjection& faults)
		{
			SetUInkStoreTestFaultInjection(faults);
		}
		~ScopedFaults() { ResetUInkStoreTestFaultInjection(); }
	};

	std::optional<std::vector<std::byte>> ReadBytes(const std::wstring& path)
	{
		const TestHandle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
			nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
		LARGE_INTEGER size{};
		if (!file || !GetFileSizeEx(file.Get(), &size) || size.QuadPart < 0 ||
			static_cast<uint64_t>(size.QuadPart) > UInkReadLimits{}.maxFileBytes)
			return std::nullopt;
		std::vector<std::byte> bytes(static_cast<size_t>(size.QuadPart));
		DWORD count = 0;
		if (!bytes.empty() && (!ReadFile(file.Get(), bytes.data(), static_cast<DWORD>(bytes.size()),
			&count, nullptr) || count != bytes.size())) return std::nullopt;
		return bytes;
	}

	bool WriteBytes(const std::wstring& path, std::span<const std::byte> bytes)
	{
		const TestHandle file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
			FILE_ATTRIBUTE_NORMAL, nullptr));
		DWORD count = 0;
		return file && WriteFile(file.Get(), bytes.data(), static_cast<DWORD>(bytes.size()),
			&count, nullptr) && count == bytes.size();
	}

	UInkGuid Guid(uint8_t ending)
	{
		return UInkGuid({ 0xb1, 0, 0, 0, 0, 0, 0x40, 0, 0x80, 0, 0, 0, 0, 0, 0, ending });
	}

	struct Fixture
	{
		UInkHeader header;
		std::optional<UInkHeaderExtension> extension;

		Fixture()
		{
			header.guid = Guid(1);
			header.time = 1234;
			header.pageNum = 1;
			extension.emplace();
			extension->name = "Store test";
			UInkWorkspace workspace;
			workspace.guid = Guid(2);
			workspace.workspaceType = 1;
			extension->workspaces.push_back(workspace);
			UInkDevice device;
			device.guid = Guid(3);
			device.geometry = UInkDisplayDevice{ 0, 0, 1920, 1080 };
			extension->devices.push_back(device);
		}

		UInkCanvas Page(uint8_t ending, uint32_t pageIndex, uint32_t revision) const
		{
			UInkCanvas canvas;
			canvas.workspaceGuid = extension->workspaces.front().guid;
			canvas.deviceGuid = extension->devices.front().guid;
			canvas.pageGuid = Guid(ending);
			canvas.pageIndex = pageIndex;
			canvas.pageNumber = 100 + pageIndex;
			canvas.layerNumber = 1;
			canvas.viewport = UInkViewport{ static_cast<float>(revision), -3.5f, 1.25f };
			canvas.background = UInkBackground{ UInkColor{ 0xeeeeee, std::nullopt }, 1 };
			canvas.pageState = 1;
			canvas.pageKind = 0;
			canvas.binding = 1;

			UInkInk ink;
			ink.color = { revision, UInkExtendedColor{ UInkColorSpace::Srgb, { 0.25f, 0.5f, 0.75f } } };
			ink.cap = 1;
			ink.opacity = 0.75f;
			ink.points = { { 1.5f, 2.5f, 5.0f, std::nullopt }, { 4.5f, 1.5f, 4.0f, std::nullopt } };
			canvas.content.emplace_back(ink);
			canvas.content.emplace_back(UInkClear{ 1, 2 });
			ink.contentId = 2;
			ink.undoId = 3;
			ink.color.fallbackRgb = 0x112233;
			canvas.content.emplace_back(std::move(ink));
			return canvas;
		}

		std::unique_ptr<UInkPagedFileWriter> Create(const std::wstring& path, const UInkCanvas& page,
			UInkStoreWriteResult& result) const
		{
			return UInkPagedFileWriter::Create(path, header, extension, page, result);
		}

		UInkStreamContext Context(uint64_t baseOffset) const
		{
			UInkStreamContext context;
			context.version = kUInkVersion;
			context.headerExtension = extension;
			context.usesImplicitDevice = false;
			context.usesImplicitWorkspace = false;
			context.baseOffset = baseOffset;
			return context;
		}
	};

	template <typename T, typename Equal>
	bool SameOptional(const std::optional<T>& left, const std::optional<T>& right, Equal equal)
	{
		return left.has_value() == right.has_value() && (!left || equal(*left, *right));
	}

	bool SameColor(const UInkColor& left, const UInkColor& right)
	{
		return left.fallbackRgb == right.fallbackRgb && SameOptional(left.extended, right.extended,
			[](const UInkExtendedColor& a, const UInkExtendedColor& b)
			{
				return a.space == b.space && a.components == b.components;
			});
	}

	bool SameInk(const UInkInk& left, const UInkInk& right)
	{
		return left.contentId == right.contentId && left.undoId == right.undoId &&
			left.declaredInkType == right.declaredInkType && left.effectiveKind == right.effectiveKind &&
			SameColor(left.color, right.color) && left.opacity == right.opacity &&
			left.declaredTexture == right.declaredTexture && left.effectiveTexture == right.effectiveTexture &&
			left.points.size() == right.points.size() &&
			std::equal(left.points.begin(), left.points.end(), right.points.begin(),
				[](const UInkInkPoint& a, const UInkInkPoint& b)
				{
					return a.x == b.x && a.y == b.y && a.width == b.width &&
						SameOptional(a.style, b.style, [](const UInkPointStyle& x, const UInkPointStyle& y)
						{
							return SameColor(x.color, y.color) && x.opacity == y.opacity;
						});
				}) &&
			left.renderOnlyWhenLatest == right.renderOnlyWhenLatest &&
			SameOptional(left.nib, right.nib, [](const UInkNib& a, const UInkNib& b)
			{
				return a.shape == b.shape && a.aspect == b.aspect && a.orientation == b.orientation;
			}) && left.cap == right.cap;
	}

	bool SameContent(const UInkContent& left, const UInkContent& right)
	{
		if (const auto* ink = std::get_if<UInkInk>(&left))
		{
			const auto* other = std::get_if<UInkInk>(&right);
			return other && SameInk(*ink, *other);
		}
		const auto* clear = std::get_if<UInkClear>(&left);
		const auto* other = std::get_if<UInkClear>(&right);
		return clear && other && clear->contentId == other->contentId &&
			clear->undoId == other->undoId;
	}

	bool SameCanvas(const UInkCanvas& left, const UInkCanvas& right)
	{
		return left.workspaceGuid == right.workspaceGuid && left.deviceGuid == right.deviceGuid &&
			left.pageGuid == right.pageGuid && left.pageIndex == right.pageIndex &&
			left.pageNumber == right.pageNumber && left.layerIndex == right.layerIndex &&
			left.layerNumber == right.layerNumber && left.slideId == right.slideId &&
			SameOptional(left.viewport, right.viewport, [](const UInkViewport& a, const UInkViewport& b)
			{
				return a.x == b.x && a.y == b.y && a.scale == b.scale;
			}) &&
			left.content.size() == right.content.size() &&
			std::equal(left.content.begin(), left.content.end(), right.content.begin(), SameContent) &&
			left.temporaryWorkspace == right.temporaryWorkspace && left.temporaryDevice == right.temporaryDevice &&
			left.temporaryPage == right.temporaryPage && left.temporaryLayer == right.temporaryLayer &&
			left.presentationUnbound == right.presentationUnbound &&
			SameOptional(left.background, right.background, [](const UInkBackground& a, const UInkBackground& b)
			{
				return a.pattern == b.pattern && SameColor(a.color, b.color);
			}) &&
			left.pageState == right.pageState && left.pageKind == right.pageKind && left.binding == right.binding;
	}

	bool SameRange(const UInkPageRange& left, const UInkPageRange& right)
	{
		return left.offset == right.offset && left.length == right.length &&
			left.pageIndex == right.pageIndex && left.writeSequence == right.writeSequence &&
			left.nextContentId == right.nextContentId && left.lastUndoId == right.lastUndoId;
	}

	bool SameDirectory(const UInkPageDirectory& left, const UInkPageDirectory& right)
	{
		return left.pages.size() == right.pages.size() &&
			std::equal(left.pages.begin(), left.pages.end(), right.pages.begin(),
				[](const auto& a, const auto& b) { return a.first == b.first && SameRange(a.second, b.second); }) &&
			left.supersededBytes == right.supersededBytes && left.lastPageGuid == right.lastPageGuid &&
			left.lastDeviceGuid == right.lastDeviceGuid &&
			left.nextContentId == right.nextContentId && left.lastUndoId == right.lastUndoId &&
			left.context.version == right.context.version && left.context.baseOffset == right.context.baseOffset &&
			left.context.usesImplicitDevice == right.context.usesImplicitDevice &&
			left.context.usesImplicitWorkspace == right.context.usesImplicitWorkspace;
	}

	bool ReadMatches(const UInkReadResult& read, const UInkCanvas& expected)
	{
		return read.status == UInkReadStatus::Complete && read.summary.outcome == UInkReadOutcome::Complete &&
			read.document && read.document->canvases.size() == 1 &&
			SameCanvas(read.document->canvases.front(), expected);
	}

	bool HasDiagnostic(const UInkStoreWriteResult& result, UInkDiagnosticCode code)
	{
		return std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
			[&](const UInkDiagnostic& diagnostic) { return diagnostic.code == code; });
	}

	std::span<const std::byte> PageBytes(const std::vector<std::byte>& bytes, const UInkPageRange& range)
	{
		if (range.offset > bytes.size() || range.length > bytes.size() - range.offset) return {};
		return std::span<const std::byte>(bytes).subspan(static_cast<size_t>(range.offset),
			static_cast<size_t>(range.length));
	}

	bool CheckAppendedRange(TestState& state, const UInkPagedFileWriter& writer, const UInkCanvas& page,
		uint64_t expectedOffset, uint64_t expectedSequence)
	{
		const auto range = writer.Directory().pages.find(page.pageGuid.Bytes());
		if (!STORE_CHECK(range != writer.Directory().pages.end())) return false;
		const auto encoded = EncodeUInkPage(page, false, false);
		if (!STORE_CHECK(encoded.status == UInkEncodeStatus::Success)) return false;
		STORE_CHECK(range->second.pageIndex == page.pageIndex);
		STORE_CHECK(range->second.offset == expectedOffset);
		STORE_CHECK(range->second.length == encoded.bytes.size());
		STORE_CHECK(range->second.writeSequence == expectedSequence);
		STORE_CHECK(writer.FileBytes() == expectedOffset + encoded.bytes.size());
		return true;
	}

	void AppendReplaceCompact(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture;
		const UInkCanvas first = fixture.Page(11, 0, 1);
		const UInkCanvas second = fixture.Page(12, 8, 2);
		const UInkCanvas third = fixture.Page(13, 8, 3);
		const UInkCanvas firstMoved = fixture.Page(11, 4, 4);
		const UInkCanvas firstFinal = fixture.Page(11, 0, 5);
		const UInkCanvas secondFinal = fixture.Page(12, 8, 6);
		const auto prefix = EncodeUInkHeaderPrefix(fixture.header, fixture.extension);
		const auto headerOnly = EncodeUInkHeaderPrefix(fixture.header, std::nullopt);
		STORE_REQUIRE(prefix.status == UInkEncodeStatus::Success);
		STORE_REQUIRE(headerOnly.status == UInkEncodeStatus::Success && headerOnly.bytes.size() < prefix.bytes.size());

		UInkStoreWriteResult created;
		const auto path = root.At(L"roundtrip.uink");
		auto writer = fixture.Create(path, first, created);
		STORE_REQUIRE(created.success && writer);
		STORE_REQUIRE(writer->Directory().pages.size() == 1);
		STORE_CHECK(writer->Path() == path && !writer->IsSealed() && writer->SupersededBytes() == 0);
		STORE_REQUIRE(CheckAppendedRange(state, *writer, first, prefix.bytes.size(), 0));

		uint64_t replaced = 0;
		uint64_t sequence = 1;
		for (const UInkCanvas* page : { &second, &third, &firstMoved, &firstFinal, &secondFinal })
		{
			const auto prior = writer->Directory().pages.find(page->pageGuid.Bytes());
			if (prior != writer->Directory().pages.end()) replaced += prior->second.length;
			const uint64_t offset = writer->FileBytes();
			STORE_REQUIRE(writer->AppendPage(*page).success);
			STORE_REQUIRE(CheckAppendedRange(state, *writer, *page, offset, sequence++));
			STORE_CHECK(writer->SupersededBytes() == replaced && writer->Directory().supersededBytes == replaced);
			STORE_CHECK(writer->Directory().lastPageGuid == page->pageGuid);
			STORE_CHECK(writer->Directory().nextContentId == 3 && writer->Directory().lastUndoId == 3);
		}
		STORE_REQUIRE(writer->Directory().pages.size() == 3);
		STORE_CHECK(replaced > 0);

		const std::array expected{ &firstFinal, &third, &secondFinal };
		UInkStoreReadFacts fullFacts;
		const auto fullBefore = ReadUInkStoreFile(path, {}, nullptr, &fullFacts);
		STORE_REQUIRE(fullBefore.status == UInkReadStatus::Complete && fullBefore.document);
		STORE_CHECK(fullFacts.ioMs > 0 && fullFacts.bytesRead == writer->FileBytes() && fullFacts.rangeStart == 0);
		STORE_REQUIRE(fullBefore.document->canvases.size() == expected.size());
		STORE_CHECK(fullBefore.document->header.guid == fixture.header.guid && fullBefore.document->header.pageNum == 1);
		STORE_CHECK(fullBefore.document->header.time == fixture.header.time);
		STORE_CHECK(fullBefore.diagnostics.empty() && !fullBefore.safeAppendOffset);
		for (size_t index = 0; index < expected.size(); ++index)
		{
			UInkStoreReadFacts pageFacts;
			const auto page = ReadUInkPage(path, writer->Directory(), expected[index]->pageGuid, {}, &pageFacts);
			STORE_REQUIRE(ReadMatches(page, *expected[index]));
			const auto& range = writer->Directory().pages.find(expected[index]->pageGuid.Bytes())->second;
			STORE_CHECK(pageFacts.ioMs > 0 && pageFacts.bytesRead == range.length && pageFacts.rangeStart == range.offset);
			STORE_CHECK(SameCanvas(page.document->canvases.front(), fullBefore.document->canvases[index]));
		}

		const auto before = ReadBytes(path);
		STORE_REQUIRE(before && before->size() == writer->FileBytes());
		const UInkPageDirectory oldDirectory = writer->Directory();
		const auto compactStarted = std::time(nullptr);
		const auto compacted = writer->Compact();
		const auto compactFinished = std::time(nullptr);
		STORE_REQUIRE(compacted.success);
		STORE_CHECK(compacted.replacementCommitted && compacted.reopen == UInkStoreCompactReopen::Succeeded &&
			compacted.reopenSystemError == 0 && compacted.systemError == 0);
		STORE_REQUIRE(writer->Directory().pages.size() == expected.size());
		const auto after = ReadBytes(path);
		STORE_REQUIRE(after && after->size() == writer->FileBytes());
		STORE_CHECK(after->size() < before->size() && before->size() - after->size() == replaced);
		STORE_CHECK(writer->SupersededBytes() == 0 && writer->Directory().supersededBytes == 0);
		STORE_CHECK(!writer->IsSealed());

		// Header 统计和时间之外，Extension 和各页都原样保留。
		const auto extensionBefore = PageBytes(*before, { headerOnly.bytes.size(),
			prefix.bytes.size() - headerOnly.bytes.size(), 0, 0 });
		const auto extensionAfter = PageBytes(*after, { headerOnly.bytes.size(),
			prefix.bytes.size() - headerOnly.bytes.size(), 0, 0 });
		STORE_REQUIRE(!extensionBefore.empty() && !extensionAfter.empty());
		STORE_CHECK(std::ranges::equal(extensionBefore, extensionAfter));
		const auto fullAfter = ReadUInkStoreFile(path);
		STORE_REQUIRE(fullAfter.status == UInkReadStatus::Complete && fullAfter.document);
		STORE_REQUIRE(fullAfter.document->canvases.size() == expected.size());
		STORE_CHECK(fullAfter.document->header.guid == fixture.header.guid);
		STORE_CHECK(fullAfter.document->header.pageNum == expected.size());
		STORE_CHECK(compactStarted > 0 && compactFinished >= compactStarted &&
			fullAfter.document->header.time >= static_cast<uint64_t>(compactStarted) &&
			fullAfter.document->header.time <= static_cast<uint64_t>(compactFinished));
		STORE_CHECK(fullAfter.document->header.deviceNum == 1 && fullAfter.document->header.workspaceNum == 1);

		uint64_t compactedOffset = prefix.bytes.size();
		for (size_t index = 0; index < expected.size(); ++index)
		{
			const auto guid = expected[index]->pageGuid;
			const auto oldRange = oldDirectory.pages.find(guid.Bytes());
			const auto newRange = writer->Directory().pages.find(guid.Bytes());
			STORE_REQUIRE(oldRange != oldDirectory.pages.end() && newRange != writer->Directory().pages.end());
			const auto oldPage = PageBytes(*before, oldRange->second);
			const auto newPage = PageBytes(*after, newRange->second);
			STORE_REQUIRE(!oldPage.empty() && !newPage.empty());
			STORE_CHECK(std::ranges::equal(oldPage, newPage));
			STORE_CHECK(newRange->second.offset == compactedOffset);
			STORE_CHECK(newRange->second.pageIndex == expected[index]->pageIndex);
			compactedOffset += newRange->second.length;
			STORE_CHECK(ReadMatches(ReadUInkPage(path, writer->Directory(), guid), *expected[index]));
			STORE_CHECK(SameCanvas(fullAfter.document->canvases[index], *expected[index]));
		}
		STORE_CHECK(compactedOffset == writer->FileBytes());
		STORE_CHECK(writer->Directory().lastPageGuid == secondFinal.pageGuid &&
			writer->Directory().nextContentId == 3 && writer->Directory().lastUndoId == 3);

		const UInkCanvas appended = fixture.Page(14, 9, 7);
		const uint64_t compactedSize = writer->FileBytes();
		STORE_REQUIRE(writer->AppendPage(appended).success);
		STORE_REQUIRE(CheckAppendedRange(state, *writer, appended, compactedSize, expected.size()));
		STORE_CHECK(ReadMatches(ReadUInkPage(path, writer->Directory(), appended.pageGuid), appended));
		const auto fullAppended = ReadUInkStoreFile(path);
		STORE_REQUIRE(fullAppended.document && fullAppended.document->canvases.size() == 4);
		STORE_CHECK(SameCanvas(fullAppended.document->canvases.back(), appended));
		const auto beforeClose = ReadBytes(path);
		STORE_REQUIRE(beforeClose);
		writer->Close();
		writer->Close();
		STORE_CHECK(ReadBytes(path) == beforeClose);
	}

	void PublishDoesNotOverwrite(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture;
		const auto path = root.At(L"collision.uink");
		UInkStoreWriteResult created;
		auto first = fixture.Create(path, fixture.Page(21, 0, 1), created);
		STORE_REQUIRE(created.success && first && !first->Directory().pages.empty());
		const auto original = ReadBytes(path);
		STORE_REQUIRE(original && !original->empty());

		const auto page = fixture.Page(22, 0, 2);
		auto second = fixture.Create(path, page, created);
		STORE_REQUIRE(created.success && second && !second->Directory().pages.empty());
		STORE_CHECK(second->Path() == root.At(L"collision_1.uink"));
		STORE_CHECK(ReadBytes(path) == original);
		STORE_CHECK(ReadMatches(ReadUInkPage(second->Path(), second->Directory(), page.pageGuid), page));
	}

	void RelativeCreateSurvivesCurrentDirectoryChange(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture;
		const auto path = root.At(L"relative.uink");
		TempDirectory other;
		STORE_REQUIRE(other);
		const auto decoy = other.At(L"relative.uink");
		constexpr std::array decoyBytes{ std::byte{ 0xde }, std::byte{ 0xad } };
		STORE_REQUIRE(WriteBytes(decoy, decoyBytes));
		const auto beforeDecoy = ReadBytes(decoy);
		STORE_REQUIRE(beforeDecoy && std::ranges::equal(*beforeDecoy, decoyBytes));

		ScopedCurrentDirectory cwd;
		STORE_REQUIRE(cwd.Set(root.At(L".")));
		const auto first = fixture.Page(23, 0, 1);
		const auto latest = fixture.Page(23, 0, 2);
		UInkStoreWriteResult created;
		auto writer = fixture.Create(L"relative.uink", first, created);
		STORE_REQUIRE(created.success && writer && !writer->Directory().pages.empty());
		STORE_CHECK(writer->Path() == path);
		STORE_REQUIRE(writer->AppendPage(latest).success);
		const auto before = ReadBytes(path);
		STORE_REQUIRE(before && before->size() == writer->FileBytes() && writer->SupersededBytes() > 0);

		STORE_REQUIRE(cwd.Set(other.At(L".")));
		STORE_REQUIRE(writer->Compact().success);
		STORE_CHECK(writer->Path() == path && writer->SupersededBytes() == 0);
		const auto after = ReadBytes(path);
		STORE_REQUIRE(after && after->size() == writer->FileBytes());
		STORE_CHECK(after->size() < before->size());
		STORE_CHECK(ReadMatches(ReadUInkPage(writer->Path(), writer->Directory(), latest.pageGuid), latest));
		STORE_CHECK(ReadBytes(decoy) == beforeDecoy);
		STORE_REQUIRE(cwd.Restore());
		STORE_CHECK(other.Clean());
	}

	void CreateFailuresCleanTemp(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture;
		const auto page = fixture.Page(31, 0, 1);
		const auto path = root.At(L"create-failure.uink");
		const auto files = root.Files();
		for (const auto faults : { UInkStoreTestFaultInjection{ .shortWrite = true },
			UInkStoreTestFaultInjection{ .failFlush = true }, UInkStoreTestFaultInjection{ .failMove = true } })
		{
			UInkStoreWriteResult result;
			{
				const ScopedFaults injected(faults);
				STORE_CHECK(!fixture.Create(path, page, result));
			}
			STORE_CHECK(!result.success && result.systemError != 0 && !result.diagnostics.empty());
			STORE_CHECK(root.Files() == files);
		}
		UInkStoreWriteResult created;
		auto writer = fixture.Create(path, page, created);
		STORE_REQUIRE(created.success && writer && !writer->Directory().pages.empty());
		STORE_CHECK(writer->Path() == path);

		const auto published = root.At(L"create-failure_1.uink");
		const auto original = ReadBytes(path);
		STORE_REQUIRE(original);
		auto expectedFiles = root.Files();
		expectedFiles.push_back(published);
		std::sort(expectedFiles.begin(), expectedFiles.end());
		{
			const ScopedFaults injected({ .failReopen = true });
			STORE_CHECK(!fixture.Create(path, page, created));
		}
		STORE_CHECK(!created.success && created.systemError != 0 && !created.diagnostics.empty());
		STORE_CHECK(created.published && created.publishedPath == published);
		STORE_CHECK(root.Files() == expectedFiles);
		STORE_CHECK(ReadBytes(path) == original);
		STORE_CHECK(ReadMatches(ReadUInkStoreFile(published), page));
	}

	void SnapshotPublish(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture;
		const auto path = root.At(L"snapshot.uink");
		const auto first = fixture.Page(32, 0, 1);
		const auto second = fixture.Page(32, 0, 2);
		const auto third = fixture.Page(32, 0, 3);
		const auto committed = PublishUInkSnapshotFile(path, fixture.header, fixture.extension, first);
		STORE_REQUIRE(committed.success && committed.published && committed.publishedPath == path);
		const auto original = ReadBytes(path);
		STORE_REQUIRE(original && ReadMatches(ReadUInkStoreFile(path), first));

		const auto suffix1 = PublishUInkSnapshotFile(path, fixture.header, fixture.extension, second);
		STORE_REQUIRE(suffix1.success && suffix1.published && suffix1.publishedPath == root.At(L"snapshot_1.uink"));
		const auto secondBytes = ReadBytes(suffix1.publishedPath);
		STORE_REQUIRE(secondBytes && ReadMatches(ReadUInkStoreFile(suffix1.publishedPath), second));

		const auto originalFiles = root.Files();
		{
			const ScopedFaults fault({ .failReopen = true });
			const auto suffix2 = PublishUInkSnapshotFile(path, fixture.header, fixture.extension, third);
			STORE_REQUIRE(suffix2.success && suffix2.published &&
				suffix2.publishedPath == root.At(L"snapshot_2.uink"));
			STORE_CHECK(ReadMatches(ReadUInkStoreFile(suffix2.publishedPath), third));
			// 一次发布没有重开文件，所以下一次分页创建仍能命中重开故障。
			UInkStoreWriteResult writerResult;
			STORE_CHECK(!fixture.Create(root.At(L"snapshot-reopen-check.uink"), first, writerResult));
			STORE_CHECK(!writerResult.success && writerResult.published &&
				writerResult.systemError == ERROR_SHARING_VIOLATION);
		}
		auto expectedFiles = originalFiles;
		expectedFiles.push_back(root.At(L"snapshot_2.uink"));
		expectedFiles.push_back(root.At(L"snapshot-reopen-check.uink"));
		std::sort(expectedFiles.begin(), expectedFiles.end());
		STORE_CHECK(root.Files() == expectedFiles);
		STORE_CHECK(ReadBytes(path) == original && ReadBytes(suffix1.publishedPath) == secondBytes);
	}

	void SnapshotPublishLongPath(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture;
		const std::wstring fileName(240, L'x');
		const auto baseName = fileName + L".uink";
		const auto collisionName = fileName + L"_1.uink";
		// 显式扩展路径让长路径检查不依赖 Windows 长路径组策略。
		const auto path = LR"(\\?\)" + root.At(baseName.c_str());
		const auto collisionPath = LR"(\\?\)" + root.At(collisionName.c_str());
		STORE_REQUIRE(path.size() - 4 > MAX_PATH);
		struct Cleanup
		{
			const std::wstring& first;
			const std::wstring& second;
			~Cleanup() { DeleteFileW(first.c_str()); DeleteFileW(second.c_str()); }
		} cleanup{ path, collisionPath };
		const auto first = fixture.Page(32, 0, 1);
		const auto second = fixture.Page(32, 0, 2);
		const auto saved = PublishUInkSnapshotFile(path, fixture.header, fixture.extension, first);
		STORE_REQUIRE(saved.success && saved.published && saved.publishedPath == path);
		const auto original = ReadBytes(path);
		STORE_REQUIRE(original && ReadMatches(ReadUInkStoreFile(path), first));
		const auto collision = PublishUInkSnapshotFile(path, fixture.header, fixture.extension, second);
		STORE_REQUIRE(collision.success && collision.published && collision.publishedPath == collisionPath);
		STORE_CHECK(ReadBytes(path) == original && ReadMatches(ReadUInkStoreFile(collisionPath), second));
		STORE_CHECK(DeleteFileW(collisionPath.c_str()) && DeleteFileW(path.c_str()));
	}

	void SnapshotPublishFailuresCleanTemp(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture;
		const auto page = fixture.Page(33, 0, 1);
		const auto path = root.At(L"snapshot-failure.uink");
		const auto files = root.Files();
		const std::array faults{
			std::pair{ UInkStoreTestFaultInjection{ .shortWrite = true }, UInkDiagnosticCode::WriteFailed },
			std::pair{ UInkStoreTestFaultInjection{ .failFlush = true }, UInkDiagnosticCode::FlushFailed },
			std::pair{ UInkStoreTestFaultInjection{ .failMove = true }, UInkDiagnosticCode::IoError },
		};
		for (const auto& [fault, diagnostic] : faults)
		{
			const ScopedFaults injected(fault);
			const auto failed = PublishUInkSnapshotFile(path, fixture.header, fixture.extension, page);
			STORE_CHECK(!failed.success && !failed.published && failed.publishedPath.empty() &&
				failed.systemError != 0 && HasDiagnostic(failed, diagnostic));
			STORE_CHECK(root.Files() == files);
		}

		const auto tempFailed = PublishUInkSnapshotFile(root.At(L"missing\\snapshot.uink"),
			fixture.header, fixture.extension, page);
		STORE_CHECK(!tempFailed.success && !tempFailed.published && tempFailed.systemError == ERROR_PATH_NOT_FOUND);
		const auto invalidPath = PublishUInkSnapshotFile(L"", fixture.header, fixture.extension, page);
		STORE_CHECK(!invalidPath.success && !invalidPath.published && invalidPath.systemError == ERROR_INVALID_NAME);
		auto invalidCanvas = page;
		invalidCanvas.layerIndex = 1;
		const auto invalid = PublishUInkSnapshotFile(path, fixture.header, fixture.extension, invalidCanvas);
		STORE_CHECK(!invalid.success && !invalid.published && HasDiagnostic(invalid, UInkDiagnosticCode::InvalidFieldValue));
		auto limits = UInkReadLimits{};
		limits.maxFileBytes = 1;
		const auto limited = PublishUInkSnapshotFile(path, fixture.header, fixture.extension, page, limits);
		STORE_CHECK(!limited.success && !limited.published && HasDiagnostic(limited, UInkDiagnosticCode::LimitExceeded));
		STORE_CHECK(root.Files() == files);
	}

	void SnapshotPublishValidatesFullStreamLimits(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture;
		auto page = fixture.Page(34, 0, 1);
		page.content.resize(1);
		for (const bool withExtension : { false, true })
		{
			auto extension = fixture.extension;
			auto snapshot = page;
			if (!withExtension)
			{
				extension.reset();
				snapshot.workspaceGuid.reset();
				snapshot.deviceGuid.reset();
			}
			const auto path = root.At(withExtension ? L"snapshot-extension-limit.uink" : L"snapshot-object-limit.uink");
			const auto files = root.Files();
			UInkReadLimits limits;
			// Canvas 和一道 Ink 的页段可读，整读还要计算 Header 及可选扩展。
			limits.maxTopLevelObjects = withExtension ? 3 : 2;
			const auto rejected = PublishUInkSnapshotFile(path, fixture.header, extension, snapshot, limits);
			STORE_CHECK(!rejected.success && !rejected.published && rejected.publishedPath.empty());
			STORE_CHECK(HasDiagnostic(rejected, UInkDiagnosticCode::LimitExceeded) &&
				HasDiagnostic(rejected, UInkDiagnosticCode::SelfValidationFailed));
			STORE_CHECK(root.Files() == files);

			++limits.maxTopLevelObjects;
			const auto published = PublishUInkSnapshotFile(path, fixture.header, extension, snapshot, limits);
			STORE_REQUIRE(published.success && published.published && published.publishedPath == path);
			STORE_CHECK(ReadMatches(ReadUInkStoreFile(path, limits), snapshot));
		}
	}

	void TempCleanupFailurePreservesWriteError(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture;
		const auto page = fixture.Page(35, 0, 1);
		constexpr wchar_t targetName[] = L"x.uink";
		const auto path = root.At(targetName);
		const auto files = root.Files();
		for (const bool paged : { false, true })
		{
			UInkStoreWriteResult failed;
			{
				const ScopedFaults injected({ .shortWrite = true, .failDeleteTemp = true });
				if (paged)
					STORE_CHECK(!fixture.Create(path, page, failed));
				else
					failed = PublishUInkSnapshotFile(path, fixture.header, fixture.extension, page);
			}
			STORE_CHECK(!failed.success && !failed.published && failed.publishedPath.empty());
			STORE_CHECK(failed.systemError == ERROR_WRITE_FAULT);
			STORE_REQUIRE(failed.diagnostics.size() == 2);
			STORE_CHECK(failed.diagnostics.front().code == UInkDiagnosticCode::WriteFailed &&
				failed.diagnostics.front().fieldPath == "create.header" &&
				failed.diagnostics.front().systemError == ERROR_WRITE_FAULT);
			STORE_CHECK(failed.diagnostics.back().code == UInkDiagnosticCode::IoError &&
				failed.diagnostics.back().fieldPath == "temp.cleanup" &&
				failed.diagnostics.back().systemError == ERROR_SHARING_VIOLATION);

			const auto remaining = root.Files();
			STORE_REQUIRE(remaining.size() == files.size() + 1);
			const auto temporary = std::find_if(remaining.begin(), remaining.end(), [&](const std::wstring& candidate)
			{
				return !std::binary_search(files.begin(), files.end(), candidate);
			});
			STORE_REQUIRE(temporary != remaining.end());
			const auto leaf = std::wstring_view(*temporary).substr(root.At(L"").size());
			STORE_CHECK(*temporary != path && !leaf.empty() && leaf.size() <= std::wstring_view(targetName).size() &&
				leaf.find_first_not_of(L"0123456789abcdef") == std::wstring_view::npos);
			STORE_CHECK(DeleteFileW(temporary->c_str()));
			STORE_CHECK(root.Files() == files);
		}
	}

	void AppendRollbackAndSeal(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture;
		const auto first = fixture.Page(41, 0, 1);
		const auto path = root.At(L"rollback.uink");
		UInkStoreWriteResult created;
		auto writer = fixture.Create(path, first, created);
		STORE_REQUIRE(created.success && writer && !writer->Directory().pages.empty());
		const std::array faults{ UInkStoreTestFaultInjection{ .shortWrite = true },
			UInkStoreTestFaultInjection{ .failFlush = true } };
		const std::array codes{ UInkDiagnosticCode::WriteFailed, UInkDiagnosticCode::FlushFailed };
		for (size_t index = 0; index < faults.size(); ++index)
		{
			const auto replacement = fixture.Page(41, 0, static_cast<uint32_t>(index) + 2);
			const auto before = ReadBytes(path);
			STORE_REQUIRE(before && before->size() == writer->FileBytes());
			const auto directory = writer->Directory();
			UInkStoreWriteResult failed;
			{
				const ScopedFaults injected(faults[index]);
				failed = writer->AppendPage(replacement);
				STORE_CHECK(!failed.success && failed.systemError != 0 && HasDiagnostic(failed, codes[index]));
				STORE_CHECK(ReadBytes(path) == before && writer->FileBytes() == before->size());
				STORE_CHECK(SameDirectory(writer->Directory(), directory) && !writer->IsSealed());
				// 同一故障作用域内重试，确认开关只拦截下一次目标调用。
				STORE_REQUIRE(writer->AppendPage(replacement).success);
			}
			STORE_CHECK(ReadMatches(ReadUInkPage(path, writer->Directory(), replacement.pageGuid), replacement));
		}

		const auto beforeSeal = ReadBytes(path);
		STORE_REQUIRE(beforeSeal && beforeSeal->size() == writer->FileBytes());
		const auto directory = writer->Directory();
		const auto next = fixture.Page(42, 1, 4);
		{
			const ScopedFaults injected({ .shortWrite = true, .failTruncate = true });
			const auto failed = writer->AppendPage(next);
			STORE_CHECK(!failed.success && failed.systemError != 0);
			STORE_CHECK(HasDiagnostic(failed, UInkDiagnosticCode::RollbackFailed));
		}
		STORE_CHECK(writer->IsSealed() && SameDirectory(writer->Directory(), directory));
		const auto sealed = ReadBytes(path);
		STORE_REQUIRE(sealed && sealed->size() > beforeSeal->size());
		STORE_CHECK(writer->FileBytes() == sealed->size());
		STORE_CHECK(!writer->AppendPage(next).success && !writer->Compact().success);
		STORE_CHECK(ReadBytes(path) == sealed && SameDirectory(writer->Directory(), directory));
	}

	void AppendUnconfirmedTail(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture;
		const auto first = fixture.Page(43, 0, 1);
		const auto latest = fixture.Page(43, 0, 2);
		for (const bool failRollbackFlush : { false, true })
		{
			const auto path = root.At(failRollbackFlush ? L"rollback-flush.uink" : L"rollback-truncate.uink");
			UInkStoreWriteResult created;
			auto writer = fixture.Create(path, first, created);
			STORE_REQUIRE(created.success && writer && !writer->Directory().pages.empty());
			STORE_CHECK(!writer->IsTailUnconfirmed());
			const auto directory = writer->Directory();
			const auto before = ReadBytes(path);
			STORE_REQUIRE(before && before->size() == writer->FileBytes());

			// 短写不经过首次刷盘，failFlush 此时命中截断之后的刷盘。
			const ScopedFaults injected({ .shortWrite = failRollbackFlush,
				.failFlush = true, .failTruncate = !failRollbackFlush });
			const auto failed = writer->AppendPage(latest);
			STORE_CHECK(!failed.success && HasDiagnostic(failed, failRollbackFlush ?
				UInkDiagnosticCode::WriteFailed : UInkDiagnosticCode::FlushFailed));
			STORE_REQUIRE(failed.diagnostics.size() == 2);
			const auto& rollback = failed.diagnostics.back();
			STORE_CHECK(rollback.code == UInkDiagnosticCode::RollbackFailed &&
				rollback.fieldPath == (failRollbackFlush ? "append.rollbackFlush" : "append.truncate"));
			STORE_CHECK(writer->IsSealed() && writer->IsTailUnconfirmed());
			STORE_CHECK(SameDirectory(writer->Directory(), directory));
			const auto observed = ReadBytes(path);
			STORE_REQUIRE(observed && observed->size() == writer->FileBytes());
			if (failRollbackFlush)
				STORE_CHECK(observed == before);
			else
				STORE_CHECK(observed->size() > before->size());
			STORE_CHECK(ReadMatches(ReadUInkPage(path, writer->Directory(), first.pageGuid), first));
			STORE_CHECK(ReadMatches(ReadUInkStoreFile(path), failRollbackFlush ? first : latest));
			STORE_CHECK(!writer->AppendPage(latest).success && !writer->Compact().success);
			STORE_CHECK(ReadBytes(path) == observed);
		}
	}

	void UnreadableEncodedPageRejected(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture;
		const auto first = fixture.Page(45, 0, 1);
		auto unreadable = fixture.Page(45, 0, 2);
		auto retained = unreadable;
		retained.content.pop_back(); // 超限末笔之前的 Canvas、首笔和 Clear。
		const auto prefix = EncodeUInkPage(retained, false, false);
		STORE_REQUIRE(prefix.status == UInkEncodeStatus::Success && !prefix.bytes.empty());
		// 单笔点数在编码上限内，但标准点字段的整块读取费用超过默认模型预算。
		auto& ink = std::get<UInkInk>(unreadable.content.back());
		ink.points.resize(static_cast<size_t>(UInkReadLimits{}.maxSingleGeometryPoints),
			UInkInkPoint{ 4.5f, 1.5f, 4.0f, std::nullopt });
		{
			const auto encoded = EncodeUInkPage(unreadable, false, false);
			STORE_REQUIRE(encoded.status == UInkEncodeStatus::Success && !encoded.bytes.empty());
			const auto context = fixture.Context(0);
			const auto decoded = DecodeUInkStream(encoded.bytes, {}, &context);
			STORE_CHECK(decoded.status == UInkReadStatus::LimitExceeded);
			STORE_CHECK(decoded.validPrefixLength == prefix.bytes.size());
			STORE_CHECK(decoded.summary.diagnosticCounts[static_cast<size_t>(UInkDiagnosticCode::LimitExceeded)].count != 0);
			STORE_REQUIRE(decoded.document && decoded.document->canvases.size() == 1);
			STORE_CHECK(SameCanvas(decoded.document->canvases.front(), retained));
		}

		const auto files = root.Files();
		UInkStoreWriteResult created;
		STORE_CHECK(!fixture.Create(root.At(L"unreadable-create.uink"), unreadable, created));
		STORE_CHECK(!created.success && !created.published &&
			HasDiagnostic(created, UInkDiagnosticCode::SelfValidationFailed) &&
			HasDiagnostic(created, UInkDiagnosticCode::LimitExceeded));
		STORE_CHECK(root.Files() == files);

		const auto snapshot = PublishUInkSnapshotFile(root.At(L"unreadable-snapshot.uink"),
			fixture.header, fixture.extension, unreadable);
		STORE_CHECK(!snapshot.success && !snapshot.published && snapshot.publishedPath.empty() &&
			HasDiagnostic(snapshot, UInkDiagnosticCode::SelfValidationFailed) &&
			HasDiagnostic(snapshot, UInkDiagnosticCode::LimitExceeded));
		STORE_CHECK(root.Files() == files);

		const auto path = root.At(L"unreadable-append.uink");
		auto writer = fixture.Create(path, first, created);
		STORE_REQUIRE(created.success && writer && !writer->Directory().pages.empty());
		const auto before = ReadBytes(path);
		STORE_REQUIRE(before && before->size() == writer->FileBytes());
		const auto directory = writer->Directory();
		const auto failed = writer->AppendPage(unreadable);
		STORE_CHECK(!failed.success && HasDiagnostic(failed, UInkDiagnosticCode::SelfValidationFailed) &&
			HasDiagnostic(failed, UInkDiagnosticCode::LimitExceeded));
		STORE_CHECK(ReadBytes(path) == before && writer->FileBytes() == before->size());
		STORE_CHECK(SameDirectory(writer->Directory(), directory) && !writer->IsSealed());
	}

	void OversizedPageRejected(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture;
		const auto first = fixture.Page(51, 0, 1);
		const auto path = root.At(L"oversized-append.uink");
		UInkStoreWriteResult created;
		auto writer = fixture.Create(path, first, created);
		STORE_REQUIRE(created.success && writer && !writer->Directory().pages.empty());

		auto oversized = fixture.Page(52, 1, 2);
		oversized.content.clear();
		// 每笔均低于单对象上限，四笔标准点的总页长超过 32 MiB。
		for (uint32_t index = 0; index < 4; ++index)
		{
			UInkInk ink;
			ink.contentId = index;
			ink.undoId = index;
			ink.points.resize(350000, UInkInkPoint{ 1.5f, 2.5f, 5.0f, std::nullopt });
			oversized.content.emplace_back(std::move(ink));
		}
		{
			const auto encoded = EncodeUInkPage(oversized, false, false);
			STORE_REQUIRE(encoded.status == UInkEncodeStatus::Success);
			STORE_REQUIRE(encoded.bytes.size() > UInkReadLimits{}.maxTopLevelObjectBytes);
		}
		const auto before = ReadBytes(path);
		STORE_REQUIRE(before && before->size() == writer->FileBytes());
		const auto directory = writer->Directory();
		const auto failed = writer->AppendPage(oversized);
		STORE_CHECK(!failed.success && HasDiagnostic(failed, UInkDiagnosticCode::LimitExceeded));
		STORE_CHECK(ReadBytes(path) == before && writer->FileBytes() == before->size());
		STORE_CHECK(SameDirectory(writer->Directory(), directory) && !writer->IsSealed());

		oversized.pageIndex = 0;
		const auto files = root.Files();
		STORE_CHECK(!fixture.Create(root.At(L"oversized-create.uink"), oversized, created));
		STORE_CHECK(!created.success && HasDiagnostic(created, UInkDiagnosticCode::LimitExceeded));
		STORE_CHECK(root.Files() == files);
		const auto snapshot = PublishUInkSnapshotFile(root.At(L"oversized-snapshot.uink"),
			fixture.header, fixture.extension, oversized);
		STORE_CHECK(!snapshot.success && !snapshot.published && snapshot.publishedPath.empty() &&
			HasDiagnostic(snapshot, UInkDiagnosticCode::LimitExceeded));
		STORE_CHECK(root.Files() == files);
	}

	void CompactFailureBoundaries(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture;
		const auto path = root.At(L"compact-failures.uink");
		const auto first = fixture.Page(61, 0, 1);
		const auto latest = fixture.Page(61, 0, 2);
		UInkStoreWriteResult created;
		auto writer = fixture.Create(path, first, created);
		STORE_REQUIRE(created.success && writer && !writer->Directory().pages.empty());
		STORE_REQUIRE(writer->AppendPage(latest).success);
		STORE_REQUIRE(writer->SupersededBytes() > 0);

		const auto before = ReadBytes(path);
		STORE_REQUIRE(before && before->size() == writer->FileBytes());
		const auto oldDirectory = writer->Directory();
		const auto files = root.Files();
		for (const auto faults : { UInkStoreTestFaultInjection{ .shortWrite = true },
			UInkStoreTestFaultInjection{ .failFlush = true }, UInkStoreTestFaultInjection{ .failMove = true } })
		{
			UInkStoreCompactResult failed;
			{
				const ScopedFaults injected(faults);
				failed = writer->Compact();
			}
			STORE_CHECK(!failed.success && failed.systemError != 0 && !failed.diagnostics.empty());
			STORE_CHECK(!failed.replacementCommitted && failed.reopenSystemError == 0);
			STORE_CHECK(failed.reopen == (faults.failMove ?
				UInkStoreCompactReopen::Succeeded : UInkStoreCompactReopen::NotAttempted));
			const std::string_view stage = faults.failMove ? "compact.publish" :
				faults.failFlush ? "compact.flush" : "compact.header";
			STORE_CHECK(failed.failureStage && stage == failed.failureStage);
			STORE_CHECK(!writer->IsSealed() && !writer->IsTailUnconfirmed() &&
				SameDirectory(writer->Directory(), oldDirectory));
			STORE_CHECK(ReadBytes(path) == before && writer->FileBytes() == before->size());
			STORE_CHECK(root.Files() == files);
			STORE_CHECK(ReadMatches(ReadUInkPage(path, writer->Directory(), latest.pageGuid), latest));
		}

		const auto newest = fixture.Page(61, 0, 3);
		STORE_REQUIRE(writer->AppendPage(newest).success);
		const uint64_t previouslyWritten = writer->FileBytes();
		{
			const ScopedFaults injected({ .failReopen = true });
			const auto failed = writer->Compact();
			STORE_CHECK(!failed.success && failed.systemError != 0 && !failed.diagnostics.empty());
			STORE_CHECK(failed.replacementCommitted && failed.reopen == UInkStoreCompactReopen::Failed &&
				failed.reopenSystemError == ERROR_SHARING_VIOLATION && failed.systemError == failed.reopenSystemError);
			STORE_CHECK(failed.failureStage && std::string_view(failed.failureStage) == "compact.reopen");
		}
		STORE_CHECK(writer->IsSealed() && !writer->IsTailUnconfirmed() && writer->SupersededBytes() == 0);
		STORE_REQUIRE(writer->Directory().pages.size() == 1);
		STORE_CHECK(writer->FileBytes() < previouslyWritten && root.Files() == files);
		const auto committed = ReadBytes(path);
		STORE_REQUIRE(committed && committed->size() == writer->FileBytes());
		const auto read = ReadUInkStoreFile(path);
		STORE_REQUIRE(ReadMatches(read, newest));
		STORE_CHECK(read.document->header.guid == fixture.header.guid);
		STORE_CHECK(ReadMatches(ReadUInkPage(path, writer->Directory(), newest.pageGuid), newest));
		STORE_CHECK(!writer->AppendPage(newest).success);
		const auto sealedCompact = writer->Compact();
		STORE_CHECK(!sealedCompact.success && !sealedCompact.replacementCommitted &&
			sealedCompact.reopen == UInkStoreCompactReopen::NotAttempted &&
			sealedCompact.reopenSystemError == 0 && sealedCompact.systemError == ERROR_INVALID_HANDLE);
		STORE_CHECK(ReadBytes(path) == committed);

		// 替换前后都可能重开失败，预提交失败时仍应保留旧版本目录。
		const auto originalPath = root.At(L"compact-reopen-source.uink");
		auto original = fixture.Create(originalPath, first, created);
		STORE_REQUIRE(created.success && original && !original->Directory().pages.empty());
		STORE_REQUIRE(original->AppendPage(latest).success);
		const auto originalBytes = ReadBytes(originalPath);
		STORE_REQUIRE(originalBytes && originalBytes->size() == original->FileBytes());
		const auto originalDirectory = original->Directory();
		{
			const ScopedFaults injected({ .failMove = true, .failReopen = true });
			const auto failed = original->Compact();
			STORE_CHECK(!failed.success && failed.systemError != 0 && failed.diagnostics.size() == 2);
			STORE_CHECK(!failed.replacementCommitted && failed.reopen == UInkStoreCompactReopen::Failed &&
				failed.reopenSystemError == ERROR_SHARING_VIOLATION && failed.systemError == ERROR_ACCESS_DENIED);
			STORE_CHECK(failed.failureStage && std::string_view(failed.failureStage) == "compact.publish");
		}
		STORE_CHECK(original->IsSealed() && !original->IsTailUnconfirmed() &&
			SameDirectory(original->Directory(), originalDirectory));
		STORE_CHECK(!original->AppendPage(newest).success && root.Files().size() == files.size() + 1);
		STORE_CHECK(ReadBytes(originalPath) == originalBytes);
		STORE_CHECK(ReadMatches(ReadUInkStoreFile(originalPath), latest));
		STORE_CHECK(ReadMatches(ReadUInkPage(originalPath, original->Directory(), latest.pageGuid), latest));
	}

	void CompactTempCleanupFailurePreservesFlushError(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture;
		const auto path = root.At(L"compact-temp-cleanup-failure.uink");
		const auto first = fixture.Page(61, 0, 1);
		const auto latest = fixture.Page(61, 0, 2);
		UInkStoreWriteResult created;
		auto writer = fixture.Create(path, first, created);
		STORE_REQUIRE(created.success && writer);
		STORE_REQUIRE(writer->AppendPage(latest).success);
		const auto before = ReadBytes(path);
		STORE_REQUIRE(before && before->size() == writer->FileBytes());
		const auto directory = writer->Directory();
		const auto files = root.Files();
		UInkStoreCompactResult failed;
		{
			const ScopedFaults injected({ .failFlush = true, .failDeleteTemp = true });
			failed = writer->Compact();
		}
		STORE_CHECK(!failed.success && !failed.replacementCommitted &&
			failed.reopen == UInkStoreCompactReopen::NotAttempted && failed.reopenSystemError == 0);
		STORE_CHECK(failed.systemError == ERROR_WRITE_FAULT &&
			failed.failureStage && std::string_view(failed.failureStage) == "compact.flush");
		STORE_CHECK(!writer->IsSealed() && !writer->IsTailUnconfirmed() &&
			SameDirectory(writer->Directory(), directory));
		STORE_CHECK(ReadBytes(path) == before && writer->FileBytes() == before->size());
		STORE_CHECK(ReadMatches(ReadUInkPage(path, writer->Directory(), latest.pageGuid), latest));
		STORE_REQUIRE(failed.diagnostics.size() == 2);
		STORE_CHECK(failed.diagnostics.front().code == UInkDiagnosticCode::FlushFailed &&
			failed.diagnostics.front().fieldPath == "compact.flush" &&
			failed.diagnostics.front().systemError == ERROR_WRITE_FAULT);
		STORE_CHECK(failed.diagnostics.back().code == UInkDiagnosticCode::IoError &&
			failed.diagnostics.back().fieldPath == "temp.cleanup" &&
			failed.diagnostics.back().systemError == ERROR_SHARING_VIOLATION);

		// 注入删除失败会留下临时文件，测试收尾时负责清除该夹具。
		const auto remaining = root.Files();
		STORE_REQUIRE(remaining.size() == files.size() + 1);
		const auto temporary = std::find_if(remaining.begin(), remaining.end(), [&](const std::wstring& candidate)
		{
			return candidate.starts_with(root.At(L".~")) && candidate.ends_with(L".tmp") &&
				!std::binary_search(files.begin(), files.end(), candidate);
		});
		STORE_REQUIRE(temporary != remaining.end());
		const auto parentLength = root.At(L"").size();
		STORE_CHECK(temporary->size() - parentLength <= path.size() - parentLength);
		STORE_CHECK(DeleteFileW(temporary->c_str()));
		STORE_CHECK(root.Files() == files);
	}

	void PageRangeValidation(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture;
		const auto first = fixture.Page(71, 0, 1);
		const auto second = fixture.Page(72, 1, 2);
		const auto path = root.At(L"ranges.uink");
		UInkStoreWriteResult created;
		auto writer = fixture.Create(path, first, created);
		STORE_REQUIRE(created.success && writer && !writer->Directory().pages.empty());
		STORE_REQUIRE(writer->AppendPage(second).success);
		STORE_REQUIRE(writer->Directory().pages.size() == 2);
		STORE_CHECK(!ReadUInkPage(path, writer->Directory(), Guid(73)).document);

		auto directory = writer->Directory();
		const auto range = directory.pages.find(first.pageGuid.Bytes());
		STORE_REQUIRE(range != directory.pages.end());
		const auto original = range->second;
		range->second.length = writer->FileBytes() - original.offset;
		STORE_CHECK(!ReadUInkPage(path, directory, first.pageGuid).document);
		range->second.length += 1;
		STORE_CHECK(!ReadUInkPage(path, directory, first.pageGuid).document);
		range->second.length = UInkReadLimits{}.maxTopLevelObjectBytes + 1;
		STORE_CHECK(!ReadUInkPage(path, directory, first.pageGuid).document);
		range->second = original;
		range->second.length = 0;
		STORE_CHECK(!ReadUInkPage(path, directory, first.pageGuid).document);

		UInkReadLimits limits;
		limits.maxFileBytes = 1;
		STORE_CHECK(ReadUInkStoreFile(path, limits).status == UInkReadStatus::LimitExceeded);
		STORE_CHECK(!ReadUInkPage(path, writer->Directory(), first.pageGuid, limits).document);

		const auto goodPage = EncodeUInkPage(first, false, false);
		auto prefix = EncodeUInkHeaderPrefix(fixture.header, fixture.extension);
		auto invalidCanvas = second;
		invalidCanvas.content.clear();
		auto invalidPage = EncodeUInkPage(invalidCanvas, false, false);
		STORE_REQUIRE(goodPage.status == UInkEncodeStatus::Success && prefix.status == UInkEncodeStatus::Success);
		STORE_REQUIRE(invalidPage.status == UInkEncodeStatus::Success && !invalidPage.bytes.empty());
		// 加入重复的 type 键，构造可识别为 Canvas、但整块被跳过的第二个对象。
		const unsigned mapMarker = std::to_integer<unsigned>(invalidPage.bytes.front());
		STORE_REQUIRE(mapMarker >= 0x80 && mapMarker < 0x8f);
		invalidPage.bytes.front() = static_cast<std::byte>(mapMarker + 1);
		constexpr std::array duplicateType{ std::byte{ 0xa4 }, std::byte{ 't' },
			std::byte{ 'y' }, std::byte{ 'p' }, std::byte{ 'e' }, std::byte{ 0xcd },
			std::byte{ 0 }, std::byte{ kCanvasType } };
		invalidPage.bytes.insert(invalidPage.bytes.end(), duplicateType.begin(), duplicateType.end());
		const size_t pageStart = prefix.bytes.size();
		prefix.bytes.insert(prefix.bytes.end(), goodPage.bytes.begin(), goodPage.bytes.end());
		prefix.bytes.insert(prefix.bytes.end(), invalidPage.bytes.begin(), invalidPage.bytes.end());
		// 整文件模式用来确认重复键确实会跳过该块，页段模式还须拒绝第二个 Canvas。
		const auto raw = DecodeUInkStream(prefix.bytes);
		STORE_REQUIRE(raw.document && raw.document->canvases.size() == 1);
		STORE_REQUIRE(raw.provenance.containsInvalidCompleteBlocks);
		const auto invalidPath = root.At(L"ranges-with-skipped-canvas.uink");
		STORE_REQUIRE(WriteBytes(invalidPath, prefix.bytes));
		range->second = original;
		range->second.offset = pageStart;
		range->second.length = prefix.bytes.size() - pageStart;
		const auto invalidRange = ReadUInkPage(invalidPath, directory, first.pageGuid);
		STORE_CHECK(!invalidRange.document && invalidRange.summary.outcome == UInkReadOutcome::Failed);
	}

	void PageRangeHardLimitAndOverflow(TestState& state, const TempDirectory& root)
	{
		const auto path = root.At(L"ranges-hard-limit.uink");
		constexpr uint64_t offset = 16;
		constexpr uint64_t length = kUInkStoreMaxPageBytes + 1;
		const std::vector<std::byte> bytes(static_cast<size_t>(offset + length));
		STORE_REQUIRE(WriteBytes(path, bytes));
		UInkPageDirectory directory;
		const auto pageGuid = Guid(74);
		auto& range = directory.pages[UInkPageKey(pageGuid, std::nullopt)];
		range = { offset, length };
		const auto oversized = ReadUInkPage(path, directory, pageGuid);
		STORE_CHECK(oversized.status == UInkReadStatus::LimitExceeded && !oversized.document);
		STORE_REQUIRE(oversized.diagnostics.size() == 1);
		const auto& limit = oversized.diagnostics.front();
		STORE_CHECK(limit.code == UInkDiagnosticCode::LimitExceeded &&
			limit.fieldPath == "page.bytes" && limit.byteOffset == offset);

		range = { (std::numeric_limits<uint64_t>::max)() - 3, 8 };
		const auto overflowing = ReadUInkPage(path, directory, pageGuid);
		STORE_CHECK(overflowing.status == UInkReadStatus::IoError && !overflowing.document);
		STORE_REQUIRE(overflowing.diagnostics.size() == 1);
		const auto& eof = overflowing.diagnostics.front();
		STORE_CHECK(eof.code == UInkDiagnosticCode::IoError && eof.systemError == ERROR_HANDLE_EOF &&
			eof.fieldPath == "page.range" && eof.byteOffset == range.offset);
	}

	void PageRejectsRecognizedSecondCanvas(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture;
		auto first = fixture.Page(75, 0, 1);
		auto second = fixture.Page(76, 1, 2);
		first.content.clear();
		second.content.clear();
		const auto firstPage = EncodeUInkPage(first, false, false);
		const auto secondPage = EncodeUInkPage(second, false, false);
		STORE_REQUIRE(firstPage.status == UInkEncodeStatus::Success && !firstPage.bytes.empty());
		STORE_REQUIRE(secondPage.status == UInkEncodeStatus::Success && secondPage.bytes.size() > 1);

		for (const bool truncated : { false, true })
		{
			auto prefix = EncodeUInkHeaderPrefix(fixture.header, fixture.extension);
			STORE_REQUIRE(prefix.status == UInkEncodeStatus::Success);
			const auto offset = prefix.bytes.size();
			prefix.bytes.insert(prefix.bytes.end(), firstPage.bytes.begin(), firstPage.bytes.end());
			prefix.bytes.insert(prefix.bytes.end(), secondPage.bytes.begin(), secondPage.bytes.end());
			if (truncated) prefix.bytes.pop_back();
			const auto path = root.At(truncated ? L"ranges-truncated-canvas.uink" : L"ranges-limited-canvas.uink");
			STORE_REQUIRE(WriteBytes(path, prefix.bytes));

			UInkPageDirectory directory;
			directory.context = fixture.Context(offset);
			directory.pages.emplace(UInkPageKey(first.pageGuid, first.deviceGuid), UInkPageRange{ offset, prefix.bytes.size() - offset });
			UInkReadLimits limits;
			if (!truncated) limits.maxTopLevelObjects = 1;
			const auto read = ReadUInkPage(path, directory, first.pageGuid, limits);
			STORE_CHECK(read.status == UInkReadStatus::StoppedAtCorruptTail &&
				!read.document && read.summary.outcome == UInkReadOutcome::Failed);
			STORE_CHECK(std::any_of(read.diagnostics.begin(), read.diagnostics.end(), [&](const auto& diag)
			{
				return diag.code == UInkDiagnosticCode::InvalidObjectOrder &&
					diag.fieldPath == "page.canvas" && diag.byteOffset == offset + firstPage.bytes.size();
			}));
			uint64_t canvasCount = 0;
			const auto stream = DecodeUInkStream(std::span<const std::byte>(prefix.bytes).subspan(offset),
				limits, directory.context, offset, canvasCount);
			STORE_CHECK(canvasCount == 2 && !stream.document);
		}
	}

	void CompactUpdatesContinuation(TestState& state, const TempDirectory& root)
	{
		Fixture fixture;
		fixture.extension->workspaces.front().currentPageIndex = 5;
		auto high = fixture.Page(77, 9, 1);
		high.content.pop_back();
		std::get<UInkClear>(high.content.back()).undoId = 12;
		auto empty = fixture.Page(78, 5, 2);
		empty.content.clear();
		auto low = fixture.Page(79, 0, 3);
		std::get<UInkInk>(low.content.back()).undoId = 17;
		UInkStoreWriteResult created;
		auto writer = fixture.Create(root.At(L"continuation.uink"), high, created);
		STORE_REQUIRE(created.success && writer && !writer->Directory().pages.empty());
		const auto& directory = writer->Directory();
		STORE_CHECK(directory.lastPageGuid == high.pageGuid &&
			directory.nextContentId == 2 && directory.lastUndoId == 12);
		STORE_REQUIRE(writer->AppendPage(empty).success);
		STORE_CHECK(directory.lastPageGuid == empty.pageGuid &&
			directory.nextContentId == 0 && directory.lastUndoId == 0);
		STORE_REQUIRE(writer->AppendPage(low).success);
		STORE_CHECK(directory.lastPageGuid == low.pageGuid &&
			directory.nextContentId == 3 && directory.lastUndoId == 17);
		const auto physicalTail = [&](const UInkGuid& guid)
		{
			const auto found = directory.pages.find(guid.Bytes());
			return found != directory.pages.end() &&
				found->second.offset + found->second.length == writer->FileBytes();
		};
		STORE_CHECK(physicalTail(low.pageGuid));
		STORE_REQUIRE(writer->Compact().success);
		const auto compacted = ReadUInkStoreFile(writer->Path());
		STORE_REQUIRE(compacted.status == UInkReadStatus::Complete && compacted.document &&
			compacted.document->headerExtension && compacted.document->headerExtension->workspaces.size() == 1);
		STORE_CHECK(compacted.document->headerExtension->workspaces.front().currentPageIndex ==
			fixture.extension->workspaces.front().currentPageIndex);
		STORE_CHECK(physicalTail(high.pageGuid));
		STORE_CHECK(directory.lastPageGuid == high.pageGuid &&
			directory.nextContentId == 2 && directory.lastUndoId == 12);
		const auto emptyRange = directory.pages.find(empty.pageGuid.Bytes());
		STORE_REQUIRE(emptyRange != directory.pages.end());
		STORE_CHECK(emptyRange->second.nextContentId == 0 && emptyRange->second.lastUndoId == 0);
	}

	void StreamVersionsAndFullKey(TestState& state, const TempDirectory& root)
	{
		Fixture fixture;
		auto otherWorkspace = fixture.extension->workspaces.front();
		otherWorkspace.guid = Guid(81);
		fixture.extension->workspaces.push_back(otherWorkspace);
		auto otherDevice = fixture.extension->devices.front();
		otherDevice.guid = Guid(82);
		fixture.extension->devices.push_back(otherDevice);
		fixture.header.workspaceNum = 2;
		fixture.header.deviceNum = 2;

		const auto original = fixture.Page(83, 0, 1);
		auto onWorkspace = fixture.Page(83, 1, 2);
		onWorkspace.workspaceGuid = otherWorkspace.guid;
		auto onDevice = fixture.Page(83, 3, 3);
		onDevice.deviceGuid = otherDevice.guid;
		auto onLayer = fixture.Page(83, 3, 4);
		onLayer.layerIndex = 1;
		onLayer.layerNumber = 2;
		onLayer.viewport.reset();
		onLayer.background.reset();
		onLayer.pageState.reset();
		onLayer.pageKind.reset();
		onLayer.binding.reset();
		const auto latest = fixture.Page(83, 3, 5);

		auto prefix = EncodeUInkHeaderPrefix(fixture.header, fixture.extension);
		STORE_REQUIRE(prefix.status == UInkEncodeStatus::Success);
		const std::array<const UInkCanvas*, 5> versions{ &original, &onWorkspace, &onDevice, &onLayer, &latest };
		for (const UInkCanvas* page : versions)
		{
			const auto encoded = EncodeUInkPage(*page, false, false);
			STORE_REQUIRE(encoded.status == UInkEncodeStatus::Success);
			prefix.bytes.insert(prefix.bytes.end(), encoded.bytes.begin(), encoded.bytes.end());
		}
		const auto decoded = DecodeUInkStream(prefix.bytes);
		STORE_REQUIRE(decoded.status == UInkReadStatus::Complete && decoded.document);
		STORE_REQUIRE(decoded.document->canvases.size() == 5);
		STORE_CHECK(decoded.diagnostics.empty() && !decoded.safeAppendOffset && !decoded.provenance.usedTemporaryIdentity);
		STORE_CHECK(SameCanvas(decoded.document->canvases.front(), original));
		STORE_CHECK(SameCanvas(decoded.document->canvases.back(), latest));

		const auto path = root.At(L"full-key.uink");
		STORE_REQUIRE(WriteBytes(path, prefix.bytes));
		const auto stored = ReadUInkStoreFile(path);
		STORE_REQUIRE(stored.status == UInkReadStatus::Complete && stored.document);
		STORE_REQUIRE(stored.document->canvases.size() == 4);
		const std::array<const UInkCanvas*, 4> expected{ &onWorkspace, &onDevice, &onLayer, &latest };
		for (size_t index = 0; index < expected.size(); ++index)
			STORE_CHECK(SameCanvas(stored.document->canvases[index], *expected[index]));

		auto anonymous = EncodeUInkHeaderPrefix(fixture.header, fixture.extension);
		STORE_REQUIRE(anonymous.status == UInkEncodeStatus::Success);
		std::array temporaryPages{ fixture.Page(84, 3, 6), fixture.Page(85, 3, 7) };
		constexpr std::array guidKey{ std::byte{ 0xa8 }, std::byte{ 'p' }, std::byte{ 'a' },
			std::byte{ 'g' }, std::byte{ 'e' }, std::byte{ 'G' }, std::byte{ 'u' },
			std::byte{ 'i' }, std::byte{ 'd' } };
		for (auto& page : temporaryPages)
		{
			auto encoded = EncodeUInkPage(page, false, false);
			STORE_REQUIRE(encoded.status == UInkEncodeStatus::Success);
			const auto found = std::search(encoded.bytes.begin(), encoded.bytes.end(), guidKey.begin(), guidKey.end());
			STORE_REQUIRE(found != encoded.bytes.end());
			// 将 pageGuid 改为同宽度的未知键，保留其余 Canvas 字节。
			found[guidKey.size() - 1] = std::byte{ 'x' };
			anonymous.bytes.insert(anonymous.bytes.end(), encoded.bytes.begin(), encoded.bytes.end());
			page.pageGuid = {};
			page.temporaryPage = true;
		}
		const auto anonymousPath = root.At(L"temporary-page-identities.uink");
		STORE_REQUIRE(WriteBytes(anonymousPath, anonymous.bytes));
		const auto anonymousResult = ReadUInkStoreFile(anonymousPath);
		STORE_REQUIRE(anonymousResult.document && anonymousResult.document->canvases.size() == temporaryPages.size());
		STORE_CHECK(anonymousResult.summary.outcome == UInkReadOutcome::Partial &&
			anonymousResult.provenance.usedTemporaryIdentity);
		for (size_t index = 0; index < temporaryPages.size(); ++index)
			STORE_CHECK(SameCanvas(anonymousResult.document->canvases[index], temporaryPages[index]));
	}

	void StreamPageBoundary(TestState& state, const TempDirectory&)
	{
		const Fixture fixture;
		const auto page = fixture.Page(91, 7, 1);
		auto truncatedPage = page;
		truncatedPage.content.emplace_back(UInkClear{ 3, 4 });
		const auto valid = EncodeUInkPage(page, false, false);
		const auto full = EncodeUInkPage(truncatedPage, false, false);
		const auto next = EncodeUInkPage(fixture.Page(92, 8, 2), false, false);
		STORE_REQUIRE(valid.status == UInkEncodeStatus::Success && next.status == UInkEncodeStatus::Success);
		STORE_REQUIRE(full.status == UInkEncodeStatus::Success && full.bytes.size() > valid.bytes.size() + 1);
		auto isolated = full.bytes;
		isolated.pop_back();
		auto adjacent = isolated;
		// 若读取器越过 span，后续页首字节会补齐上页最后一个 Clear 的 uint32。
		adjacent.insert(adjacent.end(), next.bytes.begin(), next.bytes.end());
		const auto context = fixture.Context(uint64_t{ 1 } << 35);
		const auto first = DecodeUInkStream(isolated, {}, &context);
		const auto bounded = DecodeUInkStream(std::span<const std::byte>(adjacent).first(isolated.size()), {}, &context);
		STORE_REQUIRE(first.status == UInkReadStatus::RecoveredTruncatedTail && first.document);
		STORE_REQUIRE(bounded.status == first.status && bounded.document);
		STORE_REQUIRE(first.document->canvases.size() == 1 && bounded.document->canvases.size() == 1);
		STORE_CHECK(SameCanvas(first.document->canvases.front(), page));
		STORE_CHECK(SameCanvas(bounded.document->canvases.front(), first.document->canvases.front()));
		STORE_CHECK(first.validPrefixLength == bounded.validPrefixLength &&
			first.failedObjectOffset == bounded.failedObjectOffset &&
			first.decodedObjectCount == bounded.decodedObjectCount &&
			first.geometryPointCount == bounded.geometryPointCount && first.modelCharge == bounded.modelCharge);
		STORE_CHECK(!first.safeAppendOffset && !bounded.safeAppendOffset &&
			first.summary.outcome == UInkReadOutcome::Partial && bounded.summary.outcome == first.summary.outcome);
		STORE_REQUIRE(first.diagnostics.size() == 1 && bounded.diagnostics.size() == first.diagnostics.size());
		const auto& a = first.diagnostics.front();
		const auto& b = bounded.diagnostics.front();
		STORE_CHECK(a.code == UInkDiagnosticCode::TruncatedTail && a.byteOffset == context.baseOffset + valid.bytes.size());
		STORE_CHECK(a.code == b.code && a.severity == b.severity && a.byteOffset == b.byteOffset &&
			a.objectIndex == b.objectIndex && a.fieldPath == b.fieldPath && a.canvasOrdinal == b.canvasOrdinal);
		const auto& count = bounded.summary.diagnosticCounts[static_cast<size_t>(a.code)];
		STORE_CHECK(count.count == 1 && count.firstByteOffset == a.byteOffset);

		// 超限字段转入恢复扫描时，同样只能扫描到 span 末尾。
		isolated = full.bytes;
		STORE_REQUIRE(isolated[valid.bytes.size()] == std::byte{ 0x83 });
		isolated[valid.bytes.size()] = std::byte{ 0x84 };
		// 测试直接构造 Clear 的 extra: {"blob": bin16(1024)}，以便制造截断载荷。
		constexpr std::array extra{ std::byte{ 0xa5 }, std::byte{ 'e' }, std::byte{ 'x' },
			std::byte{ 't' }, std::byte{ 'r' }, std::byte{ 'a' }, std::byte{ 0x81 },
			std::byte{ 0xa4 }, std::byte{ 'b' }, std::byte{ 'l' }, std::byte{ 'o' }, std::byte{ 'b' },
			std::byte{ 0xc5 }, std::byte{ 0x04 }, std::byte{ 0x00 } };
		isolated.insert(isolated.end(), extra.begin(), extra.end());
		isolated.resize(isolated.size() + 1024, std::byte{ 0x41 });
		isolated.pop_back();
		adjacent = isolated;
		adjacent.insert(adjacent.end(), next.bytes.begin(), next.bytes.end());
		UInkReadLimits limits;
		limits.maxStringOrBinaryBytes = 512;
		const auto limited = DecodeUInkStream(isolated, limits, &context);
		const auto limitedAdjacent = DecodeUInkStream(
			std::span<const std::byte>(adjacent).first(isolated.size()), limits, &context);
		STORE_REQUIRE(limited.status == UInkReadStatus::LimitExceeded && limited.document);
		STORE_REQUIRE(limitedAdjacent.status == limited.status && limitedAdjacent.document);
		STORE_REQUIRE(limited.document->canvases.size() == 1 && limitedAdjacent.document->canvases.size() == 1);
		STORE_CHECK(SameCanvas(limited.document->canvases.front(), page));
		STORE_CHECK(SameCanvas(limitedAdjacent.document->canvases.front(), page));
		STORE_CHECK(limited.failedObjectOffset == context.baseOffset + valid.bytes.size());
		STORE_CHECK(limitedAdjacent.failedObjectOffset == limited.failedObjectOffset &&
			limitedAdjacent.decodedObjectCount == limited.decodedObjectCount &&
			limitedAdjacent.validPrefixLength == limited.validPrefixLength);

		auto missingRegistry = context;
		missingRegistry.headerExtension->workspaces.front().guid = Guid(93);
		missingRegistry.headerExtension->devices.front().guid = Guid(94);
		const auto unresolved = DecodeUInkStream(valid.bytes, {}, &missingRegistry);
		STORE_REQUIRE(unresolved.document && unresolved.document->canvases.size() == 1);
		const auto& temporary = unresolved.document->canvases.front();
		STORE_CHECK(temporary.temporaryWorkspace && temporary.temporaryDevice &&
			!temporary.temporaryPage && !temporary.temporaryLayer);
		STORE_CHECK(unresolved.provenance.usedTemporaryIdentity && !unresolved.safeAppendOffset);
	}
	// C1.6b：续接内容块所用的空页身份与单个内容块。
	UInkCanvas Identity(UInkCanvas canvas)
	{
		canvas.content.clear();
		return canvas;
	}

	UInkInk ContinuationInk(uint32_t contentId, uint32_t undoId)
	{
		UInkInk ink;
		ink.contentId = contentId;
		ink.undoId = undoId;
		ink.color = { 0x445566, std::nullopt };
		ink.cap = 1;
		ink.opacity = 1.0f;
		ink.points = { { 7.0f, 8.0f, 3.0f, std::nullopt }, { 9.0f, 10.0f, 3.0f, std::nullopt } };
		return ink;
	}

	void AppendContentContinuesLastCanvas(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture;
		const UInkCanvas page = fixture.Page(61, 0, 1); // 内容 0..2，末块 undo 3
		UInkStoreWriteResult created;
		const auto path = root.At(L"append-content.uink");
		auto writer = fixture.Create(path, page, created);
		STORE_REQUIRE(created.success && writer);
		const uint64_t before = writer->FileBytes();

		const std::array<UInkContent, 1> stroke{ ContinuationInk(3, 4) };
		STORE_REQUIRE(writer->AppendContent(Identity(page), stroke).success);
		STORE_CHECK(writer->FileBytes() > before);
		STORE_CHECK(writer->Directory().nextContentId == 4 && writer->Directory().lastUndoId == 4);
		// 多部件图形：同一撤回组的连续块一次写入。
		const std::array<UInkContent, 2> group{ ContinuationInk(4, 5), ContinuationInk(5, 5) };
		STORE_REQUIRE(writer->AppendContent(Identity(page), group).success);
		const auto range = writer->Directory().pages.find(page.pageGuid.Bytes());
		STORE_REQUIRE(range != writer->Directory().pages.end());
		STORE_CHECK(range->second.offset + range->second.length == writer->FileBytes());
		STORE_CHECK(range->second.nextContentId == 6 && range->second.lastUndoId == 5 && !range->second.lastIsClear);

		UInkCanvas expected = page;
		expected.content.emplace_back(ContinuationInk(3, 4));
		expected.content.emplace_back(ContinuationInk(4, 5));
		expected.content.emplace_back(ContinuationInk(5, 5));
		const auto read = ReadUInkPage(path, writer->Directory(), page.pageGuid);
		STORE_CHECK(ReadMatches(read, expected) && read.diagnostics.empty());
		const auto full = ReadUInkStoreFile(path);
		STORE_CHECK(full.status == UInkReadStatus::Complete && full.document &&
			full.document->canvases.size() == 1 && SameCanvas(full.document->canvases.front(), expected));
		// 整页版本之后仍可继续续接，编号接新版本。
		STORE_REQUIRE(writer->AppendPage(page).success);
		STORE_CHECK(writer->AppendContent(Identity(page), stroke).success);
	}

	void AppendContentRejectsInvalidRequests(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture;
		const UInkCanvas first = fixture.Page(62, 0, 1);
		const UInkCanvas second = fixture.Page(63, 1, 1);
		UInkStoreWriteResult created;
		auto writer = fixture.Create(root.At(L"append-content-reject.uink"), first, created);
		STORE_REQUIRE(created.success && writer);
		STORE_REQUIRE(writer->AppendPage(second).success);
		const auto directory = writer->Directory();
		const uint64_t bytes = writer->FileBytes();
		const std::array<UInkContent, 1> next{ ContinuationInk(3, 4) };
		const std::array<UInkContent, 1> gap{ ContinuationInk(4, 4) };
		const std::array<UInkContent, 1> earlierUndo{ ContinuationInk(3, 2) };
		STORE_CHECK(!writer->AppendContent(Identity(first), next).success);  // 不是最后一个 Canvas
		STORE_CHECK(!writer->AppendContent(first, next).success);            // 身份带内容
		STORE_CHECK(!writer->AppendContent(Identity(second), gap).success);  // 编号缺口
		STORE_CHECK(!writer->AppendContent(Identity(second), earlierUndo).success); // 撤回组倒退
		STORE_CHECK(!writer->AppendContent(Identity(second), {}).success);   // 空请求
		// Clear 之后的块不能与 Clear 同组（SAVE-8）。
		const std::array<UInkContent, 1> clear{ UInkClear{ 3, 4 } };
		const std::array<UInkContent, 1> sameGroupAfterClear{ ContinuationInk(4, 4) };
		STORE_CHECK(SameDirectory(writer->Directory(), directory) && writer->FileBytes() == bytes);
		STORE_REQUIRE(writer->AppendContent(Identity(second), clear).success);
		STORE_CHECK(writer->Directory().lastIsClear);
		const uint64_t afterClear = writer->FileBytes();
		STORE_CHECK(!writer->AppendContent(Identity(second), sameGroupAfterClear).success);
		STORE_CHECK(writer->FileBytes() == afterClear && !writer->IsSealed());
	}

	void RelocatePageMakesLastCanvas(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture;
		const UInkCanvas first = fixture.Page(64, 0, 1);
		const UInkCanvas second = fixture.Page(65, 1, 1);
		UInkStoreWriteResult created;
		const auto path = root.At(L"relocate.uink");
		auto writer = fixture.Create(path, first, created);
		STORE_REQUIRE(created.success && writer);
		STORE_REQUIRE(writer->AppendPage(second).success);
		const auto firstRange = writer->Directory().pages.find(first.pageGuid.Bytes())->second;
		const uint64_t end = writer->FileBytes();

		// 回翻到第一页：搬到末尾成为最后一个 Canvas，旧页段计入被替代字节。
		STORE_REQUIRE(writer->RelocatePage(first.pageGuid).success);
		const auto moved = writer->Directory().pages.find(first.pageGuid.Bytes())->second;
		STORE_CHECK(writer->Directory().lastPageGuid == first.pageGuid);
		STORE_CHECK(moved.offset == end && moved.length == firstRange.length);
		STORE_CHECK(writer->FileBytes() == end + firstRange.length);
		STORE_CHECK(writer->SupersededBytes() == firstRange.length);
		STORE_CHECK(writer->Directory().nextContentId == 3 && writer->Directory().lastUndoId == 3);
		STORE_CHECK(ReadMatches(ReadUInkPage(path, writer->Directory(), first.pageGuid), first));
		// 已是最后一个时不再复制。
		STORE_REQUIRE(writer->RelocatePage(first.pageGuid).success);
		STORE_CHECK(writer->FileBytes() == end + firstRange.length);

		const std::array<UInkContent, 1> stroke{ ContinuationInk(3, 4) };
		STORE_REQUIRE(writer->AppendContent(Identity(first), stroke).success);
		UInkCanvas expected = first;
		expected.content.emplace_back(ContinuationInk(3, 4));
		const auto full = ReadUInkStoreFile(path);
		STORE_REQUIRE(full.status == UInkReadStatus::Complete && full.document && full.document->canvases.size() == 2);
		STORE_CHECK(SameCanvas(full.document->canvases[0], expected) && SameCanvas(full.document->canvases[1], second));

		// 整理按页号正序，之后最后一个 Canvas 是页号最大的页，续接旧页需要再次搬页。
		STORE_REQUIRE(writer->Compact().success);
		STORE_CHECK(writer->Directory().lastPageGuid == second.pageGuid && writer->SupersededBytes() == 0);
		STORE_CHECK(!writer->AppendContent(Identity(first), std::array<UInkContent, 1>{ ContinuationInk(4, 5) }).success);
		STORE_CHECK(ReadMatches(ReadUInkPage(path, writer->Directory(), first.pageGuid), expected));
		STORE_CHECK(!writer->RelocatePage(Guid(99)).success);
	}

	void AppendContentRollbackAndSeal(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture;
		const UInkCanvas page = fixture.Page(66, 0, 1);
		const std::array<UInkContent, 1> stroke{ ContinuationInk(3, 4) };
		{
			UInkStoreWriteResult created;
			const auto path = root.At(L"append-content-rollback.uink");
			auto writer = fixture.Create(path, page, created);
			STORE_REQUIRE(created.success && writer);
			const auto directory = writer->Directory();
			const uint64_t bytes = writer->FileBytes();
			{
				const ScopedFaults injected({ .shortWrite = true });
				STORE_CHECK(!writer->AppendContent(Identity(page), stroke).success);
			}
			STORE_CHECK(!writer->IsSealed() && SameDirectory(writer->Directory(), directory));
			const auto observed = ReadBytes(path);
			STORE_CHECK(observed && observed->size() == bytes && writer->FileBytes() == bytes);
			STORE_CHECK(writer->AppendContent(Identity(page), stroke).success);
		}
		{
			UInkStoreWriteResult created;
			auto writer = fixture.Create(root.At(L"append-content-seal.uink"), page, created);
			STORE_REQUIRE(created.success && writer);
			{
				const ScopedFaults injected({ .failFlush = true, .failTruncate = true });
				STORE_CHECK(!writer->AppendContent(Identity(page), stroke).success);
			}
			STORE_CHECK(writer->IsSealed() && writer->IsTailUnconfirmed());
			STORE_CHECK(!writer->AppendContent(Identity(page), stroke).success);
		}
	}

	void PrefixReadDropsPartialWrite(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture;
		const UInkCanvas first = fixture.Page(67, 0, 1);
		const UInkCanvas latest = fixture.Page(67, 0, 2);
		UInkStoreWriteResult created;
		const auto path = root.At(L"prefix-read.uink");
		auto writer = fixture.Create(path, first, created);
		STORE_REQUIRE(created.success && writer);
		const uint64_t pendingStart = writer->FileBytes();
		STORE_REQUIRE(writer->AppendPage(latest).success);
		const uint64_t pendingEnd = writer->FileBytes();
		writer->Close();

		// 写前登记判定未写完：截到登记起点，回退到上一个完整版本。
		const auto atStart = ReadUInkStoreFilePrefix(path, pendingStart);
		STORE_CHECK(atStart.status == UInkReadStatus::Complete && atStart.document &&
			atStart.document->canvases.size() == 1 && SameCanvas(atStart.document->canvases.front(), first));
		// 停在对象中间：整页新版本可能留下完整的 Canvas 与部分内容块，解码器无法识别（所以整页写入必须写前登记，
		// 恢复时按登记起点截断）。这里只要求不崩溃、仍得到这一页。
		const auto midObject = ReadUInkStoreFilePrefix(path, pendingStart + (pendingEnd - pendingStart) / 2);
		STORE_CHECK(midObject.document && midObject.document->canvases.size() == 1 &&
			midObject.document->canvases.front().pageGuid == first.pageGuid);
		// 长度足够时读到最新版本；超过实际长度按实际长度读。
		const auto whole = ReadUInkStoreFilePrefix(path, pendingEnd + 4096);
		STORE_CHECK(whole.status == UInkReadStatus::Complete && whole.document &&
			whole.document->canvases.size() == 1 && SameCanvas(whole.document->canvases.front(), latest));
		STORE_CHECK(ReadUInkStoreFilePrefix(root.At(L"missing.uink"), 100).status == UInkReadStatus::IoError);

		// 单块续接不登记：停在块中间时残缺块被丢弃，保留续接前的内容。
		UInkStoreWriteResult appendCreated;
		const auto appendPath = root.At(L"prefix-read-append.uink");
		auto appendWriter = fixture.Create(appendPath, first, appendCreated);
		STORE_REQUIRE(appendCreated.success && appendWriter);
		const uint64_t blockStart = appendWriter->FileBytes();
		const std::array<UInkContent, 1> stroke{ ContinuationInk(3, 4) };
		STORE_REQUIRE(appendWriter->AppendContent(Identity(first), stroke).success);
		const uint64_t blockEnd = appendWriter->FileBytes();
		appendWriter->Close();
		const auto partialBlock = ReadUInkStoreFilePrefix(appendPath, blockStart + (blockEnd - blockStart) / 2);
		STORE_CHECK(partialBlock.document && partialBlock.document->canvases.size() == 1 &&
			SameCanvas(partialBlock.document->canvases.front(), first));
	}

	// ---- 多屏 8：L2 一页多设备画布 ----

	// 两块显示器的设备表：Guid(3) 主屏、Guid(4) 副屏。
	Fixture TwoDeviceFixture()
	{
		Fixture fixture;
		UInkDevice second;
		second.guid = Guid(4);
		second.geometry = UInkDisplayDevice{ 1920, 0, 1280, 1024 };
		fixture.extension->devices.push_back(second);
		return fixture;
	}

	UInkCanvas OnDevice(UInkCanvas canvas, uint8_t device)
	{
		canvas.deviceGuid = Guid(device);
		return canvas;
	}

	UInkPageKey KeyOf(const UInkCanvas& canvas)
	{
		return UInkPageKey(canvas.pageGuid, canvas.deviceGuid);
	}

	UInkPageRange RangeOf(const UInkPagedFileWriter& writer, const UInkCanvas& canvas)
	{
		const auto found = writer.Directory().pages.find(KeyOf(canvas));
		return found == writer.Directory().pages.end() ? UInkPageRange{} : found->second;
	}

	UInkCanvas WithInk(UInkCanvas canvas, uint32_t contentId, uint32_t undoId)
	{
		canvas.content.emplace_back(ContinuationInk(contentId, undoId));
		return canvas;
	}

	// 整读结果中按设备取画布（同页各设备各一个）。
	const UInkCanvas* CanvasOn(const UInkReadResult& read, const UInkGuid& pageGuid, uint8_t device)
	{
		if (!read.document) return nullptr;
		for (const auto& canvas : read.document->canvases)
			if (canvas.pageGuid == pageGuid && canvas.deviceGuid == Guid(device)) return &canvas;
		return nullptr;
	}

	bool PrefixHas(const UInkReadResult& read, const UInkCanvas& onFirst, const UInkCanvas& onSecond)
	{
		const auto* first = CanvasOn(read, onFirst.pageGuid, 3);
		const auto* second = CanvasOn(read, onSecond.pageGuid, 4);
		return read.document && first && second && SameCanvas(*first, onFirst) && SameCanvas(*second, onSecond);
	}

	void MultiDeviceWholePageWrites(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture = TwoDeviceFixture();
		const UInkCanvas a1 = OnDevice(fixture.Page(81, 0, 1), 3);
		const UInkCanvas b1 = OnDevice(fixture.Page(81, 0, 2), 4);
		UInkStoreWriteResult created;
		const auto path = root.At(L"multi-device-pages.uink");
		auto writer = UInkPagedFileWriter::Create(path, fixture.header, fixture.extension,
			std::array{ a1, b1 }, created);
		STORE_REQUIRE(created.success && writer);
		STORE_REQUIRE(writer->Directory().pages.size() == 2);
		STORE_CHECK(writer->Directory().pages.count(a1.pageGuid.Bytes()) == 2);
		STORE_CHECK(writer->Directory().lastPageGuid == b1.pageGuid && writer->Directory().lastDeviceGuid == b1.deviceGuid);
		STORE_CHECK(RangeOf(*writer, b1).offset == RangeOf(*writer, a1).offset + RangeOf(*writer, a1).length);
		STORE_CHECK(ReadMatches(ReadUInkPage(path, writer->Directory(), KeyOf(a1)), a1));
		STORE_CHECK(ReadMatches(ReadUInkPage(path, writer->Directory(), KeyOf(b1)), b1));
		// 旧的按 pageGuid 入口：同页有多个设备画布时无法确定读或搬哪一个。
		UInkStoreReadFacts facts;
		const auto ambiguous = ReadUInkPage(path, writer->Directory(), a1.pageGuid, {}, &facts);
		STORE_CHECK(!ambiguous.document && facts.failureStage && std::string_view(facts.failureStage) == "page.device");
		STORE_CHECK(!writer->RelocatePage(a1.pageGuid).success);
		const auto created2 = ReadUInkStoreFile(path);
		STORE_REQUIRE(created2.status == UInkReadStatus::Complete && created2.document);
		STORE_CHECK(created2.document->header.pageNum == 1 && created2.document->header.deviceNum == 2);
		STORE_CHECK(PrefixHas(created2, a1, b1) && created2.document->canvases.size() == 2);

		// 一页两设备的整页新版本一次写入，同时替代两个设备画布。
		const UInkCanvas a2 = OnDevice(fixture.Page(81, 0, 3), 3);
		const UInkCanvas b2 = OnDevice(fixture.Page(81, 0, 4), 4);
		const auto aOld = RangeOf(*writer, a1);
		const auto bOld = RangeOf(*writer, b1);
		const uint64_t start = writer->FileBytes();
		STORE_REQUIRE(writer->AppendPage(std::array{ a2, b2 }).success);
		const auto aNew = RangeOf(*writer, a2);
		const auto bNew = RangeOf(*writer, b2);
		STORE_CHECK(aNew.offset == start && bNew.offset == start + aNew.length);
		STORE_CHECK(aNew.writeSequence == 2 && bNew.writeSequence == 3);
		STORE_CHECK(writer->FileBytes() == bNew.offset + bNew.length);
		STORE_CHECK(writer->SupersededBytes() == aOld.length + bOld.length);
		STORE_CHECK(writer->Directory().lastDeviceGuid == b2.deviceGuid);
		STORE_CHECK(ReadMatches(ReadUInkPage(path, writer->Directory(), KeyOf(a2)), a2));

		// 只改了副屏时单独追加副屏画布，主屏画布保持原版本（SAVE-11）。
		const UInkCanvas b3 = OnDevice(fixture.Page(81, 0, 5), 4);
		STORE_REQUIRE(writer->AppendPage(b3).success);
		STORE_CHECK(SameRange(RangeOf(*writer, a2), aNew));
		STORE_CHECK(ReadMatches(ReadUInkPage(path, writer->Directory(), KeyOf(b3)), b3));
		// 另一页只在主屏有画布：旧入口照常可用。
		const UInkCanvas c1 = OnDevice(fixture.Page(82, 1, 6), 3);
		STORE_REQUIRE(writer->AppendPage(c1).success);
		STORE_CHECK(ReadMatches(ReadUInkPage(path, writer->Directory(), c1.pageGuid), c1));

		// 拒绝：同一批重复设备、未登记设备、显式设备文件里的隐式画布；均不写盘。
		const auto directory = writer->Directory();
		const uint64_t bytes = writer->FileBytes();
		STORE_CHECK(!writer->AppendPage(std::array{ a2, a2 }).success);
		STORE_CHECK(!writer->AppendPage(OnDevice(a2, 9)).success);
		auto implicitDevice = a2;
		implicitDevice.deviceGuid.reset();
		STORE_CHECK(!writer->AppendPage(implicitDevice).success);
		STORE_CHECK(!writer->AppendPage(std::span<const UInkCanvas>{}).success);
		STORE_CHECK(SameDirectory(writer->Directory(), directory) && writer->FileBytes() == bytes);

		const auto full = ReadUInkStoreFile(path);
		STORE_REQUIRE(full.status == UInkReadStatus::Complete && full.document && full.document->canvases.size() == 3);
		STORE_CHECK(PrefixHas(full, a2, b3));
		STORE_CHECK(SameCanvas(full.document->canvases.back(), c1));

		// Create 多画布：须同页、设备不同且已登记。
		UInkStoreWriteResult rejected;
		STORE_CHECK(!UInkPagedFileWriter::Create(root.At(L"multi-device-reject.uink"), fixture.header, fixture.extension,
			std::array{ a1, OnDevice(fixture.Page(83, 0, 1), 4) }, rejected) && !rejected.success);
		STORE_CHECK(!UInkPagedFileWriter::Create(root.At(L"multi-device-reject.uink"), fixture.header, fixture.extension,
			std::array{ a1, a1 }, rejected) && !rejected.success);
		STORE_CHECK(!UInkPagedFileWriter::Create(root.At(L"multi-device-reject.uink"), fixture.header, fixture.extension,
			std::array{ a1, OnDevice(b1, 9) }, rejected) && !rejected.success);
	}

	void MultiDeviceAppendContent(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture = TwoDeviceFixture();
		const UInkCanvas a = OnDevice(fixture.Page(84, 0, 1), 3); // 内容 0..2，末块 undo 3
		const UInkCanvas b = OnDevice(fixture.Page(84, 0, 2), 4);
		UInkStoreWriteResult created;
		const auto path = root.At(L"multi-device-append.uink");
		auto writer = UInkPagedFileWriter::Create(path, fixture.header, fixture.extension, std::array{ a, b }, created);
		STORE_REQUIRE(created.success && writer);
		const auto aBefore = RangeOf(*writer, a);
		const auto bBefore = RangeOf(*writer, b);

		// 一笔跨两屏：B 位于末尾原地续接并先写，A 在同一次写入里搬到末尾再续接。
		const std::array<UInkContent, 1> piece{ ContinuationInk(3, 4) };
		const auto blockBytes = EncodeUInkContentBlocks(piece, 3, 3, false).bytes.size();
		const UInkCanvas identityA = Identity(a);
		const UInkCanvas identityB = Identity(b);
		const std::array parts{ UInkContentAppend{ &identityA, piece }, UInkContentAppend{ &identityB, piece } };
		STORE_REQUIRE(writer->AppendContent(parts).success);
		const auto aAfter = RangeOf(*writer, a);
		const auto bAfter = RangeOf(*writer, b);
		STORE_CHECK(bAfter.offset == bBefore.offset && bAfter.length == bBefore.length + blockBytes &&
			bAfter.writeSequence == bBefore.writeSequence && bAfter.nextContentId == 4 && bAfter.lastUndoId == 4);
		STORE_CHECK(aAfter.offset == bAfter.offset + bAfter.length && aAfter.length == aBefore.length + blockBytes &&
			aAfter.writeSequence == 2 && aAfter.nextContentId == 4 && aAfter.lastUndoId == 4);
		STORE_CHECK(writer->FileBytes() == aAfter.offset + aAfter.length);
		STORE_CHECK(writer->SupersededBytes() == aBefore.length);
		STORE_CHECK(writer->Directory().lastPageGuid == a.pageGuid && writer->Directory().lastDeviceGuid == a.deviceGuid);
		const UInkCanvas expectedA = WithInk(a, 3, 4);
		const UInkCanvas expectedB = WithInk(b, 3, 4);
		STORE_CHECK(ReadMatches(ReadUInkPage(path, writer->Directory(), KeyOf(a)), expectedA));
		STORE_CHECK(ReadMatches(ReadUInkPage(path, writer->Directory(), KeyOf(b)), expectedB));
		const auto full = ReadUInkStoreFile(path);
		STORE_CHECK(full.status == UInkReadStatus::Complete && full.document &&
			full.document->canvases.size() == 2 && PrefixHas(full, expectedA, expectedB));

		// 末尾的 A 可单段续接；B 不在末尾时拒绝，按键搬页后可续接。
		const std::array<UInkContent, 1> next{ ContinuationInk(4, 5) };
		STORE_CHECK(writer->AppendContent(identityA, next).success);
		STORE_CHECK(!writer->AppendContent(identityB, next).success);
		const auto bBeforeMove = RangeOf(*writer, b);
		STORE_REQUIRE(writer->RelocatePage(KeyOf(b)).success);
		STORE_CHECK(RangeOf(*writer, b).length == bBeforeMove.length && writer->Directory().lastDeviceGuid == b.deviceGuid);
		STORE_CHECK(writer->AppendContent(identityB, next).success);
		STORE_CHECK(ReadMatches(ReadUInkPage(path, writer->Directory(), KeyOf(b)), WithInk(expectedB, 4, 5)));
		STORE_CHECK(!writer->RelocatePage(UInkPageKey(a.pageGuid, Guid(9))).success);

		// 拒绝且不写盘：段的画布不在文件中（副屏还没有这一页）、重复段、身份带内容、空请求、编号缺口。
		const UInkCanvas c = OnDevice(fixture.Page(85, 1, 3), 3);
		STORE_REQUIRE(writer->AppendPage(c).success);
		const UInkCanvas identityC = Identity(c);
		const UInkCanvas identityC4 = Identity(OnDevice(c, 4));
		const auto directory = writer->Directory();
		const uint64_t bytes = writer->FileBytes();
		const std::array<UInkContent, 1> gap{ ContinuationInk(9, 9) };
		STORE_CHECK(!writer->AppendContent(std::array{ UInkContentAppend{ &identityC, piece },
			UInkContentAppend{ &identityC4, piece } }).success);
		STORE_CHECK(!writer->AppendContent(std::array{ UInkContentAppend{ &identityC, piece },
			UInkContentAppend{ &identityC, piece } }).success);
		STORE_CHECK(!writer->AppendContent(std::array{ UInkContentAppend{ &c, piece } }).success);
		STORE_CHECK(!writer->AppendContent(std::array{ UInkContentAppend{ &identityC, {} } }).success);
		STORE_CHECK(!writer->AppendContent(std::array{ UInkContentAppend{ nullptr, piece } }).success);
		STORE_CHECK(!writer->AppendContent(std::span<const UInkContentAppend>{}).success);
		STORE_CHECK(!writer->AppendContent(std::array{ UInkContentAppend{ &identityC, piece },
			UInkContentAppend{ &identityA, gap } }).success);
		STORE_CHECK(SameDirectory(writer->Directory(), directory) && writer->FileBytes() == bytes && !writer->IsSealed());
	}

	void MultiDeviceCrashRecovery(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture = TwoDeviceFixture();
		const UInkCanvas a1 = OnDevice(fixture.Page(86, 0, 1), 3);
		const UInkCanvas b1 = OnDevice(fixture.Page(86, 0, 2), 4);
		const UInkCanvas a2 = OnDevice(fixture.Page(86, 0, 3), 3);
		const UInkCanvas b2 = OnDevice(fixture.Page(86, 0, 4), 4);
		const std::array<UInkContent, 1> piece{ ContinuationInk(3, 4) };
		const UInkCanvas identityA = Identity(a2);
		const UInkCanvas identityB = Identity(b2);
		const std::array parts{ UInkContentAppend{ &identityA, piece }, UInkContentAppend{ &identityB, piece } };
		{
			UInkStoreWriteResult created;
			const auto path = root.At(L"multi-device-recovery.uink");
			auto writer = UInkPagedFileWriter::Create(path, fixture.header, fixture.extension, std::array{ a1, b1 }, created);
			STORE_REQUIRE(created.success && writer);
			// L4 在多画布写入前登记起点（FileBytes()），恢复时截到登记起点。
			const uint64_t pageStart = writer->FileBytes();
			STORE_REQUIRE(writer->AppendPage(std::array{ a2, b2 }).success);
			const uint64_t pageMiddle = RangeOf(*writer, a2).offset + RangeOf(*writer, a2).length;
			const uint64_t strokeStart = writer->FileBytes();
			STORE_REQUIRE(writer->AppendContent(parts).success);
			const uint64_t strokeMiddle = RangeOf(*writer, b2).offset + RangeOf(*writer, b2).length;
			const uint64_t strokeEnd = writer->FileBytes();
			writer->Close();

			// 整页两设备写到一半：截到登记起点，两个设备都回到上一版本。
			STORE_CHECK(PrefixHas(ReadUInkStoreFilePrefix(path, pageStart), a1, b1));
			// 不截断时停在两画布之间会得到“主屏新版、副屏旧版”，跨设备撤回组被拆开——所以必须写前登记。
			STORE_CHECK(PrefixHas(ReadUInkStoreFilePrefix(path, pageMiddle), a2, b1));
			// 跨屏一笔写到一半：截到登记起点，两段都没有。
			STORE_CHECK(PrefixHas(ReadUInkStoreFilePrefix(path, strokeStart), a2, b2));
			// 不截断时停在两段之间只剩副屏一段（半笔）。
			STORE_CHECK(PrefixHas(ReadUInkStoreFilePrefix(path, strokeMiddle), a2, WithInk(b2, 3, 4)));
			// 写完：两段都有。
			STORE_CHECK(PrefixHas(ReadUInkStoreFilePrefix(path, strokeEnd), WithInk(a2, 3, 4), WithInk(b2, 3, 4)));
		}
		{
			// 短写或 Flush 失败：多个画布一起回截，目录与文件长度不变，写入器仍可用。
			UInkStoreWriteResult created;
			const auto path = root.At(L"multi-device-rollback.uink");
			auto writer = UInkPagedFileWriter::Create(path, fixture.header, fixture.extension, std::array{ a2, b2 }, created);
			STORE_REQUIRE(created.success && writer);
			const auto directory = writer->Directory();
			const uint64_t bytes = writer->FileBytes();
			{
				const ScopedFaults injected({ .shortWrite = true });
				STORE_CHECK(!writer->AppendPage(std::array{ a1, b1 }).success);
			}
			{
				const ScopedFaults injected({ .failFlush = true });
				STORE_CHECK(!writer->AppendContent(parts).success);
			}
			{
				const ScopedFaults injected({ .shortWrite = true });
				STORE_CHECK(!writer->AppendContent(parts).success);
			}
			const auto observed = ReadBytes(path);
			STORE_CHECK(observed && observed->size() == bytes && writer->FileBytes() == bytes);
			STORE_CHECK(!writer->IsSealed() && SameDirectory(writer->Directory(), directory));
			STORE_CHECK(writer->AppendContent(parts).success);
			{
				const ScopedFaults injected({ .failFlush = true, .failTruncate = true });
				STORE_CHECK(!writer->AppendPage(std::array{ a1, b1 }).success);
			}
			STORE_CHECK(writer->IsSealed() && writer->IsTailUnconfirmed());
		}
	}

	void MultiDeviceCompact(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture = TwoDeviceFixture();
		const UInkCanvas a1 = OnDevice(fixture.Page(87, 0, 1), 3);
		const UInkCanvas b1 = OnDevice(fixture.Page(87, 0, 2), 4);
		const UInkCanvas c1 = OnDevice(fixture.Page(88, 1, 3), 4);
		const UInkCanvas a2 = OnDevice(fixture.Page(87, 0, 4), 3);
		const UInkCanvas b2 = OnDevice(fixture.Page(87, 0, 5), 4);
		UInkStoreWriteResult created;
		const auto path = root.At(L"multi-device-compact.uink");
		auto writer = UInkPagedFileWriter::Create(path, fixture.header, fixture.extension, std::array{ a1, b1 }, created);
		STORE_REQUIRE(created.success && writer);
		STORE_REQUIRE(writer->AppendPage(c1).success);
		const uint64_t replaced = RangeOf(*writer, a1).length + RangeOf(*writer, b1).length;
		STORE_REQUIRE(writer->AppendPage(std::array{ a2, b2 }).success);
		const auto before = ReadBytes(path);
		STORE_REQUIRE(before);
		const UInkPageDirectory oldDirectory = writer->Directory();
		const uint64_t superseded = writer->SupersededBytes();
		STORE_CHECK(superseded == replaced);

		const auto compacted = writer->Compact();
		STORE_REQUIRE(compacted.success && compacted.replacementCommitted);
		const auto after = ReadBytes(path);
		STORE_REQUIRE(after && after->size() == writer->FileBytes() && before->size() - after->size() == superseded);
		STORE_REQUIRE(writer->Directory().pages.size() == 3);
		// 按页号、再按写入顺序：第 0 页主屏、副屏，然后第 1 页；每个设备画布原样复制。
		const std::array order{ &a2, &b2, &c1 };
		uint64_t offset = writer->Directory().pages.find(KeyOf(a2))->second.offset;
		for (const UInkCanvas* canvas : order)
		{
			const auto oldRange = oldDirectory.pages.find(KeyOf(*canvas));
			const auto newRange = writer->Directory().pages.find(KeyOf(*canvas));
			STORE_REQUIRE(oldRange != oldDirectory.pages.end() && newRange != writer->Directory().pages.end());
			STORE_CHECK(newRange->second.offset == offset);
			STORE_CHECK(std::ranges::equal(PageBytes(*before, oldRange->second), PageBytes(*after, newRange->second)));
			STORE_CHECK(ReadMatches(ReadUInkPage(path, writer->Directory(), KeyOf(*canvas)), *canvas));
			offset += newRange->second.length;
		}
		STORE_CHECK(offset == writer->FileBytes());
		STORE_CHECK(writer->Directory().lastPageGuid == c1.pageGuid && writer->Directory().lastDeviceGuid == c1.deviceGuid);
		const auto full = ReadUInkStoreFile(path);
		STORE_REQUIRE(full.status == UInkReadStatus::Complete && full.document && full.document->headerExtension);
		// pageNum 按不同 pageGuid 计（同一页跨设备只计一次）。
		STORE_CHECK(full.document->header.pageNum == 2 && full.document->header.deviceNum == 2);
		STORE_CHECK(full.document->headerExtension->devices.size() == 2 && full.document->canvases.size() == 3);

		// 整理后照常续接：末尾 C 单段续接，A、B 跨屏一笔都要搬页。
		const std::array<UInkContent, 1> piece{ ContinuationInk(3, 4) };
		STORE_CHECK(writer->AppendContent(Identity(c1), piece).success);
		const UInkCanvas identityA = Identity(a2);
		const UInkCanvas identityB = Identity(b2);
		STORE_REQUIRE(writer->AppendContent(std::array{ UInkContentAppend{ &identityA, piece },
			UInkContentAppend{ &identityB, piece } }).success);
		STORE_CHECK(writer->Directory().lastDeviceGuid == b2.deviceGuid);
		STORE_CHECK(PrefixHas(ReadUInkStoreFile(path), WithInk(a2, 3, 4), WithInk(b2, 3, 4)));
	}

	void RewriteReplacesDeviceTable(TestState& state, const TempDirectory& root)
	{
		// 单屏文件 → 接入副屏、主屏分辨率变化：整文件重写，设备 GUID 不变，新增副屏画布。
		const Fixture single;
		Fixture two = TwoDeviceFixture();
		two.header.time = 5678;
		two.extension->devices.front().geometry = UInkDisplayDevice{ 0, 0, 3840, 2160 };
		const UInkCanvas p1 = single.Page(89, 0, 1);
		const UInkCanvas p2 = single.Page(90, 1, 2);
		const UInkCanvas p1b = OnDevice(single.Page(89, 0, 3), 4);
		const std::array<UInkContent, 1> piece{ ContinuationInk(3, 4) };
		const auto path = root.At(L"rewrite-device-table.uink");
		UInkStoreWriteResult created;
		auto writer = single.Create(path, p1, created);
		STORE_REQUIRE(created.success && writer);
		STORE_REQUIRE(writer->AppendPage(p2).success);
		STORE_REQUIRE(writer->AppendContent(Identity(p2), piece).success);
		const UInkCanvas p2Stored = WithInk(p2, 3, 4);
		const auto oldBytes = ReadBytes(path);
		const auto oldDirectory = writer->Directory();
		const size_t files = root.Files().size();
		STORE_REQUIRE(oldBytes);
		// 旧设备表下副屏画布不被接受。
		STORE_CHECK(!writer->AppendPage(p1b).success);

		STORE_REQUIRE(writer->BeginRewrite(two.header, two.extension).success);
		STORE_CHECK(writer->IsRewriting() && root.Files().size() == files + 1);
		// 进行中：原文件不接受写入与整理，但可读出未加载页。
		STORE_CHECK(!writer->AppendPage(p1).success && !writer->RelocatePage(p1.pageGuid).success);
		STORE_CHECK(!writer->AppendContent(Identity(p2), std::array<UInkContent, 1>{ ContinuationInk(4, 5) }).success);
		STORE_CHECK(!writer->Compact().success && !writer->BeginRewrite(two.header, two.extension).success);
		const auto unloaded = ReadUInkPage(path, writer->Directory(), p2.pageGuid);
		STORE_REQUIRE(ReadMatches(unloaded, p2Stored));
		STORE_REQUIRE(writer->RewriteCanvas(p1).success);
		STORE_REQUIRE(writer->RewriteCanvas(p1b).success);
		STORE_REQUIRE(writer->RewriteCanvas(unloaded.document->canvases.front()).success);
		STORE_CHECK(ReadBytes(path) == oldBytes && SameDirectory(writer->Directory(), oldDirectory));
		const auto committed = writer->CommitRewrite();
		STORE_REQUIRE(committed.success && committed.replacementCommitted &&
			committed.reopen == UInkStoreCompactReopen::Succeeded);
		STORE_CHECK(!writer->IsRewriting() && !writer->IsSealed() && writer->Path() == path);
		STORE_CHECK(writer->SupersededBytes() == 0 && root.Files().size() == files);

		// 新文件字节：新 Header（pageNum = 2 个不同页、deviceNum = 2）+ 新 Header Extension + 各画布依次编码。
		UInkHeader expectedHeader = two.header;
		expectedHeader.pageNum = 2;
		expectedHeader.deviceNum = 2;
		expectedHeader.workspaceNum = 1;
		auto expected = EncodeUInkHeaderPrefix(expectedHeader, two.extension).bytes;
		for (const UInkCanvas* canvas : { &p1, &p1b, &p2Stored })
		{
			const auto page = EncodeUInkPage(*canvas, false, false).bytes;
			expected.insert(expected.end(), page.begin(), page.end());
		}
		STORE_CHECK(ReadBytes(path) == expected);
		const auto full = ReadUInkStoreFile(path);
		STORE_REQUIRE(full.status == UInkReadStatus::Complete && full.document && full.document->headerExtension);
		STORE_CHECK(full.document->header.pageNum == 2 && full.document->header.deviceNum == 2 &&
			full.document->header.time == 5678 && full.document->headerExtension->devices.size() == 2);
		const auto* primary = std::get_if<UInkDisplayDevice>(&full.document->headerExtension->devices.front().geometry);
		STORE_CHECK(primary && primary->width == 3840 && primary->height == 2160);
		STORE_CHECK(writer->Directory().pages.size() == 3 && writer->Directory().lastPageGuid == p2.pageGuid);
		STORE_CHECK(ReadMatches(ReadUInkPage(path, writer->Directory(), KeyOf(p1b)), p1b));
		STORE_CHECK(ReadMatches(ReadUInkPage(path, writer->Directory(), p2.pageGuid), p2Stored));

		// 提交后按新设备表照常写：副屏新画布、跨屏续接、整理。
		STORE_CHECK(writer->AppendPage(OnDevice(p2, 4)).success);
		const UInkCanvas identity1 = Identity(p1);
		const UInkCanvas identity1b = Identity(p1b);
		STORE_CHECK(writer->AppendContent(std::array{ UInkContentAppend{ &identity1, piece },
			UInkContentAppend{ &identity1b, piece } }).success);
		STORE_CHECK(writer->Compact().success);
		STORE_CHECK(PrefixHas(ReadUInkStoreFile(path), WithInk(p1, 3, 4), WithInk(p1b, 3, 4)));
	}

	void RewriteFailuresKeepOriginal(TestState& state, const TempDirectory& root)
	{
		const Fixture fixture = TwoDeviceFixture();
		const UInkCanvas a = OnDevice(fixture.Page(91, 0, 1), 3);
		const UInkCanvas b = OnDevice(fixture.Page(91, 0, 2), 4);
		const auto path = root.At(L"rewrite-failures-keep.uink");
		UInkStoreWriteResult created;
		auto writer = UInkPagedFileWriter::Create(path, fixture.header, fixture.extension, std::array{ a, b }, created);
		STORE_REQUIRE(created.success && writer);
		const auto bytes = ReadBytes(path);
		const auto directory = writer->Directory();
		const size_t files = root.Files().size();
		STORE_REQUIRE(bytes);
		const auto unchanged = [&]
		{
			return !writer->IsRewriting() && ReadBytes(path) == bytes && root.Files().size() == files &&
				SameDirectory(writer->Directory(), directory);
		};

		// 放弃：删除临时文件。
		STORE_REQUIRE(writer->BeginRewrite(fixture.header, fixture.extension).success);
		STORE_REQUIRE(writer->RewriteCanvas(a).success);
		writer->AbortRewrite();
		STORE_CHECK(unchanged());
		// 任一画布不合格（未登记设备、重复画布）即放弃整次重写，之后提交无效。
		for (const UInkCanvas& invalid : { OnDevice(a, 9), a })
		{
			STORE_REQUIRE(writer->BeginRewrite(fixture.header, fixture.extension).success);
			STORE_REQUIRE(writer->RewriteCanvas(a).success);
			STORE_CHECK(!writer->RewriteCanvas(invalid).success);
			STORE_CHECK(!writer->CommitRewrite().success && unchanged());
		}
		// 没有画布不提交；未开始时 RewriteCanvas / CommitRewrite 失败。
		STORE_REQUIRE(writer->BeginRewrite(fixture.header, fixture.extension).success);
		STORE_CHECK(!writer->CommitRewrite().success && unchanged());
		STORE_CHECK(!writer->RewriteCanvas(a).success && !writer->CommitRewrite().replacementCommitted);
		// 临时文件写入失败。
		STORE_REQUIRE(writer->BeginRewrite(fixture.header, fixture.extension).success);
		{
			const ScopedFaults injected({ .shortWrite = true });
			STORE_CHECK(!writer->RewriteCanvas(a).success);
		}
		STORE_CHECK(unchanged());
		// 替换失败：原文件与目录保留，重开原文件后照常写入。
		STORE_REQUIRE(writer->BeginRewrite(fixture.header, fixture.extension).success);
		STORE_REQUIRE(writer->RewriteCanvas(a).success && writer->RewriteCanvas(b).success);
		{
			const ScopedFaults injected({ .failMove = true });
			const auto failed = writer->CommitRewrite();
			STORE_CHECK(!failed.success && !failed.replacementCommitted &&
				failed.reopen == UInkStoreCompactReopen::Succeeded);
		}
		STORE_CHECK(unchanged() && !writer->IsSealed());
		// 关闭即放弃。
		STORE_REQUIRE(writer->BeginRewrite(fixture.header, fixture.extension).success);
		STORE_REQUIRE(writer->RewriteCanvas(a).success);
		writer->Close();
		STORE_CHECK(!writer->IsRewriting() && ReadBytes(path) == bytes && root.Files().size() == files);
		STORE_CHECK(!writer->BeginRewrite(fixture.header, fixture.extension).success);

		// 替换已提交但重开失败：目录指向新文件，写入器封闭。
		const auto reopenPath = root.At(L"rewrite-reopen-failure.uink");
		auto reopenWriter = UInkPagedFileWriter::Create(reopenPath, fixture.header, fixture.extension, std::array{ a }, created);
		STORE_REQUIRE(created.success && reopenWriter);
		STORE_REQUIRE(reopenWriter->BeginRewrite(fixture.header, fixture.extension).success);
		STORE_REQUIRE(reopenWriter->RewriteCanvas(a).success && reopenWriter->RewriteCanvas(b).success);
		{
			const ScopedFaults injected({ .failReopen = true });
			const auto reopened = reopenWriter->CommitRewrite();
			STORE_CHECK(!reopened.success && reopened.replacementCommitted &&
				reopened.reopen == UInkStoreCompactReopen::Failed);
		}
		STORE_CHECK(reopenWriter->IsSealed() && reopenWriter->Directory().pages.size() == 2);
		STORE_CHECK(PrefixHas(ReadUInkStoreFile(reopenPath), a, b));
	}

	void RewriteImplicitToExplicitDevice(TestState& state, const TempDirectory& root)
	{
		// 旧隐式设备文件：重写为显式设备后，旧画布补上设备 GUID。
		const Fixture pages;
		Fixture implicitFile;
		implicitFile.extension->devices.clear();
		auto first = pages.Page(92, 0, 1);
		first.deviceGuid.reset();
		const auto path = root.At(L"rewrite-implicit-device.uink");
		UInkStoreWriteResult created;
		auto writer = implicitFile.Create(path, first, created);
		STORE_REQUIRE(created.success && writer && writer->Directory().context.usesImplicitDevice);
		STORE_CHECK(writer->Directory().pages.find(first.pageGuid.Bytes())->first.deviceGuid == std::nullopt);
		STORE_CHECK(ReadMatches(ReadUInkPage(path, writer->Directory(), UInkPageKey(first.pageGuid, std::nullopt)), first));
		// 隐式设备文件不接受带 deviceGuid 的画布。
		STORE_CHECK(!writer->AppendPage(pages.Page(92, 0, 2)).success);

		const Fixture explicitFile = TwoDeviceFixture();
		STORE_REQUIRE(writer->BeginRewrite(explicitFile.header, explicitFile.extension).success);
		STORE_CHECK(!writer->RewriteCanvas(first).success && !writer->IsRewriting()); // 显式设备表下缺 deviceGuid
		STORE_REQUIRE(writer->BeginRewrite(explicitFile.header, explicitFile.extension).success);
		const UInkCanvas migrated = OnDevice(first, 3);
		STORE_REQUIRE(writer->RewriteCanvas(migrated).success);
		STORE_REQUIRE(writer->CommitRewrite().success);
		STORE_CHECK(!writer->Directory().context.usesImplicitDevice);
		STORE_CHECK(ReadMatches(ReadUInkPage(path, writer->Directory(), KeyOf(migrated)), migrated));
		STORE_CHECK(writer->AppendPage(OnDevice(first, 4)).success);
		const auto full = ReadUInkStoreFile(path);
		STORE_CHECK(full.document && full.document->canvases.size() == 2 && full.document->header.deviceNum == 2);
	}

	void SingleDeviceBytesCanonical(TestState& state, const TempDirectory& root)
	{
		// 单设备（显式与隐式）文件经 Create / AppendPage / AppendContent / RelocatePage 后的字节，
		// 与各对象独立编码后拼接完全一致：多屏 8 不改变单设备写出的字节。
		for (const bool implicitDevice : { false, true })
		{
			const Fixture pages;
			Fixture fixture;
			if (implicitDevice) fixture.extension->devices.clear();
			auto first = pages.Page(93, 0, 1);
			auto second = pages.Page(94, 1, 2);
			if (implicitDevice)
			{
				first.deviceGuid.reset();
				second.deviceGuid.reset();
			}
			const std::array<UInkContent, 1> stroke{ ContinuationInk(3, 4) };
			const auto path = root.At(implicitDevice ? L"single-device-implicit.uink" : L"single-device-explicit.uink");
			UInkStoreWriteResult created;
			auto writer = fixture.Create(path, first, created);
			STORE_REQUIRE(created.success && writer);
			STORE_REQUIRE(writer->AppendPage(second).success);
			STORE_REQUIRE(writer->AppendContent(Identity(second), stroke).success);
			STORE_REQUIRE(writer->RelocatePage(first.pageGuid).success);
			STORE_REQUIRE(writer->AppendContent(Identity(first), stroke).success);

			UInkHeader header = fixture.header;
			header.pageNum = 1;
			header.deviceNum = 1;
			header.workspaceNum = 1;
			std::vector<std::byte> expected = EncodeUInkHeaderPrefix(header, fixture.extension).bytes;
			const auto append = [&](const std::vector<std::byte>& bytes)
			{
				expected.insert(expected.end(), bytes.begin(), bytes.end());
			};
			const auto firstBytes = EncodeUInkPage(first, false, implicitDevice).bytes;
			const auto strokeBytes = EncodeUInkContentBlocks(stroke, 3, 3, false).bytes;
			append(firstBytes);
			append(EncodeUInkPage(second, false, implicitDevice).bytes);
			append(strokeBytes);
			append(firstBytes);
			append(strokeBytes);
			STORE_CHECK(ReadBytes(path) == expected);
			STORE_CHECK(writer->Directory().pages.size() == 2 && writer->Directory().lastPageGuid == first.pageGuid &&
				writer->Directory().lastDeviceGuid == first.deviceGuid);
			STORE_CHECK(ReadMatches(ReadUInkPage(path, writer->Directory(), first.pageGuid), WithInk(first, 3, 4)));
		}
	}
	// ---- 多屏 8 复审修正 ----

	void PageIndexConsistency(TestState& state, const TempDirectory& root)
	{
		// 同一页的各设备画布共用 pageIndex：重写与多画布追加都拒绝不一致（与写入顺序无关）。
		const Fixture fixture = TwoDeviceFixture();
		const UInkCanvas a = OnDevice(fixture.Page(101, 0, 1), 3);
		const UInkCanvas b = OnDevice(fixture.Page(101, 0, 2), 4);
		const auto path = root.At(L"page-index-consistency.uink");
		UInkStoreWriteResult created;
		auto writer = UInkPagedFileWriter::Create(path, fixture.header, fixture.extension, std::array{ a, b }, created);
		STORE_REQUIRE(created.success && writer);
		const auto files = root.Files();
		const auto bytes = ReadBytes(path);
		STORE_REQUIRE(bytes);
		auto moved = b;
		moved.pageIndex = 5;
		for (const bool movedFirst : { false, true })
		{
			STORE_REQUIRE(writer->BeginRewrite(fixture.header, fixture.extension).success);
			STORE_REQUIRE(writer->RewriteCanvas(movedFirst ? moved : a).success);
			const auto conflict = writer->RewriteCanvas(movedFirst ? a : moved);
			STORE_CHECK(!conflict.success && conflict.failureStage && std::string_view(conflict.failureStage) == "canvas.pageIndex");
			STORE_CHECK(!writer->IsRewriting() && root.Files() == files && ReadBytes(path) == bytes);
		}
		// 多画布追加：批内不一致、与文件中未被替代的同页画布不一致都拒绝；整页一起改页号可以。
		auto movedA = a;
		movedA.pageIndex = 5;
		STORE_CHECK(!writer->AppendPage(std::array{ a, moved }).success);
		STORE_CHECK(!writer->AppendPage(moved).success);
		STORE_CHECK(ReadBytes(path) == bytes);
		STORE_REQUIRE(writer->AppendPage(std::array{ movedA, moved }).success);
		STORE_CHECK(RangeOf(*writer, a).pageIndex == 5 && RangeOf(*writer, b).pageIndex == 5);
	}

	void ReopenedFileIdentityVerified(TestState& state, const TempDirectory& root)
	{
		// 整理与重写替换后按路径重开：身份不符时封闭写入器并报告，替换仍算已提交。
		const Fixture fixture = TwoDeviceFixture();
		const UInkCanvas a = OnDevice(fixture.Page(102, 0, 1), 3);
		const UInkCanvas b = OnDevice(fixture.Page(102, 0, 2), 4);
		for (const bool rewrite : { false, true })
		{
			const auto path = root.At(rewrite ? L"reopen-identity-rewrite.uink" : L"reopen-identity-compact.uink");
			UInkStoreWriteResult created;
			auto writer = UInkPagedFileWriter::Create(path, fixture.header, fixture.extension, std::array{ a, b }, created);
			STORE_REQUIRE(created.success && writer);
			STORE_REQUIRE(writer->AppendPage(a).success);
			if (rewrite)
			{
				STORE_REQUIRE(writer->BeginRewrite(fixture.header, fixture.extension).success);
				STORE_REQUIRE(writer->RewriteCanvas(a).success && writer->RewriteCanvas(b).success);
			}
			UInkStoreCompactResult result;
			{
				const ScopedFaults injected({ .failReopenIdentity = true });
				result = rewrite ? writer->CommitRewrite() : writer->Compact();
			}
			STORE_CHECK(!result.success && result.replacementCommitted && result.reopen == UInkStoreCompactReopen::Failed &&
				result.reopenSystemError == ERROR_FILE_INVALID && result.failureStage &&
				std::string_view(result.failureStage) == (rewrite ? "rewrite.reopenIdentity" : "compact.reopenIdentity"));
			STORE_CHECK(writer->IsSealed() && !writer->AppendPage(a).success);
			// 替换进去的文件本身完整。
			STORE_CHECK(PrefixHas(ReadUInkStoreFile(path), a, b));
		}
		// 没有注入时身份一致，整理照常重开。
		const auto path = root.At(L"reopen-identity-ok.uink");
		UInkStoreWriteResult created;
		auto writer = UInkPagedFileWriter::Create(path, fixture.header, fixture.extension, std::array{ a, b }, created);
		STORE_REQUIRE(created.success && writer && writer->AppendPage(a).success);
		STORE_CHECK(writer->Compact().success && !writer->IsSealed() && writer->AppendPage(b).success);
	}

	void LeftoverTempRetried(TestState& state, const TempDirectory& root)
	{
		// 临时文件删不掉时写入器保留所有权：之后的放弃重写、整理与关闭时再删，仍删不掉就报告。
		const Fixture fixture;
		const UInkCanvas page = fixture.Page(103, 0, 1);
		const auto path = root.At(L"leftover-temp-retried.uink");
		UInkStoreWriteResult created;
		auto writer = fixture.Create(path, page, created);
		STORE_REQUIRE(created.success && writer && writer->AppendPage(page).success);
		const auto files = root.Files();
		{
			const ScopedFaults injected({ .failFlush = true, .failDeleteTemp = true });
			const auto failed = writer->Compact();
			STORE_CHECK(!failed.success && HasDiagnostic(failed, UInkDiagnosticCode::IoError));
			STORE_CHECK(root.Files().size() == files.size() + 1);
			// 仍被占用：放弃重写时再删失败并报告。
			const auto stillBusy = writer->AbortRewrite();
			STORE_CHECK(!stillBusy.success && stillBusy.failureStage &&
				std::string_view(stillBusy.failureStage) == "temp.cleanup" && root.Files().size() == files.size() + 1);
		}
		const auto cleaned = writer->AbortRewrite();
		STORE_CHECK(cleaned.success && cleaned.diagnostics.empty() && root.Files() == files);

		// 重写放弃时删不掉：关闭时再删。
		STORE_REQUIRE(writer->BeginRewrite(fixture.header, fixture.extension).success);
		STORE_REQUIRE(writer->RewriteCanvas(page).success);
		{
			const ScopedFaults injected({ .failDeleteTemp = true });
			const auto aborted = writer->AbortRewrite();
			STORE_CHECK(!aborted.success && !writer->IsRewriting() && root.Files().size() == files.size() + 1);
		}
		writer->Close();
		STORE_CHECK(root.Files() == files);
	}
}

int RunUInkStoreTests()
{
	constexpr std::pair<const char*, void (*)(TestState&, const TempDirectory&)> cases[] = {
		{ "AppendContentContinuesLastCanvas", AppendContentContinuesLastCanvas },
		{ "AppendContentRejectsInvalidRequests", AppendContentRejectsInvalidRequests },
		{ "RelocatePageMakesLastCanvas", RelocatePageMakesLastCanvas },
		{ "AppendContentRollbackAndSeal", AppendContentRollbackAndSeal },
		{ "PrefixReadDropsPartialWrite", PrefixReadDropsPartialWrite },
		{ "AppendReplaceCompact", AppendReplaceCompact },
		{ "PublishDoesNotOverwrite", PublishDoesNotOverwrite },
		{ "RelativeCreateSurvivesCurrentDirectoryChange", RelativeCreateSurvivesCurrentDirectoryChange },
		{ "CreateFailuresCleanTemp", CreateFailuresCleanTemp },
		{ "SnapshotPublish", SnapshotPublish },
		{ "SnapshotPublishLongPath", SnapshotPublishLongPath },
		{ "SnapshotPublishFailuresCleanTemp", SnapshotPublishFailuresCleanTemp },
		{ "SnapshotPublishValidatesFullStreamLimits", SnapshotPublishValidatesFullStreamLimits },
		{ "TempCleanupFailurePreservesWriteError", TempCleanupFailurePreservesWriteError },
		{ "AppendRollbackAndSeal", AppendRollbackAndSeal },
		{ "AppendUnconfirmedTail", AppendUnconfirmedTail },
		{ "UnreadableEncodedPageRejected", UnreadableEncodedPageRejected },
		{ "OversizedPageRejected", OversizedPageRejected },
		{ "CompactFailureBoundaries", CompactFailureBoundaries },
		{ "CompactTempCleanupFailurePreservesFlushError", CompactTempCleanupFailurePreservesFlushError },
		{ "PageRangeValidation", PageRangeValidation },
		{ "PageRangeHardLimitAndOverflow", PageRangeHardLimitAndOverflow },
		{ "PageRejectsRecognizedSecondCanvas", PageRejectsRecognizedSecondCanvas },
		{ "CompactUpdatesContinuation", CompactUpdatesContinuation },
		{ "StreamVersionsAndFullKey", StreamVersionsAndFullKey },
		{ "StreamPageBoundary", StreamPageBoundary },
		{ "MultiDeviceWholePageWrites", MultiDeviceWholePageWrites },
		{ "MultiDeviceAppendContent", MultiDeviceAppendContent },
		{ "MultiDeviceCrashRecovery", MultiDeviceCrashRecovery },
		{ "MultiDeviceCompact", MultiDeviceCompact },
		{ "RewriteReplacesDeviceTable", RewriteReplacesDeviceTable },
		{ "RewriteFailuresKeepOriginal", RewriteFailuresKeepOriginal },
		{ "RewriteImplicitToExplicitDevice", RewriteImplicitToExplicitDevice },
		{ "SingleDeviceBytesCanonical", SingleDeviceBytesCanonical },
		{ "PageIndexConsistency", PageIndexConsistency },
		{ "ReopenedFileIdentityVerified", ReopenedFileIdentityVerified },
		{ "LeftoverTempRetried", LeftoverTempRetried }
	};
	TestState setup{ "TempDirectory" };
	TempDirectory root;
	if (!setup.Check(!!root, "created unique GetTempPathW directory", __LINE__)) return setup.failures;
	int failures = 0;
	for (const auto& [name, run] : cases)
	{
		TestState state{ name };
		run(state, root);
		failures += state.failures;
	}
	setup.Check(root.Clean(), "removed temporary directory", __LINE__);
	failures += setup.failures;
	std::cout << "UInk store tests: " << failures << " failures\n";
	return failures;
}
