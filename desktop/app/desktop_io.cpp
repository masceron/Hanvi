#include "desktop_io.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStringConverter>
#include <QTextStream>

std::expected<QString, io_error> load_from_clipboard() {
    if (auto clipboard_text = QApplication::clipboard()->text(); !clipboard_text.isEmpty()) {
        return clipboard_text;
    }
    return std::unexpected(io_error::not_text);
}

std::expected<QString, io_error> load_from_file(const QString &name) {
    if (!name.isEmpty()) {
        if (QFile file(name); file.open(QIODevice::ReadOnly | QFile::Text)) {
            QTextStream ins(&file);
            auto input = file.readAll();
            file.close();

            if (input.isEmpty()) return std::unexpected(io_error::file_not_readable);

            return input;
        }
        return std::unexpected(io_error::not_text);
    }

    return std::unexpected(io_error::file_not_readable);
}

bool save_to_file(const QString &name, const QString &text) {
    QFile file(name);
    if (!file.open(QIODevice::WriteOnly | QFile::Text)) return false;
    QTextStream out(&file);
    out << text;
    out.flush();
    return out.status() == QTextStream::Ok && file.flush();
}

bool append_to_file(const QString &name, const QString &text) {
    QFile source(name);
    if (!source.open(QIODevice::ReadOnly)) return false;
    const auto size = source.size();
    const auto modified = source.fileTime(QFileDevice::FileModificationTime);

    QSaveFile target(name);
    if (!target.open(QIODevice::WriteOnly)) return false;
    QStringDecoder decoder(QStringDecoder::Utf8);
    QChar last = u'\n';
    while (!source.atEnd()) {
        const auto chunk = source.read(64 * 1024);
        const QString decoded = decoder(chunk);
        if (chunk.isEmpty() || decoder.hasError() || target.write(chunk) != chunk.size()) return false;
        if (!decoded.isEmpty()) last = decoded.back();
    }
    // A trailing incomplete UTF-8 sequence also fails when followed by ASCII.
    const QString end = decoder(QByteArrayView("\n"));
    if (decoder.hasError() || end != u"\n") return false;
    source.close();

    auto bytes = text.toUtf8();
    if (!bytes.isEmpty() && last != u'\n' && last != u'\r' && bytes.front() != '\n' && bytes.front() != '\r') {
        bytes.prepend('\n');
    }
    if (target.write(bytes) != bytes.size()) return false;

    const QFileInfo latest(name);
    return latest.exists() && latest.size() == size && latest.lastModified() == modified && target.commit();
}
