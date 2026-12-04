#include "history.h"
#include "dict.h"
#include "sqlite_helper.h"
#include <algorithm>
#include <expected>
#include <map>
#include <ranges>
#include <tuple>

namespace hanvi {
    // The value the key holds now, read from the database rather than the dictionaries in
    // memory, so that changes made outside Hanvi count.
    static std::expected<std::optional<std::u16string>, int> stored_value(
        sqlite3 *db, const HistoryKind kind, const int set_id, const std::u16string_view original) {
        auto sql = "SELECT canonical FROM variants WHERE original = ?1";
        if (kind == HistoryKind::SvReading) {
            sql = "SELECT translated FROM sv_readings WHERE original = ?1";
        } else if (kind == HistoryKind::Phrase) {
            sql = "SELECT translated FROM phrases WHERE original = ?1";
        } else if (kind == HistoryKind::Name) {
            sql = set_id == -1
                      ? "SELECT translated FROM names WHERE original = ?1"
                      : "SELECT translated FROM name_set_entries WHERE original = ?1 AND set_id = ?2";
        }
        const SqliteStmt q(db, sql);
        if (!q.bind_text16(1, original) || (kind == HistoryKind::Name && set_id != -1 && !q.bind_int(2, set_id))) {
            return std::unexpected(sqlite3_errcode(db));
        }
        const int status = q.exec();
        if (status == SQLITE_DONE) return std::nullopt;
        if (status != SQLITE_ROW) return std::unexpected(status);
        return std::u16string(q.column_text16(0));
    }

    static bool name_set_exists(sqlite3 *db, const int set_id) {
        const SqliteStmt q(db, "SELECT 1 FROM name_sets WHERE id = ?");
        q.bind_int(1, set_id);
        return q.step();
    }

    static std::vector<std::u16string_view> meanings(const std::u16string_view value) {
        std::vector<std::u16string_view> list;
        size_t start = 0;
        while (start <= value.size()) {
            const size_t end = std::min(value.find(u'\x1F', start), value.size());
            list.push_back(value.substr(start, end - start));
            start = end + 1;
        }
        return list;
    }

    static std::optional<std::u16string> phrase_value(const std::vector<std::u16string_view> &list) {
        if (list.empty()) return std::nullopt;
        std::u16string value(list.front());
        for (const auto meaning: list | std::views::drop(1)) {
            value += u'\x1F';
            value += meaning;
        }
        return value;
    }

    static bool meaning_edit(const HistoryAction &action) {
        return action.change == HistoryChange::AddMeaning || action.change == HistoryChange::RemoveMeaning;
    }

    static void derive_change(HistoryAction &action) {
        if (!action.before) {
            action.change = HistoryChange::Add;
            return;
        }
        if (!action.after) {
            action.change = HistoryChange::Delete;
            return;
        }
        action.change = HistoryChange::Edit;
        if (action.kind != HistoryKind::Phrase) return;

        const auto before = meanings(*action.before);
        const auto after = meanings(*action.after);
        if (before.size() == after.size() && std::ranges::is_permutation(before, after)) {
            action.change = HistoryChange::Reorder;
        } else if (after.size() == before.size() + 1 && !std::ranges::contains(before, after.front()) &&
                   std::ranges::equal(after | std::views::drop(1), before)) {
            // A new meaning goes first.
            action.change = HistoryChange::AddMeaning;
            action.meaning = after.front();
        } else if (before.size() == after.size() + 1) {
            const auto diverge = std::ranges::mismatch(before, after).in1 - before.begin();
            if (std::ranges::count(before, before[diverge]) == 1 &&
                std::ranges::equal(before | std::views::drop(diverge + 1), after | std::views::drop(diverge))) {
                action.change = HistoryChange::RemoveMeaning;
                action.meaning = before[diverge];
            }
        }
    }

    static std::optional<std::u16string> optional_text(const SqliteStmt &q, const int col) {
        if (sqlite3_column_type(q.get(), col) == SQLITE_NULL) return std::nullopt;
        return std::u16string(q.column_text16(col));
    }

    static HistoryAction read_action(const SqliteStmt &q) {
        HistoryAction action;
        action.id = q.column_int(0);
        action.time = sqlite3_column_int64(q.get(), 1);
        action.kind = static_cast<HistoryKind>(q.column_int(2));
        action.set_id = q.column_int(3);
        action.original = q.column_text16(4);
        action.before = optional_text(q, 5);
        action.after = optional_text(q, 6);
        action.state = q.column_int(7) ? UndoState::Undone : UndoState::Undoable;
        derive_change(action);
        return action;
    }

    // Later edits to this key, newest first, excluding edits that have already been undone.
    static void set_undo_state(sqlite3 *db, HistoryAction &action,
                               const std::vector<const HistoryAction *> &later) {
        if (action.state == UndoState::Undone) return;
        if (action.set_id != -1 && !name_set_exists(db, action.set_id)) {
            action.state = UndoState::NameSetDeleted;
            return;
        }

        const auto current = stored_value(db, action.kind, action.set_id, action.original);
        if (!current) {
            action.state = UndoState::WriteFailed;
            return;
        }
        if (!meaning_edit(action)) {
            if (*current != action.after) {
                action.state = later.empty() ? UndoState::ChangedOutside : UndoState::ChangedLater;
                if (!later.empty()) action.changed_by = later.front()->id;
            }
            return;
        }

        if (const auto conflict = std::ranges::find_if(later, [&](const auto *edit) {
            return !meaning_edit(*edit) || edit->meaning == action.meaning;
        }); conflict != later.end()) {
            action.state = UndoState::ChangedLater;
            action.changed_by = (*conflict)->id;
            return;
        }

        const auto *expected = &action.after;
        for (const auto *edit: later | std::views::reverse) {
            if (*expected != edit->before) {
                action.state = UndoState::ChangedOutside;
                return;
            }
            expected = &edit->after;
        }
        if (*current != *expected) action.state = UndoState::ChangedOutside;
    }

    static constexpr auto SELECT_ACTIONS =
            "SELECT id, time, kind, set_id, original, before, after, undone FROM history ";

    std::vector<HistoryAction> history_list(const int limit) {
        std::vector<HistoryAction> actions;
        sqlite3 *db = get_db_handle();
        if (!db) return actions;

        const SqliteStmt q(db, (std::string(SELECT_ACTIONS) + "ORDER BY id DESC LIMIT ?").c_str());
        q.bind_int(1, limit);
        while (q.step()) actions.push_back(read_action(q));

        std::map<std::tuple<HistoryKind, int, std::u16string>, std::vector<const HistoryAction *>> edits_by_key;
        for (auto &action: actions) {
            auto &later = edits_by_key[{action.kind, action.set_id, action.original}];
            set_undo_state(db, action, later);
            if (action.state != UndoState::Undone) later.push_back(&action);
        }
        return actions;
    }

    std::optional<HistoryUndo> history_prepare_undo(const int id) {
        sqlite3 *db = get_db_handle();
        if (!db) return std::nullopt;

        const SqliteStmt q(db, (std::string(SELECT_ACTIONS) + "WHERE id = ?").c_str());
        q.bind_int(1, id);
        if (!q.step()) return std::nullopt;
        HistoryUndo undo{.action = read_action(q), .rebased = {}};
        auto &action = undo.action;

        const SqliteStmt later(db, (std::string(SELECT_ACTIONS) +
            "WHERE id > ? AND kind = ? AND set_id = ? AND original = ? AND NOT undone ORDER BY id DESC").c_str());
        later.bind_int(1, id);
        later.bind_int(2, static_cast<int>(action.kind));
        later.bind_int(3, action.set_id);
        later.bind_text16(4, action.original);
        std::vector<HistoryAction> newer;
        while (later.step()) newer.push_back(read_action(later));
        std::vector<const HistoryAction *> related;
        for (const auto &edit: newer) related.push_back(&edit);
        set_undo_state(db, action, related);
        if (action.state != UndoState::Undoable || !meaning_edit(action) || newer.empty()) return undo;

        // Replay later independent edits on the value before this action. This preserves the
        // meaning order and gives subsequent undos snapshots that include the restored value.
        auto list = meanings(*action.before);
        std::ranges::reverse(newer);
        for (auto &edit: newer) {
            edit.before = phrase_value(list);
            if (edit.change == HistoryChange::AddMeaning) {
                list.insert(list.begin(), edit.meaning);
            } else {
                std::erase(list, std::u16string_view(edit.meaning));
            }
            edit.after = phrase_value(list);
        }
        undo.rebased = std::move(newer);
        return undo;
    }

    std::optional<HistoryAction> history_get(const int id) {
        auto undo = history_prepare_undo(id);
        if (!undo) return std::nullopt;
        return std::move(undo->action);
    }

    bool history_mark_undone(const int id, const std::span<const HistoryAction> rebased) {
        sqlite3 *db = get_db_handle();
        if (!db) return false;

        const SqliteStmt write(db, "UPDATE history SET before = ?, after = ? WHERE id = ?");
        for (const auto &edit: rebased) {
            if ((edit.before && !write.bind_text16(1, *edit.before)) ||
                (edit.after && !write.bind_text16(2, *edit.after)) ||
                !write.bind_int(3, edit.id) || write.exec() != SQLITE_DONE) return false;
            write.reset();
        }
        const SqliteStmt mark(db, "UPDATE history SET undone = 1 WHERE id = ?");
        return mark.bind_int(1, id) && mark.exec() == SQLITE_DONE;
    }

    void history_clear() {
        sqlite3 *db = get_db_handle();
        if (!db) return;

        sqlite3_exec(db, "PRAGMA secure_delete = ON; DELETE FROM history; PRAGMA secure_delete = OFF;", nullptr,
                     nullptr, nullptr);
    }

    void create_history_table(sqlite3 *db) {
        sqlite3_exec(db,
                     "CREATE TABLE IF NOT EXISTS history ("
                     "id INTEGER PRIMARY KEY, time INTEGER NOT NULL, kind INTEGER NOT NULL, "
                     "set_id INTEGER NOT NULL, original TEXT NOT NULL, before TEXT, after TEXT, "
                     "undone INTEGER NOT NULL DEFAULT 0);",
                     nullptr, nullptr, nullptr);
    }

    HistoryRecord::HistoryRecord(const HistoryKind kind, const int set_id, const std::u16string_view original)
        : db_(get_db_handle()), kind_(kind), set_id_(set_id), original_(original) {
        if (!db_ || sqlite3_exec(db_, "BEGIN", nullptr, nullptr, nullptr) != SQLITE_OK) {
            db_ = nullptr;
            return;
        }
        if (auto before = stored_value(db_, kind_, set_id_, original_)) {
            before_ = std::move(*before);
        } else {
            rollback();
        }
    }

    HistoryRecord::~HistoryRecord() {
        rollback();
    }

    void HistoryRecord::rollback() {
        if (!db_) return;
        sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
        db_ = nullptr;
    }

    bool HistoryRecord::commit() {
        if (!db_) return false;
        sqlite3 *db = db_;
        auto result = stored_value(db, kind_, set_id_, original_);
        if (!result) {
            rollback();
            return false;
        }
        auto &after = *result;
        bool recorded = true;
        if (after != before_) {
            const SqliteStmt insert(db, "INSERT INTO history (time, kind, set_id, original, before, after) "
                              "VALUES (unixepoch(), ?, ?, ?, ?, ?)");
            recorded = insert.bind_int(1, static_cast<int>(kind_)) && insert.bind_int(2, set_id_) &&
                       insert.bind_text16(3, original_) && (!before_ || insert.bind_text16(4, *before_)) &&
                       (!after || insert.bind_text16(5, *after)) && insert.exec() == SQLITE_DONE;

            if (recorded) {
                const SqliteStmt trim(db, "DELETE FROM history WHERE id <= (SELECT MAX(id) FROM history) - ?");
                recorded = trim.bind_int(1, HISTORY_LIMIT) && trim.exec() == SQLITE_DONE;
            }
        }
        if (recorded && sqlite3_exec(db, "COMMIT", nullptr, nullptr, nullptr) == SQLITE_OK) {
            db_ = nullptr;
            after_ = std::move(after);
            return true;
        }
        rollback();
        return false;
    }
} // namespace hanvi
