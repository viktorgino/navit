#include "tile_archive.h"

#include <climits>
#include <cstring>
#include <type_traits>

#include "core/logging.h"
#include "runtime_paths.h"

extern "C" {
#include "file.h"
#include "zipfile.h"
}

namespace {

/* the parts of a zip file without the texts that follow them, see zipfile.h for the signatures */
constexpr int local_header_size = 30;
constexpr int entry_size = 46;
constexpr int end_record_size = 22;
constexpr int end_record64_size = 56;
constexpr int end_locator64_size = 20;
/** The field that is added to an entry if the offset of the tile needs 64 bits: id, size, offset */
constexpr int offset64_size = 12;

constexpr char index_name[] = "index";
constexpr int index_name_size = sizeof(index_name) - 1;

/** A part of a file, with numbers in little endian. The caller has to know that it is large enough for them. */
class FilePart {
   public:
    FilePart(struct file *file, qint64 offset, int size)
        : m_file(file), m_data(offset < 0 || size < 0 ? nullptr : file_data_read(file, offset, size)) {}
    ~FilePart() { file_data_free(m_file, m_data); }
    Q_DISABLE_COPY_MOVE(FilePart)

    explicit operator bool() const { return m_data != nullptr; }
    const unsigned char *at(int offset) const { return m_data + offset; }
    quint16 number16(int offset) const { return qFromLittleEndian<quint16>(at(offset)); }
    quint32 number32(int offset) const { return qFromLittleEndian<quint32>(at(offset)); }
    quint64 number64(int offset) const { return qFromLittleEndian<quint64>(at(offset)); }

   private:
    struct file *m_file;
    unsigned char *m_data;
};

/**
 * @brief Whether a tile can have a size
 *
 * This prevents that a damaged map needs a lot of memory.
 */
bool is_possible_size(quint32 size, quint32 compressed, int method) {
    if (size > INT_MAX || compressed > INT_MAX) return false;
    switch (method) {
        case ZIP_COMPRESSION_STORED:
            return size == compressed;
        case ZIP_COMPRESSION_DEFLATE:
            /* the best compression of a block is 1032:1 */
            return size / 1032 <= compressed;
        default:
            return true;
    }
}

}  // namespace

void Tile::Release::operator()(unsigned char *data) const { file_data_free(file, data); }

void TileArchive::FileDeleter::operator()(struct file *file) const { file_destroy(file); }

TileArchive::File TileArchive::openFile(const QString &path) {
    return File(file_create(NavitPaths::encode(path).constData(), nullptr));
}

std::unique_ptr<TileArchive> TileArchive::open(const QString &path, QString &error) {
    std::unique_ptr<TileArchive> ret(new TileArchive(path));
    File file = openFile(path);
    if (!file) {
        error = QStringLiteral("the file can't be read");
        return nullptr;
    }
    ret->m_files.push_back(std::move(file));

    const FilePart magic(ret->main(), 0, 4);
    if (!magic) {
        error = QStringLiteral("the file is empty");
        return nullptr;
    }
    switch (static_cast<int>(magic.number32(0))) {
        case zip_lfh_sig:
        case zip_split_sig:
        case zip_cd_sig:
        case zip64_eoc_sig:
            error = ret->readDirectory();
            if (!error.isEmpty()) return nullptr;
            break;
        case zip_lfh_sig_rev:
        case zip_split_sig_rev:
        case zip_cd_sig_rev:
        case zip64_eoc_sig_rev:
            error = QStringLiteral("the map has the wrong byte order");
            return nullptr;
        default:
            /* a single tile, it can be too large for the cache */
            if (ret->main()->size > INT_MAX) {
                error = QStringLiteral("the file is not a map");
                return nullptr;
            }
            file_mmap(ret->main());
    }
    return ret;
}

QString TileArchive::readDirectory() {
    const qint64 end = file_size(main()) - end_record_size;
    const FilePart end_record(main(), end, end_record_size);
    if (!end_record || end_record.number32(0) != zip_eoc_sig)
        return QStringLiteral("the end is missing, the file is not complete");
    const int disk = end_record.number16(4);
    if (disk != end_record.number16(6)) return QStringLiteral("the parts of the map don't belong together");
    m_directory_size = end_record.number32(12);
    m_directory = end_record.number32(16);

    /* the same with 64 bits, a locator before the end record tells where it is */
    const FilePart locator(main(), end - end_locator64_size, end_locator64_size);
    if (locator && locator.number32(0) == zip64_eocl_sig) {
        const FilePart end_record64(main(), static_cast<qint64>(locator.number64(8)), end_record64_size);
        if (end_record64 && end_record64.number32(0) == zip64_eoc_sig) {
            m_directory_size = static_cast<qint64>(end_record64.number64(40));
            m_directory = static_cast<qint64>(end_record64.number64(48));
        }
    }
    if (m_directory < 0 || m_directory_size < 0 || m_directory > end || m_directory_size > end - m_directory)
        return QStringLiteral("the directory of the tiles is not inside the file");

    const std::optional<qint64> index = findIndex();
    if (!index) return QStringLiteral("there is no index");
    const std::optional<Entry> first = readEntry(0);
    if (!first) return QStringLiteral("the directory of the tiles is damaged");
    m_entry_size = static_cast<int>(first->length);
    if (*index / m_entry_size > INT_MAX) return QStringLiteral("there are too many tiles");
    m_index = static_cast<int>(*index / m_entry_size);
    return openOtherFiles(disk);
}

/** The parts of a split map have the extensions b01, b02 and so on, only the last one has the name of the map */
QString TileArchive::openOtherFiles(int count) {
    if (count <= 1 || m_path.size() <= 3) return {};
    std::vector<File> files;
    for (int i = 1; i < count; i++) {
        const QString path = m_path.chopped(3) + QStringLiteral("b%1").arg(i, 2, 10, QLatin1Char('0'));
        File file = openFile(path);
        if (!file) return path + QStringLiteral(" can't be read");
        files.push_back(std::move(file));
    }
    files.push_back(std::move(m_files.back()));
    m_files = std::move(files);
    return {};
}

std::optional<TileArchive::Entry> TileArchive::readEntry(qint64 offset) const {
    if (offset < 0 || offset > m_directory_size - entry_size) return std::nullopt;
    /* the size is the same for all tiles, so there is only one part in the cache for each of them */
    const qint64 left = m_directory_size - offset;
    const int size = m_entry_size && m_entry_size <= left ? m_entry_size : entry_size;
    const FilePart fixed(main(), m_directory + offset, size);
    if (!fixed || fixed.number32(0) != zip_cd_sig) return std::nullopt;

    const int name_size = fixed.number16(28), extra_size = fixed.number16(30);
    Entry ret;
    ret.length = static_cast<std::size_t>(entry_size) + name_size + extra_size;
    ret.disk = fixed.number16(34);
    ret.header = fixed.number32(42);

    if (m_entry_size && static_cast<qint64>(ret.length) > left) return std::nullopt;

    const bool has_offset64 = ret.header == zip_size_64bit_placeholder && extra_size == offset64_size;
    if (!has_offset64 && name_size != index_name_size) return ret;
    if (static_cast<qint64>(ret.length) > left) return std::nullopt;
    const auto read_rest = [&](const FilePart &all) {
        ret.is_index = name_size == index_name_size && !std::memcmp(all.at(entry_size), index_name, index_name_size);
        const int extra = entry_size + name_size;
        if (has_offset64 && all.number16(extra) == zip_extra_header_id_zip64 && all.number16(extra + 2) == 8)
            ret.header = static_cast<qint64>(all.number64(extra + 4));
    };
    if (static_cast<int>(ret.length) <= size) {
        read_rest(fixed);
        return ret;
    }
    const FilePart all(main(), m_directory + offset, static_cast<int>(ret.length));
    if (!all) return std::nullopt;
    read_rest(all);
    return ret;
}

std::optional<qint64> TileArchive::findIndex() const {
    /* it is the last entry, with an offset of 32 or 64 bits */
    for (const int extra_size : {0, offset64_size}) {
        const qint64 offset = m_directory_size - entry_size - index_name_size - extra_size;
        if (const std::optional<Entry> entry = readEntry(offset); entry && entry->is_index) return offset;
    }
    for (qint64 offset = 0;;) {
        const std::optional<Entry> entry = readEntry(offset);
        if (!entry) return std::nullopt;
        if (entry->is_index) return offset;
        offset += static_cast<qint64>(entry->length);
    }
}

std::optional<Tile> TileArchive::read(int number) const {
    if (!isZip()) {
        const int size = static_cast<int>(main()->size);
        unsigned char *data = number == 0 ? file_data_read(main(), 0, size) : nullptr;
        if (!data) return std::nullopt;
        return Tile(number, main(), data, static_cast<std::size_t>(size) / 4);
    }

    const auto damaged = [&](const char *problem) {
        reportDamage(number, problem);
        return std::nullopt;
    };
    const std::optional<Entry> entry = readEntry(static_cast<qint64>(number) * m_entry_size);
    if (!entry) return damaged("it doesn't exist");
    const std::size_t disk = m_files.size() > 1 ? static_cast<std::size_t>(entry->disk) : 0;
    if (disk >= m_files.size()) return damaged("the file that has it doesn't exist");
    struct file *file = m_files[disk].get();

    const FilePart header(file, entry->header, local_header_size);
    if (!header || header.number32(0) != zip_lfh_sig) return damaged("its header is missing");
    const int method = header.number16(8);
    const quint32 compressed = header.number32(18), size = header.number32(22);
    /* a tile that was removed from the map, for example because it is outside of the region */
    if (!size) return std::nullopt;
    if (!is_possible_size(size, compressed, method)) return damaged("its size is wrong");
    const qint64 offset = entry->header + local_header_size + header.number16(26) + header.number16(28);
    if (offset > file_size(file) - static_cast<qint64>(compressed)) return damaged("it is not inside the file");
    unsigned char *data =
        file_data_read_method(file, offset, static_cast<int>(compressed), static_cast<int>(size), method);
    if (!data) return damaged("it can't be uncompressed");
    return Tile(number, file, data, size / 4);
}

void TileArchive::reportDamage(int tile, const char *problem) const {
    if (m_damage_reported.exchange(true)) return;
    qCWarning(lcMap, "%s is damaged, some of its items are missing. Tile %d: %s", qPrintable(m_path), tile, problem);
}
