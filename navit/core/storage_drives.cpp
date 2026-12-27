#include "core/storage_drives.h"

#include <algorithm>

#include <QByteArrayList>
#include <QDir>
#include <QFile>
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

/** Whether a user would say that he has plugged in what is there */
static bool is_for_users(const QString &folder, const QByteArray &type) {
    for (const char *network : {"nfs", "cifs", "smb", "fuse.sshfs", "autofs"}) {
        if (type.startsWith(network)) return false;
    }
    /* Everything else is a part of the system, also a disk with only the folder /var. The last one is Android, where
     * "emulated" is the memory of the device, and "self" leads to it. */
    static constexpr const char *places[] = {"/media/", "/run/media/", "/mnt/", "/storage/"};
    return folder == QLatin1String("/mnt") ||
           (!folder.startsWith(QLatin1String("/storage/emulated")) &&
            !folder.startsWith(QLatin1String("/storage/self")) &&
            std::ranges::any_of(places, [&](const char *place) { return folder.startsWith(QLatin1String(place)); }));
}

QStringList mounted_drives(const QByteArray &mounts) {
    QStringList ret;
    for (const QByteArray &line : mounts.split('\n')) {
        const QByteArrayList fields = line.split(' ');
        if (fields.size() < 3) continue;
        /* a space in a name is \040 */
        QByteArray name;
        for (qsizetype i = 0; i < fields[1].size(); i++) {
            bool is_number = false;
            const int code = fields[1][i] == '\\' ? fields[1].mid(i + 1, 3).toInt(&is_number, 8) : 0;
            name += is_number ? static_cast<char>(code) : fields[1][i];
            if (is_number) i += 3;
        }
        const QString folder = QString::fromUtf8(name);
        /* there can be another disk at the same place, only the last one can be used */
        ret.removeAll(folder);
        if (is_for_users(folder, fields[2])) ret << folder;
    }
    return ret;
}

/**
 * @brief The disks that a user can have plugged in
 *
 * QStorageInfo::mountedVolumes() asks each disk how large it is. One of the network that doesn't answer would stop that
 * for minutes, so they are left out before.
 */
static QList<QStorageInfo> volumes_for_users() {
    QList<QStorageInfo> ret;
#if defined(Q_OS_WIN)
    const DWORD letters = GetLogicalDrives();
    const QString system = QStorageInfo::root().rootPath();
    for (int i = 0; i < 26; i++) {
        if (!(letters & (DWORD(1) << i))) continue;
        const QString root = QChar(u'A' + i) + QStringLiteral(":/");
        const UINT type = GetDriveTypeW(reinterpret_cast<const wchar_t *>(QDir::toNativeSeparators(root).utf16()));
        if ((type == DRIVE_REMOVABLE || type == DRIVE_FIXED) && root.compare(system, Qt::CaseInsensitive) != 0)
            ret << QStorageInfo(root);
    }
#elif defined(Q_OS_LINUX)
    QFile mounts(QStringLiteral("/proc/self/mounts"));
    if (!mounts.open(QIODevice::ReadOnly)) return ret;
    for (const QString &folder : mounted_drives(mounts.readAll())) ret << QStorageInfo(folder);
#else
    for (const QStorageInfo &volume : QStorageInfo::mountedVolumes()) {
        if (is_for_users(volume.rootPath(), volume.fileSystemType())) ret << volume;
    }
#endif
    return ret;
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
    const QList<QStorageInfo> volumes = volumes_for_users();
    for (const QStorageInfo &volume : volumes) {
        if (volume.isValid() && volume.isReady() && volume.bytesTotal() > 0)
            ret.push_back(drive_of(volume, QDir::cleanPath(volume.rootPath()), name_of(volume)));
    }
    return ret;
}
