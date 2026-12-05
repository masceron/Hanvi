#include "mainwindow.h"
#include "ui_contents_dialog.h"
#include "ui_mainwindow.h"

#include "documents/document_session.h"

#include <QInputDialog>
#include <QMessageBox>
#include <algorithm>

void MainWindow::show_contents() {
    auto *tab = current_tab();
    if (!tab || tab->input_text.isEmpty()) return;
    if (!tab->text_signature.isEmpty()) tab->chapters = load_chapter_markers(tab->text_signature);
    const auto *pane = tab->reading_pane ? tab->reading_pane : ui->vn_output;
    const auto anchor = tab->current_doc && session->document() == tab->current_doc
        ? pane->passage_anchor() : std::nullopt;

    QDialog dialog(this);
    Ui::ContentsDialog view;
    view.setupUi(&dialog);
    view.mark->setEnabled(anchor.has_value());

    std::optional<size_t> destination;
    const auto can_jump = [tab](size_t offset) { return offset < static_cast<size_t>(tab->input_text.size()); };
    const auto refill = [&](const int row) {
        view.chapters->clear();
        for (const auto &chapter: tab->chapters) {
            view.chapters->addItem(can_jump(chapter.offset)
                ? tr("Page %1").arg(tab->page_at_offset(chapter.offset) + 1) + QStringLiteral(" · ") + chapter.title
                : chapter.title);
        }
        view.empty_notice->setVisible(tab->chapters.isEmpty());
        view.chapters->setVisible(!tab->chapters.isEmpty());
        view.chapters->setCurrentRow(std::min(row, view.chapters->count() - 1));
    };
    const auto edit = [&](const size_t offset, const QString &title, const int row) {
        if (edit_chapter_marker(tab->text_signature, tab->chapters, offset, title)) refill(row);
        else QMessageBox::warning(&dialog, dialog.windowTitle(), tr("Could not save chapter markers."));
    };
    const auto edit_title = [&](const size_t offset, const QString &suggestion) {
        const auto it = std::ranges::lower_bound(tab->chapters, offset, {}, &ChapterMarker::offset);
        const int row = static_cast<int>(it - tab->chapters.begin());
        const bool exists = it != tab->chapters.end() && it->offset == offset;
        bool accepted = false;
        const auto title = QInputDialog::getText(&dialog, exists ? tr("Rename chapter") : tr("Mark chapter"),
            tr("Chapter title"), QLineEdit::Normal, exists ? it->title : suggestion, &accepted).trimmed();
        if (accepted && !title.isEmpty()) edit(offset, title, row);
    };
    const auto jump = [&] {
        const int row = view.chapters->currentRow();
        if (row < 0 || !can_jump(tab->chapters[row].offset)) return;
        destination = tab->chapters[row].offset;
        dialog.accept();
    };

    const auto update_buttons = [&](const int row) {
        view.jump->setEnabled(row >= 0 && can_jump(tab->chapters[row].offset));
        view.rename->setEnabled(row >= 0);
        view.remove->setEnabled(row >= 0);
    };
    connect(view.chapters, &QListWidget::currentRowChanged, &dialog, update_buttons);
    connect(view.chapters, &QListWidget::itemDoubleClicked, &dialog, jump);
    connect(view.jump, &QPushButton::clicked, &dialog, jump);
    connect(view.close, &QPushButton::clicked, &dialog, &QDialog::reject);
    connect(view.mark, &QPushButton::clicked, &dialog, [&] {
        if (anchor) edit_title(anchor->first, anchor->second);
    });
    connect(view.rename, &QPushButton::clicked, &dialog, [&] {
        const int row = view.chapters->currentRow();
        if (row >= 0) edit_title(tab->chapters[row].offset, {});
    });
    connect(view.remove, &QPushButton::clicked, &dialog, [&] {
        const int row = view.chapters->currentRow();
        if (row >= 0) edit(tab->chapters[row].offset, {}, row);
    });

    refill(0);
    update_buttons(view.chapters->currentRow());
    dialog.exec();
    if (destination) go_to_source(*destination);
}
