#pragma once

#include <QByteArray>
#include <QtEndian>

#include <zlib.h>

/** @brief Makes a ZIP archive in memory, for the tests that read KMZ files */
class ZipWriter {
   public:
    /** @param packs `false` to store it as it is */
    void add(const QByteArray &name, const QByteArray &data, bool packs = true) {
        QByteArray packed = data;
        if (packs) {
            z_stream stream{};
            deflateInit2(&stream, Z_BEST_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
            packed.resize(static_cast<qsizetype>(deflateBound(&stream, static_cast<uLong>(data.size()))));
            stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(data.constData()));
            stream.avail_in = static_cast<uInt>(data.size());
            stream.next_out = reinterpret_cast<Bytef *>(packed.data());
            stream.avail_out = static_cast<uInt>(packed.size());
            deflate(&stream, Z_FINISH);
            packed.resize(static_cast<qsizetype>(stream.total_out));
            deflateEnd(&stream);
        }
        const auto checksum =
            crc32(0, reinterpret_cast<const Bytef *>(data.constData()), static_cast<uInt>(data.size()));
        /* the part that both headers have */
        const QByteArray common = number16(20) + number16(0) + number16(packs ? 8 : 0) + number32(0) +
                                  number32(static_cast<quint32>(checksum)) + number32(packed.size()) +
                                  number32(data.size()) + number16(name.size()) + number16(0);
        m_directory += "PK\x01\x02" + number16(20) + common + number16(0) + number16(0) + number16(0) + number32(0) +
                       number32(m_files.size()) + name;
        m_files += "PK\x03\x04" + common + name + packed;
        m_count++;
    }
    QByteArray finish() const {
        return m_files + m_directory + QByteArray("PK\x05\x06") + number32(0) + number16(m_count) + number16(m_count) +
               number32(m_directory.size()) + number32(m_files.size()) + number16(0);
    }

   private:
    QByteArray m_files, m_directory;
    int m_count = 0;

    template <class Number>
    static QByteArray bytes(Number number) {
        QByteArray ret(sizeof(Number), Qt::Uninitialized);
        qToLittleEndian(number, ret.data());
        return ret;
    }
    static QByteArray number16(qsizetype number) { return bytes(static_cast<quint16>(number)); }
    static QByteArray number32(qsizetype number) { return bytes(static_cast<quint32>(number)); }
};
