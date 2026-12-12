#include "drive_sync_dialog.h"
#include "ui_drive_sync_dialog.h"

#include "app/desktop_io.h"
#include "core/converter.h"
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
#include <QStringDecoder>
#include <QUrlQuery>
#include <QtConcurrentRun>
#include <algorithm>

namespace {
    const QString api = QStringLiteral("https://www.googleapis.com/drive/v3/files");
    const QString upload_api = QStringLiteral("https://www.googleapis.com/upload/drive/v3/files");
    const QString fields = QStringLiteral("id,name,description,modifiedTime,sha256Checksum,size");
    const QString prefix = QStringLiteral("hanvi.novel.v1.");
    constexpr qint64 text_limit = 32 * 1024 * 1024;
    constexpr qint64 state_limit = 2 * 1024 * 1024;
    const QRegularExpression reading_name(QStringLiteral("^hanvi\\.novel\\.v1\\.state\\.([a-f0-9]{64})\\.([a-f0-9-]{36})\\.json$"));

    QByteArray hash(const QByteArray &bytes) {
        return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
    }

    QString text_name(const QString &fingerprint) { return prefix + "text." + fingerprint + ".txt"; }

    QString file_id(const QString &id) { return QString::fromLatin1(QUrl::toPercentEncoding(id)); }
}

void DriveSyncDialog::show_novels() {
    novels_open_ = true;
    versions_open_ = false;
    show();
    raise();
    activateWindow();
    refresh_controls();
    sync(Operation::Novels);
}

void DriveSyncDialog::sync_novels(Operation operation) {
    if (operation == Operation::Novels) {
        refresh_novels();
        return;
    }
    if (operation == Operation::SyncNovels) {
        if (!can_apply_()) { finish(tr("Finish the current edit before syncing recent novels.")); return; }
        emit novel_sync_requested();
        const auto device = drive_novel_device();
        if (device.isEmpty()) { finish(tr("Could not save Drive sync state.")); return; }
        ui_->status->setText(tr("Syncing recent novels…"));
        find_novel_files([this, recent = load_recent_novels(), device](const auto &files) {
            publish_novels(recent, files, device);
        });
        return;
    }
    const auto row = ui_->novel_list->currentRow();
    if (row < 0 || row >= novels_.size()) { finish(); return; }
    const auto copy = novels_.at(row);
    if (operation == Operation::OpenNovel) {
        if (!can_apply_()) { finish(tr("Finish the current edit before opening a Drive novel.")); return; }
        ui_->status->setText(tr("Downloading novel…"));
        download_novel_file(copy.reading, state_limit, [this, copy](const QByteArray &bytes) {
            const auto state = QJsonDocument::fromJson(bytes).object();
            if (state.value("title").toString().trimmed().isEmpty() || !state.value("chapters").isArray() ||
                !state.value("overrides").isArray()) { finish(tr("Invalid novel file on Drive.")); return; }
            download_novel_file(copy.text, text_limit, [this, fingerprint = copy.fingerprint, state](const QByteArray &body) {
                QStringDecoder decode(QStringDecoder::Utf8, QStringConverter::Flag::ConvertInitialBom);
                const QString text = decode(body);
                if (decode.hasError() || text.trimmed().isEmpty()) { finish(tr("Invalid novel file on Drive.")); return; }
                if (!can_apply_()) { finish(tr("Finish the current edit before opening a Drive novel.")); return; }
                finish(tr("Connected to Google Drive."));
                hide();
                emit novel_downloaded(fingerprint, text, state);
            });
        });
        return;
    }
    if (QMessageBox::question(this, tr("Delete novel from Drive?"),
            tr("This deletes this text version and all its saved reading states from Drive. Local copies stay on this device."),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) {
        finish();
        return;
    }
    find_novel_files([this, fingerprint = copy.fingerprint](const auto &files) {
        QList<NovelFile> selected;
        for (const auto &file : files) {
            if (reading_name.match(file.name).captured(1) == fingerprint) selected.append(file);
        }
        for (const auto &file : files) if (file.name == text_name(fingerprint)) selected.append(file);
        delete_novel_files(std::move(selected));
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
    request(QNetworkRequest(url), "GET", {}, [this, handler = std::move(handler), found = std::move(found)](QNetworkReply &reply) mutable {
        const auto list = QJsonDocument::fromJson(reply.readAll()).object();
        if (!list.value("files").isArray() || list.value("incompleteSearch").toBool()) {
            finish(tr("Google Drive returned an invalid file list."));
            return;
        }
        for (const auto &value : list.value("files").toArray()) {
            const auto file = value.toObject();
            const auto id = file.value("id").toString();
            if (id.isEmpty() || std::ranges::find(found, id, &NovelFile::id) != found.end()) continue;
            found.append({id, file.value("name").toString(), file.value("description").toString(),
                file.value("modifiedTime").toString(), file.value("sha256Checksum").toString().toLatin1(),
                file.value("size").toString().toLongLong()});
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

void DriveSyncDialog::refresh_novels(const QString &message) {
    find_novel_files([this, message](const auto &files) {
        const auto row = ui_->novel_list->currentRow();
        const auto selected = novels_.value(row).reading.id;
        ui_->novel_list->clear();
        novels_.clear();
        QSet<QString> seen;
        for (const auto &state : files) {
            const auto match = reading_name.match(state.name);
            if (!match.hasMatch() || seen.contains(state.name)) continue;
            const auto fingerprint = match.captured(1);
            const auto file_name = text_name(fingerprint);
            const auto text = std::ranges::find_if(files, [&](const auto &file) {
                return file.name == file_name && file.checksum == fingerprint.toLatin1();
            });
            if (text == files.end()) continue;
            seen.insert(state.name);
            const auto device = match.captured(2);
            novels_.append({fingerprint, device, *text, state});
            const auto time = QDateTime::fromString(state.modified, Qt::ISODate).toLocalTime();
            const auto title = state.title.isEmpty() ? fingerprint.left(8) : state.title.simplified().left(256);
            ui_->novel_list->addItem(QStringLiteral("%1 · %2 · %3").arg(title,
                QLocale().toString(time, QLocale::ShortFormat), device.left(8)));
            if (state.id == selected) ui_->novel_list->setCurrentRow(ui_->novel_list->count() - 1);
        }
        if (!novels_.isEmpty() && ui_->novel_list->currentRow() < 0) ui_->novel_list->setCurrentRow(0);
        ui_->status->clear();
        finish(!message.isEmpty() ? message : novels_.isEmpty() ? tr("No novels on Drive.") : QString{});
    });
}

void DriveSyncDialog::publish_novels(QList<RecentNovel> recent, const QList<NovelFile> &files, const QString &device,
                                     QSet<QString> published) {
    if (recent.isEmpty()) {
        const auto report = published.isEmpty() ? tr("No recent novel files are available to sync.")
            : tr("Synced %1 recent novel(s).").arg(published.size());
        refresh_novels(report);
        return;
    }
    const auto novel = recent.takeFirst();
    QtConcurrent::run([novel] {
        if (QFileInfo(novel.path).size() > text_limit || novel.text_signature.isEmpty()) return QString{};
        return is_cached_drive_novel(novel.path) ? read_cached_drive_novel(novel.path)
            : load_from_file(novel.path).value_or(QString{});
    }).then(this, [this, novel, recent, files, device, published](QString raw) mutable {
        if (!can_apply_()) { finish(tr("Finish the current edit before syncing recent novels.")); return; }
        auto text = is_cached_drive_novel(novel.path) ? std::move(raw) : to_qstring(normalize_text(q_to_u16(raw)));
        if (novel_text_signature(text) != novel.text_signature) text.clear();
        const auto body = text.toUtf8();
        const auto state = text.isEmpty() ? QJsonObject{} : drive_novel_reading(novel, text);
        const auto reading = QJsonDocument(state).toJson(QJsonDocument::Compact);
        const auto fingerprint = QString::fromLatin1(hash(body));
        if (body.isEmpty() || body.size() > text_limit || reading.size() > state_limit || published.contains(fingerprint)) {
            publish_novels(recent, files, device, published);
            return;
        }
        published.insert(fingerprint);
        const auto next = [this, recent, files, device, published] { publish_novels(recent, files, device, published); };
        const auto name = prefix + "state." + fingerprint + '.' + device + ".json";
        const auto title = state.value("title").toString().simplified().left(256);
        const auto source = text_name(fingerprint);
        const bool already_uploaded = std::ranges::any_of(files, [&](const auto &file) {
            return file.name == source && file.checksum == fingerprint.toLatin1();
        });
        // The list only displays complete pairs, so publishing the small state first is safe to retry.
        const auto save_text = [this, source, body, already_uploaded, next] {
            if (already_uploaded) next();
            else upload_novel_file(source, {}, body, {}, next);
        };
        const auto existing = std::ranges::find(files, name, &NovelFile::name);
        if (existing != files.end() && existing->checksum == hash(reading)) save_text();
        else upload_novel_file(name, title, reading, existing == files.end() ? QString{} : existing->id, save_text);
    }).onFailed(this, [this] { finish(tr("Could not read recent novels.")); });
}

void DriveSyncDialog::upload_novel_file(const QString &name, const QString &title, const QByteArray &bytes,
                                        const QString &existing, std::function<void()> done) {
    QUrl url(existing.isEmpty() ? upload_api : upload_api + '/' + file_id(existing));
    url.setQuery("uploadType=resumable&fields=" + fields);
    QNetworkRequest start(url);
    start.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    start.setRawHeader("X-Upload-Content-Type", "application/octet-stream");
    start.setRawHeader("X-Upload-Content-Length", QByteArray::number(bytes.size()));
    QJsonObject metadata{{"name", name}, {"description", title}};
    if (existing.isEmpty()) metadata.insert("parents", QJsonArray{"appDataFolder"});
    request(start, existing.isEmpty() ? "POST" : "PATCH", QJsonDocument(metadata).toJson(QJsonDocument::Compact),
        [this, name, bytes, done](QNetworkReply &reply) {
            const QUrl session(QString::fromLatin1(reply.rawHeader("Location")));
            if (session.scheme() != "https" || !session.host().endsWith(".googleapis.com") || !session.userInfo().isEmpty()) {
                finish(tr("Google Drive did not provide an upload URL."));
                return;
            }
            QNetworkRequest put(session);
            put.setHeader(QNetworkRequest::ContentTypeHeader, "application/octet-stream");
            auto *transfer = request(put, "PUT", bytes, [this, name, checksum = hash(bytes), done](QNetworkReply &result) {
                const auto file = QJsonDocument::fromJson(result.readAll()).object();
                if (file.value("name").toString() != name || file.value("sha256Checksum").toString().toLatin1() != checksum) {
                    finish(tr("Invalid novel file on Drive."));
                    return;
                }
                done();
            });
            connect(transfer, &QNetworkReply::uploadProgress, this, &DriveSyncDialog::update_transfer_progress);
        });
}

void DriveSyncDialog::download_novel_file(const NovelFile &file, qint64 limit, std::function<void(QByteArray)> done) {
    if (file.size <= 0 || file.size > limit) { finish(tr("Invalid novel file on Drive.")); return; }
    const QUrl url(api + '/' + file_id(file.id) + "?alt=media");
    auto *reply = request(QNetworkRequest(url), "GET", {}, [this, file, done](QNetworkReply &result) {
        auto bytes = result.readAll();
        if (bytes.size() != file.size || hash(bytes) != file.checksum) { finish(tr("Invalid novel file on Drive.")); return; }
        done(std::move(bytes));
    });
    reply->setReadBufferSize(file.size + 1);
    connect(reply, &QNetworkReply::readyRead, this, [reply, file] {
        if (reply->bytesAvailable() > file.size) reply->abort();
    });
    connect(reply, &QNetworkReply::downloadProgress, this, &DriveSyncDialog::update_transfer_progress);
}

void DriveSyncDialog::delete_novel_files(QList<NovelFile> files) {
    if (files.isEmpty()) { refresh_novels(); return; }
    const auto file = files.takeFirst();
    request(QNetworkRequest(QUrl(api + '/' + file_id(file.id))), "DELETE", {}, [this, files](QNetworkReply &) {
        delete_novel_files(files);
    }, true);
}
