#pragma once

#include <map>
#include <optional>
#include <vector>

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QUrl>

#include "navit_core_export.h"

/** @brief How a map that the user wants gets there, see WantedMap */
enum class WantedState { Queued, Paused, Failed };

/** @brief A build that is being installed, with everything that is needed to go on after a restart without the catalog
 */
struct WantedMap {
    QString folder; /**< Empty until its installation has begun */
    qint64 build = 0;
    QString kind; /**< Of the routes, see PackageContent::kinds */
    WantedState state = WantedState::Queued;
    QString failure;  /**< A name for the reason, see MapFailure */
    qint64 order = 0; /**< In the queue, the lowest one is the next */
    QUrl manifest;    /**< The files are beside it */
    qint64 manifest_size = 0;
    QByteArray manifest_sha256;
    QByteArray signature; /**< Empty if there is none. In hexadecimal, like the next one. */
    QByteArray key;       /**< Of a maker that Navit doesn't know */
    /** The user wants it although it isn't from Navit. It only becomes InstalledRegion::accepted with this build. */
    bool is_accepted = false;
    std::map<QString, QString> names;

    /** Whether it comes from a WaypackFile, and not from a server */
    bool isFromFile() const { return manifest.isLocalFile(); }
    bool operator==(const WantedMap &) const = default;
};

/** @brief Who has made the active build, and that the user wants it. Nothing is set for the ones of Navit. */
struct AcceptedMaker {
    QByteArray key;      /**< In hexadecimal, empty if the package had no signature. Updates with it don't ask again. */
    QByteArray manifest; /**< SHA-256 of the manifest if it was accepted without a signature */
    QString name;        /**< What the package says */

    bool isEmpty() const { return key.isEmpty() && manifest.isEmpty(); }
    bool operator==(const AcceptedMaker &) const = default;
};

/** @brief The folders that Navit has made for a region. All names are the ones of isFolder(). */
struct InstalledRegion {
    QString active; /**< The build that is used */
    /** The builds before it. They are deleted as soon as the active one was opened by the program. */
    QStringList previous;
    /** They are deleted as soon as nobody uses them. Each name also stands for the ones with `.part` and `.old`. */
    QStringList garbage;
    std::optional<WantedMap> wanted;
    AcceptedMaker accepted;

    /** Whether Navit has made a folder. Only these are ever deleted. */
    bool isOwn(const QString &folder) const;
    bool isEmpty() const { return active.isEmpty() && previous.isEmpty() && garbage.isEmpty() && !wanted; }
    bool operator==(const InstalledRegion &) const = default;
};

/**
 * @brief The content of `installed.json`: which folder of each region is used
 *
 * The folder of the maps looks like this:
 *
 *     installed.json
 *     gb-wls/2026110101-car/       the build and the kind of its routes, never changed after it is ready
 *     gb-wls/2026120101-car.part/  is being installed
 *     gb-wls/2026100101-car.old/   is being deleted
 *
 * A new build only counts when this file says so, and it is replaced at once. The one before it is kept as
 * `installed.json.last`: not every file system can replace a file in a way that survives a power loss.
 *
 * **A folder that isn't in here was put there by the user.** It is used too, but never changed or deleted.
 *
 * What is read is checked, the disk could be from somebody else.
 */
struct NAVIT_CORE_EXPORT InstalledMaps {
    enum class Condition {
        Missing, /**< There is no file, or no folder */
        Damaged,
        Newer, /**< It is from a later version of Navit, which could have other rules */
        Good
    };

    std::map<QString, InstalledRegion> regions;
    Condition condition = Condition::Missing;
    bool is_last = false; /**< It is the content of installed.json.last, the other file can't be used */

    /** @param folder The one of all maps */
    static InstalledMaps read(const QString &folder);

    QByteArray toJson() const;

    /** Also not one that Windows uses for a device, like `con` */
    static bool isRegion(const QString &name);
    /** Whether it is a name like `2026110101-car` that Navit gives to a finished build */
    static bool isFolder(const QString &name);
    /** @param number From 1 on, if there is another folder with this name already */
    static QString folderName(qint64 build, const QString &kind, int number = 1);
    static qint64 buildOf(const QString &folder);
    static QString kindOf(const QString &folder);

    /**
     * @brief Find the maps to open
     *
     * It only reads the names of the folders and installed.json, so it is fast enough for the start.
     *
     * @param folder The one of all maps
     * @return For each map the folders to try, the best one is the first. The others are only for the case that it
     * can't be opened any more.
     */
    static std::vector<QStringList> foldersToOpen(const QString &folder);
    /** @brief The same for one region, without its path */
    static std::vector<QStringList> foldersToOpen(const InstalledRegion &region, const QStringList &finished);
    /** @return The finished folders of a region with a manifest, the newest one first */
    static QStringList finishedFolders(const QString &folder, const QString &region);
};
