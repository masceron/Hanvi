#pragma once
#include "structures.h"
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hanvi {
    bool db_insert(std::u16string_view key, std::u16string_view value, Priority priority);

    bool db_reorder(std::u16string_view key, const std::vector<std::u16string> &new_order);

    bool db_remove(std::u16string_view key, Priority priority);

    bool db_remove_meaning(std::u16string_view key, std::u16string_view value);

    std::vector<Entry> db_list_entries(int set_id, Priority priority, std::u16string_view filter, int offset,
                                       int limit);

    int db_count_entries(int set_id, Priority priority);

    std::optional<std::u16string> db_get_translation(std::u16string_view key, Priority priority);

    bool db_set_phrase(std::u16string_view key, const std::optional<std::u16string_view> &value);

    bool db_set_sv_reading(std::u16string_view key, const std::optional<std::u16string_view> &value);

    // The key's weight in segment_weights (a word frequency, whether or not the key is an entry).
    std::optional<int> db_segment_weight(std::u16string_view key);

    bool nameset_db_insert(int set_id, std::u16string_view key, std::u16string_view value);

    bool nameset_db_remove(int set_id, std::u16string_view key);

    std::unordered_map<int, int> nameset_db_entry_counts();

    std::optional<int> nameset_db_create(std::u16string_view title);

    std::optional<int> nameset_db_import(std::u16string_view title, const std::vector<Entry> &entries);

    bool nameset_db_rename(int set_id, std::u16string_view title);

    bool nameset_db_delete(int set_id);

    bool db_insert_variant(std::u16string_view original, std::u16string_view canonical);

    bool db_remove_variant(std::u16string_view original);
} // namespace hanvi

using hanvi::db_insert;
using hanvi::db_reorder;
using hanvi::db_remove;
using hanvi::db_remove_meaning;
using hanvi::db_list_entries;
using hanvi::db_count_entries;
using hanvi::db_get_translation;
using hanvi::db_segment_weight;
using hanvi::nameset_db_insert;
using hanvi::nameset_db_remove;
using hanvi::nameset_db_entry_counts;
using hanvi::nameset_db_create;
using hanvi::nameset_db_import;
using hanvi::nameset_db_rename;
using hanvi::nameset_db_delete;
using hanvi::db_insert_variant;
using hanvi::db_remove_variant;
