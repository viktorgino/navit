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
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include "core/disk_files.h"
#include "core/map_store.h"
#include "core/signature.h"

static constexpr qint64 copy_size = 1024 * 1024;

/** Everything that Navit writes into the folder of a finished map */
static constexpr const char *map_files[] = {"manifest.json", "manifest.json.sig", "manifest.json.pub",
                                            "tiles.pmtiles", "search.sqlite",     "routing.tar"};

static const auto part_suffix = QLatin1String(".part");
static const auto old_suffix = QLatin1String(".old");

static bool is_there(const QString &name) { return QFileInfo::exists(name) || DiskFiles::isLink(name); }

static QByteArray read_small_file(const QString &name) {
    QFile file(name);
    return file.open(QIODevice::ReadOnly) ? file.read(16'000'000) : QByteArray();
}

std::vector<PlacedMap> MapStore::finishedMaps() const {
    std::vector<PlacedMap> ret;
    const QStringList regions = QDir(m_folder).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &region : regions) {
        for (const QString &folder : InstalledMaps::finishedFolders(m_folder, region)) {
            const QString place = path(region, folder);
            const std::shared_ptr<const RegionPackage> package = RegionPackage::open(place, m_options.reader).package;
            if (!package) continue;
            const QByteArray manifest = read_small_file(place + QStringLiteral("/manifest.json")),
                             signature = read_small_file(place + QStringLiteral("/manifest.json.sig")),
                             key = read_small_file(place + QStringLiteral("/manifest.json.pub"));
            PlacedMap map{
                .path = place,
                .region = package->region,
                .names = package->names,
                .build = package->build,
                .manifest = QCryptographicHash::hash(manifest, QCryptographicHash::Sha256).toHex(),
                .is_from_navit = isFromNavit(manifest, signature),
                .key = {},
                .maker = {}};
            if (!map.is_from_navit) {
                map.maker = package->maker;
                if (!signature.isEmpty() && Signature::fits(manifest, signature, key)) map.key = key.toHex();
            }
            ret.push_back(std::move(map));
        }
    }
    return ret;
}

MapProblem MapStore::adopt(const AcceptedMaps &accepted) {
    const std::vector<PlacedMap> maps = finishedMaps();
    for (const PlacedMap &map : maps) {
        if (!accepted.has(map)) return {MapFailure::OtherMaps, map.region};
    }
    InstalledMaps list = installed();
    for (auto &[region, entry] : list.regions) {
        if (entry.wanted && !entry.wanted->folder.isEmpty() && !entry.garbage.contains(entry.wanted->folder))
            entry.garbage << entry.wanted->folder;
        entry.wanted.reset();
        /* its updates don't ask again, so this has to be the one who has really made it */
        entry.accepted = {};
        const auto active = std::ranges::find(maps, path(region, entry.active), &PlacedMap::path);
        if (entry.active.isEmpty() || active == maps.end() || active->is_from_navit) continue;
        entry.accepted = {
            .key = active->key,
            .manifest = active->key.isEmpty() ? active->manifest : QByteArray(),
            .name = active->maker};
    }
    if (list.regions != installed().regions) change([&](InstalledMaps &all) { all.regions = std::move(list.regions); });
    return {};
}

/**
 * @brief Whether a map can be deleted because there is another one
 * @param folder The one that stays, with its path
 */
bool MapStore::hasAsMuch(const QString &folder, const QString &other) const {
    const std::shared_ptr<const RegionPackage> here = RegionPackage::open(folder, m_options.reader).package,
                                               there = RegionPackage::open(other, m_options.reader).package;
    if (!here) return false;
    if (!there) return InstalledMaps::buildOf(QFileInfo(other).fileName()) <= here->build;
    if (here->build < there->build || (there->search && !here->search)) return false;
    if (const auto &routes = there->routing; routes) {
        if (!here->routing || (routes->joins && !here->routing->joins)) return false;
        if (here->routing->variant != routes->variant && here->routing->variant != QLatin1String("all")) return false;
    }
    /* the copy of a damaged map isn't better than that one */
    const QStringList lost = wrongSizes(other);
    return std::ranges::all_of(wrongSizes(folder), [&](const QString &file) { return lost.contains(file); });
}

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

/** Whether a copy is really on the disk like that. The one from before stays only if it is better. */
MapProblem MapStore::checkCopy(
    const QString &from, const QString &to, const QString &region, const MapWatcher &watcher) const {
    const MapProblem damaged(MapFailure::DamagedCopy, region);
    for (const char *file_name : {"manifest.json", "manifest.json.sig", "manifest.json.pub"}) {
        const QString name = u'/' + QString::fromLatin1(file_name);
        if (is_there(from + name) && DiskFiles::MediumReader::readAll(to + name) != read_small_file(from + name))
            return QFileInfo(to).isDir() ? damaged : MapFailure::NoStorage;
    }
    const QStringList wrong = check(to, watcher);
    if (*watcher.stop) return MapFailure::Stopped;
    if (wrong.isEmpty()) return {};
    if (!QFileInfo(to).isDir()) return MapFailure::NoStorage;
    const QStringList lost = check(from, {.stop = watcher.stop});
    if (*watcher.stop) return MapFailure::Stopped;
    if (!QFileInfo(from).isDir()) return MapFailure::NoStorage;
    return std::ranges::all_of(wrong, [&](const QString &file) { return lost.contains(file); }) ? MapProblem()
                                                                                                : damaged;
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
    if (!maps.broken.empty()) return {MapFailure::NotUsable, maps.broken.begin()->first};

    /* What is here already stays only if it is really all right. The other one is deleted later. */
    std::vector<std::pair<QString, qint64>> known;
    qint64 checked = 0, all_checked = 0;
    for (const auto &[region, found] : maps.found) {
        const QString active = this->region(region).active;
        if (active.isEmpty() || !hasAsMuch(path(region, active), found.folder)) continue;
        qint64 size = 0;
        for (const char *name : map_files) size += QFileInfo(path(region, active) + u'/' + QLatin1String(name)).size();
        known.emplace_back(region, size);
        all_checked += size;
    }
    QStringList stays;
    for (const auto &[region, size] : known) {
        const MapWatcher checking{.stop = watcher.stop, .progress = [&](qint64 done, qint64) {
                                      if (watcher.progress) watcher.progress(checked + done, all_checked);
                                  }};
        const bool is_intact = check(path(region, this->region(region).active), checking).isEmpty();
        if (*watcher.stop) return MapFailure::Stopped;
        if (is_intact) stays << region;
        checked += size;
    }

    std::vector<Copy> copies;
    qint64 total = 0, needed = 0;
    for (const auto &[region, found] : maps.found) {
        if (!InstalledMaps::isRegion(region) || stays.contains(region)) continue;
        const InstalledRegion here = this->region(region);
        const qint64 build = found.package->build;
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
        total += 2 * copy.size; /* written, and then read again */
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
        const auto checked = [&](const QString &folder) {
            at("check a copy");
            const MapWatcher checking{.stop = watcher.stop, .progress = [&](qint64 bytes, qint64) {
                                          if (watcher.progress) watcher.progress(done + bytes, total);
                                      }};
            const MapProblem ret = checkCopy(copy.from, folder, copy.region, checking);
            done += copy.size;
            if (!ret && watcher.progress) watcher.progress(done, total);
            return ret;
        };
        if (is_there(place)) {
            /* from an earlier try, it may have ended before everything was on the disk */
            done += copy.size;
            if (const MapProblem problem = checked(place)) return problem;
            continue;
        }
        at("make the folders of a copy");
        if (is_there(parent) ? !DiskFiles::isRealFolder(parent) : !QDir().mkdir(parent))
            return is_there(parent) ? MapFailure::UnsafeFolder : writeError();
        if (is_there(part) ? !DiskFiles::isRealFolder(part) : !QDir().mkdir(part))
            return is_there(part) ? MapFailure::UnsafeFolder : writeError();
        if (const MapProblem problem = copyMap(copy.from, part, watcher, done, total)) return problem;
        if (const MapProblem problem = checked(part)) return problem;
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
        if (!entry.active.isEmpty() && !there.isEmpty() &&
            hasAsMuch(target.path(region, there), path(region, entry.active)))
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
    const bool is_waiting = std::ranges::any_of(left.regions, [](const auto &entry) {
        return !entry.second.garbage.isEmpty() || !entry.second.active.isEmpty();
    });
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
