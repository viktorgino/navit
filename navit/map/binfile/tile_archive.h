#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <QString>
#include <QtEndian>

struct file;

/**
 * @brief The data of a tile
 *
 * It consists of numbers of 32 bits in little endian. The data belongs to the cache of the files or to the mapped file,
 * so a tile must not exist longer than its archive.
 */
class Tile {
   public:
    /** @param data Is released by the tile, see file_data_free() */
    Tile(int number, struct file *file, unsigned char *data, std::size_t size)
        : m_data(data, {file}), m_words(reinterpret_cast<const std::int32_t *>(data), size), m_number(number) {}

    int number() const { return m_number; }
    /** Not converted to the byte order of the computer, see word() */
    std::span<const std::int32_t> words() const { return m_words; }

    static int word(const std::int32_t *data) { return qFromLittleEndian(*data); }

   private:
    struct Release {
        struct file *file;
        void operator()(unsigned char *data) const;
    };
    std::unique_ptr<unsigned char, Release> m_data;
    std::span<const std::int32_t> m_words;
    int m_number;
};

/**
 * @brief The file of a binfile map: a zip file with a member for each tile
 *
 * The central directory is not read as a whole, because it is large for a large map. All of its entries have the same
 * size, that's why a tile can be found by its number. The last entry is the index, which refers to the other tiles.
 *
 * A map can also be a single tile that is not in a zip file.
 *
 * Several threads can read tiles at the same time. Everything that is read from the file is checked, a tile that is
 * damaged is left out.
 */
class TileArchive {
   public:
    /** @param[out] error Why the file can't be used */
    static std::unique_ptr<TileArchive> open(const QString &path, QString &error);

    /** @return Nothing if there is no such tile, or if it is damaged. This is logged once. */
    std::optional<Tile> read(int number) const;

    /** The tile that refers to the other ones */
    int index() const { return m_index; }
    /** Whether tiles can refer to other ones */
    bool isZip() const { return m_entry_size != 0; }

    /** @brief Log that a tile is damaged, but not for each one: a map is read again and again */
    void reportDamage(int tile, const char *problem) const;

   private:
    struct FileDeleter {
        void operator()(struct file *file) const;
    };
    using File = std::unique_ptr<struct file, FileDeleter>;

    /** An entry of the central directory */
    struct Entry {
        bool is_index = false;
        int disk = 0;           /**< The number of the file that has the tile */
        qint64 header = 0;      /**< Offset of the local header in that file */
        std::size_t length = 0; /**< Of the entry */
    };

    QString m_path;
    std::vector<File> m_files; /**< A map can be split, the last file has the central directory */
    qint64 m_directory = 0;    /**< Offset of the central directory */
    qint64 m_directory_size = 0;
    int m_entry_size = 0; /**< Of each entry of the central directory, 0 if the map isn't a zip file */
    int m_index = 0;
    mutable std::atomic<bool> m_damage_reported = false;

    explicit TileArchive(const QString &path) : m_path(path) {}

    static File openFile(const QString &path);
    struct file *main() const { return m_files.back().get(); }

    /** @return Why the file can't be used, empty if it can */
    QString readDirectory();
    QString openOtherFiles(int count);
    /** @param offset In the central directory */
    std::optional<Entry> readEntry(qint64 offset) const;
    /** @return The offset of the entry for the index */
    std::optional<qint64> findIndex() const;
};
