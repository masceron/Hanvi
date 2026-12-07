#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "structures.h"

namespace hanvi::detail {
    enum class SourceTokenKind { Newline, Space, Name, Phrase, Rule, Literal, Url, Character };

    std::u16string normalize_literal(std::u16string_view source);

    struct SourceToken {
        size_t start; // UTF-16 offset within this consumer's input slice
        size_t length;
        SourceTokenKind kind;
        ArenaText translation; // dictionary matches only
        const Rule *rule = nullptr;
    };

    // Owns the cursor and frequency plan for one input slice. A rule consumes its entire span;
    // callers use a separate consumer to translate its interior.
    class TokenConsumer {
    public:
        TokenConsumer(std::u16string_view input, bool by_frequency)
            : input_(input), by_frequency_(by_frequency) {
        }

        [[nodiscard]] std::optional<SourceToken> consume_next_token();

    private:
        [[nodiscard]] Match planned_match();

        void plan_line();

        std::u16string_view input_;
        bool by_frequency_;
        size_t cursor_ = 0;
        size_t line_start_ = 0;
        size_t line_end_ = 0;
        std::vector<uint16_t> choice_;
        // The winning dictionary nodes when no nameset is active.
        std::vector<const TrieNode *> chosen_nodes_;
        std::vector<int64_t> best_;
    };
} // namespace hanvi::detail
