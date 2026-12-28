#pragma once

#include <atomic>
#include <vector>

#include <QByteArray>
#include <QString>

#include "core/storage_drives.h"
#include "navit_core_export.h"

/** @brief Where files with places and tracks are on this computer, and where they can be written */
struct TourFolder {
    QString path;
    QString name; /**< For the user, like "Downloads" or "KINGSTON (E:)" */
    bool is_drive = false;
    bool is_read_only = false;
};

/** @brief A file that can be read with read_tour_file() */
struct TourFileEntry {
    QString path;
    QString name;   /**< Without its folder */
    QString folder; /**< The TourFolder::name, with the folder in it if there is one */
};

/**
 * @brief The drives that are plugged in, and the folders where a browser and other programs put files
 *
 * If somebody has set NAVIT_DRIVES it is only what is in there, so that no test looks at the files of a person. Can
 * take seconds, see find_drives().
 */
NAVIT_CORE_EXPORT std::vector<TourFolder> find_tour_folders();

/**
 * @brief Find the files with places and tracks, the last ones first
 *
 * Only looks into the folders and the ones in them, somebody can have thousands of others. At most 200 files.
 */
NAVIT_CORE_EXPORT std::vector<TourFileEntry> find_tour_files(
    const std::vector<TourFolder> &folders, const std::atomic<bool> *canceled = nullptr);

/**
 * @brief Write a new file. One with the same name isn't replaced, the new one gets a number then.
 *
 * @param name What it should be called, without the ending. Everything that isn't allowed in a name is left out.
 * @return The path of the file, empty if it couldn't be written
 */
NAVIT_CORE_EXPORT QString write_tour_file(const QString &folder, const QString &name, const QByteArray &gpx);
