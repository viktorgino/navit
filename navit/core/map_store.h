#pragma once

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

#include <QByteArray>
#include <QByteArrayList>
#include <QString>
#include <QStringList>

#include "core/disk_files.h"
#include "core/downloader.h"
#include "core/installed_maps.h"
#include "core/region_package.h"
#include "navit_core_export.h"

/** @brief Why a map can't be installed, or why the maps can't be changed at all */
enum class MapFailure {
    None,
    Stopped,         /**< By the user or the end of the program, that isn't an error */
    Download,        /**< See DownloadFailure */
    NoSpace,         /**< MapProblem::missing says how much */
    TooLargeForDisk, /**< A single file is too large, like on FAT32 */
    NoStorage,       /**< The folder of the maps isn't there, for example without the SD card */
    WriteError,      /**< The disk has a problem, or it can only be read */
    InUse,           /**< Another program changes the maps */
    NewerVersion,    /**< A later version of Navit has installed maps there, or the file on the server is for one */
    UnsafeFolder,    /**< There is a link or something else where a folder should be, nothing is done there */
    Damaged,         /**< It isn't what the server or the maker has promised */
    WrongSignature,
    Unsigned,    /**< A catalog without a signature, there is no question for that */
    Older,       /**< The server offers an older catalog than the last one */
    NotUsable,   /**< This version of Navit can't use it */
    LessThanNow, /**< It would replace a map that has more, for example the search */
    NoFile,      /**< The WaypackFile can't be read, for example without the USB stick */
    OtherMaps,   /**< Somebody else has put maps there, and the user doesn't know that. See MapStore::adopt() */
    DamagedFile, /**< The WaypackFile isn't what its maker has promised, or it is incomplete */
    DamagedCopy, /**< What was read from the other disk isn't what was written there, see MapStore::takeMapsFrom() */
    Unknown      /**< From a file of another version */
};

struct MapProblem {
    MapFailure failure = MapFailure::None;
    DownloadFailure download = DownloadFailure::None;
    qint64 missing = -1; /**< Bytes that have to be freed, -1 if it isn't known */
    QString detail;      /**< For the user, in addition. Can be empty. */

    MapProblem() = default;
    MapProblem(MapFailure failure, QString detail = {}) : failure(failure), detail(std::move(detail)) {}

    explicit operator bool() const { return failure != MapFailure::None; }
    /** @return What is wrong, for the user. Empty if nothing is */
    NAVIT_CORE_EXPORT QString text() const;
    bool operator==(const MapProblem &) const = default;

    /** For installed.json */
    static QString nameOf(MapFailure failure);
    static MapFailure fromName(const QString &name);
};

/** @brief Who has made a package that isn't from Navit. The user has to decide whether he wants to use it. */
struct MakerQuestion {
    /** The maker says that he is this one. Nobody has checked it. Can be empty. */
    QString maker = {};
    QByteArray key = {};      /**< In hexadecimal. Empty if there is no signature, then each update asks again. */
    QByteArray manifest = {}; /**< SHA-256 of what was signed or not */
    bool was_other = false;   /**< The map that is installed is from somebody else, or from Navit */
    bool is_catalog = false;  /**< It is about the list of all maps, and not about a single one */
    bool is_file = false;     /**< The map comes from a WaypackFile, and not from a server */

    bool operator==(const MakerQuestion &) const = default;
};

/** @brief A map that is in a folder already, and who has made it */
struct PlacedMap {
    QString path;
    QString region;
    std::map<QString, QString> names;
    qint64 build = 0;
    QByteArray manifest;        /**< SHA-256 of its description, in hexadecimal like the #key */
    bool is_from_navit = false; /**< The next two are empty then */
    QByteArray key;             /**< The maker has really signed it with this one. Empty without a signature. */
    QString maker;              /**< What the package says */
};

/** @brief Which maps of others the user has agreed to */
struct AcceptedMaps {
    QByteArrayList keys;      /**< Of makers, in hexadecimal */
    QByteArrayList manifests; /**< Like PlacedMap::manifest */

    bool has(const PlacedMap &map) const {
        return map.is_from_navit || (!map.key.isEmpty() && keys.contains(map.key)) || manifests.contains(map.manifest);
    }
};

/** @brief What only tests change */
struct MapStoreOptions {
    /** Create the folder of the maps if it was never there. Not if it could be on a disk that is missing now. */
    bool may_create_folder = false;
    std::vector<QByteArray> keys; /**< See Signature::knownKeys() */
    RegionPackageReader reader = RegionPackageReader::current();
    qint64 reserve = 100'000'000;            /**< Stays free, for the rest of the system */
    std::function<qint64()> free_space = {}; /**< Instead of the one of the disk */
    qint64 largest_file = 0;                 /**< Instead of the limit of the file system */
    qint64 flush_size = 16 * 1024 * 1024;    /**< After a power loss at most this much is copied again */
    /** Before each step after which the disk is different. The name is only for messages. */
    std::function<void(const char *step)> at_step = {};
    std::function<bool()> before_write = {}; /**< See UnpackWatcher */
    std::function<bool()> before_list = {};  /**< The same for installed.json */
    /** Before each part of a WaypackFile is read, `false` if the stick isn't there any more */
    std::function<bool()> before_read = {};
};

/** @brief Tells somebody how it goes on, and is told when to stop */
struct MapWatcher {
    std::shared_ptr<const std::atomic<bool>> stop = std::make_shared<const std::atomic<bool>>(false);
    std::function<void(qint64 done, qint64 total)> progress = {}; /**< In bytes, often */
};

/**
 * @brief The installed maps on the disk, and each step to get a new one there
 *
 * A map is usable at every moment, also if the power fails: nothing of the current build is touched before the new one
 * is complete, was opened and is written in installed.json, see InstalledMaps. docs/package.rst has the whole order.
 *
 * Only files with the names of a package are written or deleted, only in folders that installed.json lists, and never
 * behind a link.
 *
 * installed(), change() and save() can be called by any thread, the first two never wait for the disk. Everything else
 * belongs to a single thread which may wait. MapManager decides what is done and loads the files.
 */
class NAVIT_CORE_EXPORT MapStore {
   public:
    /** @param folder The one of all maps, without variables */
    explicit MapStore(const QString &folder, MapStoreOptions options = {});

    const QString &folder() const { return m_folder; }

#pragma region Record

    InstalledMaps installed() const;
    /** @return Nothing special if Navit has never installed it */
    InstalledRegion region(const QString &id) const;
    /** @brief Change it in the memory. save() has to follow, before anything on the disk depends on it. */
    void change(const std::function<void(InstalledMaps &)> &function);
    /** @brief Wait until the last change is on the disk, does nothing if it is already */
    MapFailure save();
    /** @return Why the last save() couldn't write it, `None` if it is there. For any thread, never waits. */
    MapFailure saveFailure() const { return m_save_failure; }

#pragma endregion
#pragma region Start and end

    /** @brief Whether there is something of Navit in the folder. Otherwise nothing has to be written there at the
     * start. */
    bool isUsed() const;
    /** @brief Get the right to change something and read what is there, nothing happens if it was open already
     * @return `InUse`, `WriteError` and `NewerVersion` if installed() can only be shown */
    MapFailure open();
    bool isOpen();

    /** @brief A map that is used, or that would be used after a restart */
    struct Found {
        QString folder; /**< With its path */
        bool is_own = false;
        bool is_foreign = false; /**< It #is_own, but it has no signature with a key that Navit knows */
        qint64 size = 0;         /**< Of all its files */
        /** Files that are missing or have the wrong size, but it can be opened without them. Only if it #is_own. */
        QStringList damaged;
        bool is_used = false; /**< The program has opened it, see setInUse() */
        std::shared_ptr<const RegionPackage> package;
    };
    /** @brief The active build of a region if it can't be opened any more, or isn't there */
    struct Broken {
        QString folder; /**< Like InstalledRegion::active */
        QString error;  /**< For the user */
    };
    /** By region. A broken one can also be found, then that is another build which is used instead. */
    struct Maps {
        std::map<QString, Found> found;
        std::map<QString, Broken> broken;
        /** The program has opened a map in this folder that isn't one of #found, for example one that was removed */
        bool uses_others = false;
        bool knows_use = false; /**< setInUse() was called, otherwise nothing is known about that */
        bool is_there = false;  /**< The list was still there at the end. Otherwise some maps can be missing here. */
    };
    /** @return How many bytes can be written before the disk is full, -1 if it isn't known */
    qint64 freeSpace() const;
    /** @return How many bytes an installation that isn't finished has on the disk already. Without the files that it
     * has taken over from the map before. */
    qint64 loadedSize(const QString &region) const;
    /** @return Bytes that stay free for the rest of the system */
    qint64 reserve() const { return m_options.reserve; }

    /** @return Also what the user has put there. This only reads, and only the beginning of each file. */
    Maps findAll() const;

    /** @param folders What the program has opened, with their paths. Nothing is deleted before this is known. */
    void setInUse(const QStringList &folders);
    /**
     * @brief Finish what was interrupted and delete what nobody needs any more
     *
     * A build that was replaced is deleted if the new one is one of the folders in setInUse(). It does nothing if the
     * folder isn't open. If the disk is too full for the list, what the last list doesn't use either is deleted first.
     */
    void cleanUp();

#pragma endregion
#pragma region Installing

    struct Begun {
        MapProblem problem = {};
        bool is_done = false;          /**< Nothing is left to do, or nothing is wanted any more */
        DownloadRequest manifest = {}; /**< To load first */
    };
    /** @brief Make the folder for the wanted build of a region, or find the one from before */
    Begun begin(const QString &region, const MapWatcher &watcher);

    struct Prepared {
        MapProblem problem = {};
        std::optional<MakerQuestion> question = {};
        std::vector<DownloadRequest> files = {}; /**< What has to be loaded */
    };
    /** @brief Check the manifest and the space, and take over what didn't change
     * @param accepted_key Of a maker who was accepted for all of his maps, in hexadecimal */
    Prepared prepare(const QString &region, const QByteArray &accepted_key, const MapWatcher &watcher);

    /**
     * @brief Copy a file out of a WaypackFile, instead of loading it from a server
     *
     * It goes on with what is there from an earlier try, and compares the hash of the whole file at the end. The
     * watcher gets the bytes of this file.
     */
    MapProblem copyFile(const DownloadRequest &request, const MapWatcher &watcher) const;

    /** @brief Unpack and open the loaded files, and use them from now on */
    MapProblem finish(const QString &region, const MapWatcher &watcher);

#pragma endregion

    /** @brief Read all files of a map and compare them with the manifest
     * @return The names of the ones that are damaged, `manifest.json` if there is none. Not complete if it was stopped.
     * A manifest doesn't need hashes to be opened, files without one can't be checked. The files are read from the disk
     * and not from the memory of the system if that is possible, see DiskFiles::MediumReader.
     */
    QStringList check(const QString &folder, const MapWatcher &watcher) const;

#pragma region Moving

    /** @return Everything in the folder that could ever be opened, also without open(). This only reads. */
    std::vector<PlacedMap> finishedMaps() const;
    /**
     * @brief Begin to use a folder that can be from anybody, like the one on a card
     *
     * It has a list that says what the user wants and whom he trusts, but that may have been another user. So nothing
     * of that is taken over: interrupted installations are cancelled, and there must not be any map that isn't accepted
     * here. It has to be open.
     *
     * @return `OtherMaps` if there is one, then nothing has changed
     */
    MapProblem adopt(const AcceptedMaps &accepted);

    /**
     * @brief Copy all maps of another folder into this one, and use them here from now on
     *
     * Nothing changes in the other folder. The maps only count here when all of them are complete, that is one step.
     * If this ends in between or fails, undoTaking() deletes what is here already.
     *
     * A map that the user has put into the other folder becomes one of Navit here. If the same or a newer map is here
     * already it stays, but only if it has everything that the other one has, and if all of its files are intact.
     *
     * Each copy is read from the disk again and compared with its manifest. If one is damaged and the map in the other
     * folder isn't, the problem is `DamagedCopy` with its region. The copy of a damaged map is as good as that one.
     *
     * Nothing is done if a map of Navit can't be opened there, it would be gone without a word otherwise. The problem
     * is `NotUsable` then, with its region.
     *
     * @param goes_on What is here already is from the same copy, which was interrupted
     */
    MapProblem takeMapsFrom(const MapStore &source, bool goes_on, const MapWatcher &watcher);
    void undoTaking();
    /**
     * @brief Delete the maps that are in another folder now, as soon as nobody uses them. One that is better than the
     * one there stays.
     * @return Whether there is nothing left to do
     */
    bool deleteMoved(const MapStore &target);

#pragma endregion

   private:
    const QString m_folder;
    const MapStoreOptions m_options;

    mutable std::mutex m_mutex; /**< For the next two, never held while the disk is used */
    InstalledMaps m_installed;
    qint64 m_version = 0;

    std::mutex m_writing; /**< For what follows, only who writes installed.json or opens it has it */
    qint64 m_saved = 0;   /**< The #m_version on the disk */
    bool m_is_open = false;
    bool m_was_there = false; /**< The folder existed before, so it is never created again */
    bool m_has_good_file = false;
    QByteArray m_content;    /**< Of installed.json, empty if there was none */
    InstalledMaps m_on_disk; /**< The same, to know what a restart would find */
    DiskFiles::FolderLock m_lock;
    std::atomic<MapFailure> m_save_failure = MapFailure::None;

    /* only for the thread that does the work */
    std::optional<InstalledMaps> m_before_taking;
    bool m_knows_use = false;
    QStringList m_in_use;

    /** What is wanted, as it is in its folder */
    struct Content {
        PackageContent package = {};
        std::optional<MakerQuestion> question = {};
        AcceptedMaker maker = {}; /**< Empty if it is from Navit */
        MapProblem problem = {};
    };

    void at(const char *step) const {
        if (m_options.at_step) m_options.at_step(step);
    }
    QString path(const QString &region, const QString &folder = {}) const;

    MapFailure openLocked();
    MapFailure saveLocked();
    bool writeList(const QByteArray &json);
    bool deleteForTheList();
    bool isFromNavit(const QByteArray &manifest, const QByteArray &signature) const;
    bool isSameStorage() const;
    MapFailure closeOther();
    MapProblem writeError(qint64 needed = 0) const;
    qint64 largestFile() const;
    bool isInUse(const QString &path) const;
    QStringList wrongSizes(const QString &folder) const;
    bool hasAsMuch(const QString &folder, const QString &other) const;

    void removeEmptyFolder();
    MapProblem copyMap(const QString &from, const QString &to, const MapWatcher &watcher, qint64 &done, qint64 total);
    MapProblem checkCopy(
        const QString &from, const QString &to, const QString &region, const MapWatcher &watcher) const;
    QString freeFolderName(const QString &region, const InstalledRegion &entry) const;
    Content readContent(const QString &region, const QString &path, const QByteArray &accepted_key) const;
    MapProblem takeOver(
        const QString &region, const QString &part, std::vector<PackageFile> &files, const MapWatcher &watcher);
    MapProblem checkSpace(
        const QString &part, const std::vector<PackageFile> &copies, const std::vector<PackageFile> &files) const;
    MapProblem openAll(
        const QString &region, const QString &path, const PackageContent &content, const MapWatcher &watcher) const;
    MapProblem activate(const QString &region, const QString &folder, const Content &content);
    MapProblem finishLastStep(const QString &region, const QString &folder, const MapWatcher &watcher);
    bool deleteFolder(const QString &region, const QString &folder);
};
