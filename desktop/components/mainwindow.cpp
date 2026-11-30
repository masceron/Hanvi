#include <QFileDialog>
#include <QDir>
#include <QMessageBox>
#include <QDesktopServices>
#include <QUrl>
#include <QScrollBar>
#include <QShortcut>
#include <QtConcurrentRun>
#include <QTimer>
#include <QToolButton>
#include <QFileInfo>
#include <QIcon>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QWindow>
#include <QMenu>
#include <QButtonGroup>
#include <algorithm>
#include <utility>

#ifdef Q_OS_WIN
#include <windowsx.h>
#include <dwmapi.h>
#endif

#include "ui_mainwindow.h"
#include "app/app.h"
#include "app/desktop_io.h"
#include "core/io.h"
#include "mainwindow.h"
#include "rulepopup.h"
#include "dictpopup.h"
#include "namesetsmanager.h"
#include "namesetchooser.h"
#include "core/converter.h"
#include "qt_utils.h"
#include "core/dict.h"
#include "core/unicode_utils.h"
#include "documents/token_canvas.h"
#include "findbar.h"
#include "entrieseditor.h"
#include "historydialog.h"
#include "appearancedialog.h"

namespace {
    class HanviTabBar : public QTabBar {
    public:
        explicit HanviTabBar(QWidget *parent = nullptr) : QTabBar(parent) {
        }

        [[nodiscard]] QSize sizeHint() const override {
            if (count() == 0) {
                return {0, 32};
            }

            int total_width = 0;
            for (int i = 0; i < count(); ++i) {
                const int w = tabRect(i).isValid() ? tabRect(i).width() : 0;
                total_width += std::max(w, tabSizeHint(i).width());
            }
            return {total_width + 8, 32};
        }

        [[nodiscard]] QSize minimumSizeHint() const override {
            return {60, 32};
        }

    protected:
        void mousePressEvent(QMouseEvent *event) override {
            if (event->button() == Qt::MiddleButton) {
                middle_pressed_tab = tabAt(event->position().toPoint());
                event->accept();
                return;
            }
            QTabBar::mousePressEvent(event);
        }

        void mouseReleaseEvent(QMouseEvent *event) override {
            if (event->button() == Qt::MiddleButton) {
                if (const int release_index = tabAt(event->position().toPoint());
                    release_index != -1 && release_index == middle_pressed_tab) {
                    emit tabCloseRequested(release_index);
                }
                middle_pressed_tab = -1;
                event->accept();
                return;
            }
            QTabBar::mouseReleaseEvent(event);
        }

        void tabInserted(const int index) override {
            QTabBar::tabInserted(index);
            updateGeometry();
        }

        void tabRemoved(const int index) override {
            QTabBar::tabRemoved(index);
            updateGeometry();
        }

        void tabLayoutChange() override {
            QTabBar::tabLayoutChange();
            updateGeometry();
        }

    private:
        int middle_pressed_tab = -1;
    };

    QString chinese_char_count_suffix(const NovelTab *tab) {
        if (!tab) return {};
        const size_t count = tab->current_page_chinese_char_count();
        return count == 1
                   ? QStringLiteral(" (1 character)")
                   : QStringLiteral(" (%1 characters)").arg(count);
    }

    QString sanitize_filename_part(const QString &name) {
        QString cleaned;
        cleaned.reserve(name.size());
        static constexpr QStringView invalid_chars = uR"(<>:"/\|?*)";
        for (const QChar ch : name) {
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

void NovelTab::set_text(const QString &text) {
    input_text = to_qstring(normalize_text(q_to_u16(text)));
    text_signature.clear();
    overrides.clear();
    reported_stale_offsets.clear();
    skipped_saved_fixes = false;
    repaginate();
}

void NovelTab::repaginate() {
    pages = paginate_q(input_text, page_length);
    if (current_page >= pages.size()) {
        current_page = std::max(0, static_cast<int>(pages.size()) - 1);
    }
}

size_t NovelTab::current_page_chinese_char_count() const noexcept {
    if (current_page < 0 || current_page >= pages.size()) {
        return 0;
    }
    return hanvi::count_chinese_chars(q_to_u16(pages[current_page]));
}

NovelTab *MainWindow::current_tab() noexcept {
    if (active_tab_index >= 0 && active_tab_index < static_cast<int>(tabs.size())) {
        return tabs[active_tab_index].get();
    }
    return nullptr;
}

const NovelTab *MainWindow::current_tab() const noexcept {
    if (active_tab_index >= 0 && active_tab_index < static_cast<int>(tabs.size())) {
        return tabs[active_tab_index].get();
    }
    return nullptr;
}

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent), ui(new Ui::MainWindow),
                                          session(new DocumentSession(this)) {
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
    setAcceptDrops(true);
    ui->setupUi(this);
    setWindowTitle("Hanvi");

#ifdef Q_OS_WIN
    const auto hwnd = reinterpret_cast<HWND>(winId());
    const DWORD style = GetWindowLong(hwnd, GWL_STYLE);
    SetWindowLong(hwnd, GWL_STYLE, WS_THICKFRAME | style | WS_CAPTION | WS_MAXIMIZEBOX | WS_MINIMIZEBOX);
    constexpr MARGINS shadow = {.cxLeftWidth = 1, .cxRightWidth = 1, .cyTopHeight = 1, .cyBottomHeight = 1};
    DwmExtendFrameIntoClientArea(hwnd, &shadow);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOZORDER | SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED);
#endif

    setWindowState(Qt::WindowMaximized);

    ui->verticalLayout->setContentsMargins(0, 0, 0, 0);
    ui->verticalLayout->setSpacing(0);
    ui->bottom_bar->setContentsMargins(8, 4, 8, 6);

    tab_container = new QWidget(this);
    tab_container->setObjectName("tab_container");
    tab_container->setFixedHeight(40);
    tab_container->installEventFilter(this);
    qApp->installEventFilter(this);
    auto *tab_layout = new QHBoxLayout(tab_container);
    tab_layout->setContentsMargins(8, 0, 0, 0);
    tab_layout->setSpacing(2);

    hamburger_btn = new QPushButton(tab_container);
    hamburger_btn->setObjectName("hamburger_btn");
    hamburger_btn->setIconSize(QSize(16, 16));
    hamburger_btn->setFixedSize(32, 32);
    hamburger_btn->setCursor(Qt::PointingHandCursor);
    hamburger_btn->setToolTip("Menu");
    setup_hamburger_menu(hamburger_btn);

    tab_bar = new HanviTabBar(tab_container);
    tab_bar->setTabsClosable(false);
    tab_bar->setMovable(true);
    tab_bar->setDrawBase(false);
    tab_bar->setExpanding(false);
    tab_bar->setUsesScrollButtons(true);
    tab_bar->setElideMode(Qt::ElideRight);
    tab_bar->setFixedHeight(32);
    tab_bar->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);

    QFont tab_font = tab_bar->font();
    tab_font.setFamilies({"Noto Sans", "Noto Sans SC"});
    tab_font.setPointSizeF(9.5);
    tab_font.setWeight(QFont::Normal);
    tab_bar->setFont(tab_font);

    add_tab_btn = new QPushButton(tab_container);
    add_tab_btn->setObjectName("add_tab_btn");
    add_tab_btn->setIconSize(QSize(14, 14));
    add_tab_btn->setFixedSize(32, 32);
    add_tab_btn->setCursor(Qt::PointingHandCursor);
    add_tab_btn->setToolTip("New tab (Ctrl+T)");

    min_btn = new QPushButton(tab_container);
    min_btn->setObjectName("window_min_btn");
    min_btn->setIconSize(QSize(16, 16));
    min_btn->setFixedSize(44, 40);
    min_btn->setToolTip("Minimize");
    connect(min_btn, &QPushButton::clicked, this, &MainWindow::showMinimized);

    max_btn = new QPushButton(tab_container);
    max_btn->setObjectName("window_max_btn");
    max_btn->setIconSize(QSize(16, 16));
    max_btn->setFixedSize(44, 40);
    connect(max_btn, &QPushButton::clicked, this, [this] {
        if (isMaximized()) showNormal();
        else showMaximized();
    });

    close_win_btn = new QPushButton(tab_container);
    close_win_btn->setObjectName("window_close_btn");
    close_win_btn->setIconSize(QSize(16, 16));
    close_win_btn->setFixedSize(44, 40);
    close_win_btn->setToolTip("Close");
    connect(close_win_btn, &QPushButton::clicked, this, &MainWindow::close);

    tab_layout->addWidget(hamburger_btn);
    tab_layout->addWidget(tab_bar, 0, Qt::AlignVCenter);
    tab_layout->addWidget(add_tab_btn);
    tab_layout->addStretch(1);
    tab_layout->addWidget(min_btn);
    tab_layout->addWidget(max_btn);
    tab_layout->addWidget(close_win_btn);

    ui->verticalLayout->insertWidget(0, tab_container);

    connect(tab_bar, &QTabBar::currentChanged, this, [this](const int index) {
        switch_to_tab(index);
    });

    connect(tab_bar, &QTabBar::tabCloseRequested, this, &MainWindow::close_tab);

    connect(tab_bar, &QTabBar::tabMoved, this, [this](const int from, const int to) {
        if (from == to || from < 0 || to < 0 ||
            from >= static_cast<int>(tabs.size()) || to >= static_cast<int>(tabs.size())) {
            return;
        }

        auto moving = std::move(tabs[from]);
        tabs.erase(tabs.begin() + from);
        tabs.insert(tabs.begin() + to, std::move(moving));

        active_tab_index = tab_bar->currentIndex();

        if (converting_tab_index == from) {
            converting_tab_index = to;
        } else if (from < converting_tab_index && to >= converting_tab_index) {
            converting_tab_index--;
        } else if (from > converting_tab_index && to <= converting_tab_index) {
            converting_tab_index++;
        }
    });

    connect(add_tab_btn, &QPushButton::clicked, this, [this] {
        create_new_tab("Untitled");
    });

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
        connect(bar, &findbar::search_requested, canvas, &TokenCanvas::search);
        connect(bar, &findbar::next_requested, canvas, &TokenCanvas::find_next);
        connect(bar, &findbar::previous_requested, canvas, &TokenCanvas::find_previous);
        connect(bar, &findbar::closed, canvas, [canvas = canvas] {
            canvas->clear_search();
            canvas->setFocus();
        });
        connect(canvas, &TokenCanvas::search_results_changed, bar, &findbar::set_matches_count);
    }

    connect(session, &DocumentSession::request_dict_popup, this, &MainWindow::on_request_dict_popup);
    connect(session, &DocumentSession::request_rule_popup, this, &MainWindow::on_request_rule_popup);

    ui->left_right->setStretchFactor(0, 1);
    ui->left_right->setStretchFactor(1, 4);

    connect(ui->read_from_clipboard, &QAction::triggered, this, [this] {
        if (const auto input = load_from_clipboard(); input.has_value()) {
            auto *cur = current_tab();
            if (!cur) {
                create_new_tab("Clipboard", input.value(), "");
                return;
            }
            save_current_tab_state();
            cur->title = "Clipboard";
            cur->file_name.clear();
            cur->source_path.clear();
            cur->is_saved_file = false;
            cur->current_page = 0;
            cur->current_doc = nullptr;
            cur->set_text(input.value());
            tab_bar->setTabText(active_tab_index, cur->title);
            tab_bar->setTabToolTip(active_tab_index, "");
            tab_bar->updateGeometry();
            setWindowTitle(cur->title + " - Hanvi");
            convert_and_display(false);
        } else {
            QMessageBox msgBox;
            msgBox.setText("Cannot read text from clipboard.");
            msgBox.exec();
        }
    });

    connect(ui->read_from_file, &QAction::triggered, this, [this] {
        static QString prev_dir = "/";
        const auto name = QFileDialog::getOpenFileName(this, "Open Novel", prev_dir, "Text files (*.txt)");
        if (name.isEmpty()) return;
        prev_dir = QFileInfo(name).absolutePath();
        open_file_path(name);
    });

    connect(&watcher, &QFutureWatcher<PageConversion>::finished, this,
            &MainWindow::update_display);
    connect(&plain_watcher, &QFutureWatcher<QString>::finished, this, [this] {
        const QString save_path = std::exchange(export_path, {});
        if (!save_path.isEmpty() && !save_to_file(save_path, plain_watcher.result())) {
            ui->statusbar->showMessage("File saved to " + save_path);
            ui->progress_bar->setValue(100);
            QDesktopServices::openUrl(QUrl("file:///" + save_path.left(save_path.lastIndexOf('/'))));
        } else ui->statusbar->showMessage("Some error occurred and the file were not saved.");
    });

    connect(ui->char_per_page, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](const int val) {
        if (auto *cur = current_tab()) {
            cur->current_page = 0;
            cur->page_length = val;
            cur->repaginate();
            cur->current_doc = nullptr;
            convert_and_display(false);
        }
    });

    connect(ui->save_to_file, &QAction::triggered, this, [this] {
        auto *cur = current_tab();
        if (!cur || cur->input_text.isEmpty() || !export_path.isEmpty()) return;

        const bool repeat_export = cur->is_saved_file && !same_novel_path(cur->file_name, cur->source_path);
        const QString initial_path = cur->file_name.isEmpty()
            ? QStringLiteral("/")
            : (repeat_export ? cur->file_name : suggested_save_path(cur->file_name));
        const QString name = QFileDialog::getSaveFileName(this, "Save to...", initial_path, "Text files (*.txt)");
        if (name.isEmpty()) return;
        cur->file_name = name;
        cur->is_saved_file = true;
        convert_to_file();
    });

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

        auto *edit_action = menu->addAction("Edit Entries...");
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

        auto *choose_action = menu->addAction("Choose Nameset...");
        connect(choose_action, &QAction::triggered, ui->current_name_set, &QPushButton::click);

        auto *manage_action = menu->addAction("Namesets Manager...");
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

    ui->current_page->setValidator(new QIntValidator(1, 9999, this));
    connect(ui->current_page, &QLineEdit::editingFinished, this, [this] {
        if (auto *cur = current_tab(); cur && !cur->pages.isEmpty()) {
            const auto target = std::clamp(ui->current_page->text().toInt(), 1, static_cast<int>(cur->pages.size()));
            cur->current_page = target - 1;
            cur->current_doc = nullptr;
            convert_and_display(false);
        }
    });

    ui->read_from_file->setShortcut(QKeySequence());
    ui->read_from_clipboard->setShortcut(QKeySequence());
    ui->save_to_file->setShortcut(QKeySequence());

    create_new_tab("Untitled");

#ifdef Q_OS_WIN
    m_powerNotify = RegisterSuspendResumeNotification(
        reinterpret_cast<HANDLE>(winId()),
        DEVICE_NOTIFY_WINDOW_HANDLE
    );
#endif

    connect(ui->previous_page, &QPushButton::clicked, this, [this] {
        if (auto *cur = current_tab(); cur && cur->current_page > 0) {
            cur->current_page--;
            cur->current_doc = nullptr;
            convert_and_display(false);
        }
    });
    connect(ui->next_page, &QPushButton::clicked, this, [this] {
        if (auto *cur = current_tab(); cur && cur->current_page < cur->pages.size() - 1) {
            cur->current_page++;
            cur->current_doc = nullptr;
            convert_and_display(false);
        }
    });

    auto *seg_group = new QButtonGroup(this);
    seg_group->setExclusive(true);
    seg_group->addButton(ui->seg_freq_btn, static_cast<int>(Segmentation::Frequency));
    seg_group->addButton(ui->seg_greedy_btn, static_cast<int>(Segmentation::Greedy));
    update_segmentation_controls();
    connect(seg_group, &QButtonGroup::idClicked, this, [this](const int id) {
        const auto mode = static_cast<Segmentation>(id);
        if (hanvi::segmentation == mode) return;
        hanvi::segmentation = mode;
        save_frequency_segmentation(mode == Segmentation::Frequency);
        if (auto *cur = current_tab(); cur && !cur->input_text.isEmpty()) {
            cur->current_doc = nullptr;
            convert_and_display(true);
        }
    });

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
        if (auto *cur = current_tab(); cur && cur->current_page > 0) {
            cur->current_page--;
            cur->current_doc = nullptr;
            convert_and_display(false);
        }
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
        if (auto *cur = current_tab(); cur && cur->current_page < cur->pages.size() - 1) {
            cur->current_page++;
            cur->current_doc = nullptr;
            convert_and_display(false);
        }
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

void MainWindow::setup_hamburger_menu(QPushButton *btn) {
    auto *menu = new QMenu(this);
    menu->setObjectName("hamburger_menu");
    menu->setToolTipsVisible(true);

    auto *open_action = menu->addAction("Open File...");
    open_action->setShortcut(QKeySequence::Open);
    open_action->setShortcutContext(Qt::WindowShortcut);
    this->addAction(open_action);
    connect(open_action, &QAction::triggered, ui->read_from_file, &QAction::trigger);
    setup_recent_novels_menu(menu);

    auto *paste_action = menu->addAction("Read from Clipboard");
    paste_action->setShortcut(QKeySequence::Paste);
    paste_action->setShortcutContext(Qt::WindowShortcut);
    this->addAction(paste_action);
    connect(paste_action, &QAction::triggered, ui->read_from_clipboard, &QAction::trigger);

    auto *save_action = menu->addAction("Save to File...");
    save_action->setShortcut(QKeySequence::Save);
    save_action->setShortcutContext(Qt::WindowShortcut);
    this->addAction(save_action);
    connect(save_action, &QAction::triggered, ui->save_to_file, &QAction::trigger);

    auto *copy_vn_action = menu->addAction("Copy Vietnamese");
    copy_vn_action->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C));
    copy_vn_action->setShortcutContext(Qt::WindowShortcut);
    this->addAction(copy_vn_action);
    connect(copy_vn_action, &QAction::triggered, this, [this] {
        ui->vn_output->copy_all_to_clipboard();
        ui->statusbar->showMessage("Vietnamese text copied to clipboard.", 2000);
    });

    menu->addSeparator();

    auto *edit_nameset_action = menu->addAction("Active Nameset Entries...");
    connect(edit_nameset_action, &QAction::triggered, this, [this] {
        auto *cur = current_tab();
        const int set_id = cur ? cur->name_set_id : current_name_set_id;
        if (set_id == -1) {
            QMessageBox::information(this, "Active Nameset", "No nameset is currently active. Select a nameset first.");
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

    const auto *nameset_action = menu->addAction("Namesets Manager...");
    connect(nameset_action, &QAction::triggered, this, [this] {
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

    menu->addSeparator();

    auto *dict_phrases_action = menu->addAction("Dictionary: Phrases...");
    dict_phrases_action->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_D));
    dict_phrases_action->setShortcutContext(Qt::WindowShortcut);
    this->addAction(dict_phrases_action);
    connect(dict_phrases_action, &QAction::triggered, this, [this] {
        auto *editor = new entrieseditor(this);
        editor->setAttribute(Qt::WA_DeleteOnClose);
        editor->set_phrases();
        connect(editor, &entrieseditor::entries_changed, this, [this] {
            if (auto *cur = current_tab()) cur->current_doc = nullptr;
            convert_and_display(true);
        });
        editor->exec();
    });

    auto *dict_names_action = menu->addAction("Dictionary: Global Names...");
    dict_names_action->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_D));
    dict_names_action->setShortcutContext(Qt::WindowShortcut);
    this->addAction(dict_names_action);
    connect(dict_names_action, &QAction::triggered, this, [this] {
        auto *editor = new entrieseditor(this);
        editor->setAttribute(Qt::WA_DeleteOnClose);
        editor->set_global_names();
        connect(editor, &entrieseditor::entries_changed, this, [this] {
            if (auto *cur = current_tab()) cur->current_doc = nullptr;
            convert_and_display(true);
        });
        editor->exec();
    });

    auto *history_action = menu->addAction("Recent Changes...");
    history_action->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_H));
    history_action->setShortcutContext(Qt::WindowShortcut);
    this->addAction(history_action);
    connect(history_action, &QAction::triggered, this, [this] {
        auto *dialog = new HistoryDialog(this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(dialog, &HistoryDialog::entries_changed, this, [this] {
            if (auto *cur = current_tab()) cur->current_doc = nullptr;
            convert_and_display(true);
        });
        dialog->exec();
    });

    auto *appearance_action = menu->addAction("Appearance...");
    connect(appearance_action, &QAction::triggered, this, [this] {
        auto *dialog = new AppearanceDialog(appearance_, this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(dialog, &AppearanceDialog::settings_changed, this, [this](const AppearanceSettings &settings) {
            apply_appearance(settings);
            save_appearance(settings);
        });
        dialog->exec();
    });

    auto *reconvert_action = menu->addAction("Re-convert");
    reconvert_action->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_R));
    reconvert_action->setShortcutContext(Qt::WindowShortcut);
    this->addAction(reconvert_action);
    connect(reconvert_action, &QAction::triggered, this, [this] {
        if (auto *cur = current_tab(); cur && !cur->input_text.isEmpty()) {
            cur->current_doc = nullptr;
            convert_and_display(true);
        }
    });

    auto *reload_dict_action = menu->addAction("Reload Dictionary");
    reload_dict_action->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R));
    reload_dict_action->setShortcutContext(Qt::WindowShortcut);
    this->addAction(reload_dict_action);
    connect(reload_dict_action, &QAction::triggered, this, [this, reload_dict_action] {
        ui->progress_bar->setValue(0);
        ui->statusbar->showMessage("Reloading dictionary...");
        reload_dict_action->setEnabled(false);
        QCoreApplication::processEvents();
        reload_dict([this, reload_dict_action] {
            QMetaObject::invokeMethod(this, [this, reload_dict_action] {
                update_segmentation_controls();
                if (auto *cur = current_tab()) {
                    cur->current_doc = nullptr;
                }
                convert_and_display(true);
                reload_dict_action->setEnabled(true);
            }, Qt::QueuedConnection);
        });
    });

    menu->addSeparator();

    auto *new_tab_action = menu->addAction("New Tab");
    new_tab_action->setShortcut(QKeySequence::AddTab);
    new_tab_action->setShortcutContext(Qt::WindowShortcut);
    this->addAction(new_tab_action);
    connect(new_tab_action, &QAction::triggered, this, [this] {
        create_new_tab("Untitled");
    });

    auto *close_tab_action = menu->addAction("Close Tab");
    close_tab_action->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_W));
    close_tab_action->setShortcutContext(Qt::WindowShortcut);
    this->addAction(close_tab_action);
    connect(close_tab_action, &QAction::triggered, this, [this] {
        close_tab(active_tab_index);
    });

    menu->addSeparator();

    auto *exit_action = menu->addAction("Exit");
    exit_action->setShortcut(QKeySequence(Qt::ALT | Qt::Key_F4));
    exit_action->setShortcutContext(Qt::WindowShortcut);
    this->addAction(exit_action);
    connect(exit_action, &QAction::triggered, this, &MainWindow::close);

    connect(btn, &QPushButton::clicked, this, [btn, menu] {
        menu->popup(btn->mapToGlobal(QPoint(0, btn->height())));
    });
}

void MainWindow::update_max_restore_button() const {
    if (!max_btn) return;
    const QString color = theme_colors_for(appearance_.theme).icon_color;
    if (isMaximized()) {
        max_btn->setIcon(themed_svg_icon(QStringLiteral(":/resources/window_restore.svg"), color));
        max_btn->setToolTip("Restore Down");
    } else {
        max_btn->setIcon(themed_svg_icon(QStringLiteral(":/resources/window_max.svg"), color));
        max_btn->setToolTip("Maximize");
    }
    max_btn->setIconSize(QSize(16, 16));
}

void MainWindow::update_chrome_icons() const {
    const QString color = theme_colors_for(appearance_.theme).icon_color;
    const QString hover_color = appearance_.theme == ThemeId::Dark ? QStringLiteral("#ffffff") : color;

    if (hamburger_btn) {
        hamburger_btn->setIcon(themed_svg_icon(QStringLiteral(":/resources/hamburger.svg"), color));
    }
    if (add_tab_btn) {
        add_tab_btn->setIcon(themed_svg_icon(
            QStringLiteral(":/resources/add.svg"), color, QStringLiteral(":/resources/add_hover.svg"), hover_color));
    }
    if (min_btn) {
        min_btn->setIcon(themed_svg_icon(QStringLiteral(":/resources/window_min.svg"), color));
    }
    update_max_restore_button();
    if (close_win_btn) {
        close_win_btn->setIcon(themed_svg_icon(QStringLiteral(":/resources/window_close.svg"), color,
                                               QStringLiteral(":/resources/window_close_hover.svg"),
                                               QStringLiteral("#ffffff")));
    }

    if (tab_bar) {
        const QIcon tab_close = themed_svg_icon(QStringLiteral(":/resources/close.svg"), color,
                                                QStringLiteral(":/resources/close_hover.svg"), hover_color);
        for (int i = 0; i < tab_bar->count(); ++i) {
            if (auto *btn = qobject_cast<QToolButton *>(tab_bar->tabButton(i, QTabBar::RightSide))) {
                btn->setIcon(tab_close);
            }
        }
    }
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

    update_chrome_icons();
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event) {
    const QMimeData *mime = event->mimeData();
    if (mime->hasUrls()) {
        for (const QUrl &url : mime->urls()) {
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
        for (const QUrl &url : mime->urls()) {
            if (url.isLocalFile()) paths.append(url.toLocalFile());
        }
        if (!paths.isEmpty()) {
            event->acceptProposedAction();
            QTimer::singleShot(0, this, [this, paths] {
                for (const QString &path : paths) open_file_path(path);
            });
            return;
        }
    }
    if (mime->hasText() && !mime->text().trimmed().isEmpty()) {
        event->acceptProposedAction();
        QTimer::singleShot(0, this, [this, text = mime->text()] { open_dropped_text(text); });
    }
}

void MainWindow::open_dropped_text(const QString &text) {
    if (auto *cur = current_tab(); cur && cur->input_text.isEmpty()) {
        cur->title = QStringLiteral("Dropped");
        cur->file_name.clear();
        cur->is_saved_file = false;
        cur->current_page = 0;
        cur->current_doc = nullptr;
        cur->set_text(text);
        tab_bar->setTabText(active_tab_index, cur->title);
        tab_bar->setTabToolTip(active_tab_index, QString());
        tab_bar->updateGeometry();
        setWindowTitle(cur->title + " - Hanvi");
        convert_and_display(false);
    } else {
        create_new_tab(QStringLiteral("Dropped"), text, QString());
    }
}

#ifdef Q_OS_WIN
void MainWindow::triggerDpiRecovery() {
    QTimer::singleShot(500, this, [this]() {
        const auto hwnd = reinterpret_cast<HWND>(winId());
        if (!hwnd) return;

        const int screenW = GetSystemMetrics(SM_CXSCREEN);
        const int screenH = GetSystemMetrics(SM_CYSCREEN);

        SendNotifyMessageW(HWND_BROADCAST, WM_DISPLAYCHANGE, 32, MAKELPARAM(screenW, screenH));

        if (windowHandle()) {
            if (QScreen *primary = QGuiApplication::primaryScreen(); primary && windowHandle()->screen() != primary) {
                windowHandle()->setScreen(primary);
            }
        }

        const UINT realDpi = GetDpiForWindow(hwnd);
        RECT rc;
        GetWindowRect(hwnd, &rc);
        SendMessageW(hwnd, WM_DPICHANGED, MAKEWPARAM(realDpi, realDpi), reinterpret_cast<LPARAM>(&rc));

        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);

        const QFont f = QApplication::font();
        QApplication::setFont(f);

        this->updateGeometry();
        this->repaint();
    });
}
#endif

void MainWindow::changeEvent(QEvent *event) {
    if (event->type() == QEvent::WindowStateChange) {
        update_max_restore_button();
    }
    QMainWindow::changeEvent(event);
}

bool MainWindow::eventFilter(QObject *obj, QEvent *event) {
#ifndef Q_OS_WIN
    if (obj == windowHandle() && handle_edge_resize(event)) {
        return true;
    }
#endif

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
                            tab_bar->setCurrentIndex(prev);
                        } else {
                            const int next = (active_tab_index + 1) % static_cast<int>(tabs.size());
                            tab_bar->setCurrentIndex(next);
                        }
                    }
                    return true;
                }

                if (ke->key() >= Qt::Key_1 && ke->key() <= Qt::Key_9) {
                    const int target = ke->key() - Qt::Key_1;
                    if (target < static_cast<int>(tabs.size())) {
                        tab_bar->setCurrentIndex(target);
                    }
                    return true;
                }

                if (ke->key() == Qt::Key_0) {
                    if (9 < static_cast<int>(tabs.size())) {
                        tab_bar->setCurrentIndex(9);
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

    if (obj == tab_container) {
        if (event->type() == QEvent::MouseButtonPress) {
            if (const auto *me = dynamic_cast<QMouseEvent *>(event); me->button() == Qt::LeftButton) {
                if (const QWidget *child = tab_container->childAt(me->position().toPoint()); !child || child ==
                    tab_container) {
                    if (windowHandle()) {
                        windowHandle()->startSystemMove();
                        return true;
                    }
                }
            }
        } else if (event->type() == QEvent::MouseButtonDblClick) {
            if (const auto *me = dynamic_cast<QMouseEvent *>(event); me->button() == Qt::LeftButton) {
                if (const QWidget *child = tab_container->childAt(me->position().toPoint()); !child || child ==
                    tab_container) {
                    if (isMaximized()) {
                        showNormal();
                    } else {
                        showMaximized();
                    }
                    return true;
                }
            }
        }
    }
    return QMainWindow::eventFilter(obj, event);
}

#ifndef Q_OS_WIN
Qt::Edges MainWindow::resize_edges_at(const QPointF &pos) const {
    if (isMaximized() || isFullScreen()) return {};

    constexpr int border_width = 8;
    Qt::Edges edges;
    if (pos.x() < border_width) edges |= Qt::LeftEdge;
    if (pos.x() >= width() - border_width) edges |= Qt::RightEdge;
    if (pos.y() < border_width) edges |= Qt::TopEdge;
    if (pos.y() >= height() - border_width) edges |= Qt::BottomEdge;
    return edges;
}

void MainWindow::update_resize_cursor(const Qt::Edges edges) {
    if (edges == resize_cursor_edges) return;

    Qt::CursorShape shape;
    if (edges == (Qt::LeftEdge | Qt::TopEdge) || edges == (Qt::RightEdge | Qt::BottomEdge)) {
        shape = Qt::SizeFDiagCursor;
    } else if (edges == (Qt::RightEdge | Qt::TopEdge) || edges == (Qt::LeftEdge | Qt::BottomEdge)) {
        shape = Qt::SizeBDiagCursor;
    } else if (edges & (Qt::LeftEdge | Qt::RightEdge)) {
        shape = Qt::SizeHorCursor;
    } else {
        shape = Qt::SizeVerCursor;
    }

    if (resize_cursor_edges) QGuiApplication::restoreOverrideCursor();
    if (edges) QGuiApplication::setOverrideCursor(shape);
    resize_cursor_edges = edges;
}

bool MainWindow::handle_edge_resize(QEvent *event) {
    switch (event->type()) {
        case QEvent::MouseMove:
            if (const auto *me = dynamic_cast<QMouseEvent *>(event); me->buttons() == Qt::NoButton) {
                update_resize_cursor(resize_edges_at(me->position()));
            }
            break;
        case QEvent::MouseButtonPress:
            if (const auto *me = dynamic_cast<QMouseEvent *>(event); me->button() == Qt::LeftButton) {
                if (const Qt::Edges edges = resize_edges_at(me->position());
                    edges && windowHandle()->startSystemResize(edges)) {
                    update_resize_cursor({});
                    return true;
                }
            }
            break;
        case QEvent::Leave:
            update_resize_cursor({});
            break;
        default:
            break;
    }
    return false;
}
#endif

#ifdef Q_OS_WIN
bool MainWindow::nativeEvent(const QByteArray &eventType, void *message, qintptr *result) {
    if (eventType == "windows_generic_MSG") {
        if (const auto *msg = static_cast<MSG *>(message);
            msg->message == WM_POWERBROADCAST && (
                msg->wParam == PBT_APMRESUMEAUTOMATIC || msg->wParam == PBT_APMRESUMESUSPEND)) {
            triggerDpiRecovery();
        } else if (msg->message == WM_NCCALCSIZE) {
            if (msg->wParam == TRUE) {
                auto *params = reinterpret_cast<NCCALCSIZE_PARAMS *>(msg->lParam);
                WINDOWPLACEMENT wp;
                wp.length = sizeof(WINDOWPLACEMENT);
                GetWindowPlacement(msg->hwnd, &wp);

                if (wp.showCmd == SW_SHOWMAXIMIZED) {
                    const int borderX = GetSystemMetrics(SM_CXFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
                    const int borderY = GetSystemMetrics(SM_CYFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);

                    params->rgrc[0].left += borderX;
                    params->rgrc[0].top += borderY;
                    params->rgrc[0].right -= borderX;
                    params->rgrc[0].bottom -= borderY;
                }
                *result = 0;
                return true;
            }
        } else if (msg->message == WM_GETMINMAXINFO) {
            auto *mmi = reinterpret_cast<MINMAXINFO *>(msg->lParam);
            const auto hMonitor = MonitorFromWindow(reinterpret_cast<HWND>(winId()), MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi;
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfo(hMonitor, &mi)) {
                mmi->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
                mmi->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
                mmi->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
                mmi->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
            }
            *result = 0;
            return true;
        } else if (msg->message == WM_NCHITTEST) {
            const POINT pt = {.x = GET_X_LPARAM(msg->lParam), .y = GET_Y_LPARAM(msg->lParam)};
            RECT rc;
            GetWindowRect(reinterpret_cast<HWND>(winId()), &rc);

            if (!isMaximized()) {
                constexpr int border_width = 8;
                const bool left = pt.x >= rc.left && pt.x < rc.left + border_width;
                const bool right = pt.x < rc.right && pt.x >= rc.right - border_width;
                const bool top = pt.y >= rc.top && pt.y < rc.top + border_width;
                const bool bottom = pt.y < rc.bottom && pt.y >= rc.bottom - border_width;

                if (top && left) {
                    *result = HTTOPLEFT;
                    return true;
                }
                if (top && right) {
                    *result = HTTOPRIGHT;
                    return true;
                }
                if (bottom && left) {
                    *result = HTBOTTOMLEFT;
                    return true;
                }
                if (bottom && right) {
                    *result = HTBOTTOMRIGHT;
                    return true;
                }
                if (left) {
                    *result = HTLEFT;
                    return true;
                }
                if (right) {
                    *result = HTRIGHT;
                    return true;
                }
                if (top) {
                    *result = HTTOP;
                    return true;
                }
                if (bottom) {
                    *result = HTBOTTOM;
                    return true;
                }
            }

            POINT client_pt = pt;
            ScreenToClient(reinterpret_cast<HWND>(winId()), &client_pt);
            const qreal dpr = devicePixelRatioF();
            const QPoint local_pos(
                static_cast<int>(std::round(client_pt.x / dpr)),
                static_cast<int>(std::round(client_pt.y / dpr))
            );

            if (tab_container && tab_container->geometry().contains(local_pos)) {
                const QPoint tab_c_pos = tab_container->mapFrom(this, local_pos);
                const QWidget *child = tab_container->childAt(tab_c_pos);

                if (!child || child == tab_container) {
                    *result = HTCAPTION;
                    return true;
                }

                *result = HTCLIENT;
                return true;
            }

            *result = HTCLIENT;
            return true;
        }
    }
    return QMainWindow::nativeEvent(eventType, message, result);
}
#endif

void MainWindow::setup_tab_close_button(const int index) {
    auto *close_btn = new QToolButton(tab_bar);
    close_btn->setObjectName("tab_close_btn");
    close_btn->setFixedSize(20, 20);

    const QString color = theme_colors_for(appearance_.theme).icon_color;
    const QString hover_color = appearance_.theme == ThemeId::Dark ? QStringLiteral("#ffffff") : color;
    close_btn->setIcon(themed_svg_icon(QStringLiteral(":/resources/close.svg"), color,
                                       QStringLiteral(":/resources/close_hover.svg"), hover_color));
    close_btn->setIconSize(QSize(12, 12));

    close_btn->setCursor(Qt::PointingHandCursor);
    close_btn->setToolTip("Close tab (Ctrl+W)");

    connect(close_btn, &QToolButton::clicked, this, [this, close_btn] {
        for (int i = 0; i < tab_bar->count(); ++i) {
            if (tab_bar->tabButton(i, QTabBar::RightSide) == close_btn) {
                close_tab(i);
                break;
            }
        }
    });

    tab_bar->setTabButton(index, QTabBar::RightSide, close_btn);
    tab_bar->updateGeometry();
}

int MainWindow::create_new_tab(const QString &title, const QString &text, const QString &file_path) {
    auto tab = std::make_unique<NovelTab>();
    tab->title = title;
    tab->file_name = file_path;
    tab->page_length = ui->char_per_page->value();
    if (!text.isEmpty()) {
        tab->set_text(text);
    }
    return add_novel_tab(std::move(tab), false);
}

int MainWindow::add_novel_tab(std::unique_ptr<NovelTab> tab, const bool reuse_empty_tab) {
    const QString title = tab->title;
    const QString path = tab->source_path;
    if (reuse_empty_tab && current_tab() && current_tab()->input_text.isEmpty()) {
        const int index = active_tab_index;
        if (converting_tab_index == index) converting_tab_index = -1;
        tabs[index] = std::move(tab);
        tab_bar->setTabText(index, title);
        tab_bar->setTabToolTip(index, path);
        active_tab_index = -1;
        switch_to_tab(index);
        return index;
    }

    save_current_tab_state();
    tabs.push_back(std::move(tab));
    const int new_index = static_cast<int>(tabs.size()) - 1;

    tab_bar->blockSignals(true);
    tab_bar->addTab(title);
    if (!path.isEmpty()) {
        tab_bar->setTabToolTip(new_index, path);
    }
    tab_bar->setCurrentIndex(new_index);
    tab_bar->blockSignals(false);

    setup_tab_close_button(new_index);

    active_tab_index = -1;
    switch_to_tab(new_index);

    return new_index;
}

void MainWindow::close_tab(const int index) {
    if (index < 0 || index >= static_cast<int>(tabs.size())) return;

    if (tabs.size() <= 1) {
        close();
        return;
    }

    save_current_tab_state();

    int new_active = active_tab_index;
    if (index == active_tab_index) {
        new_active = index == static_cast<int>(tabs.size()) - 1 ? index - 1 : index;
    } else if (index < active_tab_index) {
        new_active = active_tab_index - 1;
    }

    if (converting_tab_index == index) {
        converting_tab_index = -1;
    } else if (converting_tab_index > index) {
        converting_tab_index--;
    }

    tabs.erase(tabs.begin() + index);

    tab_bar->blockSignals(true);
    tab_bar->removeTab(index);
    tab_bar->setCurrentIndex(new_active);
    tab_bar->blockSignals(false);

    active_tab_index = -1;
    switch_to_tab(new_active);
}

void MainWindow::switch_to_tab(const int index) {
    if (index < 0 || index >= static_cast<int>(tabs.size())) return;
    if (index == active_tab_index) return;

    save_current_tab_state();
    active_tab_index = index;

    if (tab_bar->currentIndex() != index) {
        tab_bar->blockSignals(true);
        tab_bar->setCurrentIndex(index);
        tab_bar->blockSignals(false);
    }

    const auto *cur = tabs[index].get();

    setWindowTitle(cur->title.isEmpty() ? "Hanvi" : cur->title + " - Hanvi");

    if (current_name_set_id != cur->name_set_id) {
        watcher.waitForFinished();
        plain_watcher.waitForFinished();
        load_name_set(cur->name_set_id);
    }
    load_data();

    ui->char_per_page->blockSignals(true);
    ui->char_per_page->setValue(cur->page_length);
    ui->char_per_page->blockSignals(false);

    update_pagination_controls();

    if (cur->current_doc) {
        session->set_document(cur->current_doc);
        ui->cn_input->set_scroll_value(cur->saved_scroll.cn);
        ui->sv_output->set_scroll_value(cur->saved_scroll.sv);
        ui->vn_output->set_scroll_value(cur->saved_scroll.vn);
        ui->statusbar->showMessage(QStringLiteral("Ready%1.").arg(chinese_char_count_suffix(cur)));
    } else if (!cur->input_text.isEmpty()) {
        session->set_document(nullptr);
        if (converting_tab_index != index) convert_and_display(false, cur->saved_scroll);
    } else {
        session->set_document(nullptr);
        ui->cn_input->set_scroll_value(0);
        ui->sv_output->set_scroll_value(0);
        ui->vn_output->set_scroll_value(0);
        ui->statusbar->showMessage("Ready.");
    }
}

void MainWindow::load_data() {
    update_segmentation_controls();

    const auto *cur = current_tab();
    const int active_set_id = cur ? cur->name_set_id : current_name_set_id;

    bool found = false;
    for (const auto &[index, title]: name_sets) {
        if (index == active_set_id) {
            ui->current_name_set->setText(QString::fromUtf16(title.data(), static_cast<qsizetype>(title.size())));
            found = true;
            break;
        }
    }

    if (!found) {
        ui->current_name_set->setText("None");
        if (active_set_id != -1) {
            load_name_set(-1);
            if (cur) const_cast<NovelTab *>(cur)->name_set_id = -1;
            convert_and_display(true);
        }
    }
}

void MainWindow::update_segmentation_controls() const {
    const bool available = frequency_segmentation_available();
    ui->seg_freq_btn->setEnabled(available);
    ui->seg_freq_btn->setToolTip(
        available
            ? QStringLiteral("Segment by word frequency: picks the likeliest word split across each line")
            : QStringLiteral("Unavailable: this dictionary has no segment weights."));
    const bool freq_active = available && hanvi::segmentation == Segmentation::Frequency;
    (freq_active ? ui->seg_freq_btn : ui->seg_greedy_btn)->setChecked(true);
}

void MainWindow::update_pagination_controls() const {
    const auto *cur = current_tab();
    const int total = cur ? static_cast<int>(cur->pages.size()) : 0;
    const int page = cur ? cur->current_page : 0;

    if (total == 0) {
        ui->current_page->setText("0");
        ui->current_page->setEnabled(false);
        ui->total_page->setText("0");
        ui->previous_page->setEnabled(false);
        ui->next_page->setEnabled(false);
    } else {
        ui->current_page->setEnabled(total > 1);
        ui->current_page->setText(QString::number(page + 1));
        ui->total_page->setText(QString::number(total));
        ui->previous_page->setEnabled(page > 0);
        ui->next_page->setEnabled(page < total - 1);
    }
}

MainWindow::~MainWindow() {
#ifdef Q_OS_WIN
    if (m_powerNotify) {
        UnregisterSuspendResumeNotification(m_powerNotify);
        m_powerNotify = nullptr;
    }
#endif

    qApp->removeEventFilter(this);
    delete ui;
}

void MainWindow::convert_and_display(const bool scroll_back, const SavedScroll initial_scroll) {
    auto *cur = current_tab();
    if (!cur) return;
    update_pagination_controls();

    if (scroll_back && session->has_document()) {
        cur->saved_scroll = {
            .cn = ui->cn_input->scroll_value(),
            .sv = ui->sv_output->scroll_value(),
            .vn = ui->vn_output->scroll_value()
        };
    } else if (!scroll_back) {
        cur->saved_scroll = initial_scroll;
    }
    schedule_reading_save();
    if (conversion_in_progress) {
        // The current tab has asked for a different conversion. Discard its old page result.
        if (converting_tab_index == active_tab_index) converting_tab_index = -1;
        return;
    }
    if (!cur->input_text.isEmpty() && cur->current_page < cur->pages.size() &&
        !cur->pages[cur->current_page].isEmpty()) {
        ui->statusbar->showMessage("Converting...");
        conversion_in_progress = true;
        converting_tab_index = active_tab_index;
        // Pages are views into input_text, which the overrides' offsets refer to.
        const auto page_start = static_cast<size_t>(cur->pages[cur->current_page].data() - cur->input_text.constData());

        auto reporter = [this](int progress) {
            QMetaObject::invokeMethod(this, [this, progress] {
                if (const auto *novel_tab = current_tab(); novel_tab && novel_tab->current_page < novel_tab->pages.
                                                           size() && novel_tab->pages[novel_tab->current_page].length()
                                                           > 0) {
                    ui->progress_bar->setValue(
                        static_cast<int>(progress * 100 / novel_tab->pages[novel_tab->current_page].length()));
                }
            });
        };

        const auto future = QtConcurrent::run(
            [page = std::u16string(q_to_u16(cur->pages[cur->current_page])), reporter,
                overrides = cur->overrides, page_start]() mutable {
                PageConversion result{
                    .document = convert(page, reporter, {.entries = overrides, .text_offset = page_start}),
                    .stale_fixes = {}
                };
                for (const size_t index: result.document->stale_overrides) {
                    result.stale_fixes.push_back(std::move(overrides[index]));
                }
                return result;
            });
        watcher.setFuture(future);
    }
}

void MainWindow::convert_to_file() {
    auto *cur = current_tab();
    if (!cur || cur->input_text.isEmpty()) return;

    export_path = cur->file_name;
    ui->statusbar->showMessage("Saving to file...");

    auto reporter = [this](int progress) {
        QMetaObject::invokeMethod(this, [this, progress] {
            const auto *cur = current_tab();
            if (cur && cur->input_text.length() > 0) {
                ui->progress_bar->setValue(static_cast<int>(progress * 100 / cur->input_text.length()));
            }
        });
    };

    const QFuture<QString> future = QtConcurrent::run(
        [text = cur->input_text.toStdU16String(), reporter, overrides = cur->overrides]() {
            return to_qstring(convert_plain(text, reporter, {.entries = overrides}));
        });
    plain_watcher.setFuture(future);
}

void MainWindow::update_display() {
    const auto result = watcher.result();
    const auto &doc = result.document;

    if (converting_tab_index >= 0 && converting_tab_index < static_cast<int>(tabs.size())) {
        auto *cur = tabs[converting_tab_index].get();
        cur->current_doc = doc;

        if (converting_tab_index == active_tab_index) {
            update_pagination_controls();
            ui->progress_bar->setValue(100);
            QString message = QStringLiteral("Conversion completed%1.").arg(chinese_char_count_suffix(cur));
            size_t newly_stale = 0;
            for (const auto &stale: result.stale_fixes) {
                if (cur->reported_stale_offsets.contains(stale.offset)) continue;
                if (std::ranges::any_of(cur->overrides, [&](const TokenOverride &fix) {
                    return fix.offset == stale.offset && fix.cn == stale.cn && fix.vn == stale.vn;
                })) {
                    cur->reported_stale_offsets.insert(stale.offset);
                    ++newly_stale;
                }
            }
            if (newly_stale > 0) {
                message += newly_stale == 1
                    ? QStringLiteral(" One saved occurrence fix did not match this page.")
                    : QStringLiteral(" %1 saved occurrence fixes did not match this page.").arg(newly_stale);
            }
            if (std::exchange(cur->skipped_saved_fixes, false))
                message += QStringLiteral(" The source text changed. Saved occurrence fixes were kept for the matching version.");
            ui->statusbar->showMessage(message);

            session->set_document(doc);

            ui->cn_input->set_scroll_value(cur->saved_scroll.cn);
            ui->sv_output->set_scroll_value(cur->saved_scroll.sv);
            ui->vn_output->set_scroll_value(cur->saved_scroll.vn);

            if (!cur->saved_token_cn.isEmpty()) {
                for (const auto &para: doc->paragraphs) {
                    for (const auto &tok: para.tokens) {
                        QString tok_cn = QString::fromUtf16(tok.cn.data(), static_cast<qsizetype>(tok.cn.size()));
                        if (tok_cn == cur->saved_token_cn || tok_cn.contains(cur->saved_token_cn)) {
                            session->set_active_token(tok.id);
                            goto token_found;
                        }
                    }
                }
            token_found:
                cur->saved_token_cn.clear();
            }
        }
    }
    converting_tab_index = -1;
    conversion_in_progress = false;
    if (auto *cur = current_tab(); cur && !cur->input_text.isEmpty() && !cur->current_doc)
        convert_and_display(false, cur->saved_scroll);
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
    pane.bar->resize(std::clamp(available, 0, 380), pane.bar->height());
    pane.bar->move(std::max(margin, available + margin - pane.bar->width()), margin);
    pane.bar->raise();
}

void MainWindow::show_findbar() const {
    const auto &pane = focused_find_pane();
    if (!pane.bar) return;
    if (const auto *focused = QApplication::focusWidget(); focused && pane.bar->isAncestorOf(focused)) {
        pane.bar->focus_input();
        return;
    }
    if (const auto *other = open_find_pane(); other && other != &pane) {
        other->bar->hide();
        other->canvas->clear_search();
    }
    const QString selected = pane.canvas->selected_text().trimmed();
    const QString query = pane.bar->search_text();
    if (!selected.isEmpty() && !selected.contains(u'\n') && selected != query) {
        pane.bar->set_search_text(selected);
    } else if (!pane.bar->isVisible() && !query.isEmpty()) {
        pane.canvas->search(query);
    }
    reposition_findbar(pane);
    pane.bar->show();
    pane.bar->focus_input();
}
