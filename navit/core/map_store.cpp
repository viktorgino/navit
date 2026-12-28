#include "core/map_store.h"

#include <algorithm>
#include <array>
#include <limits>
#include <utility>

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QStorageInfo>
#include <QThread>

#include "core/logging.h"
#include "core/map_file.h"
#include "core/map_set.h"
#include "core/place_index.h"
#include "core/signature.h"
#include "core/translations.h"
#include "core/unpacker.h"

static const auto part_suffix = QLatin1String(".part");
static const auto old_suffix = QLatin1String(".old");
static const auto download_suffix = QLatin1String(".download");
static const auto unpacking_suffix = QLatin1String(".unpacking");
static const auto manifest_name = QLatin1String("manifest.json");
static const auto signature_name = QLatin1String("manifest.json.sig");
static const auto key_name = QLatin1String("manifest.json.pub");

static constexpr qint64 block_size = 1024 * 1024;

#pragma region Texts

struct FailureName {
    MapFailure failure;
    const char *name;
};
/** They are in installed.json, so they never change */
static constexpr FailureName failure_names[] = {
    {MapFailure::Download, "download"},
    {MapFailure::NoSpace, "no-space"},
    {MapFailure::TooLargeForDisk, "too-large"},
    {MapFailure::NoStorage, "no-storage"},
    {MapFailure::WriteError, "write-error"},
    {MapFailure::InUse, "in-use"},
    {MapFailure::NewerVersion, "newer-version"},
    {MapFailure::UnsafeFolder, "unsafe-folder"},
    {MapFailure::Damaged, "damaged"},
    {MapFailure::WrongSignature, "wrong-signature"},
    {MapFailure::Unsigned, "unsigned"},
    {MapFailure::Older, "older"},
    {MapFailure::NotUsable, "not-usable"},
    {MapFailure::LessThanNow, "less-than-now"},
    {MapFailure::NoFile, "no-file"},
    {MapFailure::DamagedFile, "damaged-file"},
    {MapFailure::DamagedCopy, "damaged-copy"},
    {MapFailure::OtherMaps, "other-maps"},
};

QString MapProblem::nameOf(MapFailure failure) {
    const auto *const found = std::ranges::find(failure_names, failure, &FailureName::failure);
    return found == std::end(failure_names) ? QString() : QString::fromLatin1(found->name);
}

MapFailure MapProblem::fromName(const QString &name) {
    if (name.isEmpty()) return MapFailure::None;
    const auto *const found = std::ranges::find(failure_names, name, &FailureName::name);
    return found == std::end(failure_names) ? MapFailure::Unknown : found->failure;
}

QString MapProblem::text() const {
    using Translations::translate;
    QString ret;
    switch (failure) {
        case MapFailure::None:
        case MapFailure::Stopped:
            return {};
        case MapFailure::Download: {
            DownloadStatus status;
            status.failure = download;
            status.missing = missing;
            ret = status.text();
            if (ret.isEmpty()) ret = translate("The map couldn't be downloaded.");
            break;
        }
        case MapFailure::NoSpace:
            ret = missing > 0 ? translate("There isn't enough space for the map, %1 MB more are needed.")
                                    .arg((missing + 999'999) / 1'000'000)
                              : translate("There isn't enough space for the map.");
            break;
        case MapFailure::TooLargeForDisk:
            ret = translate("The storage can't have files that are as large as this map.");
            break;
        case MapFailure::NoStorage:
            ret = translate("The storage with the maps isn't there.");
            break;
        case MapFailure::WriteError:
            ret = translate("The map can't be written to the storage.");
            break;
        case MapFailure::InUse:
            ret = translate("Another Navit is changing the maps.");
            break;
        case MapFailure::NewerVersion:
            ret = translate("The maps were installed by a newer version of Navit.");
            break;
        case MapFailure::UnsafeFolder:
            ret = translate("There is something else where the map should be.");
            break;
        case MapFailure::Damaged:
            ret = translate("The map from the server is damaged.");
            break;
        case MapFailure::WrongSignature:
            ret = translate("The signature is wrong. Somebody may have changed the map.");
            break;
        case MapFailure::Unsigned:
            ret = translate("The list of maps has no signature.");
            break;
        case MapFailure::Older:
            ret = translate("The server has an older list of maps than the last one.");
            break;
        case MapFailure::NotUsable:
            ret = translate("Navit can't use this map.");
            break;
        case MapFailure::LessThanNow:
            ret = translate("The new map has less than the one that is installed.");
            break;
        case MapFailure::NoFile:
            ret = translate("The file with the map can't be read any more.");
            break;
        case MapFailure::DamagedFile:
            ret = translate("The file with the map is damaged or incomplete.");
            break;
        case MapFailure::DamagedCopy:
            ret = translate("The copy of the map is damaged.");
            break;
        case MapFailure::OtherMaps:
            ret = translate("There are maps of somebody else.");
            break;
        case MapFailure::Unknown:
            ret = translate("The map couldn't be installed.");
            break;
    }
    return detail.isEmpty() ? ret : ret + QStringLiteral(" (") + detail + u')';
}

#pragma endregion
#pragma region Files

static QByteArray hex_hash(const QByteArray &data) {
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex();
}

/** @return Nothing if it can't be read, a small file is expected */
static QByteArray read_all(const QString &name) {
    QFile file(name);
    return file.open(QIODevice::ReadOnly) ? file.read(16'000'000) : QByteArray();
}

static bool exists(const QString &name) { return QFileInfo::exists(name) || DiskFiles::isLink(name); }

/** @brief Counts the bytes of several files for a MapWatcher */
class ByteCounter {
   public:
    ByteCounter(const MapWatcher &watcher, qint64 total) : m_watcher(watcher), m_total(total) {}

    void add(qint64 bytes) {
        m_done += bytes;
        if (m_watcher.progress) m_watcher.progress(m_done, m_total);
    }
    qint64 done() const { return m_done; }
    void set(qint64 bytes) { add(bytes - m_done); }
    bool isStopped() const { return *m_watcher.stop; }

   private:
    const MapWatcher &m_watcher;
    const qint64 m_total;
    qint64 m_done = 0;
};

/** @return Whether a file is on the disk as it should be */
static bool is_intact(const QString &name, const PackageFile &expected, ByteCounter &counter) {
    const qint64 end = counter.done() + expected.size;
    DiskFiles::MediumReader reader;
    bool ret = false;
    if (QFileInfo(name).size() == expected.size && reader.open(name)) {
        QCryptographicHash hash(QCryptographicHash::Sha256);
        while (!counter.isStopped()) {
            const std::optional<QByteArrayView> part = reader.next();
            if (!part) break;
            if (part->isEmpty()) {
                ret = hash.result().toHex() == expected.sha256;
                break;
            }
            hash.addData(*part);
            counter.add(part->size());
        }
    }
    if (!counter.isStopped()) counter.set(end);
    return ret;
}

/** @brief Read a file, and write it to another one if there is one
 * @return Whether it is the right one */
static bool read_file(const QString &name, const PackageFile &expected, ByteCounter &counter, QFile *target = nullptr) {
    QFile file(name);
    const qint64 end = counter.done() + expected.size;
    bool ret = false;
    if (file.size() == expected.size && file.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) {
        QCryptographicHash hash(QCryptographicHash::Sha256);
        QByteArray block(block_size, Qt::Uninitialized);
        qint64 left = expected.size;
        while (left > 0 && !counter.isStopped()) {
            const qint64 size = file.read(block.data(), std::min<qint64>(block_size, left));
            if (size <= 0 || (target && target->write(block.constData(), size) != size)) break;
            hash.addData(QByteArrayView(block.constData(), size));
            left -= size;
            counter.add(size);
        }
        ret = left == 0 && hash.result().toHex() == expected.sha256;
    }
    if (!counter.isStopped()) counter.set(end);
    return ret;
}

static constexpr const char *part_names[] = {"tiles.pmtiles", "search.sqlite", "routing.tar"};

/** The files that can be in a folder. Everything else isn't from Navit. */
static QStringList known_files() {
    QStringList ret;
    /* while they are copied from another drive */
    for (const QString &name : {QString(signature_name), QString(key_name), QString(manifest_name)})
        ret << name << name + unpacking_suffix;
    for (const char *name : part_names) {
        const QString file = QString::fromLatin1(name);
        ret << file << file + download_suffix << file + unpacking_suffix;
    }
    /* the ones of the Downloader */
    const QStringList files = ret;
    for (const QString &file : files) {
        for (const char *end : {".partial", ".partial.json", ".partial.json.new"}) ret << file + QLatin1String(end);
    }
    return ret;
}

#pragma endregion

MapStore::MapStore(const QString &folder, MapStoreOptions options)
    : m_folder(QDir::cleanPath(folder)), m_options(std::move(options)) {}

QString MapStore::path(const QString &region, const QString &folder) const {
    return m_folder + u'/' + region + (folder.isEmpty() ? QString() : u'/' + folder);
}

#pragma region Record

InstalledMaps MapStore::installed() const {
    const std::lock_guard lock(m_mutex);
    return m_installed;
}

InstalledRegion MapStore::region(const QString &id) const {
    const std::lock_guard lock(m_mutex);
    const auto found = m_installed.regions.find(id);
    return found == m_installed.regions.end() ? InstalledRegion() : found->second;
}

void MapStore::change(const std::function<void(InstalledMaps &)> &function) {
    const std::lock_guard lock(m_mutex);
    function(m_installed);
    std::erase_if(m_installed.regions, [](const auto &entry) { return entry.second.isEmpty(); });
    m_version++;
}

MapFailure MapStore::save() {
    const std::lock_guard writing(m_writing);
    const MapFailure ret = saveLocked();
    /* the other one means that the folder isn't open */
    if (ret != MapFailure::NoStorage) m_save_failure = ret;
    return ret;
}

/** Write it as installed.json.new */
bool MapStore::writeList(const QByteArray &json) {
    const QString file = m_folder + QStringLiteral("/installed.json"), next = file + QStringLiteral(".new"),
                  last = file + QStringLiteral(".last");
    const auto write = [&] {
        if ((!m_options.before_list || m_options.before_list()) && DiskFiles::write(next, json)) return true;
        DiskFiles::remove(next);
        return false;
    };
    at("write the list");
    if (write()) return true;
    /* If the disk is full, the last list is in the way: it needs as much space as this one. It must not be the only
     * good one. */
    if (writeError().failure != MapFailure::NoSpace || !m_has_good_file || !QFileInfo::exists(last) ||
        read_all(file) != m_content)
        return false;
    at("delete the last list");
    return DiskFiles::remove(last) && write();
}

MapFailure MapStore::saveLocked() {
    if (!m_is_open) return MapFailure::NoStorage;
    InstalledMaps now;
    qint64 version = 0;
    {
        const std::lock_guard lock(m_mutex);
        if (m_version == m_saved) return MapFailure::None;
        now = m_installed;
        version = m_version;
    }
    const QByteArray json = now.toJson();
    if (!isSameStorage()) return closeOther();
    const QString file = m_folder + QStringLiteral("/installed.json"), next = file + QStringLiteral(".new");
    if (json != m_content) {
        if (!writeList(json)) return writeError().failure;
        at("keep the last list");
        /* a damaged one must not replace a good one */
        if (m_has_good_file && QFileInfo::exists(file) && !DiskFiles::rename(file, file + QStringLiteral(".last")))
            return writeError().failure;
        at("use the new list");
        if (!DiskFiles::rename(next, file)) {
            if (m_has_good_file) DiskFiles::rename(file + QStringLiteral(".last"), file);
            return writeError().failure;
        }
        m_content = json;
        m_on_disk = std::move(now);
        m_has_good_file = true;
        at("flush the list");
        if (!DiskFiles::syncFolder(m_folder)) return writeError().failure;
        at("after the list");
    }
    m_saved = version;
    return MapFailure::None;
}

#pragma endregion
#pragma region Start and end

bool MapStore::isUsed() const {
    const QString file = m_folder + QStringLiteral("/installed.json");
    return QFileInfo::exists(file) || QFileInfo::exists(file + QStringLiteral(".last"));
}

MapFailure MapStore::open() {
    const std::lock_guard writing(m_writing);
    if (m_is_open && !isSameStorage()) closeOther();
    return m_is_open ? MapFailure::None : openLocked();
}

bool MapStore::isOpen() {
    const std::lock_guard writing(m_writing);
    return m_is_open;
}

MapFailure MapStore::openLocked() {
    const bool is_there = QFileInfo(m_folder).isDir();
    /* A folder that has vanished was on a disk that has vanished. A new one with the same name would be on the disk
     * below it. */
    if (!is_there && (m_was_there || !m_options.may_create_folder || !QDir().mkpath(m_folder)))
        return MapFailure::NoStorage;
    /* the same if there is an empty folder now, like the place for a card that was removed */
    if (!m_content.isEmpty() && !isUsed()) return MapFailure::NoStorage;
    m_was_there = true;
    const DiskFiles::FolderLock::Result taken = m_lock.take(m_folder);
    InstalledMaps installed = InstalledMaps::read(m_folder);
    if (taken != DiskFiles::FolderLock::Result::Taken || installed.condition == InstalledMaps::Condition::Newer) {
        m_lock.release();
        const bool is_newer = installed.condition == InstalledMaps::Condition::Newer;
        /* nothing can be changed, but the user can see what is there */
        const std::lock_guard shown(m_mutex);
        m_installed = std::move(installed);
        m_saved = ++m_version;
        return is_newer                                       ? MapFailure::NewerVersion
               : taken == DiskFiles::FolderLock::Result::Held ? MapFailure::InUse
                                                              : MapFailure::WriteError;
    }
    m_content = read_all(m_folder + QStringLiteral("/installed.json"));
    m_has_good_file = installed.condition == InstalledMaps::Condition::Good && !installed.is_last;
    /* what was left by a power loss */
    if (!installed.is_last) DiskFiles::remove(m_folder + QStringLiteral("/installed.json.new"));
    const std::lock_guard lock(m_mutex);
    m_on_disk = installed;
    m_save_failure = MapFailure::None;
    m_installed = std::move(installed);
    m_saved = ++m_version;
    /* then there should be a good one again soon */
    if (m_installed.is_last) m_version++;
    m_is_open = true;
    return MapFailure::None;
}

/** Whether the folder is still the one that was opened. It could be the empty place where a disk was, or another disk.
 */
bool MapStore::isSameStorage() const {
    if (!QFileInfo(m_folder).isDir()) return false;
    const QByteArray now = read_all(m_folder + QStringLiteral("/installed.json"));
    if (now == m_content) return true;
    /* the last try to write it has only come half way */
    return now.isEmpty() && read_all(m_folder + QStringLiteral("/installed.json.last")) == m_content;
}

/** Nothing is written to a folder that isn't the one from before. The next open() reads what is there. */
MapFailure MapStore::closeOther() {
    qCWarning(lcCore) << "The folder of the maps isn't the same any more:" << m_folder;
    m_lock.release();
    m_is_open = false;
    return MapFailure::NoStorage;
}

MapStore::Maps MapStore::findAll() const {
    const InstalledMaps installed = this->installed();
    Maps ret;
    QStringList regions = QDir(m_folder).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    /* Somebody can have deleted the whole folder of a region. If the list isn't there either, it is the storage that is
     * missing. */
    if (isUsed()) {
        for (const auto &[region, entry] : installed.regions) {
            if (!regions.contains(region)) regions << region;
        }
    }
    for (const QString &region : std::as_const(regions)) {
        const auto known = installed.regions.find(region);
        const InstalledRegion entry = known == installed.regions.end() ? InstalledRegion() : known->second;
        const QStringList finished = InstalledMaps::finishedFolders(m_folder, region);
        if (!entry.active.isEmpty() && !finished.contains(entry.active))
            ret.broken[region] = {
                entry.active, RegionPackage::open(path(region, entry.active), m_options.reader).error};
        for (const QStringList &builds : InstalledMaps::foldersToOpen(entry, finished)) {
            for (const QString &folder : builds) {
                const RegionPackageResult result = RegionPackage::open(path(region, folder), m_options.reader);
                if (result.package) {
                    Found found{
                        .folder = path(region, folder), .is_own = entry.isOwn(folder), .package = result.package};
                    found.is_foreign = found.is_own && !isFromNavit(
                                                           read_all(found.folder + u'/' + manifest_name),
                                                           read_all(found.folder + u'/' + signature_name));
                    if (found.is_own) found.damaged = wrongSizes(found.folder);
                    const RegionPackage &package = *result.package;
                    found.size = QFileInfo(found.folder + u'/' + manifest_name).size() + package.tiles.size +
                                 (package.search ? package.search->size : 0) +
                                 (package.routing ? package.routing->size : 0);
                    /* the same rule as when they are opened: the newest one. It can be in any folder. */
                    Found &best = ret.found[package.region];
                    if (!best.package || best.package->build < package.build) best = std::move(found);
                    break;
                }
                if (folder == entry.active) ret.broken[region] = {folder, result.error};
            }
        }
    }
    ret.knows_use = m_knows_use;
    ret.is_there = isUsed();
    if (m_in_use.isEmpty()) return ret;
    QStringList others = m_in_use;
    for (auto &[region, found] : ret.found)
        found.is_used = others.removeAll(QFileInfo(found.folder).canonicalFilePath()) > 0;
    /* empty if the folder isn't there, then none of them is in it */
    const QString all = QFileInfo(m_folder).canonicalFilePath();
    ret.uses_others = !all.isEmpty() &&
                      std::ranges::any_of(others, [&](const QString &folder) { return folder.startsWith(all + u'/'); });
    return ret;
}

/** The search or the routes can be missing without a reason that a manifest or another version of Navit has */
QStringList MapStore::wrongSizes(const QString &folder) const {
    QStringList ret;
    const PackageContent content = RegionPackage::describe(
        read_all(folder + u'/' + manifest_name), InstalledMaps::kindOf(QFileInfo(folder).fileName()), m_options.reader);
    for (const PackageFile &file : content.files) {
        if (QFileInfo(folder + u'/' + file.name).size() != file.size) ret << file.name;
    }
    return ret;
}

void MapStore::setInUse(const QStringList &folders) {
    m_knows_use = true;
    m_in_use.clear();
    for (const QString &folder : folders) {
        if (const QString path = QFileInfo(folder).canonicalFilePath(); !path.isEmpty()) m_in_use << path;
    }
}

bool MapStore::isInUse(const QString &path) const {
    return !m_knows_use || m_in_use.contains(QFileInfo(path).canonicalFilePath());
}

void MapStore::cleanUp() {
    if (!isOpen() || open() != MapFailure::None) return;
    for (const auto &[region, entry] : installed().regions) {
        /* only the last step is missing */
        if (entry.wanted && !entry.wanted->folder.isEmpty() &&
            DiskFiles::isRealFolder(path(region, entry.wanted->folder)))
            finishLastStep(region, entry.wanted->folder, {});
    }
    for (const auto &[region, entry] : installed().regions) {
        /* the program has opened the new one, so the ones before it aren't needed any more */
        if (entry.previous.isEmpty() || entry.active.isEmpty() || !m_knows_use || !isInUse(path(region, entry.active)))
            continue;
        change([&](InstalledMaps &all) {
            InstalledRegion &changed = all.regions[region];
            changed.garbage << changed.previous;
            changed.garbage.removeDuplicates();
            changed.previous.clear();
        });
    }
    if (save() != MapFailure::None && (!deleteForTheList() || save() != MapFailure::None)) return;
    for (const auto &[region, entry] : installed().regions) {
        for (const QString &folder : entry.garbage) {
            if (folder == entry.active || isInUse(path(region, folder)) || !deleteFolder(region, folder)) continue;
            at("forget a deleted folder");
            change([&](InstalledMaps &all) { all.regions[region].garbage.removeAll(folder); });
        }
        /* only if there is nothing in it, and Navit has nothing to do with it any more */
        const QString parent = path(region);
        if (this->region(region).isEmpty() && DiskFiles::isRealFolder(parent)) QDir().rmdir(parent);
    }
    save();
}

/**
 * There is no space to write what has changed. The user has cancelled or removed something to get some, so that is done
 * first where it does no harm: the list on the disk doesn't use these folders. After a restart it would only load them
 * again.
 *
 * @return Whether something was deleted
 */
bool MapStore::deleteForTheList() {
    InstalledMaps last;
    {
        const std::lock_guard writing(m_writing);
        if (!m_is_open || !isSameStorage()) return false;
        last = m_on_disk;
    }
    bool ret = false;
    for (const auto &[region, entry] : installed().regions) {
        const InstalledRegion &before = last.regions[region];
        for (const QString &folder : entry.garbage) {
            if (folder == entry.active || folder == before.active || !before.isOwn(folder) ||
                isInUse(path(region, folder)))
                continue;
            ret |= deleteFolder(region, folder);
        }
    }
    return ret;
}

/** @return Whether nothing of Navit is left there */
bool MapStore::deleteFolder(const QString &region, const QString &folder) {
    if (!InstalledMaps::isRegion(region) || !InstalledMaps::isFolder(folder)) return false;
    /* Behind a link there can be anything. Navit doesn't make links, so this isn't its folder any more. */
    const auto isForeign = [](const QString &name) {
        if (!exists(name) || DiskFiles::isRealFolder(name)) return false;
        qCWarning(lcCore) << "Not deleting" << name << "because it isn't a folder of Navit";
        return true;
    };
    if (isForeign(path(region))) return true;
    const QString name = path(region, folder);
    const auto deleteFiles = [&](const QString &path) {
        if (!exists(path) || isForeign(path)) return true;
        bool ret = true;
        for (const QString &file : known_files()) {
            if (exists(path + u'/' + file)) at("delete a file");
            ret &= DiskFiles::remove(path + u'/' + file);
        }
        if (ret && !DiskFiles::tryOften([&] { return QDir().rmdir(path) || !exists(path); }))
            qCWarning(lcCore) << "There is something else in the old folder" << path;
        return ret;
    };
    if (!deleteFiles(name + old_suffix)) return false;
    if (exists(name) && !isForeign(name)) {
        /* so that nobody opens it when only a part of it is there */
        at("rename an old folder");
        if (exists(name + old_suffix) || !DiskFiles::rename(name, name + old_suffix)) return false;
        DiskFiles::syncFolder(path(region));
        if (!deleteFiles(name + old_suffix)) return false;
    }
    return deleteFiles(name + part_suffix);
}

#pragma endregion
#pragma region Space

qint64 MapStore::freeSpace() const {
    if (m_options.free_space) return m_options.free_space();
    QString folder = m_folder;
    /* it is made together with the first map */
    while (m_options.may_create_folder && !QFileInfo::exists(folder)) {
        const QString parent = QFileInfo(folder).path();
        if (parent == folder) break;
        folder = parent;
    }
    return QStorageInfo(folder).bytesAvailable();
}

qint64 MapStore::loadedSize(const QString &region) const {
    const InstalledRegion entry = this->region(region);
    if (!entry.wanted || entry.wanted->folder.isEmpty()) return 0;
    const QString part = path(region, entry.wanted->folder) + part_suffix;
    qint64 ret = 0;
    for (const char *part_name : part_names) {
        const QString name = QString::fromLatin1(part_name), file = part + u'/' + name;
        /* the same file has two names after takeOver(), so it doesn't need any space */
        const qint64 finished = QFileInfo(file).size();
        if (entry.active.isEmpty() || finished != QFileInfo(path(region, entry.active) + u'/' + name).size())
            ret += finished;
        ret += QFileInfo(file + download_suffix).size() + QFileInfo(file + unpacking_suffix).size() +
               QFileInfo(file + download_suffix + QStringLiteral(".partial")).size();
    }
    return ret;
}

qint64 MapStore::largestFile() const {
    if (m_options.largest_file) return m_options.largest_file;
    const QByteArray type = QStorageInfo(m_folder).fileSystemType().toLower();
    const bool is_fat = type == "fat32" || type == "fat" || type == "vfat" || type == "msdos";
    return is_fat ? (qint64(1) << 32) - 1 : std::numeric_limits<qint64>::max();
}

/** @param needed What should have been written, 0 if it isn't much */
MapProblem MapStore::writeError(qint64 needed) const {
    if (!QFileInfo(m_folder).isDir()) return MapFailure::NoStorage;
    const qint64 available = freeSpace();
    /* the system needs a few blocks for itself */
    if (available >= 0 && available < needed + 2 * block_size) {
        MapProblem ret(MapFailure::NoSpace);
        ret.missing = needed + std::max(m_options.reserve, 2 * block_size) - available;
        return ret;
    }
    return MapFailure::WriteError;
}

/**
 * @brief Compare what is free with the most that is needed at any time, and a reserve
 *
 * The downloads are all there before the first one is unpacked. Each of them is deleted when that is done.
 */
MapProblem MapStore::checkSpace(
    const QString &part, const std::vector<PackageFile> &copies, const std::vector<PackageFile> &files) const {
    qint64 used = 0;
    for (const PackageFile &file : copies) used += file.size;
    for (const PackageFile &file : files) {
        const QString name = part + u'/' + file.name + download_suffix;
        const qint64 loaded = std::max(QFileInfo(name).size(), QFileInfo(name + QStringLiteral(".partial")).size());
        used += std::max<qint64>(file.download_size - loaded, 0);
        if (const qint64 largest = std::max(file.size, file.download_size); largest > largestFile())
            return {MapFailure::TooLargeForDisk, file.name};
    }
    for (const PackageFile &file : copies) {
        if (file.size > largestFile()) return {MapFailure::TooLargeForDisk, file.name};
    }
    qint64 most = used;
    for (const PackageFile &file : files) {
        if (!file.is_packed) continue;
        used += file.size;
        most = std::max(most, used);
        used -= file.download_size;
    }
    const qint64 available = freeSpace();
    if (available < 0 || available >= most + m_options.reserve) return {};
    MapProblem ret(MapFailure::NoSpace);
    ret.missing = most + m_options.reserve - available;
    return ret;
}

#pragma endregion
#pragma region Installing

QString MapStore::freeFolderName(const QString &region, const InstalledRegion &entry) const {
    /* There can be one of the user, or one that is damaged but still open */
    for (int number = 1; number < 100; number++) {
        const QString ret = InstalledMaps::folderName(entry.wanted->build, entry.wanted->kind, number);
        const QString name = path(region, ret);
        if (!entry.isOwn(ret) && !exists(name) && !exists(name + part_suffix) && !exists(name + old_suffix)) return ret;
    }
    return {};
}

/** The names are fixed ones. The address of the manifest is a file, so on a server they are beside it. */
static QUrl addressBeside(const QUrl &manifest, const QString &name) {
    if (const QString file = WaypackFile::pathOf(manifest); !file.isEmpty()) return WaypackFile::addressOf(file, name);
    return name == manifest_name ? manifest : manifest.resolved(QUrl(name));
}

MapStore::Begun MapStore::begin(const QString &region, const MapWatcher &watcher) {
    Begun ret;
    InstalledRegion entry = this->region(region);
    /* cleanUp() was faster */
    if (!entry.wanted) return {{}, true, {}};
    if (!InstalledMaps::isRegion(region)) return {MapFailure::Unknown};
    if (const MapFailure failure = open(); failure != MapFailure::None) return {failure};
    /* the names of old folders are free again after that, and it could finish this one */
    cleanUp();
    entry = this->region(region);
    if (!entry.wanted) return {{}, true, {}};
    const QString parent = path(region);
    if (exists(parent) && !DiskFiles::isRealFolder(parent)) return {MapFailure::UnsafeFolder};

    if (const QString folder = entry.wanted->folder; !folder.isEmpty() && exists(path(region, folder))) {
        const MapProblem problem = finishLastStep(region, folder, watcher);
        if (!problem) return {{}, true, {}};
        if (problem.failure != MapFailure::Damaged) return {problem};
        /* it was damaged since then, so another one is needed */
        change([&](InstalledMaps &all) {
            InstalledRegion &changed = all.regions[region];
            changed.garbage << folder;
            if (changed.wanted && changed.wanted->folder == folder) changed.wanted->folder.clear();
        });
        entry = this->region(region);
        if (!entry.wanted) return {MapFailure::Stopped};
    }
    if (entry.wanted->folder.isEmpty()) {
        const QString folder = freeFolderName(region, entry);
        if (folder.isEmpty()) return {MapFailure::UnsafeFolder};
        change([&](InstalledMaps &all) {
            const auto found = all.regions.find(region);
            if (found != all.regions.end() && found->second.wanted == entry.wanted)
                found->second.wanted->folder = folder;
        });
        if (this->region(region).wanted.value_or(WantedMap()).folder != folder) return {MapFailure::Stopped};
        entry.wanted->folder = folder;
    }
    /* it is in the list before it exists, so it can be deleted later in any case */
    if (const MapFailure failure = save(); failure != MapFailure::None) return {failure};
    at("make the folders");
    const QString part = path(region, entry.wanted->folder) + part_suffix;
    if (!exists(parent) && !QDir().mkdir(parent)) return {writeError()};
    at("make the folder of the build");
    if (exists(part) && !DiskFiles::isRealFolder(part)) return {MapFailure::UnsafeFolder};
    if (!exists(part) && !QDir().mkdir(part)) return {writeError()};
    at("load the manifest");
    ret.manifest = {
        addressBeside(entry.wanted->manifest, manifest_name), entry.wanted->manifest_size,
        entry.wanted->manifest_sha256, part + u'/' + manifest_name};
    return ret;
}

bool MapStore::isFromNavit(const QByteArray &manifest, const QByteArray &signature) const {
    const auto fits = [&](const QByteArray &known) { return Signature::fits(manifest, signature, known); };
    return !signature.isEmpty() &&
           (std::ranges::any_of(Signature::knownKeys(), fits) || std::ranges::any_of(m_options.keys, fits));
}

/** Read the manifest of the wanted build, and find out who has made it */
MapStore::Content MapStore::readContent(
    const QString &region, const QString &path, const QByteArray &accepted_key) const {
    Content ret;
    const InstalledRegion entry = this->region(region);
    if (!entry.wanted) return {.problem = MapFailure::Stopped};
    const WantedMap &wanted = *entry.wanted;
    const QByteArray manifest = read_all(path + u'/' + manifest_name);
    if (hex_hash(manifest) != wanted.manifest_sha256) return {.problem = {MapFailure::Damaged, manifest_name}};
    ret.package = RegionPackage::describe(manifest, wanted.kind, m_options.reader);
    /* who has made it is the first question, everything else can be wrong because of that */
    const QByteArray signature = QByteArray::fromHex(wanted.signature), key = QByteArray::fromHex(wanted.key);
    if (!isFromNavit(manifest, signature)) {
        if (!signature.isEmpty() && !Signature::fits(manifest, signature, key))
            return {.problem = MapFailure::WrongSignature};
        ret.maker = {
            signature.isEmpty() ? QByteArray() : wanted.key,
            signature.isEmpty() ? wanted.manifest_sha256 : QByteArray(),
            ret.package.package ? ret.package.package->maker : QString()};
        const bool was_accepted = signature.isEmpty() ? entry.accepted.manifest == wanted.manifest_sha256
                                                      : entry.accepted.key == wanted.key || accepted_key == wanted.key;
        if (!wanted.is_accepted && !was_accepted) {
            ret.question = MakerQuestion{
                .maker = ret.maker.name,
                .key = ret.maker.key,
                .manifest = wanted.manifest_sha256,
                .was_other = !entry.active.isEmpty(),
                .is_file = wanted.manifest.isLocalFile()};
        }
    }
    if (!ret.package.package)
        ret.problem = {MapFailure::NotUsable, ret.package.error};
    else if (ret.package.package->region != region || ret.package.package->build != wanted.build)
        ret.problem = {MapFailure::Damaged, manifest_name};
    return ret;
}

MapStore::Prepared MapStore::prepare(const QString &region, const QByteArray &accepted_key, const MapWatcher &watcher) {
    if (const MapFailure failure = open(); failure != MapFailure::None) return {failure};
    const InstalledRegion entry = this->region(region);
    if (!entry.wanted) return {MapFailure::Stopped};
    const QString part = path(region, entry.wanted->folder) + part_suffix;
    Content content = readContent(region, part, accepted_key);
    if (content.problem) return {content.problem};
    if (content.question) return {{}, content.question, {}};
    /* so that the folder is a complete package, which can be given to somebody else */
    const QByteArray signature = QByteArray::fromHex(entry.wanted->signature);
    const QByteArray key = QByteArray::fromHex(entry.wanted->key);
    if ((!signature.isEmpty() && !DiskFiles::write(part + u'/' + signature_name, signature)) ||
        (!key.isEmpty() && !DiskFiles::write(part + u'/' + key_name, key)))
        return {writeError()};
    /* An interrupted unpacking or copy begins again. What is left of it must not count as used space. */
    for (const char *name : part_names) {
        const QString file = part + u'/' + QLatin1String(name) + unpacking_suffix;
        if (!exists(file)) continue;
        at("delete an unfinished file");
        if (!DiskFiles::remove(file)) return {writeError()};
    }

    if (const RegionPackageResult active = RegionPackage::open(path(region, entry.active), m_options.reader);
        !entry.active.isEmpty() && active.package) {
        const RegionPackage &last = *active.package, &next = *content.package.package;
        const bool wants_routes = entry.wanted->kind != QLatin1String("none");
        if ((last.search && !next.search) || (last.routing && !next.routing && wants_routes))
            return {{MapFailure::LessThanNow, next.problem}};
    }
    std::vector<PackageFile> files = std::move(content.package.files);
    std::ranges::stable_sort(files, std::ranges::greater(), &PackageFile::size);
    if (const MapProblem problem = takeOver(region, part, files, watcher)) return {problem};
    Prepared ret;
    for (const PackageFile &file : files) {
        ret.files.push_back(
            {addressBeside(entry.wanted->manifest, file.download), file.download_size, file.download_sha256,
             part + u'/' + file.name + download_suffix});
    }
    at("load the files");
    return ret;
}

/**
 * @brief Find what is there already: from an earlier try, or the same files in the active build
 *
 * @param[in,out] files Only the ones that have to be loaded are left
 */
MapProblem MapStore::takeOver(
    const QString &region, const QString &part, std::vector<PackageFile> &files, const MapWatcher &watcher) {
    qint64 total = 0;
    for (const PackageFile &file : files) total += file.size;
    ByteCounter counter(watcher, total);
    const QString active = this->region(region).active;
    std::vector<PackageFile> known;
    if (!active.isEmpty() && DiskFiles::isRealFolder(path(region, active)))
        known =
            RegionPackage::describe(
                read_all(path(region, active) + u'/' + manifest_name), InstalledMaps::kindOf(active), m_options.reader)
                .files;
    std::vector<PackageFile> copies;
    std::erase_if(files, [&](const PackageFile &file) {
        const QString target = part + u'/' + file.name;
        if (exists(target)) {
            if (read_file(target, file, counter)) {
                /* it was unpacked already, but the program ended before this one was deleted */
                DiskFiles::remove(target + download_suffix);
                return true;
            }
            if (counter.isStopped()) return false;
            DiskFiles::remove(target);
        }
        const auto isSame = [&](const PackageFile &other) {
            return other.name == file.name && other.size == file.size && other.sha256 == file.sha256;
        };
        const QString source = path(region, active) + u'/' + file.name;
        if (std::ranges::none_of(known, isSame) || DiskFiles::isLink(source)) return false;
        /* it could have been damaged since then, that must not get into the new build as well */
        if (!read_file(source, file, counter)) return false;
        at("take over a file");
        if (!DiskFiles::addName(source, target)) copies.push_back(file);
        return true;
    });
    if (counter.isStopped()) return MapFailure::Stopped;
    if (const MapProblem problem = checkSpace(part, copies, files)) return problem;
    qint64 bytes = 0;
    for (const PackageFile &file : copies) bytes += file.size;
    ByteCounter copied(watcher, bytes);
    for (const PackageFile &file : copies) {
        const QString target = part + u'/' + file.name;
        QFile copy(target + unpacking_suffix);
        if (!copy.open(QIODevice::WriteOnly | QIODevice::Unbuffered) ||
            !read_file(path(region, active) + u'/' + file.name, file, copied, &copy) || !DiskFiles::sync(copy)) {
            copy.close();
            DiskFiles::remove(copy.fileName());
            return copied.isStopped() ? MapFailure::Stopped : writeError(file.size);
        }
        copy.close();
        if (!DiskFiles::rename(copy.fileName(), target)) return writeError();
    }
    return {};
}

MapProblem MapStore::copyFile(const DownloadRequest &request, const MapWatcher &watcher) const {
    if (QFileInfo(request.file).size() == request.size) {
        /* it is there already since an earlier try, so the stick isn't needed for it */
        ByteCounter counter(watcher, request.size);
        PackageFile expected;
        expected.size = request.size;
        expected.sha256 = request.sha256;
        if (read_file(request.file, expected, counter)) return {};
        if (counter.isStopped()) return MapFailure::Stopped;
        if (watcher.progress) watcher.progress(0, request.size);
    }

    const NoDiskDialogs quiet;
    const WaypackFile source(WaypackFile::pathOf(request.url));
    if (source.condition() == WaypackFile::Condition::Missing) return MapFailure::NoFile;
    const WaypackFile::Entry *const entry = source.find(request.url.fragment());
    if (!entry || entry->size != request.size) return MapFailure::DamagedFile;
    if (request.size > largestFile()) return {MapFailure::TooLargeForDisk, request.url.fragment()};

    const QString partial = request.file + QStringLiteral(".partial");
    at("copy a file");
    /* What is there of an earlier try can be damaged by a power loss, then it begins again */
    for (bool goes_on = QFileInfo(partial).size() > 0;; goes_on = false) {
        QFile file(source.path()), target(partial);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) return MapFailure::NoFile;
        if (!goes_on && !DiskFiles::remove(partial)) return writeError();
        if (!target.open(QIODevice::ReadWrite | QIODevice::Unbuffered)) return writeError(request.size);
        QCryptographicHash hash(QCryptographicHash::Sha256);
        QByteArray block(block_size, Qt::Uninitialized);
        qint64 done = 0, flushed = 0;
        const auto add = [&](qint64 size) {
            hash.addData(QByteArrayView(block.constData(), size));
            done += size;
            if (watcher.progress) watcher.progress(done, request.size);
        };
        while (goes_on && done < request.size && !*watcher.stop) {
            const qint64 size = target.read(block.data(), std::min<qint64>(block_size, request.size - done));
            if (size <= 0) break;
            add(size);
        }
        flushed = done;
        if (!target.seek(done) || !file.seek(entry->position + done)) return writeError(request.size);
        while (done < request.size) {
            if (*watcher.stop) return MapFailure::Stopped;
            const bool is_there = !m_options.before_read || m_options.before_read();
            const qint64 size =
                is_there ? file.read(block.data(), std::min<qint64>(block_size, request.size - done)) : -1;
            /* nearly always somebody has pulled out the stick */
            if (size <= 0) return size ? MapFailure::NoFile : MapFailure::DamagedFile;
            if (m_options.before_write && !m_options.before_write()) return writeError(request.size - done);
            if (target.write(block.constData(), size) != size) return writeError(request.size - done);
            add(size);
            /* at the end of a large file this would take a minute */
            if (done - flushed >= m_options.flush_size && !DiskFiles::sync(target)) return writeError();
            if (done - flushed >= m_options.flush_size) flushed = done;
        }
        if (hash.result().toHex() == request.sha256 && target.size() == request.size) {
            if (!DiskFiles::sync(target)) return writeError();
            target.close();
            at("use a copied file");
            return DiskFiles::rename(partial, request.file) ? MapProblem() : writeError();
        }
        target.close();
        DiskFiles::remove(partial);
        if (!goes_on) return {MapFailure::DamagedFile, request.url.fragment()};
    }
}

MapProblem MapStore::finish(const QString &region, const MapWatcher &watcher) {
    if (const MapFailure failure = open(); failure != MapFailure::None) return failure;
    const InstalledRegion entry = this->region(region);
    if (!entry.wanted) return MapFailure::Stopped;
    const QString folder = path(region, entry.wanted->folder), part = folder + part_suffix;
    Content content = readContent(region, part, entry.wanted->key);
    if (content.problem) return content.problem;
    std::vector<PackageFile> files = content.package.files;
    std::ranges::stable_sort(files, std::ranges::greater(), &PackageFile::size);
    qint64 total = 0;
    for (const PackageFile &file : files) total += file.size;
    ByteCounter counter(watcher, total);
    for (const PackageFile &file : files) {
        const QString target = part + u'/' + file.name, packed = target + download_suffix;
        const qint64 before = counter.done();
        if (!exists(packed)) {
            /* prepare() has checked this one already */
            if (QFileInfo(target).size() != file.size) return {MapFailure::Damaged, file.name};
            counter.set(before + file.size);
            continue;
        }
        at("unpack a file");
        if (file.is_packed) {
            const UnpackWatcher unpacking{
                .stop = watcher.stop.get(),
                .progress = [&](qint64 written) { counter.set(before + written); },
                .before_write = m_options.before_write};
            const UnpackResult result =
                unpack_file({packed, target + unpacking_suffix, file.size, file.sha256}, unpacking);
            switch (result) {
                case UnpackResult::Done:
                    break;
                case UnpackResult::Stopped:
                    return MapFailure::Stopped;
                case UnpackResult::Damaged:
                    DiskFiles::remove(packed);
                    return {MapFailure::Damaged, file.download};
                case UnpackResult::CantRead:
                case UnpackResult::CantWrite:
                    return writeError(file.size);
            }
            at("use an unpacked file");
            if (!DiskFiles::rename(target + unpacking_suffix, target)) return writeError();
            at("delete a packed file");
            if (!DiskFiles::remove(packed)) return writeError();
        }
        else if (!DiskFiles::rename(packed, target))
            return writeError();
        counter.set(before + file.size);
    }
    at("open the new map");
    if (const MapProblem problem = openAll(region, part, content.package, watcher)) return problem;
    at("flush the folder");
    if (!DiskFiles::syncFolder(part)) return writeError();
    at("rename the folder");
    /* On Windows a virus scanner can still read the new files. That takes some seconds at most. */
    QElapsedTimer timer;
    timer.start();
    while (!DiskFiles::rename(part, folder)) {
        if (*watcher.stop) return MapFailure::Stopped;
        if (timer.hasExpired(10000)) return writeError();
    }
    at("flush the folder of the region");
    if (!DiskFiles::syncFolder(path(region)) || !DiskFiles::syncFolder(m_folder)) return writeError();
    return activate(region, entry.wanted->folder, content);
}

/** Open all parts as Navit does it later, and find out whether everything is there that the manifest promises */
MapProblem MapStore::openAll(
    const QString &region, const QString &path, const PackageContent &content, const MapWatcher &watcher) const {
    QString problem;
    const Map map = Map::open({.type = QStringLiteral("package"), .path = path}, &problem);
    if (!map) return {MapFailure::Damaged, problem};
    const RegionPackage &found = *map.package(), &expected = *content.package;
    if (found.region != region || found.build != expected.build) return {MapFailure::Damaged, manifest_name};
    if ((expected.search && !found.search) || (expected.routing && !found.routing))
        return {MapFailure::Damaged, problem};
    const SearchStop stop(watcher.stop.get());
    const Map search = map.forUse(MapUse::Search);
    if (const PlaceIndex *index = search ? search.driver().placeIndex() : nullptr;
        index && found.search && !index->isIntact(stop))
        return stop.isCanceled() ? MapProblem(MapFailure::Stopped)
                                 : MapProblem(MapFailure::Damaged, Translations::translate("search"));
    return {};
}

/** The moment when the new build counts */
MapProblem MapStore::activate(const QString &region, const QString &folder, const Content &content) {
    const InstalledRegion before = this->region(region);
    bool is_wanted = false;
    const bool last_was_used = before.active.isEmpty() || isInUse(path(region, before.active));
    change([&](InstalledMaps &all) {
        InstalledRegion &entry = all.regions[region];
        /* it could have been cancelled since then */
        is_wanted = entry.wanted && entry.wanted->folder == folder;
        if (!is_wanted) return;
        if (!entry.active.isEmpty()) {
            /* If there are several updates before a restart, one map that was really used is enough as a reserve */
            const bool is_needed = last_was_used || entry.previous.isEmpty();
            (is_needed ? entry.previous : entry.garbage) << entry.active;
        }
        entry.active = folder;
        entry.garbage.removeAll(folder);
        entry.previous.removeAll(folder);
        entry.wanted.reset();
        /* Also if the maker was accepted together with the catalog: then updates don't ask without that catalog either
         */
        entry.accepted = content.maker;
    });
    if (!is_wanted) return MapFailure::Stopped;
    const MapFailure failure = save();
    if (failure == MapFailure::None) return {};
    /* the folder is ready, so the next try only needs this step */
    change([&](InstalledMaps &all) {
        InstalledRegion &entry = all.regions[region];
        if (entry.active == folder && !entry.wanted) entry = before;
    });
    return failure == MapFailure::NoSpace ? writeError() : MapProblem(failure);
}

/** The folder was finished, but the program ended before it was used. `Damaged` if that isn't possible any more. */
MapProblem MapStore::finishLastStep(const QString &region, const QString &folder, const MapWatcher &watcher) {
    const QString path = this->path(region, folder);
    if (!DiskFiles::isRealFolder(this->path(region)) || !DiskFiles::isRealFolder(path)) return MapFailure::UnsafeFolder;
    const InstalledRegion entry = this->region(region);
    const Content content = readContent(region, path, entry.wanted ? entry.wanted->key : QByteArray());
    if (content.problem)
        return content.problem.failure == MapFailure::Stopped ? content.problem : MapProblem(MapFailure::Damaged);
    if (const MapProblem problem = openAll(region, path, content.package, watcher)) return problem;
    return activate(region, folder, content);
}

#pragma endregion

QStringList MapStore::check(const QString &folder, const MapWatcher &watcher) const {
    const RegionPackageResult result = RegionPackage::open(folder, m_options.reader);
    const QByteArray manifest = read_all(folder + u'/' + manifest_name);
    /* the user can have any name for his folder, and the routes may be too damaged to know their kind */
    QString kind = InstalledMaps::kindOf(QFileInfo(folder).fileName());
    if (kind.isEmpty() && result.package && result.package->routing)
        kind =
            result.package->routing->variant + (result.package->routing->joins ? QStringLiteral("-joined") : QString());
    if (kind.isEmpty()) kind = QStringLiteral("none");
    PackageContent content = RegionPackage::describe(manifest, kind, m_options.reader);
    if (content.files.empty()) return {manifest_name};
    std::erase_if(content.files, [](const PackageFile &file) { return file.sha256.isEmpty(); });
    QStringList ret;
    qint64 total = 0;
    for (const PackageFile &file : content.files) total += file.size;
    ByteCounter counter(watcher, total);
    for (const PackageFile &file : content.files) {
        if (!is_intact(folder + u'/' + file.name, file, counter) && !counter.isStopped()) ret << file.name;
    }
    return ret;
}
