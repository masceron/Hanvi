#pragma once

#include <QFile>

#ifdef Q_OS_UNIX
#include <fcntl.h>
#endif

// Keep the lock on a separate inode because Drive replaces the database by rename.
class DictionaryAccess {
public:
    explicit DictionaryAccess(const QString &path) : lock_file_(path + ".access.lock") {
    }

    bool open() {
#ifdef Q_OS_UNIX
        return lock_file_.open(QIODevice::ReadWrite) && set_lock(F_RDLCK);
#else
        return true;
#endif
    }

    bool try_replace() {
#ifdef Q_OS_UNIX
        return set_lock(F_WRLCK);
#else
        return true;
#endif
    }

    void end_replace() {
#ifdef Q_OS_UNIX
        set_lock(F_RDLCK);
#endif
    }

private:
#ifdef Q_OS_UNIX
    bool set_lock(short type) const {
        struct flock lock{};
        lock.l_type = type;
        lock.l_whence = SEEK_SET;
        return fcntl(lock_file_.handle(), F_SETLK, &lock) == 0;
    }
#endif
    QFile lock_file_;
};
