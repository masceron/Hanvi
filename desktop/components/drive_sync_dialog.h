#pragma once

#include <QDialog>
#include <QNetworkAccessManager>
#include <QOAuth2AuthorizationCodeFlow>
#include <QOAuthHttpServerReplyHandler>
#include <QTimer>
#include <functional>
#include <optional>

namespace Ui { class DriveSyncDialog; }

class DriveSyncDialog : public QDialog {
    Q_OBJECT

public:
    DriveSyncDialog(QString dictionary_path, std::function<bool()> can_apply, QWidget *parent);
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

    enum class Operation { Check, Publish, Download };
    struct RemoteFile {
        QString id;
        QByteArray hash;
        QByteArray sqlite_hash;
        qint64 size = 0;

        [[nodiscard]] const QByteArray &dictionary_hash() const { return sqlite_hash.isEmpty() ? hash : sqlite_hash; }
        bool operator==(const RemoteFile &other) const {
            return id == other.id && hash == other.hash && sqlite_hash == other.sqlite_hash;
        }
    };
    struct UploadSnapshot {
        QByteArray bytes;
        QByteArray hash;
        QByteArray sqlite_hash;
    };
    using RemoteHandler = std::function<void(const std::optional<RemoteFile> &)>;
    using ReplyHandler = std::function<void(QNetworkReply &)>;

    void connect_google();
    void store_refresh_token(const QString &token, std::function<void(bool)> completed);
    void forget_sign_in(const QString &message);
    void refresh_controls();
    void update_transfer_progress(qint64 transferred, qint64 total);
    void finish(const QString &message = {}, bool notify = false);
    void sync(Operation operation);
    void reconcile(Operation operation, const std::optional<RemoteFile> &remote);
    static RemoteFile remote_file(const QJsonObject &file);
    void find_remote(RemoteHandler handler, const QString &page = {}, std::optional<RemoteFile> found = {});
    QNetworkReply *request(QNetworkRequest request, const QByteArray &method, const QByteArray &body, ReplyHandler handler);
    void download(const RemoteFile &remote, std::function<void(const QByteArray &)> handler);
    void export_replaced_copy(Operation operation, const RemoteFile &remote, const QByteArray &local_hash);
    void publish(const QByteArray &local_hash, const std::optional<RemoteFile> &expected);
    void upload_snapshot(const QByteArray &local_hash, const std::optional<RemoteFile> &expected, const UploadSnapshot &snapshot);
    void apply(const RemoteFile &remote, const QByteArray &local_hash, const QByteArray &bytes);
    bool remember(const RemoteFile &remote, const QByteArray &local_hash);
    [[nodiscard]] QString credential_key() const;

    Ui::DriveSyncDialog *ui_;
    QString path_;
    std::function<bool()> can_apply_;
    QNetworkAccessManager network_;
    QOAuth2AuthorizationCodeFlow oauth_;
    OAuthReplyHandler callback_;
    QTimer poll_;
    QTimer auth_timeout_;
    Operation after_authorization_ = Operation::Check;
    bool busy_ = false;
    bool authorizing_ = false;
    bool started_ = false;
};
