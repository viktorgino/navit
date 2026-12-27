#pragma once

#include <atomic>
#include <map>
#include <optional>
#include <vector>

#include <QByteArray>
#include <QString>
#include <QUrl>

#include "core/map_catalog.h"
#include "core/map_store.h"
#include "core/region_package.h"
#include "core/storage_drives.h"
#include "navit_core_export.h"

/**
 * @brief The map of a region in a single file, `<region>-<build>.waypack`, for a USB stick
 *
 * It is a plain tar with the files that a server would have: `manifest.json`, its signature and key, and the packed
 * parts. See docs/package.rst.
 *
 * It can be from anybody. Only files with these names are seen, without any folder in front of them. Everything else in
 * it is skipped: other files, folders, links and devices. Nothing is ever unpacked to a name from the file.
 *
 * Reading can take long or fail at any moment, because somebody has pulled out the stick. No file stays open.
 */
class NAVIT_CORE_EXPORT WaypackFile {
   public:
    enum class Condition {
        Good,
        Missing,    /**< Also if it can't be read */
        Incomplete, /**< It ends too early, like after a copy that was interrupted */
        Wrong       /**< It is something else, or somebody has made it in a wrong way */
    };
    struct Entry {
        qint64 position = 0, size = 0;
    };

    /** Reads only where which file is */
    explicit WaypackFile(const QString &path);

    Condition condition() const { return m_condition; }
    const QString &path() const { return m_path; }
    /** @return `nullptr` if there is none. Its bytes are all there. */
    const Entry *find(const QString &name) const;
    /** @return A small file. Nothing if it isn't there, can't be read or has more than `max_size` bytes. */
    std::optional<QByteArray> read(const QString &name, qint64 max_size) const;

    /** @brief The address of a file in it, to use it like one on a server */
    static QUrl addressOf(const QString &path, const QString &name = {});
    /** @return The path of the whole file. Empty if it isn't such an address. That includes other computers: the
     * address can come from a card that somebody has prepared. */
    static QString pathOf(const QUrl &address);

   private:
    QString m_path;
    Condition m_condition = Condition::Missing;
    std::map<QString, Entry> m_entries;

    Condition readEntries();
};

/** @brief A WaypackFile that was found on a drive, for the user */
struct MapFile {
    QString path = {};
    QString drive = {}; /**< Its name */
    qint64 size = 0;
    /** What is in it, like in the list of a server. The CatalogRegion::manifest is an address of WaypackFile. Without
     * an id if nobody knows it. */
    CatalogRegion region = {};
    MapProblem problem = {}; /**< Why it can't be installed */
};

/** @brief Find out what is in a file. It isn't checked who has made it, and whether its content is damaged. */
NAVIT_CORE_EXPORT MapFile describe_map_file(const QString &path, const RegionPackageReader &reader);

/** @brief Look for files at the top of the drives, and in their folders `maps` */
NAVIT_CORE_EXPORT std::vector<MapFile> find_map_files(
    const std::vector<StorageDrive> &drives, const RegionPackageReader &reader, const std::atomic<bool> &stop);
