/**
 * @file
 * @brief How the maps get from one drive to another one, a part of MapStore
 *
 * The steps have the same order as for a new map: a folder is in the list before it exists, it only gets its name when
 * everything in it is on the disk, and it only counts when the list says so. Until then it is garbage for the list, so
 * nothing stays there for ever if this ends in between.
 */
#include <algorithm>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include "core/disk_files.h"
#include "core/map_store.h"

static constexpr qint64 copy_size = 1024 * 1024;

/** Everything that Navit writes into the folder of a finished map */
static constexpr const char *map_files[] = {"manifest.json", "manifest.json.sig", "manifest.json.pub",
                                            "tiles.pmtiles", "search.sqlite",     "routing.tar"};

static const auto part_suffix = QLatin1String(".part");
static const auto old_suffix = QLatin1String(".old");

static bool is_there(const QString &name) { return QFileInfo::exists(name) || DiskFiles::isLink(name); }

/** Copy the files of a map. What is there with the right size is from an earlier try. */
MapProblem MapStore::copyMap(
    const QString &from, const QString &to, const MapWatcher &watcher, qint64 &done, qint64 total) {
    const auto add = [&](qint64 size) {
        done += size;
        if (watcher.progress) watcher.progress(done, total);
    };
    QByteArray block(copy_size, Qt::Uninitialized);
    for (const char *file_name : map_files) {
        const QString name = u'/' + QString::fromLatin1(file_name), next = to + name + QStringLiteral(".unpacking");
        if (!is_there(from + name)) continue;
        const qint64 size = QFileInfo(from + name).size();
        if (QFileInfo(to + name).isFile() && QFileInfo(to + name).size() == size) {
            add(size);
            continue;
        }
        at("copy a file of a map");
        QFile source(from + name), target(next);
        if (!source.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) return MapFailure::NoStorage;
        if (!DiskFiles::remove(next) || !target.open(QIODevice::WriteOnly | QIODevice::Unbuffered))
            return writeError(size);
        qint64 written = 0, flushed = 0;
        while (written < size) {
            if (*watcher.stop) return MapFailure::Stopped;
            const bool can_read = !m_options.before_read || m_options.before_read();
            const qint64 read = can_read ? source.read(block.data(), std::min(copy_size, size - written)) : -1;
            /* the other storage is gone, or it is broken */
            if (read <= 0) return QFileInfo(from).isDir() ? MapFailure::Damaged : MapFailure::NoStorage;
            if ((m_options.before_write && !m_options.before_write()) || target.write(block.constData(), read) != read)
                return writeError(size - written);
            written += read;
            add(read);
            /* at the end of a large file this would take a minute */
            if (written - flushed < m_options.flush_size) continue;
            if (!DiskFiles::sync(target)) return writeError();
            flushed = written;
        }
        if (!DiskFiles::sync(target)) return writeError();
        target.close();
        at("use a copied file of a map");
        if (!DiskFiles::rename(next, to + name)) return writeError();
    }
    return {};
}

MapProblem MapStore::takeMapsFrom(const MapStore &source, bool goes_on, const MapWatcher &watcher) {
    if (const MapFailure failure = open(); failure != MapFailure::None) return failure;
    if (!goes_on) cleanUp();
    struct Copy {
        QString region, from, folder;
        std::shared_ptr<const RegionPackage> package;
        AcceptedMaker accepted;
        qint64 size = 0;
    };
    const Maps maps = source.findAll();
    /* The other card may have been pulled out just now. Then nothing was found there, but it isn't empty. */
    for (const auto &[region, entry] : source.installed().regions) {
        if (!maps.is_there ||
            (!entry.active.isEmpty() && !maps.found.contains(region) && !maps.broken.contains(region)))
            return MapFailure::NoStorage;
    }
    std::vector<Copy> copies;
    qint64 total = 0, needed = 0;
    for (const auto &[region, found] : maps.found) {
        if (!InstalledMaps::isRegion(region)) continue;
        const InstalledRegion here = this->region(region);
        const qint64 build = found.package->build;
        if (InstalledMaps::buildOf(here.active) >= build &&
            RegionPackage::open(path(region, here.active), m_options.reader).package)
            continue;
        QString kind = InstalledMaps::kindOf(QFileInfo(found.folder).fileName());
        if (const auto &routing = found.package->routing; kind.isEmpty())
            kind = !routing ? QStringLiteral("none")
                            : routing->variant + (routing->joins ? QStringLiteral("-joined") : QString());
        if (!InstalledMaps::isFolder(InstalledMaps::folderName(build, kind))) continue;
        Copy copy{.region = region, .from = found.folder, .folder = {}, .package = found.package, .accepted = {}};
        if (found.is_own) copy.accepted = source.region(region).accepted;
        for (int number = 1; copy.folder.isEmpty(); number++) {
            if (number == 100) return MapFailure::UnsafeFolder;
            const QString name = InstalledMaps::folderName(build, kind, number), place = path(region, name);
            const bool is_begun = goes_on && here.garbage.contains(name);
            const bool is_free = !here.isOwn(name) && !is_there(place) && !is_there(place + part_suffix);
            if ((is_begun || is_free) && !is_there(place + old_suffix)) copy.folder = name;
        }
        for (const char *name : map_files) {
            const qint64 size = QFileInfo(copy.from + u'/' + QLatin1String(name)).size();
            if (size > largestFile()) return {MapFailure::TooLargeForDisk, QString::fromLatin1(name)};
            copy.size += size;
            const QString place = path(region, copy.folder);
            const bool has_file =
                is_there(place) || QFileInfo(place + part_suffix + u'/' + QLatin1String(name)).size() == size;
            if (!has_file) needed += size;
        }
        total += copy.size;
        copies.push_back(std::move(copy));
    }
    if (const qint64 available = freeSpace(); available >= 0 && available < needed + m_options.reserve) {
        MapProblem ret(MapFailure::NoSpace);
        ret.missing = needed + m_options.reserve - available;
        return ret;
    }

    const InstalledMaps before = installed();
    m_before_taking = before;
    change([&](InstalledMaps &all) {
        for (const Copy &copy : copies) {
            QStringList &garbage = all.regions[copy.region].garbage;
            if (!garbage.contains(copy.folder)) garbage << copy.folder;
        }
    });
    if (const MapFailure failure = save(); failure != MapFailure::None) return failure;
    qint64 done = 0;
    if (watcher.progress) watcher.progress(done, total);
    for (const Copy &copy : copies) {
        const QString parent = path(copy.region), place = path(copy.region, copy.folder), part = place + part_suffix;
        if (is_there(place)) {
            done += copy.size;
            continue;
        }
        at("make the folders of a copy");
        if (is_there(parent) ? !DiskFiles::isRealFolder(parent) : !QDir().mkdir(parent))
            return is_there(parent) ? MapFailure::UnsafeFolder : writeError();
        if (is_there(part) ? !DiskFiles::isRealFolder(part) : !QDir().mkdir(part))
            return is_there(part) ? MapFailure::UnsafeFolder : writeError();
        if (const MapProblem problem = copyMap(copy.from, part, watcher, done, total)) return problem;
        /* it is as good as the one from before, also if that has lost a part */
        const std::shared_ptr<const RegionPackage> copied = RegionPackage::open(part, m_options.reader).package;
        if (!copied || copied->region != copy.region || copied->build != copy.package->build ||
            bool(copied->search) != bool(copy.package->search) || bool(copied->routing) != bool(copy.package->routing))
            return {MapFailure::Damaged, copy.region};
        at("rename a copy");
        if (!DiskFiles::syncFolder(part) || !DiskFiles::rename(part, place)) return writeError();
        if (!DiskFiles::syncFolder(parent) || !DiskFiles::syncFolder(m_folder)) return writeError();
    }
    if (*watcher.stop) return MapFailure::Stopped;
    at("use the copies");
    change([&](InstalledMaps &all) {
        for (const Copy &copy : copies) {
            InstalledRegion &entry = all.regions[copy.region];
            if (!entry.active.isEmpty()) entry.garbage << entry.active;
            entry.active = copy.folder;
            entry.garbage.removeAll(copy.folder);
            entry.previous.removeAll(copy.folder);
            entry.accepted = copy.accepted;
        }
    });
    return save();
}

void MapStore::undoTaking() {
    if (m_before_taking)
        change([&](InstalledMaps &all) {
            for (auto &[region, entry] : all.regions) {
                const InstalledRegion &before = m_before_taking->regions[region];
                QStringList garbage = entry.garbage + before.garbage;
                if (entry.active != before.active) garbage << entry.active;
                entry = before;
                garbage.removeAll(QString());
                garbage.removeAll(before.active);
                garbage.removeDuplicates();
                entry.garbage = garbage;
            }
        });
    m_before_taking.reset();
    /* also what an earlier try has left */
    cleanUp();
    removeEmptyFolder();
}

bool MapStore::deleteMoved(const MapStore &target) {
    /* the other card could be gone, or it can't be read any more */
    QStringList moved;
    for (const auto &[region, entry] : installed().regions) {
        const QString there = target.region(region).active;
        if (!entry.active.isEmpty() && InstalledMaps::buildOf(there) >= InstalledMaps::buildOf(entry.active) &&
            RegionPackage::open(target.path(region, there), m_options.reader).package)
            moved << region;
    }
    change([&](InstalledMaps &all) {
        for (auto &[region, entry] : all.regions) {
            if (entry.active.isEmpty() || !moved.contains(region)) continue;
            entry.garbage << entry.active << entry.previous;
            entry.garbage.removeDuplicates();
            entry.active.clear();
            entry.previous.clear();
        }
    });
    cleanUp();
    const InstalledMaps left = installed();
    const bool is_waiting =
        std::ranges::any_of(left.regions, [](const auto &entry) { return !entry.second.garbage.isEmpty(); });
    if (is_waiting) return false;
    removeEmptyFolder();
    return true;
}

/** If nothing of Navit is in it any more. What somebody else has there stays, and then the folder too. */
void MapStore::removeEmptyFolder() {
    const std::lock_guard writing(m_writing);
    if (!m_is_open || !installed().regions.empty() || !isSameStorage()) return;
    at("delete the list");
    const QString list = m_folder + QStringLiteral("/installed.json");
    for (const char *end : {".new", ".last", ""}) DiskFiles::remove(list + QLatin1String(end));
    m_lock.release();
    m_is_open = false;
    QDir().rmdir(m_folder);
}
