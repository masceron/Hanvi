#include "mainwindow.h"
#include "ui_mainwindow.h"

#include "app/app.h"
#include "core/converter.h"
#include "core/dict.h"
#include "core/unicode_utils.h"
#include "qt_utils.h"

#include <QButtonGroup>
#include <QIntValidator>
#include <QtConcurrentRun>
#include <algorithm>
#include <utility>

namespace {
    QString chinese_char_count_suffix(const NovelTab *tab) {
        if (!tab) return {};
        const size_t count = tab->current_page_chinese_char_count();
        return count == 1
                   ? MainWindow::tr(" (1 character)")
                   : MainWindow::tr(" (%1 characters)").arg(count);
    }
}

void NovelTab::set_text(const QString &text, const bool normalized) {
    input_text = normalized ? text : to_qstring(normalize_text(q_to_u16(text)));
    detached_source_path.clear();
    text_signature.clear();
    source_offset = -1;
    overrides.clear();
    chapters.clear();
    reported_stale_offsets.clear();
    skipped_saved_fixes = false;
    reading_pane = nullptr;
    repagination_offset.reset();
    repaginate();
}

void NovelTab::repaginate() {
    pages = paginate_q(input_text, page_length);
    if (repagination_offset && !pages.isEmpty()) {
        current_page = page_at_offset(*repagination_offset);
    } else if (current_page >= pages.size()) {
        current_page = std::max(0, static_cast<int>(pages.size()) - 1);
    }
}

int NovelTab::page_at_offset(const size_t offset) const {
    const auto next = std::ranges::upper_bound(pages, offset, {}, [start = input_text.constData()](const QStringView page) {
        return static_cast<size_t>(page.data() - start);
    });
    return std::max(0, static_cast<int>(next - pages.cbegin()) - 1);
}

size_t NovelTab::current_page_start() const noexcept {
    if (current_page < 0 || current_page >= pages.size()) return 0;
    return static_cast<size_t>(pages[current_page].data() - input_text.constData());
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

void MainWindow::setup_reader_controls() {
    connect(ui->tab_bar, &QTabBar::currentChanged, this, [this](const int index) {
        switch_to_tab(index);
    });

    connect(ui->tab_bar, &QTabBar::tabCloseRequested, this, &MainWindow::close_tab);

    connect(ui->tab_bar, &QTabBar::tabMoved, this, [this](const int from, const int to) {
        if (from == to || from < 0 || to < 0 ||
            from >= static_cast<int>(tabs.size()) || to >= static_cast<int>(tabs.size())) {
            return;
        }

        auto moving = std::move(tabs[from]);
        tabs.erase(tabs.begin() + from);
        tabs.insert(tabs.begin() + to, std::move(moving));

        active_tab_index = ui->tab_bar->currentIndex();

        if (converting_tab_index == from) {
            converting_tab_index = to;
        } else if (from < converting_tab_index && to >= converting_tab_index) {
            converting_tab_index--;
        } else if (from > converting_tab_index && to <= converting_tab_index) {
            converting_tab_index++;
        }
    });

    connect(ui->add_tab_btn, &QPushButton::clicked, this, [this] {
        create_new_tab(tr("Untitled"));
    });

    connect(&watcher, &QFutureWatcher<PageConversion>::finished, this,
            &MainWindow::update_display);

    connect(ui->char_per_page, QOverload<int>::of(&QSpinBox::valueChanged), this, &MainWindow::change_page_length);

    ui->current_page->setValidator(new QIntValidator(1, 9999, this));
    connect(ui->current_page, &QLineEdit::editingFinished, this, [this] {
        if (auto *cur = current_tab(); cur && !cur->pages.isEmpty()) {
            const auto target = std::clamp(ui->current_page->text().toInt(), 1, static_cast<int>(cur->pages.size()));
            go_to_page(target - 1);
        }
    });

    connect(ui->previous_page, &QPushButton::clicked, this, [this] {
        if (const auto *cur = current_tab()) go_to_page(cur->current_page - 1);
    });
    connect(ui->next_page, &QPushButton::clicked, this, [this] {
        if (const auto *cur = current_tab()) go_to_page(cur->current_page + 1);
    });
    setup_contents();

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
}

void MainWindow::open_dropped_text(const QString &text) {
    if (auto *cur = current_tab(); cur && cur->input_text.isEmpty()) {
        cur->title = tr("Dropped");
        cur->file_name.clear();
        cur->is_saved_file = false;
        cur->current_page = 0;
        cur->current_doc = nullptr;
        cur->set_text(text);
        ui->tab_bar->setTabText(active_tab_index, cur->title);
        ui->tab_bar->setTabToolTip(active_tab_index, QString());
        ui->tab_bar->updateGeometry();
        setWindowTitle(cur->title + " - Hanvi");
        refresh_contents();
        convert_and_display(false);
    } else {
        create_new_tab(tr("Dropped"), text, QString());
    }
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
        ui->tab_bar->setTabText(index, title);
        ui->tab_bar->setTabToolTip(index, hanvi::plain_text_tooltip(path));
        active_tab_index = -1;
        switch_to_tab(index);
        return index;
    }

    save_current_tab_state();
    tabs.push_back(std::move(tab));
    const int new_index = static_cast<int>(tabs.size()) - 1;

    ui->tab_bar->blockSignals(true);
    ui->tab_bar->addTab(title);
    if (!path.isEmpty()) {
        ui->tab_bar->setTabToolTip(new_index, hanvi::plain_text_tooltip(path));
    }
    ui->tab_bar->setCurrentIndex(new_index);
    ui->tab_bar->blockSignals(false);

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

    ui->tab_bar->blockSignals(true);
    ui->tab_bar->removeTab(index);
    ui->tab_bar->setCurrentIndex(new_active);
    ui->tab_bar->blockSignals(false);

    active_tab_index = -1;
    switch_to_tab(new_active);
}

void MainWindow::switch_to_tab(const int index) {
    if (index < 0 || index >= static_cast<int>(tabs.size())) return;
    if (index == active_tab_index) return;

    save_current_tab_state();
    active_tab_index = index;

    if (ui->tab_bar->currentIndex() != index) {
        ui->tab_bar->blockSignals(true);
        ui->tab_bar->setCurrentIndex(index);
        ui->tab_bar->blockSignals(false);
    }

    auto *cur = tabs[index].get();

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
    refresh_contents();

    refresh_source_search();
    if (cur->current_doc) {
        session->set_document(cur->current_doc);
        restore_reading_scroll(*cur);
        ui->statusbar->showMessage(tr("Ready%1.").arg(chinese_char_count_suffix(cur)));
    } else if (!cur->input_text.isEmpty()) {
        session->set_document(nullptr);
        if (converting_tab_index != index) convert_and_display(false, cur->saved_scroll);
    } else {
        session->set_document(nullptr);
        ui->cn_input->set_scroll_value(0);
        ui->sv_output->set_scroll_value(0);
        ui->vn_output->set_scroll_value(0);
        ui->statusbar->showMessage(tr("Ready."));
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
        ui->current_name_set->setText(tr("None"));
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
            ? tr("Segment by word frequency: picks the likeliest word split across each line")
            : tr("Unavailable: this dictionary has no segment weights."));
    const bool freq_active = available && hanvi::segmentation == Segmentation::Frequency;
    (freq_active ? ui->seg_freq_btn : ui->seg_greedy_btn)->setChecked(true);
}

void MainWindow::update_pagination_controls() const {
    const auto *cur = current_tab();
    const int total = cur ? static_cast<int>(cur->pages.size()) : 0;
    const int page = cur ? cur->current_page : 0;
    ui->contents->setEnabled(total > 0 || ui->contents->isChecked());
    update_contents_actions();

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

void MainWindow::go_to_page(const int page) {
    auto *cur = current_tab();
    if (!cur || page < 0 || page >= cur->pages.size()) return;

    cur->repagination_offset.reset();
    cur->current_page = page;
    cur->source_offset = -1;
    cur->current_doc.reset();
    convert_and_display(false);
}

void MainWindow::go_to_source(const size_t offset, const bool refresh) {
    auto *cur = current_tab();
    if (!cur || offset >= static_cast<size_t>(cur->input_text.size())) return;

    const int page = cur->page_at_offset(offset);
    const bool same_page = page == cur->current_page && cur->current_doc && session->document() == cur->current_doc;
    cur->repagination_offset = offset;
    if (!refresh && same_page) {
        restore_reading_scroll(*cur);
        return;
    }
    cur->current_page = page;
    cur->current_doc.reset();
    convert_and_display(false);
}

void MainWindow::change_page_length(const int length) {
    auto *cur = current_tab();
    if (!cur) return;

    const auto old_page = cur->pages.value(cur->current_page);
    const bool showing_page = cur->current_doc && session->document() == cur->current_doc;
    if (!old_page.isEmpty() && !cur->repagination_offset) {
        const auto *pane = cur->reading_pane ? cur->reading_pane : ui->vn_output;
        const auto visible = showing_page ? pane->top_paragraph_offset() : std::nullopt;
        cur->repagination_offset = visible.value_or(cur->current_page_start());
    }
    cur->page_length = length;
    cur->repaginate();
    refresh_contents();
    const auto new_page = cur->pages.value(cur->current_page);
    if (showing_page && old_page.data() == new_page.data() && old_page.size() == new_page.size()) {
        cur->repagination_offset.reset();
        update_pagination_controls();
        save_current_tab_state();
        return;
    }
    cur->current_doc.reset();
    convert_and_display(false);
}

void MainWindow::restore_reading_scroll(NovelTab &tab) {
    ui->cn_input->set_scroll_value(tab.saved_scroll.cn);
    ui->sv_output->set_scroll_value(tab.saved_scroll.sv);
    ui->vn_output->set_scroll_value(tab.saved_scroll.vn);

    if (const auto offset = std::exchange(tab.repagination_offset, std::nullopt)) {
        const auto &paragraphs = tab.current_doc->paragraphs;
        const auto paragraph = std::ranges::find_if(paragraphs, [offset](const auto &p) {
            return !p.empty() && p.tokens.back().offset + p.tokens.back().cn.size() > *offset;
        });
        if (paragraph != paragraphs.end()) {
            const auto index = static_cast<size_t>(paragraph - paragraphs.begin());
            const auto token = std::ranges::find_if(paragraph->tokens, [offset](const Token &tok) {
                return tok.offset + tok.cn.size() > *offset;
            });
            for (const auto &pane: find_panes) {
                pane.canvas->scroll_to_paragraph(index);
                if (token != paragraph->tokens.end()) pane.canvas->scroll_to_token(token->id);
            }
        }
        save_current_tab_state();
    }
    refresh_source_search();
}

void MainWindow::convert_and_display(const bool scroll_back, const SavedScroll initial_scroll) {
    if (dictionary_reloading) return;
    auto *cur = current_tab();
    if (!cur) return;
    update_pagination_controls();
    refresh_source_search();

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
        ui->statusbar->showMessage(tr("Converting..."));
        conversion_in_progress = true;
        converting_tab_index = active_tab_index;
        // Pages are views into input_text, which the overrides' offsets refer to.
        const auto page_start = cur->current_page_start();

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

void MainWindow::invalidate_aligned_documents() {
    save_current_tab_state();
    converting_tab_index = -1;
    for (auto &tab: tabs) tab->current_doc.reset();
    session->set_document(nullptr);
}

void MainWindow::refresh_after_dictionary_reload() {
    for (auto &tab: tabs) {
        if (std::ranges::none_of(name_sets, [&](const auto &set) { return set.index == tab->name_set_id; })) {
            tab->name_set_id = -1;
        }
    }
    if (auto *tab = current_tab(); tab && tab->name_set_id != current_name_set_id) {
        load_name_set(tab->name_set_id);
    }
    load_data();
    if (const auto *tab = current_tab(); tab && !tab->input_text.isEmpty()) {
        convert_and_display(false, tab->saved_scroll);
    } else {
        ui->statusbar->showMessage(tr("Ready."));
    }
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
            QString message = tr("Conversion completed%1.").arg(chinese_char_count_suffix(cur));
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
                               ? tr(" One saved occurrence fix did not match this page.")
                               : tr(" %1 saved occurrence fixes did not match this page.").arg(newly_stale);
            }
            if (std::exchange(cur->skipped_saved_fixes, false))
                message += tr(" The source text changed. Saved occurrence fixes were kept for the matching version.");
            ui->statusbar->showMessage(message);

            session->set_document(doc);
            restore_reading_scroll(*cur);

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
