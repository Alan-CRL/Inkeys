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
		bool landing = false; // 页面或插件入口，同等匹配时优先于内部设置。
	};

	using Synonyms = std::vector<std::vector<std::string>>;

	struct Highlight
	{
		std::vector<int> title; // UTF-8 字节区间，按 [起点, 终点) 成对保存。
		std::string hint;
	};

	class Matcher
	{
		// 枚举顺序仅用于同等匹配时的字段优先级。
		enum class Source { EnglishAlias, English, CommonOption, Path, Description, Option, Alias, Title };
		struct Field
		{
			std::u32string value;
			Source source;
			std::string label; // 保留别名、选项等原始写法，供仅命中辅助字段的结果显示。
		};
		struct Row
		{
			std::vector<Field> fields;
			std::vector<int> titleEnds;
			bool landing = false;
		};

		struct Score
		{
			bool phrase = false;
			std::int64_t quality = 0, priority = 0, compactness = 0, position = 0;
			auto operator<=>(const Score&) const = default;
		};

		std::vector<Row> rows;
		std::vector<std::u32string> abbreviations;
		std::unordered_map<std::u32string, std::vector<std::size_t>> shortcuts;
		std::string lastQuery;
		std::u32string normalizedQuery;
		std::vector<std::size_t> results;
		std::vector<Highlight> highlights;
		std::vector<std::vector<std::u32string>> synonyms;

		static bool Digit(char32_t c) { return c >= U'0' && c <= U'9'; }
		static bool Latin(char32_t c) { return c >= U'a' && c <= U'z'; }
		static bool EastAsian(char32_t c)
		{
			return (c >= 0x3040 && c <= 0x30FF) || (c >= 0x3400 && c <= 0x9FFF)
				|| (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0x20000 && c <= 0x323AF);
		}

		static int Script(char32_t c)
		{
			if (Digit(c)) return 1;
			if (EastAsian(c)) return 2;
			if (Latin(c) || (c >= 0xC0 && c <= 0x24F) || (c >= 0x1E00 && c <= 0x1EFF)) return 3;
			if (c >= 0x0400 && c <= 0x052F) return 4;
			return 0;
		}

		// 只在数字后识别单位。把数值和单位作为一个词，不能拿另一个选项里的数字拼出帧率。
		static std::u32string_view Unit(std::u32string_view word)
		{
			if (word == U"ms" || word == U"mb" || word == U"gb" || word == U"hz" || word == U"dpi") return word;
			if (word == U"毫秒" || word == U"ミリ秒" || word == U"밀리초" || word == U"мс") return U"ms";
			if (word == U"mo" || word == U"мб") return U"mb";
			static constexpr std::u32string_view frames[]{
				U"fps", U"帧", U"幀", U"フレーム", U"프레임", U"frames", U"frame", U"images", U"bilder",
				U"fotogramas", U"quadros", U"кадров", U"khung", U"kare", U"fotogrammi", U"klatek", U"кадрів", U"cadre"
			};
			for (auto unit : frames)
				if (word == unit) return U"fps";
			return {};
		}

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
				if (c == U'-' || c == U'_' || (c >= 0x2010 && c <= 0x2014)
					|| (c >= U'\t' && c <= U'\r') || c == U' ' || c == 0x85 || c == 0xA0 || c == 0x1680
					|| (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F
					|| c == 0x205F || c == 0x3000)
				{
					space = !result.empty();
					continue;
				}
				// NFKC 后按文字系统和数字分界，保留重音、组合字符及同一东亚词内的跳字检索。
				if (c == U'İ' || c == U'ı') c = U'i';
				const int before = result.empty() ? 0 : Script(result.back());
				const int after = Script(c);
				if (space || (before && after && before != after)) result.push_back(U' ');
				space = false;
				result.push_back(c);
			}
			// 只读取单位本身，不能把右括号等标点吞进去。东亚单位后可以直接接下一个词。
			for (std::size_t pos = 1; pos < result.size(); ++pos)
			{
				if (result[pos] != U' ' || !Digit(result[pos - 1])) continue;
				const auto tail = std::u32string_view(result).substr(pos + 1);
				std::size_t unitLength = 0;
				while (unitLength < tail.size() && Script(tail[unitLength]) >= 2) ++unitLength;
				if (!unitLength) continue;
				if (tail.front() == U'帧' || tail.front() == U'幀') unitLength = 1;
				const auto unit = Unit(tail.substr(0, unitLength));
				if (unit.empty()) continue;
				const bool separate = unitLength < tail.size() && EastAsian(tail[unitLength]);
				result.replace(pos, unitLength + 1, unit);
				pos += unit.size() - 1;
				if (separate) result.insert(pos + 1, 1, U' ');
			}
			return result;
		}

		// 在索引构建时建立标题码点到原始 UTF-8 的映射。合字、组合音标和隐式分词会改变长度。
		static std::vector<int> TitleEnds(std::string_view title, std::u32string_view normalized)
		{
			std::vector<int> ends;
			ends.reserve(normalized.size() + 1);
			ends.push_back(0);
			for (std::size_t i = 1; i <= title.size(); ++i)
				if (i == title.size() || (title[i] & 0xC0) != 0x80) ends.push_back(static_cast<int>(i));
			// 插入分词空格和折叠连接符可能正好抵消，不能仅凭总长度推断原文位置。
			if (ends.size() == normalized.size() + 1 && normalized.find(U' ') == normalized.npos
				&& title.find_first_of(" -_") == title.npos) return ends;

			// 兼容组合音标与全半角转换。仅对短标题重算前缀，限制异常长的插件名称带来的开销。
			if (ends.size() > 257) return {};
			std::vector<int> mapped{ 0 };
			std::u32string previous;
			for (std::size_t i = 1; i < ends.size(); ++i)
			{
				auto prefix = Normalize(title.substr(0, ends[i]));
				if (prefix == previous) continue;
				const auto common = std::mismatch(prefix.begin(), prefix.end(), previous.begin(), previous.end()).first;
				mapped.resize(1 + (common - prefix.begin()));
				if (common != prefix.end() && *common == U' ') mapped.push_back(ends[i - 1]);
				mapped.resize(prefix.size() + 1, ends[i]);
				previous = std::move(prefix);
			}
			return mapped;
		}

		// 每个原始片段只替换一次，不把替换结果再次送入词表。组合查询限制候选数。
		std::vector<std::u32string> Alternatives(std::u32string_view query) const
		{
			if (query.size() > 64 || query.find(U'+') != query.npos) return {};
			std::vector<std::u32string> variants(1);
			for (std::size_t pos = 0; pos < query.size();)
			{
				const std::vector<std::u32string>* group = nullptr;
				std::size_t length = 0;
				for (const auto& words : synonyms)
					for (const auto& word : words)
					{
						if (word.size() <= length || !query.substr(pos).starts_with(word)) continue;
						const auto end = pos + word.size();
						if (!EastAsian(word.front()) && pos && query[pos - 1] != U' ') continue;
						if (!EastAsian(word.back()) && end < query.size() && query[end] != U' ') continue;
						length = word.size();
						group = &words;
					}
				if (!group)
				{
					for (auto& variant : variants) variant.push_back(query[pos]);
					++pos;
					continue;
				}
				const auto original = query.substr(pos, length);
				const auto count = variants.size();
				for (std::size_t i = 0; i < count; ++i)
				{
					for (const auto& word : *group)
						if (word != original && variants.size() < 32) variants.push_back(variants[i] + word);
					variants[i] += original;
				}
				pos += length;
			}
			variants.erase(variants.begin());
			// 替换后可能产生新的文字系统边界，如“图形处理器偏好”变为“gpu 偏好”。
			for (auto& variant : variants)
			{
				std::u32string split;
				for (const auto c : variant)
				{
					const auto before = split.empty() ? 0 : Script(split.back());
					const auto after = Script(c);
					if (before >= 2 && after >= 2 && before != after) split.push_back(U' ');
					split.push_back(c);
				}
				variant = std::move(split);
			}
			return variants;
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

		// 组合键按修饰键集合和主键匹配。说明文字常提到其他组合键，不能据此认定实际绑定。
		static std::u32string Shortcut(std::u32string_view value, std::size_t* consumed = nullptr)
		{
			const auto size = value.size();
			unsigned modifiers = 0;
			while (!value.empty())
			{
				const auto split = value.find_first_of(U" +");
				const auto key = value.substr(0, split);
				const unsigned bit = key == U"ctrl" || key == U"control" || key == U"strg" ? 1
					: key == U"alt" ? 2 : key == U"shift" || key == U"maj" || key == U"umschalt" ? 4
					: key == U"win" ? 8 : 0;
				if (!bit) break;
				if (split == value.npos || (modifiers & bit)) return {};
				modifiers |= bit;
				value.remove_prefix(split);
				if (value.starts_with(U' ')) value.remove_prefix(1);
				if (value.starts_with(U'+')) value.remove_prefix(1);
				if (value.starts_with(U' ')) value.remove_prefix(1);
			}
			if (!modifiers || value.empty() || (modifiers == 8 && Digit(value.front()))) return {};
			// 分词会把 F4 写成 f 4。允许组合键前后还有其他关键词，记录实际消耗的长度。
			const bool functionKey = value.size() >= 3 && value.starts_with(U"f ") && Digit(value[2]);
			const auto end = value.find(U' ', functionKey ? 2 : 0);
			if (end != value.npos)
			{
				if (!consumed) return {};
				*consumed = size - value.size() + end + 1;
				value = value.substr(0, end);
			}
			else if (consumed) *consumed = size;
			if (value.size() == 1 && !Latin(value.front()) && !Digit(value.front())) return {};
			if (value == U"delete" || value == U"entf" || value == U"suppr" || value == U"supr") value = U"del";
			if (functionKey && value.size() <= 4 && std::ranges::all_of(value.substr(2), Digit))
				return std::u32string(1, modifiers) + U"f" + std::u32string(value.substr(2));
			if (value.size() != 1 && value != U"del" && value != U"esc" && value != U"tab" && value != U"enter"
				&& value != U"space" && value != U"backspace") return {};
			return std::u32string(1, modifiers) + std::u32string(value);
		}

		struct Term
		{
			std::u32string_view word;
			bool allowGaps = false, abbreviation = false, expanded = false;
		};

		static Score Best(const Row& row, Term term, bool phrase = false, const Field** matched = nullptr)
		{
			const auto word = term.word;
			Score best;
			for (const auto& field : row.fields)
			{
				const std::u32string_view value = field.value;
				if (word.size() > value.size()) continue;
				// 词义扩展不扫描长说明和通用选项，避免把解释中偶然提到的操作排在真正入口前。
				if (term.expanded && (field.source == Source::Description || field.source == Source::CommonOption)) continue;
				// 说明中提到整句（如“包括 PPT 控件”）仍按辅助字段计分，不能压过控件本身。
				if (phrase && field.source != Source::Title && field.source != Source::Alias) continue;
				const auto priority = static_cast<std::int64_t>(field.source);
				auto at = value.find(word);
				// 缩写不能藏在普通单词内部，数值不能从更长的数字中截取。保留 120fps 中的 fps。
				while (at != value.npos)
				{
					const auto end = at + word.size();
					const auto left = at ? value[at - 1] : U' ';
					const auto right = end < value.size() ? value[end] : U' ';
					if (!(term.expanded && ((!EastAsian(word.front()) && Script(left) >= 3)
						|| (!EastAsian(word.back()) && Script(right) >= 3)))
						&& !(term.abbreviation && (Latin(left) || Latin(right)))
						&& !(Digit(word.front()) && Digit(left)) && !(Digit(word.back()) && Digit(right))) break;
					at = value.find(word, at + 1);
				}
				if (at != value.npos)
				{
					const bool exact = value.size() == word.size();
					const bool title = field.source == Source::Title;
					const bool alias = field.source == Source::Alias;
					// 优先显示能从标题直接识别的结果。页面与插件入口仅在名称或别名命中时加权。
					const int quality = title ? (exact ? 10 : at == 0 ? 8 : 6)
						: alias ? (exact ? 7 : at == 0 ? 5 : 4)
						: exact ? 4 : at == 0 ? 3 : 2;
					const auto weight = priority + (row.landing && (title || alias) ? 1 : 0);
					const Score score{ phrase, quality, weight, 0, -static_cast<std::int64_t>(at) };
					if (score > best)
					{
						best = score;
						if (matched) *matched = &field;
					}
					continue;
				}
				// 说明、路径和选项容易偶然串出短词，只接受连续命中。
				if (!term.allowGaps || best.quality > 1) continue;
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
					const Score score{ false, 1, priority,
						-static_cast<std::int64_t>(gaps), -static_cast<std::int64_t>(start) };
					if (gaps <= 2 * word.size() && score > best)
					{
						best = score;
						if (matched) *matched = &field;
					}
					if (gaps == 1) break;
					++start;
				}
			}
			return best;
		}

		static void Mark(const Row& row, const Field& field, std::size_t at, std::u32string_view word, Highlight& out)
		{
			if (field.source != Source::Title)
			{
				if (out.hint.empty()) out.hint = field.label;
				return;
			}
			if (row.titleEnds.empty()) return;
			for (const auto c : word)
			{
				at = field.value.find(c, at);
				if (at == field.value.npos) break;
				if (c != U' ')
				{
					auto start = at;
					while (start && row.titleEnds[start] == row.titleEnds[at + 1]) --start;
					out.title.push_back(row.titleEnds[start]);
					out.title.push_back(row.titleEnds[at + 1]);
				}
				++at;
			}
		}

		// 多词可以倒序或重叠。合并同一字符及相邻区间，保持提交给绘制层的范围单调。
		static void Merge(Highlight& out)
		{
			if (out.title.empty()) return;
			out.hint.clear();
			std::vector<std::pair<int, int>> ranges;
			for (std::size_t i = 0; i < out.title.size(); i += 2)
				ranges.emplace_back(out.title[i], out.title[i + 1]);
			std::sort(ranges.begin(), ranges.end());
			out.title.clear();
			for (const auto& [start, end] : ranges)
			{
				if (!out.title.empty() && start <= out.title.back()) out.title.back() = (std::max)(out.title.back(), end);
				else out.title.insert(out.title.end(), { start, end });
			}
		}

		struct Coverage
		{
			std::size_t count = 0, longest = 0;
			Score best;
			auto operator<=>(const Coverage&) const = default;
		};

		static Coverage Partial(const Row& row, std::u32string_view query, Highlight& out)
		{
			// 限制粘贴长文本时的拆分成本，完整匹配与跳字匹配始终可用。
			constexpr std::size_t limit = 64;
			if (query.size() < 4 || query.size() > limit) return {};
			// 每个位置保存到这里为止的最佳覆盖。“白板”可来自分组，“快捷方式”可来自标题。
			// 只合并互不重叠的片段，重复别名或同一片段在多个字段出现不会多次计分。
			std::array<Coverage, limit + 1> prefix{};
			struct Segment { const Field* field; std::size_t start, at; };
			std::array<Segment, limit + 1> segments{};
			for (std::size_t i = 0; i < query.size(); ++i)
			{
				if (prefix[i + 1] < prefix[i])
				{
					prefix[i + 1] = prefix[i];
					segments[i + 1] = {};
				}
				const auto rest = query.substr(i);
				if (rest.size() < 2) break;
				const bool eastAsian = EastAsian(rest.front());
				// 拉丁字母等不按两字符切分，避免把短缩写和普通词尾当作线索。
				const std::size_t minimum = eastAsian ? 2 : 4;
				if (rest.size() < minimum) continue;
				for (const auto& field : row.fields)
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
							if (prefix[i + len] < candidate)
							{
								prefix[i + len] = candidate;
								segments[i + len] = { &field, i, at };
							}
						}
					}
				}
			}
			const auto& result = prefix[query.size()];
			// 不完整的结果至少需要一个有辨识度的连续片段，两个孤立的双字词不能凑数。
			if (result.count < query.size() && (result.longest < 3 || result.count * 2 < query.size())) return {};
			for (auto end = query.size(); end;)
			{
				const auto& part = segments[end];
				if (!part.field) { --end; continue; }
				Mark(row, *part.field, part.at, query.substr(part.start, end - part.start), out);
				end = part.start;
			}
			return result;
		}

	public:
		const Highlight& Highlights(std::size_t index) const { return highlights[index]; }

		void Build(const std::vector<Text>& texts, const Synonyms& groups = {})
		{
			highlights.assign(texts.size(), {});
			synonyms.clear();
			for (const auto& group : groups)
			{
				std::vector<std::u32string> words;
				for (const auto& raw : group)
				{
					auto word = Normalize(raw);
					if (!word.empty() && std::ranges::find(words, word) == words.end()) words.push_back(std::move(word));
				}
				if (words.size() > 1) synonyms.push_back(std::move(words));
			}
			rows.clear();
			abbreviations = { U"ui", U"gpu", U"ppt", U"fps", U"esc", U"dpi" };
			shortcuts.clear();
			rows.reserve(texts.size());
			lastQuery.clear();
			normalizedQuery.clear();
			results.clear();

			std::unordered_map<std::u32string, std::size_t> optionCounts;
			for (const auto& text : texts)
			{
				auto& row = rows.emplace_back();
				row.landing = text.landing;
				const auto addShortcut = [&](std::u32string_view value) {
					if (auto shortcut = Shortcut(value); !shortcut.empty())
					{
						auto& targets = shortcuts[shortcut];
						if (targets.empty() || targets.back() != rows.size() - 1) targets.push_back(rows.size() - 1);
					}
				};
				const auto add = [&](std::string_view raw, Source source) {
					auto value = Normalize(raw);
					if (value.empty()) return;
					if (source == Source::Alias || source == Source::Title) addShortcut(value);
					if (source == Source::Option)
					{
						for (const auto& field : row.fields)
							if (field.source == Source::Option && field.value == value) return;
						++optionCounts[value];
					}
					if (source == Source::Title) row.titleEnds = TitleEnds(raw, value);
					const bool hint = source == Source::Alias || source == Source::EnglishAlias
						|| source == Source::English || source == Source::Option;
					row.fields.push_back({ std::move(value), source, hint ? std::string(raw) : std::string{} });
				};
				add(text.title, Source::Title);
				for (const auto& alias : text.aliases) add(alias, Source::Alias);
				for (const auto& alias : text.commonAliases)
				{
					auto value = Normalize(alias);
					if (value.empty()) continue;
					addShortcut(value);
					// 词表里的短缩写（如 Esc、GPU）只按连续字符找，避免串上无关英文标题。
					if (value.size() <= 4 && std::all_of(value.begin(), value.end(),
						[](char32_t c) { return (c >= U'a' && c <= U'z') || (c >= U'0' && c <= U'9'); }))
						abbreviations.push_back(value);
					row.fields.push_back({ std::move(value), Source::Alias, alias });
				}
				for (const auto& option : text.options) add(option, Source::Option);
				for (const auto& description : text.descriptions) add(description, Source::Description);
				add(text.path, Source::Path);
				add(text.english, Source::English);
				for (const auto& alias : text.englishAliases) add(alias, Source::EnglishAlias);
			}

			// 两处主题设置会共享深浅色选项，从三个不同目标起才按高频词降权。
			for (auto& row : rows)
				for (auto& field : row.fields)
					if (field.source == Source::Option && (optionCounts.at(field.value) >= 3 || CommonOption(field.value)))
						field.source = Source::CommonOption;
		}

	private:
		struct Hit { std::size_t index; Score score; Coverage partial; Highlight highlight; };

		void Match(std::u32string_view query, std::vector<Hit>& hits, bool expanded) const
		{
			std::vector<Term> words;
			const std::vector<std::size_t>* bindings = nullptr;
			std::u32string_view remaining = query;
			while (!remaining.empty())
			{
				std::size_t consumed = 0;
				if (const auto key = Shortcut(remaining, &consumed); !key.empty())
				{
					const auto found = shortcuts.find(key);
					if (expanded || found == shortcuts.end() || (bindings && bindings != &found->second)) return;
					bindings = &found->second;
					remaining.remove_prefix(consumed);
					continue;
				}
				const auto next = remaining.find(U' ');
				const auto word = remaining.substr(0, next);
				if (std::ranges::find(words, word, &Term::word) == words.end())
				{
					const bool abbreviation = std::ranges::find(abbreviations, word) != abbreviations.end();
					const bool shortLatin = word.size() <= 3 && std::ranges::all_of(word, [](char32_t c) { return Script(c) == 3; });
					const bool literal = abbreviation || shortLatin || std::ranges::any_of(word, Digit)
						|| word.find(U'+') != word.npos;
					words.push_back({ word, !literal && (!expanded || EastAsian(word.front())), abbreviation, expanded });
				}
				if (next == remaining.npos) break;
				remaining.remove_prefix(next + 1);
			}

			if (words.empty())
			{
				if (bindings)
					for (auto index : *bindings) hits.push_back({ index, {}, {}, { {}, lastQuery } });
				return;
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
			for (std::size_t i = 0; i < rows.size(); ++i)
			{
				if (bindings && !std::binary_search(bindings->begin(), bindings->end(), i)) continue;
				Score score;
				Highlight highlight;
				const Field* matched = nullptr;
				if (!phrase.empty()) score = Best(rows[i], { phrase, false,
					words.front().abbreviation || words.back().abbreviation, expanded }, true, &matched);
				if (score.phrase) Mark(rows[i], *matched, static_cast<std::size_t>(-score.position), phrase, highlight);
				else
				{
					for (const auto& term : words)
					{
						const auto match = Best(rows[i], term, false, &matched);
						if (!match.quality)
						{
							score = {};
							break;
						}
						Mark(rows[i], *matched, static_cast<std::size_t>(-match.position), term.word, highlight);
						score.quality += match.quality;
						score.priority += match.priority;
						score.compactness += match.compactness;
						score.position += match.position;
					}
				}
				if (score.quality) hits.push_back({ i, score, {}, std::move(highlight) });
			}

			// 有整词命中时保留全覆盖的拆分项和完整标题片段，避免插件同名项遮掉对应页面。
			if (!expanded && !bindings && words.size() == 1 && words.front().allowGaps && words.front().word.size() >= 4)
			{
				const auto word = words.front().word;
				const auto whole = hits.size();
				std::size_t next = 0;
				for (std::size_t i = 0; i < rows.size(); ++i)
				{
					if (next < whole && hits[next].index == i) { ++next; continue; }
					Highlight highlight;
					const auto partial = Partial(rows[i], word, highlight);
					const bool title = partial.best.quality == 4 && partial.best.priority == static_cast<std::int64_t>(Source::Title);
					if (partial.count && (!whole || partial.count == word.size() || title))
						hits.push_back({ i, {}, partial, std::move(highlight) });
				}
			}
		}

	public:
		// 直接匹配先于同义词，原有的部分命中最后补足。只在查询变化时记录高亮。
		const std::vector<std::size_t>& Find(const std::string& utf8Query)
		{
			if (utf8Query == lastQuery) return results;
			lastQuery = utf8Query;
			auto query = Normalize(utf8Query);
			if (query == normalizedQuery) return results;
			normalizedQuery = std::move(query);
			for (const auto index : results) highlights[index] = {};
			results.clear();
			if (normalizedQuery.empty()) return results;

			std::vector<Hit> hits;
			Match(normalizedQuery, hits, false);
			const auto direct = hits.size();
			if (!synonyms.empty())
				for (const auto& variant : Alternatives(normalizedQuery)) Match(variant, hits, true);
			const auto better = [](const Hit& left, const Hit& right) {
				if (left.score != right.score) return left.score > right.score;
				return left.partial > right.partial;
			};
			const auto middle = hits.begin() + direct;
			std::stable_sort(hits.begin(), middle, better);
			std::stable_sort(middle, hits.end(), better);
			const auto partial = std::find_if(hits.begin(), middle, [](const Hit& hit) { return hit.partial.count > 0; });
			std::rotate(partial, middle, hits.end());
			std::vector<bool> seen(rows.size());
			for (auto& hit : hits)
			{
				if (seen[hit.index]) continue;
				seen[hit.index] = true;
				Merge(hit.highlight);
				highlights[hit.index] = std::move(hit.highlight);
				results.push_back(hit.index);
			}
			return results;
		}
	};
}
