#include "core/disk_files.h"

#include <filesystem>
#include <system_error>

#include <QFile>
#include <QFileInfo>
#include <QThread>

#ifdef Q_OS_WIN
#include <io.h>
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace DiskFiles {

static std::filesystem::path path_of(const QString &name) { return QFileInfo(name).filesystemFilePath(); }

bool tryOften(const std::function<bool()> &function) {
    constexpr int attempts = 10;
    for (int i = 1; !function(); i++) {
        if (i == attempts) return false;
        QThread::msleep(5 * static_cast<unsigned long>(i));
    }
    return true;
}

bool remove(const QString &name) {
    /* QFile::exists() looks behind a link */
    return tryOften([&] { return (!QFile::exists(name) && !isLink(name)) || QFile::remove(name); });
}

bool rename(const QString &from, const QString &to) {
    return tryOften([&] {
        std::error_code error;
        std::filesystem::rename(path_of(from), path_of(to), error);
        return !error;
    });
}

bool sync(QFile &file) {
#ifdef Q_OS_WIN
    return _commit(file.handle()) == 0;
#else
    return fsync(file.handle()) == 0;
#endif
}

bool syncFolder(const QString &folder) {
#ifdef Q_OS_WIN
    Q_UNUSED(folder)
    return true;
#else
    const int handle = ::open(QFile::encodeName(folder).constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (handle < 0) return false;
    /* some file systems can't do it, that isn't a problem of the disk */
    const bool ret = fsync(handle) == 0 || errno == EINVAL || errno == ENOTSUP;
    ::close(handle);
    return ret;
#endif
}

bool write(const QString &name, const QByteArray &data) {
    QFile file(name);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Unbuffered)) return false;
    return file.write(data) == data.size() && sync(file);
}

bool isLink(const QString &name) {
#ifdef Q_OS_WIN
    /* symbolic links, junctions, mounted disks, and whatever else can stand for something at another place */
    const DWORD attributes = GetFileAttributesW(path_of(name).c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    return QFileInfo(name).isSymLink();
#endif
}

bool isRealFolder(const QString &name) { return !isLink(name) && QFileInfo(name).isDir(); }

bool addName(const QString &file, const QString &name) {
    std::error_code error;
    std::filesystem::create_hard_link(path_of(file), path_of(name), error);
    return !error;
}

}  // namespace DiskFiles
