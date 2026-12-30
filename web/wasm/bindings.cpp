#include <emscripten/bind.h>
#include <emscripten/val.h>
#include <algorithm>
#include <vector>

#include "core/converter.h"
#include "core/db.h"
#include "core/dict.h"
#include "core/drive_codec.h"
#include "core/io.h"
#include "core/unicode_utils.h"

using emscripten::val;

namespace {
    template<typename Codec>
    val drive_codec(const val &bytes, const size_t limit, Codec codec) {
        const auto length = bytes["byteLength"].as<unsigned>();
        const auto byte_array = val::global("Uint8Array");
        if (length > limit) return byte_array.new_(0);

        std::string input(length, '\0');
        val(emscripten::typed_memory_view(input.size(), reinterpret_cast<uint8_t *>(input.data())))
            .call<void>("set", bytes);
        const auto output = codec(input);
        return byte_array.new_(val(emscripten::typed_memory_view(output.size(),
                                                                  reinterpret_cast<const uint8_t *>(output.data()))));
    }

    // Whether a space goes before each token when the paragraph is laid out in `role`,
    // following AlignedDocument::get_text_range.
    std::vector<bool> spaces_before(const Paragraph &paragraph, const LanguageRole role) {
        std::vector<bool> spaces(paragraph.tokens.size(), false);
        std::u16string text;
        bool in_quote = false;
        bool in_single_quote = false;
        bool trailing_space = false;
        const Token *last_tok = nullptr;
        const Token *prev_last_tok = nullptr;

        for (size_t t = 0; t < paragraph.tokens.size(); ++t) {
            const auto &tok = paragraph.tokens[t];
            const std::u16string &tok_str = tok.text(role);
            if (tok_str.empty()) continue;

            bool space = trailing_space;
            if (role != LanguageRole::Chinese &&
                Typography::should_insert_space_before(text, tok_str, in_quote, in_single_quote, last_tok, &tok,
                                                       prev_last_tok)) {
                text += u' ';
                space = true;
            }
            spaces[t] = space;
            text += tok_str;

            trailing_space = tok.has_trailing_space && text.back() != u' ';
            if (trailing_space) text += u' ';

            prev_last_tok = last_tok;
            last_tok = &tok;
        }
        return spaces;
    }

    // Token flags in a packed document; must match decodeDocument in web/src/core/packed.ts.
    enum : uint32_t {
        CnSpace = 1,
        SvSpace = 2,
        VnSpace = 4,
        IsRule = 8,
        HasRule = 16,
        Overridden = 32,
    };

    // A converted document packed into two flat arrays, so the bindings create two JS objects instead of
    // several per token (building those dominated convert()). `ints` holds the paragraph count, then per
    // paragraph its token count and per token: id, offset, flags, then the lengths of cn, sv, vn and, with
    // HasRule, of the rule's four strings. `chars` holds those strings back to back in the same order.
    std::vector<uint32_t> packed_ints;
    std::u16string packed_chars;

    void pack_string(const std::u16string &text) {
        packed_ints.push_back(static_cast<uint32_t>(text.size()));
        packed_chars += text;
    }

    val pack_document(const AlignedDocument &document) {
        packed_ints.clear();
        packed_chars.clear();
        packed_ints.push_back(static_cast<uint32_t>(document.paragraphs.size()));
        for (const auto &paragraph: document.paragraphs) {
            const auto cn_spaces = spaces_before(paragraph, LanguageRole::Chinese);
            const auto sv_spaces = spaces_before(paragraph, LanguageRole::SinoVietnamese);
            const auto vn_spaces = spaces_before(paragraph, LanguageRole::Vietnamese);

            packed_ints.push_back(static_cast<uint32_t>(paragraph.tokens.size()));
            for (size_t t = 0; t < paragraph.tokens.size(); ++t) {
                const auto &token = paragraph.tokens[t];
                const Rule *rule = token.rule;
                packed_ints.push_back(static_cast<uint32_t>(token.id));
                packed_ints.push_back(token.offset);
                packed_ints.push_back((cn_spaces[t] ? CnSpace : 0) | (sv_spaces[t] ? SvSpace : 0) |
                                      (vn_spaces[t] ? VnSpace : 0) | (token.is_rule() ? IsRule : 0) |
                                      (rule ? HasRule : 0) | (token.overridden ? Overridden : 0));
                pack_string(token.cn);
                pack_string(token.sv);
                pack_string(token.vn);
                if (rule) {
                    pack_string(rule->original_start);
                    pack_string(rule->original_end);
                    pack_string(rule->translation_start);
                    pack_string(rule->translation_end);
                }
            }
        }

        // Views into wasm memory: valid only until the next call into the module, so JS copies them at once.
        val result = val::object();
        result.set("ints", val(emscripten::typed_memory_view(packed_ints.size(), packed_ints.data())));
        result.set("chars", val(emscripten::typed_memory_view(packed_chars.size(),
                                                              reinterpret_cast<const uint16_t *>(packed_chars.data()))));
        val stale = val::array();
        for (const size_t index: document.stale_overrides) {
            stale.call<void>("push", static_cast<double>(index));
        }
        result.set("stale", stale);
        return result;
    }

    // Overrides from JS: an array of {offset, cn, vn}.
    std::vector<TokenOverride> overrides_from(const val &js_overrides) {
        std::vector<TokenOverride> overrides;
        const auto length = js_overrides["length"].as<unsigned>();
        overrides.reserve(length);
        for (unsigned i = 0; i < length; ++i) {
            const val entry = js_overrides[i];
            overrides.push_back(TokenOverride{
                .offset = static_cast<size_t>(entry["offset"].as<double>()),
                .cn = entry["cn"].as<std::u16string>(),
                .vn = entry["vn"].as<std::u16string>(),
            });
        }
        return overrides;
    }

    // embind marshals std::u16string to and from JS strings (both UTF-16) but not string views.
    std::u16string normalize(const std::u16string &text) {
        return normalize_text(text);
    }

    // text_offset: where text (a page) starts in the full text the overrides' offsets refer to.
    val convert_document(const std::u16string &text, const val &js_overrides, const double text_offset) {
        const auto overrides = overrides_from(js_overrides);
        return pack_document(*convert(text, nullptr,
                                      {.entries = overrides, .text_offset = static_cast<size_t>(text_offset)}));
    }

    std::u16string convert_plain_text(const std::u16string &text, const val &js_overrides) {
        const auto overrides = overrides_from(js_overrides);
        return convert_plain(text, nullptr, {.entries = overrides});
    }

    val list_name_sets() {
        val sets = val::array();
        for (const auto &[index, title]: name_sets) {
            val set = val::object();
            set.set("id", index);
            set.set("title", title);
            sets.call<void>("push", set);
        }
        return sets;
    }

    int active_name_set() {
        return current_name_set_id;
    }

    // The module is single-threaded, so loading runs inline and returns once the dictionaries are ready.
    void load_dictionaries(const std::string &db_path) {
        load_dict(db_path);
    }

    // Opens a database file that replaced the previous one (closed with closeDb) and reloads everything from it.
    // An active nameset the new file lacks is dropped.
    void reopen_dictionaries(const std::string &db_path) {
        init_db(db_path);
        reload_dict();
        if (current_name_set_id != -1 && !std::ranges::contains(name_sets, current_name_set_id, &NameSet::index)) {
            hanvi::load_name_set(-1);
        }
    }

    void reload_dictionaries() {
        reload_dict();
    }

    // Conversions segment by word frequency when on and the dictionary has segment weights.
    void set_frequency_segmentation(const bool enabled) {
        hanvi::segmentation = enabled ? hanvi::Segmentation::Frequency : hanvi::Segmentation::Greedy;
    }

    val optional_string(const ArenaText text) {
        return text.isNull() ? val::null() : val(text.str());
    }

    // Everything the dictionary popup shows for a key: its reading, its name (from the active
    // nameset when it has one, else the global one) and its phrase meanings in order.
    val lookup(const std::u16string &key) {
        val result = val::object();
        result.set("svReading", hanvi::sv_reading_text(key));
        if (hanvi::is_single_chinese_character(key)) {
            const auto cp = hanvi::utf16_code_point_at(key, 0);
            result.set("svCharacterReading", hanvi::sv_character_reading(cp));
            result.set("variantOf", hanvi::variant_of(cp));
        }

        const ExactResult global = dictionary.find_exact(key);
        ArenaText name = global.name;
        bool from_name_set = false;
        if (current_name_set_id != -1) {
            if (const ArenaText set_name = name_set_dictionary.find_exact(key).name; !set_name.isNull()) {
                name = set_name;
                from_name_set = true;
            }
        }
        result.set("name", optional_string(name));
        result.set("nameFromNameSet", from_name_set);

        val phrases = val::array();
        if (!global.full_phrase.isNull()) {
            for (const auto &meaning: global.full_phrase.split('\x1F')) {
                phrases.call<void>("push", meaning);
            }
        }
        result.set("phrases", phrases);
        return result;
    }

    void insert_entry(const int set_id, const std::u16string &key, const std::u16string &value, const int priority) {
        io_insert(set_id, key, value, static_cast<Priority>(priority));
    }

    bool set_sv_reading(const std::u16string &key, const std::u16string &value) {
        return hanvi::io_set_sv_reading(key, value);
    }

    bool set_variant(const std::u16string &key, const std::u16string &canonical) {
        return canonical.empty() ? io_remove_variant(key) : io_insert_variant(key, canonical);
    }

    void remove_entry(const int set_id, const std::u16string &key, const int priority) {
        io_remove(set_id, key, static_cast<Priority>(priority));
    }

    void remove_meaning(const std::u16string &key, const std::u16string &value) {
        io_remove_meaning(key, value);
    }

    void reorder_meanings(const std::u16string &key, const val &order) {
        io_reorder(key, emscripten::vecFromJSArray<std::u16string>(order));
    }

    val list_entries(const int set_id, const int priority, const std::u16string &filter, const int offset,
                     const int limit) {
        val entries = val::array();
        for (const auto &[original, translated]: db_list_entries(set_id, static_cast<Priority>(priority), filter,
                                                                 offset, limit)) {
            val entry = val::object();
            entry.set("original", original);
            entry.set("translated", translated);
            entries.call<void>("push", entry);
        }
        return entries;
    }

    int count_entries(const int set_id, const int priority) {
        return db_count_entries(set_id, static_cast<Priority>(priority));
    }

    val get_translation(const std::u16string &key, const int priority) {
        const auto translated = db_get_translation(key, static_cast<Priority>(priority));
        return translated ? val(*translated) : val::null();
    }

    // Entry counts keyed by nameset id.
    val name_set_entry_counts() {
        val counts = val::object();
        for (const auto &[id, count]: nameset_db_entry_counts()) {
            counts.set(id, count);
        }
        return counts;
    }

    // New nameset ids, or -1 when the title is taken (or an import holds duplicate keys).
    int create_name_set(const std::u16string &title) {
        return io_create_name_set(title).value_or(-1);
    }

    int import_name_set(const std::u16string &title, const val &js_entries) {
        std::vector<Entry> entries;
        const auto length = js_entries["length"].as<unsigned>();
        entries.reserve(length);
        for (unsigned i = 0; i < length; ++i) {
            const val entry = js_entries[i];
            entries.push_back(Entry{
                .original = entry["original"].as<std::u16string>(),
                .translated = entry["translated"].as<std::u16string>(),
            });
        }
        return io_import_name_set(title, entries).value_or(-1);
    }

    bool rename_name_set(const int id, const std::u16string &title) {
        return io_rename_name_set(id, title);
    }

    const char *kind_name(const HistoryKind kind) {
        switch (kind) {
            case HistoryKind::Name: return "name";
            case HistoryKind::Phrase: return "phrase";
            case HistoryKind::Variant: return "variant";
            case HistoryKind::SvReading: return "svReading";
        }
        return "";
    }

    const char *change_name(const HistoryChange change) {
        switch (change) {
            case HistoryChange::Add: return "add";
            case HistoryChange::Delete: return "delete";
            case HistoryChange::Edit: return "edit";
            case HistoryChange::Reorder: return "reorder";
            case HistoryChange::AddMeaning: return "addMeaning";
            case HistoryChange::RemoveMeaning: return "removeMeaning";
        }
        return "";
    }

    const char *state_name(const UndoState state) {
        switch (state) {
            case UndoState::Undoable: return "undoable";
            case UndoState::Undone: return "undone";
            case UndoState::ChangedLater: return "changedLater";
            case UndoState::ChangedOutside: return "changedOutside";
            case UndoState::NameSetDeleted: return "nameSetDeleted";
            case UndoState::WriteFailed: return "writeFailed";
        }
        return "";
    }

    val optional_string(const std::optional<std::u16string> &value) {
        return value ? val(*value) : val::null();
    }

    val list_history() {
        val actions = val::array();
        for (const auto &action: history_list()) {
            val js = val::object();
            js.set("id", action.id);
            js.set("time", static_cast<double>(action.time));
            js.set("kind", kind_name(action.kind));
            js.set("setId", action.set_id);
            js.set("original", action.original);
            js.set("before", optional_string(action.before));
            js.set("after", optional_string(action.after));
            js.set("change", change_name(action.change));
            js.set("meaning", action.meaning);
            js.set("state", state_name(action.state));
            js.set("changedBy", action.changed_by);
            actions.call<void>("push", js);
        }
        return actions;
    }

    std::string undo(const int id) {
        return state_name(io_undo(id));
    }
} // namespace

EMSCRIPTEN_BINDINGS (hanvi) {
    emscripten::function("initOpencc", &hanvi::init_opencc);
    emscripten::function("loadDict", &load_dictionaries);
    emscripten::function("reopenDict", &reopen_dictionaries);
    emscripten::function("reloadDict", &reload_dictionaries);
    emscripten::function("setFrequencySegmentation", &set_frequency_segmentation);
    emscripten::function("frequencySegmentationAvailable", &hanvi::frequency_segmentation_available);
    emscripten::function("closeDb", &hanvi::close_db);
    emscripten::function("saveDbCopy", &hanvi::save_db_copy);
    emscripten::function("compressDriveSnapshot", +[](const val &bytes) {
        return drive_codec(bytes, hanvi::max_compressed_snapshot_size, hanvi::compress_drive_snapshot);
    });
    emscripten::function("decompressDriveSnapshot", +[](const val &bytes) {
        return drive_codec(bytes, hanvi::max_compressed_snapshot_size, hanvi::decompress_drive_snapshot);
    });
    emscripten::function("compressDriveNovel", +[](const val &bytes, unsigned limit) {
        return drive_codec(bytes, limit, [limit](std::string_view plain) {
            return hanvi::compress_drive_payload(plain, limit);
        });
    });
    emscripten::function("decompressDriveNovel", +[](const val &bytes, unsigned limit) {
        return drive_codec(bytes, hanvi::drive_payload_bound(limit), [limit](std::string_view compressed) {
            return hanvi::decompress_drive_payload(compressed, limit);
        });
    });
    emscripten::function("exportDb", &hanvi::export_db);
    emscripten::function("dbChangeCount", &hanvi::db_change_count);
    emscripten::function("isDictionaryDb", &hanvi::is_dictionary_db);

    emscripten::function("normalize", &normalize);
    emscripten::function("convert", &convert_document);
    emscripten::function("convertPlain", &convert_plain_text);

    emscripten::function("nameSets", &list_name_sets);
    emscripten::function("activeNameSet", &active_name_set);
    emscripten::function("loadNameSet", &hanvi::load_name_set);
    emscripten::function("nameSetEntryCounts", &name_set_entry_counts);
    emscripten::function("createNameSet", &create_name_set);
    emscripten::function("importNameSet", &import_name_set);
    emscripten::function("renameNameSet", &rename_name_set);
    emscripten::function("deleteNameSet", &hanvi::io_delete_name_set);

    // Dictionary editing; priority is core's Priority (1 = phrase, 2 = name) and set id -1 is the global dictionary.
    emscripten::function("lookup", &lookup);
    emscripten::function("setSvReading", &set_sv_reading);
    emscripten::function("setVariant", &set_variant);
    emscripten::function("insertEntry", &insert_entry);
    emscripten::function("removeEntry", &remove_entry);
    emscripten::function("removeMeaning", &remove_meaning);
    emscripten::function("reorderMeanings", &reorder_meanings);
    emscripten::function("listEntries", &list_entries);
    emscripten::function("countEntries", &count_entries);
    emscripten::function("getTranslation", &get_translation);
    emscripten::function("history", &list_history);
    emscripten::function("undo", &undo);
    emscripten::function("clearHistory", &hanvi::history_clear);
}
