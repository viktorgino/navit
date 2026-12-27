#pragma once

#include <functional>
#include <map>
#include <mutex>
#include <optional>

#include <QByteArrayList>
#include <QDateTime>
#include <QString>
#include <QStringList>

#include "navit_core_export.h"

/** @brief What the user has chosen for the maps, and what Navit remembers for that. What he hasn't chosen is as in the
 * configuration. */
struct NAVIT_CORE_EXPORT MapSettings {
    /** @brief A map that was installed the last time, to say what is missing without its card */
    struct KnownMap {
        std::map<QString, QString> names = {};
        qint64 build = 0, size = 0;
        bool operator==(const KnownMap &) const = default;
    };

    /** Whether Navit asks the server once a day for the list of maps. Nothing: nobody has answered that yet. */
    std::optional<bool> checks_updates = {};
    /** Whether downloads and the check wait for a network without a limit. Nothing: nobody has changed it. */
    std::optional<bool> needs_wifi = {};
    /** When a server has answered the last time, by the clock of this device. Invalid if that never happened. */
    QDateTime checked = {};
    /** The MapCatalog::number of the list whose updates the user has seen */
    qint64 seen_list = 0;

    QString folder = {};      /**< Where the maps are, empty for the one of the configuration */
    QString drive = {};       /**< The name of the drive with the #folder, for the user */
    QString moving_to = {};   /**< The maps are being moved there. If that was interrupted it goes on. */
    QString moving_name = {}; /**< Like #drive, for #moving_to */
    /** The maps of others that are at #moving_to already, and that the user has agreed to. See PlacedMap::manifest */
    QByteArrayList moving_accepted = {};
    QStringList moved_from = {};           /**< The maps there can be deleted as soon as nobody uses them any more */
    std::map<QString, KnownMap> maps = {}; /**< By region */
    QString maps_folder = {};              /**< Where the #maps were. They are missing if it is still the one to use. */

    bool operator==(const MapSettings &) const = default;

    /** @brief Read a small file. What is missing or wrong in it is as if the user hadn't chosen it. */
    static MapSettings read(const QString &file);
    /** @brief Write it, waits for the disk */
    bool write(const QString &file) const;

    /** @return The file of Navit, beside the one with the saved places */
    static QString defaultFile();
    /**
     * @brief Where the maps are
     *
     * @param configured The folder in the configuration, with variables. If it isn't the usual one it wins.
     * @return The same, or the one that the user has chosen
     */
    static QString chosenFolder(const QString &configured);
    /** @brief Whether the user can choose another folder than this one of the configuration */
    static bool canChoose(const QString &configured);
};

/** @brief The settings and their file. For all threads. */
class NAVIT_CORE_EXPORT MapSettingsFile {
   public:
    /** @param file Is read at once. Without one nothing is remembered. */
    explicit MapSettingsFile(const QString &file) : m_file(file), m_settings(MapSettings::read(file)) {}

    MapSettings get() const;
    /** @brief Change them in the memory. save() has to follow. */
    void change(const std::function<void(MapSettings &)> &function);
    /** @brief Wait until the last change is on the disk */
    bool save();

   private:
    const QString m_file;
    mutable std::mutex m_mutex; /**< Never held while the disk is used */
    MapSettings m_settings;
    std::mutex m_writing;
};
