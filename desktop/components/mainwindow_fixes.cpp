#include "mainwindow.h"
#include "ui_novel_fixes_dialog.h"

#include "core/aligned_document.h"
#include "qt_utils.h"

#include <algorithm>

void MainWindow::show_novel_fixes() {
    auto *tab = current_tab();
    if (!tab) return;

    QDialog dialog(this);
    Ui::NovelFixesDialog view;
    view.setupUi(&dialog);

    std::optional<size_t> destination;
    bool removed = false;
    std::vector<size_t> order;
    const auto can_jump = [tab](const TokenOverride &fix) {
        return fix.offset < static_cast<size_t>(tab->input_text.size());
    };
    const auto refill = [&](const int selected_row) {
        view.fixes->clear();
        order.clear();
        for (size_t i = 0; i < tab->overrides.size(); ++i) order.push_back(i);
        std::ranges::stable_sort(order, {}, [tab](const size_t index) { return tab->overrides[index].offset; });
        for (const size_t index: order) {
            const auto &fix = tab->overrides[index];
            const QString translation = fix.vn.empty() ? tr("Omitted") : to_qstring(fix.vn);
            const auto label = QStringLiteral("%1 → %2").arg(to_qstring(fix.cn), translation);
            view.fixes->addItem(can_jump(fix)
                                    ? tr("Page %1").arg(tab->page_at_offset(fix.offset) + 1) + QStringLiteral(" · ") +
                                      label
                                    : label);
        }
        view.empty_notice->setVisible(order.empty());
        view.fixes->setVisible(!order.empty());
        view.fixes->setCurrentRow(std::min(selected_row, view.fixes->count() - 1));
    };

    connect(view.fixes, &QListWidget::currentRowChanged, &dialog, [&](const int row) {
        const bool selected = row >= 0;
        const auto *fix = selected ? &tab->overrides[order[row]] : nullptr;
        view.jump->setEnabled(fix && can_jump(*fix));
        view.remove->setEnabled(selected);
        if (fix && can_jump(*fix)) {
            const auto start = static_cast<qsizetype>(fix->offset);
            const auto left = std::max<qsizetype>(0, start - 18);
            const auto length = start - left + static_cast<qsizetype>(fix->cn.size()) + 18;
            view.excerpt->setText(tab->input_text.mid(left, length).simplified());
        } else {
            view.excerpt->clear();
        }
    });
    connect(view.jump, &QPushButton::clicked, &dialog, [&] {
        const auto &fix = tab->overrides[order[view.fixes->currentRow()]];
        if (!can_jump(fix)) return;
        destination = fix.offset;
        dialog.accept();
    });
    connect(view.remove, &QPushButton::clicked, &dialog, [&] {
        const int row = view.fixes->currentRow();
        const auto index = order[row];
        tab->reported_stale_offsets.erase(tab->overrides[index].offset);
        tab->overrides.erase(tab->overrides.begin() + static_cast<std::ptrdiff_t>(index));
        removed = true;
        save_current_tab_state();
        refill(row);
    });
    connect(view.close, &QPushButton::clicked, &dialog, &QDialog::reject);

    refill(0);
    dialog.exec();
    if (destination) {
        go_to_source(*destination, removed);
    } else if (removed) {
        tab->current_doc.reset();
        convert_and_display(true);
    }
}
