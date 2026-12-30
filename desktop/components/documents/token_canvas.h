#pragma once

#include <QAbstractScrollArea>
#include <QTextLayout>
#include <vector>
#include <memory>
#include <optional>
#include <utility>
#include "app/appearance.h"
#include "core/aligned_document.h"
#include "document_session.h"

struct CharPosition {
    size_t paragraph = 0;
    int char_index = 0;

    auto operator<=>(const CharPosition &) const = default;
};

struct CharSelection {
    CharPosition start;
    CharPosition end;

    [[nodiscard]] bool is_empty() const noexcept { return start == end; }

    [[nodiscard]] CharSelection normalized() const noexcept {
        return start <= end ? *this : CharSelection{.start = end, .end = start};
    }
};

struct SearchMatch {
    size_t paragraph = 0;
    int start_char = 0;
    int length = 0;

    auto operator<=>(const SearchMatch &) const = default;
};

class QWheelEvent;

class TokenCanvas : public QAbstractScrollArea {
    Q_OBJECT

public:
    explicit TokenCanvas(QWidget *parent = nullptr);

    ~TokenCanvas() override = default;

    void set_session(DocumentSession *session);

    [[nodiscard]] DocumentSession *session() const noexcept { return session_; }

    void set_role(LanguageRole role);

    [[nodiscard]] LanguageRole role() const noexcept { return role_; }

    void set_line_height_percent(int percent);

    void set_paragraph_spacing_px(int pixels);

    void set_font(const QFont &font);

    void set_theme(const ThemeColors &theme);

    void zoom(int steps);

    void reset_zoom();

    [[nodiscard]] int font_pixel_size() const noexcept;

    [[nodiscard]] int scroll_value() const;

    void set_scroll_value(int val) const;

    [[nodiscard]] std::optional<size_t> top_paragraph_offset() const;

    [[nodiscard]] std::optional<std::pair<size_t, QString> > passage_anchor() const;

    void scroll_to_paragraph(size_t index) const;

    void scroll_to_token(uint32_t token_id) const;

    void scroll_to_char(size_t p_idx, int char_pos) const;

    [[nodiscard]] QString full_text() const;

    void copy_all_to_clipboard() const;

    [[nodiscard]] QString selected_text() const;

    void copy_selection_to_clipboard() const;

    [[nodiscard]] bool has_selection() const noexcept { return !normalized_selection().is_empty(); }

    [[nodiscard]] CharSelection normalized_selection() const noexcept {
        return CharSelection{.start = sel_start_, .end = sel_end_}.normalized();
    }

    void clear_selection() {
        sel_start_ = {};
        sel_end_ = {};
        if (viewport()) viewport()->update();
    }

    int search(const QString &query);

    bool find_next();

    bool find_previous();

    void clear_search();

    void show_source_match(size_t offset, size_t length);

    // Project another pane's results onto this pane without starting a second search.
    void show_aligned_matches(const TokenCanvas &source);

    [[nodiscard]] int current_search_match_index() const noexcept { return current_search_idx_; }
    [[nodiscard]] int search_match_count() const noexcept { return static_cast<int>(search_matches_.size()); }
    [[nodiscard]] const QString &current_search_query() const noexcept { return search_query_; }

signals:
    void search_results_changed(int current_match, int total_matches);

protected:
    void paintEvent(QPaintEvent *event) override;

    void resizeEvent(QResizeEvent *event) override;

    void mouseMoveEvent(QMouseEvent *event) override;

    void mousePressEvent(QMouseEvent *event) override;

    void mouseReleaseEvent(QMouseEvent *event) override;

    void mouseDoubleClickEvent(QMouseEvent *event) override;

    void leaveEvent(QEvent *event) override;

    void contextMenuEvent(QContextMenuEvent *event) override;

    void keyPressEvent(QKeyEvent *event) override;

    void wheelEvent(QWheelEvent *event) override;

    void focusInEvent(QFocusEvent *event) override;

    void focusOutEvent(QFocusEvent *event) override;

private:
    struct TokenSpan {
        uint32_t token_id = 0;
        int start_char = 0;
        int length = 0;
        size_t token_index = 0;
        bool overridden = false; // translated by a pick for this occurrence
    };

    struct ParagraphLayout {
        QString text;
        std::vector<TokenSpan> spans;
        std::unique_ptr<QTextLayout> text_layout;
        qreal y = 0.0;
        qreal height = 0.0;
        bool layout_valid = false;
    };

    DocumentSession *session_ = nullptr;
    LanguageRole role_ = LanguageRole::Chinese;
    int line_height_percent_ = 100;
    int paragraph_spacing_px_ = 0;
    QFont font_;
    ThemeColors theme_;
    int default_pixel_size_ = 0;
    qreal margin_ = 8.0;
    int last_layout_width_ = 0;

    std::vector<ParagraphLayout> layouts_;
    qreal total_height_ = 0.0;

    CharPosition sel_start_;
    CharPosition sel_end_;
    bool is_selecting_ = false;
    QPoint mouse_down_pos_;
    bool has_dragged_ = false;

    void rebuild_paragraph_data();

    void layout_all();

    void position_paragraphs();

    void update_scroll_range() const;

    [[nodiscard]] size_t find_paragraph_at_y(qreal doc_y) const;

    [[nodiscard]] std::optional<std::pair<size_t, int> > char_at_pos(const QPoint &viewport_pos, bool clamp) const;

    [[nodiscard]] const TokenSpan *token_at_char(size_t p_idx, int char_pos) const;

    QString search_query_;
    std::vector<SearchMatch> search_matches_;
    int current_search_idx_ = -1;

    void scroll_to_match(int idx) const;

private slots:
    void on_document_changed(const std::shared_ptr<const AlignedDocument> &doc);

    void on_active_token_changed(uint32_t token_id) const;

    void on_hovered_token_changed(uint32_t token_id) const;
};
