#pragma once

#include <QDialog>
#include <QElapsedTimer>
#include <QList>
#include <QJsonObject>
#include <QSet>
#include <QNetworkAccessManager>
#include <QOAuth2AuthorizationCodeFlow>
#include <QOAuthHttpServerReplyHandler>
#include <QStringList>
#include <QTimer>
#include <functional>
#include <optional>
#include "app/recent_novels.h"

namespace Ui {
    class DriveSyncDialog;
}

class DictionaryAccess;

class DriveSyncDialog : public QDialog {
    Q_OBJECT

public:
    DriveSyncDialog(QString dictionary_path, DictionaryAccess &access, std::function<bool()> can_apply,
                    QWidget *parent);

    ~DriveSyncDialog() override;

    void start();

    void sync_on_exit();

    void show_sync();

    void show_novels();

signals:
    void sync_finished();

    void dictionary_about_to_change();

    void dictionary_changed();

    void notice(const QString &message);

    void novel_sync_requested();

    void novel_downloaded(const QString &fingerprint, const QString &text, const QJsonObject &reading);

private:
    class OAuthReplyHandler : public QOAuthHttpServerReplyHandler {
    public:
        using QOAuthHttpServerReplyHandler::QOAuthHttpServerReplyHandler;

        void networkReplyFinished(QNetworkReply *reply) override;

        void set_error(const QString &code, const QString &description);

        QString error_code;
        QString error_message;
    };

    enum class Operation {
        Check, Automatic, Publish, Download, Versions, ExportVersion, DeleteVersion,
        Novels, SyncNovels, OpenNovel, DeleteNovel
    };

    enum class View { Home, Dictionary, Versions, Novels };

    enum class AutomaticStage { Idle, Dictionary, Novels };

    struct NovelFile {
        QString id;
        QString name;
        QString title;
        QString modified;
        QByteArray checksum;
        qint64 size = 0;
        QString device_label;
    };

    struct NovelCopy {
        QString fingerprint;
        QString device;
        NovelFile text;
        NovelFile reading;
    };

    struct RemoteFile {
        QString id;
        QByteArray hash;
        QByteArray sqlite_hash;
        qint64 size = 0;
        QString name;
        QString created;
        QString lineage;
        QString parent_id;

        [[nodiscard]] const QByteArray &content_hash() const { return sqlite_hash.isEmpty() ? hash : sqlite_hash; }

        bool operator==(const RemoteFile &other) const {
            return id == other.id && hash == other.hash && sqlite_hash == other.sqlite_hash &&
                   name == other.name && lineage == other.lineage && parent_id == other.parent_id;
        }
    };

    struct UploadSnapshot {
        QByteArray bytes;
        QByteArray hash;
        QByteArray sqlite_hash;
        qint64 compress_ms = 0;
        qint64 hash_ms = 0;
    };

    using RemoteHandler = std::function<void(const QList<RemoteFile> &)>;
    using ReplyHandler = std::function<void(QNetworkReply &)>;
    using NovelFilesHandler = std::function<void(const QList<NovelFile> &)>;

    void connect_google();

    void store_refresh_token(const QString &token, std::function<void(bool)> completed);

    void forget_sign_in(const QString &message);

    void refresh_controls();

    void switch_view(View view);

    void update_transfer_progress(qint64 transferred, qint64 total);

    void start_timing(const QString &direction, qint64 list_ms, qint64 local_ms);

    void time_step(QString step);

    void finish_timing(const QString &message);

    void refresh_timing_log();

    void finish(const QString &message = {}, bool notify = false);

    void sync_automatically();

    void sync(Operation operation, std::optional<RemoteFile> selected = {});

    void reconcile(Operation operation, const std::optional<RemoteFile> &remote, bool selected, bool older_version,
                   qint64 list_ms);

    static std::optional<RemoteFile> remote_file(const QJsonObject &file);

    void find_remote(RemoteHandler handler, std::function<void()> on_error = {}, const QString &page = {},
                     QList<RemoteFile> found = {});

    void show_versions(const QList<RemoteFile> &files);

    void delete_selected_version(RemoteFile file);

    void delete_version(const RemoteFile &file, std::function<void()> done, std::function<void()> on_error = {});

    void prune_versions(QList<RemoteFile> expired, std::function<void()> done, std::function<void()> on_error);

    QNetworkReply *request(QNetworkRequest request, const QByteArray &method, const QByteArray &body,
                           ReplyHandler handler, bool allow_missing = false, std::function<void()> on_error = {});

    void download(const RemoteFile &remote, std::function<void(const QByteArray &)> handler);

    void export_dictionary(const std::optional<RemoteFile> &remote, const QByteArray &local_hash = {});

    void publish(const QByteArray &local_hash, const std::optional<RemoteFile> &expected, const QString &parent_id);

    void upload_snapshot(const QByteArray &local_hash, const std::optional<RemoteFile> &expected,
                         const QString &parent_id, const UploadSnapshot &snapshot);

    void apply(const RemoteFile &remote, const QByteArray &local_hash, const QByteArray &bytes, bool older_version);

    bool remember(const RemoteFile &remote, const QByteArray &local_hash, bool older_version = false);

    void sync_novels(Operation operation);

    void refresh_novels(const QString &message = {});

    static QList<NovelCopy> latest_novel_copies(const QList<NovelFile> &files);

    void find_novel_files(NovelFilesHandler handler, const QString &page = {}, QList<NovelFile> found = {});

    void publish_novels(QList<RecentNovel> recent, const QList<NovelFile> &files, const QString &device,
                        QSet<QString> published = {});

    void upload_novel_file(const QString &name, const QString &title, const QByteArray &bytes,
                           const QString &existing, std::function<void()> done, const QString &device_label = {});

    void download_novel_file(const NovelFile &file, qint64 limit, const QByteArray &text_fingerprint,
                             std::function<void(QByteArray)> done);

    void delete_novel_files(QList<NovelFile> files);

    [[nodiscard]] QString credential_key() const;

    Ui::DriveSyncDialog *ui_;
    QString path_;
    DictionaryAccess &access_;
    std::function<bool()> can_apply_;
    QNetworkAccessManager network_;
    QOAuth2AuthorizationCodeFlow oauth_;
    OAuthReplyHandler callback_;
    QTimer poll_;
    QTimer auth_timeout_;
    QElapsedTimer transfer_timer_;
    QElapsedTimer step_timer_;
    qint64 timing_preflight_ms_ = 0;
    QString timing_step_;
    QStringList timing_lines_;
    QStringList timing_history_;
    QList<RemoteFile> versions_;
    QList<NovelCopy> novels_;
    std::optional<RemoteFile> selected_after_authorization_;
    std::optional<RemoteFile> declined_version_;
    Operation after_authorization_ = Operation::Check;
    AutomaticStage automatic_stage_ = AutomaticStage::Idle;
    bool busy_ = false;
    bool authorizing_ = false;
    bool started_ = false;
    bool exiting_ = false;
    View view_ = View::Home;
};
