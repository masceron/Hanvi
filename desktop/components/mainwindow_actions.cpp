#include "mainwindow.h"
#include "ui_mainwindow.h"

#include "app/app.h"
#include "app/desktop_io.h"
#include "appearancedialog.h"
#include "core/converter.h"
#include "core/dict.h"
#include "core/unicode_utils.h"
#include "dictpopup.h"
#include "drive_sync_dialog.h"
#include "entrieseditor.h"
#include "historydialog.h"
#include "namesetchooser.h"
#include "namesetsmanager.h"
#include "qt_utils.h"
#include "rulepopup.h"
#include "update_dialog.h"

#include <QActionGroup>
#include <QDesktopServices>
#include <QDir>
#include <QEventLoopLocker>
#include <QFileDialog>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QProcess>
#include <QUrl>
#include <QtConcurrentRun>
#include <algorithm>
#include <utility>

namespace {
    QString sanitize_filename_part(const QString &name) {
        QString cleaned;
        cleaned.reserve(name.size());
        static constexpr QStringView invalid_chars = uR"(<>:"/\|?*)";
        for (const QChar ch: name) {
            if (ch.unicode() < 0x20 || ch.unicode() == 0x7F || invalid_chars.contains(ch)) {
                cleaned.append(u' ');
            } else {
                cleaned.append(ch);
            }
        }
        cleaned = cleaned.simplified();
        while (!cleaned.isEmpty() && (cleaned.back() == u'.' || cleaned.back() == u' ')) {
            cleaned.chop(1);
        }
        return cleaned;
    }

    QString suggested_save_path(const QString &input_path) {
        const QFileInfo fi(input_path);
        const QString stem = fi.completeBaseName();
        const QString ext = fi.suffix().isEmpty() ? QStringLiteral("txt") : fi.suffix();
        const QDir dir(fi.absolutePath());
        const std::u16string_view stem_u16 = q_to_u16(stem);
        if (hanvi::count_chinese_chars(stem_u16) > 0) {
            const auto translated = sanitize_filename_part(to_qstring(convert_plain(normalize_text(stem_u16))));
            if (!translated.isEmpty()) {
                const auto candidate = dir.filePath(translated + u'.' + ext);
                if (!same_novel_path(candidate, fi.absoluteFilePath())) return candidate;
            }
        }
        return dir.filePath((stem.isEmpty() ? QStringLiteral("translation") : stem) + QStringLiteral(".vi.") + ext);
    }
}

void MainWindow::paste_from_clipboard(const bool append) {
    const auto input = load_from_clipboard();
    if (!input || input->trimmed().isEmpty()) {
        QMessageBox::information(this, tr("Paste…"), tr("Cannot read text from clipboard."));
        return;
    }
    auto *cur = current_tab();
    if (!cur) {
        create_new_tab(tr("Clipboard"), *input);
        return;
    }

    save_current_tab_state();
    if (append && !cur->source_path.isEmpty()) cur->detached_source_path = cur->source_path;
    cur->source_path.clear();
    cur->current_doc.reset();
    cur->saved_token_cn.clear();
    ui->tab_bar->setTabToolTip(active_tab_index, {});

    if (append && !cur->input_text.isEmpty()) {
        const auto chapter = to_qstring(normalize_text(q_to_u16(*input)));
        if (!cur->input_text.endsWith(u'\n') && !chapter.startsWith(u'\n') && !chapter.startsWith(u"\r\n")) {
            cur->input_text += u'\n';
        }
        // Jump to the first nonblank line, including any indentation on that line.
        const auto content = std::ranges::find_if_not(chapter, [](QChar ch) { return ch.isSpace(); });
        const auto line_start = chapter.lastIndexOf(u'\n', content - chapter.cbegin()) + 1;
        cur->repagination_offset = static_cast<size_t>(cur->input_text.size() + line_start);
        cur->input_text += chapter;
        cur->text_signature.clear();
        cur->skipped_saved_fixes = false;
        cur->repaginate();
    } else {
        cur->title = tr("Clipboard");
        cur->file_name.clear();
        cur->is_saved_file = false;
        cur->current_page = 0;
        cur->set_text(*input);
        ui->tab_bar->setTabText(active_tab_index, cur->title);
        ui->tab_bar->updateGeometry();
        setWindowTitle(cur->title + " - Hanvi");
    }
    refresh_contents();
    convert_and_display(false);
}

void MainWindow::setup_file_actions() {
    connect(ui->read_from_clipboard, &QAction::triggered, this, [this] { paste_from_clipboard(false); });
    connect(ui->append_from_clipboard, &QAction::triggered, this, [this] { paste_from_clipboard(true); });

    connect(ui->read_from_file, &QAction::triggered, this, [this] {
        const auto name = QFileDialog::getOpenFileName(this, tr("Open Novel"), load_novel_open_directory(),
                                                       tr("Text files (*.txt)"));
        if (name.isEmpty()) return;
        save_novel_open_directory(QFileInfo(name).absolutePath());
        open_file_path(name);
    });

    connect(&plain_watcher, &QFutureWatcher<TextExport>::finished, this, [this] {
        const QString save_path = std::exchange(export_path, {});
        const auto [append, saved] = plain_watcher.result();
        if (saved) {
            ui->statusbar->showMessage(
                (append ? tr("Translation appended to %1") : tr("File saved to %1")).arg(save_path));
            ui->progress_bar->setValue(100);
            if (!append) QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(save_path).absolutePath()));
        } else if (append) {
            ui->statusbar->showMessage(tr("Could not append to %1. Choose a writable UTF-8 text file.").arg(save_path));
        } else ui->statusbar->showMessage(tr("Some error occurred and the file were not saved."));
    });

    connect(ui->save_to_file, &QAction::triggered, this, [this] {
        auto *cur = current_tab();
        if (!cur || cur->input_text.isEmpty() || !export_path.isEmpty()) return;

        const bool repeat_export = cur->is_saved_file && !same_novel_path(cur->file_name, cur->source_path);
        const QString initial_path = cur->file_name.isEmpty()
                                         ? QStringLiteral("/")
                                         : (repeat_export ? cur->file_name : suggested_save_path(cur->file_name));
        const QString name = QFileDialog::getSaveFileName(this, tr("Save to..."), initial_path,
                                                          tr("Text files (*.txt)"));
        if (name.isEmpty()) return;
        cur->file_name = name;
        cur->is_saved_file = true;
        convert_to_file(name, false);
    });

    connect(ui->append_to_file, &QAction::triggered, this, [this] {
        const auto *cur = current_tab();
        if (!cur || cur->input_text.isEmpty() || !export_path.isEmpty()) return;
        const auto initial_path = cur->file_name.isEmpty()
                                      ? load_novel_open_directory()
                                      : QFileInfo(cur->file_name).absolutePath();
        const auto name = QFileDialog::getOpenFileName(this, tr("Append to File..."), initial_path,
                                                       tr("Text files (*.txt)"));
        if (!name.isEmpty()) convert_to_file(name, true);
    });
}

void MainWindow::start_background_services() {
    drive_sync_->start();
    updates_->check();
}

void MainWindow::setup_nameset_controls() {
    connect(ui->current_name_set, &QPushButton::clicked, this, [this] {
        auto *cur = current_tab();
        if (!cur) return;

        auto *chooser = new namesetchooser(this);
        chooser->setAttribute(Qt::WA_DeleteOnClose);
        if (chooser->exec() == QDialog::Accepted) {
            if (const int change_to = chooser->get_chosen_id(); change_to != -2 && change_to != cur->name_set_id) {
                watcher.waitForFinished();
                plain_watcher.waitForFinished();
                cur->name_set_id = change_to;
                load_name_set(change_to);
                cur->current_doc = nullptr;
                convert_and_display(true);
                load_data();
            }
        }
    });

    ui->current_name_set->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(ui->current_name_set, &QPushButton::customContextMenuRequested, this, [this](const QPoint &pos) {
        auto *menu = new QMenu(this);
        menu->setObjectName("hamburger_menu");

        auto *cur = current_tab();
        const int set_id = cur ? cur->name_set_id : current_name_set_id;

        auto *edit_action = menu->addAction(tr("Edit Entries..."));
        edit_action->setEnabled(set_id != -1);
        connect(edit_action, &QAction::triggered, this, [this, set_id, cur] {
            if (set_id == -1) return;
            QString title;
            for (const auto &[index, t]: name_sets) {
                if (index == set_id) {
                    title = QString::fromUtf16(t.data(), static_cast<qsizetype>(t.size()));
                    break;
                }
            }
            auto *editor = new entrieseditor(this);
            editor->setAttribute(Qt::WA_DeleteOnClose);
            editor->set_nameset(set_id, title);
            connect(editor, &entrieseditor::entries_changed, this, [this, cur] {
                if (cur) cur->current_doc = nullptr;
                convert_and_display(true);
            });
            editor->exec();
        });

        auto *choose_action = menu->addAction(tr("Choose Nameset..."));
        connect(choose_action, &QAction::triggered, ui->current_name_set, &QPushButton::click);

        auto *manage_action = menu->addAction(tr("Namesets Manager..."));
        connect(manage_action, &QAction::triggered, this, [this] {
            auto *manager = new NamesetsManager(this);
            manager->setAttribute(Qt::WA_DeleteOnClose);
            manager->exec();
            load_data();
            if (auto *cur = current_tab(); cur && cur->name_set_id != -1) {
                load_name_set(cur->name_set_id);
                cur->current_doc = nullptr;
                convert_and_display(true);
            }
        });

        menu->popup(ui->current_name_set->mapToGlobal(pos));
    });
}

void MainWindow::setup_hamburger_menu(const QString &dictionary_path, DictionaryAccess &dictionary_access) {
    ui->read_from_file->setShortcut(QKeySequence::Open);
    ui->read_from_clipboard->setShortcut(QKeySequence::Paste);
    ui->save_to_file->setShortcut(QKeySequence::Save);
    ui->new_tab->setShortcut(QKeySequence::AddTab);
    setup_recent_novels_menu();
    connect(ui->show_novel_fixes, &QAction::triggered, this, &MainWindow::show_novel_fixes);

    connect(ui->copy_vietnamese, &QAction::triggered, this, [this] {
        ui->vn_output->copy_all_to_clipboard();
        ui->statusbar->showMessage(tr("Vietnamese text copied to clipboard."), 2000);
    });

    connect(ui->edit_active_nameset, &QAction::triggered, this, [this] {
        auto *cur = current_tab();
        const int set_id = cur ? cur->name_set_id : current_name_set_id;
        if (set_id == -1) {
            QMessageBox::information(this, tr("Active Nameset"),
                                     tr("No nameset is currently active. Select a nameset first."));
            return;
        }
        QString title;
        for (const auto &[index, t]: name_sets) {
            if (index == set_id) {
                title = QString::fromUtf16(t.data(), static_cast<qsizetype>(t.size()));
                break;
            }
        }
        auto *editor = new entrieseditor(this);
        editor->setAttribute(Qt::WA_DeleteOnClose);
        editor->set_nameset(set_id, title);
        connect(editor, &entrieseditor::entries_changed, this, [this, cur] {
            if (cur) cur->current_doc = nullptr;
            convert_and_display(true);
        });
        editor->exec();
    });

    connect(ui->manage_namesets, &QAction::triggered, this, [this] {
        auto *manager = new NamesetsManager(this);
        manager->setAttribute(Qt::WA_DeleteOnClose);
        manager->exec();
        load_data();
        if (auto *cur = current_tab(); cur && cur->name_set_id != -1) {
            load_name_set(cur->name_set_id);
            cur->current_doc = nullptr;
            convert_and_display(true);
        }
    });

    connect(ui->edit_phrases, &QAction::triggered, this, [this] {
        auto *editor = new entrieseditor(this);
        editor->setAttribute(Qt::WA_DeleteOnClose);
        editor->set_phrases();
        connect(editor, &entrieseditor::entries_changed, this, [this] {
            if (auto *cur = current_tab()) cur->current_doc = nullptr;
            convert_and_display(true);
        });
        editor->exec();
    });

    connect(ui->edit_global_names, &QAction::triggered, this, [this] {
        auto *editor = new entrieseditor(this);
        editor->setAttribute(Qt::WA_DeleteOnClose);
        editor->set_global_names();
        connect(editor, &entrieseditor::entries_changed, this, [this] {
            if (auto *cur = current_tab()) cur->current_doc = nullptr;
            convert_and_display(true);
        });
        editor->exec();
    });

    connect(ui->show_history, &QAction::triggered, this, [this] {
        auto *dialog = new HistoryDialog(this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(dialog, &HistoryDialog::entries_changed, this, [this] {
            if (auto *cur = current_tab()) cur->current_doc = nullptr;
            convert_and_display(true);
        });
        dialog->exec();
    });

    connect(ui->show_appearance, &QAction::triggered, this, [this] {
        auto *dialog = new AppearanceDialog(appearance_, this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(dialog, &AppearanceDialog::settings_changed, this, [this](const AppearanceSettings &settings) {
            apply_appearance(settings);
            save_appearance(settings);
        });
        dialog->exec();
    });

    const auto running_language = appearance_.language;
    auto *language_menu = new QMenu(tr("Language"), ui->hamburger_menu);
    language_menu->setObjectName(QStringLiteral("language_menu"));
    ui->switch_language->setText(language_menu->title());
    ui->switch_language->setMenu(language_menu);

    auto *english = language_menu->addAction(QStringLiteral("English"));
    english->setObjectName(QStringLiteral("language_english"));
    auto *vietnamese = language_menu->addAction(QStringLiteral("Tiếng Việt"));
    vietnamese->setObjectName(QStringLiteral("language_vietnamese"));
    auto *languages = new QActionGroup(language_menu);
    for (auto *choice: {english, vietnamese}) {
        choice->setCheckable(true);
        languages->addAction(choice);
    }
    const auto check_saved_language = [this, english, vietnamese] {
        (appearance_.language == InterfaceLanguage::English ? english : vietnamese)->setChecked(true);
    };
    check_saved_language();
    connect(languages, &QActionGroup::triggered, this,
            [this, english, running_language, check_saved_language](QAction *action) {
                const auto language = action == english ? InterfaceLanguage::English : InterfaceLanguage::Vietnamese;
                if (language == appearance_.language && language == running_language) return;

                if (language != appearance_.language) {
                    auto settings = appearance_;
                    settings.language = language;
                    if (!save_appearance(settings)) {
                        check_saved_language();
                        QMessageBox::warning(this, tr("Language"), tr("Could not save the language preference."));
                        return;
                    }
                    appearance_.language = language;
                }
                if (language == running_language) {
                    ui->statusbar->showMessage(tr("The current language will be kept."), 10'000);
                    return;
                }

                QMessageBox prompt(QMessageBox::Question, tr("Restart Hanvi"),
                                   tr("Restart Hanvi now to apply the language change?"),
                                   QMessageBox::NoButton, this);
                prompt.setInformativeText(tr("Restarting closes all open tabs. Save any unsaved text first."));
                auto *restart = prompt.addButton(tr("Restart now"), QMessageBox::AcceptRole);
                auto *later = prompt.addButton(tr("Later"), QMessageBox::RejectRole);
                prompt.setDefaultButton(later);
                prompt.setEscapeButton(later);
                prompt.exec();
                if (prompt.clickedButton() != restart) {
                    ui->statusbar->showMessage(tr("Restart Hanvi to apply the language change."), 10'000);
                    return;
                }

                const QEventLoopLocker keep_running;
                if (!close()) return;
                if (!QProcess::startDetached(QCoreApplication::applicationFilePath(), {}, QDir::currentPath())) {
                    show();
                    QMessageBox::warning(this, tr("Restart Hanvi"),
                                         tr("Could not restart Hanvi. You can close and reopen it manually."));
                    return;
                }
                QCoreApplication::quit();
            });

    connect(ui->reconvert, &QAction::triggered, this, [this] {
        if (auto *cur = current_tab(); cur && !cur->input_text.isEmpty()) {
            cur->current_doc = nullptr;
            convert_and_display(true);
        }
    });

    updates_ = new UpdateDialog(this);
    connect(ui->check_for_updates, &QAction::triggered, updates_, [dialog = updates_] { dialog->check(true); });
    connect(updates_, &UpdateDialog::availability_changed, this, [this](bool available) {
        ui->check_for_updates->setText(available ? tr("Update available…") : tr("Check for updates…"));
        if (available) ui->statusbar->showMessage(tr("A Hanvi update is available."), 10'000);
    });

    auto *reload_dict_action = ui->reload_dictionary;
    drive_sync_ = new DriveSyncDialog(dictionary_path, dictionary_access, [this] {
        return isVisible() && ui->reload_dictionary->isEnabled() && !QApplication::activeModalWidget();
    }, this);
    connect(ui->drive_sync, &QAction::triggered, drive_sync_, &DriveSyncDialog::show_dictionary);
    connect(drive_sync_, &DriveSyncDialog::notice, this, [this](const QString &message) {
        ui->statusbar->showMessage(message, 10'000);
    });
    connect(drive_sync_, &DriveSyncDialog::novel_sync_requested, this, &MainWindow::save_current_tab_state);
    connect(drive_sync_, &DriveSyncDialog::novel_downloaded, this, &MainWindow::open_drive_novel);
    connect(drive_sync_, &DriveSyncDialog::dictionary_about_to_change, this, [this] {
        watcher.waitForFinished();
        plain_watcher.waitForFinished();
    });
    connect(drive_sync_, &DriveSyncDialog::dictionary_changed, this, [this] {
        invalidate_aligned_documents();
        reload_dict();
        refresh_after_dictionary_reload();
    });
    connect(reload_dict_action, &QAction::triggered, this, [this, reload_dict_action] {
        ui->progress_bar->setValue(0);
        ui->statusbar->showMessage(tr("Reloading dictionary..."));
        dictionary_reloading = true;
        reload_dict_action->setEnabled(false);
        setEnabled(false);
        watcher.waitForFinished();
        plain_watcher.waitForFinished();
        invalidate_aligned_documents();
        dictionary_watcher.setFuture(QtConcurrent::run([] { reload_dict(); }));
    });
    connect(&dictionary_watcher, &QFutureWatcher<void>::finished, this, [this, reload_dict_action] {
        dictionary_reloading = false;
        refresh_after_dictionary_reload();
        setEnabled(true);
        reload_dict_action->setEnabled(true);
    });

    connect(ui->new_tab, &QAction::triggered, this, [this] {
        create_new_tab(tr("Untitled"));
    });

    connect(ui->close_tab, &QAction::triggered, this, [this] {
        close_tab(active_tab_index);
    });

    connect(ui->exit_app, &QAction::triggered, this, &MainWindow::close);

    connect(ui->hamburger_btn, &QPushButton::clicked, this, [this] {
        ui->hamburger_menu->popup(ui->hamburger_btn->mapToGlobal(QPoint(0, ui->hamburger_btn->height())));
    });
}

void MainWindow::convert_to_file(const QString &path, bool append) {
    auto *cur = current_tab();
    if (!cur || cur->input_text.isEmpty()) return;

    if (append) {
        const QFileInfo target(path);
        const auto absolute = QDir::cleanPath(target.absoluteFilePath());
        const auto canonical = target.canonicalFilePath();
        const auto is_source = [&](const auto &tab) {
            const auto &source = tab->source_path.isEmpty() ? tab->detached_source_path : tab->source_path;
            return !source.isEmpty() && (same_novel_path(absolute, source) ||
                                         (!canonical.isEmpty() && same_novel_path(
                                              canonical, QFileInfo(source).canonicalFilePath())));
        };
        if (std::ranges::any_of(tabs, is_source)) {
            QMessageBox::warning(this, tr("Append to File..."),
                                 tr(
                                     "This file is open as a source novel. Choose a different file to append the translation."));
            return;
        }
    }

    export_path = path;
    ui->statusbar->showMessage(tr("Saving to file..."));

    auto reporter = [this](int progress) {
        QMetaObject::invokeMethod(this, [this, progress] {
            const auto *cur = current_tab();
            if (cur && cur->input_text.length() > 0) {
                ui->progress_bar->setValue(static_cast<int>(progress * 100 / cur->input_text.length()));
            }
        });
    };

    plain_watcher.setFuture(QtConcurrent::run(
        [path, append, text = cur->input_text.toStdU16String(), reporter, overrides = cur->overrides]() {
            const auto translated = to_qstring(convert_plain(text, reporter, {.entries = overrides}));
            const bool saved = append ? append_to_file(path, translated) : save_to_file(path, translated);
            return TextExport{append, saved};
        }));
}

void MainWindow::on_request_dict_popup(const QString &chinese_text, const uint32_t token_id) {
    if (chinese_text.isEmpty()) return;

    auto *cur = current_tab();
    if (!cur) return;

    auto *popup = new DictPopup(this);
    popup->load_data(chinese_text);

    // On exactly one word, the popup can also pick that occurrence's translation.
    const auto doc = session->document();
    if (const Token *tok = doc && doc == cur->current_doc && token_id != 0 ? doc->find_token(token_id) : nullptr;
        tok && !tok->is_rule()) {
        const size_t offset = tok->offset;
        const auto it = std::ranges::find_if(cur->overrides, [&](const TokenOverride &fix) {
            return fix.offset == offset && fix.cn == tok->cn;
        });
        popup->set_occurrence(it != cur->overrides.end() ? std::optional(to_qstring(it->vn)) : std::nullopt);
        connect(popup, &DictPopup::occurrence_picked, this,
                [this, cur, offset, cn = tok->cn](const std::optional<QString> &vn) {
                    std::erase_if(cur->overrides, [&](const TokenOverride &o) {
                        return o.offset == offset && (vn || o.cn == cn);
                    });
                    if (vn) cur->overrides.push_back({.offset = offset, .cn = cn, .vn = vn->toStdU16String()});
                    cur->reported_stale_offsets.erase(offset);
                    schedule_reading_save();
                });
    }
    popup->setAttribute(Qt::WA_DeleteOnClose);
    if (popup->exec()) {
        cur->saved_token_cn = chinese_text;
        cur->current_doc = nullptr;
        convert_and_display(true);
    }
}

void MainWindow::on_request_rule_popup(const Rule *rule) {
    if (!rule) return;

    auto *popup = new RulePopup(this);
    popup->load_data(rule);
    popup->setAttribute(Qt::WA_DeleteOnClose);
    popup->exec();
}
