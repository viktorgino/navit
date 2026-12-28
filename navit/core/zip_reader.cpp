#include "core/zip_reader.h"

#include <algorithm>

#include <QtEndian>

#include <zlib.h>

namespace {

/** The numbers of a header, which can't be read behind its end. Everything is little-endian. */
quint16 number16(const QByteArray &data, qsizetype at) {
    return at + 2 <= data.size() ? qFromLittleEndian<quint16>(data.constData() + at) : 0;
}
quint32 number32(const QByteArray &data, qsizetype at) {
    return at + 4 <= data.size() ? qFromLittleEndian<quint32>(data.constData() + at) : 0;
}

constexpr qsizetype end_size = 22, entry_size = 46, header_size = 30;
/** Nobody needs more of them, and the names of all of them are kept in memory */
constexpr std::size_t max_entries = 10'000;
constexpr qint64 max_directory = 16 << 20;

}  // namespace

ZipReader::ZipReader(QIODevice &file) : m_file(file) { readDirectory(); }

/** It is at the end of the file, before a comment */
void ZipReader::readDirectory() {
    const qint64 tail_size = std::min<qint64>(m_file.size(), end_size + 0xffff);
    if (!m_file.seek(m_file.size() - tail_size)) return;
    const QByteArray tail = m_file.read(tail_size);
    const qsizetype end = tail.lastIndexOf("PK\x05\x06");
    if (end < 0 || end + end_size > tail.size()) return;
    const QByteArray last = tail.sliced(end, end_size);
    const qint64 size = number32(last, 12), offset = number32(last, 16);
    if (size > max_directory || offset + size > m_file.size() || !m_file.seek(offset)) return;
    const QByteArray directory = m_file.read(size);
    for (qsizetype at = 0; at + entry_size <= directory.size() && m_entries.size() < max_entries;) {
        const QByteArray header = directory.sliced(at, entry_size);
        if (!header.startsWith("PK\x01\x02")) return;
        const int name_size = number16(header, 28);
        const bool is_encrypted = number16(header, 8) & 1;
        m_entries.push_back(
            {.name = QString::fromUtf8(directory.mid(at + entry_size, name_size)),
             .method = is_encrypted ? -1 : number16(header, 10),
             .checksum = number32(header, 16),
             .packed = number32(header, 20),
             .size = number32(header, 24),
             .offset = number32(header, 42)});
        at += entry_size + name_size + number16(header, 30) + number16(header, 32);
    }
}

QStringList ZipReader::names() const {
    QStringList ret;
    for (const Entry &entry : m_entries) ret += entry.name;
    return ret;
}

ZipReader::Content ZipReader::read(const QString &name, qint64 max_size) {
    const auto entry = std::ranges::find(m_entries, name, &Entry::name);
    if (entry == m_entries.end()) return {.is_damaged = true};
    if (entry->size > max_size || entry->packed > max_size) return {.is_too_large = true};
    if (!m_file.seek(entry->offset)) return {.is_damaged = true};
    const QByteArray header = m_file.read(header_size);
    if (header.size() < header_size || !header.startsWith("PK\x03\x04")) return {.is_damaged = true};
    /* the names in it can have another length than the ones in the directory */
    if (!m_file.seek(entry->offset + header_size + number16(header, 26) + number16(header, 28)))
        return {.is_damaged = true};
    const QByteArray packed = m_file.read(entry->packed);

    Content ret;
    if (entry->method == 0) {
        ret.data = packed;
    }
    else if (entry->method == Z_DEFLATED) {
        z_stream stream{};
        if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) return {.is_damaged = true};
        stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(packed.constData()));
        stream.avail_in = static_cast<uInt>(packed.size());
        /* What the directory says about the size can be wrong. Not all of it at once, it can also be a lie. */
        QByteArray part(256 << 10, Qt::Uninitialized);
        int status = Z_OK;
        while (status == Z_OK) {
            stream.next_out = reinterpret_cast<Bytef *>(part.data());
            stream.avail_out = static_cast<uInt>(part.size());
            status = inflate(&stream, Z_NO_FLUSH);
            const qsizetype count = part.size() - static_cast<qsizetype>(stream.avail_out);
            if (ret.data.size() + count > max_size) {
                inflateEnd(&stream);
                return {.is_too_large = true};
            }
            ret.data.append(part.constData(), count);
            if (count == 0 && stream.avail_in == 0) break;
        }
        inflateEnd(&stream);
        ret.is_damaged = status != Z_STREAM_END;
    }
    else {
        return {.is_damaged = true};
    }
    const auto checksum =
        crc32(0, reinterpret_cast<const Bytef *>(ret.data.constData()), static_cast<uInt>(ret.data.size()));
    ret.is_damaged = ret.is_damaged || checksum != entry->checksum;
    return ret;
}
