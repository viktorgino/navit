#pragma once

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QString>

#ifdef Q_OS_WIN
#include <windows.h>
/* after it */
#include <psapi.h>
#endif

/**
 * @brief Makes the content of a file unreadable for whoever has mapped it, like a disk that was pulled out
 *
 * On Linux and macOS the file has no content after this. On Windows a mapped file can't be changed, so its memory
 * is locked. That is a slightly different error, but the program is ended by both.
 *
 * @return How often it was mapped, only on Windows. Otherwise whether it has worked.
 */
inline int makeUnreadable(const QString &path) {
#ifdef Q_OS_WIN
    const QFileInfo file(path);
    /* the system tells another name for the disk */
    const QString name = QDir::toNativeSeparators('/' + file.dir().dirName() + '/' + file.fileName());
    int ret = 0;
    MEMORY_BASIC_INFORMATION part{};
    for (char *address = nullptr; VirtualQuery(address, &part, sizeof(part));
         address = static_cast<char *>(part.BaseAddress) + part.RegionSize) {
        if (part.State != MEM_COMMIT || part.Type != MEM_MAPPED) continue;
        wchar_t found[1024];
        const DWORD length = K32GetMappedFileNameW(GetCurrentProcess(), part.BaseAddress, found, 1024);
        if (!QString::fromWCharArray(found, static_cast<qsizetype>(length)).endsWith(name)) continue;
        DWORD last = 0;
        ret += VirtualProtect(part.BaseAddress, part.RegionSize, PAGE_NOACCESS, &last) != 0;
    }
    return ret;
#else
    return QFile::resize(path, 0);
#endif
}
