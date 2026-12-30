#pragma once

#include <QMainWindow>
#include <QFutureWatcher>
#include <QTimer>
#include <array>
#include <memory>
#include <optional>
#include <unordered_set>
#include <vector>
#include "app/appearance.h"
#include "app/recent_novels.h"

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace hanvi {
    class AlignedDocument;
    struct Rule;
    struct TokenOverride;
}

using hanvi::AlignedDocument;
using hanvi::Rule;
using hanvi::TokenOverride;
class DocumentSession;
class DictionaryAccess;
class DriveSyncDialog;
class UpdateDialog;
class QCloseEvent;
class QDragEnterEvent;
class QDropEvent;
class QVariantAnimation;
class findbar;
class TokenCanvas;


QT_BEGIN_NAMESPACE

namespace Ui {
    class MainWindow;
}

QT_END_NAMESPACE

struct NovelTab {
    QString title = "Untitled";
    QString file_name;
    QString source_path;
    // Paste Append detaches reading history while this path still needs export protection.
    QString detached_source_path;
    QByteArray text_signature;
    qint64 source_offset = -1;
    bool skipped_saved_fixes = false;
    bool is_saved_file = false;
    QString input_text;
    QList<QStringView> pages;
    int current_page = 0;
    int page_length = 5000;
    int name_set_id = -1;

    // Translations picked for single occurrences in input_text, kept until the text is replaced.
    // Keep fixes whose token boundary changed in case it matches again later.
    std::vector<TokenOverride> overrides;
    QList<ChapterMarker> chapters;
    std::unordered_set<size_t> reported_stale_offsets;

    std::shared_ptr<AlignedDocument> current_doc = nullptr;
    SavedScroll saved_scroll;
    TokenCanvas *reading_pane = nullptr;
    std::optional<size_t> repagination_offset;
    QString saved_token_cn;

    void set_text(const QString &text, bool normalized = false);

    void repaginate();

    [[nodiscard]] int page_at_offset(size_t offset) const;

    [[nodiscard]] size_t current_page_start() const noexcept;

    [[nodiscard]] size_t current_page_chinese_char_count() const noexcept;
};

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(const QString &dictionary_path, DictionaryAccess &dictionary_access, QWidget *parent = nullptr);

    void load_data();

    void start_background_services();

    ~MainWindow() override;

    int create_new_tab(const QString &title, const QString &text = "", const QString &file_path = "");

    void close_tab(int index);

    void switch_to_tab(int index);

protected:
    void closeEvent(QCloseEvent *event) override;

    void changeEvent(QEvent *event) override;

    void dragEnterEvent(QDragEnterEvent *event) override;

    void dropEvent(QDropEvent *event) override;

    bool eventFilter(QObject *obj, QEvent *event) override;
#ifdef Q_OS_WIN
    bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override;
#endif

private slots:
    void update_display();

    void on_request_dict_popup(const QString &chinese_text, uint32_t token_id);

    void on_request_rule_popup(const Rule *rule);

private:
    Ui::MainWindow *ui;
    AppearanceSettings appearance_;
    DocumentSession *session = nullptr;
    DriveSyncDialog *drive_sync_ = nullptr;
    UpdateDialog *updates_ = nullptr;
    QVariantAnimation *contents_slide = nullptr;

    struct PageConversion {
        std::shared_ptr<AlignedDocument> document;
        std::vector<TokenOverride> stale_fixes;
    };

    struct TextExport {
        bool append;
        bool saved;
    };

    QFutureWatcher<PageConversion> watcher;
    QFutureWatcher<TextExport> plain_watcher;
    QFutureWatcher<void> dictionary_watcher;
    QTimer reading_save_timer;
    QString export_path;

    std::vector<std::unique_ptr<NovelTab> > tabs;
    int active_tab_index = -1;
    int converting_tab_index = -1;
    bool conversion_in_progress = false;
    bool dictionary_reloading = false;

    [[nodiscard]] NovelTab *current_tab() noexcept;

    [[nodiscard]] const NovelTab *current_tab() const noexcept;

    void save_current_tab_state();

    void schedule_reading_save();

    void convert_and_display(bool scroll_back, SavedScroll initial_scroll = {});

    void invalidate_aligned_documents();

    void refresh_after_dictionary_reload();

    void go_to_page(int page);

    void go_to_source(size_t offset, bool refresh = false);

    void change_page_length(int length);

    void restore_reading_scroll(NovelTab &tab);

    void update_pagination_controls() const;

    void update_segmentation_controls() const;

    void convert_to_file(const QString &path, bool append);

    void setup_tab_close_button(int index);

    void setup_reader_panes();

    void setup_reader_controls();

    void setup_reader_shortcuts();

    void setup_file_actions();

    void setup_nameset_controls();

    void setup_hamburger_menu(const QString &dictionary_path, DictionaryAccess &dictionary_access);

    void setup_window_chrome();

    bool handle_window_chrome_event(QObject *object, QEvent *event);

    void update_max_restore_button() const;

    void apply_appearance(const AppearanceSettings &settings, bool apply_stylesheet = true);

    void update_chrome_icons() const;

    bool open_file_path(const QString &name, const QString &previous_path = {});

    void open_drive_novel(const QString &fingerprint, const QString &text, const QJsonObject &state);

    void open_dropped_text(const QString &text);

    void paste_from_clipboard(bool append);

    int add_novel_tab(std::unique_ptr<NovelTab> tab, bool reuse_empty_tab);

    void setup_recent_novels_menu();

    void rebuild_recent_novels();

    void open_recent_novel(const QString &path);

    void show_novel_fixes();

    void setup_contents();

    void position_contents();

    void refresh_contents(std::optional<size_t> selected = std::nullopt) const;

    void update_contents_actions() const;

    void edit_chapter_title(size_t offset, const QString &suggestion = {});

    void apply_chapter_edit(size_t offset, const QString &title);

#ifdef Q_OS_WIN
    void triggerDpiRecovery();

    HPOWERNOTIFY m_powerNotify = nullptr;
#else
    Qt::Edges resize_cursor_edges;
    [[nodiscard]] Qt::Edges resize_edges_at(const QPointF &pos) const;
    void update_resize_cursor(Qt::Edges edges);
    bool handle_edge_resize(QEvent *event);
#endif

    struct FindPane {
        TokenCanvas *canvas = nullptr;
        findbar *bar = nullptr;
    };

    std::array<FindPane, 3> find_panes{};

    QString searched_source;
    QString source_query;
    std::vector<size_t> source_matches;
    int source_match_index = -1;

    void show_findbar();

    void sync_search_highlights(const TokenCanvas &source) const;

    void refresh_source_search();

    void step_source_search(int direction);

    void clear_source_search();

    [[nodiscard]] const FindPane &focused_find_pane() const;

    [[nodiscard]] const FindPane *open_find_pane() const;

    static void reposition_findbar(const FindPane &pane);
};
