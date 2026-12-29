#include "drive_sync_dialog.h"
#include "ui_drive_sync_dialog.h"

#include "app/desktop_io.h"
#include "core/converter.h"
#include "core/drive_codec.h"
#include "qt_utils.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QMessageBox>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QStringDecoder>
#include <QSysInfo>
#include <QUrlQuery>
#include <QtConcurrentRun>
#include <algorithm>
#include <utility>

namespace {
    const QString api = QStringLiteral("https://www.googleapis.com/drive/v3/files");
    const QString upload_api = QStringLiteral("https://www.googleapis.com/upload/drive/v3/files");
    const QString fields = QStringLiteral("id,name,description,modifiedTime,sha256Checksum,size,appProperties");
    const QString device_property = QStringLiteral("hanviDevice");
    const QString prefix = QStringLiteral("hanvi.novel.v1.");
    constexpr qint64 text_limit = 32 * 1024 * 1024;
    constexpr qint64 state_limit = 2 * 1024 * 1024;
    const QRegularExpression reading_name(
        QStringLiteral("^hanvi\\.novel\\.v1\\.state\\.([a-f0-9]{64})\\.([a-f0-9-]{36})\\.json$"));

    QByteArray hash(const QByteArray &bytes) {
        return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
    }

    QString desktop_device_label() {
#ifdef Q_OS_WIN
        const auto platform = QStringLiteral("Windows");
#elif defined(Q_OS_MACOS)
        const auto platform = QStringLiteral("macOS");
#elif defined(Q_OS_LINUX)
        const auto platform = QStringLiteral("Linux");
#else
        const auto platform = QStringLiteral("Hanvi Desktop");
#endif
        // Leave room for the property key and platform within Drive's 124-byte UTF-8 limit.
        auto computer = QSysInfo::machineHostName().simplified().left(24);
        if (!computer.isEmpty() && computer.back().isHighSurrogate()) computer.chop(1);
        return computer.isEmpty() ? platform : platform + QStringLiteral(" · ") + computer;
    }

    QString text_name(const QString &fingerprint) { return prefix + "text." + fingerprint + ".txt.zst"; }

    bool is_novel_text(const auto &file, const QString &name) {
        return file.name == name && file.checksum.size() == 64 &&
               file.size > 0 && file.size <= static_cast<qint64>(hanvi::drive_payload_bound(text_limit));
    }

    QString file_id(const QString &id) { return QString::fromLatin1(QUrl::toPercentEncoding(id)); }
}

void DriveSyncDialog::show_novels() {
    switch_view(View::Novels);
    show();
    raise();
    activateWindow();
    sync(Operation::Novels);
}

void DriveSyncDialog::sync_novels(Operation operation) {
    if (operation == Operation::Novels) {
        refresh_novels();
        return;
    }
    if (operation == Operation::SyncNovels) {
        if (!can_apply_()) {
            finish(tr("Finish the current edit before syncing recent novels."));
            return;
        }
        emit novel_sync_requested();
        const auto device = drive_novel_device();
        if (device.isEmpty()) {
            finish(tr("Could not save Drive sync state."));
            return;
        }
        const auto recent = load_recent_novels();
        const bool automatic = automatic_stage_ == AutomaticStage::Novels;
        if (automatic && recent.isEmpty()) {
            finish();
            return;
        }
        if (!automatic) ui_->status->setText(tr("Syncing recent novels…"));
        find_novel_files([this, recent, device](const auto &files) {
            publish_novels(recent, files, device);
        });
        return;
    }
    const auto selected = ui_->novel_list->selectedItems();
    if (operation == Operation::OpenNovel) {
        if (selected.size() != 1) {
            finish();
            return;
        }
        const auto copy = novels_.at(ui_->novel_list->row(selected.front()));
        if (!can_apply_()) {
            finish(tr("Finish the current edit before opening a Drive novel."));
            return;
        }
        ui_->status->setText(tr("Downloading novel…"));
        download_novel_file(copy.reading, state_limit, {}, [this, copy](const QByteArray &bytes) {
            const auto state = QJsonDocument::fromJson(bytes).object();
            if (state.value("title").toString().trimmed().isEmpty() || !state.value("chapters").isArray() ||
                !state.value("overrides").isArray()) {
                finish(tr("Invalid novel file on Drive."));
                return;
            }
            download_novel_file(copy.text, text_limit, copy.fingerprint.toLatin1(),
                                [this, fingerprint = copy.fingerprint, state](const QByteArray &body) {
                                    QStringDecoder decode(QStringDecoder::Utf8,
                                                          QStringConverter::Flag::ConvertInitialBom);
                                    const QString text = decode(body);
                                    if (decode.hasError() || text.trimmed().isEmpty()) {
                                        finish(tr("Invalid novel file on Drive."));
                                        return;
                                    }
                                    if (!can_apply_()) {
                                        finish(tr("Finish the current edit before opening a Drive novel."));
                                        return;
                                    }
                                    finish(tr("Connected to Google Drive."));
                                    hide();
                                    emit novel_downloaded(fingerprint, text, state);
                                });
        });
        return;
    }
    QSet<QString> fingerprints;
    QSet<QString> text_names;
    for (const auto *item: selected) {
        const auto &fingerprint = novels_.at(ui_->novel_list->row(item)).fingerprint;
        fingerprints.insert(fingerprint);
        text_names.insert(text_name(fingerprint));
    }
    if (fingerprints.isEmpty()) {
        finish();
        return;
    }
    const auto question = fingerprints.size() == 1
                              ? tr("Delete this novel version and all its saved reading states from Drive?")
                              : tr("Delete these %1 novel versions and all their saved reading states from Drive?").arg(
                                  fingerprints.size());
    QMessageBox confirm(QMessageBox::Question, tr("Delete from Drive"), question, QMessageBox::Cancel, this);
    confirm.setInformativeText(tr("Local copies stay on this device."));
    const auto *delete_selected = confirm.addButton(tr("Delete"), QMessageBox::DestructiveRole);
    confirm.setDefaultButton(QMessageBox::Cancel);
    confirm.exec();
    if (confirm.clickedButton() != delete_selected) {
        finish();
        return;
    }
    find_novel_files([this, fingerprints, text_names](const auto &files) {
        QList<NovelFile> states;
        QList<NovelFile> texts;
        for (const auto &file: files) {
            if (text_names.contains(file.name)) texts.append(file);
            else if (fingerprints.contains(reading_name.match(file.name).captured(1))) states.append(file);
        }
        states.append(texts);
        ui_->status->setText(tr("Deleting from Drive…"));
        delete_novel_files(std::move(states));
    });
}

void DriveSyncDialog::find_novel_files(NovelFilesHandler handler, const QString &page, QList<NovelFile> found) {
    QUrl url(api);
    QUrlQuery query;
    query.addQueryItem("spaces", "appDataFolder");
    query.addQueryItem("q", "name contains 'hanvi.novel.v1.' and trashed = false");
    query.addQueryItem("fields", QStringLiteral("nextPageToken,incompleteSearch,files(%1)").arg(fields));
    query.addQueryItem("pageSize", "100");
    if (!page.isEmpty()) query.addQueryItem("pageToken", page);
    url.setQuery(query);
    request(QNetworkRequest(url), "GET", {},
            [this, handler = std::move(handler), found = std::move(found)](QNetworkReply &reply) mutable {
                const auto list = QJsonDocument::fromJson(reply.readAll()).object();
                if (!list.value("files").isArray() || list.value("incompleteSearch").toBool()) {
                    finish(tr("Google Drive returned an invalid file list."));
                    return;
                }
                for (const auto &value: list.value("files").toArray()) {
                    const auto file = value.toObject();
                    const auto id = file.value("id").toString();
                    if (id.isEmpty() || std::ranges::find(found, id, &NovelFile::id) != found.end()) continue;
                    found.append({
                        .id = id, .name = file.value("name").toString(), .title = file.value("description").toString(),
                        .modified = file.value("modifiedTime").toString(),
                        .checksum = file.value("sha256Checksum").toString().toLatin1(),
                        .size = file.value("size").toString().toLongLong(),
                        .device_label = file.value("appProperties").toObject().value(device_property).toString().
                        simplified()
                    });
                }
                if (const auto next = list.value("nextPageToken").toString(); !next.isEmpty()) {
                    find_novel_files(std::move(handler), next, std::move(found));
                    return;
                }
                std::ranges::sort(found, [](const auto &a, const auto &b) {
                    return a.modified != b.modified ? a.modified > b.modified : a.id < b.id;
                });
                handler(found);
            });
}

QList<DriveSyncDialog::NovelCopy> DriveSyncDialog::latest_novel_copies(const QList<NovelFile> &files) {
    // The listing is newest first, so keep the first checkpoint for each available text.
    QList<NovelCopy> novels;
    QSet<QString> seen;
    for (const auto &state: files) {
        const auto match = reading_name.match(state.name);
        if (!match.hasMatch()) continue;
        const auto fingerprint = match.captured(1);
        if (seen.contains(fingerprint)) continue;
        const auto name = text_name(fingerprint);
        const auto text = std::ranges::find_if(files, [&](const auto &file) {
            return is_novel_text(file, name);
        });
        if (text == files.end()) continue;
        novels.append({fingerprint, match.captured(2), *text, state});
        seen.insert(fingerprint);
    }
    return novels;
}

void DriveSyncDialog::refresh_novels(const QString &message) {
    find_novel_files([this, message](const auto &files) {
        const QSignalBlocker selection_updates(ui_->novel_list);
        const bool first_load = novels_.isEmpty();
        const auto current = novels_.value(ui_->novel_list->currentRow()).fingerprint;
        QSet<QString> selected;
        for (const auto *item: ui_->novel_list->selectedItems())
            selected.insert(novels_.at(ui_->novel_list->row(item)).fingerprint);
        ui_->novel_list->clear();
        novels_ = latest_novel_copies(files);
        for (const auto &novel: novels_) {
            const auto &state = novel.reading;
            const auto time = QDateTime::fromString(state.modified, Qt::ISODate).toLocalTime();
            const auto title = state.title.isEmpty() ? novel.fingerprint.left(8) : state.title.simplified().left(256);
            const auto date = time.isValid() ? QLocale().toString(time, QLocale::ShortFormat) : tr("Unknown date");
            const auto device_label = state.device_label.isEmpty()
                                          ? tr("Device %1").arg(novel.device.left(8))
                                          : state.device_label;
            const auto details = QStringLiteral("%1 · %2").arg(date, device_label);
            auto *item = new QListWidgetItem(title, ui_->novel_list);
            item->setData(Qt::AccessibleDescriptionRole, details);
            item->setToolTip(QStringLiteral("<p>%1<br>%2</p>").arg(title.toHtmlEscaped(), details.toHtmlEscaped()));
            if (novel.fingerprint == current) ui_->novel_list->setCurrentItem(item, QItemSelectionModel::NoUpdate);
            item->setSelected(selected.contains(novel.fingerprint));
        }
        if (first_load && !novels_.isEmpty()) ui_->novel_list->setCurrentRow(0);
        ui_->status->clear();
        finish(!message.isEmpty() ? message : novels_.isEmpty() ? tr("No novels on Drive.") : QString{});
    });
}

void DriveSyncDialog::publish_novels(QList<RecentNovel> recent, const QList<NovelFile> &files, const QString &device,
                                     QSet<QString> published) {
    if (recent.isEmpty()) {
        if (automatic_stage_ == AutomaticStage::Novels) {
            finish();
            return;
        }
        const auto report = published.isEmpty()
                                ? tr("No recent novel files are available to sync.")
                                : tr("Synced %1 recent novel(s).").arg(published.size());
        refresh_novels(report);
        return;
    }
    const auto novel = recent.takeFirst();
    QtConcurrent::run([novel] {
        if (QFileInfo(novel.path).size() > text_limit || novel.text_signature.isEmpty()) return QString{};
        auto text = is_cached_drive_novel(novel.path)
                        ? read_cached_drive_novel(novel.path)
                        : to_qstring(normalize_text(q_to_u16(load_from_file(novel.path).value_or(QString{}))));
        if (novel_text_signature(text) != novel.text_signature) text.clear();
        return text;
    }).then(this, [this, novel, recent, files, device, published](const QString &text) mutable {
        if (!can_apply_()) {
            finish(tr("Finish the current edit before syncing recent novels."));
            return;
        }
        const auto body = text.toUtf8();
        const auto state = text.isEmpty() ? QJsonObject{} : drive_novel_reading(novel, text);
        const auto reading = QJsonDocument(state).toJson(QJsonDocument::Compact);
        const auto fingerprint = QString::fromLatin1(hash(body));
        if (body.isEmpty() || body.size() > text_limit || reading.size() > state_limit || published.
            contains(fingerprint)) {
            publish_novels(recent, files, device, published);
            return;
        }
        published.insert(fingerprint);
        const auto name = prefix + "state." + fingerprint + '.' + device + ".json";
        const auto title = state.value("title").toString().simplified().left(256);
        const auto source = text_name(fingerprint);
        const bool already_uploaded = std::ranges::any_of(files, [&](const auto &file) {
            return is_novel_text(file, source);
        });
        // A manual sync can restore a novel after it was deleted from Drive.
        if (automatic_stage_ == AutomaticStage::Novels && !already_uploaded && published_drive_novels().
            contains(fingerprint)) {
            publish_novels(recent, files, device, published);
            return;
        }
        const auto next = [this, recent, files, device, published, fingerprint] {
            remember_published_drive_novel(fingerprint);
            publish_novels(recent, files, device, published);
        };
        const auto existing = std::ranges::find(files, name, &NovelFile::name);
        const auto previous = existing != files.end() ? *existing : NovelFile{};
        const auto device_label = desktop_device_label();
        const auto save_reading = [this, name, title, source, reading, previous, next, device_label
                ](QByteArray text_frame) {
            // The list only displays complete pairs, so publishing the small state first is safe to retry.
            const auto save_text = [this, source, text_frame = std::move(text_frame), next] {
                if (text_frame.isEmpty()) next();
                else upload_novel_file(source, {}, text_frame, {}, next);
            };
            if (previous.device_label == device_label && previous.checksum == hash(reading)) save_text();
            else upload_novel_file(name, title, reading, previous.id, save_text, device_label);
        };
        if (already_uploaded) {
            save_reading({});
            return;
        }
        QtConcurrent::run([body] {
            return QByteArray::fromStdString(hanvi::compress_drive_payload(body, text_limit));
        }).then(this, [this, save_reading](QByteArray text_frame) {
            if (text_frame.isEmpty()) finish(tr("Could not compress the novel for Drive."));
            else save_reading(std::move(text_frame));
        }).onFailed(this, [this] { finish(tr("Could not compress the novel for Drive.")); });
    }).onFailed(this, [this] { finish(tr("Could not read recent novels.")); });
}

void DriveSyncDialog::upload_novel_file(const QString &name, const QString &title, const QByteArray &bytes,
                                        const QString &existing, std::function<void()> done,
                                        const QString &device_label) {
    QUrl url(existing.isEmpty() ? upload_api : upload_api + '/' + file_id(existing));
    url.setQuery("uploadType=resumable&fields=" + fields);
    QNetworkRequest start(url);
    start.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    start.setRawHeader("X-Upload-Content-Type", "application/octet-stream");
    start.setRawHeader("X-Upload-Content-Length", QByteArray::number(bytes.size()));
    QJsonObject metadata{{"name", name}, {"description", title}};
    if (!device_label.isEmpty()) metadata.insert("appProperties", QJsonObject{{device_property, device_label}});
    if (existing.isEmpty()) metadata.insert("parents", QJsonArray{"appDataFolder"});
    request(start, existing.isEmpty() ? "POST" : "PATCH", QJsonDocument(metadata).toJson(QJsonDocument::Compact),
            [this, name, bytes, done](const QNetworkReply &reply) {
                const QUrl session(QString::fromLatin1(reply.rawHeader("Location")));
                if (session.scheme() != "https" || !session.host().endsWith(".googleapis.com") || !session.userInfo().
                    isEmpty()) {
                    finish(tr("Google Drive did not provide an upload URL."));
                    return;
                }
                QNetworkRequest put(session);
                put.setHeader(QNetworkRequest::ContentTypeHeader, "application/octet-stream");
                auto *transfer = request(put, "PUT", bytes,
                                         [this, name, checksum = hash(bytes), done](QNetworkReply &result) {
                                             const auto file = QJsonDocument::fromJson(result.readAll()).object();
                                             if (file.value("name").toString() != name || file.value("sha256Checksum").
                                                 toString().toLatin1() != checksum) {
                                                 finish(tr("Invalid novel file on Drive."));
                                                 return;
                                             }
                                             done();
                                         });
                connect(transfer, &QNetworkReply::uploadProgress, this, &DriveSyncDialog::update_transfer_progress);
            });
}

void DriveSyncDialog::download_novel_file(const NovelFile &file, qint64 limit, const QByteArray &text_fingerprint,
                                          const std::function<void(QByteArray)> done) {
    const auto wire_limit = text_fingerprint.isEmpty() ? limit : static_cast<qint64>(hanvi::drive_payload_bound(limit));
    if (file.size <= 0 || file.size > wire_limit) {
        finish(tr("Invalid novel file on Drive."));
        return;
    }
    const QUrl url(api + '/' + file_id(file.id) + "?alt=media");
    auto *reply = request(QNetworkRequest(url), "GET", {},
                          [this, file, limit, text_fingerprint, done](QNetworkReply &result) {
                              QtConcurrent::run([bytes = result.readAll(), file, limit, text_fingerprint] {
                                  if (bytes.size() != file.size || hash(bytes) != file.checksum) return QByteArray{};
                                  if (text_fingerprint.isEmpty()) return bytes;
                                  auto plain = QByteArray::fromStdString(hanvi::decompress_drive_payload(bytes, limit));
                                  if (hash(plain) != text_fingerprint) return QByteArray{};
                                  return plain;
                              }).then(this, [this, done](QByteArray plain) {
                                  if (plain.isEmpty()) finish(tr("Invalid novel file on Drive."));
                                  else done(std::move(plain));
                              }).onFailed(this, [this] { finish(tr("Invalid novel file on Drive.")); });
                          });
    reply->setReadBufferSize(file.size + 1);
    connect(reply, &QNetworkReply::readyRead, this, [reply, file] {
        if (reply->bytesAvailable() > file.size) reply->abort();
    });
    connect(reply, &QNetworkReply::downloadProgress, this, &DriveSyncDialog::update_transfer_progress);
}

void DriveSyncDialog::delete_novel_files(QList<NovelFile> files) {
    if (files.isEmpty()) {
        refresh_novels();
        return;
    }
    const auto file = files.takeFirst();
    request(QNetworkRequest(QUrl(api + '/' + file_id(file.id))), "DELETE", {},
            [this, files = std::move(files)](QNetworkReply &) mutable { delete_novel_files(std::move(files)); },
            true, [this] {
                const auto message = tr("Could not delete every selected novel from Drive.");
                if (oauth_.token().isEmpty()) finish(message);
                else refresh_novels(message);
            });
}
