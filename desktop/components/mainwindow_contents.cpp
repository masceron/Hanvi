#include "mainwindow.h"
#include "ui_mainwindow.h"

#include "documents/document_session.h"
#include "qt_utils.h"
#include "two_line_item_delegate.h"

#include <QInputDialog>
#include <QMessageBox>
#include <QScrollBar>
#include <QShortcut>
#include <QSignalBlocker>
#include <QVariantAnimation>
#include <algorithm>

namespace {
    size_t chapter_offset(const QListWidgetItem &item) {
        return static_cast<size_t>(item.data(Qt::UserRole).toULongLong());
    }
}

void MainWindow::setup_contents() {
    auto *toggle = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_L), ui->contents);
    toggle->setAutoRepeat(false);
    connect(toggle, &QShortcut::activated, ui->contents, &QPushButton::click);

    ui->chapter_list->setItemDelegate(new TwoLineItemDelegate(ui->chapter_list, true));
    contents_slide = new QVariantAnimation(ui->contents_panel);
    contents_slide->setStartValue(0.0);
    contents_slide->setEndValue(1.0);
    contents_slide->setDuration(180);
    contents_slide->setEasingCurve(QEasingCurve::OutCubic);
    connect(contents_slide, &QVariantAnimation::valueChanged, this, &MainWindow::position_contents);
    connect(contents_slide, &QVariantAnimation::finished, this, [this] {
        if (!ui->contents->isChecked()) ui->contents_panel->hide();
    });

    connect(ui->contents, &QPushButton::toggled, this, [this](const bool open) {
        if (auto *tab = current_tab(); open && tab && !tab->text_signature.isEmpty())
            tab->chapters = load_chapter_markers(tab->text_signature);
        update_pagination_controls();
        refresh_contents();

        auto *panel = ui->contents_panel;
        panel->setEnabled(open);
        if (open) {
            position_contents();
            panel->raise();
            panel->show();
        }
        contents_slide->setDirection(open ? QAbstractAnimation::Forward : QAbstractAnimation::Backward);
        contents_slide->start();
    });
    connect(session, &DocumentSession::document_changed, this, &MainWindow::update_contents_actions);
    connect(ui->chapter_list, &QListWidget::currentItemChanged, this, &MainWindow::update_contents_actions);

    const auto jump = [this](const QListWidgetItem *item) {
        if (item) go_to_source(chapter_offset(*item));
    };
    connect(ui->chapter_list, &QListWidget::itemClicked, this, jump);
    auto *activate = new QShortcut(QKeySequence(Qt::Key_Return), ui->chapter_list);
    activate->setContext(Qt::WidgetShortcut);
    connect(activate, &QShortcut::activated, this, [this, jump] { jump(ui->chapter_list->currentItem()); });

    const auto mark_chapter = [this] {
        auto *tab = current_tab();
        if (!tab || !tab->current_doc || session->document() != tab->current_doc) return;
        const auto *pane = tab->reading_pane ? tab->reading_pane : ui->vn_output;
        if (const auto anchor = pane->passage_anchor()) {
            if (!ui->contents->isChecked() && !tab->text_signature.isEmpty())
                tab->chapters = load_chapter_markers(tab->text_signature);
            edit_chapter_title(anchor->first, anchor->second);
        }
    };
    connect(ui->mark_chapter, &QPushButton::clicked, this, mark_chapter);
    auto *mark = new QShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_M), this);
    mark->setAutoRepeat(false);
    connect(mark, &QShortcut::activated, this, mark_chapter);
    connect(ui->rename_chapter, &QPushButton::clicked, this, [this] {
        if (const auto *item = ui->chapter_list->currentItem()) edit_chapter_title(chapter_offset(*item));
    });
    connect(ui->remove_chapter, &QPushButton::clicked, this, [this] {
        if (const auto *item = ui->chapter_list->currentItem()) apply_chapter_edit(chapter_offset(*item), {});
    });
}

void MainWindow::position_contents() {
    if (!contents_slide) return;

    auto *panel = ui->contents_panel;
    const auto reader = ui->left_right->geometry();
    const int width = std::min(panel->maximumWidth(), reader.width());
    const int visible_width = qRound(width * contents_slide->currentValue().toDouble());
    panel->setGeometry(reader.right() + 1 - visible_width, reader.top(), width, reader.height());
}

void MainWindow::refresh_contents(std::optional<size_t> selected) const {
    if (!ui->contents->isChecked()) return;

    auto *list = ui->chapter_list;
    const QSignalBlocker blocked(list);
    const int scroll = list->verticalScrollBar()->value();
    if (const auto *item = list->currentItem(); !selected && item) selected = chapter_offset(*item);
    list->clear();
    if (const auto *tab = current_tab()) {
        for (const auto &chapter: tab->chapters) {
            if (chapter.offset >= static_cast<size_t>(tab->input_text.size())) continue;
            const auto page = tr("Page %1").arg(tab->page_at_offset(chapter.offset) + 1);
            auto *item = new QListWidgetItem(chapter.title, list);
            item->setToolTip(hanvi::plain_text_tooltip(chapter.title + u'\n' + page));
            item->setData(Qt::AccessibleDescriptionRole, page);
            item->setData(Qt::UserRole, QVariant::fromValue(static_cast<qulonglong>(chapter.offset)));
            if (selected == chapter.offset) list->setCurrentItem(item);
        }
    }
    if (list->currentItem()) list->scrollToItem(list->currentItem());
    else list->verticalScrollBar()->setValue(scroll);
    ui->contents_empty->setVisible(list->count() == 0);
    update_contents_actions();
}

void MainWindow::update_contents_actions() const {
    const auto *tab = current_tab();
    ui->mark_chapter->setEnabled(tab && tab->current_doc && session->document() == tab->current_doc);
    const bool selected = ui->chapter_list->currentItem() != nullptr;
    ui->rename_chapter->setEnabled(selected);
    ui->remove_chapter->setEnabled(selected);
}

void MainWindow::edit_chapter_title(const size_t offset, const QString &suggestion) {
    const auto *tab = current_tab();
    if (!tab) return;
    const auto it = std::ranges::lower_bound(tab->chapters, offset, {}, &ChapterMarker::offset);
    const bool exists = it != tab->chapters.end() && it->offset == offset;
    bool accepted = false;
    const auto title = QInputDialog::getText(this, exists ? tr("Rename chapter") : tr("Mark chapter"),
                                             tr("Chapter title"), QLineEdit::Normal, exists ? it->title : suggestion,
                                             &accepted).trimmed();
    if (accepted && !title.isEmpty()) apply_chapter_edit(offset, title);
}

void MainWindow::apply_chapter_edit(const size_t offset, const QString &title) {
    auto *tab = current_tab();
    if (!tab) return;
    if (edit_chapter_marker(tab->text_signature, tab->chapters, offset, title)) refresh_contents(offset);
    else QMessageBox::warning(this, tr("Contents"), tr("Could not save chapter markers."));
}
