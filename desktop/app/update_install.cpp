#include "update_install.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QProcess>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <zstd.h>
#include <algorithm>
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

    constexpr auto journal_name = "rollback.json";
    constexpr auto complete_name = "update-complete";
    constexpr auto error_name = "update-error.txt";

    QString restore_failure_message(const QString &backup_path) {
        return QObject::tr("Hanvi could not restore every file. Previous files are in %1.").arg(backup_path);
    }

    bool write_record(const QString &path, const QByteArray &bytes) {
        QSaveFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
    }

    bool safe_relative(const QString &path) {
        const auto first = path.section('/', 0, 0).toLower();
        return !path.isEmpty() && !QDir::isAbsolutePath(path) && !path.contains(u'\\') &&
               !path.contains(u':') && !path.contains(QChar::Null) && path == QDir::cleanPath(path) &&
               !first.startsWith(".hanvi-update") && !protected_database(path) &&
               std::ranges::none_of(path.split(u'/'), [](const auto &part) {
                   return part.isEmpty() || part.endsWith(u'.') || part.endsWith(u' ');
               });
    }

    bool regular_parent(const QDir &root, const QString &relative) {
        auto parent = root;
        for (const auto &part: relative.split(u'/').sliced(0, relative.count(u'/'))) {
            const QFileInfo next(parent.filePath(part));
            if (!regular_directory(next) || !parent.cd(part)) return false;
        }
        return true;
    }

    class Installation {
    public:
        Installation(QDir payload, QDir destination, QDir staging)
            : payload_(std::move(payload)), destination_(std::move(destination)),
              staging_(std::move(staging)), backup_(staging_.filePath("backup")) {
        }

        bool prepare() {
            if (!staging_.mkdir("backup") || !plan_files()) return false;

            const auto executable = QFileInfo(QCoreApplication::applicationFilePath()).fileName();
            const auto order = [&](const Change &change) {
                if (change.relative == executable) return 2;
                return QFileInfo(payload_.filePath(change.relative)).isSymLink() ? 1 : 0;
            };
            std::ranges::stable_sort(changes_, {}, order);
            QJsonArray files;
            for (const auto &change: changes_) {
                files.append(QJsonObject{{"path", change.relative}, {"existed", change.existed}});
                if (change.existed) {
                    const auto previous = backup_.filePath(change.relative);
                    if (!QDir().mkpath(QFileInfo(previous).absolutePath()) ||
                        !copy_entry(destination_.filePath(change.relative), previous))
                        return false;
                }
            }
            const QJsonObject journal{
                {"files", files}, {"directories", QJsonArray::fromStringList(created_directories_)}
            };
            const auto record = QJsonDocument(journal).toJson(QJsonDocument::Compact);
            return record.size() <= 1024 * 1024 && write_record(staging_.filePath(journal_name), record);
        }

        bool read_journal() {
            QFile journal(staging_.filePath(journal_name));
            if (QFileInfo(journal).isSymLink() || !regular_directory(QFileInfo(backup_.absolutePath())) ||
                !journal.open(QIODevice::ReadOnly) || journal.size() > 1024 * 1024)
                return false;
            const auto record = QJsonDocument::fromJson(journal.readAll()).object();
            if (!record.value("files").isArray() || !record.value("directories").isArray()) return false;
            for (const auto &value: record.value("files").toArray()) {
                const auto entry = value.toObject();
                const auto relative = entry.value("path").toString();
                if (!safe_relative(relative) || !entry.value("existed").isBool()) return false;
                changes_.push_back({relative, entry.value("existed").toBool()});
            }
            for (const auto &value: record.value("directories").toArray()) {
                const auto relative = value.toString();
                if (!safe_relative(relative)) return false;
                created_directories_.append(relative);
            }
            return !changes_.empty();
        }

        bool replace_files() const {
            QTemporaryDir scratch(staging_.filePath("replace-XXXXXX"));
            if (!scratch.isValid()) return false;
            for (const auto &relative: created_directories_) {
                if (!regular_parent(destination_, relative) || !destination_.mkdir(relative)) return false;
            }
            for (const auto &change: changes_) {
                if (!regular_parent(destination_, change.relative) ||
                    !atomic_copy(payload_.filePath(change.relative), destination_.filePath(change.relative), scratch))
                    return false;
            }
            return true;
        }

        bool restore_files() const {
            QTemporaryDir scratch(staging_.filePath("restore-XXXXXX"));
            if (!scratch.isValid()) return false;
            // Retain the backup until every step succeeds so a second recovery can repeat it.
            bool restored = true;
            for (auto change = changes_.rbegin(); change != changes_.rend(); ++change) {
                const auto target = destination_.filePath(change->relative);
                const QFileInfo current(target);
                if (!change->existed && !current.exists() && !current.isSymLink()) continue;
                if (!regular_parent(destination_, change->relative)) {
                    restored = false;
                } else if (change->existed) {
                    if (!regular_parent(backup_, change->relative) ||
                        !atomic_copy(backup_.filePath(change->relative), target, scratch))
                        restored = false;
                } else if (!QFile::remove(target)) {
                    restored = false;
                }
            }
            for (auto directory = created_directories_.crbegin(); directory != created_directories_.crend(); ++
                 directory) {
                const QFileInfo current(destination_.filePath(*directory));
                if (!current.exists() && !current.isSymLink()) continue;
                if (!regular_parent(destination_, *directory) || !regular_directory(current) ||
                    !destination_.rmdir(*directory))
                    restored = false;
            }
            return restored;
        }

    private:
        bool plan_files(const QString &subdirectory = {}) {
            const auto directory = QDir(payload_.filePath(subdirectory));
            for (const auto &entry: directory.entryInfoList(
                     QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System)) {
                const auto relative = subdirectory.isEmpty() ? entry.fileName() : subdirectory + '/' + entry.fileName();
                if (protected_database(relative)) continue;
                if (!safe_relative(relative)) return false;
                const auto target = destination_.filePath(relative);
                const QFileInfo current(target);
                if (regular_directory(entry)) {
                    if (current.exists() || current.isSymLink() || current.isJunction()) {
                        if (!regular_directory(current)) return false;
                    } else {
                        created_directories_.append(relative);
                    }
                    if (!plan_files(relative)) return false;
                    continue;
                }
                if (!entry.isFile() || current.isDir() || current.isJunction()) return false;
                if (entry.isSymLink()) {
                    std::error_code error;
                    const auto link = fs::read_symlink(native_path(entry.absoluteFilePath()), error);
                    if (error || link.is_absolute() || !entry.canonicalFilePath().startsWith(
                            payload_.absolutePath() + '/')) {
                        return false;
                    }
                }

                changes_.push_back({relative, current.exists() || current.isSymLink()});
            }
            return true;
        }

        static bool copy_entry(const QString &source, const QString &target) {
            std::error_code error;
            fs::copy(native_path(source), native_path(target), fs::copy_options::copy_symlinks, error);
            return !error;
        }

        static bool atomic_copy(const QString &source, const QString &target, const QTemporaryDir &scratch) {
            const auto temporary = scratch.filePath("file");
            return copy_entry(source, temporary) && relocate(temporary, target);
        }

        struct Change {
            QString relative;
            bool existed;
        };

        QDir payload_;
        QDir destination_;
        QDir staging_;
        QDir backup_;
        std::vector<Change> changes_;
        QStringList created_directories_;
    };

    void discard_when_exited(QObject *context, const QString &path, const QString &install_dir, qint64 pid) {
        auto *timer = new QTimer(context);
        timer->setInterval(300);
        QObject::connect(timer, &QTimer::timeout, context, [timer, path, install_dir, pid, remaining = 50]() mutable {
            if (--remaining == 0 || !is_staging_directory(path, install_dir) ||
                (exited(pid) && QDir(path).removeRecursively()))
                timer->deleteLater();
        });
        timer->start();
    }

    QStringList pending_updates(const QDir &installation) {
        QStringList stages;
        for (const auto &entry: installation.entryInfoList({".hanvi-update-*"}, QDir::Dirs | QDir::Hidden)) {
            const auto path = entry.absoluteFilePath();
            const QDir stage(path);
            if (is_staging_directory(path, installation.absolutePath()) && stage.exists("install-approved") &&
                stage.exists(journal_name) && !stage.exists(complete_name))
                stages.append(path);
        }
        return stages;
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
    const bool recovery = args.value(1) == "--recover-update";
    const auto parent_pid = args.value(2).toLongLong();
    const bool manual_recovery = recovery && args.size() == 2;
    if (!manual_recovery && (args.size() != 4 || parent_pid <= 0)) return 1;

    const QDir payload(QCoreApplication::applicationDirPath());
    const QFileInfo stage(payload.absoluteFilePath(".."));
    const QDir staging(stage.canonicalFilePath());
    const auto install_dir = QFileInfo(staging.absolutePath()).dir().canonicalPath();
    if (payload.dirName() != "Hanvi" || !is_staging_directory(staging.absolutePath(), install_dir)) return 1;

    QElapsedTimer wait;
    wait.start();
    while (!manual_recovery && !exited(parent_pid) && wait.elapsed() < 60'000) QThread::msleep(100);
    if ((!manual_recovery && !exited(parent_pid)) || !staging.exists("install-approved")) return 1;

    const QDir destination(install_dir);
    QLockFile lock(destination.filePath(".hanvi-update.lock"));
    lock.setStaleLockTime(0);
    const auto executable = destination.filePath(QFileInfo(QCoreApplication::applicationFilePath()).fileName());
    if (!lock.tryLock(30'000)) return 1;
    const auto restart = [&](const QString &status, bool clean_up) {
        return QProcess::startDetached(executable,
                                       {
                                           "--update-result", clean_up ? staging.absolutePath() : QString(),
                                           QString::number(QCoreApplication::applicationPid()), status
                                       }, args.value(3, install_dir));
    };

    Installation installation(payload, destination, staging);
    const auto complete = staging.filePath(complete_name);
    const auto write_error = [&](const QString &message) {
        write_record(staging.filePath(error_name), message.toUtf8());
    };
    const auto fail = [&](bool restored) {
        const auto message = restored
                                 ? QObject::tr("Hanvi could not install the update. The previous files were restored.")
                                 : restore_failure_message(QDir::toNativeSeparators(staging.filePath("backup")));
        if (!restored || !restart(message, true)) write_error(message);
        return restored;
    };
    const auto pending = pending_updates(destination);
    if (recovery || pending.contains(staging.absolutePath())) {
        if (!pending.contains(staging.absolutePath()) || pending.size() != 1) return 1;
        return fail(installation.read_journal() && installation.restore_files() && write_record(complete, "restored"))
                   ? 0
                   : 1;
    }
    if (!pending.isEmpty() || !QFileInfo(executable).isFile()) return 1;
    const auto incoming = portable_build_number(payload);
    const auto current = portable_build_number(destination);
    if (incoming > 0 && incoming <= current) return restart({}, true) ? 0 : 1;
    if (incoming <= 0 || !installation.prepare()) {
        restart(QObject::tr("Hanvi could not prepare the update for installation."), true);
        return 1;
    }

    if (installation.replace_files() && write_record(complete, "installed")) {
        if (restart({}, true)) return 0;
        if (!QFile::remove(complete)) {
            write_error(QObject::tr("The update finished, but Hanvi could not restart."));
            return 1;
        }
    }
    fail(installation.restore_files() && write_record(complete, "restored"));
    return 1;
}

QString recover_update_startup(bool &restarting) {
    restarting = false;
    const auto install_dir = QDir(QCoreApplication::applicationDirPath()).canonicalPath();
    if (install_dir.isEmpty()) return {};
    const QDir destination(install_dir);
    if (pending_updates(destination).isEmpty() && !destination.exists(".hanvi-update.lock")) return {};

    QLockFile lock(destination.filePath(".hanvi-update.lock"));
    lock.setStaleLockTime(0);
    if (!lock.tryLock(5'000)) return QObject::tr("Hanvi is finishing an update. Try starting it again in a moment.");
    const auto pending = pending_updates(destination);
    if (pending.isEmpty()) return {};
    if (pending.size() == 1) {
        const QDir stage(pending.front());
        const QFileInfo error_info(stage.filePath(error_name));
        if (error_info.exists() || error_info.isSymLink()) {
            const auto backup = QDir::toNativeSeparators(stage.filePath("backup"));
            const auto fallback = restore_failure_message(backup);
            QFile error(error_info.absoluteFilePath());
            if (error_info.isFile() && !error_info.isSymLink() && error.open(QIODevice::ReadOnly)) {
                const auto message = QString::fromUtf8(error.read(8192)).trimmed();
                if (!message.isEmpty()) return message.contains(backup) ? message : message + "\n\n" + fallback;
            }
            return fallback;
        }
        const auto name = QFileInfo(QCoreApplication::applicationFilePath()).fileName();
        const QFileInfo helper(stage.filePath("Hanvi/" + name));
        if (helper.isExecutable() && !helper.isSymLink() && regular_directory(QFileInfo(helper.dir().absolutePath())) &&
            QProcess::startDetached(helper.absoluteFilePath(),
                                    {
                                        "--recover-update", QString::number(QCoreApplication::applicationPid()),
                                        QDir::currentPath()
                                    },
                                    stage.absolutePath())) {
            restarting = true;
            return {};
        }
    }
    return QObject::tr("Could not start recovery for the interrupted update. Previous files are in %1.")
            .arg(QDir::toNativeSeparators(pending.front()));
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
