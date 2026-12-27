module;

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

module Inkeys.Plugin.BarCatalog;

import Inkeys.Plugin.Manifest;
import Inkeys.Plugin.Catalog;

namespace Inkeys::Plugin
{
	namespace
	{
		namespace fs = std::filesystem;

		bool IsAlphaNumeric(char c) noexcept
		{
			return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
		}

		// 文字进目录之前的清理：控制字符换成空格，超长的截掉（不把一对代理项截成两半）。
		void SanitizeText(std::wstring& text, std::size_t maxLength)
		{
			if (text.size() > maxLength)
			{
				text.resize(maxLength);
				if (!text.empty() && text.back() >= 0xD800 && text.back() <= 0xDBFF) text.pop_back();
			}
			for (wchar_t& c : text)
				if (c < 0x20 || c == 0x7F) c = L' ';
		}

		bool IsCompleteIcon(const BarIcon& icon) noexcept
		{
			// 二选一：与 kind 对应的那份数据必须有内容，另一份必须为空。
			if (icon.kind == BarIconKind::Svg) return icon.svg && !icon.svg->empty() && !icon.png;
			return icon.png && !icon.png->empty() && !icon.svg;
		}

		char Lower(char c) noexcept
		{
			return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
		}

		// 扩展名（含点）是否等于给定的小写扩展名，不区分大小写。
		bool HasExtension(std::string_view path, std::string_view extension) noexcept
		{
			if (path.size() <= extension.size()) return false;
			const std::string_view tail = path.substr(path.size() - extension.size());
			for (std::size_t index = 0; index < extension.size(); ++index)
				if (Lower(tail[index]) != extension[index]) return false;
			return true;
		}

		BarIconResult IconFailure(BarIconError error)
		{
			BarIconResult result;
			result.error = error;
			return result;
		}

		// 读整个文件，最多 limit 字节；文件比 limit 大时返回空并把 tooLarge 置真。
		std::optional<std::string> ReadWholeFile(const fs::path& file, std::size_t limit, bool& tooLarge)
		{
			tooLarge = false;
			std::ifstream stream(file, std::ios::binary);
			if (!stream) return std::nullopt;
			// 多读一个字节：文件在检查大小之后又变大时，靠它发现超限。
			std::string bytes(limit + 1, '\0');
			stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
			if (stream.bad()) return std::nullopt;
			const auto count = static_cast<std::size_t>(stream.gcount());
			if (count > limit) { tooLarge = true; return std::nullopt; }
			bytes.resize(count);
			return bytes;
		}

		bool IsValidUtf8(std::string_view text) noexcept
		{
			if (text.empty()) return true;
			return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0) > 0;
		}

		BarIconResult ParseSvg(std::string bytes)
		{
			if (bytes.size() >= 3 && bytes.compare(0, 3, "\xEF\xBB\xBF") == 0) bytes.erase(0, 3);
			// 必须是文本：不含 0 字节、是合法的 UTF-8、看得到 svg 根元素。真正的解析留给界面一侧的光栅化。
			if (bytes.empty() || bytes.find('\0') != std::string::npos || !IsValidUtf8(bytes)
				|| bytes.find("<svg") == std::string::npos) return IconFailure(BarIconError::InvalidContent);
			BarIconResult result;
			result.icon.emplace();
			result.icon->kind = BarIconKind::Svg;
			result.icon->svg = std::make_shared<const std::string>(std::move(bytes));
			return result;
		}

		std::uint32_t ReadBigEndian32(const std::string& bytes, std::size_t offset) noexcept
		{
			return (static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[offset])) << 24)
				| (static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[offset + 1])) << 16)
				| (static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[offset + 2])) << 8)
				| static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[offset + 3]));
		}

		BarIconResult ParsePng(const std::string& bytes)
		{
			// 文件头 8 字节；紧跟的第一个块必须是 IHDR：长度 13、类型、宽、高……
			static constexpr unsigned char Signature[8]{ 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
			constexpr std::size_t HeaderBytes = 8 + 4 + 4 + 13 + 4; // 文件头 + 块长度 + 块类型 + IHDR 数据 + 校验
			if (bytes.size() < HeaderBytes) return IconFailure(BarIconError::InvalidContent);
			for (std::size_t index = 0; index < sizeof(Signature); ++index)
				if (static_cast<unsigned char>(bytes[index]) != Signature[index]) return IconFailure(BarIconError::InvalidContent);
			if (ReadBigEndian32(bytes, 8) != 13 || bytes.compare(12, 4, "IHDR") != 0) return IconFailure(BarIconError::InvalidContent);
			const std::uint32_t width = ReadBigEndian32(bytes, 16);
			const std::uint32_t height = ReadBigEndian32(bytes, 20);
			if (width == 0 || height == 0) return IconFailure(BarIconError::InvalidContent);
			if (width > MaxBarPngEdge || height > MaxBarPngEdge) return IconFailure(BarIconError::TooLarge);
			BarIconResult result;
			result.icon.emplace();
			result.icon->kind = BarIconKind::Png;
			result.icon->png = std::make_shared<const std::vector<std::uint8_t>>(bytes.begin(), bytes.end());
			result.icon->width = width;
			result.icon->height = height;
			return result;
		}
	}

	bool IsValidBarLocalId(std::string_view localId) noexcept
	{
		if (localId.empty() || localId.size() > MaxBarLocalIdLength) return false;
		for (const char c : localId)
			if (!IsAlphaNumeric(c) && c != '-' && c != '_') return false;
		return true;
	}

	std::string MakeBarComponentId(std::string_view pluginId, std::string_view localId)
	{
		std::string id;
		id.reserve(pluginId.size() + 1 + localId.size());
		id.append(pluginId).append(1, '.').append(localId);
		return id;
	}

	BarComponentCatalog::Entry* BarComponentCatalog::FindLocked(std::string_view id, std::uint64_t token)
	{
		for (Entry& entry : entries_)
			if (entry.component.id == id) return token == 0 || entry.component.token == token ? &entry : nullptr;
		return nullptr;
	}

	BarCatalogResult BarComponentCatalog::Register(BarRegistration registration, std::uint64_t* token)
	{
		if (token) *token = 0;
		if (!IsValidPluginId(registration.pluginId) || !IsValidBarLocalId(registration.localId)) return BarCatalogResult::InvalidArgument;
		SanitizeText(registration.title, MaxBarTitleLength);
		SanitizeText(registration.label, MaxBarLabelLength);
		SanitizeText(registration.description, MaxBarDescriptionLength);
		if (registration.title.empty() || !IsCompleteIcon(registration.icon)) return BarCatalogResult::InvalidArgument;

		// 需要分配内存的准备工作都放在锁外。
		Entry entry;
		entry.component.id = MakeBarComponentId(registration.pluginId, registration.localId);
		entry.component.pluginId = std::move(registration.pluginId);
		entry.component.title = std::move(registration.title);
		entry.component.label = registration.label;
		entry.component.description = std::move(registration.description);
		entry.component.icon = std::move(registration.icon);
		entry.registeredLabel = std::move(registration.label);
		if (registration.click) entry.click = std::make_shared<const BarClickHandler>(std::move(registration.click));

		{
			std::scoped_lock lock(mutex_);
			std::size_t owned = 0;
			for (const Entry& existing : entries_)
			{
				if (existing.component.id == entry.component.id) return BarCatalogResult::AlreadyExists;
				if (existing.component.pluginId == entry.component.pluginId) ++owned;
			}
			if (owned >= MaxBarComponentsPerPlugin) return BarCatalogResult::LimitReached;
			entry.component.token = nextToken_++;
			if (token) *token = entry.component.token;
			entries_.push_back(std::move(entry));
			structureRevision_.fetch_add(1, std::memory_order_release);
		}
		NotifyChanged();
		return BarCatalogResult::Ok;
	}

	bool BarComponentCatalog::Remove(std::string_view id, std::uint64_t token)
	{
		// 被移除的那一项拿到锁外再析构：点击处理函数里捕获的对象不在锁内释放。
		Entry removed;
		{
			std::scoped_lock lock(mutex_);
			Entry* entry = FindLocked(id, token);
			if (!entry) return false;
			removed = std::move(*entry);
			entries_.erase(entries_.begin() + (entry - entries_.data()));
			structureRevision_.fetch_add(1, std::memory_order_release);
		}
		NotifyChanged();
		return true;
	}

	std::size_t BarComponentCatalog::RemovePlugin(std::string_view pluginId)
	{
		std::vector<Entry> removed; // 同上：锁外析构
		{
			std::scoped_lock lock(mutex_);
			for (auto entry = entries_.begin(); entry != entries_.end();)
			{
				if (entry->component.pluginId != pluginId) { ++entry; continue; }
				removed.push_back(std::move(*entry));
				entry = entries_.erase(entry);
			}
			if (!removed.empty()) structureRevision_.fetch_add(1, std::memory_order_release);
		}
		if (!removed.empty()) NotifyChanged();
		return removed.size();
	}

	BarCatalogResult BarComponentCatalog::SetEnabled(std::string_view id, bool enabled, std::uint64_t token)
	{
		bool changed = false;
		{
			std::scoped_lock lock(mutex_);
			Entry* entry = FindLocked(id, token);
			if (!entry) return BarCatalogResult::NotFound;
			if (entry->component.enabled != enabled)
			{
				entry->component.enabled = enabled;
				stateRevision_.fetch_add(1, std::memory_order_release);
				changed = true;
			}
		}
		if (changed) NotifyChanged();
		return BarCatalogResult::Ok;
	}

	BarCatalogResult BarComponentCatalog::SetSelected(std::string_view id, bool selected, std::uint64_t token)
	{
		bool changed = false;
		{
			std::scoped_lock lock(mutex_);
			Entry* entry = FindLocked(id, token);
			if (!entry) return BarCatalogResult::NotFound;
			if (entry->component.selected != selected)
			{
				entry->component.selected = selected;
				stateRevision_.fetch_add(1, std::memory_order_release);
				changed = true;
			}
		}
		if (changed) NotifyChanged();
		return BarCatalogResult::Ok;
	}

	BarCatalogResult BarComponentCatalog::SetLabel(std::string_view id, const std::wstring* label, std::uint64_t token)
	{
		std::wstring next;
		if (label)
		{
			next = *label;
			SanitizeText(next, MaxBarLabelLength);
		}
		bool changed = false;
		{
			std::scoped_lock lock(mutex_);
			Entry* entry = FindLocked(id, token);
			if (!entry) return BarCatalogResult::NotFound;
			if (!label) next = entry->registeredLabel;
			if (entry->component.label != next)
			{
				entry->component.label = std::move(next);
				stateRevision_.fetch_add(1, std::memory_order_release);
				changed = true;
			}
		}
		if (changed) NotifyChanged();
		return BarCatalogResult::Ok;
	}

	std::vector<BarComponent> BarComponentCatalog::Snapshot() const
	{
		std::vector<BarComponent> result;
		std::scoped_lock lock(mutex_);
		result.reserve(entries_.size());
		for (const Entry& entry : entries_) result.push_back(entry.component);
		return result;
	}

	std::optional<BarComponent> BarComponentCatalog::Find(std::string_view id) const
	{
		std::scoped_lock lock(mutex_);
		for (const Entry& entry : entries_)
			if (entry.component.id == id) return entry.component;
		return std::nullopt;
	}

	std::uint64_t BarComponentCatalog::StructureRevision() const noexcept
	{
		return structureRevision_.load(std::memory_order_acquire);
	}

	std::uint64_t BarComponentCatalog::StateRevision() const noexcept
	{
		return stateRevision_.load(std::memory_order_acquire);
	}

	bool BarComponentCatalog::Click(std::string_view id, std::uint32_t environment) const
	{
		std::shared_ptr<const BarClickHandler> handler;
		{
			std::scoped_lock lock(mutex_);
			const auto entry = std::find_if(entries_.begin(), entries_.end(),
				[id](const Entry& candidate) { return candidate.component.id == id; });
			// 禁用的组件不产生点击：界面上它本来就点不到，这里再挡一次迟到的点击。
			if (entry == entries_.end() || !entry->component.enabled) return false;
			handler = entry->click;
		}
		// 处理函数在锁外调用。
		if (handler && *handler) (*handler)(environment);
		return true;
	}

	void BarComponentCatalog::SetChangeListener(std::function<void()> listener)
	{
		std::shared_ptr<const std::function<void()>> next;
		if (listener) next = std::make_shared<const std::function<void()>>(std::move(listener));
		// 换下来的那一个拿到锁外再析构。
		std::scoped_lock lock(mutex_);
		listener_.swap(next);
	}

	void BarComponentCatalog::NotifyChanged() const
	{
		std::shared_ptr<const std::function<void()>> listener;
		{
			std::scoped_lock lock(mutex_);
			listener = listener_;
		}
		// 通知在锁外调用。
		if (listener) (*listener)();
	}

	BarComponentCatalog& GlobalBarCatalog() noexcept
	{
		static BarComponentCatalog* const catalog = new BarComponentCatalog();
		return *catalog;
	}

	BarIconResult ReadBarIconFile(const fs::path& pluginDirectory, std::string_view relativePathUtf8)
	{
		if (!IsSafeRelativePath(relativePathUtf8)) return IconFailure(BarIconError::UnsafePath);
		const bool svg = HasExtension(relativePathUtf8, ".svg");
		if (!svg && !HasExtension(relativePathUtf8, ".png")) return IconFailure(BarIconError::UnsupportedType);

		// 路径是 UTF-8；直接用窄字符串构造 path 会按本地代码页解释，这里显式按 UTF-8 转换。
		const fs::path relative(std::u8string(relativePathUtf8.begin(), relativePathUtf8.end()));
		// 逐级检查插件目录之内的每一段：出现符号链接或目录联接就拒绝，免得图标路径被引到插件目录之外。
		// 插件目录本身不查（开发加载时它可以是联接）。
		const ContainedPath contained = CheckContainedPath(pluginDirectory, relative, fs::file_type::regular);
		if (contained == ContainedPath::ReparsePoint) return IconFailure(BarIconError::ReparsePoint);
		if (contained != ContainedPath::Ok) return IconFailure(BarIconError::NotFound);
		const fs::path current = pluginDirectory / relative;

		const std::size_t limit = svg ? MaxBarSvgBytes : MaxBarPngBytes;
		std::error_code error;
		const auto size = fs::file_size(current, error);
		if (error) return IconFailure(BarIconError::ReadFailed);
		if (size > limit) return IconFailure(BarIconError::TooLarge);
		bool tooLarge = false;
		auto bytes = ReadWholeFile(current, limit, tooLarge);
		if (!bytes) return IconFailure(tooLarge ? BarIconError::TooLarge : BarIconError::ReadFailed);
		return svg ? ParseSvg(std::move(*bytes)) : ParsePng(*bytes);
	}

	BarIconResult ParseBarIconData(std::string_view relativePathUtf8, std::string bytes)
	{
		// 与读文件相同的路径、类型、大小与内容校验，只是不碰文件系统。
		if (!IsSafeRelativePath(relativePathUtf8)) return IconFailure(BarIconError::UnsafePath);
		const bool svg = HasExtension(relativePathUtf8, ".svg");
		if (!svg && !HasExtension(relativePathUtf8, ".png")) return IconFailure(BarIconError::UnsupportedType);
		if (bytes.size() > (svg ? MaxBarSvgBytes : MaxBarPngBytes)) return IconFailure(BarIconError::TooLarge);
		return svg ? ParseSvg(std::move(bytes)) : ParsePng(bytes);
	}
}
