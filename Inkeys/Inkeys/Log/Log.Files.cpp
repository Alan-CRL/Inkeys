#include "Log.Files.h"

#include <algorithm>
#include <climits>
#include <filesystem>
#include <system_error>
#include <utility>
#include <vector>

namespace Inkeys::Log::Files
{
	namespace
	{
		bool Digits(const std::wstring& text, std::size_t begin, std::size_t count, int& value) noexcept
		{
			value = 0;
			for (std::size_t index = begin; index < begin + count; ++index)
			{
				if (text[index] < L'0' || text[index] > L'9') return false;
				value = value * 10 + (text[index] - L'0');
			}
			return true;
		}
	}

	bool ParseFileName(const std::wstring& name, FileName& parsed) noexcept
	{
		// 不使用 std::regex，避免异常与开销。
		constexpr std::size_t baseLength = 19; // YYYY-MM-DDTHH-MM-SS
		if (name.size() < baseLength + 4) return false;
		if (name.compare(name.size() - 4, 4, L".log") != 0) return false;
		if (name[4] != L'-' || name[7] != L'-' || name[10] != L'T' || name[13] != L'-' || name[16] != L'-') return false;
		int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
		if (!Digits(name, 0, 4, year) || !Digits(name, 5, 2, month) || !Digits(name, 8, 2, day)
			|| !Digits(name, 11, 2, hour) || !Digits(name, 14, 2, minute) || !Digits(name, 17, 2, second))
			return false;
		if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 60) return false;
		std::tm local{};
		local.tm_year = year - 1900; local.tm_mon = month - 1; local.tm_mday = day;
		local.tm_hour = hour; local.tm_min = minute; local.tm_sec = second; local.tm_isdst = -1;
		const std::time_t time = std::mktime(&local);
		if (time == static_cast<std::time_t>(-1)) return false;
		parsed.time = static_cast<std::int64_t>(time);
		parsed.suffix = 0;
		const std::size_t tailBegin = baseLength, tailEnd = name.size() - 4;
		if (tailBegin == tailEnd) return true;
		if (name[tailBegin] != L'_' || tailEnd - tailBegin < 2 || tailEnd - tailBegin > 6) return false;
		int suffix = 0;
		if (!Digits(name, tailBegin + 1, tailEnd - tailBegin - 1, suffix)) return false;
		parsed.suffix = static_cast<unsigned>(suffix);
		return true;
	}

	HANDLE ReserveFile(const std::wstring& directory, const std::tm& local, DWORD access, DWORD share, std::wstring& path)
	{
		wchar_t base[32]{};
		swprintf_s(base, L"%04d-%02d-%02dT%02d-%02d-%02d", local.tm_year + 1900, local.tm_mon + 1,
			local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec);
		for (unsigned suffix = 0; suffix < 100; ++suffix)
		{
			wchar_t name[48]{};
			if (suffix == 0) swprintf_s(name, L"%s.log", base);
			else swprintf_s(name, L"%s_%u.log", base, suffix);
			std::wstring candidate = directory + L"\\" + name;
			const HANDLE file = CreateFileW(candidate.c_str(), access, share,
				nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (file != INVALID_HANDLE_VALUE)
			{
				path = std::move(candidate);
				return file;
			}
			if (GetLastError() != ERROR_FILE_EXISTS && GetLastError() != ERROR_ALREADY_EXISTS) return INVALID_HANDLE_VALUE;
		}
		return INVALID_HANDLE_VALUE;
	}

	void Clean(const std::wstring& directory, const std::wstring& currentFile, int days, int maxMegabytes,
		const std::function<void(const std::wstring& name, int error)>& failed)
	{
		if (days <= 0 && maxMegabytes <= 0) return;
		namespace fs = std::filesystem;
		struct Candidate { fs::path path; FileName key; std::uintmax_t size; };
		std::vector<Candidate> candidates;
		std::uintmax_t total = 0;
		std::error_code ec;
		for (fs::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec))
		{
			std::error_code entryError;
			if (!it->is_regular_file(entryError) || entryError) continue;
			const std::wstring name = it->path().filename().wstring();
			FileName key;
			if (!ParseFileName(name, key)) continue;
			const auto size = it->file_size(entryError);
			if (entryError) continue;
			total += size;
			if (_wcsicmp(it->path().wstring().c_str(), currentFile.c_str()) == 0) continue;
			candidates.push_back({ it->path(), key, size });
		}
		std::sort(candidates.begin(), candidates.end(), [](const Candidate& left, const Candidate& right)
			{
				return left.key.time != right.key.time ? left.key.time < right.key.time : left.key.suffix < right.key.suffix;
			});
		const std::int64_t now = static_cast<std::int64_t>(std::time(nullptr));
		const std::int64_t cutoff = days > 0 ? now - static_cast<std::int64_t>(days) * 24 * 60 * 60 : INT64_MIN;
		const std::uintmax_t limit = maxMegabytes > 0 ? static_cast<std::uintmax_t>(maxMegabytes) * 1024u * 1024u : 0;
		for (const auto& candidate : candidates)
		{
			const bool expired = candidate.key.time < cutoff;
			const bool oversize = limit != 0 && total > limit;
			// 列表按时间升序：一旦既未超期又未超限，后续文件只会更新，不必继续。
			if (!expired && !oversize) break;
			std::error_code removeError;
			if (fs::remove(candidate.path, removeError) && !removeError) total -= (std::min)(total, candidate.size);
			else if (failed) failed(candidate.path.filename().wstring(), removeError.value());
		}
	}
}
