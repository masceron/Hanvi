#pragma once

#include <array>
#include <unordered_map>
#include <vector>
#include <string>
#include <functional>
#include <shared_mutex>
#include <string_view>
#include <sqlite3.h>
#include "structures.h"

namespace hanvi {
    inline std::unordered_map<char32_t, std::u16string> sv_readings;
    inline std::shared_mutex sv_readings_mutex;
    inline std::unordered_map<char32_t, std::u16string> variants;
    inline Dictionary dictionary;
    inline Dictionary name_set_dictionary;
    inline int current_name_set_id = -1;
    inline std::vector<NameSet> name_sets;

    bool init_db(const std::string &db_path = "dict.db");

    bool close_db();

    sqlite3 *get_db_handle();

    bool save_db_copy(const std::string &path);

    // A copy for handing out: like save_db_copy, but without the edit history. Replaces the file.
    bool export_db(const std::string &path);

    int db_change_count();

    // For display in the dictionary popup. Unknown characters keep their source text.
    std::u16string sv_reading_text(std::u16string_view text);

    std::u16string sv_character_reading(char32_t cp);

    // Empty when the character has no variant mapping.
    std::u16string variant_of(char32_t cp);

    // Whether the file is an intact SQLite database with the tables a dictionary needs.
    bool is_dictionary_db(const std::string &path);

    void load_dict(const std::function<void()> &on_finished = nullptr);

    void load_dict(const std::string &db_path, const std::function<void()> &on_finished = nullptr);

    void load_name_set(int id);

    void reload_dict(const std::function<void()> &on_finished = nullptr);

    namespace detail {
        // The text is null for a missing reading and may be empty for a stored reading.
        struct SvReading {
            std::u16string_view text;
            bool is_variant = false;
        };

        // The caller holds sv_readings_mutex.
        [[nodiscard]] SvReading find_sv_reading(char32_t cp);

        extern std::array<char16_t, 0x10000> punctuation_table;

        inline char16_t normalize_punctuation(const char16_t ch) noexcept {
            return punctuation_table[ch];
        }
    }
} // namespace hanvi

using hanvi::sv_readings;
using hanvi::variants;
using hanvi::dictionary;
using hanvi::name_set_dictionary;
using hanvi::current_name_set_id;
using hanvi::name_sets;
using hanvi::init_db;
using hanvi::close_db;
using hanvi::save_db_copy;
using hanvi::export_db;
using hanvi::db_change_count;
using hanvi::is_dictionary_db;
using hanvi::load_dict;
using hanvi::load_name_set;
using hanvi::reload_dict;
