#include "token_canvas.h"
#include "qt_utils.h"
#include <QPainter>
#include <QMouseEvent>
#include <QScrollBar>
#include <QGuiApplication>
#include <QClipboard>
#include <algorithm>
#include <cmath>

TokenCanvas::TokenCanvas(QWidget *parent)
    : QAbstractScrollArea(parent) {
    viewport()->setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setFrameShape(QFrame::StyledPanel);
    setFrameShadow(QFrame::Plain);
    font_ = font();
    font_.setPixelSize(16);
}

void TokenCanvas::set_session(DocumentSession *session) {
    if (session_ == session) return;

    if (session_) {
        disconnect(session_, nullptr, this, nullptr);
    }

    session_ = session;

    if (session_) {
        connect(session_, &DocumentSession::document_changed, this, &TokenCanvas::on_document_changed);
        connect(session_, &DocumentSession::active_token_changed, this, &TokenCanvas::on_active_token_changed);
        connect(session_, &DocumentSession::hovered_token_changed, this, &TokenCanvas::on_hovered_token_changed);
        connect(session_, &DocumentSession::scroll_to_token_requested, this, &TokenCanvas::scroll_to_token);
        connect(session_, &DocumentSession::selection_changed, this, [this](const DocumentSelection &sel) {
            if (sel.is_empty() && has_selection()) {
                clear_selection();
            }
        });

        if (session_->has_document()) {
            on_document_changed(session_->document());
        }
    } else {
        layouts_.clear();
        total_height_ = 0.0;
        update_scroll_range();
        viewport()->update();
    }
}

void TokenCanvas::set_role(const LanguageRole role) {
    if (role_ == role) return;
    role_ = role;
    rebuild_paragraph_data();
}

void TokenCanvas::set_line_height_percent(const int percent) {
    if (line_height_percent_ == percent) return;
    line_height_percent_ = percent;
    layout_all();
}

void TokenCanvas::set_paragraph_spacing_px(const int pixels) {
    if (paragraph_spacing_px_ == pixels) return;

    const int scroll = scroll_value();
    const auto *top = scroll > 0 && !layouts_.empty() ? &layouts_[find_paragraph_at_y(scroll + 0.5)] : nullptr;
    const qreal offset = top ? std::max(0.0, scroll - top->y) : 0.0;
    paragraph_spacing_px_ = pixels;
    position_paragraphs();
    if (top) set_scroll_value(qRound(top->y + offset));
}

void TokenCanvas::set_font(const QFont &font) {
    default_pixel_size_ = font.pixelSize() > 0 ? font.pixelSize() : 16;
    if (font_ == font) return;
    font_ = font;
    layout_all();
}

void TokenCanvas::set_theme(const ThemeColors &theme) {
    theme_ = theme;
    if (viewport()) viewport()->update();
}

void TokenCanvas::zoom(const int steps) {
    int current_size = font_.pixelSize();
    if (current_size <= 0) {
        current_size = font_.pointSize();
    }
    if (current_size <= 0) {
        current_size = 16;
    }

    const int new_size = std::clamp(current_size + steps, 10, 48);
    if (new_size != current_size) {
        font_.setPixelSize(new_size);

        const qreal old_total_h = total_height_;
        const int old_scroll = verticalScrollBar()->value();

        layout_all();

        if (session_ && session_->active_token_id() != 0) {
            scroll_to_token(session_->active_token_id());
        } else if (old_total_h > 0.0 && total_height_ > 0.0) {
            const qreal ratio = static_cast<qreal>(old_scroll) / old_total_h;
            verticalScrollBar()->setValue(static_cast<int>(std::round(ratio * total_height_)));
        }
    }
}

void TokenCanvas::reset_zoom() {
    if (default_pixel_size_ > 0 && font_.pixelSize() != default_pixel_size_) {
        font_.setPixelSize(default_pixel_size_);
        layout_all();
    }
}

int TokenCanvas::font_pixel_size() const noexcept {
    return font_.pixelSize();
}

int TokenCanvas::scroll_value() const {
    return verticalScrollBar()->value();
}

void TokenCanvas::set_scroll_value(const int val) const {
    verticalScrollBar()->setValue(val);
}

std::optional<size_t> TokenCanvas::top_paragraph_offset() const {
    if (!session_ || !session_->has_document()) return std::nullopt;

    const auto &paragraphs = session_->document()->paragraphs;
    for (size_t p = find_paragraph_at_y(scroll_value() + 0.5); p < layouts_.size(); ++p) {
        if (!layouts_[p].text.isEmpty()) return paragraphs[p].tokens.front().offset;
    }
    return std::nullopt;
}

std::optional<std::pair<size_t, QString> > TokenCanvas::passage_anchor() const {
    if (!session_ || !session_->has_document()) return std::nullopt;
    const auto &paragraphs = session_->document()->paragraphs;
    if (has_selection()) {
        const auto [start, end] = normalized_selection();
        for (size_t index = start.paragraph; index <= end.paragraph && index < layouts_.size(); ++index) {
            const auto &text = layouts_[index].text;
            const auto from = index == start.paragraph ? start.char_index : 0;
            const auto to = index == end.paragraph ? end.char_index : text.size();
            const auto title = QStringView(text).mid(from, to - from).trimmed().left(120);
            if (!title.isEmpty() && !paragraphs[index].empty())
                return std::pair{paragraphs[index].tokens.front().offset, title.toString()};
        }
    }
    const auto position = session_->document()->find_token_position(session_->active_token_id());
    const auto first = position ? position->paragraph : find_paragraph_at_y(scroll_value() + 0.5);
    for (size_t index = first; index < layouts_.size(); ++index) {
        const auto title = QStringView(layouts_[index].text).trimmed().left(120);
        if (!title.isEmpty() && !paragraphs[index].empty())
            return std::pair{paragraphs[index].tokens.front().offset, title.toString()};
    }
    return std::nullopt;
}

void TokenCanvas::scroll_to_paragraph(const size_t index) const {
    if (index < layouts_.size())
        set_scroll_value(index == 0 ? 0 : static_cast<int>(std::ceil(layouts_[index].y)));
}

QString TokenCanvas::full_text() const {
    QString result;
    for (size_t p = 0; p < layouts_.size(); ++p) {
        result += layouts_[p].text;
        if (p + 1 < layouts_.size()) {
            result += u'\n';
        }
    }
    return result;
}

void TokenCanvas::copy_all_to_clipboard() const {
    const QString text = full_text();
    if (!text.isEmpty()) {
        QGuiApplication::clipboard()->setText(text);
    }
}

QString TokenCanvas::selected_text() const {
    if (!has_selection()) return {};
    const auto [start, end] = normalized_selection();
    QString result;

    for (size_t p = start.paragraph; p <= end.paragraph && p < layouts_.size(); ++p) {
        const auto &pl = layouts_[p];
        const int start_c = (p == start.paragraph) ? start.char_index : 0;
        const int end_c = (p == end.paragraph) ? end.char_index : static_cast<int>(pl.text.length());

        if (start_c < end_c && start_c < pl.text.length()) {
            result += pl.text.mid(start_c, end_c - start_c);
        }
        if (p < end.paragraph) {
            result += u'\n';
        }
    }
    return result;
}

void TokenCanvas::copy_selection_to_clipboard() const {
    const QString text = selected_text();
    if (!text.isEmpty()) {
        QGuiApplication::clipboard()->setText(text);
    }
}

void TokenCanvas::on_document_changed(const std::shared_ptr<const AlignedDocument> & /*doc*/) {
    clear_selection();
    rebuild_paragraph_data();
    search_matches_.clear();
    current_search_idx_ = -1;
    if (!search_query_.isEmpty()) {
        const QString q = search_query_;
        search_query_.clear();
        search(q);
    }
}

void TokenCanvas::on_active_token_changed(uint32_t /*token_id*/) const {
    viewport()->update();
}

void TokenCanvas::on_hovered_token_changed(uint32_t /*token_id*/) const {
    viewport()->update();
}

void TokenCanvas::rebuild_paragraph_data() {
    layouts_.clear();
    total_height_ = 0.0;

    if (!session_ || !session_->has_document()) {
        update_scroll_range();
        viewport()->update();
        return;
    }

    const auto &doc = session_->document();
    layouts_.reserve(doc->paragraphs.size());

    for (const auto &[tokens]: doc->paragraphs) {
        ParagraphLayout pl;

        if (role_ == LanguageRole::Chinese) {
            for (size_t t = 0; t < tokens.size(); ++t) {
                const auto &tok = tokens[t];
                const QString tok_str = QString::fromUtf16(tok.cn.data(), static_cast<qsizetype>(tok.cn.size()));

                TokenSpan span;
                span.token_id = tok.id;
                span.start_char = static_cast<int>(pl.text.length());
                span.length = static_cast<int>(tok_str.length());
                span.token_index = t;
                span.overridden = tok.overridden;

                pl.text += tok_str;
                if (tok.has_trailing_space) {
                    pl.text += u' ';
                }

                pl.spans.push_back(span);
            }
        } else {
            bool in_quote = false;
            bool in_single_quote = false;
            for (size_t t = 0; t < tokens.size(); ++t) {
                const auto &tok = tokens[t];
                const QString tok_str = QString::fromUtf16(tok.text(role_).data(),
                                                           static_cast<qsizetype>(tok.text(role_).size()));

                if (tok_str.isEmpty()) {
                    TokenSpan span;
                    span.token_id = tok.id;
                    span.start_char = static_cast<int>(pl.text.length());
                    span.length = 0;
                    span.token_index = t;
                    pl.spans.push_back(span);
                    continue;
                }

                if (Typography::should_insert_space_before(q_to_u16(pl.text), q_to_u16(tok_str), in_quote,
                                                           in_single_quote)) {
                    pl.text += u' ';
                }

                TokenSpan span;
                span.token_id = tok.id;
                span.start_char = static_cast<int>(pl.text.length());
                span.length = static_cast<int>(tok_str.length());
                span.token_index = t;
                span.overridden = tok.overridden;

                pl.text += tok_str;

                if (tok.has_trailing_space && !pl.text.endsWith(u' ')) {
                    pl.text += u' ';
                }

                pl.spans.push_back(span);
            }
        }

        layouts_.push_back(std::move(pl));
    }

    layout_all();
}

void TokenCanvas::layout_all() {
    const int avail_width = viewport()->width() - static_cast<int>(margin_ * 2.0);
    if (avail_width <= 0) return;

    last_layout_width_ = avail_width;
    const qreal line_scale = line_height_percent_ / 100.0;
    const QFontMetricsF fm(font_);
    const qreal empty_line_h = fm.lineSpacing() * line_scale;

    for (auto &pl: layouts_) {
        if (pl.text.isEmpty()) {
            pl.height = empty_line_h;
            pl.layout_valid = true;
            continue;
        }

        pl.text_layout = std::make_unique<QTextLayout>(pl.text, font_);
        pl.text_layout->beginLayout();

        qreal line_y = 0.0;
        while (true) {
            QTextLine line = pl.text_layout->createLine();
            if (!line.isValid()) break;

            line.setLineWidth(avail_width);
            const qreal line_h = line.height() * line_scale;
            line.setPosition(QPointF(0.0, line_y));
            line_y += line_h;
        }

        pl.text_layout->endLayout();

        pl.height = line_y;
        pl.layout_valid = true;
    }

    position_paragraphs();
}

void TokenCanvas::position_paragraphs() {
    qreal current_y = margin_;
    bool previous_has_text = false;
    for (auto &pl: layouts_) {
        const bool has_text = !pl.text.isEmpty();
        if (previous_has_text && has_text) current_y += paragraph_spacing_px_;
        pl.y = current_y;
        current_y += pl.height;
        previous_has_text = has_text;
    }

    total_height_ = current_y + margin_;
    update_scroll_range();
    viewport()->update();
}

void TokenCanvas::update_scroll_range() const {
    const int max_scroll = std::max(0, static_cast<int>(total_height_) - viewport()->height());
    verticalScrollBar()->setRange(0, max_scroll);
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setSingleStep(30);
}

void TokenCanvas::resizeEvent(QResizeEvent *event) {
    QAbstractScrollArea::resizeEvent(event);
    const int current_avail_width = viewport()->width() - static_cast<int>(margin_ * 2.0);
    if (current_avail_width != last_layout_width_) {
        // Keep the top line's text in view when the reader rewraps.
        const auto top = scroll_value() > 0 ? char_at_pos(QPoint{0, 1}, true) : std::nullopt;
        layout_all();
        if (top) {
            const auto &[paragraph, character] = *top;
            const auto &layout = layouts_[paragraph];
            const auto line = layout.text_layout ? layout.text_layout->lineForTextPosition(character) : QTextLine{};
            set_scroll_value(static_cast<int>(std::ceil(layout.y + (line.isValid() ? line.y() : 0.0))));
        }
    } else {
        update_scroll_range();
    }
}

size_t TokenCanvas::find_paragraph_at_y(const qreal doc_y) const {
    if (layouts_.empty()) return 0;

    const auto it = std::lower_bound(layouts_.begin(), layouts_.end(), doc_y,
                                     [](const ParagraphLayout &pl, const qreal y) {
                                         return (pl.y + pl.height) < y;
                                     });

    if (it == layouts_.end()) return layouts_.size() - 1;
    return std::distance(layouts_.begin(), it);
}

std::optional<std::pair<size_t, int> > TokenCanvas::char_at_pos(const QPoint &viewport_pos, const bool clamp) const {
    if (layouts_.empty()) return std::nullopt;

    const qreal doc_y = viewport_pos.y() + verticalScrollBar()->value();
    const qreal doc_x = viewport_pos.x() - margin_;

    size_t p_idx = find_paragraph_at_y(doc_y);
    if (p_idx >= layouts_.size()) {
        if (!clamp) return std::nullopt;
        p_idx = layouts_.size() - 1;
    }

    const auto &pl = layouts_[p_idx];
    if (!pl.layout_valid || !pl.text_layout || pl.text.isEmpty()) {
        if (clamp) return std::make_pair(p_idx, 0);
        return std::nullopt;
    }

    qreal local_y = doc_y - pl.y;
    if (clamp) {
        local_y = std::clamp(local_y, 0.0, pl.height);
    } else if (local_y < 0.0 || local_y > pl.height) {
        return std::nullopt;
    }

    const qreal line_scale = line_height_percent_ / 100.0;
    QTextLine matched_line;
    for (int l = 0; l < pl.text_layout->lineCount(); ++l) {
        QTextLine line = pl.text_layout->lineAt(l);
        if (local_y >= line.y() && local_y <= (line.y() + line.height() * line_scale)) {
            matched_line = line;
            break;
        }
    }

    if (!matched_line.isValid() && pl.text_layout->lineCount() > 0) {
        if (local_y < 0.0) {
            matched_line = pl.text_layout->lineAt(0);
        } else {
            matched_line = pl.text_layout->lineAt(pl.text_layout->lineCount() - 1);
        }
    }
    if (!matched_line.isValid()) return std::nullopt;

    const qreal clamped_x = std::clamp(doc_x, 0.0, matched_line.width());
    const int cursor_pos = matched_line.xToCursor(clamped_x);
    return std::make_pair(p_idx, cursor_pos);
}

const TokenCanvas::TokenSpan *TokenCanvas::token_at_char(const size_t p_idx, const int char_pos) const {
    if (p_idx >= layouts_.size()) return nullptr;
    const auto &pl = layouts_[p_idx];
    for (const auto &span: pl.spans) {
        if (span.length == 0) continue;
        if (char_pos >= span.start_char && char_pos < (span.start_char + span.length)) {
            return &span;
        }
    }
    return nullptr;
}

void TokenCanvas::paintEvent(QPaintEvent *event) {
    QPainter painter(viewport());
    painter.fillRect(event->rect(), theme_.pane_bg);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    const int scroll_y = verticalScrollBar()->value();
    const qreal view_top = scroll_y;
    const qreal view_bottom = scroll_y + viewport()->height();

    const uint32_t active_id = session_ ? session_->active_token_id() : 0;
    const uint32_t hovered_id = session_ ? session_->hovered_token_id() : 0;

    const bool has_sel = has_selection();
    const auto [start, end] = normalized_selection();

    painter.setFont(font_);

    for (size_t p = 0; p < layouts_.size(); ++p) {
        const auto &[text, spans, text_layout, y, height, layout_valid] = layouts_[p];
        if (y + height < view_top || y > view_bottom) continue;
        if (!layout_valid || !text_layout) continue;

        const qreal draw_y = y - scroll_y;

        QList<QTextLayout::FormatRange> format_ranges;

        // 1. Search match highlights
        if (!search_matches_.empty()) {
            const auto first = std::ranges::lower_bound(search_matches_, p, {}, &SearchMatch::paragraph);
            for (auto it = first; it != search_matches_.end() && it->paragraph == p; ++it) {
                const auto &m = *it;
                if (m.length > 0) {
                    QTextLayout::FormatRange fr;
                    fr.start = m.start_char;
                    fr.length = m.length;
                    if (it - search_matches_.begin() == current_search_idx_) {
                        fr.format.setBackground(theme_.search_active_bg);
                        fr.format.setForeground(theme_.search_active_text);
                        fr.format.setFontWeight(QFont::Bold);
                    } else {
                        fr.format.setBackground(theme_.search_bg);
                        fr.format.setForeground(theme_.search_text);
                    }
                    format_ranges.append(fr);
                }
            }
        }

        // 2. Character selection range (blue highlight)
        if (has_sel && p >= start.paragraph && p <= end.paragraph) {
            const int start_c = (p == start.paragraph) ? start.char_index : 0;
            const int end_c = (p == end.paragraph)
                                  ? end.char_index
                                  : static_cast<int>(text.length());

            if (start_c < end_c) {
                QTextLayout::FormatRange fr;
                fr.start = start_c;
                fr.length = end_c - start_c;
                fr.format.setBackground(theme_.selection_bg);
                fr.format.setForeground(theme_.selection_text);
                format_ranges.append(fr);
            }
        }

        // Words translated by a pick for that occurrence: a dotted underline, in the Chinese pane too,
        // where a word still shows when its pick leaves it empty.
        if (role_ != LanguageRole::SinoVietnamese) {
            for (const auto &span: spans) {
                if (span.length > 0 && span.overridden) {
                    QTextLayout::FormatRange fr;
                    fr.start = span.start_char;
                    fr.length = span.length;
                    fr.format.setFontUnderline(true);
                    fr.format.setUnderlineStyle(QTextCharFormat::DotLine);
                    fr.format.setUnderlineColor(theme_.override_underline);
                    format_ranges.append(fr);
                }
            }
        }

        // 2. Active / Hovered token highlight (bold red)
        if (active_id != 0 || hovered_id != 0) {
            for (const auto &span: spans) {
                if (span.length > 0 && (span.token_id == active_id || span.token_id == hovered_id)) {
                    QTextLayout::FormatRange fr;
                    fr.start = span.start_char;
                    fr.length = span.length;
                    fr.format.setForeground(theme_.token_highlight);
                    fr.format.setFontWeight(QFont::Bold);
                    format_ranges.append(fr);
                }
            }
        }

        painter.setPen(theme_.text);
        text_layout->draw(&painter, QPointF(margin_, draw_y), format_ranges);
    }
}

void TokenCanvas::mousePressEvent(QMouseEvent *event) {
    setFocus();

    if (event->button() == Qt::LeftButton) {
        mouse_down_pos_ = event->pos();
        has_dragged_ = false;

        if (const auto hit = char_at_pos(event->pos(), false)) {
            is_selecting_ = true;
            sel_start_ = CharPosition{.paragraph = hit->first, .char_index = hit->second};
            sel_end_ = sel_start_;
        } else {
            clear_selection();
            if (session_) session_->clear_active_token();
        }
        viewport()->update();
    }
}

void TokenCanvas::mouseMoveEvent(QMouseEvent *event) {
    if (is_selecting_) {
        if (!has_dragged_ && (event->pos() - mouse_down_pos_).manhattanLength() > 3) {
            has_dragged_ = true;
        }

        if (has_dragged_) {
            // Autoscroll when dragging outside viewport vertically
            if (event->pos().y() < 0) {
                verticalScrollBar()->setValue(verticalScrollBar()->value() - 25);
            } else if (event->pos().y() > viewport()->height()) {
                verticalScrollBar()->setValue(verticalScrollBar()->value() + 25);
            }

            if (const auto hit = char_at_pos(event->pos(), true)) {
                sel_end_ = CharPosition{.paragraph = hit->first, .char_index = hit->second};
                viewport()->update();
            }
            return;
        }
    }

    if (const auto hit = char_at_pos(event->pos(), false)) {
        if (const auto *span = token_at_char(hit->first, hit->second); span && session_) {
            session_->set_hovered_token(span->token_id);
            setCursor(Qt::PointingHandCursor);
            return;
        }
    }

    if (session_ && session_->hovered_token_id() != 0) {
        session_->clear_hover();
    }
    setCursor(Qt::IBeamCursor);
}

void TokenCanvas::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton) {
        if (is_selecting_) {
            is_selecting_ = false;

            if (!has_dragged_) {
                // Clicked on a token
                clear_selection();
                if (const auto hit = char_at_pos(event->pos(), false)) {
                    if (const auto *span = token_at_char(hit->first, hit->second); span && session_) {
                        session_->trigger_click(span->token_id);
                    }
                } else {
                    if (session_) session_->clear_active_token();
                }
            }
            viewport()->update();
        }
    }
}

void TokenCanvas::mouseDoubleClickEvent(QMouseEvent *event) {
    setFocus();
    if (event->button() == Qt::LeftButton) {
        if (const auto hit = char_at_pos(event->pos(), false)) {
            if (const auto *span = token_at_char(hit->first, hit->second); span && span->length > 0) {
                sel_start_ = CharPosition{.paragraph = hit->first, .char_index = span->start_char};
                sel_end_ = CharPosition{.paragraph = hit->first, .char_index = span->start_char + span->length};
                if (session_) {
                    session_->trigger_click(span->token_id);
                }
                viewport()->update();
            }
        }
    }
}

void TokenCanvas::leaveEvent(QEvent * /*event*/) {
    if (session_ && session_->hovered_token_id() != 0) {
        session_->clear_hover();
    }
}

void TokenCanvas::contextMenuEvent(QContextMenuEvent *event) {
    setFocus();
    if (!session_ || !session_->has_document()) return;
    const auto &doc = session_->document();

    // 1. If text is selected on this canvas
    if (has_selection()) {
        const auto norm = normalized_selection();
        QString selected_text;

        for (size_t p = norm.start.paragraph; p <= norm.end.paragraph && p < layouts_.size(); ++p) {
            const auto &pl = layouts_[p];
            const int start_c = (p == norm.start.paragraph) ? norm.start.char_index : 0;
            const int end_c = (p == norm.end.paragraph) ? norm.end.char_index : static_cast<int>(pl.text.length());
            if (start_c < end_c && start_c < pl.text.length()) {
                selected_text += pl.text.mid(start_c, end_c - start_c);
            }
        }

        // Check if any rule tokens are selected
        for (size_t p = norm.start.paragraph; p <= norm.end.paragraph && p < layouts_.size(); ++p) {
            const auto &pl = layouts_[p];
            const int start_c = (p == norm.start.paragraph) ? norm.start.char_index : 0;
            const int end_c = (p == norm.end.paragraph) ? norm.end.char_index : static_cast<int>(pl.text.length());

            for (const auto &span: pl.spans) {
                if (span.length > 0 && span.start_char < end_c && (span.start_char + span.length) > start_c) {
                    const auto *tok = doc->find_token(span.token_id);
                    if (tok && tok->is_rule()) {
                        session_->set_active_token(span.token_id);
                        session_->request_rule_popup(tok->rule);
                        return;
                    }
                }
            }
        }

        if (role_ == LanguageRole::Chinese) {
            session_->request_dict_popup(selected_text);
            return;
        }

        if (role_ == LanguageRole::SinoVietnamese) {
            QString chinese_text;
            for (size_t p = norm.start.paragraph; p <= norm.end.paragraph && p < layouts_.size(); ++p) {
                const auto &pl = layouts_[p];
                const int start_c = (p == norm.start.paragraph) ? norm.start.char_index : 0;
                const int end_c = (p == norm.end.paragraph) ? norm.end.char_index : static_cast<int>(pl.text.length());

                for (const auto &span: pl.spans) {
                    if (span.length > 0 && span.start_char < end_c && (span.start_char + span.length) > start_c) {
                        const auto *tok = doc->find_token(span.token_id);
                        if (!tok) continue;

                        const int inter_start = std::max(start_c, span.start_char) - span.start_char;
                        const int inter_end = std::min(end_c, span.start_char + span.length) - span.start_char;
                        const QString span_text = pl.text.mid(span.start_char, span.length);
                        const QStringList words = span_text.split(u' ', Qt::SkipEmptyParts);

                        if (words.size() == static_cast<int>(tok->cn.length())) {
                            int cur = 0;
                            for (int w = 0; w < words.size(); ++w) {
                                const int w_len = words[w].length();
                                const int w_start = cur;
                                const int w_end = cur + w_len;
                                if (w_end > inter_start && w_start < inter_end) {
                                    chinese_text += QChar(tok->cn[w]);
                                }
                                cur = w_end + 1;
                            }
                        } else {
                            chinese_text += QString::fromUtf16(tok->cn.data(), static_cast<qsizetype>(tok->cn.size()));
                        }
                    }
                }
            }

            if (!chinese_text.isEmpty()) {
                session_->request_dict_popup(chinese_text);
                return;
            }
        }

        // Vietnamese: map selected tokens to their full Chinese text
        QString chinese_text;
        for (size_t p = norm.start.paragraph; p <= norm.end.paragraph && p < layouts_.size(); ++p) {
            const auto &pl = layouts_[p];
            const int start_c = (p == norm.start.paragraph) ? norm.start.char_index : 0;
            const int end_c = (p == norm.end.paragraph) ? norm.end.char_index : static_cast<int>(pl.text.length());

            for (const auto &span: pl.spans) {
                if (span.length > 0 && span.start_char < end_c && (span.start_char + span.length) > start_c) {
                    if (const auto *tok = doc->find_token(span.token_id)) {
                        chinese_text += QString::fromUtf16(tok->cn.data(), static_cast<qsizetype>(tok->cn.size()));
                    }
                }
            }
        }

        if (!chinese_text.isEmpty()) {
            session_->request_dict_popup(chinese_text);
            return;
        }
    }

    // 2. No selection: right click under cursor
    if (const auto hit = char_at_pos(event->pos(), false)) {
        if (const auto *span = token_at_char(hit->first, hit->second)) {
            if (const auto *tok = doc->find_token(span->token_id)) {
                session_->set_active_token(span->token_id);
                if (tok->is_rule()) {
                    session_->request_rule_popup(tok->rule);
                    return;
                }
                session_->request_dict_popup(QString::fromUtf16(tok->cn.data(), static_cast<qsizetype>(tok->cn.size())),
                                             tok->id);
                return;
            }
        }
    }
}

void TokenCanvas::wheelEvent(QWheelEvent *event) {
    if (event->modifiers().testFlag(Qt::ControlModifier)) {
        const int delta = event->angleDelta().y();
        if (delta != 0) {
            const int steps = delta > 0 ? 1 : -1;
            zoom(steps);
            event->accept();
            return;
        }
    }
    QAbstractScrollArea::wheelEvent(event);
}

void TokenCanvas::keyPressEvent(QKeyEvent *event) {
    if (event->matches(QKeySequence::Copy)) {
        copy_selection_to_clipboard();
        return;
    }

    if (event->modifiers().testFlag(Qt::ControlModifier)) {
        if (event->key() == Qt::Key_Plus || event->key() == Qt::Key_Equal) {
            zoom(1);
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Minus) {
            zoom(-1);
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_0) {
            reset_zoom();
            event->accept();
            return;
        }
    }

    if (session_ && session_->active_token_id() != 0) {
        if (event->key() == Qt::Key_Escape) {
            session_->clear_active_token();
            session_->clear_selection();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter ||
            event->key() == Qt::Key_Space || event->key() == Qt::Key_E) {
            session_->trigger_context_menu(session_->active_token_id());
            event->accept();
            return;
        }
    }

    QAbstractScrollArea::keyPressEvent(event);
}

void TokenCanvas::focusInEvent(QFocusEvent *event) {
    QAbstractScrollArea::focusInEvent(event);
    update();
}

void TokenCanvas::focusOutEvent(QFocusEvent *event) {
    QAbstractScrollArea::focusOutEvent(event);
    update();
}

void TokenCanvas::scroll_to_char(const size_t p_idx, const int char_pos) const {
    if (p_idx >= layouts_.size()) return;
    const auto &pl = layouts_[p_idx];
    if (!pl.layout_valid || !pl.text_layout) return;

    const qreal line_scale = line_height_percent_ / 100.0;
    for (int l = 0; l < pl.text_layout->lineCount(); ++l) {
        QTextLine line = pl.text_layout->lineAt(l);
        if (char_pos >= line.textStart() && char_pos < (line.textStart() + line.textLength())) {
            const qreal target_y = pl.y + line.y() * line_scale;
            const int view_h = viewport()->height();
            const int current_scroll = verticalScrollBar()->value();

            if (target_y < current_scroll || target_y > (current_scroll + view_h - 40)) {
                verticalScrollBar()->setValue(static_cast<int>(std::max(0.0, target_y - view_h / 3.0)));
            }
            viewport()->update();
            return;
        }
    }

    if (pl.text_layout->lineCount() > 0) {
        const QTextLine line = pl.text_layout->lineAt(pl.text_layout->lineCount() - 1);
        const qreal target_y = pl.y + line.y() * line_scale;
        const int view_h = viewport()->height();
        const int current_scroll = verticalScrollBar()->value();

        if (target_y < current_scroll || target_y > (current_scroll + view_h - 40)) {
            verticalScrollBar()->setValue(static_cast<int>(std::max(0.0, target_y - view_h / 3.0)));
        }
        viewport()->update();
    }
}

void TokenCanvas::scroll_to_token(const uint32_t token_id) const {
    if (!session_ || !session_->has_document()) return;

    for (size_t p = 0; p < layouts_.size(); ++p) {
        for (const auto &span: layouts_[p].spans) {
            if (span.token_id == token_id) {
                this->scroll_to_char(p, span.start_char);
                return;
            }
        }
    }
}

void TokenCanvas::scroll_to_match(const int idx) const {
    if (idx < 0 || idx >= static_cast<int>(search_matches_.size())) return;
    const auto &m = search_matches_[idx];
    if (m.length > 0) scroll_to_char(m.paragraph, m.start_char);
}

void TokenCanvas::show_aligned_matches(const TokenCanvas &source) {
    search_matches_.clear();
    search_matches_.reserve(source.search_matches_.size());
    for (const auto &match: source.search_matches_) {
        // Each layout keeps one span per token, even for a translation omitted by a pick.
        // Use positions rather than IDs since the two ends of a rule share an ID.
        auto &mapped = search_matches_.emplace_back(SearchMatch{.paragraph = match.paragraph});
        if (match.paragraph >= layouts_.size()) continue;
        const auto &from = source.layouts_[match.paragraph].spans;
        const auto &to = layouts_[match.paragraph].spans;
        if (from.size() != to.size()) continue;
        const auto first = std::ranges::upper_bound(from, match.start_char, {}, [](const TokenSpan &span) {
            return span.start_char + span.length;
        });
        const int end = match.start_char + match.length;
        for (auto it = first; it != from.end() && it->start_char < end; ++it) {
            const auto &span = to[it->token_index];
            if (it->length == 0 || span.length == 0) continue;
            if (mapped.length == 0) mapped.start_char = span.start_char;
            mapped.length = span.start_char + span.length - mapped.start_char;
        }
    }
    current_search_idx_ = source.current_search_idx_;
    scroll_to_match(current_search_idx_);
    viewport()->update();
}

int TokenCanvas::search(const QString &query) {
    if (query.isEmpty()) {
        clear_search();
        return 0;
    }

    if (query == search_query_ && !search_matches_.empty()) {
        find_next();
        return static_cast<int>(search_matches_.size());
    }

    search_query_ = query;
    search_matches_.clear();

    for (size_t p = 0; p < layouts_.size(); ++p) {
        const auto &pl = layouts_[p];
        int pos = 0;
        while ((pos = pl.text.indexOf(query, pos, Qt::CaseInsensitive)) != -1) {
            search_matches_.push_back(SearchMatch{
                .paragraph = p,
                .start_char = pos,
                .length = static_cast<int>(query.length())
            });
            pos += std::max(1, static_cast<int>(query.length()));
        }
    }

    if (search_matches_.empty()) {
        current_search_idx_ = -1;
    } else {
        current_search_idx_ = 0;
        scroll_to_match(current_search_idx_);
    }

    emit search_results_changed(current_search_idx_, static_cast<int>(search_matches_.size()));
    viewport()->update();
    return static_cast<int>(search_matches_.size());
}

bool TokenCanvas::find_next() {
    if (search_matches_.empty()) return false;
    current_search_idx_ = (current_search_idx_ + 1) % static_cast<int>(search_matches_.size());
    scroll_to_match(current_search_idx_);
    emit search_results_changed(current_search_idx_, static_cast<int>(search_matches_.size()));
    viewport()->update();
    return true;
}

bool TokenCanvas::find_previous() {
    if (search_matches_.empty()) return false;
    current_search_idx_ = (current_search_idx_ - 1 + static_cast<int>(search_matches_.size())) % static_cast<int>(
                              search_matches_.size());
    scroll_to_match(current_search_idx_);
    emit search_results_changed(current_search_idx_, static_cast<int>(search_matches_.size()));
    viewport()->update();
    return true;
}

void TokenCanvas::clear_search() {
    search_query_.clear();
    search_matches_.clear();
    current_search_idx_ = -1;
    emit search_results_changed(-1, 0);
    viewport()->update();
}

void TokenCanvas::show_source_match(const size_t offset, const size_t length) {
    search_query_.clear();
    search_matches_.clear();
    current_search_idx_ = -1;
    if (length && session_ && session_->has_document()) {
        const auto &paragraphs = session_->document()->paragraphs;
        for (size_t p = 0; p < layouts_.size(); ++p) {
            int first = -1;
            int last = 0;
            for (const auto &span: layouts_[p].spans) {
                const size_t start = paragraphs[p].tokens[span.token_index].offset;
                const size_t end = start + static_cast<size_t>(span.length);
                if (end <= offset) continue;
                if (start >= offset + length) break;
                if (first == -1) first = span.start_char + static_cast<int>(std::max(start, offset) - start);
                last = span.start_char + static_cast<int>(std::min(end, offset + length) - start);
            }
            if (first != -1) search_matches_.push_back({p, first, last - first});
        }
        if (!search_matches_.empty()) current_search_idx_ = 0;
    }
    viewport()->update();
}
