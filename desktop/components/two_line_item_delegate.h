#pragma once

#include <QApplication>
#include <QPainter>
#include <QStyle>
#include <QStyledItemDelegate>

class TwoLineItemDelegate final : public QStyledItemDelegate {
public:
    explicit TwoLineItemDelegate(QObject *parent, const bool show_chevron = false)
        : QStyledItemDelegate(parent), show_chevron_(show_chevron) {
    }

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const override {
        return {1, 26 + 2 * option.fontMetrics.height()};
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        auto row = option;
        initStyleOption(&row, index);
        const auto title = row.text;
        row.text.clear();
        const auto *style = row.widget ? row.widget->style() : QApplication::style();
        style->drawControl(QStyle::CE_ItemViewItem, &row, painter, row.widget);

        painter->save();
        const auto text = row.rect.adjusted(12, 0, show_chevron_ ? -32 : -12, 0);
        const auto text_color = row.palette.color(QPalette::Text);
        auto title_font = row.font;
        title_font.setWeight(QFont::DemiBold);
        const QFontMetrics title_metrics(title_font);
        painter->setFont(title_font);
        const auto foreground = index.data(Qt::ForegroundRole);
        painter->setPen(foreground.isValid() ? foreground.value<QBrush>().color() : text_color);
        const int baseline = row.rect.top() + 10 + title_metrics.ascent();
        painter->drawText(text.left(), baseline,
                          title_metrics.elidedText(title, Qt::ElideRight, text.width()));

        auto detail_font = row.font;
        if (detail_font.pointSizeF() > 2) detail_font.setPointSizeF(detail_font.pointSizeF() - 1);
        const QFontMetrics detail_metrics(detail_font);
        painter->setFont(detail_font);
        auto muted = text_color;
        muted.setAlphaF(0.68f);
        painter->setPen(muted);
        const auto detail = index.data(Qt::AccessibleDescriptionRole).toString();
        painter->drawText(text.left(), baseline + 4 + detail_metrics.height(),
                          detail_metrics.elidedText(detail, Qt::ElideRight, text.width()));

        if (show_chevron_) {
            painter->setRenderHint(QPainter::Antialiasing);
            painter->setPen(QPen(muted, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            const int x = row.rect.right() - 16;
            const int y = row.rect.center().y();
            const QPoint chevron[] = {{x - 2, y - 4}, {x + 2, y}, {x - 2, y + 4}};
            painter->drawPolyline(chevron, 3);
        }
        painter->restore();
    }

private:
    bool show_chevron_;
};
