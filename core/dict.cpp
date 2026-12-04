#include "dict.h"
#include "history.h"
#include "sqlite_helper.h"
#include "unicode_utils.h"
#include <array>
#include <filesystem>
#include <future>
#include <system_error>
#include <thread>
#include <mutex>
#include <numeric>
#include <iostream>

namespace hanvi {
    std::array<char16_t, 0x10000> detail::punctuation_table = [] {
        std::array<char16_t, 0x10000> table;
        std::iota(table.begin(), table.end(), 0);
        return table;
    }();

    static sqlite3 *g_db = nullptr;
    static std::string g_db_path = "dict.db";
    static std::mutex g_db_mutex;

    bool init_db(const std::string &db_path) {
        std::lock_guard lock(g_db_mutex);
        if (g_db) return true;

        g_db_path = db_path;
        if (sqlite3_open_v2(g_db_path.c_str(), &g_db,
                            SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK) {
            std::cerr << "Failed to open database: " << g_db_path << std::endl;
            sqlite3_close(g_db);
            g_db = nullptr;
            return false;
        }

        // A plain rollback journal: WAL needs shared memory that not every target (e.g. browsers) has.
        char *errmsg = nullptr;
        sqlite3_exec(g_db, "PRAGMA foreign_keys = ON; PRAGMA journal_mode = DELETE;", nullptr, nullptr, &errmsg);
        if (errmsg) sqlite3_free(errmsg);

        sqlite3_exec(
            g_db,
            "CREATE TABLE IF NOT EXISTS variants (original TEXT PRIMARY KEY, canonical TEXT NOT NULL) WITHOUT ROWID;",
            nullptr, nullptr, nullptr);
        create_history_table(g_db);
        return true;
    }

    bool close_db() {
        std::lock_guard lock(g_db_mutex);
        if (g_db) {
            if (sqlite3_close(g_db) != SQLITE_OK) return false;
            g_db = nullptr;
        }
        return true;
    }

    sqlite3 *get_db_handle() {
        if (!g_db) init_db();
        return g_db;
    }

    bool save_db_copy(const std::string &path) {
        sqlite3 *db = get_db_handle();
        if (!db) return false;

        sqlite3 *dest = nullptr;
        bool ok = sqlite3_open_v2(path.c_str(), &dest, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr) ==
                  SQLITE_OK;
        if (ok) {
            sqlite3_backup *backup = sqlite3_backup_init(dest, "main", db, "main");
            ok = backup && sqlite3_backup_step(backup, -1) == SQLITE_DONE;
            ok = sqlite3_backup_finish(backup) == SQLITE_OK && ok;
        }
        sqlite3_close(dest);
        return ok;
    }

    bool export_db(const std::string &path) {
        sqlite3 *db = get_db_handle();
        if (!db) return false;

        // VACUUM INTO writes a compact copy, without the free pages that may still hold old rows;
        // secure_delete then zeroes the history's pages rather than just freeing them.
        std::error_code error;
        std::filesystem::remove(path, error);
        const SqliteStmt vacuum(db, "VACUUM INTO ?");
        vacuum.bind_text(1, path);
        if (vacuum.exec() != SQLITE_DONE) return false;

        sqlite3 *copy = nullptr;
        const bool ok = sqlite3_open_v2(path.c_str(), &copy, SQLITE_OPEN_READWRITE, nullptr) == SQLITE_OK &&
                  sqlite3_exec(copy, "PRAGMA secure_delete = ON; DELETE FROM history;", nullptr, nullptr,
                               nullptr) == SQLITE_OK;
        sqlite3_close(copy);
        return ok;
    }

    bool is_dictionary_db(const std::string &path) {
        // Opening succeeds for any file; preparing a statement is what reads the schema. Every
        // table loading reads must exist with its columns (variants is created on open if missing).
        constexpr std::array queries = {
            "SELECT original, translated FROM sv_readings",
            "SELECT original, normalized FROM punctuations",
            "SELECT original, translated FROM names",
            "SELECT original, translated FROM phrases",
            "SELECT original_start, original_end, translated_start, translated_end FROM grammar_rules",
            "SELECT id, title FROM name_sets",
            "SELECT original, translated, set_id FROM name_set_entries",
        };
        sqlite3 *db = nullptr;
        bool ok = sqlite3_open_v2(path.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK;
        for (const char *sql: queries) {
            ok = ok && SqliteStmt(db, sql).is_valid();
        }
        if (ok) {
            const SqliteStmt check(db, "PRAGMA quick_check(1)");
            ok = check.step() && check.column_text(0) == "ok";
        }
        sqlite3_close(db);
        return ok;
    }

    int db_change_count() {
        sqlite3 *db = get_db_handle();
        return db ? sqlite3_total_changes(db) : 0;
    }

    static void load_name_sets_data() {
        name_sets.clear();
        sqlite3 *db = get_db_handle();
        if (!db) return;

        const SqliteStmt stmt(db, "SELECT id, title FROM name_sets");
        while (stmt.step()) {
            int id = stmt.column_int(0);
            auto title = stmt.column_text16(1);
            name_sets.emplace_back(id, std::u16string(title));
        }
    }

    static void load_sv_readings(sqlite3 *db) {
        std::unique_lock lock(sv_readings_mutex);
        const SqliteStmt stmt(db, "SELECT original, translated FROM sv_readings");
        while (stmt.step()) {
            auto orig = stmt.column_text16(0);
            if (!orig.empty()) {
                if (orig.front() == 0xFEFF) {
                    orig.remove_prefix(1);
                }
                if (!orig.empty()) {
                    char32_t cp = orig[0];
                    if (is_high_surrogate(orig[0]) && orig.size() >= 2 && is_low_surrogate(orig[1])) {
                        cp = to_code_point(orig[0], orig[1]);
                    }
                    auto trans = stmt.column_text16(1);
                    sv_readings.insert_or_assign(cp, std::u16string(trans));
                }
            }
        }
    }

    detail::SvReading detail::find_sv_reading(const char32_t cp) {
        if (const auto it = sv_readings.find(cp); it != sv_readings.end()) return {.text = it->second};
        if (const auto variant = variants.find(cp); variant != variants.end()) {
            if (const auto it = sv_readings.find(utf16_code_point_at(variant->second, 0)); it != sv_readings.end()) {
                return {.text = it->second, .is_variant = true};
            }
            return {.text = {}, .is_variant = true};
        }
        return {};
    }

    std::u16string sv_character_reading(const char32_t cp) {
        const std::shared_lock lock(sv_readings_mutex);
        return std::u16string(detail::find_sv_reading(cp).text);
    }

    std::u16string sv_reading_text(const std::u16string_view text) {
        const std::shared_lock lock(sv_readings_mutex);
        std::u16string reading;
        for (size_t idx = 0; idx < text.size();) {
            const char32_t cp = utf16_code_point_at(text, idx);
            const size_t length = cp > 0xFFFF ? 2 : 1;
            const auto sv = detail::find_sv_reading(cp).text;
            reading += sv.empty() ? text.substr(idx, length) : sv;
            idx += length;

            if (idx == text.size()) break;
            const char32_t next_cp = utf16_code_point_at(text, idx);
            // Keep runs of unknown supplementary characters (such as emoji) together.
            if (length == 2 && sv.empty() && next_cp > 0xFFFF && detail::find_sv_reading(next_cp).text.empty()) continue;
            reading += u' ';
        }
        return reading;
    }

    static void load_punctuations(sqlite3 *db) {
        auto &table = detail::punctuation_table;
        std::iota(table.begin(), table.end(), 0);
        const SqliteStmt stmt(db, "SELECT original, normalized FROM punctuations");
        while (stmt.step()) {
            auto orig = stmt.column_text16(0);
            auto norm = stmt.column_text16(1);
            if (!orig.empty() && !norm.empty()) {
                table[orig[0]] = norm[0];
            }
        }
    }

    static void load_trie(sqlite3 *db) {
        {
            // Both tables are keyed by original, so they come sorted without a sort. Merged by their
            // UTF-8 bytes, which is how SQLite orders them, the dictionary gets every key in order.
            SqliteStmt names(db, "SELECT original, translated FROM names ORDER BY original");
            SqliteStmt phrases(db, "SELECT original, translated FROM phrases ORDER BY original");
            DictionaryLoader loader(dictionary);
            bool more_names = names.step();
            bool more_phrases = phrases.step();
            while (more_names || more_phrases) {
                const bool name = more_names && (!more_phrases || names.column_text(0) <= phrases.column_text(0));
                SqliteStmt &stmt = name ? names : phrases;
                loader.add(stmt.column_text(0), name ? Priority::NAME : Priority::PHRASE, stmt.column_text(1));
                (name ? more_names : more_phrases) = stmt.step();
            }
        }
        {
            // Optional: a dictionary from before segment_weights converts with greedy segmentation.
            // segment_settings says what the weights were computed with; without it, jieba's.
            if (const SqliteStmt setting(db, "SELECT value FROM segment_settings WHERE name = 'unseen_weight'");
                setting.is_valid() && setting.step()) {
                dictionary.set_unseen_weight(static_cast<int16_t>(setting.column_int(0)));
            }
            const SqliteStmt stmt(db, "SELECT original, weight FROM segment_weights");
            if (stmt.is_valid()) {
                while (stmt.step()) {
                    dictionary.set_weight(stmt.column_text16(0), static_cast<int16_t>(stmt.column_int(1)));
                }
            }
            dictionary.compose_weights();
        }
        {
            const SqliteStmt stmt(
                db, "SELECT original_start, original_end, translated_start, translated_end FROM grammar_rules");
            while (stmt.step()) {
                dictionary.insert_rule(stmt.column_text16(0), stmt.column_text16(1),
                                       stmt.column_text16(2), stmt.column_text16(3));
            }
        }
    }

    static void load_variants(sqlite3 *db) {
        const SqliteStmt stmt(db, "SELECT original, canonical FROM variants");
        if (stmt.is_valid()) {
            while (stmt.step()) {
                auto orig = stmt.column_text16(0);
                auto canon = stmt.column_text16(1);
                if (!orig.empty() && !canon.empty()) {
                    if (orig.front() == 0xFEFF) orig.remove_prefix(1);
                    if (!orig.empty()) {
                        char32_t cp = orig[0];
                        if (is_high_surrogate(orig[0]) && orig.size() >= 2 && is_low_surrogate(orig[1])) {
                            cp = to_code_point(orig[0], orig[1]);
                        }
                        variants.insert_or_assign(cp, std::u16string(canon));
                    }
                }
            }
        }
    }

    static void load_global_data(const std::function<void()> &on_finished) {
        auto do_load = [path = g_db_path, on_finished]() {
            // Each part loads through its own connection; in parallel where threads are
            // available, otherwise deferred to get() and run one after another.
            constexpr std::array loaders = {load_sv_readings, load_punctuations, load_trie, load_variants};
            std::vector<std::future<void> > loading;
            loading.reserve(loaders.size());
            for (const auto load: loaders) {
                loading.push_back(std::async(std::launch::async | std::launch::deferred, [&path, load] {
                    sqlite3 *db = nullptr;
                    if (sqlite3_open_v2(path.c_str(), &db, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, nullptr) ==
                        SQLITE_OK) {
                        load(db);
                    }
                    sqlite3_close(db);
                }));
            }
            for (auto &part: loading) {
                part.get();
            }

            if (on_finished) {
                on_finished();
            }
        };

        if (!on_finished) {
            do_load();
            return;
        }
        try {
            std::thread(do_load).detach();
        } catch (const std::system_error &) {
            do_load(); // no threads on this target
        }
    }

    void load_dict(const std::function<void()> &on_finished) {
        init_db();
        load_name_sets_data();
        load_global_data(on_finished);
    }

    void load_dict(const std::string &db_path, const std::function<void()> &on_finished) {
        init_db(db_path);
        load_name_sets_data();
        load_global_data(on_finished);
    }

    void load_name_set(const int id) {
        current_name_set_id = id;
        name_set_dictionary = Dictionary();

        if (id == -1) return;

        sqlite3 *db = get_db_handle();
        if (!db) return;

        const SqliteStmt stmt(
            db, "SELECT original, translated FROM name_set_entries WHERE set_id = ? ORDER BY original");
        stmt.bind_int(1, id);

        DictionaryLoader loader(name_set_dictionary);
        while (stmt.step()) {
            loader.add(stmt.column_text(0), Priority::NAME, stmt.column_text(1));
        }
    }

    void reload_dict(const std::function<void()> &on_finished) {
        {
            std::unique_lock lock(sv_readings_mutex);
            sv_readings.clear();
        }
        variants.clear();
        std::iota(detail::punctuation_table.begin(), detail::punctuation_table.end(), 0);
        dictionary = Dictionary();
        name_sets.clear();

        load_name_sets_data();
        load_name_set(current_name_set_id);
        load_global_data(on_finished);
    }
} // namespace hanvi
