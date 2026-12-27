#include "core/map_file.h"

#include <algorithm>
#include <utility>

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

#include "core/disk_files.h"
#include "core/installed_maps.h"

static const auto manifest_name = QLatin1String("manifest.json");
static const auto signature_name = QLatin1String("manifest.json.sig");
static const auto key_name = QLatin1String("manifest.json.pub");

static constexpr qint64 max_manifest_size = 1'000'000;

#pragma region Tar

static constexpr qint64 block_size = 512;
/** Of everything in the file. A package has at most 8 files, somebody may have added notes. */
static constexpr int max_entries = 100;

/** The only names that can be in it, see docs/package.rst */
static bool is_known(const QString &name) {
    static constexpr const char *names[] = {
        "manifest.json",       "manifest.json.sig",          "manifest.json.pub",
        "tiles.pmtiles",       "search.sqlite.zst",          "routing-car.tar.zst",
        "routing-all.tar.zst", "routing-car-joined.tar.zst", "routing-all-joined.tar.zst"};
    return std::ranges::any_of(names, [&](const char *known) { return name == QLatin1String(known); });
}

/** @return A number in octal digits, -1 if it is something else. Files with 8 GB or more have another form. */
static qint64 read_number(QByteArrayView field) {
    qint64 ret = 0;
    bool has_digit = false;
    for (const char c : field) {
        if (c == ' ' || c == '\0') {
            if (has_digit) break;
            continue;
        }
        if (c < '0' || c > '7') return -1;
        ret = ret * 8 + (c - '0');
        has_digit = true;
    }
    return has_digit ? ret : -1;
}

static bool has_right_checksum(const QByteArray &header) {
    constexpr int position = 148, size = 8;
    qint64 sum = size * ' ';
    for (int i = 0; i < header.size(); i++) {
        if (i < position || i >= position + size) sum += static_cast<unsigned char>(header[i]);
    }
    return read_number(QByteArrayView(header).sliced(position, size)) == sum;
}

WaypackFile::WaypackFile(const QString &path) : m_path(path) { m_condition = readEntries(); }

WaypackFile::Condition WaypackFile::readEntries() {
    /* opening something else, like a pipe, could wait forever */
    if (DiskFiles::isLink(m_path) || !QFileInfo(m_path).isFile()) return Condition::Missing;
    QFile file(m_path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) return Condition::Missing;
    const qint64 end = file.size();
    qint64 position = 0;
    for (int i = 0; i < max_entries && position < end; i++) {
        if (end - position < block_size) return i ? Condition::Incomplete : Condition::Wrong;
        const QByteArray header = file.seek(position) ? file.read(block_size) : QByteArray();
        if (header.size() != block_size) return Condition::Missing;
        if (header.count('\0') == block_size) return Condition::Good;
        if (!has_right_checksum(header)) return Condition::Wrong;
        const QByteArrayView view(header);
        const qint64 size = read_number(view.sliced(124, 12));
        if (size < 0) return Condition::Wrong;
        const char type = header[156];
        /* it is only compared, so it doesn't matter what else is in there */
        const auto text = [&](qsizetype first, qsizetype length) {
            const QByteArrayView field = view.sliced(first, length);
            const qsizetype zero = field.indexOf('\0');
            return QString::fromUtf8(zero < 0 ? field : field.first(zero));
        };
        const bool has_folder = view.sliced(257, 5) == "ustar" && header[345] != '\0';
        const QString name = has_folder ? QString() : text(0, 100);
        position += block_size;
        if ((type == '0' || type == '\0') && is_known(name)) {
            /* nobody could tell which one is meant */
            if (m_entries.contains(name)) return Condition::Wrong;
            if (end - position < size) return Condition::Incomplete;
            m_entries[name] = {position, size};
        }
        else if (end - position < size)
            return Condition::Incomplete;
        position += (size + block_size - 1) / block_size * block_size;
    }
    /* A tar has two empty blocks at its end. Without them nobody knows whether another file is missing. */
    return position < end ? Condition::Wrong : Condition::Incomplete;
}

const WaypackFile::Entry *WaypackFile::find(const QString &name) const {
    const auto found = m_entries.find(name);
    return found == m_entries.end() ? nullptr : &found->second;
}

std::optional<QByteArray> WaypackFile::read(const QString &name, qint64 max_size) const {
    const Entry *const entry = find(name);
    QFile file(m_path);
    if (!entry || entry->size > max_size || !file.open(QIODevice::ReadOnly) || !file.seek(entry->position))
        return std::nullopt;
    QByteArray ret = file.read(entry->size);
    return ret.size() == entry->size ? std::optional(std::move(ret)) : std::nullopt;
}

QUrl WaypackFile::addressOf(const QString &path, const QString &name) {
    QUrl ret = QUrl::fromLocalFile(path);
    if (!name.isEmpty()) ret.setFragment(name);
    return ret;
}

QString WaypackFile::pathOf(const QUrl &address) {
    if (!address.isLocalFile() || !address.host().isEmpty()) return {};
    const QString ret = address.toLocalFile();
#ifdef Q_OS_WIN
    /* everything else can lead to a server, and Windows would tell it who the user is */
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z]:/[^\\\\]*$"));
#else
    static const QRegularExpression pattern(QStringLiteral("^/[^/]"));
#endif
    return pattern.match(ret).hasMatch() ? ret : QString();
}

#pragma endregion
#pragma region Content

MapFile describe_map_file(const QString &path, const RegionPackageReader &reader) {
    MapFile ret{.path = path, .size = QFileInfo(path).size()};
    const WaypackFile file(path);
    if (file.condition() == WaypackFile::Condition::Missing) {
        ret.problem = MapFailure::NoFile;
        return ret;
    }
    if (file.condition() == WaypackFile::Condition::Wrong) {
        ret.problem = MapFailure::DamagedFile;
        return ret;
    }
    const std::optional<QByteArray> manifest = file.read(manifest_name, max_manifest_size);
    if (!manifest) {
        ret.problem = MapFailure::DamagedFile;
        return ret;
    }
    CatalogRegion &region = ret.region;
    region.manifest = WaypackFile::addressOf(path);
    region.manifest_size = manifest->size();
    region.manifest_sha256 = QCryptographicHash::hash(*manifest, QCryptographicHash::Sha256).toHex();
    const auto read_exactly = [&](const QString &name, qint64 size, QByteArray &hexadecimal) {
        if (!file.find(name)) return true;
        const std::optional<QByteArray> data = file.read(name, size);
        hexadecimal = data.value_or(QByteArray()).toHex();
        return data && data->size() == size;
    };
    bool is_complete = file.condition() == WaypackFile::Condition::Good &&
                       read_exactly(signature_name, 64, region.signature) && read_exactly(key_name, 32, region.key);

    /* everybody has the key of a maker, so it says nothing about him without a signature */
    if (region.signature.isEmpty()) region.key.clear();

    QString error;
    for (const char *name : {"car", "all", "car-joined", "all-joined", "none"}) {
        const QString kind = QLatin1String(name);
        const PackageContent content = RegionPackage::describe(*manifest, kind, reader);
        if (!content.package) {
            /* the others only say that there are no such routes */
            if (error.isEmpty() && (content.kinds.isEmpty() || content.kinds.contains(kind))) error = content.error;
            continue;
        }
        region.id = content.package->region;
        region.names = content.package->names;
        region.build = content.package->build;
        CatalogKind offered{.name = kind, .download = manifest->size(), .installed = manifest->size()};
        const bool has_all = std::ranges::all_of(content.files, [&](const PackageFile &part) {
            offered.download += part.download_size;
            offered.installed += part.size;
            const WaypackFile::Entry *const entry = file.find(part.download);
            return entry && entry->size == part.download_size;
        });
        if (has_all) region.kinds.push_back(offered);
    }
    if (region.id.isEmpty())
        ret.problem = {MapFailure::NotUsable, error};
    else if (!InstalledMaps::isRegion(region.id))
        ret.problem = MapFailure::DamagedFile;
    else if (!is_complete || region.kinds.empty())
        ret.problem = MapFailure::DamagedFile;
    return ret;
}

std::vector<MapFile> find_map_files(
    const std::vector<StorageDrive> &drives, const RegionPackageReader &reader, const std::atomic<bool> &stop) {
    /* nobody has that many, but a file with a wrong end is read, too */
    constexpr std::size_t max_files = 100;
    const NoDiskDialogs quiet;
    std::vector<MapFile> ret;
    for (const StorageDrive &drive : drives) {
        const QString top = drive.folder.endsWith(u'/') ? drive.folder : drive.folder + u'/';
        for (const QString &folder : {top, top + QStringLiteral("maps/")}) {
            if (folder != top && !DiskFiles::isRealFolder(folder.chopped(1))) continue;
            const QFileInfoList files =
                QDir(folder).entryInfoList({QStringLiteral("*.waypack")}, QDir::Files | QDir::NoSymLinks, QDir::Name);
            for (const QFileInfo &file : files) {
                if (stop || ret.size() >= max_files) return ret;
                /* macOS adds one with this name for each file */
                if (file.fileName().startsWith(u'.')) continue;
                MapFile found = describe_map_file(file.absoluteFilePath(), reader);
                /* somebody has just deleted it, or pulled out the stick */
                if (found.problem.failure == MapFailure::NoFile) continue;
                found.drive = drive.name;
                ret.push_back(std::move(found));
            }
        }
    }
    return ret;
}

#pragma endregion
