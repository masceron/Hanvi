#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct sqlite3;

namespace hanvi {
    // Dictionary edits made through io_* are kept in dict.db's history table, newest last, so they
    // can be listed and undone. Each action changed one key and holds its value before and after
    // (nullopt: absent), exactly as stored.
    inline constexpr int HISTORY_LIMIT = 1000;

    enum class HistoryKind { Name = 0, Phrase = 1, Variant = 2, SvReading = 3 };

    // What an action did, derived from its values before and after.
    enum class HistoryChange { Add, Delete, Edit, Reorder, AddMeaning, RemoveMeaning };

    // Undo requires the recorded value to still match. Edits to distinct phrase meanings can
    // be undone independently when the later edits account for the current value.
    enum class UndoState {
        Undoable,
        Undone,
        ChangedLater, // a later action changed the key again: undo it first
        ChangedOutside, // the key no longer holds that value, and no action here explains it
        NameSetDeleted,
        WriteFailed,
    };

    struct HistoryAction {
        int id = 0;
        int64_t time = 0; // Unix seconds
        HistoryKind kind = HistoryKind::Name;
        int set_id = -1; // a nameset's name, or -1 for the global dictionary
        std::u16string original;
        std::optional<std::u16string> before;
        std::optional<std::u16string> after;
        HistoryChange change = HistoryChange::Edit;
        std::u16string meaning; // the meaning added or removed, for AddMeaning and RemoveMeaning
        UndoState state = UndoState::Undoable;
        int changed_by = 0; // a later action that conflicts with undoing this one
    };

    struct HistoryUndo {
        HistoryAction action;
        // Later edits to other meanings, with their snapshots adjusted to the new phrase value.
        std::vector<HistoryAction> rebased;

        [[nodiscard]] const std::optional<std::u16string> &value() const {
            return rebased.empty() ? action.before : rebased.back().after;
        }
    };

    // The most recent actions first.
    std::vector<HistoryAction> history_list(int limit = HISTORY_LIMIT);

    std::optional<HistoryAction> history_get(int id);

    std::optional<HistoryUndo> history_prepare_undo(int id);

    bool history_mark_undone(int id, std::span<const HistoryAction> rebased = {});

    // Forgets every action, zeroing their rows in the file rather than just freeing them.
    void history_clear();

    void create_history_table(sqlite3 *db);

    // Records an edit and its before and after values in one transaction.
    // Destroying an uncommitted record rolls the edit back.
    class HistoryRecord {
    public:
        HistoryRecord(HistoryKind kind, int set_id, std::u16string_view original);

        ~HistoryRecord();

        [[nodiscard]] bool active() const { return db_ != nullptr; }

        bool commit();

        [[nodiscard]] const std::optional<std::u16string> &committed_value() const { return after_; }

        HistoryRecord(const HistoryRecord &) = delete;

        HistoryRecord &operator=(const HistoryRecord &) = delete;

    private:
        void rollback();

        sqlite3 *db_ = nullptr;
        HistoryKind kind_;
        int set_id_;
        std::u16string original_;
        std::optional<std::u16string> before_;
        std::optional<std::u16string> after_;
    };
} // namespace hanvi

using hanvi::HistoryKind;
using hanvi::HistoryChange;
using hanvi::UndoState;
using hanvi::HistoryAction;
using hanvi::history_list;
using hanvi::history_clear;
