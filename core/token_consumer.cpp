#include "token_consumer.h"
#include "dict.h"
#include "unicode_utils.h"
#include <algorithm>
#include <span>

namespace hanvi::detail {
    namespace {
        struct DigitCount {
            size_t min = 0;
            size_t max = 0;
        };

        struct NumericPattern {
            std::u16string_view separators;
            DigitCount groups[3];
        };

        constexpr size_t unlimited_digits = std::u16string_view::npos;
        constexpr std::u16string_view decimal_separators = u".,";
        constexpr std::u16string_view range_separators = u"-–~";
        constexpr std::u16string_view number_joiners = u":.,/";
        constexpr std::u16string_view number_signs = u"+-−";
        constexpr NumericPattern numeric_patterns[] = {
            {u":", {{1, 2}, {2, 2}, {2, 2}}}, // H:MM:SS or HH:MM:SS
            {u":", {{1, 2}, {2, 2}}}, // H:MM or HH:MM
            {u":", {{1, 1}, {1, 1}}}, // Short ratio or score
            {u"/", {{1, unlimited_digits}, {1, unlimited_digits}}}, // Fraction or part number
            {u"/", {{4, 4}, {1, 2}, {1, 2}}}, // Slash date, year first
            {u"/", {{1, 2}, {1, 2}, {4, 4}}}, // Slash date, year last
            {u"-", {{4, 4}, {1, 2}, {1, 2}}}, // Hyphenated date, year first
            {u"-", {{1, 2}, {1, 2}, {4, 4}}}, // Hyphenated date, year last
        };

        bool is_identifier_char(const char16_t ch) {
            return is_latin_or_digit(ch) || normalize_punctuation(ch) == u'_';
        }

        size_t scan_digits(const std::u16string_view text, const size_t start, const size_t max = unlimited_digits) {
            size_t end = start;
            while (end < text.size() && end - start < max && is_digit(text[end])) ++end;
            return end;
        }

        bool is_number_joiner(const char16_t ch, const std::u16string_view extra) {
            const auto normalized = normalize_punctuation(ch);
            return number_joiners.contains(normalized) || extra.contains(normalized);
        }

        bool number_boundary_before(const std::u16string_view text, const size_t start,
                                    const std::u16string_view extra = {}) {
            return (start == 0 || !is_identifier_char(text[start - 1])) &&
                   (start < 2 || !is_digit(text[start - 2]) || !is_number_joiner(text[start - 1], extra));
        }

        bool number_boundary_after(const std::u16string_view text, const size_t end,
                                   const std::u16string_view extra = {}) {
            return (end == text.size() || !is_identifier_char(text[end])) &&
                   (text.size() - end < 2 || !is_digit(text[end + 1]) || !is_number_joiner(text[end], extra));
        }

        // Treat the whole chain as a candidate so a date, clock or port cannot match by its prefix.
        size_t match_grouped_number(const std::u16string_view text, const size_t start, const size_t first_end) {
            if (first_end == text.size()) return 0;
            const size_t first_size = first_end - start;
            const auto first_separator = normalize_punctuation(text[first_end]);
            size_t longest = 0;
            for (const auto &pattern: numeric_patterns) {
                if (!pattern.separators.contains(first_separator) || first_size < pattern.groups[0].min ||
                    first_size > pattern.groups[0].max || !number_boundary_before(text, start, pattern.separators)) {
                    continue;
                }

                size_t end = first_end;
                for (const auto &group: std::span(pattern.groups).subspan<1>()) {
                    if (group.max == 0) break;
                    if (end == text.size() || !pattern.separators.contains(normalize_punctuation(text[end]))) {
                        end = start;
                        break;
                    }
                    const size_t digits_start = end + 1;
                    end = scan_digits(text, digits_start, group.max);
                    if (end - digits_start < group.min) {
                        end = start;
                        break;
                    }
                }
                if (end != start && number_boundary_after(text, end, pattern.separators)) {
                    longest = std::max(longest, end - start);
                }
            }
            return longest;
        }

        bool digit_separator_at(const std::u16string_view text, const size_t pos) {
            return pos > 0 && pos + 1 < text.size() && is_digit(text[pos - 1]) && is_digit(text[pos + 1]) &&
                   decimal_separators.contains(normalize_punctuation(text[pos]));
        }

        size_t scan_decimal_tail(const std::u16string_view text, size_t end) {
            while (end < text.size() && digit_separator_at(text, end)) end = scan_digits(text, end + 1);
            return end;
        }

        size_t scan_number_suffix(const std::u16string_view text, const size_t end) {
            if (end == text.size()) return end;
            const auto suffix = normalize_punctuation(text[end]);
            if (suffix == u'°' && end + 1 < text.size() &&
                std::u16string_view(u"CFcf").contains(normalize_punctuation(text[end + 1]))) {
                return end + 2;
            }
            return std::u16string_view(u"%°℃℉").contains(suffix) ? end + 1 : end;
        }

        size_t match_numeric_literal(const std::u16string_view text, const size_t start) {
            if (!number_boundary_before(text, start)) return 0;

            const bool signed_number = !is_digit(text[start]);
            const size_t first = start + signed_number;
            const size_t first_end = scan_digits(text, first);
            if (first_end == first) return 0;
            // Try the explicit multi-part forms before treating digits as a decimal or a range.
            if (const size_t grouped = match_grouped_number(text, first, first_end); grouped > 0) {
                return grouped + signed_number;
            }

            if (!number_boundary_before(text, start, range_separators)) return 0;
            const size_t number_end = scan_decimal_tail(text, first_end);
            const size_t end = scan_number_suffix(text, number_end);
            if (end < text.size() && range_separators.contains(normalize_punctuation(text[end])) &&
                end + 1 < text.size() && is_digit(text[end + 1])) {
                const size_t right_number_end = scan_decimal_tail(text, scan_digits(text, end + 1));
                const size_t range_end = scan_number_suffix(text, right_number_end);
                if (number_boundary_after(text, range_end, range_separators)) return range_end - start;
            }
            if ((signed_number || end > number_end) && number_boundary_after(text, end, range_separators)) {
                return end - start;
            }
            return 0;
        }

        bool is_ascii_alphanumeric(const char16_t ch) {
            return (ch >= u'0' && ch <= u'9') || (ch >= u'A' && ch <= u'Z') || (ch >= u'a' && ch <= u'z');
        }

        size_t match_url(const std::u16string_view text, const size_t start) {
            constexpr std::u16string_view scheme = u"HTTP";
            if ((start > 0 && is_identifier_char(text[start - 1])) ||
                !std::ranges::equal(text.substr(start, scheme.size()), scheme, {}, to_upper_char16))
                return 0;

            size_t host = start + scheme.size();
            if (host < text.size() && to_upper_char16(text[host]) == u'S') ++host;
            if (!text.substr(host).starts_with(u"://")) return 0;
            host += 3;
            if (host == text.size() || (!is_ascii_alphanumeric(text[host]) && text[host] != u'[')) return 0;

            constexpr std::u16string_view url_punctuation = u"-._~:/?#[]@!$&'()*+,;=%";
            size_t end = host;
            size_t parentheses = 0;
            size_t brackets = 0;
            size_t open_parenthesis = 0;
            size_t open_bracket = 0;
            for (; end < text.size(); ++end) {
                const char16_t ch = text[end];
                if (!is_ascii_alphanumeric(ch) && url_punctuation.find(ch) == std::u16string_view::npos) break;
                if (ch == u'(') {
                    if (parentheses++ == 0) open_parenthesis = end;
                } else if (ch == u')') {
                    if (parentheses == 0) break;
                    --parentheses;
                } else if (ch == u'[') {
                    if (brackets++ == 0) open_bracket = end;
                } else if (ch == u']') {
                    if (brackets == 0) break;
                    --brackets;
                }
            }

            // In prose, unmatched brackets and terminal sentence punctuation delimit the URL.
            if (parentheses > 0) end = std::min(end, open_parenthesis);
            if (brackets > 0) end = std::min(end, open_bracket);
            const bool wrapped = start > 0 && end < text.size() &&
                                 ((text[start - 1] == u'<' && text[end] == u'>') ||
                                  (text[start - 1] == u'"' && text[end] == u'"'));
            if (!wrapped) {
                constexpr std::u16string_view sentence_punctuation = u".,!?;:'";
                while (end > host && sentence_punctuation.find(text[end - 1]) != std::u16string_view::npos) --end;
            }
            return end > host ? end - start : 0;
        }

        int is_optimal_phrase(const std::u16string_view &text, const int current_pos, const int current_len) {
            const int threshold = std::max(current_len, 3);
            const int limit = current_pos + current_len;

            for (int next_start = current_pos + 1; next_start < limit; ++next_start) {
                if (current_name_set_id != -1) {
                    if (const Match match = name_set_dictionary.find(text, next_start); match.length > 0) {
                        return next_start;
                    }
                }

                if (const Match match = dictionary.find(text, next_start);
                    match.priority == NAME || match.length > threshold) {
                    return next_start;
                }
            }
            return -1;
        }

        Match shorten_greedy_phrase(const std::u16string_view text, const int pos, const Match &match) {
            const int conflict = is_optimal_phrase(text, pos, match.length);
            if (conflict == -1) return match;

            for (int length = conflict - pos; length > 0; --length) {
                const auto key = text.substr(pos, length);
                if (current_name_set_id != -1) {
                    const auto name = name_set_dictionary.find_exact(key).name;
                    if (!name.isNull()) return {.length = length, .priority = NAME, .translation = name};
                }
                const auto result = dictionary.find_exact(key);
                if (!result.name.isNull()) return {.length = length, .priority = NAME, .translation = result.name};
                if (!result.phrase.isNull())
                    return {
                        .length = length, .priority = PHRASE, .translation = result.phrase
                    };
            }
            return {};
        }

        int greedy_word_length(const std::u16string_view text, const int pos) {
            if (current_name_set_id != -1) {
                const Match name = name_set_dictionary.find(text, pos);
                if (name.length > 0 && name.priority == NAME) return name.length;
            }
            const Match match = dictionary.find(text, pos);
            return match.priority == PHRASE ? shorten_greedy_phrase(text, pos, match).length : match.length;
        }

        struct RuleMatch {
            const Rule *rule;
            int total_end_pos;
        };

        std::optional<RuleMatch> find_matching_rule(const std::u16string_view &text, const int current_pos,
                                                    const std::vector<Rule> &rules) {
            static constexpr std::u16string_view stoppers = u".,;:!?)]}>\"'";
            int limit = std::min(static_cast<int>(text.length()), current_pos + 25);

            for (int i = current_pos; i < limit; ++i) {
                if (stoppers.contains(normalize_punctuation(text[i]))) {
                    limit = i;
                    break;
                }
            }

            const std::u16string_view search_area = text.substr(current_pos, limit - current_pos);
            std::optional<RuleMatch> best_match = std::nullopt;

            for (const auto &rule: rules) {
                const int start_len = static_cast<int>(rule.original_start.length());
                if (static_cast<int>(search_area.length()) <= start_len) continue;

                int search_offset = start_len;

                while (true) {
                    const size_t found = search_area.find(rule.original_end, search_offset);
                    if (found == std::u16string_view::npos) break;

                    const int relative_end_idx = static_cast<int>(found);
                    const int abs_start_of_end = current_pos + relative_end_idx;
                    const int rule_end_len = static_cast<int>(rule.original_end.length());

                    bool is_safe = true;
                    const int lookback_limit = std::max(current_pos + start_len, abs_start_of_end - 6);

                    for (int k = abs_start_of_end; k >= lookback_limit; --k) {
                        auto check_overlap = [&](const auto &dict, const Priority target_prio) {
                            const Match m = dict.find(text, k);
                            if (m.length > 0 && m.priority == target_prio) {
                                if (k + m.length > abs_start_of_end) {
                                    return true;
                                }
                            }
                            return false;
                        };

                        if (current_name_set_id != -1) {
                            if (check_overlap(name_set_dictionary, NAME)) {
                                is_safe = false;
                                break;
                            }
                        }
                        if (check_overlap(dictionary, NAME)) {
                            is_safe = false;
                            break;
                        }
                    }

                    if (!is_safe) {
                        search_offset = relative_end_idx + 1;
                        continue;
                    }

                    const int total_end = abs_start_of_end + rule_end_len;

                    if (!best_match.has_value()) {
                        best_match = RuleMatch{
                            .rule = &rule, .total_end_pos = total_end
                        };
                    } else {
                        if (total_end > best_match->total_end_pos) {
                            best_match = RuleMatch{
                                .rule = &rule, .total_end_pos = total_end
                            };
                        } else if (total_end == best_match->total_end_pos) {
                            if (rule.original_end.length() > best_match->rule->original_end.length()) {
                                best_match = RuleMatch{
                                    .rule = &rule, .total_end_pos = total_end
                                };
                            }
                        }
                    }
                    break;
                }
            }

            return best_match;
        }
    }

    std::u16string normalize_literal(const std::u16string_view source) {
        std::u16string result(source);
        std::ranges::transform(result, result.begin(), normalize_punctuation);
        return result;
    }

    // Frequency scores a cut by its words' log probabilities, minus a penalty per word.
    // Name set entries outweigh other cuts. Ties prefer the greedy boundary, then the longest word.
    void TokenConsumer::plan_line() {
        constexpr int64_t name_set_score_per_char = 1'000'000;

        line_start_ = cursor_;
        while (line_start_ > 0 && input_[line_start_ - 1] != u'\n') --line_start_;
        line_end_ = input_.find(u'\n', cursor_);
        if (line_end_ == std::u16string_view::npos) line_end_ = input_.size();

        const auto line = input_.substr(line_start_, line_end_ - line_start_);
        choice_.assign(line.size(), 0);
        const bool has_name_set = current_name_set_id != -1;
        if (!has_name_set) chosen_nodes_.resize(line.size());
        best_.assign(line.size() + 1, 0);
        const int64_t unseen = dictionary.unseen_weight();
        for (size_t p = line.size(); p-- > 0;) {
            constexpr int word_penalty = 1000;
            int64_t best = best_[p + 1] + (is_han_unit(line[p]) ? unseen - word_penalty : 0);
            int chosen = 0;
            const TrieNode *chosen_node = nullptr;
            int greedy = -1;
            const auto consider = [&](const int length, const TrieNode &node, const int64_t score) {
                const int64_t total = score + best_[p + length];
                if (total > best) {
                    best = total;
                    chosen = length;
                    chosen_node = &node;
                } else if (total == best && length != chosen) {
                    if (greedy == -1) greedy = greedy_word_length(line, static_cast<int>(p));
                    if (length == greedy || (chosen != greedy && length > chosen)) {
                        chosen = length;
                        chosen_node = &node;
                    }
                }
            };
            dictionary.for_each_match(line, p, [&](const int length, const TrieNode &node) {
                consider(length, node, (node.weight == UNWEIGHTED ? unseen : node.weight) - word_penalty);
            });
            if (has_name_set) {
                name_set_dictionary.for_each_match(line, p, [&](const int length, const TrieNode &node) {
                    consider(length, node, name_set_score_per_char * length);
                });
            }
            best_[p] = best;
            choice_[p] = static_cast<uint16_t>(chosen);
            if (!has_name_set) chosen_nodes_[p] = choice_[p] == chosen ? chosen_node : nullptr;
        }
    }

    Match TokenConsumer::planned_match() {
        if (cursor_ >= line_end_) plan_line();

        const size_t pos = cursor_ - line_start_;
        const auto length = choice_[pos];
        const bool has_name_set = current_name_set_id != -1;
        // A rule prefix can extend past the chosen word, so those positions still need the trie walk.
        if (!has_name_set && !dictionary.may_start_rule(input_[cursor_])) {
            if (length == 0) return {};
            if (const auto *node = chosen_nodes_[pos]) {
                if (const auto name = node->get_name(); !name.isNull()) {
                    return {.length = length, .priority = NAME, .translation = name};
                }
                return {.length = length, .priority = PHRASE, .translation = node->get_first_phrase()};
            }
        }
        if (length > 0 && has_name_set) {
            const auto name = name_set_dictionary.find_exact(input_.substr(cursor_, length)).name;
            if (!name.isNull()) {
                const auto rules = dictionary.find_at_length(input_, cursor_, 0).rules;
                return {.length = length, .priority = NAME, .rules = rules, .translation = name};
            }
        }
        return dictionary.find_at_length(input_, cursor_, length);
    }

    std::optional<SourceToken> TokenConsumer::consume_next_token() {
        if (cursor_ == input_.size()) return std::nullopt;

        const size_t start = cursor_;
        const char16_t ch = input_[start];
        const auto consume = [&](const SourceTokenKind kind, const size_t length, const ArenaText translation = {},
                                 const Rule *rule = nullptr) {
            cursor_ += length;
            return SourceToken{
                .start = start, .length = length, .kind = kind, .translation = translation, .rule = rule
            };
        };

        if (ch == u'\n') return consume(SourceTokenKind::Newline, 1);
        if (ch == u' ' || ch == u'\t' || ch == u'\r' || ch == u'\v' || ch == u'\f' || ch == 0x3000) {
            return consume(SourceTokenKind::Space, 1);
        }
        if (ch == u'h' || ch == u'H') {
            const size_t length = match_url(input_, start);
            if (length > 0) return consume(SourceTokenKind::Url, length);
        }

        const auto pos = static_cast<int>(start);
        if (!by_frequency_ && current_name_set_id != -1) {
            const Match name = name_set_dictionary.find(input_, pos);
            if (name.length > 0 && name.priority == NAME) {
                return consume(SourceTokenKind::Name, name.length, name.translation);
            }
        }

        Match match = by_frequency_ ? planned_match() : dictionary.find(input_, pos);
        if (match.length > 0 && match.priority == NAME) {
            return consume(SourceTokenKind::Name, match.length, match.translation);
        }
        // Compare rules with the original phrase candidate before greedy lookahead shortens it.
        if (match.rules) {
            if (const auto rule = find_matching_rule(input_, pos, *match.rules)) {
                const bool phrase_overrides_rule = match.priority == PHRASE &&
                                                   match.length > static_cast<int>(rule->rule->original_start.size());
                if (!phrase_overrides_rule) {
                    return consume(SourceTokenKind::Rule, rule->total_end_pos - pos, {}, rule->rule);
                }
            }
        }
        if (match.length > 0 && match.priority == PHRASE) {
            if (!by_frequency_) match = shorten_greedy_phrase(input_, pos, match);
            if (match.length > 0) {
                const auto kind = match.priority == NAME ? SourceTokenKind::Name : SourceTokenKind::Phrase;
                return consume(kind, match.length, match.translation);
            }
        }

        if (is_digit(ch) || number_signs.contains(normalize_punctuation(ch))) {
            const size_t length = match_numeric_literal(input_, start);
            if (length > 0) return consume(SourceTokenKind::Literal, length);
        }
        if (is_latin_or_digit(ch)) {
            size_t end = start + 1;
            while (end < input_.size()) {
                const char16_t next = input_[end];
                if (!is_latin_or_digit(next) && !digit_separator_at(input_, end)) break;
                ++end;
            }
            return consume(SourceTokenKind::Literal, end - start);
        }

        const bool is_surrogate = is_high_surrogate(ch) && start + 1 < input_.size() &&
                                  is_low_surrogate(input_[start + 1]);
        return consume(SourceTokenKind::Character, is_surrogate ? 2 : 1);
    }
} // namespace hanvi::detail
