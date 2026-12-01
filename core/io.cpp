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

    static char32_t variant_code_point(const std::u16string_view original) {
        if (is_high_surrogate(original[0]) && original.size() >= 2 && is_low_surrogate(original[1])) {
            return to_code_point(original[0], original[1]);
        }
        return original[0];
    }

    static void insert_variant(const std::u16string_view original, const std::u16string_view canonical) {
        variants.insert_or_assign(variant_code_point(original), std::u16string(canonical));
        db_insert_variant(original, canonical);
    }

    static void remove_variant(const std::u16string_view original) {
        variants.erase(variant_code_point(original));
        db_remove_variant(original);
    }

    // A known frequency takes precedence over the weight that insertion composes from the word's parts.
    static void insert_global_in_memory(const std::u16string_view key, const std::u16string_view value,
                                        const Priority priority) {
        dictionary.insert(key, value, priority);
        if (dictionary.has_weights()) {
            if (const auto weight = db_segment_weight(key)) dictionary.set_weight(key, static_cast<int16_t>(*weight));
        }
    }

    static void insert_global(const std::u16string_view key, const std::u16string_view value, const Priority priority) {
        insert_global_in_memory(key, value, priority);
        db_insert(key, value, priority);
    }

    // Makes the key hold exactly `value` (nullopt: absent). Phrase and reading caches update after commit.
    static bool restore(const HistoryKind kind, const int set_id, const std::u16string_view key,
                        const std::optional<std::u16string> &value) {
        switch (kind) {
            case HistoryKind::Name:
                if (set_id == -1) {
                    if (value) {
                        insert_global(key, *value, NAME);
                    } else {
                        dictionary.remove(key, NAME);
                        db_remove(key, NAME);
                    }
                } else {
                    if (value) {
                        if (set_id == current_name_set_id) name_set_dictionary.insert(key, *value, NAME);
                        nameset_db_insert(set_id, key, *value);
                    } else {
                        if (set_id == current_name_set_id) name_set_dictionary.remove(key, NAME);
                        nameset_db_remove(set_id, key);
                    }
                }
                break;
            case HistoryKind::Phrase:
                return db_set_phrase(key, value);
            case HistoryKind::Variant:
                if (value) {
                    insert_variant(key, *value);
                } else {
                    remove_variant(key);
                }
                break;
            case HistoryKind::SvReading:
                return db_set_sv_reading(key, value);
        }
        return true;
    }

    void io_insert(const int id, const std::u16string_view key, const std::u16string_view value,
                   const Priority priority) {
        if (priority == NONE) return;
        HistoryRecord record(kind_of(id, priority), id, key);
        if (id == -1) {
            insert_global(key, value, priority);
        } else {
            if (id == current_name_set_id) name_set_dictionary.insert(key, value, priority);
            nameset_db_insert(id, key, value);
        }
    }

    void io_reorder(const std::u16string_view key, const std::vector<std::u16string> &new_order) {
        HistoryRecord record(HistoryKind::Phrase, -1, key);
        dictionary.reorder(key, new_order);
        db_reorder(key, new_order);
    }

    void io_remove(const int id, const std::u16string_view key, const Priority priority) {
        if (priority == NONE) return;
        HistoryRecord record(kind_of(id, priority), id, key);
        if (id == -1) {
            dictionary.remove(key, priority);
            db_remove(key, priority);
        } else {
            if (id == current_name_set_id) name_set_dictionary.remove(key, priority);
            nameset_db_remove(id, key);
        }
    }

    void io_remove_meaning(const std::u16string_view key, const std::u16string_view value) {
        HistoryRecord record(HistoryKind::Phrase, -1, key);
        dictionary.remove_meaning(key, value);
        db_remove_meaning(key, value);
    }

    bool io_set_sv_reading(const std::u16string_view key, const std::u16string_view value) {
        if (!is_single_chinese_character(key) || value.empty() ||
            value.find_first_of(u" \t\r\n", 0) != std::u16string_view::npos) return false;
        const std::unique_lock lock(sv_readings_mutex);
        HistoryRecord record(HistoryKind::SvReading, -1, key);
        if (!record.active()) return false;
        if (!db_set_sv_reading(key, value)) {
            record.rollback();
            return false;
        }
        if (!record.commit()) return false;
        sv_readings.insert_or_assign(utf16_code_point_at(key, 0), std::u16string(value));
        return true;
    }

    void io_insert_variant(const std::u16string_view original, const std::u16string_view canonical) {
        if (original.empty() || canonical.empty()) return;
        HistoryRecord record(HistoryKind::Variant, -1, original);
        insert_variant(original, canonical);
    }

    void io_remove_variant(const std::u16string_view original) {
        if (original.empty()) return;
        HistoryRecord record(HistoryKind::Variant, -1, original);
        remove_variant(original);
    }

    UndoState io_undo(const int id) {
        const std::unique_lock lock(sv_readings_mutex);
        sqlite3 *db = get_db_handle();
        if (sqlite3_exec(db, "SAVEPOINT history_undo", nullptr, nullptr, nullptr) != SQLITE_OK) {
            return UndoState::WriteFailed;
        }
        const auto undo = history_prepare_undo(id);
        if (!undo || undo->action.state != UndoState::Undoable) {
            sqlite3_exec(db, "RELEASE history_undo", nullptr, nullptr, nullptr);
            return undo ? undo->action.state : UndoState::ChangedOutside;
        }
        const auto &action = undo->action;
        const auto &value = undo->value();
        if (!restore(action.kind, action.set_id, action.original, value) ||
            !history_mark_undone(id, undo->rebased) ||
            sqlite3_exec(db, "RELEASE history_undo", nullptr, nullptr, nullptr) != SQLITE_OK) {
            sqlite3_exec(db, "ROLLBACK TO history_undo; RELEASE history_undo", nullptr, nullptr, nullptr);
            return UndoState::WriteFailed;
        }
        if (action.kind == HistoryKind::Phrase) {
            // Inserting into an absent phrase stores the whole ordered list.
            dictionary.remove(action.original, PHRASE);
            if (value) insert_global_in_memory(action.original, *value, PHRASE);
        } else if (action.kind == HistoryKind::SvReading) {
            const auto cp = utf16_code_point_at(action.original, 0);
            if (value) {
                sv_readings.insert_or_assign(cp, *value);
            } else {
                sv_readings.erase(cp);
            }
        }
        return UndoState::Undoable;
    }

    std::optional<int> io_create_name_set(const std::u16string_view title) {
        const auto id = nameset_db_create(title);
        if (id) name_sets.emplace_back(*id, std::u16string(title));
        return id;
    }

    std::optional<int> io_import_name_set(const std::u16string_view title, const std::vector<Entry> &entries) {
        const auto id = nameset_db_import(title, entries);
        if (id) name_sets.emplace_back(*id, std::u16string(title));
        return id;
    }

    bool io_rename_name_set(const int id, const std::u16string_view title) {
        if (!nameset_db_rename(id, title)) return false;
        for (auto &name_set: name_sets) {
            if (name_set.index == id) name_set.title = title;
        }
        return true;
    }

    void io_delete_name_set(const int id) {
        nameset_db_delete(id);
        std::erase_if(name_sets, [id](const NameSet &name_set) { return name_set.index == id; });
        if (id == current_name_set_id) load_name_set(-1);
    }
} // namespace hanvi
