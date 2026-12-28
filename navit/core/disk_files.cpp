#include "core/disk_files.h"

#include <algorithm>
#include <filesystem>
#include <new>
#include <system_error>

#include <QFile>
#include <QFileInfo>
#include <QThread>

#include "core/logging.h"

#ifdef Q_OS_WIN
#include <io.h>
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace DiskFiles {

static std::filesystem::path path_of(const QString &name) { return QFileInfo(name).filesystemFilePath(); }

bool tryOften(const std::function<bool()> &function) {
#ifdef Q_OS_WIN
    constexpr int attempts = 40; /* 3 seconds. A virus scanner can need that long if the computer is busy. */
#else
    constexpr int attempts = 5;
#endif
    for (int i = 1; !function(); i++) {
        if (i == attempts) return false;
        QThread::msleep(static_cast<unsigned long>(std::min(5 * i, 100)));
    }
    return true;
}

bool remove(const QString &name) {
    /* QFile::exists() looks behind a link */
    return tryOften([&] { return (!QFile::exists(name) && !isLink(name)) || QFile::remove(name); });
}

bool rename(const QString &from, const QString &to) {
    std::error_code error;
    const bool ret = tryOften([&] {
        std::filesystem::rename(path_of(from), path_of(to), error);
        return !error;
    });
    if (!ret) qCWarning(lcCore) << "Can't rename" << from << "to" << to << error.value() << error.message().c_str();
    return ret;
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

/* The system only reads whole sectors past its memory, to an address that fits to them. No disk has larger ones. */
constexpr std::align_val_t alignment{4096};
constexpr std::size_t part_size = 1024 * 1024;

void MediumReader::Free::operator()(char *block) const { ::operator delete(block, alignment); }

bool MediumReader::open(const QString &name) {
    close();
    if (!m_block) m_block.reset(static_cast<char *>(::operator new(part_size, alignment)));
#ifdef Q_OS_WIN
    const HANDLE handle = CreateFileW(
        path_of(name).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_NO_BUFFERING | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    m_handle = reinterpret_cast<std::intptr_t>(handle);
    return true;
#else
    m_file.setFileName(name);
    if (!m_file.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) return false;
#ifdef POSIX_FADV_DONTNEED
    posix_fadvise(m_file.handle(), 0, 0, POSIX_FADV_DONTNEED);
#endif
    return true;
#endif
}

void MediumReader::close() {
#ifdef Q_OS_WIN
    if (m_handle != -1) CloseHandle(reinterpret_cast<HANDLE>(m_handle));
    m_handle = -1;
#else
    m_file.close();
#endif
}

std::optional<QByteArrayView> MediumReader::next() {
#ifdef Q_OS_WIN
    if (m_handle == -1) return std::nullopt;
    DWORD size = 0;
    if (!ReadFile(reinterpret_cast<HANDLE>(m_handle), m_block.get(), part_size, &size, nullptr)) {
        /* some systems say so if the end isn't at the end of a sector */
        if (GetLastError() != ERROR_HANDLE_EOF) return std::nullopt;
        size = 0;
    }
    return QByteArrayView(m_block.get(), static_cast<qsizetype>(size));
#else
    const qint64 size = m_file.isOpen() ? m_file.read(m_block.get(), part_size) : -1;
    if (size < 0) return std::nullopt;
    return QByteArrayView(m_block.get(), size);
#endif
}

std::optional<QByteArray> MediumReader::readAll(const QString &name) {
    constexpr qsizetype most = 16'000'000;
    MediumReader reader;
    if (!reader.open(name)) return std::nullopt;
    QByteArray ret;
    while (ret.size() < most) {
        const auto part = reader.next();
        if (!part) return std::nullopt;
        if (part->isEmpty()) break;
        ret += *part;
    }
    return ret;
}

bool addName(const QString &file, const QString &name) {
    std::error_code error;
    std::filesystem::create_hard_link(path_of(file), path_of(name), error);
    return !error;
}

FolderLock::Result FolderLock::take(const QString &folder) {
    release();
#ifdef Q_OS_WIN
    const HANDLE handle = CreateFileW(
        path_of(folder + QStringLiteral("/installed.lock")).c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
        FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_SHARING_VIOLATION ? Result::Held : Result::Failed;
    m_handle = reinterpret_cast<std::intptr_t>(handle);
#else
    /* the folder itself, so there is no file that could be left */
    const int handle = ::open(QFile::encodeName(folder).constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (handle < 0) return Result::Failed;
    if (flock(handle, LOCK_EX | LOCK_NB) != 0) {
        const bool is_held = errno == EWOULDBLOCK;
        ::close(handle);
        return is_held ? Result::Held : Result::Failed;
    }
    m_handle = handle;
#endif
    return Result::Taken;
}

void FolderLock::release() {
    if (m_handle == -1) return;
#ifdef Q_OS_WIN
    CloseHandle(reinterpret_cast<HANDLE>(m_handle));
#else
    ::close(static_cast<int>(m_handle));
#endif
    m_handle = -1;
}

}  // namespace DiskFiles
