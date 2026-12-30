#include "io.h"
#include "db.h"
#include "dict.h"
#include "history.h"
#include "unicode_utils.h"
#include <mutex>

namespace hanvi {
    std::vector<std::u16string_view> paginate(const std::u16string_view input_text, const int min_length) {
        std::vector<std::u16string_view> pages;
        size_t cursor = 0;
        const size_t length = input_text.length();

        while (cursor < length) {
            const size_t target_end = cursor + min_length;

            if (target_end >= length) {
                pages.push_back(input_text.substr(cursor));
                break;
            }
            const size_t cutoff = input_text.find(u'\n', target_end);
            if (cutoff == std::u16string_view::npos) {
                pages.push_back(input_text.substr(cursor));
                break;
            } else {
                const size_t chunk_len = cutoff + 1 - cursor;
                pages.push_back(input_text.substr(cursor, chunk_len));

                cursor = cutoff + 1;
            }
        }

        return pages;
    }

    static HistoryKind kind_of(const int id, const Priority priority) {
        return id == -1 && priority == PHRASE ? HistoryKind::Phrase : HistoryKind::Name;
    }

    static void insert_global_in_memory(const std::u16string_view key, const std::u16string_view value,
                                        const Priority priority) {
        dictionary.insert(key, value, priority);
        if (dictionary.has_weights()) {
            if (const auto weight = db_segment_weight(key)) dictionary.set_weight(key, static_cast<int16_t>(*weight));
        }
    }

    // Normalization and reading lookup follow one mapping. Keep both ends free of chains.
    static bool write_variant(const std::u16string_view original, const std::u16string_view canonical) {
        if (!is_single_chinese_character(original) || !is_single_chinese_character(canonical) ||
            original == canonical || variants.contains(utf16_code_point_at(canonical, 0))) return false;
        for (const auto &entry: variants) {
            if (entry.second == original) return false;
        }
        return db_insert_variant(original, canonical);
    }

    static bool write_entry(const HistoryKind kind, const int set_id, const std::u16string_view key,
                            const std::optional<std::u16string> &value) {
        switch (kind) {
            case HistoryKind::Name:
                if (set_id == -1) {
                    return value ? db_insert(key, *value, NAME) : db_remove(key, NAME);
                }
                return value ? nameset_db_insert(set_id, key, *value) : nameset_db_remove(set_id, key);
            case HistoryKind::Phrase:
                return db_set_phrase(key, value);
            case HistoryKind::Variant:
                return value ? write_variant(key, *value) : db_remove_variant(key);
            case HistoryKind::SvReading:
                return db_set_sv_reading(key, value);
        }
        return false;
    }

    static void update_cache(const HistoryKind kind, const int set_id, const std::u16string_view key,
                             const std::optional<std::u16string> &value) {
        switch (kind) {
            case HistoryKind::Name:
                if (set_id == -1) {
                    if (value) insert_global_in_memory(key, *value, NAME);
                    else dictionary.remove(key, NAME);
                } else if (set_id == current_name_set_id) {
                    if (value) name_set_dictionary.insert(key, *value, NAME);
                    else name_set_dictionary.remove(key, NAME);
                }
                break;
            case HistoryKind::Phrase:
                // Inserting into an absent phrase stores the whole ordered list.
                dictionary.remove(key, PHRASE);
                if (value) insert_global_in_memory(key, *value, PHRASE);
                break;
            case HistoryKind::Variant: {
                const auto cp = utf16_code_point_at(key, 0);
                if (value) variants.insert_or_assign(cp, *value);
                else variants.erase(cp);
                break;
            }
            case HistoryKind::SvReading: {
                const auto cp = utf16_code_point_at(key, 0);
                if (value) sv_readings.insert_or_assign(cp, *value);
                else sv_readings.erase(cp);
                break;
            }
        }
    }

    template<typename Write>
    static bool edit_entry(const HistoryKind kind, const int set_id, const std::u16string_view key, Write write) {
        const std::unique_lock lock(sv_readings_mutex);
        HistoryRecord record(kind, set_id, key);
        if (!record.active() || !write() || !record.commit()) return false;
        update_cache(kind, set_id, key, record.committed_value());
        return true;
    }

    void io_insert(const int id, const std::u16string_view key, const std::u16string_view value,
                   const Priority priority) {
        if (priority == NONE) return;
        edit_entry(kind_of(id, priority), id, key, [&] {
            return id == -1 ? db_insert(key, value, priority) : nameset_db_insert(id, key, value);
        });
    }

    void io_reorder(const std::u16string_view key, const std::vector<std::u16string> &new_order) {
        edit_entry(HistoryKind::Phrase, -1, key, [&] { return db_reorder(key, new_order); });
    }

    void io_remove(const int id, const std::u16string_view key, const Priority priority) {
        if (priority == NONE) return;
        edit_entry(kind_of(id, priority), id, key, [&] {
            return id == -1 ? db_remove(key, priority) : nameset_db_remove(id, key);
        });
    }

    void io_remove_meaning(const std::u16string_view key, const std::u16string_view value) {
        edit_entry(HistoryKind::Phrase, -1, key, [&] { return db_remove_meaning(key, value); });
    }

    bool io_set_sv_reading(const std::u16string_view key, const std::u16string_view value) {
        if (!is_single_chinese_character(key) || value.empty() ||
            value.find_first_of(u" \t\r\n", 0) != std::u16string_view::npos)
            return false;
        return edit_entry(HistoryKind::SvReading, -1, key, [&] { return db_set_sv_reading(key, value); });
    }

    bool io_insert_variant(const std::u16string_view original, const std::u16string_view canonical) {
        return edit_entry(HistoryKind::Variant, -1, original, [&] { return write_variant(original, canonical); });
    }

    bool io_remove_variant(const std::u16string_view original) {
        if (!is_single_chinese_character(original)) return false;
        return edit_entry(HistoryKind::Variant, -1, original, [&] { return db_remove_variant(original); });
    }

    UndoState io_undo(const int id) {
        const std::unique_lock lock(sv_readings_mutex);
        sqlite3 *db = get_db_handle();
        if (!db || sqlite3_exec(db, "BEGIN", nullptr, nullptr, nullptr) != SQLITE_OK) {
            return UndoState::WriteFailed;
        }
        const auto undo = history_prepare_undo(id);
        if (!undo || undo->action.state != UndoState::Undoable) {
            sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
            return undo ? undo->action.state : UndoState::ChangedOutside;
        }
        const auto &action = undo->action;
        const auto &value = undo->value();
        if (!write_entry(action.kind, action.set_id, action.original, value) || !sqlite3_changes(db) ||
            !history_mark_undone(id, undo->rebased) ||
            sqlite3_exec(db, "COMMIT", nullptr, nullptr, nullptr) != SQLITE_OK) {
            sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
            return UndoState::WriteFailed;
        }
        update_cache(action.kind, action.set_id, action.original, value);
        return UndoState::Undoable;
    }

    static bool name_set_autocommit() {
        const auto db = get_db_handle();
        return db && sqlite3_get_autocommit(db);
    }

    std::optional<int> io_create_name_set(const std::u16string_view title) {
        const std::unique_lock lock(sv_readings_mutex);
        if (!name_set_autocommit()) return std::nullopt;
        const auto id = nameset_db_create(title);
        if (id) name_sets.emplace_back(*id, std::u16string(title));
        return id;
    }

    std::optional<int> io_import_name_set(const std::u16string_view title, const std::vector<Entry> &entries) {
        const std::unique_lock lock(sv_readings_mutex);
        const auto id = nameset_db_import(title, entries);
        if (id) name_sets.emplace_back(*id, std::u16string(title));
        return id;
    }

    bool io_rename_name_set(const int id, const std::u16string_view title) {
        const std::unique_lock lock(sv_readings_mutex);
        if (!name_set_autocommit() || !nameset_db_rename(id, title)) return false;
        for (auto &name_set: name_sets) {
            if (name_set.index == id) name_set.title = title;
        }
        return true;
    }

    void io_delete_name_set(const int id) {
        const std::unique_lock lock(sv_readings_mutex);
        if (!name_set_autocommit() || !nameset_db_delete(id)) return;
        std::erase_if(name_sets, [id](const NameSet &name_set) { return name_set.index == id; });
        if (id == current_name_set_id) load_name_set(-1);
    }
} // namespace hanvi
