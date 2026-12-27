#pragma once

#include <optional>

#include <QDateTime>
#include <QString>

#include "navit_core_export.h"

/**
 * @brief What the user has chosen for the maps, and what Navit remembers for that
 *
 * What the user hasn't chosen is as in the configuration. The file is beside the one with the saved places.
 */
struct NAVIT_CORE_EXPORT MapSettings {
    /** Whether Navit asks the server once a day for the list of maps. Nothing: nobody has answered that yet. */
    std::optional<bool> checks_updates = {};
    /** Whether downloads and the check wait for a network without a limit. Nothing: nobody has changed it. */
    std::optional<bool> needs_wifi = {};
    /** When a server has answered the last time, by the clock of this device. Invalid if that never happened. */
    QDateTime checked = {};
    /** The MapCatalog::number of the list whose updates the user has seen */
    qint64 seen_list = 0;

    bool operator==(const MapSettings &) const = default;

    /** @brief Read a small file. What is missing or wrong in it is as if the user hadn't chosen it. */
    static MapSettings read(const QString &file);
    /** @brief Write it, waits for the disk */
    bool write(const QString &file) const;
};
