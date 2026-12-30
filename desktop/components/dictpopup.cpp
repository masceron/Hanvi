#include "dictpopup.h"
#include "chiplist.h"
#include "ui_dictpopup.h"
#include "qt_utils.h"
#include "../core/structures.h"
#include "../core/io.h"
#include "../core/dict.h"
#include "../core/unicode_utils.h"
#include <QInputDialog>
#include <QMessageBox>


DictPopup::DictPopup(QWidget *parent) : QDialog(parent), ui(new Ui::DictPopup) {
    ui->setupUi(this);

    setWindowFlags(Qt::Dialog | Qt::WindowTitleHint | Qt::CustomizeWindowHint);
    setWindowTitle(tr("Change name/phrase"));

    connect(ui->close_popup, &QPushButton::clicked, this, &DictPopup::reject);
    connect(ui->edit_sv_reading, &QPushButton::clicked, this, &DictPopup::edit_sv_reading);
    connect(ui->edit_variant, &QPushButton::clicked, this, &DictPopup::edit_variant);

    connect(ui->delete_name, &QPushButton::clicked, this, [this] {
        if (only_here()) {
            pick(std::nullopt);
            accept();
            return;
        }
        io_remove(ui->use_current_nameset->isChecked() ? current_name_set_id : -1, q_to_u16(ui->original->text()),
                  NAME);
        accept();
    });

    connect(ui->delete_node_phrase, &QPushButton::clicked, this, [this] {
        if (only_here()) {
            pick(std::nullopt);
            accept();
            return;
        }
        io_remove(-1, q_to_u16(ui->original->text()), PHRASE);
        accept();
    });

    phrase_chip_delegate = new ChipDelegate(this);
    ui->list_phrases->setItemDelegate(phrase_chip_delegate);
    connect(phrase_chip_delegate, &ChipDelegate::request_delete, this, [this](const QModelIndex &index) {
        const auto item = ui->list_phrases->takeItem(index.row());
        io_remove_meaning(q_to_u16(ui->original->text()), q_to_u16(item->text()));
        delete item;
        changed = true;
    });
    connect(phrase_chip_delegate, &ChipDelegate::request_pick, this, [this](const QModelIndex &index) {
        if (only_here() && !phrase_chip_delegate->editing()) pick(index.data().toString());
    });

    connect(ui->add_phrase, &QPushButton::clicked, this, &DictPopup::add_new_phrase);
    connect(ui->add_name, &QPushButton::clicked, this, &DictPopup::add_new_name);

    connect(ui->current_name, &QLineEdit::editingFinished, this, &DictPopup::edit_finished_name);

    connect(phrase_chip_delegate, &QAbstractItemDelegate::closeEditor, this, &DictPopup::edit_finished_phrase);

    connect(phrase_chip_delegate, &ChipDelegate::editing_started, this,
            [this]() { ui->add_phrase->setEnabled(false); });
    connect(phrase_chip_delegate, &ChipDelegate::editing_finished, this,
            [this]() { ui->add_phrase->setEnabled(true); });

    connect(ui->use_sv_reading_name, &QPushButton::clicked, this, [this] {
        if (!ui->current_name->isReadOnly()) {
            ui->current_name->setText(ui->sv_reading->text());
        }
    });

    connect(ui->use_sv_reading_phrase, &QPushButton::clicked, this, [this] {
        if (phrase_chip_delegate->get_current_editor()) {
            phrase_chip_delegate->set_editor_text(ui->sv_reading->text());
        }
    });

    connect(ui->cap_none_name, &QPushButton::clicked, this, [this] {
        if (!ui->current_name->isReadOnly()) {
            ui->current_name->setText(capitalize(ui->current_name->text(), 0));
        }
    });
    connect(ui->cap_1_name, &QPushButton::clicked, this, [this] {
        if (!ui->current_name->isReadOnly()) {
            ui->current_name->setText(capitalize(ui->current_name->text(), 1));
        }
    });
    connect(ui->cap_2_name, &QPushButton::clicked, this, [this] {
        if (!ui->current_name->isReadOnly()) {
            ui->current_name->setText(capitalize(ui->current_name->text(), 2));
        }
    });
    connect(ui->cap_3_name, &QPushButton::clicked, this, [this] {
        if (!ui->current_name->isReadOnly()) {
            ui->current_name->setText(capitalize(ui->current_name->text(), 3));
        }
    });
    connect(ui->cap_all_name, &QPushButton::clicked, this, [this] {
        if (!ui->current_name->isReadOnly()) {
            ui->current_name->setText(capitalize(ui->current_name->text(), 4));
        }
    });

    connect(ui->cap_none_phrase, &QPushButton::clicked, this, [this] {
        if (const QLineEdit *editor = phrase_chip_delegate->get_current_editor()) {
            phrase_chip_delegate->set_editor_text(capitalize(editor->text(), 0));
        }
    });
    connect(ui->cap_1_phrase, &QPushButton::clicked, this, [this] {
        if (const QLineEdit *editor = phrase_chip_delegate->get_current_editor()) {
            phrase_chip_delegate->set_editor_text(capitalize(editor->text(), 1));
        }
    });
    connect(ui->cap_2_phrase, &QPushButton::clicked, this, [this] {
        if (const QLineEdit *editor = phrase_chip_delegate->get_current_editor()) {
            phrase_chip_delegate->set_editor_text(capitalize(editor->text(), 2));
        }
    });
    connect(ui->cap_3_phrase, &QPushButton::clicked, this, [this] {
        if (const QLineEdit *editor = phrase_chip_delegate->get_current_editor()) {
            phrase_chip_delegate->set_editor_text(capitalize(editor->text(), 3));
        }
    });
    connect(ui->cap_all_phrase, &QPushButton::clicked, this, [this] {
        if (const QLineEdit *editor = phrase_chip_delegate->get_current_editor()) {
            phrase_chip_delegate->set_editor_text(capitalize(editor->text(), 4));
        }
    });

    connect(phrase_chip_delegate, &ChipDelegate::editing_started, this, [this] {
        ui->list_phrases->setDragEnabled(false);
    });
    connect(phrase_chip_delegate, &ChipDelegate::editing_finished, this, [this] {
        ui->list_phrases->setDragEnabled(!only_here());
    });

    connect(ui->list_phrases, &ChipList::order_changed, this, [this] {
        if (ui->list_phrases->count() > 0) {
            QStringList list;
            for (int i = 0; i < ui->list_phrases->count(); ++i) {
                list.append(ui->list_phrases->item(i)->text());
            }
            io_reorder(q_to_u16(ui->original->text()), to_u16_vector(list));
            changed = true;
        }
    });

    // Enabled by set_occurrence, when the popup is about one word.
    ui->only_here->setEnabled(false);
    connect(ui->only_here, &QCheckBox::toggled, this, [this] { update_only_here(); });
    update_only_here();
}

void DictPopup::set_occurrence(const std::optional<QString> &current_pick) {
    picked = current_pick;
    ui->only_here->setEnabled(true);
    ui->only_here->setChecked(picked.has_value());
    update_only_here();
}

bool DictPopup::only_here() const {
    return ui->only_here->isEnabled() && ui->only_here->isChecked();
}

void DictPopup::pick(const std::optional<QString> &vn) {
    picked = vn;
    changed = true;
    emit occurrence_picked(vn);
    update_only_here();
}

void DictPopup::update_only_here() const {
    const bool on = only_here();

    ui->only_here->setToolTip(
        !ui->only_here->isEnabled()
            ? tr("Open this on a single word to change only that occurrence")
            : picked
                  ? tr("Picked here: %1").arg(*picked)
                  : tr("Name and phrase edits pick this occurrence's translation"));

    ui->use_current_nameset->setEnabled(!on && current_name_set_id != -1);
    ui->list_phrases->setDragEnabled(!on && !phrase_chip_delegate->editing());
    phrase_chip_delegate->pick_mode = on;
    phrase_chip_delegate->picked = picked.value_or(QString());
    ui->list_phrases->viewport()->update();

    // Removing the pick is all the delete buttons do here. "Reset" fits the button's share of the row,
    // so the row keeps its layout as the box is ticked.
    const QString remove_pick = tr("Remove the pick: this occurrence follows the dictionary again");
    ui->delete_name->setText(on ? tr("Reset") : tr("Delete"));
    ui->delete_node_phrase->setText(on ? tr("Reset") : tr("Delete"));
    ui->delete_name->setEnabled(!on || picked.has_value());
    ui->delete_name->setToolTip(on ? remove_pick : QString());
    ui->delete_node_phrase->setEnabled(!on || picked.has_value());
    ui->delete_node_phrase->setToolTip(on ? remove_pick : QString());
}

void DictPopup::add_new_phrase() const {
    auto *item = new QListWidgetItem("");

    ui->list_phrases->insertItem(0, item);
    item->setFlags(item->flags() | Qt::ItemIsEditable);
    ui->list_phrases->editItem(item);
    ui->list_phrases->scrollToItem(item);
}

void DictPopup::add_new_name() {
    original_name = ui->current_name->text();
    ui->current_name->clear();
    ui->current_name->setReadOnly(false);
    ui->current_name->setFocus();
}

void DictPopup::edit_finished_name() {
    if (ui->current_name->isReadOnly()) return;

    if (const QString new_text = ui->current_name->text().trimmed(); new_text.isEmpty()) {
        ui->current_name->setText(original_name);
    } else if (only_here()) {
        pick(new_text);
    } else {
        io_insert(ui->use_current_nameset->isChecked() ? current_name_set_id : -1, q_to_u16(ui->original->text()),
                  q_to_u16(new_text),
                  NAME);

        original_name = new_text;
        changed = true;
    }

    ui->current_name->setReadOnly(true);
}

void DictPopup::edit_finished_phrase() {
    QListWidgetItem *item = ui->list_phrases->item(0);
    if (!item) return;

    if (item->text().trimmed().isEmpty()) {
        delete ui->list_phrases->takeItem(0);
        return;
    }
    if (only_here()) {
        // Picked for the occurrence only, so it does not join the dictionary's meanings.
        const QString meaning = item->text().trimmed();
        delete ui->list_phrases->takeItem(0);
        pick(meaning);
        return;
    }
    item->setFlags(item->flags() & ~Qt::ItemIsEditable);

    io_insert(-1, q_to_u16(ui->original->text()), q_to_u16(item->text()), PHRASE);
    changed = true;
}

DictPopup::~DictPopup() {
    delete ui;
}

QString DictPopup::capitalize(const QString &text, const int mode) {
    QStringList words = text.split(' ');

    for (int i = 0; i < words.size(); ++i) {
        if (words[i].isEmpty()) continue;

        if (mode == 0) {
            words[i] = words[i].toLower();
        } else if (mode == 4) {
            words[i] = words[i].toLower();
            words[i][0] = words[i][0].toUpper();
        } else {
            words[i] = words[i].toLower();
            if (i < mode) {
                words[i][0] = words[i][0].toUpper();
            }
        }
    }
    return words.join(' ');
}

void DictPopup::load_data(const QString &selected_chinese_text) const {
    ui->original->setText(selected_chinese_text);
    update_sv_reading();

    bool set_name_found = false;

    if (current_name_set_id != -1) {
        ui->use_current_nameset->setChecked(true);
        if (const auto res_set = name_set_dictionary.find_exact(q_to_u16(selected_chinese_text)); !res_set.name.
            isNull()) {
            set_name_found = true;
            ui->use_current_nameset->setCheckState(Qt::CheckState::Checked);
            ui->current_name->setText(to_qstring(res_set.name.str()));
        }
    }

    const auto res = dictionary.find_exact(q_to_u16(selected_chinese_text));
    if (!set_name_found && !res.name.isNull()) {
        ui->current_name->setText(to_qstring(res.name.str()));
        ui->use_current_nameset->setChecked(false);
    }

    if (!res.full_phrase.isNull()) {
        const auto phrases = res.full_phrase.split('\x1F');
        for (const auto &phrase: phrases) {
            auto *item = new QListWidgetItem(to_qstring(phrase));
            item->setFlags(item->flags() & ~Qt::ItemIsEditable);
            ui->list_phrases->addItem(item);
        }
    }
}

void DictPopup::update_sv_reading() const {
    const QString original = ui->original->text();
    const auto key = q_to_u16(original);
    ui->sv_reading->setText(to_qstring(hanvi::sv_reading_text(key)));
    const bool editable = hanvi::is_single_chinese_character(key);
    ui->edit_sv_reading->setVisible(editable);
    ui->edit_variant->setVisible(editable);
    if (!editable) {
        ui->sv_reading->setTextMargins(0, 0, 0, 0);
        return;
    }
    const auto cp = hanvi::utf16_code_point_at(key, 0);
    const auto canonical = hanvi::variant_of(cp);
    const auto reading = hanvi::sv_character_reading(cp);
    ui->edit_variant->setText(canonical.empty() ? tr("Add variant…") : tr("Variant of %1…").arg(to_qstring(canonical)));
    if (reading.empty() && !canonical.empty()) {
        ui->edit_sv_reading->setText(tr("Add reading for %1…").arg(to_qstring(canonical)));
    } else {
        ui->edit_sv_reading->setText(reading.empty() ? tr("Add reading…") : tr("Edit reading…"));
    }
    const int difference = ui->edit_sv_reading->sizeHint().width() - ui->edit_variant->sizeHint().width();
    ui->sv_reading->setTextMargins(qMax(0, difference), 0, qMax(0, -difference), 0);
}

void DictPopup::edit_variant() {
    const QString original = ui->original->text();
    const auto key = q_to_u16(original);
    const QString current = to_qstring(hanvi::variant_of(hanvi::utf16_code_point_at(key, 0)));
    bool ok = false;
    const QString target = QInputDialog::getText(this, tr("Variant"),
        tr("Standard character for %1 (leave blank to remove the link)").arg(original),
        QLineEdit::Normal, current, &ok).trimmed();
    if (!ok || target == current) return;
    const bool saved = target.isEmpty() ? io_remove_variant(key) : io_insert_variant(key, q_to_u16(target));
    if (!saved) {
        QMessageBox::warning(this, tr("Variant"), tr("Choose a different Chinese character. Variant links must be direct."));
        return;
    }
    changed = true;
    update_sv_reading();
}

void DictPopup::edit_sv_reading() {
    QString original = ui->original->text();
    const auto cp = hanvi::utf16_code_point_at(q_to_u16(original), 0);
    const auto current = to_qstring(hanvi::sv_character_reading(cp));
    if (current.isEmpty()) {
        const auto canonical = hanvi::variant_of(cp);
        if (!canonical.empty()) original = to_qstring(canonical);
    }
    bool ok = false;
    const QString reading = QInputDialog::getText(this, tr("Sino-Vietnamese Reading"),
                                                  tr("Dictionary reading for %1").arg(original),
                                                  QLineEdit::Normal, current, &ok).trimmed();
    if (!ok || reading.isEmpty() || reading == current) return;
    if (q_to_u16(reading).find_first_of(u" \t\r\n") != std::u16string_view::npos) {
        QMessageBox::warning(this, tr("Sino-Vietnamese Reading"), tr("Enter one syllable without spaces."));
        return;
    }
    if (!hanvi::io_set_sv_reading(q_to_u16(original), q_to_u16(reading))) {
        QMessageBox::warning(this, tr("Sino-Vietnamese Reading"), tr("Could not save the reading."));
        return;
    }
    changed = true;
    update_sv_reading();
}

void DictPopup::reject() {
    if (changed) accept();
    else QDialog::reject();
}
