#pragma once

#include <QDialog>
#include <QNetworkAccessManager>
#include <functional>
#include <memory>
#include <optional>

namespace Ui {
    class UpdateDialog;
}

class QTemporaryDir;

class UpdateDialog : public QDialog {
    Q_OBJECT

public:
    explicit UpdateDialog(QWidget *parent);

    ~UpdateDialog() override;

    void check(bool interactive = false);

signals:
    void availability_changed(bool available);

private:
    struct Asset {
        QUrl url;
        QByteArray sha256;
        qint64 size;
    };

    struct Update {
        qint64 build;
        QString commit;
        Asset archive;
        std::optional<Asset> installer;
    };

    static std::optional<Update> read_manifest(const QByteArray &bytes);

    QNetworkReply *get(const QUrl &url, int timeout);

    void set_busy(bool busy);

    void download();

    void install();

    void prepare_archive(const std::shared_ptr<QTemporaryDir> &stage, const QString &archive, qint64 build);

    void unpack(const std::shared_ptr<QTemporaryDir> &stage, const QString &archive, qint64 build);

    void start_installer(const std::shared_ptr<QTemporaryDir> &stage, qint64 build);

    void save_archive(const Asset &asset, qint64 build, const QString &path, std::function<void()> verified = {});

    Ui::UpdateDialog *ui_;
    QNetworkAccessManager network_;
    std::optional<Update> update_;
    bool busy_ = false;
};
