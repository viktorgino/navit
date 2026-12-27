#include "core/storage_drives.h"

#include <algorithm>

#include <QDir>
#include <QFileInfo>
#include <QStorageInfo>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

#ifdef Q_OS_WIN
NoDiskDialogs::NoDiskDialogs() {
    DWORD last = 0;
    SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &last);
    m_last = last;
}
NoDiskDialogs::~NoDiskDialogs() { SetThreadErrorMode(m_last, nullptr); }
#else
NoDiskDialogs::NoDiskDialogs() = default;
NoDiskDialogs::~NoDiskDialogs() = default;
#endif

/** Whether a user would say that he has plugged it in */
static bool is_for_users(const QStorageInfo &volume) {
    const QString root = volume.rootPath();
#ifdef Q_OS_WIN
    if (volume == QStorageInfo::root()) return false;
    const UINT type = GetDriveTypeW(reinterpret_cast<const wchar_t *>(QDir::toNativeSeparators(root).utf16()));
    return type == DRIVE_REMOVABLE || type == DRIVE_FIXED;
#else
    const QByteArray type = volume.fileSystemType();
    for (const char *network : {"nfs", "cifs", "smb", "fuse.sshfs", "autofs"}) {
        if (type.startsWith(network)) return false;
    }
    /* Everything else is a part of the system, also a disk with only the folder /var. The last one is Android, where
     * "emulated" is the memory of the device. */
    static constexpr const char *places[] = {"/media/", "/run/media/", "/mnt/", "/storage/"};
    return root == QLatin1String("/mnt") ||
           (!root.startsWith(QLatin1String("/storage/emulated")) &&
            std::ranges::any_of(places, [&](const char *place) { return root.startsWith(QLatin1String(place)); }));
#endif
}

static QString name_of(const QStorageInfo &volume) {
    const QString root = volume.rootPath(), label = volume.name();
#ifdef Q_OS_WIN
    const QString letter = root.left(2);
    return label.isEmpty() ? letter : label + QStringLiteral(" (") + letter + u')';
#else
    return label.isEmpty() ? QFileInfo(root).fileName() : label;
#endif
}

static StorageDrive drive_of(const QStorageInfo &volume, const QString &folder, const QString &name) {
    return {
        .folder = folder,
        .name = name,
        .free = volume.bytesAvailable(),
        .size = volume.bytesTotal(),
        .is_read_only = volume.isReadOnly()};
}

std::vector<StorageDrive> find_drives() {
    std::vector<StorageDrive> ret;
    if (qEnvironmentVariableIsSet("NAVIT_DRIVES")) {
        const QStringList folders =
            qEnvironmentVariable("NAVIT_DRIVES").split(QDir::listSeparator(), Qt::SkipEmptyParts);
        for (const QString &folder : folders) {
            const QString path = QDir::cleanPath(QDir::fromNativeSeparators(folder));
            if (QFileInfo(path).isDir()) ret.push_back(drive_of(QStorageInfo(path), path, QFileInfo(path).fileName()));
        }
        return ret;
    }
    const NoDiskDialogs quiet;
    const QList<QStorageInfo> volumes = QStorageInfo::mountedVolumes();
    for (const QStorageInfo &volume : volumes) {
        if (volume.isValid() && volume.isReady() && volume.bytesTotal() > 0 && is_for_users(volume))
            ret.push_back(drive_of(volume, QDir::cleanPath(volume.rootPath()), name_of(volume)));
    }
    return ret;
}
