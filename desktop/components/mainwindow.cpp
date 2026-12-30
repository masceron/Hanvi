#include "mainwindow.h"
#include "ui_mainwindow.h"

#include "app/appearance.h"
#include "documents/document_session.h"
#include "findbar.h"

#include <QApplication>
#include <QDragEnterEvent>
#include <QFileInfo>
#include <QMimeData>
#include <QScrollBar>
#include <QShortcut>
#include <algorithm>

MainWindow::MainWindow(const QString &dictionary_path, DictionaryAccess &dictionary_access, QWidget *parent)
    : QMainWindow(parent), ui(new Ui::MainWindow{}), session(new DocumentSession(this)) {
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
    ui->setupUi(this);

    setup_window_chrome();
    setup_reader_panes();
    setup_reader_controls();
    setup_file_actions();
    setup_nameset_controls();
    setup_hamburger_menu(dictionary_path, dictionary_access);
    setup_reader_shortcuts();
    create_new_tab(tr("Untitled"));
}

void MainWindow::setup_reader_panes() {
    ui->cn_input->set_session(session);
    ui->cn_input->set_role(LanguageRole::Chinese);

    ui->sv_output->set_session(session);
    ui->sv_output->set_role(LanguageRole::SinoVietnamese);

    ui->vn_output->set_session(session);
    ui->vn_output->set_role(LanguageRole::Vietnamese);

    // init_style() already applied the initial stylesheet before MainWindow was constructed.
    apply_appearance(load_appearance(), false);

    reading_save_timer.setSingleShot(true);
    reading_save_timer.setInterval(300);
    connect(&reading_save_timer, &QTimer::timeout, this, &MainWindow::save_current_tab_state);

    // The Vietnamese pane is last so it can serve as the fallback when no pane has focus.
    find_panes = {FindPane{ui->cn_input}, FindPane{ui->sv_output}, FindPane{ui->vn_output}};
    for (auto &[canvas, bar]: find_panes) {
        connect(canvas->verticalScrollBar(), &QScrollBar::valueChanged, this, &MainWindow::schedule_reading_save);
        bar = new findbar(canvas->viewport());
        bar->hide();
        const bool chinese = canvas == ui->cn_input;
        bar->enable_all_pages(chinese);
        connect(bar, &findbar::search_requested, this,
                [this, canvas = canvas, bar = bar, chinese](const QString &query) {
                    if (bar->all_pages()) refresh_source_search();
                    else {
                        if (chinese) clear_source_search();
                        canvas->search(query);
                    }
                });
        connect(bar, &findbar::next_requested, this, [this, canvas = canvas, bar = bar] {
            if (bar->all_pages()) step_source_search(1);
            else canvas->find_next();
        });
        connect(bar, &findbar::previous_requested, this, [this, canvas = canvas, bar = bar] {
            if (bar->all_pages()) step_source_search(-1);
            else canvas->find_previous();
        });
        connect(bar, &findbar::closed, this, [this, canvas = canvas, chinese] {
            if (chinese) clear_source_search();
            canvas->clear_search();
            canvas->setFocus();
        });
        connect(canvas, &TokenCanvas::search_results_changed, bar, &findbar::set_matches_count);
        connect(canvas, &TokenCanvas::search_results_changed, this,
                [this, canvas = canvas] { sync_search_highlights(*canvas); });
    }

    // All three layouts are ready here, including those rebuilt after the searched pane.
    connect(session, &DocumentSession::document_changed, this, [this] {
        if (const auto *pane = open_find_pane(); pane && !pane->bar->all_pages()) {
            sync_search_highlights(*pane->canvas);
        }
    });

    connect(session, &DocumentSession::request_dict_popup, this, &MainWindow::on_request_dict_popup);
    connect(session, &DocumentSession::request_rule_popup, this, &MainWindow::on_request_rule_popup);

    ui->left_right->setStretchFactor(0, 1);
    ui->left_right->setStretchFactor(1, 4);
}

void MainWindow::setup_reader_shortcuts() {
    const auto *previous_key = new QShortcut(QKeySequence(Qt::Key_Left), this);
    connect(previous_key, &QShortcut::activated, this, [this]() {
        const QWidget *fw = QApplication::focusWidget();
        if (fw && (qobject_cast<const QLineEdit *>(fw) || qobject_cast<const QSpinBox *>(fw))) return;

        if (session && session->active_token_id() != 0) {
            const uint32_t cur_id = session->active_token_id();
            if (cur_id > 1) {
                session->trigger_click(cur_id - 1);
            }
            return;
        }
        if (const auto *cur = current_tab()) go_to_page(cur->current_page - 1);
    });

    const auto *next_key = new QShortcut(QKeySequence(Qt::Key_Right), this);
    connect(next_key, &QShortcut::activated, this, [this]() {
        const QWidget *fw = QApplication::focusWidget();
        if (fw && (qobject_cast<const QLineEdit *>(fw) || qobject_cast<const QSpinBox *>(fw))) return;

        if (session && session->active_token_id() != 0) {
            const uint32_t cur_id = session->active_token_id();
            if (session->has_document() && cur_id < session->document()->total_tokens()) {
                session->trigger_click(cur_id + 1);
            }
            return;
        }
        if (const auto *cur = current_tab()) go_to_page(cur->current_page + 1);
    });

    const auto *esc_key = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    connect(esc_key, &QShortcut::activated, this, [this]() {
        if (QApplication::activeModalWidget()) return;
        if (const auto *pane = open_find_pane()) {
            pane->bar->dismiss();
        } else if (session && session->active_token_id() != 0) {
            session->clear_active_token();
            session->clear_selection();
        }
    });

    const auto *goto_page_key = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_G), this);
    connect(goto_page_key, &QShortcut::activated, this, [this]() {
        ui->current_page->setFocus();
        ui->current_page->selectAll();
    });
}

void MainWindow::apply_appearance(const AppearanceSettings &settings, const bool apply_stylesheet) {
    appearance_ = settings;
    if (apply_stylesheet) {
        qApp->setStyleSheet(build_stylesheet(settings.theme));
    }

    const ThemeColors colors = theme_colors_for(settings.theme);
    ui->cn_input->set_theme(colors);
    ui->sv_output->set_theme(colors);
    ui->vn_output->set_theme(colors);

    ui->cn_input->set_font(reader_font_cn(settings));
    ui->sv_output->set_font(reader_font_sv(settings));
    ui->vn_output->set_font(reader_font_vn(settings));

    ui->cn_input->set_line_height_percent(std::max(100, settings.line_height_percent - 25));
    ui->sv_output->set_line_height_percent(std::max(100, settings.line_height_percent - 15));
    ui->vn_output->set_line_height_percent(settings.line_height_percent);

    for (auto *canvas: {ui->cn_input, ui->sv_output, ui->vn_output}) {
        canvas->set_paragraph_spacing_px(settings.paragraph_spacing_px);
    }

    update_chrome_icons();
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event) {
    const QMimeData *mime = event->mimeData();
    if (mime->hasUrls()) {
        for (const QUrl &url: mime->urls()) {
            if (url.isLocalFile()) {
                event->acceptProposedAction();
                return;
            }
        }
    }
    if (mime->hasText() && !mime->text().trimmed().isEmpty()) {
        event->acceptProposedAction();
    }
}

// The drop's work is deferred to the event loop: opening a file may show a modal message box,
// and running one inside the drop handler keeps the drag source (e.g. Explorer) blocked.
void MainWindow::dropEvent(QDropEvent *event) {
    const QMimeData *mime = event->mimeData();
    if (mime->hasUrls()) {
        QStringList paths;
        for (const QUrl &url: mime->urls()) {
            if (url.isLocalFile()) paths.append(url.toLocalFile());
        }
        if (!paths.isEmpty()) {
            event->acceptProposedAction();
            QTimer::singleShot(0, this, [this, paths] {
                for (const QString &path: paths) open_file_path(path);
            });
            return;
        }
    }
    if (mime->hasText() && !mime->text().trimmed().isEmpty()) {
        event->acceptProposedAction();
        QTimer::singleShot(0, this, [this, text = mime->text()] { open_dropped_text(text); });
    }
}

bool MainWindow::eventFilter(QObject *obj, QEvent *event) {
    if (handle_window_chrome_event(obj, event)) return true;

    if (obj == ui->left_right && (event->type() == QEvent::Move || event->type() == QEvent::Resize))
        position_contents();

    if (event->type() == QEvent::FocusIn || event->type() == QEvent::Wheel || event->type() ==
        QEvent::MouseButtonPress) {
        if (auto *cur = current_tab(); cur) {
            if (const auto *widget = qobject_cast<QWidget *>(obj)) {
                for (const auto &pane: find_panes) {
                    if (pane.canvas && (pane.canvas == widget || pane.canvas->isAncestorOf(widget))) {
                        cur->reading_pane = pane.canvas;
                        break;
                    }
                }
            }
        }
    }

    if (event->type() == QEvent::Resize) {
        if (const auto *pane = open_find_pane(); pane && obj == pane->canvas->viewport()) {
            reposition_findbar(*pane);
        }
    }

    if (event->type() == QEvent::KeyPress) {
        const auto *ke = dynamic_cast<QKeyEvent *>(event);
        if (!ke) return QMainWindow::eventFilter(obj, event);

        if (!QApplication::activeModalWidget()) {
            if (ke->modifiers().testFlag(Qt::ControlModifier)) {
                if (ke->key() == Qt::Key_F) {
                    show_findbar();
                    return true;
                }

                if (ke->key() == Qt::Key_Tab || ke->key() == Qt::Key_Backtab) {
                    if (tabs.size() > 1) {
                        if (ke->modifiers().testFlag(Qt::ShiftModifier) || ke->key() == Qt::Key_Backtab) {
                            const int prev = (active_tab_index - 1 + static_cast<int>(tabs.size())) % static_cast<int>(
                                                 tabs.
                                                 size());
                            ui->tab_bar->setCurrentIndex(prev);
                        } else {
                            const int next = (active_tab_index + 1) % static_cast<int>(tabs.size());
                            ui->tab_bar->setCurrentIndex(next);
                        }
                    }
                    return true;
                }

                if (ke->key() >= Qt::Key_1 && ke->key() <= Qt::Key_9) {
                    const int target = ke->key() - Qt::Key_1;
                    if (target < static_cast<int>(tabs.size())) {
                        ui->tab_bar->setCurrentIndex(target);
                    }
                    return true;
                }

                if (ke->key() == Qt::Key_0) {
                    if (9 < static_cast<int>(tabs.size())) {
                        ui->tab_bar->setCurrentIndex(9);
                    }
                    return true;
                }
            } else if (ke->key() == Qt::Key_F3) {
                if (const auto *pane = open_find_pane(); pane && !pane->bar->search_text().isEmpty()) {
                    if (ke->modifiers().testFlag(Qt::ShiftModifier)) {
                        pane->canvas->find_previous();
                    } else {
                        pane->canvas->find_next();
                    }
                    return true;
                }
            } else if (const auto *pane = ke->key() == Qt::Key_Escape ? open_find_pane() : nullptr; pane) {
                pane->bar->dismiss();
                return true;
            } else if (session && session->active_token_id() != 0) {
                const QWidget *fw = QApplication::focusWidget();
                const bool is_input = fw && (qobject_cast<const QLineEdit *>(fw) || qobject_cast<const QSpinBox *>(fw));
                if (!is_input && (ke->modifiers() == Qt::NoModifier || ke->modifiers() == Qt::KeypadModifier)) {
                    if (ke->key() == Qt::Key_Escape) {
                        session->clear_active_token();
                        session->clear_selection();
                        return true;
                    }
                    if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter ||
                        ke->key() == Qt::Key_Space || ke->key() == Qt::Key_E) {
                        session->trigger_context_menu(session->active_token_id());
                        return true;
                    }
                }
            }
        }
    } else if (event->type() == QEvent::ShortcutOverride) {
        if (const auto *ke = dynamic_cast<QKeyEvent *>(event); ke->modifiers().testFlag(Qt::ControlModifier) && !
                                                               QApplication::activeModalWidget()) {
            if (ke->key() == Qt::Key_Tab || ke->key() == Qt::Key_Backtab ||
                (ke->key() >= Qt::Key_0 && ke->key() <= Qt::Key_9) || ke->key() == Qt::Key_F) {
                event->accept();
                return true;
            }
        }
    }

    return QMainWindow::eventFilter(obj, event);
}

const MainWindow::FindPane &MainWindow::focused_find_pane() const {
    if (const auto *focused = QApplication::focusWidget()) {
        for (const auto &pane: find_panes) {
            if (pane.canvas && (pane.canvas == focused || pane.canvas->isAncestorOf(focused))) return pane;
        }
    }
    return find_panes.back();
}

const MainWindow::FindPane *MainWindow::open_find_pane() const {
    for (const auto &pane: find_panes) {
        if (pane.bar && pane.bar->isVisible()) return &pane;
    }
    return nullptr;
}

void MainWindow::reposition_findbar(const FindPane &pane) {
    constexpr int margin = 10;
    const int available = pane.canvas->viewport()->width() - 2 * margin;
    pane.bar->resize(std::clamp(available, 0, 380), pane.bar->sizeHint().height());
    pane.bar->move(std::max(margin, available + margin - pane.bar->width()), margin);
    pane.bar->raise();
}

void MainWindow::show_findbar() {
    const auto &pane = focused_find_pane();
    if (!pane.bar) return;
    if (const auto *focused = QApplication::focusWidget(); focused && pane.bar->isAncestorOf(focused)) {
        pane.bar->focus_input();
        return;
    }
    if (const auto *other = open_find_pane(); other && other != &pane) {
        other->bar->hide();
        other->canvas->clear_search();
        if (other->canvas == ui->cn_input) clear_source_search();
    }
    const bool was_open = pane.bar->isVisible();
    reposition_findbar(pane);
    pane.bar->show();
    const QString selected = pane.canvas->selected_text().trimmed();
    const QString query = pane.bar->search_text();
    if (!selected.isEmpty() && !selected.contains(u'\n') && selected != query) {
        pane.bar->set_search_text(selected);
    } else if (pane.bar->all_pages()) {
        refresh_source_search();
    } else if (!was_open && !query.isEmpty()) {
        pane.canvas->search(query);
    }
    pane.bar->focus_input();
}

void MainWindow::sync_search_highlights(const TokenCanvas &source) const {
    for (const auto &pane: find_panes) {
        if (pane.canvas != &source) pane.canvas->show_aligned_matches(source);
    }
}

void MainWindow::clear_source_search() {
    searched_source.clear();
    source_query.clear();
    source_matches.clear();
    source_match_index = -1;
}

void MainWindow::refresh_source_search() {
    auto *bar = find_panes.front().bar;
    if (!bar || !bar->isVisible() || !bar->all_pages()) return;
    const auto *cur = current_tab();
    const QString query = bar->search_text().trimmed();
    const QString text = cur && !query.isEmpty() ? cur->input_text : QString{};
    if (text != searched_source || query != source_query) {
        source_matches.clear();
        source_match_index = -1;
        searched_source = text;
        source_query = query;
        if (!query.isEmpty()) {
            for (qsizetype pos = 0; (pos = text.indexOf(query, pos, Qt::CaseInsensitive)) != -1; pos += query.size()) {
                source_matches.push_back(static_cast<size_t>(pos));
            }
        }
    }
    bar->set_matches_count(source_match_index, static_cast<int>(source_matches.size()));
    if (source_match_index >= 0 && cur && cur->current_doc && session->document() == cur->current_doc) {
        ui->cn_input->show_source_match(source_matches[source_match_index], source_query.size());
    } else {
        ui->cn_input->show_source_match(0, 0);
    }
    sync_search_highlights(*ui->cn_input);
}

void MainWindow::step_source_search(const int direction) {
    refresh_source_search();
    const auto count = static_cast<int>(source_matches.size());
    if (!count) return;
    if (source_match_index < 0) source_match_index = direction > 0 ? 0 : count - 1;
    else source_match_index = (source_match_index + direction + count) % count;
    go_to_source(source_matches[source_match_index]);
}
