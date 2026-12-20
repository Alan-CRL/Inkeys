module;

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module Inkeys.Plugin.Guard;

import Inkeys.Plugin.Manifest;

namespace Inkeys::Plugin
{
	namespace
	{
		constexpr std::size_t MaxDetailLength = 200;

		// 详情只用于展示：去掉会破坏单行格式的字符，并限制长度。
		std::string SanitizeDetail(std::string_view detail)
		{
			std::string result(detail.substr(0, MaxDetailLength));
			for (char& c : result)
				if (c == '|' || c == '\n' || c == '\r' || static_cast<unsigned char>(c) < 0x20) c = ' ';
			return result;
		}

		bool IsKnownReason(int value) noexcept
		{
			return value >= static_cast<int>(DisableReason::CrashedDuringLoad)
				&& value <= static_cast<int>(DisableReason::StartupFailed);
		}
	}

	std::string EncodeDisableRecord(const DisableRecord& record)
	{
		return record.id + "|" + std::to_string(static_cast<int>(record.reason)) + "|" + SanitizeDetail(record.detail);
	}

	std::optional<DisableRecord> DecodeDisableRecord(std::string_view text)
	{
		const std::size_t first = text.find('|');
		if (first == std::string_view::npos) return std::nullopt;
		const std::size_t second = text.find('|', first + 1);
		if (second == std::string_view::npos) return std::nullopt;

		DisableRecord record;
		record.id = std::string(text.substr(0, first));
		if (!IsValidPluginId(record.id)) return std::nullopt;

		const std::string_view number = text.substr(first + 1, second - first - 1);
		if (number.empty() || number.size() > 3) return std::nullopt;
		int value = 0;
		for (const char c : number)
		{
			if (c < '0' || c > '9') return std::nullopt;
			value = value * 10 + (c - '0');
		}
		// 不认识的原因编号（来自更新的版本）按“运行期出错”展示，记录本身保留。
		record.reason = IsKnownReason(value) ? static_cast<DisableReason>(value) : DisableReason::FaultIsolated;
		record.detail = std::string(text.substr(second + 1));
		return record;
	}

	bool ApplyAutoDisable(std::vector<std::string>& enabledIds, std::vector<std::string>& records,
		const DisableRecord& record)
	{
		bool changed = false;
		const auto removed = std::remove(enabledIds.begin(), enabledIds.end(), record.id);
		if (removed != enabledIds.end()) { enabledIds.erase(removed, enabledIds.end()); changed = true; }

		const std::string encoded = EncodeDisableRecord(record);
		for (std::string& existing : records)
		{
			const auto decoded = DecodeDisableRecord(existing);
			if (!decoded || decoded->id != record.id) continue;
			if (existing != encoded) { existing = encoded; changed = true; }
			return changed;
		}
		records.push_back(encoded);
		return true;
	}

	bool ClearDisableRecord(std::vector<std::string>& records, std::string_view id)
	{
		const auto removed = std::remove_if(records.begin(), records.end(), [id](const std::string& text)
		{
			const auto decoded = DecodeDisableRecord(text);
			return decoded && decoded->id == id;
		});
		if (removed == records.end()) return false;
		records.erase(removed, records.end());
		return true;
	}

	std::optional<DisableRecord> FindDisableRecord(const std::vector<std::string>& records, std::string_view id)
	{
		for (const std::string& text : records)
			if (auto decoded = DecodeDisableRecord(text); decoded && decoded->id == id) return decoded;
		return std::nullopt;
	}

	GuardDecision EvaluateGuard(const GuardInputs& inputs)
	{
		GuardDecision decision;
		// 上次会话异常结束时正在执行回调的插件：进程在它的代码里没了（快速失败、被强制结束或卡死后被结束）。
		for (const std::string& id : inputs.interruptedIds)
		{
			if (!IsValidPluginId(id)) continue;
			const bool seen = std::any_of(decision.disable.begin(), decision.disable.end(),
				[&id](const DisableRecord& record) { return record.id == id; });
			if (!seen) decision.disable.push_back({ id, DisableReason::CrashedDuringLoad, {} });
		}
		// 崩溃处理器留下的归因记录。与上一条是同一个插件时只记一次，并以归因记录的详情为准。
		if (inputs.faultPluginId && IsValidPluginId(*inputs.faultPluginId))
		{
			const auto same = std::find_if(decision.disable.begin(), decision.disable.end(),
				[&](const DisableRecord& record) { return record.id == *inputs.faultPluginId; });
			if (same == decision.disable.end())
				decision.disable.push_back({ *inputs.faultPluginId, DisableReason::CrashAttributed, inputs.faultDetail });
			else
				*same = { *inputs.faultPluginId, DisableReason::CrashAttributed, inputs.faultDetail };
		}

		if (inputs.safeMode) decision.skip = SkipReason::SafeMode;
		// 崩溃重启却找不到责任插件：可能是插件写坏了内存后在别处出的错，本次先全部不加载。
		else if (inputs.crashRestart && decision.disable.empty()) decision.skip = SkipReason::UnattributedCrash;
		return decision;
	}
}
