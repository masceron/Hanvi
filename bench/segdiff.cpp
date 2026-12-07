// Compares the Greedy and Frequency segmentations of a text.
//
//   HanviSegDiff [--dict dict.db] [--opencc t2s.json] [--out dir] [--dump] <file.txt>
//   HanviSegDiff [options] --trace-line <line-number> <file.txt>
//   HanviSegDiff [options] --check <corpus.tsv>
//
// Texts must be UTF-8. Prints how long each conversion took and how many words and characters the
// two disagree on. In --out (default "segdiff") it writes
//   patterns.tsv  each distinct disagreement, most frequent first
//   regions.tsv   every disagreement with its context, in text order
// and with --dump also greedy_words.tsv and frequency_words.tsv, every word of each (offset, cn,
// vn), for comparing runs on different dictionaries. A disagreement is the shortest stretch of text
// both cut at its two ends but differently inside.
//
// The dictionary is copied into --out first: opening one lets the core add tables to it.
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <print>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

#include "core/converter.h"
#include "core/dict.h"
#include "core/token_consumer.h"
#include "core/unicode_utils.h"

namespace fs = std::filesystem;

namespace {
    using hanvi::Segmentation;
    using hanvi::detail::SourceTokenKind;

    constexpr std::array modes{
        std::pair{Segmentation::Greedy, "greedy"},
        std::pair{Segmentation::Frequency, "frequency"},
    };

    constexpr auto usage =
            "Usage: HanviSegDiff [--dict dict.db] [--opencc t2s.json] [--out dir]\n"
            "       [--dump | --trace-line <line-number>] <file.txt>\n"
            "       --check <corpus.tsv>";

    struct Word {
        size_t offset;
        size_t end;
        const hanvi::Token *token;
    };

    std::vector<Word> words_of(const hanvi::AlignedDocument &doc) {
        std::vector<Word> words;
        for (const auto &paragraph: doc.paragraphs) {
            for (const auto &token: paragraph.tokens) {
                words.push_back({token.offset, token.offset + token.cn.size(), &token});
            }
        }
        std::ranges::stable_sort(words, {}, &Word::offset);
        return words;
    }

    std::string cut(const std::vector<Word> &words, const size_t from, const size_t to, const bool with_vn) {
        std::string out;
        for (size_t k = from; k < to; ++k) {
            if (k > from) out += with_vn ? " | " : "|";
            out += hanvi::to_utf8(words[k].token->cn);
            if (with_vn) out += "=" + hanvi::to_utf8(words[k].token->vn);
        }
        return out;
    }

    std::string tsv_field(std::string s) {
        std::ranges::replace(s, '\t', ' ');
        std::ranges::replace(s, '\n', ' ');
        return s;
    }

    std::u16string aligned_text(const hanvi::AlignedDocument &doc) {
        const size_t last = doc.paragraphs.size() - 1;
        return doc.get_text_range({.start = {}, .end = {last, doc.paragraphs.back().tokens.size()}},
                                  hanvi::LanguageRole::Vietnamese);
    }

    std::string_view source_name(const SourceTokenKind kind) {
        switch (kind) {
            case SourceTokenKind::Newline: return "newline";
            case SourceTokenKind::Space: return "space";
            case SourceTokenKind::Name: return "name dictionary";
            case SourceTokenKind::Phrase: return "phrase dictionary";
            case SourceTokenKind::Rule: return "grammar rule";
            case SourceTokenKind::Literal: return "literal";
            case SourceTokenKind::Url: return "URL";
            case SourceTokenKind::Character: return "character fallback";
        }
        return {};
    }

    void trace_tokens(const std::u16string_view text, const bool frequency, const size_t base = 0,
                      const size_t depth = 0) {
        hanvi::detail::TokenConsumer consumer(text, frequency);
        while (const auto token = consumer.consume_next_token()) {
            const auto source = text.substr(token->start, token->length);
            const size_t start = base + token->start;
            std::print("{}\t{}\t{}\t{}\t{:?}", depth, start, start + token->length,
                       source_name(token->kind), hanvi::to_utf8(source));
            if (const auto *rule = token->rule) {
                std::println("\t{:?} … {:?} -> {:?} … {:?}", hanvi::to_utf8(rule->original_start),
                             hanvi::to_utf8(rule->original_end), hanvi::to_utf8(rule->translation_start),
                             hanvi::to_utf8(rule->translation_end));
                const size_t opening = rule->original_start.size();
                trace_tokens(source.substr(opening, source.size() - opening - rule->original_end.size()),
                             frequency, start + opening, depth + 1);
            } else if (!token->translation.isNull()) {
                std::println("\t{:?}", hanvi::to_utf8(token->translation.str()));
            } else {
                std::print("\t\n");
            }
        }
    }

    int trace_line(std::string_view raw, const size_t line_number) {
        if (raw.empty()) {
            std::println(stderr, "Input has no line {}.", line_number);
            return 1;
        }
        for (size_t n = 1; n < line_number; ++n) {
            const size_t newline = raw.find('\n');
            if (newline == std::string_view::npos || newline + 1 == raw.size()) {
                std::println(stderr, "Input has no line {}.", line_number);
                return 1;
            }
            raw.remove_prefix(newline + 1);
        }
        const auto text = hanvi::normalize_text(hanvi::to_utf16(raw.substr(0, raw.find('\n'))));
        std::println("Line {} (normalized): {:?}", line_number, hanvi::to_utf8(text));
        for (const auto &[mode, name]: modes) {
            hanvi::segmentation = mode;
            std::println("\n{}\ndepth\tstart\tend\tsource kind\tChinese\tdictionary value or rule", name);
            trace_tokens(text, mode == Segmentation::Frequency);
            std::println("aligned\t{:?}", hanvi::to_utf8(aligned_text(*hanvi::convert(text))));
            std::println("plain\t{:?}", hanvi::to_utf8(hanvi::convert_plain(text)));
        }
        return 0;
    }

    bool check_source_spans(const hanvi::AlignedDocument &doc, const std::u16string_view text) {
        size_t end = 0;
        for (const auto &paragraph: doc.paragraphs) {
            for (const auto &token: paragraph.tokens) {
                if (token.offset < end || token.offset > text.size() ||
                    token.cn.empty() || text.substr(token.offset, token.cn.size()) != token.cn) {
                    return false;
                }
                end = token.offset + token.cn.size();
            }
        }
        return true;
    }

    int check_corpus(const std::string &raw) {
        size_t cases = 0, failed = 0, line_number = 0;
        for (const auto line: std::string_view(raw) | std::views::split('\n')) {
            ++line_number;
            const std::string_view row(line);
            if (row.empty() || row.starts_with('#')) continue;
            std::vector<std::string_view> fields;
            for (const auto field: row | std::views::split('\t')) {
                fields.emplace_back(field);
            }
            if (fields.size() != 6 || fields[0].empty() || fields[1].empty()) {
                std::println(stderr, "Corpus line {}: expected a case name, Chinese input, and four outputs.",
                             line_number);
                return 1;
            }
            ++cases;
            bool passed = true;
            const auto text = hanvi::normalize_text(hanvi::to_utf16(fields[1]));
            size_t expected = 2;
            for (const auto &[mode, name]: modes) {
                hanvi::segmentation = mode;
                const auto doc = hanvi::convert(text);
                if (!check_source_spans(*doc, text)) {
                    std::println(stderr, "{} ({}): invalid aligned source spans", fields[0], name);
                    passed = false;
                }
                for (const auto &[format, output]: {
                         std::pair{"aligned", aligned_text(*doc)},
                         std::pair{"plain", hanvi::convert_plain(text)}
                     }) {
                    const auto actual = hanvi::to_utf8(output);
                    if (const auto want = fields[expected++]; actual != want) {
                        std::println(stderr, "{} ({} {}): expected {:?}, got {:?}",
                                     fields[0], name, format, want, actual);
                        passed = false;
                    }
                }
            }
            if (!passed) ++failed;
        }
        if (cases == 0) {
            std::println(stderr, "Corpus contains no cases.");
            return 1;
        }
        std::println("Corpus: {} of {} cases passed.", cases - failed, cases);
        return failed != 0;
    }
}

int main(int argc, char *argv[]) {
    fs::path dict_path = "dict.db";
    std::string opencc_path = "opencc/t2s.json";
    fs::path out_dir = "segdiff";
    fs::path input_path;
    bool dump = false;
    bool check = false;
    size_t trace = 0;
    for (int k = 1; k < argc; ++k) {
        const std::string_view arg = argv[k];
        if (arg == "--help" || arg == "-h") {
            std::println("{}", usage);
            return 0;
        }
        if (arg == "--dict" && k + 1 < argc) dict_path = argv[++k];
        else if (arg == "--opencc" && k + 1 < argc) opencc_path = argv[++k];
        else if (arg == "--out" && k + 1 < argc) out_dir = argv[++k];
        else if (arg == "--dump") dump = true;
        else if (arg == "--check") check = true;
        else if (arg == "--trace-line" && k + 1 < argc) {
            const std::string_view number = argv[++k];
            const auto end = number.data() + number.size();
            const auto [ptr, error] = std::from_chars(number.data(), end, trace);
            if (error != std::errc{} || ptr != end || trace == 0) {
                std::println(stderr, "--trace-line requires a positive line number.");
                return 1;
            }
        } else if (!arg.starts_with('-') && input_path.empty()) {
            input_path = arg;
        } else {
            std::println(stderr, "Unexpected or incomplete argument {:?}.\n{}", arg, usage);
            return 1;
        }
    }
    if (input_path.empty() || (check && (trace || dump)) || (trace && dump)) {
        std::println(stderr, "{}", usage);
        return 1;
    }

    std::ifstream file(input_path, std::ios::binary);
    if (!file) {
        std::println(stderr, "Could not open {:?}.", input_path.string());
        return 1;
    }
    std::string raw((std::istreambuf_iterator(file)), std::istreambuf_iterator<char>());
    if (raw.starts_with("\xEF\xBB\xBF")) raw.erase(0, 3);
    std::erase(raw, '\r');

    fs::create_directories(out_dir);
    const fs::path dict_copy = out_dir / "dict.db";
    fs::copy_file(dict_path, dict_copy, fs::copy_options::overwrite_existing);
    hanvi::load_dict(dict_copy.string());
    hanvi::init_opencc(opencc_path);
    if (!hanvi::dictionary.has_weights()) {
        std::println(stderr, "{} has no segment_weights: both sides would be greedy.", dict_path.string());
        hanvi::close_db();
        return 1;
    }

    if (check || trace) {
        const int result = check ? check_corpus(raw) : trace_line(raw, trace);
        hanvi::close_db();
        return result;
    }
    const std::u16string text = hanvi::normalize_text(hanvi::to_utf16(raw));

    const auto timed = [&text](const hanvi::Segmentation mode) {
        hanvi::segmentation = mode;
        const auto begin = std::chrono::steady_clock::now();
        auto doc = hanvi::convert(text);
        const std::chrono::duration<double, std::milli> ms = std::chrono::steady_clock::now() - begin;
        return std::pair{doc, ms.count()};
    };
    const auto [greedy_doc, greedy_ms] = timed(hanvi::Segmentation::Greedy);
    const auto [frequency_doc, frequency_ms] = timed(hanvi::Segmentation::Frequency);
    std::println("convert: greedy {:.0f} ms, frequency {:.0f} ms", greedy_ms, frequency_ms);
    const auto greedy = words_of(*greedy_doc);
    const auto frequency = words_of(*frequency_doc);

    struct Pattern {
        size_t count = 0;
        std::string greedy_vn;
        std::string frequency_vn;
        std::string example;
    };
    std::map<std::pair<std::string, std::string>, Pattern> patterns;
    std::ofstream regions(out_dir / "regions.tsv", std::ios::binary);
    regions << "offset\tcontext\tgreedy\tfrequency\n";

    size_t regions_count = 0, region_chars = 0, region_words = 0;
    size_t a = 0, b = 0;
    while (a < greedy.size() && b < frequency.size()) {
        if (greedy[a].offset == frequency[b].offset && greedy[a].end == frequency[b].end) {
            ++a;
            ++b;
            continue;
        }
        const size_t start = std::min(greedy[a].offset, frequency[b].offset);
        const size_t from_a = a, from_b = b;
        size_t end_a = greedy[a].end, end_b = frequency[b].end;
        while (end_a != end_b) {
            if (end_a < end_b) {
                if (++a == greedy.size()) break;
                end_a = greedy[a].end;
            } else {
                if (++b == frequency.size()) break;
                end_b = frequency[b].end;
            }
        }
        if (a == greedy.size() || b == frequency.size()) break;
        ++a;
        ++b;

        ++regions_count;
        region_chars += end_a - start;
        region_words += a - from_a;

        size_t ctx_from = start >= 12 ? start - 12 : 0;
        size_t ctx_to = std::min(text.size(), end_a + 12);
        if (ctx_from > 0 && hanvi::is_low_surrogate(text[ctx_from])) --ctx_from;
        if (ctx_to < text.size() && hanvi::is_low_surrogate(text[ctx_to])) ++ctx_to;
        std::u16string context = text.substr(ctx_from, ctx_to - ctx_from);
        std::ranges::replace(context, u'\n', u' ');
        const std::string context8 = hanvi::to_utf8(context);

        auto &pattern = patterns[{cut(greedy, from_a, a, false), cut(frequency, from_b, b, false)}];
        if (pattern.count++ == 0) {
            pattern.greedy_vn = cut(greedy, from_a, a, true);
            pattern.frequency_vn = cut(frequency, from_b, b, true);
            pattern.example = context8;
        }
        regions << start << '\t' << tsv_field(context8) << '\t'
                << tsv_field(cut(greedy, from_a, a, true)) << '\t'
                << tsv_field(cut(frequency, from_b, b, true)) << '\n';
    }

    if (dump) {
        for (const auto &[name, words]: {std::pair{"greedy", &greedy}, std::pair{"frequency", &frequency}}) {
            std::ofstream out(out_dir / std::format("{}_words.tsv", name), std::ios::binary);
            for (const Word &w: *words) {
                out << w.offset << '\t' << hanvi::to_utf8(w.token->cn) << '\t'
                        << tsv_field(hanvi::to_utf8(w.token->vn)) << '\n';
            }
        }
    }

    std::vector<const decltype(patterns)::value_type *> sorted;
    for (const auto &entry: patterns) sorted.push_back(&entry);
    std::ranges::stable_sort(sorted, std::greater{}, [](const auto *e) { return e->second.count; });
    std::ofstream pattern_file(out_dir / "patterns.tsv", std::ios::binary);
    pattern_file << "count\tgreedy\tfrequency\texample\n";
    for (const auto *entry: sorted) {
        pattern_file << entry->second.count << '\t' << tsv_field(entry->second.greedy_vn) << '\t'
                << tsv_field(entry->second.frequency_vn) << '\t' << tsv_field(entry->second.example) << '\n';
    }

    size_t han_chars = 0;
    for (const char16_t c: text) han_chars += hanvi::is_han_unit(c);
    std::println("text: {} UTF-16 units, {} Han characters", text.size(), han_chars);
    std::println("words: greedy {}, frequency {}", greedy.size(), frequency.size());
    std::println("disagreements: {} ({} distinct), covering {} characters ({:.2f}%) and {} greedy words ({:.2f}%)",
                 regions_count, patterns.size(), region_chars, 100.0 * region_chars / std::max<size_t>(han_chars, 1),
                 region_words, 100.0 * region_words / std::max<size_t>(greedy.size(), 1));
    hanvi::close_db();
    return 0;
}
