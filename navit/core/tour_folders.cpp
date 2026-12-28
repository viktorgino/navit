#include "core/tour_folders.h"

#include <algorithm>

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>

#include "core/logging.h"

namespace {

constexpr std::size_t kMaxFiles = 200;
/** How many folders are looked into for each of the TourFolder */
constexpr int kMaxFolders = 200;
constexpr int kMaxNameLength = 60;

bool is_canceled(const std::atomic<bool> *canceled) { return canceled && canceled->load(std::memory_order_relaxed); }

struct Found {
    TourFileEntry entry;
    QDateTime changed;
};

void add_files(const QString &path, const QString &name, std::vector<Found> &files) {
    const QFileInfoList list = QDir(path).entryInfoList(
        {QStringLiteral("*.gpx"), QStringLiteral("*.kml"), QStringLiteral("*.kmz")}, QDir::Files | QDir::Readable,
        QDir::Time);
    for (const QFileInfo &file : list.first(std::min<qsizetype>(list.size(), kMaxFiles)))
        files.push_back(
            {{.path = file.absoluteFilePath(), .name = file.fileName(), .folder = name}, file.lastModified()});
}

}  // namespace

std::vector<TourFolder> find_tour_folders() {
    std::vector<TourFolder> ret;
    for (const StorageDrive &drive : find_drives())
        ret.push_back({.path = drive.folder, .name = drive.name, .is_drive = true, .is_read_only = drive.is_read_only});
    if (qEnvironmentVariableIsSet("NAVIT_DRIVES")) return ret;
    for (const auto location : {QStandardPaths::DownloadLocation, QStandardPaths::DocumentsLocation}) {
        const QString path = QStandardPaths::writableLocation(location);
        const bool is_there = std::ranges::any_of(ret, [&](const TourFolder &folder) { return folder.path == path; });
        if (path.isEmpty() || is_there || !QFileInfo(path).isDir()) continue;
        ret.push_back({.path = path, .name = QStandardPaths::displayName(location)});
    }
    return ret;
}

std::vector<TourFileEntry> find_tour_files(const std::vector<TourFolder> &folders, const std::atomic<bool> *canceled) {
    const NoDiskDialogs no_dialogs;
    std::vector<Found> files;
    for (const TourFolder &folder : folders) {
        add_files(folder.path, folder.name, files);
        /* no links, they can lead back to where they are */
        const QFileInfoList list =
            QDir(folder.path).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Time);
        for (const QFileInfo &inner : list.first(std::min<qsizetype>(list.size(), kMaxFolders))) {
            if (is_canceled(canceled)) return {};
            add_files(inner.absoluteFilePath(), folder.name + " / " + inner.fileName(), files);
        }
    }
    std::ranges::stable_sort(files, std::greater(), &Found::changed);
    std::vector<TourFileEntry> ret;
    for (Found &file : files) {
        const bool is_known = std::ranges::any_of(ret, [&](const auto &it) { return it.path == file.entry.path; });
        if (ret.size() < kMaxFiles && !is_known) ret.push_back(std::move(file.entry));
    }
    return ret;
}

QString write_tour_file(const QString &folder, const QString &name, const QByteArray &gpx) {
    const NoDiskDialogs no_dialogs;
    QString clean;
    for (const QChar &c : name) clean += c.isLetterOrNumber() || QStringView(u"-_. ").contains(c) ? c : QChar(' ');
    clean = clean.simplified().left(kMaxNameLength);
    /* Windows doesn't allow a dot at the end, and one at the start hides the file elsewhere */
    while (clean.startsWith('.') || clean.startsWith(' ')) clean.remove(0, 1);
    while (clean.endsWith('.') || clean.endsWith(' ')) clean.chop(1);
    if (clean.isEmpty()) clean = QStringLiteral("Navit");
    const QDir dir(folder);
    for (int number = 1; number < 1000; number++) {
        const QString path =
            dir.absoluteFilePath(number > 1 ? QStringLiteral("%1 (%2).gpx").arg(clean).arg(number) : clean + ".gpx");
        if (QFileInfo::exists(path)) continue;
        QSaveFile file(path);
        /* what is on a stick has to be there completely when it is pulled out */
        if (file.open(QIODevice::WriteOnly) && file.write(gpx) == gpx.size() && file.commit()) return path;
        qCWarning(lcCore) << "Can't write" << path << file.errorString();
        return {};
    }
    return {};
}
