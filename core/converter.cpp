#include "converter.h"
#include "token_consumer.h"
#include "structures.h"
#include "dict.h"
#include "unicode_utils.h"
#include <mutex>
#include <algorithm>
#include <iostream>
#include <filesystem>
#include <SimpleConverter.hpp>

namespace hanvi {
    namespace {
        struct Progress {
            const std::function<void(int)> &progress_callback = nullptr;
            int next_val = 2500;
            int current = 0;

            void update(const int n) {
                current += n;
                if (progress_callback && current >= next_val) {
                    progress_callback(current);
                    next_val += 2500;
                }
            }
        };

        // Finds the override for each token as the converter emits it; without overrides this costs one
        // branch per token. Positions passed in are offsets into the converted input.
        class OverrideLookup {
        public:
            OverrideLookup(const OverrideSet &set, const size_t text_length)
                : entries_(set.entries), base_(set.text_offset) {
                for (size_t k = 0; k < entries_.size(); ++k) {
                    if (entries_[k].offset >= base_ && entries_[k].offset - base_ < text_length) {
                        order_.push_back(k);
                    }
                }
                std::ranges::stable_sort(order_, {}, [this](const size_t k) { return entries_[k].offset; });
                matched_.assign(order_.size(), false);
            }

            [[nodiscard]] size_t base() const noexcept { return base_; }

            const TokenOverride *find(const size_t pos, const std::u16string_view cn) {
                if (order_.empty()) return nullptr;
                const size_t offset = base_ + pos;
                auto it = std::ranges::lower_bound(order_, offset, {},
                                                   [this](const size_t k) { return entries_[k].offset; });
                for (; it != order_.end() && entries_[*it].offset == offset; ++it) {
                    if (const size_t slot = it - order_.begin(); !matched_[slot] && entries_[*it].cn == cn) {
                        matched_[slot] = true;
                        return &entries_[*it];
                    }
                }
                return nullptr;
            }

            [[nodiscard]] std::vector<size_t> unmatched() const {
                std::vector<size_t> result;
                for (size_t slot = 0; slot < order_.size(); ++slot) {
                    if (!matched_[slot]) result.push_back(order_[slot]);
                }
                std::ranges::sort(result);
                return result;
            }

        private:
            std::span<const TokenOverride> entries_;
            size_t base_;
            std::vector<size_t> order_; // indices into entries_ within the converted input, by offset
            std::vector<bool> matched_; // per slot of order_
        };
    }

    // Replaces a token's translation with its override. cap_before is cap_next as it was when the token
    // began: if the dictionary translation took the sentence's capital, the override takes it instead,
    // or hands it on to the next word when it omits this one.
    static bool apply_override(const TokenOverride *override_entry, const bool cap_before, bool &cap_next,
                               std::u16string &translation) {
        if (override_entry == nullptr) return false;
        const bool took_capital = cap_before && !cap_next;
        translation = override_entry->vn;
        if (took_capital) {
            if (translation.empty()) {
                cap_next = true;
            } else if (is_lower_char16(translation[0])) {
                translation[0] = to_upper_char16(translation[0]);
            }
        }
        return true;
    }

    // Sets a finished token's offset in the full text and applies its override; pos is the token's
    // offset in the converted input.
    static void finish_token(Token &tok, const size_t pos, OverrideLookup &overrides, const bool cap_before,
                             bool &cap_next) {
        tok.offset = static_cast<uint32_t>(overrides.base() + pos);
        tok.overridden = apply_override(overrides.find(pos, tok.cn), cap_before, cap_next, tok.vn);
    }

    static std::u16string get_sv(const std::u16string_view &cn) {
        std::u16string sv_reading;
        size_t idx = 0;
        while (idx < cn.length()) {
            const char16_t ch = cn[idx];
            const bool is_surrogate = is_high_surrogate(ch) && (idx + 1 < cn.length()) && is_low_surrogate(cn[idx + 1]);
            const size_t char_len = is_surrogate ? 2 : 1;
            const char32_t cp = is_surrogate ? to_code_point(ch, cn[idx + 1]) : static_cast<char32_t>(ch);

            bool found_sv = false;
            if (auto it = sv_readings.find(cp); it != sv_readings.end()) {
                sv_reading += it->second;
                found_sv = true;
            } else if (auto vit = variants.find(cp); vit != variants.end()) {
                const char32_t canon_cp = utf16_code_point_at(vit->second, 0);
                if (auto it2 = sv_readings.find(canon_cp); it2 != sv_readings.end()) {
                    sv_reading += it2->second;
                    found_sv = true;
                }
            }
            if (!found_sv) {
                if (is_surrogate) {
                    sv_reading += cn.substr(idx, 2);
                } else if (auto pit = punctuations.find(ch); pit != punctuations.end()) {
                    sv_reading.push_back(pit->second);
                } else {
                    sv_reading.push_back(ch);
                }
            }

            idx += char_len;

            if (idx < cn.length()) {
                const bool next_is_surrogate = is_high_surrogate(cn[idx]) && (idx + 1 < cn.length()) &&
                                               is_low_surrogate(cn[idx + 1]);
                if (is_surrogate && !found_sv && next_is_surrogate) {
                    const char32_t next_cp = to_code_point(cn[idx], cn[idx + 1]);
                    const bool next_has_sv = sv_readings.contains(next_cp) ||
                                             (variants.contains(next_cp) && sv_readings.contains(
                                                  utf16_code_point_at(variants.at(next_cp), 0)));
                    if (!next_has_sv) {
                        continue;
                    }
                }
                sv_reading.push_back(u' ');
            }
        }
        if (!sv_reading.empty() && sv_reading.back() == u' ') {
            sv_reading.pop_back();
        }

        return sv_reading;
    }

    static char16_t normalize_char(const char16_t c) noexcept {
        if (const auto it = punctuations.find(c); it != punctuations.end()) {
            return it->second;
        }
        if (std::u16string_view(u"％＋－．／").contains(c)) return static_cast<char16_t>(c - 0xFEE0);
        const uint16_t code = c;
        if (code >= 0xFF21 && code <= 0xFF3A) // Ａ-Ｚ
        {
            return static_cast<char16_t>(code - 0xFEE0);
        }
        if (code >= 0xFF41 && code <= 0xFF5A) // ａ-ｚ
        {
            return static_cast<char16_t>(code - 0xFEE0);
        }
        if (code >= 0xFF10 && code <= 0xFF19) // ０-９
        {
            return static_cast<char16_t>(code - 0xFEE0);
        }
        return c;
    }

    static bool should_append_space(const std::u16string_view &input, const size_t current_end_idx,
                                    const char16_t current_char_source = 0,
                                    const bool in_quote = false,
                                    const bool in_single_quote = false) {
        static constexpr std::u16string_view openers(u"([<{");
        if (current_char_source != 0) {
            if (openers.find(current_char_source) != std::u16string_view::npos) {
                return false;
            }
            if (current_char_source == u'"' && in_quote) {
                return false;
            }
            if (current_char_source == u'\'' && in_single_quote) {
                return false;
            }
        }

        static constexpr std::u16string_view closers(u".,;:!?)]}>…");

        if (current_end_idx < input.length()) {
            const char16_t next_char = input[current_end_idx];

            if (next_char == u'"') {
                if (in_quote) {
                    return false;
                }
            } else if (next_char == u'\'') {
                if (in_single_quote) {
                    return false;
                }
            } else if (closers.find(next_char) != std::u16string_view::npos) {
                return false;
            }

            char16_t prev_char = current_char_source;

            if (prev_char == 0 && current_end_idx > 0) {
                prev_char = input[current_end_idx - 1];
            }

            if (prev_char != 0) {
                if (is_low_surrogate(prev_char) && is_high_surrogate(next_char)) {
                    auto has_sv = [](const char32_t c_point) {
                        if (sv_readings.contains(c_point)) return true;
                        if (const auto vit = variants.find(c_point); vit != variants.end()) {
                            return sv_readings.contains(utf16_code_point_at(vit->second, 0));
                        }
                        return false;
                    };

                    const bool prev_is_known = current_end_idx >= 2 &&
                                               has_sv(to_code_point(input[current_end_idx - 2], prev_char));
                    const bool next_is_known = current_end_idx + 1 < input.length() && is_low_surrogate(
                                                   input[current_end_idx + 1]) &&
                                               (has_sv(to_code_point(next_char, input[current_end_idx + 1])) ||
                                                dictionary.find(input, static_cast<int>(current_end_idx)).length > 0 ||
                                                (current_name_set_id != -1 && name_set_dictionary.find(
                                                     input, static_cast<int>(current_end_idx)).length > 0));

                    if (!prev_is_known && !next_is_known) {
                        return false;
                    }
                }

                if (is_latin_or_digit(prev_char) && is_latin_or_digit(next_char)) {
                    return false;
                }

                if ((prev_char == u'.' || prev_char == u',') && is_digit(next_char)) {
                    if (current_end_idx >= 2 && is_digit(input[current_end_idx - 2])) {
                        return false;
                    }
                }
            }
        }

        return true;
    }

    static bool by_frequency() {
        return segmentation.load(std::memory_order_relaxed) == Segmentation::Frequency && dictionary.has_weights();
    }

    static std::u16string normalize_literal(const std::u16string_view source) {
        std::u16string result(source);
        std::ranges::transform(result, result.begin(), normalize_char);
        return result;
    }

    static void convert_recursive_aligned(const std::u16string_view input, const size_t start_offset,
                                          uint32_t &token_counter, bool &cap_next, bool &in_quote,
                                          Progress &progress, OverrideLookup &overrides, AlignedDocument &doc,
                                          const bool planned) {
        using detail::SourceTokenKind;
        detail::TokenConsumer consumer(input, planned);
        while (const auto next = consumer.consume_next_token()) {
            if (next->kind == SourceTokenKind::Newline) {
                doc.paragraphs.emplace_back();
                cap_next = true;
                in_quote = false;
                progress.update(1);
                continue;
            }
            if (next->kind == SourceTokenKind::Space) {
                if (!doc.paragraphs.back().tokens.empty()) {
                    doc.paragraphs.back().tokens.back().has_trailing_space = true;
                }
                progress.update(1);
                continue;
            }

            const size_t pos = start_offset + next->start;
            const auto source = input.substr(next->start, next->length);
            if (next->kind == SourceTokenKind::Rule) {
                const Rule &rule = *next->rule;
                const size_t opening_length = rule.original_start.size();
                const auto body = source.substr(opening_length, source.size() - opening_length - rule.original_end.size());

                progress.update(static_cast<int>(opening_length));

                Token opening;
                opening.id = ++token_counter;
                const uint32_t rule_id = opening.id;
                opening.offset = static_cast<uint32_t>(overrides.base() + pos);
                opening.cn = rule.original_start;
                opening.sv = get_sv(rule.original_start);
                opening.vn = rule.translation_start;
                opening.rule = &rule;
                if (cap_next && !opening.vn.empty()) {
                    opening.vn[0] = to_upper_char16(opening.vn[0]);
                    cap_next = false;
                }
                doc.paragraphs.back().tokens.push_back(std::move(opening));

                convert_recursive_aligned(body, pos + opening_length, token_counter, cap_next, in_quote,
                                          progress, overrides, doc, planned);

                progress.update(static_cast<int>(rule.original_end.size()));

                Token closing;
                closing.id = rule_id;
                closing.offset = static_cast<uint32_t>(overrides.base() + pos + opening_length + body.size());
                closing.cn = rule.original_end;
                closing.sv = get_sv(rule.original_end);
                closing.vn = rule.translation_end;
                closing.rule = &rule;
                doc.paragraphs.back().tokens.push_back(std::move(closing));
                continue;
            }

            const bool cap_before = cap_next;
            Token tok;
            tok.id = ++token_counter;
            tok.cn = source;
            if (next->kind == SourceTokenKind::Name) {
                tok.sv = get_sv(source);
                tok.vn = next->translation.str();
                if (cap_next && !tok.sv.empty()) {
                    tok.sv[0] = to_upper_char16(tok.sv[0]);
                    cap_next = false;
                }
            } else if (next->kind == SourceTokenKind::Phrase) {
                tok.sv = get_sv(source);
                tok.vn = next->translation.str();
                if (cap_next) {
                    if (!tok.vn.empty()) tok.vn[0] = to_upper_char16(tok.vn[0]);
                    if (!tok.sv.empty()) tok.sv[0] = to_upper_char16(tok.sv[0]);
                    cap_next = false;
                }
            } else if (next->kind == SourceTokenKind::Url) {
                tok.sv = source;
                tok.vn = source;
                cap_next = false;
            } else if (next->kind == SourceTokenKind::Literal) {
                tok.sv = normalize_literal(source);
                if (cap_next && !tok.sv.empty()) {
                    tok.sv[0] = to_upper_char16(tok.sv[0]);
                    cap_next = false;
                }
                tok.vn = tok.sv;
            } else {
                const bool is_surrogate = source.size() == 2;
                const char16_t ch = source.front();
                const char32_t cp = utf16_code_point_at(source, 0);
                bool is_punctuator = false;

                if (auto it = sv_readings.find(cp); it != sv_readings.end()) {
                    tok.vn = it->second;
                    tok.sv = tok.vn;
                } else if (auto vit = variants.find(cp); vit != variants.end()) {
                    const char32_t canon_cp = utf16_code_point_at(vit->second, 0);
                    if (auto it2 = sv_readings.find(canon_cp); it2 != sv_readings.end()) {
                        tok.vn = it2->second;
                        tok.sv = tok.vn;
                    } else if (is_surrogate) {
                        tok.vn = tok.cn;
                        tok.sv = tok.cn;
                    } else {
                        tok.vn = ch;
                        tok.sv = tok.vn;
                    }
                } else if (is_surrogate) {
                    tok.vn = tok.cn;
                    tok.sv = tok.cn;
                } else {
                    if (auto pit = punctuations.find(ch); pit != punctuations.end()) {
                        tok.vn = pit->second;
                    } else {
                        tok.vn = ch;
                    }
                    tok.sv = tok.vn;

                    static constexpr std::u16string_view punctuators(u".!?…:;");
                    static constexpr std::u16string_view comma(u",");

                    // An opening quote starts a sentence; a closing one leaves that to the punctuation inside it.
                    if (tok.vn == u"\"") {
                        if (!in_quote) cap_next = true;
                        in_quote = !in_quote;
                        is_punctuator = true;
                    } else if (punctuators.find(tok.vn) != std::u16string_view::npos) {
                        cap_next = true;
                        is_punctuator = true;
                    } else if (comma.find(tok.vn) != std::u16string_view::npos) {
                        is_punctuator = true;
                    }
                }

                if (!is_punctuator && cap_next && !tok.vn.empty()) {
                    bool capitalized = false;
                    if (is_lower_char16(tok.vn[0])) {
                        tok.vn[0] = to_upper_char16(tok.vn[0]);
                        capitalized = true;
                    }
                    if (!tok.sv.empty() && is_lower_char16(tok.sv[0])) {
                        tok.sv[0] = to_upper_char16(tok.sv[0]);
                        capitalized = true;
                    }
                    if (capitalized || !is_surrogate) {
                        cap_next = false;
                    }
                }
            }

            finish_token(tok, pos, overrides, cap_before, cap_next);
            progress.update(static_cast<int>(next->length));
            doc.paragraphs.back().tokens.push_back(std::move(tok));
        }
    }

    bool frequency_segmentation_available() {
        return dictionary.has_weights();
    }

    std::shared_ptr<AlignedDocument> convert(const std::u16string_view input,
                                             const std::function<void(int)> &progress_callback,
                                             const OverrideSet &overrides) {
        const std::shared_lock lock(sv_readings_mutex);
        auto doc = std::make_shared<AlignedDocument>();
        doc->paragraphs.emplace_back();

        uint32_t token_counter = 0;
        bool cap_next = true;
        bool in_quote = false;

        Progress progress(progress_callback);
        OverrideLookup lookup(overrides, input.length());

        convert_recursive_aligned(input, 0, token_counter, cap_next, in_quote, progress, lookup, *doc, by_frequency());

        if (doc->paragraphs.size() > 1 && doc->paragraphs.back().empty()) {
            doc->paragraphs.pop_back();
        }
        doc->stale_overrides = lookup.unmatched();

        doc->build_index();
        return doc;
    }

    static std::u16string convert_recursive_plain(const std::u16string_view input, const size_t start_offset,
                                                  bool &cap_next, Progress &progress, OverrideLookup &overrides,
                                                  bool &in_quote, bool &in_single_quote, const bool planned) {
        using detail::SourceTokenKind;
        std::u16string out;
        const auto append_space = [&](const size_t end, const char16_t last_char = 0) {
            if (should_append_space(input, end, last_char, in_quote, in_single_quote) &&
                (out.empty() || (out.back() != u' ' && out.back() != u'\n'))) {
                out += u' ';
            }
        };

        detail::TokenConsumer consumer(input, planned);
        while (const auto next = consumer.consume_next_token()) {
            if (next->kind == SourceTokenKind::Newline) {
                out += u'\n';
                cap_next = true;
                in_quote = false;
                in_single_quote = false;
                progress.update(1);
                continue;
            }
            if (next->kind == SourceTokenKind::Space) {
                out += u' ';
                progress.update(1);
                continue;
            }

            const size_t pos = start_offset + next->start;
            const size_t end = next->start + next->length;
            const auto source = input.substr(next->start, next->length);
            if (next->kind == SourceTokenKind::Rule) {
                const Rule &rule = *next->rule;
                const size_t opening_length = rule.original_start.size();
                const auto body = source.substr(opening_length, source.size() - opening_length - rule.original_end.size());

                progress.update(static_cast<int>(opening_length));

                std::u16string t_start = rule.translation_start;
                if (cap_next && !t_start.empty()) {
                    t_start[0] = to_upper_char16(t_start[0]);
                    cap_next = false;
                }

                // The interior is formatted in its own buffer with the surrounding quote and capital state.
                const auto text = convert_recursive_plain(body, pos + opening_length, cap_next, progress, overrides,
                                                          in_quote, in_single_quote, planned);

                progress.update(static_cast<int>(rule.original_end.size()));

                if (!t_start.empty()) {
                    out += t_start;
                    out += u' ';
                }
                out += text;
                if (!rule.translation_end.empty()) {
                    if (!out.empty() && out.back() != u' ') out += u' ';
                    out += rule.translation_end;
                }
                append_space(end);
                continue;
            }

            const bool cap_before = cap_next;
            if (next->kind != SourceTokenKind::Character) {
                const bool literal = next->kind == SourceTokenKind::Literal;
                std::u16string trans;
                if (next->kind == SourceTokenKind::Url) {
                    trans = source;
                    cap_next = false;
                } else {
                    trans = literal ? normalize_literal(source) : next->translation.str();
                    if (cap_next && (!literal || !trans.empty())) {
                        if (!trans.empty()) trans[0] = to_upper_char16(trans[0]);
                        cap_next = false;
                    }
                }
                apply_override(overrides.find(pos, source), cap_before, cap_next, trans);
                out += trans;
                append_space(end);
                progress.update(static_cast<int>(next->length));
                continue;
            }

            const bool is_surrogate = source.size() == 2;
            const char16_t ch = source.front();
            const char32_t cp = utf16_code_point_at(source, 0);
            std::u16string translated_text;
            bool is_punctuator = false;

            if (auto it = sv_readings.find(cp); it != sv_readings.end()) {
                translated_text = it->second;
            } else if (auto vit = variants.find(cp); vit != variants.end()) {
                const char32_t canon_cp = utf16_code_point_at(vit->second, 0);
                if (auto it2 = sv_readings.find(canon_cp); it2 != sv_readings.end()) {
                    translated_text = it2->second;
                } else if (is_surrogate) {
                    translated_text = source;
                } else {
                    translated_text = ch;
                }
            } else if (is_surrogate) {
                translated_text = source;
            } else {
                if (auto pit = punctuations.find(ch); pit != punctuations.end()) {
                    translated_text = pit->second;
                } else {
                    translated_text = ch;
                }
                static constexpr std::u16string_view punctuators(u".!?…:;");
                static constexpr std::u16string_view comma(u",");
                // As in convert_recursive_aligned: only an opening quote starts a sentence.
                // in_quote is flipped further down, once the quote is written.
                if (translated_text == u"\"") {
                    if (!in_quote) cap_next = true;
                    is_punctuator = true;
                } else if (punctuators.find(translated_text) != std::u16string_view::npos) {
                    cap_next = true;
                    is_punctuator = true;
                } else if (comma.find(translated_text) != std::u16string_view::npos) {
                    is_punctuator = true;
                }
            }

            if (!is_punctuator && cap_next && !translated_text.empty()) {
                bool capitalized = false;
                if (is_lower_char16(translated_text[0])) {
                    translated_text[0] = to_upper_char16(translated_text[0]);
                    capitalized = true;
                }
                if (capitalized || !is_surrogate) {
                    cap_next = false;
                }
            }

            apply_override(overrides.find(pos, source), cap_before, cap_next, translated_text);

            // A space can be waiting before closing punctuation when the word between them
            // translated to nothing (e.g. 的 in 调配的,).
            if ((translated_text == u"\"" && in_quote) || (translated_text == u"'" && in_single_quote) ||
                (translated_text.size() == 1 && is_closer_char(translated_text.front()))) {
                if (!out.empty() && out.back() == u' ') out.pop_back();
            }
            out += translated_text;

            if (translated_text == u"\"") {
                in_quote = !in_quote;
                if (!in_quote) append_space(end, source.back());
            } else if (translated_text == u"'") {
                in_single_quote = !in_single_quote;
                if (!in_single_quote) append_space(end, source.back());
            } else if (!translated_text.empty()) {
                append_space(end, source.back());
            }

            progress.update(static_cast<int>(next->length));
        }
        return out;
    }

    std::u16string convert_plain(const std::u16string_view input, const std::function<void(int)> &progress_callback,
                                 const OverrideSet &overrides) {
        const std::shared_lock lock(sv_readings_mutex);
        bool cap_next = true;
        bool in_quote = false;
        bool in_single_quote = false;
        Progress progress(progress_callback);
        OverrideLookup lookup(overrides, input.length());
        auto text = convert_recursive_plain(input, 0, cap_next, progress, lookup, in_quote, in_single_quote,
                                            by_frequency());

        size_t start = 0;
        while (start < text.size() && (text[start] == u' ' || text[start] == u'\t' || text[start] == u'\r' || text[
                                           start] == u'\n')) {
            start++;
        }
        size_t end = text.size();
        while (end > start && (text[end - 1] == u' ' || text[end - 1] == u'\t' || text[end - 1] == u'\r' || text[
                                   end - 1] == u'\n')) {
            end--;
        }
        return text.substr(start, end - start);
    }

    // Fallback when init_opencc() was not called: look relative to the working directory.
    static std::string get_opencc_config_path() {
        for (const char *candidate: {"opencc/t2s.json", "t2s.json"}) {
            if (std::filesystem::exists(candidate)) {
                return std::filesystem::absolute(candidate).string();
            }
        }
        return {};
    }

    static std::mutex g_opencc_mutex;
    static std::string g_opencc_custom_config_path;
    static std::unique_ptr<opencc::SimpleConverter> g_opencc_converter;

    void init_opencc(const std::string &config_path) {
        std::lock_guard lock(g_opencc_mutex);
        g_opencc_custom_config_path = config_path;
        try {
            g_opencc_converter = std::make_unique<opencc::SimpleConverter>(config_path);
        } catch (const std::exception &e) {
            std::cerr << "Failed to initialize OpenCC with path " << config_path << ": " << e.what() << std::endl;
            g_opencc_converter.reset();
        }
    }

    std::u16string to_simplified_chinese(const std::u16string_view input) {
        if (input.empty()) return {};

        std::lock_guard lock(g_opencc_mutex);
        if (!g_opencc_converter) {
            std::string config_path = g_opencc_custom_config_path;
            if (config_path.empty()) {
                config_path = get_opencc_config_path();
            }
            if (!config_path.empty()) {
                try {
                    g_opencc_converter = std::make_unique<opencc::SimpleConverter>(config_path);
                } catch (const std::exception &e) {
                    std::cerr << "Failed to initialize OpenCC: " << e.what() << std::endl;
                    g_opencc_converter.reset();
                }
            } else {
                std::cerr << "OpenCC t2s.json not found; pass its path to init_opencc()." << std::endl;
            }
        }

        if (!g_opencc_converter) {
            return std::u16string(input);
        }

        try {
            const std::string utf8_in = to_utf8(input);
            const std::string utf8_out = g_opencc_converter->Convert(utf8_in);
            return to_utf16(utf8_out);
        } catch (const std::exception &e) {
            std::cerr << "OpenCC conversion error: " << e.what() << std::endl;
            return std::u16string(input);
        }
    }

    std::u16string canonicalize_variants(const std::u16string_view input) {
        if (input.empty() || variants.empty()) return std::u16string(input);

        std::u16string result;
        result.reserve(input.size());

        size_t i = 0;
        while (i < input.size()) {
            const char16_t c = input[i];
            const bool is_surrogate = is_high_surrogate(c) && (i + 1 < input.size()) && is_low_surrogate(input[i + 1]);
            const size_t char_len = is_surrogate ? 2 : 1;
            const char32_t cp = is_surrogate ? to_code_point(c, input[i + 1]) : static_cast<char32_t>(c);

            if (auto it = variants.find(cp); it != variants.end()) {
                result += it->second;
            } else {
                result += input.substr(i, char_len);
            }
            i += char_len;
        }

        return result;
    }

    std::u16string normalize_text(const std::u16string_view input) {
        if (input.empty()) return {};

        const std::u16string canon = canonicalize_variants(input);
        std::u16string text = to_simplified_chinese(canon);

        for (size_t i = 0; i < text.size(); ++i) {
            const char16_t c = text[i];
            if (is_high_surrogate(c) && i + 1 < text.size() && is_low_surrogate(text[i + 1])) {
                ++i;
                continue;
            }

            if (auto it = punctuations.find(c); it != punctuations.end()) {
                text[i] = it->second;
                continue;
            }

            const uint16_t code = c;
            if (code >= 0xFF21 && code <= 0xFF3A) // Ａ-Ｚ
            {
                text[i] = static_cast<char16_t>(code - 0xFEE0);
            } else if (code >= 0xFF41 && code <= 0xFF5A) // ａ-ｚ
            {
                text[i] = static_cast<char16_t>(code - 0xFEE0);
            } else if (code >= 0xFF10 && code <= 0xFF19) // ０-９
            {
                text[i] = static_cast<char16_t>(code - 0xFEE0);
            } else if (code == 0x3000) // fullwidth space
            {
                text[i] = u' ';
            }
        }

        return text;
    }

    std::string convert_plain_utf8(const std::string_view input, const std::function<void(int)> &progress_callback) {
        const std::u16string u16_in = to_utf16(input);
        const std::u16string u16_out = convert_plain(u16_in, progress_callback);
        return to_utf8(u16_out);
    }

    std::string to_simplified_chinese_utf8(const std::string_view input) {
        const std::u16string u16_in = to_utf16(input);
        const std::u16string u16_out = to_simplified_chinese(u16_in);
        return to_utf8(u16_out);
    }

    std::string normalize_text_utf8(const std::string_view input) {
        const std::u16string u16_in = to_utf16(input);
        const std::u16string u16_out = normalize_text(u16_in);
        return to_utf8(u16_out);
    }
} // namespace hanvi
