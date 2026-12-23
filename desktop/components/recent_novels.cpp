#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "ui_recent_novels_dialog.h"
#include "app/desktop_io.h"
#include "core/dict.h"
#include "documents/document_session.h"
#include "drive_sync_dialog.h"
#include "qt_utils.h"
#include "two_line_item_delegate.h"

#include <QCloseEvent>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QSaveFile>
#include <QSignalBlocker>
#include <algorithm>

namespace {
    QString recent_title(const RecentNovel &novel) {
        return novel.title.isEmpty() ? QFileInfo(novel.path).fileName() : novel.title;
    }

    RecentNovel reading_state(const NovelTab &tab) {
        return {
            .path = tab.source_path,
            .title = tab.title,
            .page = tab.current_page,
            .page_length = tab.page_length,
            .scroll = tab.saved_scroll,
            .name_set_id = tab.name_set_id,
            .text_signature = tab.text_signature,
            .source_offset = tab.source_offset,
            .overrides_by_text = {{tab.text_signature, tab.overrides}}
        };
    }
}

void MainWindow::setup_recent_novels_menu() {
    connect(ui->recent_novels_menu, &QMenu::aboutToShow, this, &MainWindow::rebuild_recent_novels);
    connect(ui->remove_recent_novel, &QAction::triggered, this, [this] {
        const auto novels = load_recent_novels();
        if (novels.isEmpty()) return;

        QDialog dialog(this);
        Ui::RecentNovelsDialog view;
        view.setupUi(&dialog);
        dialog.setWindowTitle(tr("Remove from Recent Novels"));
        auto *list = view.recent_novel_list;
        list->setAccessibleName(dialog.windowTitle());
        list->setItemDelegate(new TwoLineItemDelegate(list));
        const auto drive_color = theme_colors_for(appearance_.theme).drive_novel_text;
        for (const auto &novel: novels) {
            auto *item = new QListWidgetItem(recent_title(novel), list);
            const bool from_drive = is_cached_drive_novel(novel.path);
            const auto location = from_drive
                                      ? tr("Google Drive")
                                      : QDir::toNativeSeparators(QFileInfo(novel.path).absolutePath());
            item->setData(Qt::AccessibleDescriptionRole, location);
            item->setToolTip(QStringLiteral("<p>%1<br>%2</p>").arg(item->text().toHtmlEscaped(),
                                                                   (from_drive
                                                                        ? location
                                                                        : QDir::toNativeSeparators(novel.path)).
                                                                   toHtmlEscaped()));
            if (from_drive) item->setForeground(drive_color);
        }
        connect(list, &QListWidget::itemSelectionChanged, &dialog, [list, remove = view.remove_recent_entry] {
            remove->setEnabled(!list->selectedItems().isEmpty());
        });
        if (dialog.exec() == QDialog::Accepted && list->currentRow() >= 0 &&
            !remove_recent_novel(novels.at(list->currentRow()).path))
            ui->statusbar->showMessage(tr("Could not update Recent Novels."), 5000);
    });
}

void MainWindow::rebuild_recent_novels() {
    const auto novels = load_recent_novels();
    auto *menu = ui->recent_novels_menu;
    menu->clear();
    auto *drive = menu->addAction(tr("Drive novels"));
    connect(drive, &QAction::triggered, this, [this] { drive_sync_->show_novels(); });
    menu->addSeparator();
    if (novels.isEmpty()) {
        menu->addAction(tr("No recent novels"))->setEnabled(false);
        return;
    }
    QPixmap drive_marker(12, 12);
    drive_marker.fill(Qt::transparent);
    QPainter painter(&drive_marker);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(theme_colors_for(appearance_.theme).drive_novel_text);
    painter.drawEllipse(QRectF(2, 2, 8, 8));
    painter.end();
    const QIcon drive_icon(drive_marker);

    for (const auto &novel: novels) {
        const QFileInfo file(novel.path);
        auto label = recent_title(novel);
        const bool from_drive = is_cached_drive_novel(novel.path);
        if (!from_drive && std::ranges::count_if(novels, [&](const RecentNovel &other) {
            return same_novel_path(label, QFileInfo(other.path).fileName());
        }) > 1) {
            label += QStringLiteral(" (%1)").arg(QDir::toNativeSeparators(file.absolutePath()));
        }
        auto *action = menu->addAction(label.replace(u'&', QStringLiteral("&&")));
        if (from_drive) action->setIcon(drive_icon);
        action->setToolTip(hanvi::plain_text_tooltip(from_drive
                                                         ? tr("Google Drive")
                                                         : QDir::toNativeSeparators(novel.path)));
        connect(action, &QAction::triggered, this, [this, path = novel.path] { open_recent_novel(path); });
    }
    menu->addSeparator();
    menu->addAction(ui->remove_recent_novel);
}

void MainWindow::open_recent_novel(const QString &path) {
    if (QFileInfo(path).isFile()) {
        open_file_path(path);
        return;
    }

    QMessageBox prompt(QMessageBox::Warning, tr("Missing Novel"),
                       tr("This file no longer exists at its saved location."),
                       QMessageBox::Cancel, this);
    prompt.setTextFormat(Qt::PlainText);
    prompt.setInformativeText(QDir::toNativeSeparators(path));
    auto *locate = prompt.addButton(tr("Locate File..."), QMessageBox::ActionRole);
    auto *remove = prompt.addButton(tr("Remove from Recents"), QMessageBox::DestructiveRole);
    prompt.setDefaultButton(locate);
    prompt.exec();
    if (prompt.clickedButton() == remove) {
        if (!remove_recent_novel(path)) ui->statusbar->showMessage(tr("Could not update Recent Novels."), 5000);
    } else if (prompt.clickedButton() == locate) {
        const auto replacement = QFileDialog::getOpenFileName(this, tr("Locate Novel"), QFileInfo(path).absolutePath(),
                                                              tr("Text files (*.txt);;All files (*)"));
        if (!replacement.isEmpty()) open_file_path(replacement, path);
    }
}

bool MainWindow::open_file_path(const QString &name, const QString &previous_path) {
    const auto path = QDir::cleanPath(QFileInfo(name).absoluteFilePath());
    const auto existing = std::ranges::find_if(tabs, [&](const auto &tab) {
        return same_novel_path(tab->source_path, path);
    });
    const int existing_index = existing == tabs.end() ? -1 : static_cast<int>(existing - tabs.begin());
    const bool relocating = !previous_path.isEmpty();
    bool merged_fixes = false;
    if (existing_index == -1 || relocating) {
        const bool cached = is_cached_drive_novel(path);
        const auto input = cached ? read_cached_drive_novel(path) : load_from_file(path).value_or(QString{});
        if (input.isEmpty()) {
            QMessageBox::warning(this, tr("Cannot Open Novel"),
                                 tr("Could not read the file as a non-empty text novel."));
            return false;
        }
        const auto *current = current_tab();
        if (current && same_novel_path(current->source_path, previous_path)) save_current_tab_state();
        const auto history = load_recent_novels();
        const auto saved = std::ranges::find_if(history, [&](const RecentNovel &novel) {
            return same_novel_path(novel.path, relocating ? previous_path : path);
        });
        if (relocating && (saved == history.end() || saved->text_signature.isEmpty())) {
            QMessageBox::warning(this, tr("Cannot Verify Novel"),
                                 tr(
                                     "This recent entry has no saved text fingerprint. You can open the file separately."));
            return false;
        }

        auto tab = std::make_unique<NovelTab>();
        tab->title = QFileInfo(path).fileName();
        tab->source_path = path;
        tab->file_name = path;
        tab->page_length = ui->char_per_page->value();
        if (saved != history.end() && saved->page_length > 0) {
            tab->page_length = std::clamp(saved->page_length, ui->char_per_page->minimum(),
                                          ui->char_per_page->maximum());
            tab->current_page = saved->page;
        }
        tab->set_text(input, cached);
        if (tab->input_text.isEmpty()) {
            QMessageBox::warning(this, tr("Cannot Open Novel"), tr("The file contains no text to convert."));
            return false;
        }
        tab->text_signature = novel_text_signature(tab->input_text);
        if (existing_index >= 0 && tabs[existing_index]->text_signature != tab->text_signature) {
            QMessageBox::warning(this, tr("File Has Changed"),
                                 tr(
                                     "The selected file is already open with different text. Close its tab and try again."));
            return false;
        }
        const bool revised = saved != history.end() && !saved->text_signature.isEmpty() &&
                             tab->text_signature != saved->text_signature;
        if (revised) {
            QMessageBox prompt(QMessageBox::Question, tr("Open revised novel?"),
                               tr(
                                   "This file differs from the saved novel. The saved reading position and chapter markers may point to different passages."),
                               QMessageBox::Cancel, this);
            prompt.setTextFormat(Qt::PlainText);
            prompt.setInformativeText(QDir::toNativeSeparators(path));
            auto *open = prompt.addButton(tr("Open revised file"), QMessageBox::AcceptRole);
            prompt.setDefaultButton(QMessageBox::Cancel);
            prompt.exec();
            if (prompt.clickedButton() != open) return false;
            if (!copy_chapter_markers(saved->text_signature, tab->text_signature,
                                      static_cast<size_t>(tab->input_text.size()))) {
                QMessageBox::warning(this, tr("Contents"), tr("Could not save chapter markers."));
                return false;
            }
        }
        if (existing_index == -1) {
            tab->chapters = load_chapter_markers(tab->text_signature);
            if (saved != history.end()) {
                if (!relocating && !saved->title.isEmpty()) tab->title = saved->title;
                if (!revised) tab->source_offset = saved->source_offset;
                if (saved->page_length > 0 && tab->current_page == saved->page && tab->page_length == saved->
                    page_length)
                    tab->saved_scroll = saved->scroll;
                if (cached && !revised && tab->source_offset >= 0 && tab->source_offset < tab->input_text.size() &&
                    tab->saved_scroll.cn == 0 && tab->saved_scroll.sv == 0 && tab->saved_scroll.vn == 0) {
                    tab->repagination_offset = static_cast<size_t>(tab->source_offset);
                    tab->repaginate();
                }
                if (std::ranges::find(name_sets, saved->name_set_id, &hanvi::NameSet::index) != name_sets.end())
                    tab->name_set_id = saved->name_set_id;
                const auto fixes = saved->overrides_by_text.constFind(tab->text_signature);
                if (fixes != saved->overrides_by_text.constEnd()) tab->overrides = fixes.value();
                else
                    tab->skipped_saved_fixes = tab->text_signature != saved->text_signature &&
                                               !saved->overrides_by_text.isEmpty();
            }
            add_novel_tab(std::move(tab), true);
        } else if (!same_novel_path(path, previous_path)) {
            if (revised) {
                (*existing)->chapters = load_chapter_markers(tab->text_signature);
                if (existing_index == active_tab_index) refresh_contents();
            }
            const auto fixes = saved->overrides_by_text.constFind(tab->text_signature);
            if (fixes != saved->overrides_by_text.constEnd()) {
                auto &open_fixes = (*existing)->overrides;
                for (const auto &fix: fixes.value()) {
                    if (std::ranges::none_of(open_fixes, [&](const TokenOverride &open_fix) {
                        return open_fix.offset == fix.offset && open_fix.cn == fix.cn;
                    })) {
                        open_fixes.push_back(fix);
                        merged_fixes = true;
                    }
                }
            }
        }
    }
    if (existing_index >= 0) {
        const bool refresh_page = merged_fixes && ((*existing)->current_doc || converting_tab_index == existing_index);
        switch_to_tab(existing_index);
        save_current_tab_state();
        if (refresh_page) {
            current_tab()->current_doc.reset();
            convert_and_display(true);
        }
    }
    if (!remember_recent_novel(reading_state(*current_tab()), previous_path))
        ui->statusbar->showMessage(tr("Could not update Recent Novels."), 5000);
    return true;
}

void MainWindow::open_drive_novel(const QString &fingerprint, const QString &text, const QJsonObject &state) {
    if (text.isEmpty()) return;
    save_current_tab_state();
    const auto cache = drive_novel_cache();
    const auto path = cache.filePath(fingerprint + ".txt");
    if (!cache.mkpath(".")) {
        ui->statusbar->showMessage(tr("Could not save the Drive novel locally."), 5000);
        return;
    }
    QSaveFile file(path);
    const auto bytes = text.toUtf8();
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        ui->statusbar->showMessage(tr("Could not save the Drive novel locally."), 5000);
        return;
    }
    RecentNovel saved;
    saved.path = path;
    if (!import_drive_novel(saved, text, state)) {
        ui->statusbar->showMessage(tr("Could not save reading progress."), 5000);
        return;
    }

    const auto existing = std::ranges::find_if(tabs, [&](const auto &tab) {
        return same_novel_path(tab->source_path, path);
    });
    if (existing != tabs.end()) {
        const auto index = static_cast<int>(existing - tabs.begin());
        switch_to_tab(index);
        auto *tab = current_tab();
        if (tab->name_set_id != saved.name_set_id) {
            watcher.waitForFinished();
            plain_watcher.waitForFinished();
            load_name_set(saved.name_set_id);
            load_data();
        }
        tab->name_set_id = saved.name_set_id;
        tab->chapters = load_chapter_markers(saved.text_signature);
        tab->overrides = saved.overrides_by_text.value(saved.text_signature);
        tab->source_offset = saved.source_offset;
        tab->page_length = saved.page_length;
        tab->repaginate();
        const QSignalBlocker blocker(ui->char_per_page);
        ui->char_per_page->setValue(tab->page_length);
        refresh_contents();
        go_to_source(static_cast<size_t>(saved.source_offset), true);
    } else {
        auto tab = std::make_unique<NovelTab>();
        tab->title = saved.title;
        tab->file_name = path;
        tab->source_path = path;
        tab->page_length = saved.page_length;
        tab->set_text(text, true);
        tab->text_signature = saved.text_signature;
        tab->name_set_id = saved.name_set_id;
        tab->chapters = load_chapter_markers(saved.text_signature);
        tab->overrides = saved.overrides_by_text.value(saved.text_signature);
        tab->source_offset = saved.source_offset;
        tab->repagination_offset = static_cast<size_t>(saved.source_offset);
        tab->repaginate();
        add_novel_tab(std::move(tab), true);
    }
    if (!remember_recent_novel(reading_state(*current_tab())))
        ui->statusbar->showMessage(tr("Could not update Recent Novels."), 5000);
}

void MainWindow::schedule_reading_save() {
    const auto *tab = current_tab();
    if (tab && !tab->source_path.isEmpty() && !reading_save_timer.isActive())
        reading_save_timer.start();
}

void MainWindow::save_current_tab_state() {
    reading_save_timer.stop();
    auto *tab = current_tab();
    // Keep the previous checkpoint until the new page has been positioned.
    if (!tab || tab->repagination_offset) return;
    if (tab->current_doc && session->document() == tab->current_doc) {
        tab->saved_scroll = {
            .cn = ui->cn_input->scroll_value(),
            .sv = ui->sv_output->scroll_value(),
            .vn = ui->vn_output->scroll_value()
        };
        const auto *pane = tab->reading_pane ? tab->reading_pane : ui->vn_output;
        tab->source_offset = static_cast<qint64>(pane->top_paragraph_offset().value_or(tab->current_page_start()));
    }
    if (!tab->source_path.isEmpty() && !update_recent_novel(reading_state(*tab)))
        ui->statusbar->showMessage(tr("Could not save reading progress."), 5000);
}

void MainWindow::closeEvent(QCloseEvent *event) {
    save_current_tab_state();
    dictionary_watcher.waitForFinished();
    watcher.waitForFinished();
    plain_watcher.waitForFinished();
    if (drive_sync_) drive_sync_->sync_on_exit();
    QMainWindow::closeEvent(event);
}
