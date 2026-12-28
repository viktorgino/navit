#include "core/voice_store.h"

#include <algorithm>
#include <utility>

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QStorageInfo>

#include "core/logging.h"

static const QString part_ending = QStringLiteral(".part");
static const QString manifest_name = QLatin1String(VoicePackage::manifestFile);

/** @return 0 if a folder with this name has no build */
static qint64 build_of(const QString &folder) {
    bool is_number = false;
    const qint64 ret = folder.toLongLong(&is_number);
    return is_number && ret > 0 && QString::number(ret) == folder ? ret : 0;
}

static QStringList folders_in(const QString &path) {
    return QDir(path).entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Name);
}

/** @brief The builds in the folder of a voice, the highest one first */
static std::vector<qint64> builds_in(const QString &path) {
    std::vector<qint64> ret;
    for (const QString &name : folders_in(path)) {
        if (const qint64 build = build_of(name); build && DiskFiles::isRealFolder(path + u'/' + name))
            ret.push_back(build);
    }
    std::ranges::sort(ret, std::greater());
    return ret;
}

VoiceStore::VoiceStore(QString folder, VoiceStoreOptions options)
    : m_folder(std::move(folder)), m_options(std::move(options)) {}

QString VoiceStore::folderOf(const QString &id, qint64 build) const {
    return m_folder + u'/' + id + u'/' + QString::number(build);
}

/** @brief Read a complete build, and look into its files as far as that is quick */
static std::optional<VoicePackage> read_build(const QString &folder, const QString &id, qint64 build, QString &error) {
    std::optional<VoicePackage> ret = VoicePackage::open(folder, error);
    if (!ret) return ret;
    error = ret->id != id || ret->build != build ? manifest_name : ret->checkContent();
    return error.isEmpty() ? ret : std::nullopt;
}

VoiceStore::Content VoiceStore::read() const {
    Content ret;
    for (const QString &id : folders_in(m_folder)) {
        const QString path = m_folder + u'/' + id;
        if (!VoiceDescription::isId(id) || !DiskFiles::isRealFolder(path)) continue;
        for (const qint64 build : builds_in(path)) {
            const QString folder = folderOf(id, build);
            if (!QFileInfo::exists(folder + u'/' + manifest_name)) continue; /* it was removed */
            QString error;
            if (std::optional<VoicePackage> voice = read_build(folder, id, build, error)) {
                if (ret.voices.contains(id))
                    ret.older.push_back(*std::move(voice));
                else
                    ret.voices.emplace(id, *std::move(voice));
                continue;
            }
            if (ret.voices.contains(id)) continue; /* nobody needs it */
            qCWarning(lcCore) << "The voice" << folder << "is damaged:" << error;
            ret.damaged.emplace(id, error);
        }
        if (ret.voices.contains(id)) ret.damaged.erase(id);
    }
    return ret;
}

/** @brief Make sure that nobody else changes the voices */
MapFailure VoiceStore::open() {
    if (m_is_open) return QFileInfo(m_folder).isDir() ? MapFailure::None : MapFailure::NoStorage;
    if (DiskFiles::isLink(m_folder)) return MapFailure::UnsafeFolder;
    if (!QFileInfo(m_folder).isDir()) {
        if (!m_options.may_create_folder) return MapFailure::NoStorage;
        if (!QDir().mkpath(m_folder)) return MapFailure::WriteError;
    }
    switch (m_lock.take(m_folder)) {
        case DiskFiles::FolderLock::Result::Taken:
            break;
        case DiskFiles::FolderLock::Result::Held:
            return MapFailure::InUse;
        case DiskFiles::FolderLock::Result::Failed:
            return MapFailure::WriteError;
    }
    m_is_open = true;
    return MapFailure::None;
}

MapProblem VoiceStore::checkSpace(const QString &part, qint64 size) const {
    for (const QString &name : VoicePackage::fileNames()) {
        for (const char *ending : {"", ".partial"})
            size -= QFileInfo(part + u'/' + name + QLatin1String(ending)).size();
    }
    const qint64 free = m_options.free_space ? m_options.free_space() : QStorageInfo(m_folder).bytesAvailable();
    const qint64 missing = std::max<qint64>(size, 0) + m_options.reserve - free;
    if (free < 0 || missing <= 0) return {};
    MapProblem ret(MapFailure::NoSpace);
    ret.missing = missing;
    return ret;
}

MapProblem VoiceStore::begin(const VoiceDescription &voice, qint64 size) {
    if (!VoiceDescription::isId(voice.id) || voice.build < 1) return MapFailure::Damaged;
    if (!voice.isUsable()) return MapFailure::NotUsable;
    if (const MapFailure failure = open(); failure != MapFailure::None) return failure;
    const QString of_voice = m_folder + u'/' + voice.id, part = partFolder(voice);
    if (const MapProblem problem = checkSpace(part, size)) return problem;
    for (const QString &folder : {of_voice, part}) {
        if (DiskFiles::isRealFolder(folder)) continue;
        if (QFileInfo::exists(folder) || DiskFiles::isLink(folder)) return MapFailure::UnsafeFolder;
        step("make folder");
        if (!QDir().mkdir(folder)) return MapFailure::WriteError;
    }
    return {};
}

MapProblem VoiceStore::readManifest(const OfferedVoice &offered, VoicePackage &package) const {
    QFile file(partFolder(offered) + u'/' + manifest_name);
    if (!file.open(QIODevice::ReadOnly)) return MapFailure::WriteError;
    QString error;
    std::optional<VoicePackage> read = VoicePackage::describe(file.read(VoicePackage::maxManifestSize + 1), error);
    if (!read) return {MapFailure::Damaged, error};
    /* What the user has seen has to be true, above all the licence and the size */
    if (static_cast<const VoiceDescription &>(*read) != static_cast<const VoiceDescription &>(offered) ||
        read->size() != offered.download)
        return {MapFailure::Damaged, manifest_name};
    package = std::move(*read);
    package.folder = partFolder(offered);
    return {};
}

MapProblem VoiceStore::finish(const VoiceDescription &voice) {
    const QString part = partFolder(voice), folder = folderOf(voice.id, voice.build);
    QString error;
    if (!read_build(part, voice.id, voice.build, error)) {
        /* the next try would only find the same files again */
        removeFolder(part);
        return {MapFailure::Damaged, error};
    }
    /* Another Navit can have been faster. Somebody may speak with that one now, so it isn't replaced. */
    if (QString ignored; read_build(folder, voice.id, voice.build, ignored)) {
        removeFolder(part);
        return {};
    }
    step("remove damaged build");
    if (QFileInfo::exists(folder) && !removeFolder(folder)) return MapFailure::WriteError;
    DiskFiles::syncFolder(part);
    step("activate");
    if (!DiskFiles::rename(part, folder)) return MapFailure::WriteError;
    DiskFiles::syncFolder(QFileInfo(folder).path());
    step("done");
    return {};
}

MapProblem VoiceStore::import(FoundVoice found, const Watcher &watcher) {
    constexpr qint64 block = 1 << 20;
    VoicePackage &voice = found.voice;
    if (found.is_piper) {
        const std::vector<qint64> builds = builds_in(m_folder + u'/' + voice.id);
        if (!builds.empty()) voice.build = builds.front() + 1;
    }
    if (const MapProblem problem = begin(voice, voice.size())) return problem;
    const QString part = partFolder(voice);
    /* a download of the same voice may have ended there in the middle */
    if (!removeFiles(part)) return MapFailure::WriteError;
    qint64 done = 0;
    for (VoiceFile &file : voice.files) {
        QString source = found.path + u'/' + file.name;
        if (found.is_piper) {
            source = file.name == QLatin1String(VoicePackage::modelFile) ? found.path
                     : file.name == QLatin1String(VoicePackage::settingsFile)
                         ? found.path + QStringLiteral(".json")
                         : QFileInfo(found.path).path() + u'/' + file.name;
        }
        QFile from(source), to(part + u'/' + file.name);
        if (!from.open(QIODevice::ReadOnly)) return MapFailure::NoFile;
        step("copy file");
        if (!to.open(QIODevice::WriteOnly)) return {MapFailure::WriteError, to.errorString()};
        QCryptographicHash hash(QCryptographicHash::Sha256);
        qint64 size = 0;
        while (size <= file.size) {
            if (watcher.stop()) return MapFailure::Stopped;
            const QByteArray data = from.read(block);
            if (data.isEmpty()) break;
            size += data.size();
            hash.addData(data);
            if (to.write(data) != data.size()) return {MapFailure::WriteError, to.errorString()};
            watcher.progress(done + size);
        }
        if (from.error() != QFileDevice::NoError) return MapFailure::NoFile;
        if (!DiskFiles::sync(to)) return {MapFailure::WriteError, to.errorString()};
        const QByteArray result = hash.result().toHex();
        if (size != file.size || (!found.is_piper && result != file.sha256))
            return {MapFailure::DamagedFile, file.name};
        file.sha256 = result;
        done += size;
    }
    step("write manifest");
    if (!DiskFiles::write(part + u'/' + manifest_name, voice.manifest())) return MapFailure::WriteError;
    MapProblem ret = finish(voice);
    if (ret.failure == MapFailure::Damaged) ret.failure = MapFailure::DamagedFile;
    return ret;
}

MapProblem VoiceStore::remove(const QString &id) {
    if (!VoiceDescription::isId(id)) return {};
    if (const MapFailure failure = open(); failure != MapFailure::None) return failure;
    const QString path = m_folder + u'/' + id;
    if (!DiskFiles::isRealFolder(path)) return {};
    std::vector<qint64> builds = builds_in(path);
    /* the old ones first, otherwise one of them would be used again if the power fails */
    std::ranges::reverse(builds);
    for (const qint64 build : builds) {
        step("remove manifest");
        const QString folder = path + u'/' + QString::number(build);
        if (!DiskFiles::remove(folder + u'/' + manifest_name)) return MapFailure::WriteError;
        DiskFiles::syncFolder(folder);
    }
    return {};
}

/** @brief Delete what belongs to a voice in there */
bool VoiceStore::removeFiles(const QString &path) const {
    bool ret = true;
    /* without it nobody takes the rest for a voice */
    for (const QString &name : QStringList{manifest_name} + VoicePackage::fileNames()) {
        for (const char *ending : {"", ".partial", ".partial.json", ".partial.json.new"})
            ret &= DiskFiles::remove(path + u'/' + name + QLatin1String(ending));
    }
    return ret;
}

/** @brief The same, and the folder if nothing else is left */
bool VoiceStore::removeFolder(const QString &path) const {
    if (!DiskFiles::isRealFolder(path)) return !QFileInfo::exists(path);
    return removeFiles(path) && QDir().rmdir(path);
}

void VoiceStore::clean(const QStringList &in_use, const QStringList &wanted) {
    const Content content = read();
    QStringList old, empty;
    for (const QString &id : folders_in(m_folder)) {
        const QString path = m_folder + u'/' + id;
        if (!VoiceDescription::isId(id) || !DiskFiles::isRealFolder(path)) continue;
        const auto active = content.voices.find(id);
        const QStringList folders = folders_in(path);
        qsizetype count = 0;
        for (const QString &name : folders) {
            const QString folder = path + u'/' + name;
            const bool is_part = name.endsWith(part_ending);
            const qint64 build = build_of(is_part ? name.chopped(part_ending.size()) : name);
            if (!build) continue;
            const bool is_old = is_part ? !wanted.contains(folder)
                                        : (active != content.voices.end() && build < active->second.build) ||
                                              !QFileInfo::exists(folder + u'/' + manifest_name);
            if (!is_old || in_use.contains(folder)) continue;
            old << folder;
            count++;
        }
        if (count == folders.size()) empty << path;
    }
    if (old.isEmpty() && empty.isEmpty()) return;
    if (open() != MapFailure::None) return;
    for (const QString &folder : std::as_const(old)) {
        step("clean");
        if (!removeFolder(folder)) qCInfo(lcCore) << "Can't delete all of" << folder;
    }
    /* does nothing if there is something of the user */
    for (const QString &path : std::as_const(empty)) QDir().rmdir(path);
}

std::vector<FoundVoice> VoiceStore::find(
    const QString &folder, const QString &place, const std::function<bool()> &stop) {
    constexpr int most_folders = 300, most_models = 50;
    std::vector<FoundVoice> ret;
    int folders = 0;
    const auto look = [&](const QString &path) {
        FoundVoice found{.path = path, .place = place};
        if (QFileInfo(path + u'/' + manifest_name).isFile()) {
            /* a package of maps has a file with this name too */
            if (!QFileInfo(found.path + u'/' + QLatin1String(VoicePackage::modelFile)).isFile()) return;
            if (std::optional<VoicePackage> voice = VoicePackage::open(path, found.error))
                found.voice = *std::move(voice);
            if (!found.error.isEmpty()) found.voice.name = QFileInfo(path).fileName();
            ret.push_back(std::move(found));
            return;
        }
        QDirIterator models(path, {QStringLiteral("*.onnx")}, QDir::Files | QDir::NoSymLinks);
        for (int i = 0; i < most_models && models.hasNext() && !stop();) {
            found = {.path = models.next(), .place = place, .is_piper = true};
            /* there are such files for a lot of other things */
            if (!QFileInfo(found.path + QStringLiteral(".json")).isFile()) continue;
            i++;
            if (std::optional<VoicePackage> voice = VoicePackage::describePiper(found.path, found.error))
                found.voice = *std::move(voice);
            if (!found.error.isEmpty()) found.voice.name = QFileInfo(found.path).completeBaseName();
            ret.push_back(std::move(found));
        }
    };
    const QString root = folder.endsWith(u'/') ? folder.chopped(1) : folder;
    for (const QString &top : {root, root + QStringLiteral("/voices")}) {
        if (!QFileInfo(top + u'/').isDir()) continue;
        look(top);
        QDirIterator inner(top + u'/', QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
        while (inner.hasNext() && ++folders <= most_folders && !stop()) {
            const QString path = inner.next();
            if (path != root + QStringLiteral("/voices")) look(path);
        }
    }
    std::ranges::sort(ret, {}, &FoundVoice::path);
    return ret;
}
