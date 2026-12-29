#include "update_dialog.h"
#include "ui_update_dialog.h"
#include "app/update_install.h"

#include <QCryptographicHash>
#include <QDir>
#include <QEventLoopLocker>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QNetworkReply>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtConcurrentRun>
#ifdef HANVI_VERIFY_UPDATES
#include <monocypher-ed25519.h>
#endif

namespace {
    constexpr qint64 installed_build = HANVI_BUILD_NUMBER;
    constexpr qsizetype manifest_limit = 16 * 1024;
    const QUrl manifest_url{QStringLiteral("https://github.com/masceron/Hanvi/releases/download/nightly/update.json")};

    bool is_https_download_url(const QUrl &url) {
        return url.isValid() && url.scheme() == "https" && !url.host().isEmpty() &&
               !url.authority(QUrl::FullyEncoded).contains(u'@');
    }

    QByteArray authenticated_manifest(const QByteArray &bytes) {
#ifdef HANVI_VERIFY_UPDATES
        const auto envelope = QJsonDocument::fromJson(bytes).object();
        const auto decode = [](const QString &value) {
            return QByteArray::fromBase64Encoding(value.toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
        };
        const auto manifest = decode(envelope.value("manifest").toString());
        const auto signature = decode(envelope.value("signature").toString());
        const auto key = QByteArray::fromHex(HANVI_UPDATE_PUBLIC_KEY);
        if (manifest && signature && signature.decoded.size() == 64 && key.size() == 32 &&
            crypto_ed25519_check(reinterpret_cast<const uint8_t *>(signature.decoded.constData()),
                                 reinterpret_cast<const uint8_t *>(key.constData()),
                                 reinterpret_cast<const uint8_t *>(manifest.decoded.constData()),
                                 static_cast<size_t>(manifest.decoded.size())) == 0)
            return manifest.decoded;
#else
        Q_UNUSED(bytes);
#endif
        return {};
    }

    QString platform_archive() {
#if defined(Q_PROCESSOR_X86_64) && defined(Q_OS_WIN)
        return QStringLiteral("Hanvi-windows-x64.7z");
#elif defined(Q_PROCESSOR_X86_64) && defined(Q_OS_LINUX)
        return QStringLiteral("Hanvi-linux-x64.7z");
#else
        return {};
#endif
    }

    QString archive_tool() {
#ifdef Q_OS_WIN
        return QDir(qEnvironmentVariable("SystemRoot")).filePath("System32/tar.exe");
#else
        return QStandardPaths::findExecutable("tar", {"/usr/bin", "/bin"});
#endif
    }

    QString portable_executable() {
#ifdef Q_OS_WIN
        return QStringLiteral("Hanvi.exe");
#else
        return QStringLiteral("Hanvi");
#endif
    }

    struct ArchiveDownload {
        explicit ArchiveDownload(const QString &path) : file(path) {
        }

        QSaveFile file;
        QCryptographicHash hash{QCryptographicHash::Sha256};
        qint64 received = 0;
        QString error;
    };
}

UpdateDialog::UpdateDialog(QWidget *parent) : QDialog(parent), ui_(new Ui::UpdateDialog) {
    ui_->setupUi(this);
    const QString commit = QString::fromLatin1(HANVI_BUILD_COMMIT).left(7);
    ui_->installed->setText(installed_build > 0
                                ? tr("Installed build %1 (%2)").arg(installed_build).arg(commit)
                                : tr("Installed build: local build"));
    connect(ui_->download, &QPushButton::clicked, this, &UpdateDialog::download);
    connect(ui_->install, &QPushButton::clicked, this, &UpdateDialog::install);
    connect(ui_->buttons, &QDialogButtonBox::rejected, this, &QDialog::hide);
}

UpdateDialog::~UpdateDialog() {
    delete ui_;
}

std::optional<UpdateDialog::Update> UpdateDialog::read_manifest(const QByteArray &bytes) {
    if (bytes.size() > manifest_limit) return std::nullopt;
    const auto manifest = QJsonDocument::fromJson(authenticated_manifest(bytes)).object();
    const auto build = manifest.value("build").toInteger();
    const auto commit = manifest.value("commit").toString();
    const auto assets = manifest.value("assets").toObject();
    const auto asset = [&assets](const QString &filename) -> std::optional<Asset> {
        const auto data = assets.value(filename).toObject();
        const QUrl url(data.value("url").toString(), QUrl::StrictMode);
        const auto size = data.value("size").toInteger();
        const auto sha256 = data.value("sha256").toString().toLatin1();
        if (!is_https_download_url(url) || size <= 0 || sha256.size() != 64 ||
            QByteArray::fromHex(sha256).toHex() != sha256)
            return std::nullopt;
        return Asset{url, sha256, size};
    };
    const auto filename = platform_archive();
    const auto archive = asset(filename);
    static const QRegularExpression commit_pattern(QStringLiteral("^[0-9a-f]{40}$"));
    if (build <= 0 || !commit_pattern.match(commit).hasMatch() || !archive) return std::nullopt;
    return Update{build, commit, *archive, asset(filename.chopped(3) + "-update.tar.zst")};
}

QNetworkReply *UpdateDialog::get(const QUrl &url, const int timeout) {
    QNetworkRequest request(url);
    request.setRawHeader("Cache-Control", "no-cache");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::UserVerifiedRedirectPolicy);
    request.setMaximumRedirectsAllowed(5);
    request.setTransferTimeout(timeout);
    auto *reply = network_.get(request);
    connect(reply, &QNetworkReply::redirected, this, [reply](const QUrl &target) {
        if (is_https_download_url(reply->url().resolved(target))) {
            emit reply->redirectAllowed();
        } else {
            reply->abort();
        }
    });
    return reply;
}

void UpdateDialog::set_busy(const bool busy) {
    busy_ = busy;
    ui_->download->setEnabled(!busy && update_.has_value());
    ui_->install->setEnabled(!busy && update_ && update_->installer);
    if (!busy) ui_->transfer_progress->hide();
}

void UpdateDialog::check(const bool interactive) {
    if (interactive) {
        show();
        raise();
        activateWindow();
    } else if (installed_build == 0) {
        return;
    }
#ifndef HANVI_VERIFY_UPDATES
    if (interactive) ui_->status->setText(tr("This build has no trusted update signing key."));
    return;
#endif
    if (busy_) return;
    if (platform_archive().isEmpty()) {
        ui_->status->setText(tr("The nightly release has no archive for this platform."));
        return;
    }

    set_busy(true);
    ui_->status->setText(tr("Checking for updates…"));
    auto *reply = get(manifest_url, 15'000);
    connect(reply, &QIODevice::readyRead, this, [reply] {
        if (reply->bytesAvailable() > manifest_limit) reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        QString message;
        const bool was_available = update_.has_value();
        update_.reset();
        if (status == 404) {
            message = tr("The nightly release has no update information yet.");
        } else if (status != 200 || reply->error() != QNetworkReply::NoError) {
            message = tr("Could not check for updates. Try again later.");
        } else if (const auto latest = read_manifest(reply->readAll()); !latest) {
            message = tr("The update manifest could not be authenticated.");
        } else if (latest->build <= installed_build) {
            message = tr("Hanvi is up to date.");
        } else {
            update_ = latest;
            message = tr("Build %1 (%2) is available.").arg(latest->build).arg(latest->commit.left(7));
        }
        ui_->status->setText(message);
        set_busy(false);
        if (was_available != update_.has_value()) emit availability_changed(update_.has_value());
    });
}

void UpdateDialog::download() {
    if (busy_ || !update_) return;
    const auto update = *update_;
    const auto name = QFileInfo(platform_archive()).completeBaseName() + QStringLiteral("-build-%1.7z").
                      arg(update.build);
    const auto downloads = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    set_busy(true);
    QFileDialog picker(this, tr("Save Hanvi Update"), QDir(downloads).filePath(name), tr("7-Zip archives (*.7z)"));
    picker.setAcceptMode(QFileDialog::AcceptSave);
    picker.setDefaultSuffix("7z");
    if (!picker.exec()) {
        set_busy(false);
        return;
    }
    const auto path = picker.selectedFiles().value(0);
    if (!path.endsWith(".7z", Qt::CaseInsensitive) || QFileInfo(path).isSymLink()) {
        ui_->status->setText(tr("Choose a regular .7z file for the update archive."));
        set_busy(false);
        return;
    }
    save_archive(update.archive, update.build, path);
}

void UpdateDialog::install() {
    if (busy_ || !update_ || !update_->installer) return;
    if (!QFileInfo(archive_tool()).isExecutable()) {
        ui_->status->setText(
            tr("Hanvi needs the system tar tool to unpack the update. You can save the archive instead."));
        return;
    }
    const auto install_dir = QDir(QCoreApplication::applicationDirPath()).canonicalPath();
    if (install_dir.isEmpty() || !QFileInfo(QDir(install_dir).filePath(portable_executable())).isExecutable() ||
        QFileInfo(QCoreApplication::applicationFilePath()).fileName().compare(
            portable_executable(), Qt::CaseInsensitive) != 0) {
        ui_->status->setText(tr("Could not locate the portable Hanvi executable for installation."));
        return;
    }
    const auto stage = std::make_shared<QTemporaryDir>(QDir(install_dir).filePath(".hanvi-update-XXXXXX"));
    if (!stage->isValid()) {
        ui_->status->setText(tr("Could not prepare the update in the Hanvi folder. Check its write permissions."));
        return;
    }
    set_busy(true);
    const auto build = update_->build;
    const auto archive = stage->filePath("update.tar.zst");
    save_archive(*update_->installer, build, archive, [this, stage, archive, build] {
        prepare_archive(stage, archive, build);
    });
}

void UpdateDialog::prepare_archive(const std::shared_ptr<QTemporaryDir> &stage, const QString &archive, qint64 build) {
    ui_->transfer_progress->hide();
    ui_->status->setText(tr("Decompressing the verified update…"));
    const auto tar = stage->filePath("update.tar");
    const auto failed = [this] {
        ui_->status->setText(tr("Could not decompress the update. Check available disk space and try again."));
        set_busy(false);
    };
    QtConcurrent::run([stage, archive] {
        return decompress_update_archive(archive, stage->filePath("update.tar"));
    }).then(this, [this, stage, tar, build, failed](const bool ready) {
        if (ready) unpack(stage, tar, build);
        else failed();
    }).onFailed(this, failed);
}

void UpdateDialog::unpack(const std::shared_ptr<QTemporaryDir> &stage, const QString &archive, qint64 build) {
    ui_->transfer_progress->hide();
    ui_->status->setText(tr("Unpacking the verified update…"));
    auto *process = new QProcess(this);
    process->setStandardOutputFile(QProcess::nullDevice());
    process->setStandardErrorFile(QProcess::nullDevice());
    connect(process, &QProcess::errorOccurred, this, [this, process](const QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        process->deleteLater();
        ui_->status->setText(tr("Could not start the system tar tool."));
        set_busy(false);
    });
    connect(process, &QProcess::finished, this, [this, process, stage, build](const int code, const QProcess::ExitStatus status) {
        process->deleteLater();
        if (code != 0 || status != QProcess::NormalExit) {
            ui_->status->setText(tr("Could not unpack the verified update."));
            set_busy(false);
            return;
        }
        start_installer(stage, build);
    });
    process->start(archive_tool(), {"-xf", archive, "-C", stage->path()});
}

void UpdateDialog::start_installer(const std::shared_ptr<QTemporaryDir> &stage, const qint64 build) {
    const QDir staging(stage->path());
    const QFileInfo executable(staging.filePath(QStringLiteral("Hanvi/") + portable_executable()));
    if (!executable.isExecutable() || executable.isSymLink() || executable.dir().canonicalPath() != staging.
        filePath("Hanvi")) {
        ui_->status->setText(tr("The update package has no Hanvi executable."));
        set_busy(false);
        return;
    }
    if (portable_build_number(executable.dir()) != build) {
        ui_->status->setText(tr("The update package does not match the published build number."));
        set_busy(false);
        return;
    }
    if (QMessageBox::question(this, tr("Install Hanvi Update"), tr("Restart Hanvi now to install build %1?").arg(build),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) {
        ui_->status->setText(tr("Update installation canceled."));
        set_busy(false);
        return;
    }
    QSaveFile approval(staging.filePath("install-approved"));
    if (!approval.open(QIODevice::WriteOnly) || approval.write("install", 7) != 7 || !approval.commit()) {
        ui_->status->setText(tr("Could not write update approval."));
        set_busy(false);
        return;
    }

    const QEventLoopLocker keep_running;
    auto *window = parentWidget();
    hide();
    if (!window->close()) {
        ui_->status->setText(tr("Update installation canceled."));
        set_busy(false);
        show();
        return;
    }

    const auto parent_pid = QString::number(QCoreApplication::applicationPid());
    if (!QProcess::startDetached(executable.absoluteFilePath(), {"--apply-update", parent_pid, QDir::currentPath()},
                                 stage->path())) {
        ui_->status->setText(tr("Could not start the Hanvi installer."));
        set_busy(false);
        window->show();
        show();
        return;
    }
    stage->setAutoRemove(false);
    QCoreApplication::quit();
}

void UpdateDialog::save_archive(const Asset &asset, const qint64 build, const QString &path, std::function<void()> verified) {
    const auto archive = std::make_shared<ArchiveDownload>(path);
    if (!archive->file.open(QIODevice::WriteOnly)) {
        ui_->status->setText(tr("Could not open the update download destination."));
        set_busy(false);
        return;
    }
    ui_->status->setText(tr("Downloading Hanvi build %1…").arg(build));
    ui_->transfer_progress->setValue(0);
    ui_->transfer_progress->show();

    auto *reply = get(asset.url, 120'000);
    reply->setReadBufferSize(256 * 1024);
    const auto receive = [this, reply, archive, size = asset.size] {
        const auto bytes = reply->readAll();
        if (bytes.isEmpty() || !archive->error.isEmpty() ||
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200)
            return;
        if (bytes.size() > size - archive->received) {
            archive->error = tr("The update download did not match its published size. Check again.");
        } else if (archive->file.write(bytes) != bytes.size()) {
            archive->error = tr("Could not write the update archive.");
        } else {
            archive->hash.addData(bytes);
            archive->received += bytes.size();
            ui_->transfer_progress->setValue(static_cast<int>(100.0 * archive->received / size));
        }
        if (!archive->error.isEmpty() && !reply->isFinished()) reply->abort();
    };
    connect(reply, &QIODevice::readyRead, this, receive);
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, receive, archive, asset, path, verified = std::move(verified)] {
                receive();
                reply->deleteLater();
                QString message;
                if (!archive->error.isEmpty()) {
                    message = archive->error;
                } else if (reply->error() != QNetworkReply::NoError ||
                           reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) {
                    message = tr("Could not download the update. Check again and retry.");
                } else if (archive->received != asset.size || archive->hash.result().toHex() != asset.sha256) {
                    message = tr("The update download did not match its published checksum. Check again.");
                } else if (!archive->file.commit()) {
                    message = tr("Could not save the verified update archive.");
                } else if (verified) {
                    verified();
                    return;
                } else {
                    message = tr("Verified update archive saved to %1.").arg(QDir::toNativeSeparators(path));
                }
                ui_->status->setText(message);
                set_busy(false);
            });
}
