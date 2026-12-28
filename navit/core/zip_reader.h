#pragma once

#include <vector>

#include <QByteArray>
#include <QIODevice>
#include <QString>
#include <QStringList>

/**
 * @brief Reads the files in a ZIP archive, only what is needed for a KMZ file
 *
 * Nothing is written to a disk, so the names can't lead anywhere. Archives with encryption, with several parts or with
 * more than 4 GB aren't known.
 */
class ZipReader {
   public:
    struct Content {
        QByteArray data;           /**< Everything before a mistake */
        bool is_damaged = false;   /**< Or it is packed in a way that isn't known */
        bool is_too_large = false; /**< There is no #data then */
    };

    /** @param file Has to be open and to exist longer than this */
    explicit ZipReader(QIODevice &file);

    /** In the order of the archive, empty if it isn't one. Can have the same name more than once. */
    QStringList names() const;
    /** @brief Unpack the first file with this name. @param max_size A few KB can become some GB */
    Content read(const QString &name, qint64 max_size);

   private:
    struct Entry {
        QString name;
        int method = 0;
        quint32 checksum = 0;
        qint64 packed = 0, size = 0;
        qint64 offset = 0; /**< Of its header */
    };

    QIODevice &m_file;
    std::vector<Entry> m_entries;

    void readDirectory();
};
