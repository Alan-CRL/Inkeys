module;

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

module Inkeys.Plugin.Policy;

namespace Inkeys::Plugin
{
	namespace
	{
		bool IsIdCharacter(char c) noexcept
		{
			return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_';
		}

		// 主栏组件 ID 的格式：点分、每段非空、只含字母数字与 '-' '_'。内置按钮（Inkeys.Bar.Draw）、
		// 内置组件（Component.ShortcutButton.X.Y）、插件组件（插件ID.本地ID）都满足；分段数不限。
		bool IsComponentIdFormat(std::string_view id) noexcept
		{
			if (id.empty() || id.front() == '.' || id.back() == '.') return false;
			bool dotted = false;
			char previous = '\0';
			for (const char c : id)
			{
				if (c == '.')
				{
					if (previous == '.') return false;
					dotted = true;
				}
				else if (!IsIdCharacter(c)) return false;
				previous = c;
			}
			return dotted;
		}

		// 原因是不可信输入：控制字符换成空格，超长的截掉（不把一对代理项截成两半）。
		void SanitizeReason(std::wstring& text)
		{
			if (text.size() > MaxPolicyReasonLength)
			{
				text.resize(MaxPolicyReasonLength);
				if (!text.empty() && text.back() >= 0xD800 && text.back() <= 0xDBFF) text.pop_back();
			}
			for (wchar_t& c : text)
				if (c < 0x20 || c == 0x7F) c = L' ';
		}
	}

	bool IsKnownPolicyFeature(std::string_view feature) noexcept
	{
		if (feature.empty() || feature.size() > MaxPolicyFeatureLength) return false;
		if (feature == PolicyFeatureAnnotationEnter) return true;
		if (feature.substr(0, PolicyFeatureBarButtonPrefix.size()) == PolicyFeatureBarButtonPrefix)
			return IsComponentIdFormat(feature.substr(PolicyFeatureBarButtonPrefix.size()));
		return false;
	}

	PolicyResult PolicyCenter::Deny(std::string_view pluginId, std::string_view feature, std::wstring reason, std::uint64_t* token)
	{
		if (token) *token = 0;
		if (pluginId.empty()) return PolicyResult::InvalidArgument;
		if (!IsKnownPolicyFeature(feature)) return PolicyResult::UnknownFeature;
		SanitizeReason(reason);
		if (reason.empty()) return PolicyResult::InvalidArgument;
		PolicyEntry entry;
		entry.pluginId = std::string(pluginId);
		entry.feature = std::string(feature);
		entry.reason = std::move(reason);
		{
			std::scoped_lock lock(mutex_);
			const auto owned = std::count_if(entries_.begin(), entries_.end(),
				[&](const PolicyEntry& existing) { return existing.pluginId == entry.pluginId; });
			if (static_cast<std::size_t>(owned) >= MaxPolicyTokensPerPlugin) return PolicyResult::LimitReached;
			entry.token = nextToken_++;
			if (token) *token = entry.token;
			entries_.push_back(std::move(entry));
			PublishLocked();
		}
		NotifyChanged();
		return PolicyResult::Ok;
	}

	bool PolicyCenter::Revoke(std::uint64_t token)
	{
		if (token == 0) return false;
		{
			std::scoped_lock lock(mutex_);
			const auto found = std::find_if(entries_.begin(), entries_.end(),
				[token](const PolicyEntry& entry) { return entry.token == token; });
			if (found == entries_.end()) return false;
			entries_.erase(found);
			PublishLocked();
		}
		NotifyChanged();
		return true;
	}

	std::size_t PolicyCenter::RemovePlugin(std::string_view pluginId)
	{
		std::size_t removed = 0;
		{
			std::scoped_lock lock(mutex_);
			removed = std::erase_if(entries_, [pluginId](const PolicyEntry& entry) { return entry.pluginId == pluginId; });
			if (removed != 0) PublishLocked();
		}
		if (removed != 0) NotifyChanged();
		return removed;
	}

	std::vector<PolicyEntry> PolicyCenter::Snapshot() const
	{
		std::scoped_lock lock(mutex_);
		return entries_;
	}

	bool PolicyCenter::IsDenied(std::string_view feature) const
	{
		std::scoped_lock lock(mutex_);
		return std::any_of(entries_.begin(), entries_.end(), [feature](const PolicyEntry& entry) { return entry.feature == feature; });
	}

	std::shared_ptr<const std::unordered_set<std::string>> PolicyCenter::DeniedBarButtons() const
	{
		std::scoped_lock lock(mutex_);
		return deniedBarButtons_;
	}

	bool PolicyCenter::AnnotationEntryDenied() const noexcept
	{
		return annotationEntryDenied_.load(std::memory_order_acquire);
	}

	std::uint64_t PolicyCenter::Revision() const noexcept
	{
		return revision_.load(std::memory_order_acquire);
	}

	void PolicyCenter::PublishLocked()
	{
		// 派生数据整份重建再换指针：界面线程手里的旧集合不受影响。条目数有上限，重建很便宜。
		auto buttons = std::make_shared<std::unordered_set<std::string>>();
		bool annotation = false;
		for (const PolicyEntry& entry : entries_)
		{
			if (entry.feature == PolicyFeatureAnnotationEnter) annotation = true;
			else buttons->insert(entry.feature.substr(PolicyFeatureBarButtonPrefix.size()));
		}
		deniedBarButtons_ = std::move(buttons);
		// 标志先于修订号发布：看到新修订号的一方一定也看到新标志。
		annotationEntryDenied_.store(annotation, std::memory_order_release);
		revision_.fetch_add(1, std::memory_order_acq_rel);
	}

	void PolicyCenter::SetChangeListener(std::function<void()> listener)
	{
		std::shared_ptr<const std::function<void()>> next;
		if (listener) next = std::make_shared<const std::function<void()>>(std::move(listener));
		{
			std::scoped_lock lock(mutex_);
			listener_.swap(next);
		}
		// 换下来的那一个（现在在 next 里）在锁外析构。
	}

	void PolicyCenter::NotifyChanged() const
	{
		std::shared_ptr<const std::function<void()>> listener;
		{
			std::scoped_lock lock(mutex_);
			listener = listener_;
		}
		// 通知在锁外调用。
		if (listener) (*listener)();
	}

	PolicyCenter& GlobalPolicyCenter() noexcept
	{
		static PolicyCenter* const center = new PolicyCenter();
		return *center;
	}
}
