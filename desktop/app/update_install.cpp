#include "update_install.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QProcess>
#include <QSaveFile>
#include <QThread>
#include <QTimer>
#include <zstd.h>
#include <filesystem>
#include <memory>
#include <vector>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <cerrno>
#include <signal.h>
#endif

namespace {
    namespace fs = std::filesystem;

    fs::path native_path(const QString &path) {
#ifdef Q_OS_WIN
        return fs::path(path.toStdWString());
#else
        return fs::path(QFile::encodeName(path).constData());
#endif
    }

    bool regular_directory(const QFileInfo &info) {
        return info.isDir() && !info.isSymLink() && !info.isJunction();
    }

    bool is_staging_directory(const QString &path, const QString &install_dir) {
        const QFileInfo stage(path);
        return regular_directory(stage) && stage.fileName().startsWith(".hanvi-update-") &&
               stage.dir().canonicalPath() == install_dir;
    }

    bool exited(qint64 pid) {
#ifdef Q_OS_WIN
        const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
        if (!process) return GetLastError() == ERROR_INVALID_PARAMETER;
        const bool finished = WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
        CloseHandle(process);
        return finished;
#else
        if (::kill(static_cast<pid_t>(pid), 0) != 0) return errno == ESRCH;
        QFile stat(QStringLiteral("/proc/%1/stat").arg(pid));
        if (!stat.open(QIODevice::ReadOnly)) return false;
        const auto line = stat.readAll();
        const auto state = line.lastIndexOf(") ");
        return state >= 0 && line.mid(state + 2, 1) == "Z";
#endif
    }

    bool protected_database(const QString &relative) {
        const auto name = relative.toLower();
        return name == "dict.db" || name.startsWith("dict.db.") || name.startsWith("dict.db-");
    }

    bool relocate(const QString &source, const QString &destination) {
        std::error_code error;
        fs::rename(native_path(source), native_path(destination), error);
        return !error;
    }

    class Installation {
    public:
        Installation(QDir payload, QDir destination, QDir backup)
            : payload_(std::move(payload)), destination_(std::move(destination)), backup_(std::move(backup)) {}

        bool replace_files(const QString &subdirectory = {}) {
            const auto directory = QDir(payload_.filePath(subdirectory));
            for (const auto &entry : directory.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System)) {
                const auto relative = subdirectory.isEmpty() ? entry.fileName() : subdirectory + '/' + entry.fileName();
                if (protected_database(relative)) continue;
                const auto target = destination_.filePath(relative);
                const QFileInfo current(target);
                if (regular_directory(entry)) {
                    if (current.exists() || current.isSymLink() || current.isJunction()) {
                        if (!regular_directory(current)) return false;
                    } else {
                        if (!destination_.mkdir(relative)) return false;
                        created_directories_.push_back(target);
                    }
                    if (!replace_files(relative)) return false;
                    continue;
                }
                if (!entry.isFile() || current.isDir() || current.isJunction()) return false;
                if (entry.isSymLink()) {
                    std::error_code error;
                    const auto link = fs::read_symlink(native_path(entry.absoluteFilePath()), error);
                    if (error || link.is_absolute() || !entry.canonicalFilePath().startsWith(payload_.absolutePath() + '/')) {
                        return false;
                    }
                }

                QString previous;
                if (current.exists() || current.isSymLink()) {
                    previous = backup_.filePath(relative);
                    if (!QDir().mkpath(QFileInfo(previous).absolutePath()) || !relocate(target, previous)) return false;
                }
                changes_.push_back({target, previous});
                std::error_code error;
                fs::copy(native_path(entry.absoluteFilePath()), native_path(target), fs::copy_options::copy_symlinks, error);
                if (error) return false;
            }
            return true;
        }

        bool restore_files() const {
            bool restored = true;
            for (auto change = changes_.rbegin(); change != changes_.rend(); ++change) {
                const QFileInfo current(change->target);
                if ((current.exists() || current.isSymLink()) && !QFile::remove(change->target)) restored = false;
                if (!change->previous.isEmpty() && !relocate(change->previous, change->target)) restored = false;
            }
            for (auto directory = created_directories_.rbegin(); directory != created_directories_.rend(); ++directory) {
                if (!QDir().rmdir(*directory)) restored = false;
            }
            return restored;
        }

    private:
        struct Change { QString target; QString previous; };
        QDir payload_;
        QDir destination_;
        QDir backup_;
        std::vector<Change> changes_;
        std::vector<QString> created_directories_;
    };

    void discard_when_exited(QObject *context, const QString &path, const QString &install_dir, qint64 pid) {
        auto *timer = new QTimer(context);
        timer->setInterval(300);
        QObject::connect(timer, &QTimer::timeout, context, [timer, path, install_dir, pid, remaining = 50]() mutable {
            if (--remaining == 0 || !is_staging_directory(path, install_dir) ||
                (exited(pid) && QDir(path).removeRecursively())) timer->deleteLater();
        });
        timer->start();
    }
}

qint64 portable_build_number(const QDir &directory) {
    QFile marker(directory.filePath("hanvi-build.txt"));
    return marker.open(QIODevice::ReadOnly) ? marker.read(32).trimmed().toLongLong() : 0;
}

bool decompress_update_archive(const QString &compressed, const QString &tar) {
    QFile source(compressed);
    QSaveFile destination(tar);
    if (!source.open(QIODevice::ReadOnly) || !destination.open(QIODevice::WriteOnly)) return false;

    const std::unique_ptr<ZSTD_DStream, decltype(&ZSTD_freeDStream)> stream(ZSTD_createDStream(), ZSTD_freeDStream);
    if (!stream || ZSTD_isError(ZSTD_initDStream(stream.get()))) return false;
    QByteArray input(static_cast<qsizetype>(ZSTD_DStreamInSize()), Qt::Uninitialized);
    QByteArray output(static_cast<qsizetype>(ZSTD_DStreamOutSize()), Qt::Uninitialized);
    const auto capacity = static_cast<size_t>(output.size());
    size_t remaining = 1;
    for (;;) {
        const auto size = source.read(input.data(), input.size());
        if (size < 0) return false;
        if (size == 0) break;

        ZSTD_inBuffer incoming{input.constData(), static_cast<size_t>(size), 0};
        ZSTD_outBuffer outgoing{output.data(), capacity, 0};
        do {
            outgoing.pos = 0;
            remaining = ZSTD_decompressStream(stream.get(), &outgoing, &incoming);
            if (ZSTD_isError(remaining)) return false;
            const auto written = static_cast<qint64>(outgoing.pos);
            if (destination.write(output.constData(), written) != written) return false;
        } while (incoming.pos < incoming.size || (remaining != 0 && outgoing.pos == capacity));
    }
    return remaining == 0 && destination.commit();
}

int apply_staged_update() {
    const auto args = QCoreApplication::arguments();
    const auto parent_pid = args.value(2).toLongLong();
    if (args.size() != 4 || parent_pid <= 0) return 1;

    const QDir payload(QCoreApplication::applicationDirPath());
    const QFileInfo stage(payload.absoluteFilePath(".."));
    const QDir staging(stage.canonicalFilePath());
    const auto install_dir = QFileInfo(staging.absolutePath()).dir().canonicalPath();
    if (payload.dirName() != "Hanvi" || !is_staging_directory(staging.absolutePath(), install_dir)) return 1;

    QElapsedTimer wait;
    wait.start();
    while (!exited(parent_pid) && wait.elapsed() < 60'000) QThread::msleep(100);
    if (!exited(parent_pid) || !staging.exists("install-approved")) return 1;

    const QDir destination(install_dir);
    QLockFile lock(destination.filePath(".hanvi-update.lock"));
    lock.setStaleLockTime(0);
    const auto executable = destination.filePath(QFileInfo(QCoreApplication::applicationFilePath()).fileName());
    if (!lock.tryLock(30'000) || !QFileInfo(executable).isFile()) return 1;
    const auto restart = [&](const QString &status, bool clean_up) {
        return QProcess::startDetached(executable,
                {"--update-result", clean_up ? staging.absolutePath() : QString(),
                 QString::number(QCoreApplication::applicationPid()), status}, args[3]);
    };
    const auto incoming = portable_build_number(payload);
    const auto current = portable_build_number(destination);
    if (incoming > 0 && incoming <= current) return restart({}, true) ? 0 : 1;
    if (incoming <= 0 || !staging.mkdir("backup")) {
        restart(QObject::tr("Hanvi could not prepare the update for installation."), true);
        return 1;
    }

    const auto backup = staging.filePath("backup");
    Installation installation(payload, destination, QDir(backup));
    if (installation.replace_files() && restart({}, true)) return 0;

    const bool restored = installation.restore_files();
    const auto message = restored ? QObject::tr("Hanvi could not install the update. The previous files were restored.")
                                  : QObject::tr("Hanvi could not restore every file. Previous files are in %1.")
                                        .arg(QDir::toNativeSeparators(backup));
    if (!restart(message, restored)) {
        QSaveFile error(staging.filePath("update-error.txt"));
        if (error.open(QIODevice::WriteOnly) && error.write(message.toUtf8()) >= 0) error.commit();
    }
    return 1;
}

QString finish_update_startup(QObject *context) {
    const auto args = QCoreApplication::arguments();
    if (args.size() != 5 || args[1] != "--update-result") return {};
    const auto install_dir = QDir(QCoreApplication::applicationDirPath()).canonicalPath();
    const auto helper_pid = args[3].toLongLong();
    if (helper_pid > 0 && !args[2].isEmpty() && is_staging_directory(args[2], install_dir) &&
        QFileInfo::exists(QDir(args[2]).filePath("install-approved"))) {
        discard_when_exited(context, args[2], install_dir, helper_pid);
    }
    return args[4];
}
