#pragma once

#include <QFile>
#include <QString>

#ifdef Q_OS_WIN
#include <windows.h>
#include <winioctl.h>
#endif

/**
 * @brief Create a big file that doesn't use that much space, there are only zeros in it
 *
 * @return `false` if the file system can't do that
 */
inline bool make_sparse_file(const QString &path, qint64 size) {
    QFile file(path);
    if (!file.open(QFile::WriteOnly)) return false;
#ifdef Q_OS_WIN
    file.close();
    const HANDLE handle = CreateFileW(
        reinterpret_cast<const wchar_t *>(path.utf16()), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    DWORD returned;
    const bool sparse = DeviceIoControl(handle, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned, nullptr);
    CloseHandle(handle);
    if (!sparse || !file.open(QFile::ReadWrite)) return false;
#endif
    return file.resize(size);
}
