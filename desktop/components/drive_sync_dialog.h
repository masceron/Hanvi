#pragma once

#include <QDialog>
#include <QList>
#include <QNetworkAccessManager>
#include <QOAuth2AuthorizationCodeFlow>
#include <QOAuthHttpServerReplyHandler>
#include <QTimer>
#include <functional>
#include <optional>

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

signals:
    void dictionary_about_to_change();

    void dictionary_changed();

    void notice(const QString &message);

private:
    class OAuthReplyHandler : public QOAuthHttpServerReplyHandler {
    public:
        using QOAuthHttpServerReplyHandler::QOAuthHttpServerReplyHandler;

        void networkReplyFinished(QNetworkReply *reply) override;

        void set_error(const QString &code, const QString &description);

        QString error_code;
        QString error_message;
    };

    enum class Operation { Check, Publish, Download, Versions, ExportVersion, DeleteVersion };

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
    };

    using RemoteHandler = std::function<void(const QList<RemoteFile> &)>;
    using ReplyHandler = std::function<void(QNetworkReply &)>;

    void connect_google();

    void store_refresh_token(const QString &token, std::function<void(bool)> completed);

    void forget_sign_in(const QString &message);

    void refresh_controls();

    void update_transfer_progress(qint64 transferred, qint64 total);

    void finish(const QString &message = {}, bool notify = false);

    void sync(Operation operation, std::optional<RemoteFile> selected = {});

    void reconcile(Operation operation, const std::optional<RemoteFile> &remote, bool selected, bool older_version);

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
    QList<RemoteFile> versions_;
    std::optional<RemoteFile> selected_after_authorization_;
    Operation after_authorization_ = Operation::Check;
    bool busy_ = false;
    bool authorizing_ = false;
    bool started_ = false;
    bool versions_open_ = false;
};
