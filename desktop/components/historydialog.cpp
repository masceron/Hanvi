#include "historydialog.h"
#include "qt_utils.h"
#include "core/dict.h"
#include "core/io.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QtConcurrentRun>

namespace {
    // Phrases hold several meanings separated by U+001F.
    QString shown(const std::optional<std::u16string> &value) {
        QString text = value ? to_qstring(*value) : QString();
        text.replace(u'\x1F', QStringLiteral(" / "));
        return text;
    }

    QString where(const HistoryAction &action) {
        switch (action.kind) {
            case HistoryKind::Phrase:
                return HistoryDialog::tr("Phrase");
            case HistoryKind::Variant:
                return HistoryDialog::tr("Variant");
            case HistoryKind::SvReading:
                return HistoryDialog::tr("Sino-Vietnamese");
            case HistoryKind::Name:
                break;
        }
        if (action.set_id == -1) return HistoryDialog::tr("Name");
        for (const auto &[index, title]: name_sets) {
            if (index == action.set_id) return HistoryDialog::tr("Nameset “%1”").arg(to_qstring(title));
        }
        return HistoryDialog::tr("Deleted nameset");
    }

    QString describe(const HistoryAction &action) {
        switch (action.change) {
            case HistoryChange::Add:
                return HistoryDialog::tr("Added: %1").arg(shown(action.after));
            case HistoryChange::Delete:
                return HistoryDialog::tr("Deleted: %1").arg(shown(action.before));
            case HistoryChange::Reorder:
                return HistoryDialog::tr("Reordered: %1").arg(shown(action.after));
            case HistoryChange::AddMeaning:
                return HistoryDialog::tr("Added meaning: %1").arg(to_qstring(action.meaning));
            case HistoryChange::RemoveMeaning:
                return HistoryDialog::tr("Removed meaning: %1").arg(to_qstring(action.meaning));
            case HistoryChange::Edit:
                break;
        }
        return QStringLiteral("%1 → %2").arg(shown(action.before), shown(action.after));
    }

    QString state_text(const HistoryAction &action) {
        switch (action.state) {
            case UndoState::Undoable:
                return {};
            case UndoState::Undone:
                return HistoryDialog::tr("Undone");
            case UndoState::ChangedLater:
                return HistoryDialog::tr("Changed again by #%1").arg(action.changed_by);
            case UndoState::ChangedOutside:
                return HistoryDialog::tr("Changed outside Hanvi");
            case UndoState::NameSetDeleted:
                return HistoryDialog::tr("Nameset deleted");
            case UndoState::WriteFailed:
                return HistoryDialog::tr("Could not write to the dictionary");
        }
        return {};
    }

    QString when(const int64_t time) {
        const QDateTime local = QDateTime::fromSecsSinceEpoch(time).toLocalTime();
        return local.date() == QDate::currentDate()
                   ? local.toString(QStringLiteral("HH:mm"))
                   : local.toString(QStringLiteral("yyyy-MM-dd HH:mm"));
    }
} // namespace

HistoryDialog::HistoryDialog(QWidget *parent) : QDialog(parent) {
    setWindowTitle(tr("Recent Changes"));
    resize(820, 520);

    table_ = new QTableWidget(0, 5, this);
    table_->setObjectName(QStringLiteral("history_table"));
    table_->setHorizontalHeaderLabels({
        QStringLiteral("#"), tr("When"), tr("Entry"), tr("Change"),
        tr("Status")
    });
    table_->verticalHeader()->hide();
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setAlternatingRowColors(true);
    table_->setWordWrap(false);
    auto *header = table_->horizontalHeader();
    header->setSectionResizeMode(QHeaderView::ResizeToContents);
    header->setSectionResizeMode(3, QHeaderView::Stretch);

    status_ = new QLabel(this);
    status_->setObjectName(QStringLiteral("history_status"));
    clear_button_ = new QPushButton(tr("Clear History"), this);
    clear_button_->setObjectName(QStringLiteral("clear_history_button"));
    undo_button_ = new QPushButton(tr("Undo"), this);
    undo_button_->setObjectName(QStringLiteral("undo_button"));
    close_button_ = new QPushButton(tr("Close"), this);
    close_button_->setObjectName(QStringLiteral("close_button"));

    auto *buttons = new QHBoxLayout;
    buttons->addWidget(status_, 1);
    buttons->addWidget(clear_button_);
    buttons->addWidget(undo_button_);
    buttons->addWidget(close_button_);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(table_);
    layout->addLayout(buttons);

    connect(undo_button_, &QPushButton::clicked, this, &HistoryDialog::undo_selected);
    connect(clear_button_, &QPushButton::clicked, this, &HistoryDialog::clear_history);
    connect(close_button_, &QPushButton::clicked, this, &QDialog::accept);
    connect(table_, &QTableWidget::itemSelectionChanged, this, &HistoryDialog::update_undo_button);
    connect(table_, &QTableWidget::cellDoubleClicked, this, &HistoryDialog::undo_selected);
    connect(&undo_, &QFutureWatcher<UndoResult>::finished, this, &HistoryDialog::finish_undo);
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, [this] { undo_.waitForFinished(); });

    populate(history_list());
}

void HistoryDialog::done(const int result) {
    if (!undo_in_progress_) QDialog::done(result);
}

void HistoryDialog::populate(std::vector<HistoryAction> actions, const int select_id) {
    const QSignalBlocker block(table_);
    table_->setUpdatesEnabled(false);
    auto *header = table_->horizontalHeader();
    // Keep section widths stable while replacing the cells, then measure the finished table once.
    header->setSectionResizeMode(QHeaderView::Fixed);
    actions_ = std::move(actions);
    table_->setRowCount(static_cast<int>(actions_.size()));
    int select_row = actions_.empty() ? -1 : 0;
    for (int row = 0; row < static_cast<int>(actions_.size()); ++row) {
        const auto &action = actions_[row];
        const QStringList cells = {
            QString::number(action.id), when(action.time),
            QStringLiteral("%1  %2").arg(where(action), to_qstring(action.original)),
            describe(action), state_text(action)
        };
        for (int column = 0; column < cells.size(); ++column) {
            auto *item = new QTableWidgetItem(cells[column]);
            if (column == 3) item->setToolTip(hanvi::plain_text_tooltip(cells[column]));
            if (action.state != UndoState::Undoable) item->setForeground(QColor(0x80, 0x80, 0x8c));
            table_->setItem(row, column, item);
        }
        if (action.id == select_id) select_row = row;
    }
    if (select_row != -1) table_->selectRow(select_row);
    header->setSectionResizeMode(QHeaderView::ResizeToContents);
    header->setSectionResizeMode(3, QHeaderView::Stretch);
    table_->setUpdatesEnabled(true);
    status_->setText(actions_.empty()
                         ? tr("No changes yet.")
                         : tr("The last %1 changes are kept.").arg(hanvi::HISTORY_LIMIT));
    clear_button_->setEnabled(!actions_.empty());
    update_undo_button();
}

const HistoryAction *HistoryDialog::selected_action() const {
    const auto rows = table_->selectionModel()->selectedRows();
    if (rows.isEmpty()) return nullptr;
    const int row = rows.first().row();
    return row < static_cast<int>(actions_.size()) ? &actions_[row] : nullptr;
}

void HistoryDialog::update_undo_button() const {
    const auto *action = selected_action();
    undo_button_->setEnabled(!undo_in_progress_ && action && action->state == UndoState::Undoable);
}

void HistoryDialog::undo_selected() {
    const auto *action = selected_action();
    if (undo_in_progress_ || !action || action->state != UndoState::Undoable) return;
    const int id = action->id;
    undo_in_progress_ = true;
    status_->setText(tr("Undoing change…"));
    table_->setEnabled(false);
    close_button_->setEnabled(false);
    clear_button_->setEnabled(false);
    update_undo_button();
    undo_.setFuture(QtConcurrent::run([id] {
        const auto state = io_undo(id);
        return UndoResult{id, state, history_list()};
    }));
}

void HistoryDialog::finish_undo() {
    auto result = undo_.future().takeResult();
    undo_in_progress_ = false;
    table_->setEnabled(true);
    close_button_->setEnabled(true);
    // Refresh even on failure because the dictionary may have changed since the list was shown.
    populate(std::move(result.actions), result.id);
    if (result.state == UndoState::Undoable) emit entries_changed();
    if (result.state == UndoState::WriteFailed) {
        QMessageBox::warning(this, tr("Undo Change"), tr("Could not write to the dictionary."));
    }
}

void HistoryDialog::clear_history() {
    if (undo_in_progress_) return;
    if (QMessageBox::question(this, tr("Clear History"),
                              tr("Forget every recorded change? The dictionary stays as it is, but none "
                                  "of these changes can be undone afterwards."),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) {
        return;
    }
    history_clear();
    populate(history_list());
}
