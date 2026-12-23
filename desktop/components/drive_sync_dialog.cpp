#include "drive_sync_dialog.h"
#include "two_line_item_delegate.h"
#include "ui_drive_sync_dialog.h"

#include "app/app.h"
#include "app/dictionary_access.h"
#include "core/dict.h"
#include "core/drive_codec.h"

#include <QApplication>
#include <QClipboard>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QMessageBox>
#include <QNetworkReply>
#include <QSaveFile>
#include <QScopeGuard>
#include <QTemporaryFile>
#include <QUuid>
#include <QUrlQuery>
#include <QtConcurrentRun>
#include <qtkeychain/keychain.h>
#include <algorithm>
#include <utility>

namespace {
    const QString api = QStringLiteral("https://www.googleapis.com/drive/v3/files");
    const QString upload_api = QStringLiteral("https://www.googleapis.com/upload/drive/v3/files");
    const QString fields = QStringLiteral("id,name,createdTime,sha256Checksum,appProperties,size");
    const QString legacy_name = QStringLiteral("dict.db");
    const QString previous_name = QStringLiteral("dict.snapshot.db");
    // Older clients retire snapshot files on every publish. Give retained versions their own name.
    const QString file_name = QStringLiteral("dict.version.db");
    constexpr qsizetype version_limit = 5;
    const QString archive_prefix = QStringLiteral("dict.archived.");
    const QByteArray scope = "https://www.googleapis.com/auth/drive.appdata";
    const QString keyring_service = QStringLiteral("Hanvi Google Drive");

    struct DecodedSnapshot {
        QByteArray bytes;
        qint64 decompress_ms = -1;
        qint64 hash_ms = -1;
    };

    QString megabytes(qsizetype bytes) {
        return QString::number(static_cast<double>(bytes) / 1'000'000.0, 'f', 2);
    }

    QString archive_name(const QString &id) {
        return archive_prefix + id + ".db";
    }

    QByteArray hash(const QByteArray &bytes) {
        return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
    }

    QByteArray hash_file(const QString &path) {
        QFile file(path);
        QCryptographicHash fingerprint(QCryptographicHash::Sha256);
        if (!file.open(QIODevice::ReadOnly) || !fingerprint.addData(&file)) return {};
        return fingerprint.result().toHex();
    }

    QByteArray read_file(const QString &path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
    }

    bool save_file(const QString &path, const QByteArray &bytes) {
        QSaveFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
    }

    QString resolved_file_path(const QString &path) {
        const QFileInfo file(path);
        const auto canonical = file.canonicalFilePath();
        if (!canonical.isEmpty()) return canonical;
        const auto directory = file.dir().canonicalPath();
        return directory.isEmpty() ? file.absoluteFilePath() : QDir(directory).filePath(file.fileName());
    }

    QByteArray snapshot(const QString &path) {
        QTemporaryFile file(path + QStringLiteral(".snapshot.XXXXXX"));
        if (!file.open()) return {};
        file.close();
        if (!hanvi::save_db_copy(file.fileName().toStdString())) return {};
        return read_file(file.fileName());
    }

    QByteArray fingerprint(const QJsonValue &checksum) {
        const QByteArray value = checksum.toString().toLatin1().toLower();
        if (value.size() != 64 || QByteArray::fromHex(value).toHex() != value) return {};
        return value;
    }

    bool is_sqlite(const QByteArray &bytes) {
        return bytes.startsWith(QByteArrayView("SQLite format 3\0", 16));
    }
}

void DriveSyncDialog::OAuthReplyHandler::set_error(const QString &code, const QString &description) {
    error_code = code;
    if (code == QStringLiteral("invalid_request") &&
        description.contains(QStringLiteral("client_secret"), Qt::CaseInsensitive) &&
        description.contains(QStringLiteral("missing"), Qt::CaseInsensitive)) {
        error_message = tr("Google requires the Desktop client secret. Check the credentials in Google Drive Sync.");
    } else if (!code.isEmpty()) {
        error_message = tr("Google Drive authorization failed (%1). %2")
                .arg(code.left(80), description.simplified().left(240)).trimmed();
    }
}

void DriveSyncDialog::OAuthReplyHandler::networkReplyFinished(QNetworkReply *reply) {
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status >= 400) {
        // Qt may report only the HTTP status for OAuth errors. Peek so its handler can still read the reply.
        const auto body = QJsonDocument::fromJson(reply->peek(8192)).object();
        set_error(body.value("error").toString(), body.value("error_description").toString());
        if (error_message.isEmpty()) error_message = tr("Google's token endpoint returned HTTP %1.").arg(status);
    } else if (reply->error() != QNetworkReply::NoError) {
        error_message = tr("Could not reach Google's token endpoint. %1").arg(reply->errorString());
    }
    QOAuthHttpServerReplyHandler::networkReplyFinished(reply);
}

DriveSyncDialog::DriveSyncDialog(QString dictionary_path, DictionaryAccess &access, std::function<bool()> can_apply,
                                 QWidget *parent)
    : QDialog(parent), ui_(new Ui::DriveSyncDialog), path_(std::move(dictionary_path)),
      access_(access), can_apply_(std::move(can_apply)), oauth_(&network_, this),
      callback_(QHostAddress::LocalHost, 0, this) {
    ui_->setupUi(this);
    auto settings = load_drive_oauth_settings();
    if (settings.client_id.isEmpty()) {
        settings = {
            qEnvironmentVariable("HANVI_GOOGLE_DESKTOP_CLIENT_ID").trimmed(),
            qEnvironmentVariable("HANVI_GOOGLE_DESKTOP_CLIENT_SECRET").trimmed()
        };
    }
    ui_->client_id->setText(settings.client_id);
    ui_->client_secret->setText(settings.client_secret);
    oauth_.setClientIdentifier(settings.client_id);
    oauth_.setClientIdentifierSharedKey(settings.client_secret);

    network_.setTransferTimeout(120'000);
    callback_.close();
    callback_.setCallbackHost(QStringLiteral("127.0.0.1"));
    callback_.setCallbackText(tr("Google's sign-in response reached Hanvi. Return to Hanvi to check the connection."));
    oauth_.setAuthorizationUrl(QUrl("https://accounts.google.com/o/oauth2/v2/auth"));
    oauth_.setTokenUrl(QUrl("https://oauth2.googleapis.com/token"));
    oauth_.setRequestedScopeTokens({scope});
    oauth_.setPkceMethod(QOAuth2AuthorizationCodeFlow::PkceMethod::S256);
    oauth_.setReplyHandler(&callback_);
    oauth_.setModifyParametersFunction([](QAbstractOAuth::Stage stage, QMultiMap<QString, QVariant> *parameters) {
        if (stage == QAbstractOAuth::Stage::RequestingAuthorization) {
            parameters->insert("access_type", "offline");
            parameters->insert("prompt", "consent select_account");
        }
    });

    auth_timeout_.setSingleShot(true);
    auth_timeout_.setInterval(180'000);
    connect(&auth_timeout_, &QTimer::timeout, this, [this] {
        authorizing_ = false;
        callback_.close();
        finish(tr("Google Drive authorization timed out."));
    });
    connect(&oauth_, &QAbstractOAuth::authorizeWithBrowser, this, [this](const QUrl &url) {
        if (QDesktopServices::openUrl(url)) return;
        auth_timeout_.stop();
        callback_.close();
        authorizing_ = false;
        finish(tr("Could not open the browser for Google sign-in."));
    });
    connect(&oauth_, &QAbstractOAuth::granted, this, [this] {
        if (!authorizing_) return;
        authorizing_ = false;
        auth_timeout_.stop();
        callback_.close();
        const auto granted = oauth_.grantedScopeTokens();
        if (!granted.isEmpty() && !granted.contains(scope)) {
            forget_sign_in(tr("Google Drive access was not granted."));
            return;
        }
        const auto operation = std::exchange(after_authorization_, Operation::Check);
        const auto selected = std::exchange(selected_after_authorization_, std::nullopt);
        const auto connected = [this, operation, selected](bool saved) {
            ui_->session_only->setVisible(!saved);
            ui_->status->setText(tr("Connected to Google Drive."));
            busy_ = false;
            if (operation == Operation::Automatic && automatic_stage_ == AutomaticStage::Idle) {
                finish();
                if (!exiting_) sync_automatically();
            } else {
                refresh_controls();
                sync(operation, selected);
            }
        };
        if (oauth_.refreshToken().isEmpty()) connected(false);
        else store_refresh_token(oauth_.refreshToken(), connected);
    });
    connect(&oauth_, &QAbstractOAuth2::serverReportedErrorOccurred, this,
            [this](const QString &error, const QString &description, const QUrl &) {
                callback_.set_error(error, description);
            });
    connect(&oauth_, &QAbstractOAuth::requestFailed, this, [this](QAbstractOAuth::Error) {
        if (!authorizing_) return;
        authorizing_ = false;
        auth_timeout_.stop();
        callback_.close();
        const auto message = callback_.error_message.isEmpty()
                                 ? tr("Google Drive authorization failed. Reconnect and try again.")
                                 : callback_.error_message;
        if (callback_.error_code == "invalid_grant") forget_sign_in(message);
        else finish(message);
    });

    poll_.setInterval(60'000);
    connect(&poll_, &QTimer::timeout, this, &DriveSyncDialog::sync_automatically);
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state == Qt::ApplicationActive && !exiting_) sync_automatically();
    });
    connect(ui_->connect_google, &QPushButton::clicked, this, &DriveSyncDialog::connect_google);
    connect(ui_->disconnect, &QPushButton::clicked, this, [this] {
        forget_sign_in(tr("Disconnected from Google Drive."));
    });
    connect(ui_->client_id, &QLineEdit::textChanged, this, &DriveSyncDialog::refresh_controls);
    connect(ui_->client_secret, &QLineEdit::textChanged, this, &DriveSyncDialog::refresh_controls);
    connect(ui_->open_dictionary, &QPushButton::clicked, this, [this] { switch_view(View::Dictionary); });
    const auto back_to_sync = [this] { switch_view(View::Home); };
    connect(ui_->back_from_dictionary, &QPushButton::clicked, this, back_to_sync);
    connect(ui_->check_now, &QPushButton::clicked, this, [this] { sync(Operation::Check); });
    connect(ui_->publish, &QPushButton::clicked, this, [this] { sync(Operation::Publish); });
    connect(ui_->use_drive, &QPushButton::clicked, this, [this] { sync(Operation::Download); });
    connect(ui_->toggle_timings, &QPushButton::toggled, this, [this](bool open) {
        ui_->timings_panel->setVisible(open);
        if (open) refresh_timing_log();
        adjustSize();
    });
    connect(ui_->copy_timings, &QPushButton::clicked, this, [this] {
        QApplication::clipboard()->setText(ui_->timing_log->toPlainText());
    });
    connect(ui_->open_versions, &QPushButton::clicked, this, [this] {
        switch_view(View::Versions);
        sync(Operation::Versions);
    });
    connect(ui_->back_from_versions, &QPushButton::clicked, this, [this] {
        show_versions({});
        switch_view(View::Dictionary);
    });
    connect(ui_->refresh_version_list, &QPushButton::clicked, this, [this] { sync(Operation::Versions); });
    ui_->version_list->setItemDelegate(new TwoLineItemDelegate(ui_->version_list));
    connect(ui_->version_list, &QListWidget::currentRowChanged, this, &DriveSyncDialog::refresh_controls);
    connect(ui_->use_version, &QPushButton::clicked, this, [this] {
        sync(Operation::Download, versions_.value(ui_->version_list->currentRow()));
    });
    connect(ui_->download_version, &QPushButton::clicked, this, [this] {
        sync(Operation::ExportVersion, versions_.value(ui_->version_list->currentRow()));
    });
    connect(ui_->delete_selected_version, &QPushButton::clicked, this, [this] {
        sync(Operation::DeleteVersion, versions_.value(ui_->version_list->currentRow()));
    });
    connect(ui_->open_novels, &QPushButton::clicked, this, &DriveSyncDialog::show_novels);
    connect(ui_->back_from_novels, &QPushButton::clicked, this, back_to_sync);
    ui_->novel_list->setItemDelegate(new TwoLineItemDelegate(ui_->novel_list));
    connect(ui_->novel_list, &QListWidget::itemSelectionChanged, this, &DriveSyncDialog::refresh_controls);
    connect(ui_->refresh_novel_list, &QPushButton::clicked, this, [this] { sync(Operation::Novels); });
    connect(ui_->sync_novels, &QPushButton::clicked, this, [this] { sync(Operation::SyncNovels); });
    connect(ui_->resume_novel, &QPushButton::clicked, this, [this] { sync(Operation::OpenNovel); });
    connect(ui_->delete_novel, &QPushButton::clicked, this, [this] { sync(Operation::DeleteNovel); });
    connect(ui_->buttons, &QDialogButtonBox::rejected, this, &QDialog::hide);
    refresh_controls();
}

DriveSyncDialog::~DriveSyncDialog() {
    delete ui_;
}

void DriveSyncDialog::show_sync() {
    if (!busy_) switch_view(View::Home);
    show();
    raise();
    activateWindow();
}

void DriveSyncDialog::switch_view(View view) {
    if (view != view_ && (view == View::Novels || view_ == View::Novels || view_ == View::Versions))
        ui_->status->clear();
    view_ = view;
    refresh_controls();
    adjustSize();
}

void DriveSyncDialog::start() {
    if (started_) return;
    started_ = true;
    poll_.start();
    if (oauth_.clientIdentifier().isEmpty() || oauth_.clientIdentifierSharedKey().isEmpty()) return;

    busy_ = true;
    refresh_controls();
    auto *job = new QKeychain::ReadPasswordJob(keyring_service, qApp);
    job->setKey(credential_key());
    connect(job, &QKeychain::Job::finished, this, [this, job] {
        if (job->error() == QKeychain::NoError) oauth_.setRefreshToken(job->textData());
        if (job->error() != QKeychain::NoError && job->error() != QKeychain::EntryNotFound) {
            finish(tr("Could not read the system keyring. Reconnect to Google Drive."));
            return;
        }
        finish();
        if (!exiting_) sync_automatically();
    });
    job->start();
}

QString DriveSyncDialog::credential_key() const {
    return QStringLiteral("Hanvi/GoogleDrive/") + oauth_.clientIdentifier() + u'/' + QString::fromLatin1(
               hash(path_.toUtf8()));
}

void DriveSyncDialog::store_refresh_token(const QString &token, std::function<void(bool)> completed) {
    const bool removing = token.isEmpty();
    // Keyring callbacks can outlive the dialog.
    QKeychain::Job *job;
    if (removing) {
        job = new QKeychain::DeletePasswordJob(keyring_service, qApp);
    } else {
        auto *write = new QKeychain::WritePasswordJob(keyring_service, qApp);
        write->setTextData(token);
        job = write;
    }
    job->setKey(credential_key());
    connect(job, &QKeychain::Job::finished, this,
            [removing, completed = std::move(completed)](const QKeychain::Job *result) {
                completed(
                    result->error() == QKeychain::NoError || (removing && result->error() == QKeychain::EntryNotFound));
            });
    job->start();
}

void DriveSyncDialog::forget_sign_in(const QString &message) {
    oauth_.setToken({});
    oauth_.setRefreshToken({});
    declined_version_.reset();
    ui_->session_only->hide();
    if (view_ != View::Novels) view_ = View::Home;
    novels_.clear();
    ui_->novel_list->clear();
    show_versions({});
    busy_ = true;
    refresh_controls();
    store_refresh_token({}, [this, message](bool removed) {
        finish(removed ? message : message + u' ' + tr("Could not clear the saved sign-in from the system keyring."));
    });
}

void DriveSyncDialog::connect_google() {
    const DriveOAuthSettings settings{ui_->client_id->text().trimmed(), ui_->client_secret->text().trimmed()};
    if (settings.client_id.isEmpty() || settings.client_secret.isEmpty()) return;
    if (settings.client_id != oauth_.clientIdentifier() || settings.client_secret != oauth_.
        clientIdentifierSharedKey()) {
        if (!save_drive_oauth_settings(settings)) {
            finish(tr("Could not save the Google Drive credentials to Hanvi's settings."));
            return;
        }
        oauth_.setClientIdentifier(settings.client_id);
        oauth_.setClientIdentifierSharedKey(settings.client_secret);
    }
    if (!callback_.listen(QHostAddress::LocalHost, 0)) {
        finish(tr("Could not open the local Google sign-in callback."));
        return;
    }
    busy_ = authorizing_ = true;
    after_authorization_ = view_ == View::Novels ? Operation::Novels : Operation::Automatic;
    selected_after_authorization_.reset();
    callback_.error_code.clear();
    callback_.error_message.clear();
    refresh_controls();
    auth_timeout_.start();
    oauth_.setState(QUuid::createUuid().toString(QUuid::WithoutBraces));
    oauth_.grant();
}

void DriveSyncDialog::refresh_controls() {
    const bool connected = !oauth_.token().isEmpty() || !oauth_.refreshToken().isEmpty();
    const bool configured = !ui_->client_id->text().trimmed().isEmpty() && !ui_->client_secret->text().trimmed().
                            isEmpty();
    const auto row = ui_->version_list->currentRow();
    const bool version_selected = row >= 0 && row < versions_.size();
    const bool home_visible = connected && view_ == View::Home;
    const bool dictionary_visible = connected && view_ == View::Dictionary;
    const bool novels_visible = connected && view_ == View::Novels;
    const bool versions_visible = connected && view_ == View::Versions;
    QString title = tr("Google Drive Sync");
    if (view_ == View::Novels) title = tr("Drive novels");
    else if (versions_visible) title = tr("Drive versions");
    else if (dictionary_visible) title = tr("Drive dictionary");
    setWindowTitle(title);
    ui_->status->setVisible(!home_visible && (busy_ || !ui_->status->text().isEmpty()));
    ui_->credentials->setVisible(!connected);
    ui_->credentials->setEnabled(!busy_);
    ui_->connect_google->setVisible(!connected);
    ui_->connect_google->setEnabled(!busy_ && configured);
    ui_->drive_home->setVisible(home_visible);
    ui_->drive_home->setEnabled(!busy_);
    ui_->dictionary->setVisible(dictionary_visible);
    ui_->dictionary->setEnabled(!busy_);
    ui_->toggle_timings->setVisible(dictionary_visible);
    ui_->timings_panel->setVisible(dictionary_visible && ui_->toggle_timings->isChecked());
    ui_->versions->setVisible(versions_visible);
    ui_->back_from_versions->setEnabled(!busy_);
    ui_->refresh_version_list->setEnabled(!busy_);
    ui_->version_list->setEnabled(!busy_);
    const bool can_download = !busy_ && version_selected && !versions_.at(row).hash.isEmpty();
    ui_->use_version->setVisible(versions_visible);
    ui_->use_version->setEnabled(can_download && can_apply_());
    ui_->download_version->setVisible(versions_visible);
    ui_->download_version->setEnabled(can_download);
    ui_->delete_selected_version->setVisible(versions_visible);
    ui_->delete_selected_version->setEnabled(!busy_ && version_selected);
    ui_->novels->setVisible(novels_visible);
    ui_->back_from_novels->setEnabled(!busy_);
    ui_->refresh_novel_list->setEnabled(!busy_);
    ui_->novel_list->setEnabled(!busy_);
    ui_->sync_novels->setEnabled(!busy_);
    const auto selected_count = ui_->novel_list->selectedItems().size();
    ui_->resume_novel->setVisible(novels_visible);
    ui_->resume_novel->setEnabled(!busy_ && selected_count == 1);
    ui_->delete_novel->setVisible(novels_visible);
    ui_->delete_novel->setEnabled(!busy_ && selected_count > 0);
    ui_->disconnect->setVisible(home_visible);
    ui_->disconnect->setEnabled(!busy_);
}

void DriveSyncDialog::start_timing(const QString &direction, qint64 list_ms, qint64 local_ms) {
    transfer_timer_.start();
    timing_preflight_ms_ = list_ms + local_ms;
    timing_lines_ = {
        direction + QStringLiteral(" · ") + QDateTime::currentDateTime().toString(Qt::ISODate),
        QStringLiteral("List Drive versions: %1 ms").arg(list_ms),
        QStringLiteral("Read local dictionary fingerprint: %1 ms").arg(local_ms)
    };
}

void DriveSyncDialog::time_step(QString step) {
    if (!transfer_timer_.isValid()) return;
    if (!timing_step_.isEmpty()) timing_lines_.append(
        QStringLiteral("%1: %2 ms").arg(timing_step_).arg(step_timer_.elapsed()));
    timing_step_ = std::move(step);
    step_timer_.start();
    if (!timing_step_.isEmpty()) refresh_timing_log();
}

void DriveSyncDialog::finish_timing(const QString &message) {
    if (!transfer_timer_.isValid()) return;
    time_step({});
    timing_lines_.append(QStringLiteral("Total: %1 ms").arg(timing_preflight_ms_ + transfer_timer_.elapsed()));
    if (!message.isEmpty()) timing_lines_.append(message);
    timing_history_.prepend(timing_lines_.join(u'\n'));
    if (timing_history_.size() > 10) timing_history_.removeLast();
    transfer_timer_.invalidate();
    timing_lines_.clear();
    refresh_timing_log();
}

void DriveSyncDialog::refresh_timing_log() {
    if (!ui_->toggle_timings->isChecked()) return;
    auto reports = timing_history_;
    if (transfer_timer_.isValid()) {
        auto current = timing_lines_;
        if (!timing_step_.isEmpty()) current.append(QStringLiteral("In progress: %1").arg(timing_step_));
        reports.prepend(current.join(u'\n'));
    }
    ui_->timing_log->setPlainText(reports.join(QStringLiteral("\n\n")));
    ui_->copy_timings->setEnabled(!reports.isEmpty());
}

void DriveSyncDialog::finish(const QString &message, bool notify) {
    finish_timing(message);
    busy_ = false;
    ui_->transfer_progress->hide();
    const bool changed = !message.isEmpty() && message != ui_->status->text();
    if (!message.isEmpty()) ui_->status->setText(message);
    if (notify && changed) emit notice(message);
    refresh_controls();
    const auto stage = std::exchange(automatic_stage_, AutomaticStage::Idle);
    const auto expires = oauth_.expirationAt();
    if (stage == AutomaticStage::Dictionary && !oauth_.token().isEmpty() && can_apply_() &&
        (!expires.isValid() || expires > QDateTime::currentDateTime().addSecs(30))) {
        automatic_stage_ = AutomaticStage::Novels;
        sync(Operation::SyncNovels);
    } else {
        emit sync_finished();
    }
}

void DriveSyncDialog::sync_automatically() {
    if (!started_ || busy_ || !can_apply_() || (oauth_.token().isEmpty() && oauth_.refreshToken().isEmpty())) return;
    if (!exiting_ && isVisible() && (view_ == View::Versions || view_ == View::Novels)) return;
    automatic_stage_ = AutomaticStage::Dictionary;
    sync(Operation::Automatic);
}

void DriveSyncDialog::sync_on_exit() {
    if (exiting_ || !can_apply_() || (oauth_.token().isEmpty() && oauth_.refreshToken().isEmpty()) || callback_.
        isListening()) return;
    exiting_ = true;
    const QScopeGuard resume([this] { exiting_ = false; });
    QEventLoop loop;
    QTimer deadline;
    deadline.setSingleShot(true);
    connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
    connect(this, &DriveSyncDialog::sync_finished, &loop, &QEventLoop::quit);
    emit notice(tr("Syncing with Google Drive before closing…"));
    deadline.start(15'000);
    if (busy_) loop.exec(QEventLoop::ExcludeUserInputEvents);
    if (!deadline.isActive() || busy_) return;
    sync_automatically();
    if (busy_) loop.exec(QEventLoop::ExcludeUserInputEvents);
}

void DriveSyncDialog::update_transfer_progress(qint64 transferred, qint64 total) {
    ui_->transfer_progress->setRange(0, total > 0 ? 100 : 0);
    if (total > 0) {
        const auto fraction = std::clamp(static_cast<double>(transferred) / static_cast<double>(total), 0.0, 1.0);
        ui_->transfer_progress->setValue(static_cast<int>(100 * fraction));
    }
    ui_->transfer_progress->show();
}

void DriveSyncDialog::sync(Operation operation, std::optional<RemoteFile> selected) {
    if (!started_ || busy_ || (selected && selected->id.isEmpty())) return;
    if (operation == Operation::Check && (view_ == View::Versions || view_ == View::Novels) && isVisible()) return;
    if ((operation == Operation::Check || operation == Operation::Download || operation == Operation::Publish) &&
        !can_apply_())
        return;
    if (oauth_.token().isEmpty() || (oauth_.expirationAt().isValid() &&
                                     oauth_.expirationAt() <= QDateTime::currentDateTime().addSecs(30))) {
        if (oauth_.refreshToken().isEmpty()) {
            finish(tr("Google Drive access expired. Connect again."));
            return;
        }
        busy_ = authorizing_ = true;
        after_authorization_ = operation;
        selected_after_authorization_ = std::move(selected);
        callback_.error_code.clear();
        callback_.error_message.clear();
        refresh_controls();
        auth_timeout_.start();
        oauth_.refreshTokens();
        return;
    }

    busy_ = true;
    refresh_controls();
    if (operation >= Operation::Novels) {
        sync_novels(operation);
        return;
    }
    if (operation == Operation::DeleteVersion && selected) {
        delete_selected_version(*selected);
        return;
    }
    if (operation == Operation::ExportVersion && selected) {
        export_dictionary(selected);
        return;
    }
    if (operation == Operation::Versions) ui_->status->setText(tr("Loading Drive versions…"));
    QElapsedTimer listing;
    listing.start();
    find_remote([this, operation, selected, listing](const auto &files) {
        if (operation == Operation::Versions) {
            show_versions(files);
            ui_->status->clear();
            finish(files.isEmpty() ? tr("Drive has no dictionary yet. Publish this dictionary to start.") : QString{});
            return;
        }
        const auto newest = files.isEmpty() ? std::nullopt : std::optional{files.front()};
        if (selected && !files.contains(*selected)) {
            finish(tr("The Drive copy changed. Check again."));
            return;
        }
        reconcile(operation, selected ? selected : newest, selected.has_value(), selected && selected != newest,
                  listing.elapsed());
    });
}

QNetworkReply *DriveSyncDialog::request(QNetworkRequest request, const QByteArray &method, const QByteArray &body,
                                        ReplyHandler handler, bool allow_missing, std::function<void()> on_error) {
    request.setRawHeader("Authorization", "Bearer " + oauth_.token().toUtf8());
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(120'000);
    auto *reply = network_.sendCustomRequest(request, method, body);
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, handler = std::move(handler), allow_missing, on_error = std::move(on_error)] {
                reply->deleteLater();
                const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                if (!(allow_missing && status == 404) &&
                    (reply->error() != QNetworkReply::NoError || status < 200 || status >= 300)) {
                    if (status == 401) oauth_.setToken({});
                    if (on_error) on_error();
                    else
                        finish(status
                                   ? tr("Google Drive request failed (HTTP %1). Check again.").arg(status)
                                   : tr("Could not reach Google Drive. Check your connection."));
                    return;
                }
                handler(*reply);
            });
    return reply;
}

std::optional<DriveSyncDialog::RemoteFile> DriveSyncDialog::remote_file(const QJsonObject &file) {
    const auto id = file.value("id").toString();
    const auto name = file.value("name").toString();
    if (id.isEmpty() || (name != file_name && name != previous_name && name != legacy_name &&
                         name != archive_name(id)))
        return std::nullopt;
    const auto stored_hash = fingerprint(file.value("sha256Checksum"));
    const auto properties = file.value("appProperties").toObject();
    const auto sqlite_hash = fingerprint(properties.value("hanviZstdSha256")) == stored_hash
                                 ? fingerprint(properties.value("hanviSqliteSha256"))
                                 : QByteArray{};
    const auto lineage = properties.value("hanviLineage").toString();
    return RemoteFile{
        id, stored_hash, sqlite_hash, file.value("size").toString().toLongLong(),
        name, file.value("createdTime").toString(), lineage.isEmpty() ? id : lineage,
        properties.value("hanviParent").toString()
    };
}

void DriveSyncDialog::find_remote(RemoteHandler handler, std::function<void()> on_error, const QString &page,
                                  QList<RemoteFile> found) {
    QUrl url(api);
    QUrlQuery query;
    query.addQueryItem("spaces", "appDataFolder");
    query.addQueryItem(
        "q", QStringLiteral("(name = '%1' or name = '%2' or name = '%3' or name contains '%4') and trashed = false")
        .arg(file_name, previous_name, legacy_name, archive_prefix));
    query.addQueryItem("fields", QStringLiteral("nextPageToken,incompleteSearch,files(%1)").arg(fields));
    query.addQueryItem("pageSize", "100");
    if (!page.isEmpty()) query.addQueryItem("pageToken", page);
    url.setQuery(query);
    request(QNetworkRequest(url), "GET", {}, [this, handler = std::move(handler), on_error, found = std::move(found)]
            (QNetworkReply &reply) mutable {
                const auto result = QJsonDocument::fromJson(reply.readAll()).object();
                if (result.value("incompleteSearch").toBool() || !result.value("files").isArray()) {
                    if (on_error) on_error();
                    else finish(tr("Google Drive returned an invalid file list."));
                    return;
                }
                for (const auto &value: result.value("files").toArray()) {
                    const auto file = remote_file(value.toObject());
                    if (file && std::ranges::find(found, file->id, &RemoteFile::id) == found.end()) found.append(*file);
                }
                const auto next = result.value("nextPageToken").toString();
                if (!next.isEmpty()) {
                    find_remote(std::move(handler), on_error, next, std::move(found));
                    return;
                }
                std::ranges::sort(found, [](const auto &a, const auto &b) {
                    const auto a_time = QDateTime::fromString(a.created, Qt::ISODate);
                    const auto b_time = QDateTime::fromString(b.created, Qt::ISODate);
                    return a_time != b_time ? a_time > b_time : a.id < b.id;
                });
                handler(found);
            }, false, on_error);
}

void DriveSyncDialog::show_versions(const QList<RemoteFile> &files) {
    const auto selected = versions_.value(ui_->version_list->currentRow()).id;
    versions_ = files;
    ui_->version_list->clear();
    const QLocale locale;
    int selected_row = 0;
    for (const auto &version: versions_) {
        const auto created = QDateTime::fromString(version.created, Qt::ISODate).toLocalTime();
        const auto title = created.isValid() ? locale.toString(created, QLocale::ShortFormat) : tr("Unknown date");
        QStringList details;
        const int row = ui_->version_list->count();
        if (row == 0) details.append(tr("Newest"));
        if (version.size > 0) details.append(locale.formattedDataSize(version.size, 1, QLocale::DataSizeSIFormat));
        auto *item = new QListWidgetItem(title, ui_->version_list);
        item->setData(Qt::AccessibleDescriptionRole, details.join(QStringLiteral(" · ")));
        if (created.isValid()) item->setToolTip(locale.toString(created, QLocale::LongFormat));
        if (version.id == selected) selected_row = row;
    }
    if (!versions_.isEmpty()) ui_->version_list->setCurrentRow(selected_row);
}

void DriveSyncDialog::delete_selected_version(RemoteFile file) {
    if (QMessageBox::question(this, tr("Delete Drive version?"),
                              tr("This permanently deletes the selected version from Google Drive."),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) {
        finish();
        return;
    }
    delete_version(file, [this, id = file.id] {
        auto remaining = versions_;
        remaining.removeIf([&](const auto &version) { return version.id == id; });
        show_versions(remaining);
        finish(tr("Drive version deleted."));
    });
}

void DriveSyncDialog::delete_version(const RemoteFile &file, std::function<void()> done,
                                     std::function<void()> on_error) {
    const QUrl url(api + u'/' + QString::fromLatin1(QUrl::toPercentEncoding(file.id)));
    const QUrl metadata(url.toString() + "?fields=" + fields);
    request(QNetworkRequest(metadata), "GET", {}, [this, file, url, done, on_error](QNetworkReply &reply) {
        if (reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 404) {
            done();
            return;
        }
        const auto current = remote_file(QJsonDocument::fromJson(reply.readAll()).object());
        if (current != file) {
            if (on_error) on_error();
            else finish(tr("The Drive copy changed. Check again."));
            return;
        }
        request(QNetworkRequest(url), "DELETE", {}, [done](QNetworkReply &) { done(); }, true, on_error);
    }, true, on_error);
}

void DriveSyncDialog::prune_versions(QList<RemoteFile> expired, std::function<void()> done,
                                     std::function<void()> on_error) {
    if (expired.isEmpty()) {
        done();
        return;
    }
    const auto oldest = expired.takeLast();
    delete_version(oldest, [this, expired = std::move(expired), done, on_error] {
        prune_versions(expired, done, on_error);
    }, on_error);
}

void DriveSyncDialog::reconcile(Operation operation, const std::optional<RemoteFile> &remote,
                                bool selected, bool older_version, qint64 list_ms) {
    if (!can_apply_()) {
        finish();
        return;
    }
    const auto baseline = QJsonDocument::fromJson(read_file(path_ + ".drive.json")).object();
    const auto old_id = baseline.value("id").toString();
    const bool same_file = remote && remote->lineage == baseline.value("lineage").toString(old_id);
    const bool at_baseline = same_file && remote->id == old_id &&
                             remote->content_hash() == baseline.value("remote").toString().toLatin1();
    const bool automatic = operation == Operation::Automatic;
    const bool first_publish = automatic && !remote && old_id.isEmpty();
    if (operation != Operation::Publish && !remote && !first_publish) {
        finish(tr("Drive has no dictionary yet. Publish this dictionary to start."));
        return;
    }
    const auto baseline_date = QDateTime::fromString(baseline.value("created").toString(), Qt::ISODate);
    const auto remote_date = remote ? QDateTime::fromString(remote->created, Qt::ISODate) : QDateTime{};
    if ((operation == Operation::Check && at_baseline) ||
        (automatic && baseline_date.isValid() && remote_date.isValid() && remote_date < baseline_date)) {
        finish(tr("The Drive dictionary is unchanged."));
        return;
    }
    if (operation != Operation::Publish && remote && remote->hash.isEmpty()) {
        finish(tr("Google Drive did not return the dictionary checksum. Check again."));
        return;
    }
    QElapsedTimer fingerprint;
    fingerprint.start();
    const auto local = hash_file(path_);
    const auto local_ms = fingerprint.elapsed();
    if (local.isEmpty()) {
        finish(tr("Could not read the local dictionary."));
        return;
    }
    const bool local_changed = local != baseline.value("local").toString().toLatin1();
    if (automatic && at_baseline && (!local_changed || baseline.value("olderVersion").toBool())) {
        finish(tr("The Drive dictionary is unchanged."));
        return;
    }
    if (operation != Operation::Publish && remote && remote->content_hash() == local) {
        finish(remember(*remote, local, older_version)
                   ? tr("Both copies match.")
                   : tr("Could not save Drive sync state."));
        return;
    }
    if (operation == Operation::Publish || first_publish || (automatic && at_baseline)) {
        start_timing(QStringLiteral("Upload"), list_ms, local_ms);
        ui_->status->setText(tr("Preparing the dictionary for upload…"));
        publish(local, remote, old_id);
        return;
    }
    if (exiting_ || (automatic && (declined_version_ == remote ||
                                   QApplication::applicationState() != Qt::ApplicationActive))) {
        finish(tr("Drive has a different dictionary. Open Google Drive Sync to choose a copy."), true);
        return;
    }
    {
        QMessageBox prompt(QMessageBox::Question, tr("Replace the local dictionary?"),
                           tr("This will overwrite the local dictionary with the selected Drive copy."),
                           QMessageBox::Cancel, isVisible() ? this : parentWidget());
        prompt.setInformativeText(tr("Would you like to export your local dictionary first?"));
        auto *export_button = prompt.addButton(tr("Export local copy…"), QMessageBox::ActionRole);
        auto *replace_button = prompt.addButton(tr("Replace local copy"), QMessageBox::DestructiveRole);
        prompt.setDefaultButton(QMessageBox::Cancel);
        prompt.exec();
        if (prompt.clickedButton() == export_button) {
            export_dictionary(std::nullopt, local);
            return;
        }
        if (prompt.clickedButton() != replace_button) {
            declined_version_ = remote;
            finish();
            return;
        }
    }

    start_timing(QStringLiteral("Download"), list_ms, local_ms);
    ui_->status->setText(tr("Downloading the Drive dictionary…"));
    download(*remote, [this, local, remote, selected](const QByteArray &bytes) {
        time_step(QStringLiteral("Recheck Drive versions"));
        find_remote([this, remote, local, bytes, selected](const auto &files) {
            const bool still_newest = !files.isEmpty() && files.front() == *remote;
            if (selected ? !files.contains(*remote) : !still_newest)
                finish(tr("The Drive copy changed. Check again."));
            else {
                if (selected && !still_newest) declined_version_ = files.front();
                apply(*remote, local, bytes, selected && !still_newest);
            }
        });
    });
}

void DriveSyncDialog::export_dictionary(const std::optional<RemoteFile> &remote, const QByteArray &local_hash) {
    const auto name = remote ? QStringLiteral("dict.drive.db") : QStringLiteral("dict.local.db");
    const auto destination = QFileDialog::getSaveFileName(this, tr("Export Dictionary"), QDir::home().filePath(name),
                                                          tr("SQLite dictionaries (*.db)"));
    if (destination.isEmpty()) {
        finish();
        return;
    }
    const auto target = resolved_file_path(destination);
#ifdef Q_OS_WIN
    constexpr auto path_case = Qt::CaseInsensitive;
#else
    constexpr auto path_case = Qt::CaseSensitive;
#endif
    if (target.compare(resolved_file_path(path_), path_case) == 0 ||
        target.compare(resolved_file_path(path_ + ".drive.json"), path_case) == 0) {
        finish(tr("Choose a different path for the export."));
        return;
    }
    const auto save = [this, destination](const QByteArray &bytes) {
        if (bytes.isEmpty() || !save_file(destination, bytes)) {
            finish(tr("Could not export the dictionary."));
            return;
        }
        finish(tr("Dictionary exported to %1.").arg(QDir::toNativeSeparators(destination)));
    };
    if (remote) {
        ui_->status->setText(tr("Downloading the Drive dictionary for export…"));
        download(*remote, save);
    } else if (hash_file(path_) == local_hash) {
        save(snapshot(path_));
    } else {
        finish(tr("The local dictionary changed. Check again."));
    }
}

void DriveSyncDialog::download(const RemoteFile &remote, std::function<void(const QByteArray &)> handler) {
    const QUrl url(api + u'/' + QString::fromLatin1(QUrl::toPercentEncoding(remote.id)) + QStringLiteral("?alt=media"));
    time_step(QStringLiteral("Download file from Drive"));
    update_transfer_progress(0, remote.size);
    auto *transfer = request(QNetworkRequest(url), "GET", {},
                             [this, remote, handler = std::move(handler)](QNetworkReply &reply) {
                                 ui_->transfer_progress->hide();
                                 ui_->status->setText(tr("Verifying the Drive dictionary…"));
                                 time_step(QStringLiteral("Read downloaded bytes and verify checksum"));
                                 const auto bytes = reply.readAll();
                                 if (transfer_timer_.isValid())
                                     timing_lines_.append(
                                         QStringLiteral("Drive file: %1 MB").arg(megabytes(bytes.size())));
                                 if (hash(bytes) != remote.hash) {
                                     finish(tr("The Drive copy changed during the download. Check again."));
                                     return;
                                 }
                                 time_step(QStringLiteral("Decode and verify SQLite (worker total)"));
                                 QtConcurrent::run([bytes, sqlite_hash = remote.sqlite_hash] {
                                     if (sqlite_hash.isEmpty() && is_sqlite(bytes)) return DecodedSnapshot{bytes};
                                     QElapsedTimer timer;
                                     timer.start();
                                     auto sqlite = QByteArray::fromStdString(hanvi::decompress_drive_snapshot(bytes));
                                     const auto decompress_ms = timer.restart();
                                     const bool valid = is_sqlite(sqlite) && hash(sqlite) == sqlite_hash;
                                     return DecodedSnapshot{
                                         valid ? std::move(sqlite) : QByteArray{}, decompress_ms, timer.elapsed()
                                     };
                                 }).then(this, [this, handler](const DecodedSnapshot &decoded) {
                                     time_step({});
                                     if (transfer_timer_.isValid() && decoded.decompress_ms >= 0) {
                                         timing_lines_.append(
                                             QStringLiteral("  zstd decompression: %1 ms").arg(decoded.decompress_ms));
                                         timing_lines_.append(
                                             QStringLiteral("  Verify SQLite checksum: %1 ms").arg(decoded.hash_ms));
                                     }
                                     if (decoded.bytes.isEmpty()) finish(tr("Could not verify the Drive dictionary."));
                                     else handler(decoded.bytes);
                                 }).onFailed(this, [this] { finish(tr("Could not unpack the Drive dictionary.")); });
                             });
    connect(transfer, &QNetworkReply::downloadProgress, this,
            [this, size = remote.size](qint64 received, qint64 total) {
                update_transfer_progress(received, size > 0 ? size : total);
            });
}

void DriveSyncDialog::publish(const QByteArray &local_hash, const std::optional<RemoteFile> &expected,
                              const QString &parent_id) {
    time_step(QStringLiteral("Recheck local dictionary fingerprint"));
    if (!can_apply_() || hash_file(path_) != local_hash) {
        finish(tr("The local dictionary changed. Check again."));
        return;
    }
    time_step(QStringLiteral("Create SQLite snapshot"));
    const auto bytes = snapshot(path_);
    if (bytes.isEmpty()) {
        finish(tr("Could not copy the local dictionary."));
        return;
    }
    timing_lines_.append(QStringLiteral("SQLite snapshot: %1 MB").arg(megabytes(bytes.size())));
    time_step(QStringLiteral("Compress and hash snapshot (worker total)"));
    QtConcurrent::run([bytes] {
        QElapsedTimer timer;
        timer.start();
        const auto encoded = QByteArray::fromStdString(hanvi::compress_drive_snapshot(bytes));
        const auto compress_ms = timer.restart();
        if (encoded.isEmpty()) return UploadSnapshot{{}, {}, {}, compress_ms};
        return UploadSnapshot{encoded, hash(encoded), hash(bytes), compress_ms, timer.elapsed()};
    }).then(this, [this, local_hash, expected, parent_id](const UploadSnapshot &encoded) {
        time_step({});
        timing_lines_.append(QStringLiteral("  zstd compression: %1 ms").arg(encoded.compress_ms));
        if (encoded.bytes.isEmpty()) {
            finish(tr("Could not compress the local dictionary."));
            return;
        }
        timing_lines_.append(QStringLiteral("  Hash compressed file and SQLite snapshot: %1 ms").arg(encoded.hash_ms));
        timing_lines_.append(QStringLiteral("Drive file: %1 MB").arg(megabytes(encoded.bytes.size())));
        time_step(QStringLiteral("Recheck local dictionary fingerprint"));
        if (!can_apply_() || hash_file(path_) != local_hash) {
            finish(tr("The local dictionary changed. Check again."));
            return;
        }
        upload_snapshot(local_hash, expected, parent_id, encoded);
    }).onFailed(this, [this] { finish(tr("Could not compress the local dictionary.")); });
}

void DriveSyncDialog::upload_snapshot(const QByteArray &local_hash, const std::optional<RemoteFile> &expected,
                                      const QString &parent_id, const UploadSnapshot &snapshot) {
    time_step(QStringLiteral("Recheck Drive versions"));
    find_remote([this, local_hash, snapshot, expected, parent_id](const auto &files) {
        const auto current = files.isEmpty() ? std::nullopt : std::optional{files.front()};
        if (current != expected) {
            finish(tr("The Drive copy changed. Check again."));
            return;
        }
        QUrl url(upload_api);
        QUrlQuery query;
        query.addQueryItem("uploadType", "resumable");
        query.addQueryItem("fields", fields);
        url.setQuery(query);
        QNetworkRequest init(url);
        init.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        init.setRawHeader("X-Upload-Content-Type", "application/octet-stream");
        init.setRawHeader("X-Upload-Content-Length", QByteArray::number(snapshot.bytes.size()));
        QJsonObject metadata{{"name", file_name}, {"parents", QJsonArray{"appDataFolder"}}};
        QJsonObject properties{
            {"hanviZstdSha256", QString::fromLatin1(snapshot.hash)},
            {"hanviSqliteSha256", QString::fromLatin1(snapshot.sqlite_hash)},
            {"hanviLineage", expected ? expected->lineage : QUuid::createUuid().toString(QUuid::WithoutBraces)},
        };
        if (std::ranges::find(files, parent_id, &RemoteFile::id) != files.end())
            properties.insert(
                "hanviParent", parent_id);
        metadata.insert("appProperties", properties);
        time_step(QStringLiteral("Start resumable upload"));
        request(init, "POST", QJsonDocument(metadata).toJson(QJsonDocument::Compact),
                [this, local_hash, snapshot, files](QNetworkReply &reply) {
                    const QUrl session(QString::fromLatin1(reply.rawHeader("Location")));
                    if (session.scheme() != "https" || !session.host().endsWith(QStringLiteral(".googleapis.com"))) {
                        finish(tr("Google Drive did not provide an upload URL."));
                        return;
                    }
                    QNetworkRequest upload(session);
                    upload.setHeader(QNetworkRequest::ContentTypeHeader, "application/octet-stream");
                    ui_->status->setText(tr("Uploading the dictionary to Drive…"));
                    update_transfer_progress(0, snapshot.bytes.size());
                    time_step(QStringLiteral("Upload compressed file to Drive"));
                    auto *transfer = request(upload, "PUT", snapshot.bytes,
                                             [this, local_hash, files, wire_hash = snapshot.hash, sqlite_hash = snapshot
                                                 .sqlite_hash](QNetworkReply &result) {
                                                 time_step(QStringLiteral("Verify upload and save sync state"));
                                                 const auto published = remote_file(
                                                     QJsonDocument::fromJson(result.readAll()).object());
                                                 if (!published || published->name != file_name || published->hash !=
                                                     wire_hash ||
                                                     published->sqlite_hash != sqlite_hash ||
                                                     std::ranges::find(files, published->id, &RemoteFile::id) != files.
                                                     end()) {
                                                     finish(tr(
                                                         "Could not verify the uploaded dictionary. Check Drive again."));
                                                     return;
                                                 }
                                                 const bool saved = remember(*published, local_hash);
                                                 const auto completed = [this, saved] {
                                                     finish(saved
                                                                ? tr("Published the local dictionary to Drive.")
                                                                : tr(
                                                                    "Published, but could not save Drive sync state."));
                                                 };
                                                 const auto cleanup_failed = [this] {
                                                     finish(tr(
                                                         "Published to Drive. Old versions could not all be deleted."));
                                                 };
                                                 time_step(QStringLiteral("Check and prune Drive versions"));
                                                 find_remote(
                                                     [this, published, files, completed, cleanup_failed](
                                                         const auto &latest) {
                                                         if (latest.size() <= version_limit) {
                                                             completed();
                                                             return;
                                                         }
                                                         // Retire only previously observed copies after Drive lists the new one among the five to keep.
                                                         const auto kept = latest.sliced(0, version_limit);
                                                         if (!kept.contains(*published)) {
                                                             cleanup_failed();
                                                             return;
                                                         }
                                                         auto expired = latest.sliced(version_limit);
                                                         const bool pending = expired.removeIf(
                                                                                  [&](const auto &version) {
                                                                                      return !files.contains(version);
                                                                                  }) > 0;
                                                         prune_versions(
                                                             std::move(expired),
                                                             pending
                                                                 ? std::function<void()>(cleanup_failed)
                                                                 : completed,
                                                             cleanup_failed);
                                                     }, cleanup_failed);
                                             });
                    connect(transfer, &QNetworkReply::uploadProgress, this, &DriveSyncDialog::update_transfer_progress);
                });
    });
}

void DriveSyncDialog::apply(const RemoteFile &remote, const QByteArray &local_hash, const QByteArray &bytes,
                            bool older_version) {
    timing_lines_.append(QStringLiteral("SQLite snapshot: %1 MB").arg(megabytes(bytes.size())));
    time_step(QStringLiteral("Lock and recheck local dictionary"));
    if (!can_apply_()) {
        finish(tr("A Drive dictionary is available. Finish the current edit, then check again."));
        return;
    }
    if (!access_.try_replace()) {
        finish(tr("Close the other Hanvi instance before replacing the local dictionary."), true);
        return;
    }
    const QScopeGuard ready([this] { access_.end_replace(); });
    if (hash_file(path_) != local_hash) {
        finish(tr("The local dictionary changed. Check again."));
        return;
    }

    time_step(QStringLiteral("Stage and validate SQLite (quick_check)"));
    QTemporaryFile validate(path_ + QStringLiteral(".download.XXXXXX"));
    if (!validate.open() || validate.write(bytes) != bytes.size() || !validate.flush()) {
        finish(tr("Could not stage the Drive dictionary."));
        return;
    }
    validate.close();
    if (!hanvi::is_dictionary_db(validate.fileName().toStdString())) {
        finish(tr("The Drive file is not a valid Hanvi dictionary."));
        return;
    }
    // Keep the previous database in memory until the replacement has reopened.
    time_step(QStringLiteral("Back up the open dictionary in memory"));
    const auto previous = snapshot(path_);
    if (previous.isEmpty()) {
        finish(tr("Could not prepare the dictionary replacement."));
        return;
    }

    time_step(QStringLiteral("Replace dictionary on disk"));
    QSaveFile replacement(path_);
    if (!replacement.open(QIODevice::WriteOnly) || replacement.write(bytes) != bytes.size()) {
        finish(tr("Could not stage the replacement dictionary."));
        return;
    }
    emit dictionary_about_to_change();
    if (!hanvi::close_db()) {
        finish(tr("The local dictionary is busy. Check again."));
        return;
    }
    const auto path = path_.toStdString();
    if (!replacement.commit()) {
        hanvi::init_db(path);
        finish(tr("Could not replace the dictionary file. Check whether another process has it open."));
        return;
    }
    time_step(QStringLiteral("Reopen SQLite and rebuild dictionaries"));
    if (!hanvi::init_db(path)) {
        const bool restored = save_file(path_, previous) && hanvi::init_db(path);
        finish(restored
                   ? tr("Could not open the Drive dictionary. Restored the local dictionary.")
                   : tr("Could not reopen the Drive dictionary or restore the local file."), true);
        return;
    }
    emit dictionary_changed();
    time_step(QStringLiteral("Fingerprint reopened dictionary and save sync state"));
    finish(remember(remote, hash_file(path_), older_version)
               ? tr("Loaded the Drive dictionary.")
               : tr("Loaded the dictionary, but could not save Drive sync state."), true);
}

bool DriveSyncDialog::remember(const RemoteFile &remote, const QByteArray &local_hash, bool older_version) {
    if (local_hash.isEmpty()) return false;
    return save_file(path_ + ".drive.json", QJsonDocument(QJsonObject{
                         {"id", remote.id}, {"lineage", remote.lineage},
                         {"created", remote.created},
                         {"remote", QString::fromLatin1(remote.content_hash())},
                         {"local", QString::fromLatin1(local_hash)},
                         {"olderVersion", older_version}
                     }).toJson(QJsonDocument::Compact));
}
