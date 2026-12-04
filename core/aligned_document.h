#pragma once

#include <vector>
#include <optional>
#include <string>
#include <string_view>
#include <cstdint>
#include "structures.h"
#include "unicode_utils.h"

namespace hanvi {
    enum class LanguageRole : uint8_t {
        Chinese,
        SinoVietnamese,
        Vietnamese
    };

    // A translation the user picked for one occurrence of a word, replacing the dictionary's.
    // It applies only while the text still has a token that starts at `offset` and reads `cn`, so a
    // dictionary edit that changes the segmentation there leaves it unapplied instead of misplacing it.
    struct TokenOverride {
        size_t offset = 0; // UTF-16 offset of the token's first character in the full text
        std::u16string cn;
        std::u16string vn; // may be empty, to omit the word
    };

    struct Token {
        uint32_t id = 0;
        uint32_t offset = 0; // UTF-16 offset of cn in the full text (see convert's text_offset)
        std::u16string cn;
        std::u16string sv;
        std::u16string vn;
        const Rule *rule = nullptr; // Valid until the dictionary reloads or its rules are edited.
        bool has_trailing_space = false;
        bool overridden = false; // vn comes from a TokenOverride

        [[nodiscard]] const std::u16string &text(const LanguageRole role) const noexcept {
            switch (role) {
                case LanguageRole::Chinese: return cn;
                case LanguageRole::SinoVietnamese: return sv;
                case LanguageRole::Vietnamese: return vn;
            }
            return cn;
        }

        [[nodiscard]] bool is_rule() const noexcept { return rule != nullptr; }
        [[nodiscard]] bool is_valid() const noexcept { return id != 0; }
    };

    namespace Typography {
        using hanvi::is_closer_char;
        using hanvi::is_opener_char;
        using hanvi::is_digit;
        using hanvi::is_latin;
        using hanvi::is_latin_or_digit;

        inline bool should_insert_space_before(const std::u16string_view text, const std::u16string_view tok_str,
                                               bool &in_quote,
                                               bool &in_single_quote,
                                               const Token *prev_tok = nullptr, const Token *cur_tok = nullptr,
                                               const Token *prev_prev_tok = nullptr) noexcept {
            // Quotation marks flip their state even at the start of a paragraph or after a space;
            // a quote that went uncounted would turn every later one in the paragraph around.
            if (tok_str == u"\"") {
                in_quote = !in_quote;
                return in_quote && !text.empty() && text.back() != u' ' && !is_opener_char(text.back());
            }
            if (tok_str == u"'") {
                in_single_quote = !in_single_quote;
                return in_single_quote && !text.empty() && text.back() != u' ' && !is_opener_char(text.back()) &&
                       text.back() != u'"';
            }

            if (text.empty()) return false;
            if (text.back() == u' ') return false;

            const char16_t prev_char = text.back();
            const char16_t first_char = tok_str[0];

            // Do not insert space between consecutive surrogate pairs (e.g. emojis)
            if (is_low_surrogate(prev_char) && is_high_surrogate(first_char)) {
                return false;
            }

            // If previous character is an opener or opening quote, no space
            if (is_opener_char(prev_char) || (prev_char == u'"' && in_quote) || (
                    prev_char == u'\'' && in_single_quote)) {
                return false;
            }

            // If this token is a closer / punctuation, no space before it
            if (is_closer_char(first_char)) {
                return false;
            }

            // If both adjacent tokens in source text are Latin scripts or digits, no space between them
            if (prev_tok != nullptr && cur_tok != nullptr &&
                !prev_tok->cn.empty() && !cur_tok->cn.empty()) {
                if (is_latin_or_digit(prev_tok->cn.back()) && is_latin_or_digit(cur_tok->cn.front())) {
                    return false;
                }
                // Handle decimal point or comma between digits
                if ((prev_tok->cn == u"." || prev_tok->cn == u",") &&
                    prev_prev_tok != nullptr && !prev_prev_tok->cn.empty() &&
                    is_digit(prev_prev_tok->cn.back()) && is_digit(cur_tok->cn.front())) {
                    return false;
                }
            }

            return true;
        }

        inline bool should_insert_space_before(const std::u16string_view text, const std::u16string_view tok_str,
                                               bool &in_quote,
                                               const Token *prev_tok = nullptr, const Token *cur_tok = nullptr,
                                               const Token *prev_prev_tok = nullptr) noexcept {
            bool dummy_single_quote = false;
            return should_insert_space_before(text, tok_str, in_quote, dummy_single_quote, prev_tok, cur_tok,
                                              prev_prev_tok);
        }
    } // namespace Typography

    struct DocumentPosition {
        size_t paragraph = 0;
        size_t token = 0;

        auto operator<=>(const DocumentPosition &) const = default;
    };

    struct DocumentSelection {
        DocumentPosition start;
        DocumentPosition end;

        [[nodiscard]] bool is_empty() const noexcept { return start == end; }

        [[nodiscard]] DocumentSelection normalized() const noexcept {
            return start <= end ? *this : DocumentSelection{.start = end, .end = start};
        }
    };

    struct Paragraph {
        std::vector<Token> tokens;
        [[nodiscard]] bool empty() const noexcept { return tokens.empty(); }
    };

    class AlignedDocument {
    public:
        std::vector<Paragraph> paragraphs;

        // Indices (into the overrides passed to convert) of those inside the converted text that
        // matched no token; the caller usually drops them.
        std::vector<size_t> stale_overrides;

        void build_index();

        [[nodiscard]] const Token *find_token(uint32_t id) const noexcept;

        [[nodiscard]] std::optional<DocumentPosition> find_token_position(uint32_t id) const noexcept;

        [[nodiscard]] std::u16string get_text_range(const DocumentSelection &selection, LanguageRole role) const;

        [[nodiscard]] std::u16string get_chinese_for_range(const DocumentSelection &selection) const;

        [[nodiscard]] size_t total_tokens() const noexcept { return total_tokens_; }

        void clear() noexcept;

    private:
        std::vector<DocumentPosition> token_lut_;
        size_t total_tokens_ = 0;
    };
} // namespace hanvi

using hanvi::LanguageRole;
using hanvi::TokenOverride;
using hanvi::Token;
namespace Typography = hanvi::Typography;
using hanvi::DocumentPosition;
using hanvi::DocumentSelection;
using hanvi::Paragraph;
using hanvi::AlignedDocument;
