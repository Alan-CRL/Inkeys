#pragma once

#include <Windows.h>
#include <algorithm>
#include <array>
#include <climits>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Inkeys::UI::Setting::Search
{
	struct Text
	{
		std::string title, path, english;
		std::vector<std::string> descriptions, options, aliases, englishAliases, commonAliases;
	};

	class Matcher
	{
		// 枚举顺序仅用于同等匹配时的字段优先级。
		enum class Source { EnglishAlias, English, CommonOption, Path, Description, Option, Alias, Title };
		struct Field
		{
			std::u32string value;
			Source source;
		};
		using Row = std::vector<Field>;

		struct Score
		{
			bool phrase = false;
			std::int64_t quality = 0, priority = 0, compactness = 0, position = 0;
			auto operator<=>(const Score&) const = default;
		};

		std::vector<Row> rows;
		std::vector<std::u32string> abbreviations;
		std::string lastQuery;
		std::u32string normalizedQuery;
		std::vector<std::size_t> results;

		static std::u32string Normalize(std::string_view input)
		{
			if (input.empty() || input.size() > INT_MAX) return {};
			const int bytes = static_cast<int>(input.size());
			std::wstring wide(bytes, L'\0');
			const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, input.data(), bytes, wide.data(), bytes);
			if (!length) return {};
			wide.resize(length);

			// NFKC 统一全半角及组合字符。首次长度只是估计值，失败时保留已解码的原文。
			std::wstring buffer;
			int capacity = NormalizeString(NormalizationKC, wide.data(), length, nullptr, 0);
			while (capacity > 0)
			{
				buffer.resize(capacity);
				const int written = NormalizeString(NormalizationKC, wide.data(), length, buffer.data(), capacity);
				if (written > 0)
				{
					buffer.resize(written);
					wide.swap(buffer);
					break;
				}
				if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || written >= -capacity || written == INT_MIN) break;
				capacity = -written;
			}

			const auto lowercase = [&](wchar_t* output, int size) {
				return LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, wide.data(),
					static_cast<int>(wide.size()), output, size, nullptr, nullptr, 0);
			};
			if (const int size = lowercase(nullptr, 0); size > 0)
			{
				buffer.resize(size);
				if (lowercase(buffer.data(), size) == size) wide.swap(buffer);
			}

			// 有序跳字必须以码点为单位，不能把两个不同字符的代理项拼成一次命中。
			std::u32string result;
			result.reserve(wide.size());
			bool space = false;
			for (std::size_t i = 0; i < wide.size(); ++i)
			{
				char32_t c = wide[i];
				if (i + 1 < wide.size() && IS_SURROGATE_PAIR(c, wide[i + 1]))
					c = 0x10000 + ((c - 0xD800) << 10) + (wide[++i] - 0xDC00);
				if ((c >= U'\t' && c <= U'\r') || c == U' ' || c == 0x85 || c == 0xA0 || c == 0x1680
					|| (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F
					|| c == 0x205F || c == 0x3000)
				{
					space = !result.empty();
					continue;
				}
				if (space) result.push_back(U' ');
				space = false;
				// 土耳其语的两组 I/i 在跨语言搜索中共享同一比较字符。
				result.push_back(c == U'İ' || c == U'ı' ? U'i' : c);
			}
			return result;
		}

		static bool CommonOption(std::u32string_view value)
		{
			// Text 只有显示文案。即使仅一行使用，也识别现有语言资源中的“关闭”和“默认”。
			static constexpr std::u32string_view labels[]{
				U"关闭", U"默认", U"關閉", U"預設", U"off", U"default", U"disabled",
				U"オフ", U"既定", U"끄기", U"끔", U"기본값", U"désactivé", U"désactivée", U"par défaut",
				U"aus", U"standard", U"desactivado", U"desactivada", U"predeterminado",
				U"desativado", U"desativada", U"padrão", U"выключено", U"выкл.", U"по умолчанию",
				U"mati", U"nonaktif", U"tắt", U"mặc định", U"kapali", U"varsayilan",
				U"disattivato", U"disattivata", U"predefinito", U"wyłączone", U"wyłączona", U"domyślne",
				U"вимкнено", U"вимк.", U"за замовчуванням", U"dezactivat", U"dezactivată", U"implicit"
			};
			for (auto label : labels)
				if (label == value) return true;
			return false;
		}

		static Score Best(const Row& row, std::u32string_view word, bool phrase, bool allowGaps = false)
		{
			Score best;
			for (const auto& field : row)
			{
				const std::u32string_view value = field.value;
				if (word.size() > value.size()) continue;
				const auto priority = static_cast<std::int64_t>(field.source);
				const auto at = value.find(word);
				if (at != value.npos)
				{
					const int quality = value.size() == word.size() ? 4 : at == 0 ? 3 : 2;
					best = (std::max)(best, Score{ phrase, quality, priority, 0, -static_cast<std::int64_t>(at) });
					continue;
				}
				// 说明、路径和选项容易偶然串出短词，只接受连续命中。
				if (!allowGaps || best.quality > 1) continue;
				if (field.source != Source::Title && field.source != Source::Alias
					&& field.source != Source::English && field.source != Source::EnglishAlias) continue;

				// 正向找终点，反向收紧起点。继续检查更靠后的短窗口，避免被最早的散乱命中遮住。
				std::size_t start = 0;
				while (start <= value.size() - word.size())
				{
					std::size_t end = start;
					for (char32_t c : word)
					{
						end = value.find(c, end);
						if (end == value.npos) break;
						++end;
					}
					if (end == value.npos) break;
					start = end;
					for (std::size_t i = word.size(); i > 0; --i)
						start = value.rfind(word[i - 1], start - 1);
					const auto gaps = end - start - word.size();
					// 保留“崩溃墨迹”这类跨短语查找，舍弃过于分散的命中。
					if (gaps <= 2 * word.size())
						best = (std::max)(best, Score{ false, 1, priority,
							-static_cast<std::int64_t>(gaps), -static_cast<std::int64_t>(start) });
					if (gaps == 1) break;
					++start;
				}
			}
			return best;
		}

		struct Coverage
		{
			std::size_t count = 0, longest = 0;
			Score best;
			auto operator<=>(const Coverage&) const = default;
		};

		static Coverage Partial(const Row& row, std::u32string_view query)
		{
			// 限制粘贴长文本时的拆分成本，完整匹配与跳字匹配始终可用。
			constexpr std::size_t limit = 64;
			if (query.size() < 4 || query.size() > limit) return {};
			// 每个位置保存到这里为止的最佳覆盖。“白板”可来自分组，“快捷方式”可来自标题。
			// 只合并互不重叠的片段，重复别名或同一片段在多个字段出现不会多次计分。
			std::array<Coverage, limit + 1> prefix{};
			for (std::size_t i = 0; i < query.size(); ++i)
			{
				prefix[i + 1] = (std::max)(prefix[i + 1], prefix[i]);
				const auto rest = query.substr(i);
				if (rest.size() < 2) break;
				const auto first = rest.front();
				const bool eastAsian = (first >= 0x3040 && first <= 0x30FF) || (first >= 0x3400 && first <= 0x9FFF)
					|| (first >= 0xAC00 && first <= 0xD7A3) || (first >= 0x20000 && first <= 0x323AF);
				// 拉丁字母等不按两字符切分，避免把短缩写和普通词尾当作线索。
				const std::size_t minimum = eastAsian ? 2 : 4;
				if (rest.size() < minimum) continue;
				for (const auto& field : row)
				{
					// 说明和通用选项只参加原有整词检索，长句里的零散片段容易产生噪声。
					if (field.source == Source::Description || field.source == Source::CommonOption) continue;
					const std::u32string_view value = field.value;
					const auto start = rest.substr(0, minimum);
					for (auto at = value.find(start); at != value.npos; at = value.find(start, at + 1))
					{
						const auto end = (std::min)(rest.size(), value.size() - at);
						for (auto len = minimum; len <= end; ++len)
						{
							if (len > minimum && rest[len - 1] != value[at + len - 1]) break;
							if (!eastAsian && ((at && value[at - 1] != U' ')
								|| (at + len < value.size() && value[at + len] != U' '))) continue;
							const int quality = len == value.size() ? 4 : at == 0 ? 3 : 2;
							const Score score{ false, quality, static_cast<std::int64_t>(field.source),
								0, -static_cast<std::int64_t>(at) };
							const Coverage candidate{ prefix[i].count + len, (std::max)(prefix[i].longest, len),
								(std::max)(prefix[i].best, score) };
							prefix[i + len] = (std::max)(prefix[i + len], candidate);
						}
					}
				}
			}
			const auto& result = prefix[query.size()];
			// 不完整的结果至少需要一个有辨识度的连续片段，两个孤立的双字词不能凑数。
			if (result.count < query.size() && (result.longest < 3 || result.count * 2 < query.size())) return {};
			return result;
		}

	public:
		void Build(const std::vector<Text>& texts)
		{
			rows.clear();
			abbreviations.clear();
			rows.reserve(texts.size());
			lastQuery.clear();
			normalizedQuery.clear();
			results.clear();

			std::unordered_map<std::u32string, std::size_t> optionCounts;
			for (const auto& text : texts)
			{
				auto& row = rows.emplace_back();
				const auto add = [&](std::string_view raw, Source source) {
					auto value = Normalize(raw);
					if (value.empty()) return;
					if (source == Source::Option)
					{
						for (const auto& field : row)
							if (field.source == Source::Option && field.value == value) return;
						++optionCounts[value];
					}
					row.push_back({ std::move(value), source });
				};
				add(text.title, Source::Title);
				for (const auto& alias : text.aliases) add(alias, Source::Alias);
				for (const auto& alias : text.commonAliases)
				{
					auto value = Normalize(alias);
					if (value.empty()) continue;
					// 词表里的短缩写（如 Esc、GPU）只按连续字符找，避免串上无关英文标题。
					if (value.size() <= 4 && std::all_of(value.begin(), value.end(),
						[](char32_t c) { return (c >= U'a' && c <= U'z') || (c >= U'0' && c <= U'9'); }))
						abbreviations.push_back(value);
					row.push_back({ std::move(value), Source::Alias });
				}
				for (const auto& option : text.options) add(option, Source::Option);
				for (const auto& description : text.descriptions) add(description, Source::Description);
				add(text.path, Source::Path);
				add(text.english, Source::English);
				for (const auto& alias : text.englishAliases) add(alias, Source::EnglishAlias);
			}

			// 两处主题设置会共享深浅色选项，从三个不同目标起才按高频词降权。
			for (auto& row : rows)
				for (auto& field : row)
					if (field.source == Source::Option && (optionCounts.at(field.value) >= 3 || CommonOption(field.value)))
						field.source = Source::CommonOption;
		}

		// 返回 Build 时的原始下标。下一次重建或查询变更时替换结果。
		const std::vector<std::size_t>& Find(const std::string& utf8Query)
		{
			if (utf8Query == lastQuery) return results;
			lastQuery = utf8Query;
			auto query = Normalize(utf8Query);
			if (query == normalizedQuery) return results;
			normalizedQuery = std::move(query);
			results.clear();
			if (normalizedQuery.empty()) return results;

			struct Term { std::u32string_view word; bool allowGaps; };
			std::vector<Term> words;
			std::u32string_view remaining = normalizedQuery;
			for (;;)
			{
				const auto next = remaining.find(U' ');
				const auto word = remaining.substr(0, next);
				if (std::ranges::find(words, word, &Term::word) == words.end())
					words.push_back({ word, std::ranges::find(abbreviations, word) == abbreviations.end() });
				if (next == remaining.npos) break;
				remaining.remove_prefix(next + 1);
			}

			// 短语和逐词匹配使用相同的去重词序，重复输入不改变排序。
			std::u32string phrase;
			if (words.size() > 1)
			{
				for (const auto& term : words)
				{
					if (!phrase.empty()) phrase.push_back(U' ');
					phrase.append(term.word);
				}
			}

			// 优先完整短语。否则每个不同的词都必须命中同一目标，各词独立取最佳字段。
			struct Hit { std::size_t index; Score score; Coverage partial; };
			std::vector<Hit> hits;
			for (std::size_t i = 0; i < rows.size(); ++i)
			{
				Score score;
				if (!phrase.empty()) score = Best(rows[i], phrase, true);
				if (!score.phrase)
				{
					for (const auto& term : words)
					{
						const auto match = Best(rows[i], term.word, false, term.allowGaps);
						if (!match.quality)
						{
							score = {};
							break;
						}
						score.quality += match.quality;
						score.priority += match.priority;
						score.compactness += match.compactness;
						score.position += match.position;
					}
				}
				if (score.quality) hits.push_back({ i, score, {} });
			}

			// 有整词命中时保留全覆盖的拆分项和完整标题片段，避免插件同名项遮掉对应页面。
			if (words.size() == 1 && words.front().allowGaps && words.front().word.size() >= 4)
			{
				const auto word = words.front().word;
				const auto whole = hits.size();
				std::size_t next = 0;
				for (std::size_t i = 0; i < rows.size(); ++i)
				{
					if (next < whole && hits[next].index == i) { ++next; continue; }
					const auto partial = Partial(rows[i], word);
					const bool title = partial.best.quality == 4 && partial.best.priority == static_cast<std::int64_t>(Source::Title);
					if (partial.count && (!whole || partial.count == word.size() || title))
						hits.push_back({ i, {}, partial });
				}
			}
			std::stable_sort(hits.begin(), hits.end(), [](const Hit& left, const Hit& right) {
				if (left.score != right.score) return left.score > right.score;
				return left.partial > right.partial;
			});
			results.reserve(hits.size());
			for (const auto& hit : hits) results.push_back(hit.index);
			return results;
		}
	};
}
