#include "db.h"
#include "dict.h"
#include "sqlite_helper.h"
#include <vector>
#include <string>

namespace hanvi {
    static std::vector<std::u16string_view> split_u16(std::u16string_view str, const char16_t sep) {
        std::vector<std::u16string_view> result;
        size_t start = 0;
        while (start < str.size()) {
            const size_t pos = str.find(sep, start);
            if (pos == std::u16string_view::npos) {
                result.push_back(str.substr(start));
                break;
            }
            result.push_back(str.substr(start, pos - start));
            start = pos + 1;
        }
        return result;
    }

    static std::u16string join_u16(const std::vector<std::u16string> &parts, const char16_t sep) {
        if (parts.empty()) return {};
        std::u16string res = parts[0];
        for (size_t i = 1; i < parts.size(); ++i) {
            res.push_back(sep);
            res += parts[i];
        }
        return res;
    }

    static const char *get_table_name(const Priority priority) {
        return priority == NAME ? "names" : "phrases";
    }

    bool db_insert(std::u16string_view key, std::u16string_view value, const Priority priority) {
        if (priority == NONE) return false;
        sqlite3 *db = get_db_handle();
        if (!db) return false;

        // A name has a single translation, loaded whole: replace it. Phrases keep a list of
        // meanings, with the new one first.
        if (priority == NAME) {
            const SqliteStmt upsert(db, "INSERT INTO names (original, translated) VALUES (?, ?) "
                                    "ON CONFLICT (original) DO UPDATE SET translated = excluded.translated");
            return upsert.bind_text16(1, key) && upsert.bind_text16(2, value) && upsert.exec() == SQLITE_DONE;
        }

        const SqliteStmt q(db, "SELECT translated FROM phrases WHERE original = ?");
        if (!q.bind_text16(1, key)) return false;
        const int status = q.exec();
        if (status == SQLITE_DONE) {
            const SqliteStmt insert(db, "INSERT INTO phrases (original, translated) VALUES (?, ?)");
            return insert.bind_text16(1, key) && insert.bind_text16(2, value) && insert.exec() == SQLITE_DONE;
        }
        if (status != SQLITE_ROW) return false;

        std::vector<std::u16string> items;
        items.emplace_back(value);
        for (const auto item: split_u16(q.column_text16(0), u'\x1F')) {
            if (item != value && !item.empty()) items.emplace_back(item);
        }
        const auto joined = join_u16(items, u'\x1F');
        const SqliteStmt update(db, "UPDATE phrases SET translated = ? WHERE original = ?");
        return update.bind_text16(1, joined) && update.bind_text16(2, key) && update.exec() == SQLITE_DONE;
    }

    bool db_reorder(const std::u16string_view key, const std::vector<std::u16string> &new_order) {
        sqlite3 *db = get_db_handle();
        if (!db) return false;

        const std::u16string joined = join_u16(new_order, u'\x1F');
        const SqliteStmt q(db, "INSERT OR REPLACE INTO phrases (original, translated) VALUES (?, ?)");
        return q.bind_text16(1, key) && q.bind_text16(2, joined) && q.exec() == SQLITE_DONE;
    }

    bool db_remove(const std::u16string_view key, const Priority priority) {
        if (priority == NONE) return false;
        sqlite3 *db = get_db_handle();
        if (!db) return false;

        const char *table = get_table_name(priority);
        const std::string sql = std::string("DELETE FROM ") + table + " WHERE original = ?";
        const SqliteStmt q(db, sql.c_str());
        return q.bind_text16(1, key) && q.exec() == SQLITE_DONE;
    }

    bool db_remove_meaning(const std::u16string_view key, const std::u16string_view value) {
        sqlite3 *db = get_db_handle();
        if (!db) return false;

        const SqliteStmt q(db, "SELECT translated FROM phrases WHERE original = ?");
        if (!q.bind_text16(1, key)) return false;
        const int status = q.exec();
        if (status != SQLITE_ROW) return status == SQLITE_DONE;

        std::vector<std::u16string> remaining;
        for (const auto item: split_u16(q.column_text16(0), u'\x1F')) {
            if (item != value && !item.empty()) remaining.emplace_back(item);
        }
        if (remaining.empty()) return db_remove(key, PHRASE);

        const auto joined = join_u16(remaining, u'\x1F');
        const SqliteStmt update(db, "UPDATE phrases SET translated = ? WHERE original = ?");
        return update.bind_text16(1, joined) && update.bind_text16(2, key) && update.exec() == SQLITE_DONE;
    }

    static std::string entries_source(const int set_id, const Priority priority) {
        if (set_id != -1) return "name_set_entries WHERE set_id = ?1";
        return std::string(get_table_name(priority)) + " WHERE TRUE";
    }

    std::vector<Entry> db_list_entries(const int set_id, const Priority priority, const std::u16string_view filter,
                                       const int offset, const int limit) {
        std::vector<Entry> entries;
        sqlite3 *db = get_db_handle();
        if (!db) return entries;

        std::string sql = "SELECT original, translated FROM " + entries_source(set_id, priority);
        if (!filter.empty()) sql += " AND (original LIKE ?2 OR translated LIKE ?2)";
        sql += " ORDER BY original LIMIT ?3 OFFSET ?4";

        const SqliteStmt q(db, sql.c_str());
        if (set_id != -1) q.bind_int(1, set_id);
        if (!filter.empty()) {
            std::u16string pattern = u"%";
            pattern += filter;
            pattern += u'%';
            q.bind_text16(2, pattern);
        }
        q.bind_int(3, limit);
        q.bind_int(4, offset);

        while (q.step()) {
            entries.push_back(Entry{
                .original = std::u16string(q.column_text16(0)),
                .translated = std::u16string(q.column_text16(1))
            });
        }
        return entries;
    }

    int db_count_entries(const int set_id, const Priority priority) {
        sqlite3 *db = get_db_handle();
        if (!db) return 0;

        const std::string sql = "SELECT COUNT(*) FROM " + entries_source(set_id, priority);
        const SqliteStmt q(db, sql.c_str());
        if (set_id != -1) q.bind_int(1, set_id);
        return q.step() ? q.column_int(0) : 0;
    }

    std::optional<std::u16string> db_get_translation(const std::u16string_view key, const Priority priority) {
        if (priority == NONE) return std::nullopt;
        sqlite3 *db = get_db_handle();
        if (!db) return std::nullopt;

        const std::string sql = std::string("SELECT translated FROM ") + get_table_name(priority) +
                                " WHERE original = ?";
        const SqliteStmt q(db, sql.c_str());
        q.bind_text16(1, key);
        if (!q.step()) return std::nullopt;
        return std::u16string(q.column_text16(0));
    }

    std::optional<int> db_segment_weight(const std::u16string_view key) {
        sqlite3 *db = get_db_handle();
        if (!db) return std::nullopt;

        // Absent in dictionaries from before segment_weights: preparing the query fails.
        const SqliteStmt q(db, "SELECT weight FROM segment_weights WHERE original = ?");
        if (!q.is_valid()) return std::nullopt;
        q.bind_text16(1, key);
        if (!q.step()) return std::nullopt;
        return q.column_int(0);
    }

    bool nameset_db_insert(const int set_id, const std::u16string_view key, const std::u16string_view value) {
        sqlite3 *db = get_db_handle();
        if (!db) return false;

        auto sql =
                "INSERT INTO name_set_entries (original, set_id, translated) "
                "VALUES (?, ?, ?) "
                "ON CONFLICT (set_id, original) "
                "DO UPDATE SET translated = excluded.translated";

        const SqliteStmt q(db, sql);
        return q.bind_text16(1, key) && q.bind_int(2, set_id) && q.bind_text16(3, value) && q.exec() == SQLITE_DONE;
    }

    bool nameset_db_remove(const int set_id, const std::u16string_view key) {
        sqlite3 *db = get_db_handle();
        if (!db) return false;

        const SqliteStmt q(db, "DELETE FROM name_set_entries WHERE set_id = ? AND original = ?");
        return q.bind_int(1, set_id) && q.bind_text16(2, key) && q.exec() == SQLITE_DONE;
    }

    std::unordered_map<int, int> nameset_db_entry_counts() {
        std::unordered_map<int, int> counts;
        sqlite3 *db = get_db_handle();
        if (!db) return counts;

        const SqliteStmt q(db, "SELECT set_id, COUNT(*) FROM name_set_entries GROUP BY set_id");
        while (q.step()) {
            counts.emplace(q.column_int(0), q.column_int(1));
        }
        return counts;
    }

    std::optional<int> nameset_db_create(const std::u16string_view title) {
        sqlite3 *db = get_db_handle();
        if (!db) return std::nullopt;

        const SqliteStmt q(db, "INSERT INTO name_sets (title) VALUES (?)");
        if (!q.bind_text16(1, title) || q.exec() != SQLITE_DONE) return std::nullopt;
        return static_cast<int>(sqlite3_last_insert_rowid(db));
    }

    std::optional<int> nameset_db_import(const std::u16string_view title, const std::vector<Entry> &entries) {
        sqlite3 *db = get_db_handle();
        if (!db) return std::nullopt;
        if (sqlite3_exec(db, "BEGIN", nullptr, nullptr, nullptr) != SQLITE_OK) return std::nullopt;

        const auto set_id = nameset_db_create(title);
        bool ok = set_id.has_value();
        if (ok) {
            const SqliteStmt q(db, "INSERT INTO name_set_entries (original, translated, set_id) VALUES (?, ?, ?)");
            for (const auto &[original, translated]: entries) {
                ok = q.bind_text16(1, original) && q.bind_text16(2, translated) && q.bind_int(3, *set_id) &&
                     q.exec() == SQLITE_DONE;
                if (!ok) break;
                q.reset();
            }
        }

        if (ok && sqlite3_exec(db, "COMMIT", nullptr, nullptr, nullptr) == SQLITE_OK) return set_id;
        sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
        return std::nullopt;
    }

    bool nameset_db_rename(const int set_id, const std::u16string_view title) {
        sqlite3 *db = get_db_handle();
        if (!db) return false;

        const SqliteStmt q(db, "UPDATE name_sets SET title = ? WHERE id = ?");
        return q.bind_text16(1, title) && q.bind_int(2, set_id) && q.exec() == SQLITE_DONE;
    }

    bool nameset_db_delete(const int set_id) {
        sqlite3 *db = get_db_handle();
        if (!db) return false;

        // name_set_entries rows go with it through ON DELETE CASCADE.
        const SqliteStmt q(db, "DELETE FROM name_sets WHERE id = ?");
        return q.bind_int(1, set_id) && q.exec() == SQLITE_DONE;
    }

    bool db_set_phrase(const std::u16string_view key, const std::optional<std::u16string_view> &value) {
        sqlite3 *db = get_db_handle();
        if (!db) return false;
        const SqliteStmt q(db, value
                                   ? "INSERT INTO phrases (original, translated) VALUES (?, ?) "
                                   "ON CONFLICT (original) DO UPDATE SET translated = excluded.translated"
                                   : "DELETE FROM phrases WHERE original = ?");
        return q.bind_text16(1, key) && (!value || q.bind_text16(2, *value)) && q.exec() == SQLITE_DONE;
    }

    bool db_set_sv_reading(const std::u16string_view key, const std::optional<std::u16string_view> &value) {
        sqlite3 *db = get_db_handle();
        if (!db) return false;
        const SqliteStmt q(db, value
                                   ? "INSERT INTO sv_readings (original, translated) VALUES (?, ?) "
                                   "ON CONFLICT (original) DO UPDATE SET translated = excluded.translated"
                                   : "DELETE FROM sv_readings WHERE original = ?");
        return q.bind_text16(1, key) && (!value || q.bind_text16(2, *value)) && q.exec() == SQLITE_DONE;
    }

    bool db_insert_variant(const std::u16string_view original, const std::u16string_view canonical) {
        sqlite3 *db = get_db_handle();
        if (!db) return false;

        const SqliteStmt q(db, "INSERT OR REPLACE INTO variants (original, canonical) VALUES (?, ?)");
        return q.bind_text16(1, original) && q.bind_text16(2, canonical) && q.exec() == SQLITE_DONE;
    }

    bool db_remove_variant(const std::u16string_view original) {
        sqlite3 *db = get_db_handle();
        if (!db) return false;

        const SqliteStmt q(db, "DELETE FROM variants WHERE original = ?");
        return q.bind_text16(1, original) && q.exec() == SQLITE_DONE;
    }
} // namespace hanvi
