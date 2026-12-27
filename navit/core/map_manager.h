#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <vector>

#include <QByteArrayList>
#include <QDateTime>
#include <QElapsedTimer>
#include <QObject>
#include <QStringList>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>

#include "core/downloader.h"
#include "core/map_catalog.h"
#include "core/map_file.h"
#include "core/map_settings.h"
#include "core/map_store.h"
#include "core/map_swapper.h"
#include "core/network_watcher.h"
#include "core/small_download.h"
#include "core/storage_drives.h"
#include "navit_core_export.h"

/** @brief What happens with the map of a region. While there is a new one, the last one can still be used. */
enum class MapState {
    Available, /**< On the server */
    Queued,    /**< Waits for others. One map is loaded at a time. */
    Downloading,
    Paused,
    Verifying,  /**< The description, and what is there already */
    Asking,     /**< It isn't from Navit, see MapManager::question() */
    Installing, /**< It is unpacked and opened */
    Installed,
    UpdateAvailable,
    Missing, /**< It was installed, but its card or disk isn't there now. Nothing can be done with it. */
    Failed   /**< MapRegion::problem says why. MapManager::resume() tries it again. */
};

/** @brief A region that can be installed or is installed, or a group of them. For the interface. */
struct MapRegion {
    QString id;
    std::map<QString, QString> names; /**< By language, there is always an English one */
    QString parent;                   /**< A group, or empty */
    bool is_group = false;            /**< Nothing else is set then */

    MapState state = MapState::Available;
    /** Why it has failed, or why a download waits for its next try */
    MapProblem problem;

    qint64 build = 0;               /**< The newest one, or the one that is being installed. 0 if none is known */
    std::vector<CatalogKind> kinds; /**< What the server offers */
    /** MapManager::install() would do something, and this version of Navit can use the result */
    bool can_install = false;
    /** What install() would load at most, and how large the map would be. 0 if there is nothing on the server. An
     * update usually loads less, that is only known when it has begun. */
    qint64 new_download = 0, new_size = 0;
    bool is_wanted = false; /**< It is being installed, or that was paused or has failed */
    /** It #is_wanted from a MapFile. The state MapState::Downloading means that it is copied then, and #new_download
     * and #new_size aren't known. */
    bool is_from_file = false;
    /** It is MapState::Queued because the network could cost something, see MapManager::downloadAnyway() */
    bool waits_for_wifi = false;
    /** Bytes that are on the disk already if it #is_wanted. MapManager::cancel() deletes them. Without what was taken
     * over from the installed build. It can be a few seconds old. */
    qint64 loaded = 0;

    qint64 installed_build = 0; /**< 0 if there is no map */
    QString installed_kind;     /**< Of its routes, like CatalogKind::name */
    qint64 installed_size = 0;
    bool is_by_hand = false; /**< The user has put it there. It is used, but can't be removed here. */
    bool is_foreign = false; /**< Not from Navit, the user has accepted that */
    /** The program shows the installed build, and not the one before it. See MapManager::swap(). */
    bool is_used = false;
    /** The installed build can't be opened any more. If there is another one it is used instead, otherwise this is
     * MapState::Failed. install() loads it again. */
    bool is_broken = false;
    QString maker;       /**< Who says that he has made it, if it is_foreign. Can be empty. */
    QStringList damaged; /**< Files that checkMaps() has found, or that are too short. install() loads them again. */
    bool is_checking = false; /**< By checkMaps(), then the next two are for this */

    /** Bytes of the whole map: loaded ones while it is MapState::Downloading, otherwise what was read or unpacked */
    qint64 done = 0, total = 0;
    double speed = 0;      /**< Of the download, in bytes per second. 0 if it isn't known. */
    int seconds_left = -1; /**< Of the download, -1 if it isn't known */
};

/** @brief What a MapFile is good for */
enum class MapFileUse {
    None,   /**< It can't be installed, see MapManager::problemOf() */
    New,    /**< There is no map of this region */
    Update, /**< It is newer */
    Repair, /**< The same build is damaged */
    Running,
    Installed,
    Older
};

/** @brief When Navit asks a server for the list of maps by itself. Only tests need other times. */
struct UpdateTimes {
    std::chrono::milliseconds interval = std::chrono::hours(24);
    std::chrono::milliseconds try_again = std::chrono::hours(1); /**< At least between two tries */
    std::chrono::milliseconds first = std::chrono::minutes(1);   /**< After the start, which has enough to do */
    std::chrono::milliseconds look = std::chrono::minutes(15);   /**< Between two looks at the clock */
    std::function<QDateTime()> now = [] { return QDateTime::currentDateTimeUtc(); };
};

/** @brief A place where all maps can be */
struct MapPlace {
    QString folder;
    QString name;           /**< Of the drive, empty for the memory of the device */
    bool is_inside = false; /**< It is the memory of the device */
    qint64 free = -1;       /**< Bytes, -1 if it isn't known */
    qint64 missing = 0;     /**< So many bytes more are needed for the maps that are installed now */
    bool is_used = false;   /**< The maps are there now */
    bool is_there = false;  /**< It is plugged in */
    bool operator==(const MapPlace &) const = default;
};

/** @brief How far it is when the maps get another place */
struct MapMove {
    QString name; /**< Like MapPlace::name */
    qint64 done = 0, total = 0;
    bool is_ending = false; /**< MapManager::cancelMove() was called */
};

struct MapManagerOptions {
    QUrl catalog;         /**< The address of the list of all maps. Without one nothing is ever loaded. */
    QString catalog_file; /**< Where the last list is kept, for the time without a network. Can be empty. */
    MapStoreOptions store = {};
    DownloadOptions downloads = {}; /**< Only for tests */
    DriveFinder drives = {};        /**< Where the user can have MapFiles. Nowhere if it is empty. */
    QString settings_file = {};     /**< Where MapSettings are kept. Can be empty. It is read at once. */
    bool check_updates = false;     /**< Until the user has chosen something, like the next one */
    bool wifi_only = true;
    std::shared_ptr<NetworkWatcher> network = {}; /**< `nullptr` if nobody knows what kind of network it is */
    UpdateTimes updates = {};
    /** The place inside of the device, with the other ones on the #drives. Empty if the user can't choose any. */
    QString inner_folder = {};
};

/**
 * @brief Knows all maps, and installs, updates and removes them
 *
 * What the user has started goes on after a restart. A map can be used at every moment, see MapStore for the steps.
 *
 * All functions return at once. The disk and the network have their own threads. The functions have to be called by the
 * thread that the object belongs to, which needs an event loop.
 *
 * No map is loaded by itself: install() has to be called. Only what was interrupted goes on, that is a part of what the
 * user has started. The list is only loaded by itself if the user wants that, see setChecksUpdates().
 */
class NAVIT_CORE_EXPORT MapManager : public QObject {
    Q_OBJECT

   public:
    /** @param folder The one of all maps, without variables */
    explicit MapManager(const QString &folder, MapManagerOptions options = {}, QObject *parent = nullptr);
    /** Waits for the current step: up to 64 MB are flushed, which can be some seconds with a slow SD card. A drive that
     * hangs while somebody looks for files doesn't hold it up. */
    ~MapManager() override;

    /** @return All of them, by their id. The order is up to the interface. */
    std::vector<MapRegion> regions() const;
    /** @return Nothing if it isn't known */
    std::optional<MapRegion> region(const QString &id) const;
    /** @return Whether the folder was read. Before that nothing is known. */
    bool isLoaded() const { return m_is_loaded; }
    /** @return Why nothing can be installed or removed at all now, for example without the SD card. regionsChanged()
     * tells that it is another one. */
    MapProblem problem() const;

    /** @return How many bytes are free for maps, -1 if it isn't known. See measureSpace(). */
    qint64 freeSpace() const { return m_free_space; }
    /** @brief Ask the disk for the free space and for MapRegion::loaded. By itself that is only done after something
     * was installed or deleted. spaceChanged() tells when there is another answer. */
    void measureSpace();
    /** @return How much of the free space is left for other maps than the ones that are being installed: these get
     * theirs first. Negative if it isn't even enough for them, and nothing if it isn't known. */
    std::optional<qint64> availableSpace() const;
    /**
     * @brief Find out early whether a map surely doesn't fit
     *
     * @param available See availableSpace(), it is the same for all regions
     * @return How many bytes have to be freed for a region without a map, 0 if it can fit or if that isn't known. How
     * much it really needs is only known after it was started, see MapFailure::NoSpace.
     */
    static qint64 missingSpace(const MapRegion &region, const std::optional<qint64> &available);

    /**
     * @brief Install a region or its update, after the ones that wait already
     *
     * @param kind Of the routes, one of MapRegion::kinds. If it is empty: as before, or for cars.
     * @return `false` if the server doesn't have it, or nothing better than what is there
     */
    bool install(const QString &region, const QString &kind = {});
    void pause(const QString &region);
    /** Go on after pause() or a failure */
    void resume(const QString &region);
    /** Stop an installation and delete what was loaded for it. The map before stays. */
    void cancel(const QString &region);
    /**
     * @brief Delete the map of a region
     *
     * If the program uses it now, that happens as soon as it has closed it, see MapSwapper. If the folder can't be
     * changed the map stays, and problem() tells why.
     *
     * @return `false` for a map that the user has put there
     */
    bool remove(const QString &region);

    /** @brief Read all installed files and compare them with what they should be. That can take minutes. What can't
     * even be opened is known without it, see MapRegion::is_broken. */
    void checkMaps();
    void stopChecking();
    bool isChecking() const { return m_check.has_value(); }

    /** @return For MapState::Asking. Nobody but the user can answer it. */
    std::optional<MakerQuestion> question(const QString &region) const;
    /** @param is_accepted `false` cancels the installation */
    void answer(const QString &region, bool is_accepted);

    /**
     * @brief Ask the server for the list of all maps
     *
     * @param accepts_older Usually a list that is older than the last one is refused, because somebody could hide an
     * update with it. The user can want it, if the maker has made a mistake with its number.
     */
    void loadCatalog(bool accepts_older = false);
    bool isLoadingCatalog() const { return m_catalog_load.has_value(); }
    /** @return Where the list comes from, empty if no server is set */
    const QUrl &catalogAddress() const { return m_options.catalog; }
    /** @return The last one that was all right, can be `nullptr` */
    const MapCatalog *catalog() const { return m_catalog.get(); }
    /** @return Why the last loadCatalog() has failed. The catalog() is still the one before then. */
    MapProblem catalogProblem() const { return m_catalog_problem; }
    /** @return If the list isn't from Navit. All of its maps are accepted together with it. */
    std::optional<MakerQuestion> catalogQuestion() const;
    void answerCatalog(bool is_accepted);

#pragma region Updates

    /** @brief Whether the server is asked for the list once a day, without a tap. A map is never loaded by that. */
    bool checksUpdates() const { return m_settings.get().checks_updates.value_or(m_options.check_updates); }
    void setChecksUpdates(bool checks);
    /** @return Whether somebody should ask the user for setChecksUpdates(): there is a map that can have updates, and
     * he hasn't chosen anything */
    bool offersUpdateCheck() const;
    /** @return When a server has answered the last time. Invalid if that never happened. */
    QDateTime lastCheck() const { return m_settings.get().checked; }

    /** @return Whether the system tells if a network is a mobile one. Otherwise needsWifi() does nothing. */
    bool knowsNetwork() const { return m_options.network && m_options.network->isCostly().has_value(); }
    /** @brief Whether downloads and checksUpdates() wait while the network is a mobile one or has a limit. What the
     * user taps on is loaded if it is small, like the list. */
    bool needsWifi() const { return m_settings.get().needs_wifi.value_or(m_options.wifi_only); }
    void setNeedsWifi(bool needs_wifi);
    /** @brief Load this map now, see MapRegion::waits_for_wifi */
    void downloadAnyway(const QString &region);

    /** @return Whether there are updates since markUpdatesSeen() */
    bool hasNewUpdates() const;
    /** @brief The user has looked at the maps */
    void markUpdatesSeen();

#pragma endregion
#pragma region Files

    /** @return Whether there can be files() at all */
    bool hasDrives() const { return static_cast<bool>(m_options.drives); }
    /** @return What the last look has found on USB sticks and other drives */
    const std::vector<MapFile> &files() const { return m_files; }
    /**
     * @brief Look for files with maps, filesChanged() tells when that is done
     *
     * @param reads_all Otherwise the drives are only read if there are other ones than the last time, so that they can
     * sleep
     */
    void lookForFiles(bool reads_all);
    bool isLookingForFiles() const { return m_is_looking && m_reads_all; }
    /** The files() were looked for at least once */
    bool hasLookedForFiles() const { return m_has_looked; }
    MapFileUse useOf(const MapFile &file) const;
    /** @return Why a file can't be installed here, also if it is only because of the map that is there */
    MapProblem problemOf(const MapFile &file) const;
    /** @brief Install one of the files(), with the same steps as from a server
     * @return `false` if that makes no sense, see useOf() */
    bool installFile(const QString &path);

#pragma endregion
#pragma region Place

    /** @return Where the maps can be, empty if the user can't choose that. It is as new as files(). The first one is
     * inside of the device. If the one that is used isn't there now, it is the last one. */
    std::vector<MapPlace> places() const;
    /**
     * @brief Move all maps to another one of the places()
     *
     * They can be used all the time, but nothing can be installed or removed until it has ended. If it is interrupted
     * it goes on with the next start. If it fails or is cancelled, they stay where they are.
     *
     * If the maps aren't there now, they stay on their card, and the other place is used from now on.
     *
     * A card can have maps already, from anybody. They are used together with the others then, and of two maps of a
     * region the newer one. Nothing is moved if one of them isn't accepted.
     *
     * @param accepted The ones of others that the user has agreed to, see unknownMapsAt()
     * @return `false` if that isn't possible now, for example while something is being installed
     */
    bool moveTo(const QString &folder, const QByteArrayList &accepted = {});
    /** @return What is at one of the places() already, as new as files() */
    std::vector<PlacedMap> mapsAt(const QString &folder) const;
    /** @return The ones of mapsAt() that are from somebody whose maps the user doesn't have yet */
    std::vector<PlacedMap> unknownMapsAt(const QString &folder) const;
    /** @brief Whether moveTo() has to wait for something that is wanted */
    bool canMove() const;
    void cancelMove();
    std::optional<MapMove> move() const;
    /** @return Whether the card or disk with the maps isn't there now */
    bool isStorageMissing() const { return !m_is_open && m_problem.failure == MapFailure::NoStorage; }
    /** @return Why the last one has failed. If it is about a map, MapProblem::detail is its region. */
    const MapProblem &moveProblem() const { return m_move_problem; }
    /** @return Whether isStorageMissing(), but its place is there and only has no maps. It can be another card, or
     * somebody has deleted everything. */
    bool isStorageEmpty() const { return isStorageMissing() && m_is_folder_empty; }
    /** @brief Forget the maps that were there, and use the place as it is if isStorageEmpty() */
    bool useEmptyStorage();

#pragma endregion
#pragma region Used maps

    /** @return The one of all maps */
    QString folder() const { return store()->folder(); }
    /** @brief Whether the program uses exactly the maps that are installed. If not, swap() tells what it waits for. If
     * that is `Done` it can't, or the user has switched one off in the configuration. `false` until that is known. */
    bool showsInstalledMaps() const { return m_shows_installed; }
    /** @brief Whether the program will use other maps soon, and what it waits for */
    MapSwapState swap() const { return m_swap; }

    /**
     * @brief Tell which packages the program has opened, with their paths
     *
     * An old build is only deleted after the new one was opened by the program, and nothing is deleted before the first
     * call. So each time that the program has opened or closed one it has to tell it.
     */
    void setMapsInUse(const QStringList &folders);
    void setSwap(MapSwapState state);
    /** @brief The disk is gone or there again, so look what there is now */
    void storageChanged();

#pragma endregion

   signals:
    /** At most a few times per second for each region */
    void regionChanged(const QString &region);
    /** Another list of regions(), or several have changed */
    void regionsChanged();
    void questionAsked(const QString &region);
    /** See freeSpace() */
    void spaceChanged();
    /** A new build is ready, and othersInstalled() tells the program to open it */
    void installed(const QString &region, const QString &folder);
    /** The program should open what is installed now, and close the rest */
    void othersInstalled();
    /** See swap() */
    void swapChanged();
    /** Something about move() or moveProblem(), a few times per second */
    void moveChanged();
    /** The maps are in another folder() from now on. Comes before othersInstalled(). */
    void folderChanged(const QString &folder);
    /** The checkMaps() has finished or was stopped */
    void checked();
    /** Also isLookingForFiles() */
    void filesChanged();
    /** Something about places() or isStorageEmpty(), without another drive */
    void placesChanged();
    /** Also catalogProblem(), catalogQuestion() and isLoadingCatalog() */
    void catalogChanged();
    /** Something of the region Updates */
    void settingsChanged();

   private:
    /** Written by the worker, read by the thread of the interface */
    struct Progress {
        std::atomic<bool> stop = false;
        std::atomic<bool> is_cancelled = false; /**< By the user, and not by the end of the program */
        std::atomic<qint64> done = 0, total = 0;
    };
    enum class Step { Begin, Manifest, Prepare, Files, Finish };
    /** The map that is being installed */
    struct Job {
        int number = 0;
        QString region;
        std::map<QString, QString> names; /**< The list of installed maps doesn't have them any more at the end */
        Step step = Step::Begin;
        std::shared_ptr<Progress> progress = std::make_shared<Progress>();
        bool is_from_file = false; /**< The worker copies what is needed, and not the #m_downloader */
        std::vector<DownloadRequest> files;
        std::size_t next = 0;
        qint64 loaded = 0, total = 0; /**< Bytes, without the current file */
        bool is_ending = false;       /**< Waits until nobody uses its files any more */
        DownloadSpeed speed;
        qint64 last_received = -1; /**< Of the current file, when the speed was measured. -1 if that begins again. */
    };
    struct Check {
        QStringList left;
        std::shared_ptr<Progress> progress = std::make_shared<Progress>();
    };
    struct CatalogLoad {
        enum class File { Catalog, Signature, Key } file = File::Catalog;
        bool accepts_older = false;
        bool is_automatic = false; /**< Nobody waits for it */
        bool is_second = false;
        QByteArray json, signature, key;
    };
    /** A list that was checked by the worker */
    struct CheckedCatalog {
        std::shared_ptr<const MapCatalog> catalog = {};
        QByteArray json = {}, signature = {};
        QByteArray key = {}; /**< In hexadecimal, empty if it is from Navit */
        MapProblem problem = {};
    };

    /** The maps are being copied to another folder */
    struct Move {
        QString folder, name;
        std::shared_ptr<Progress> progress = std::make_shared<Progress>();
        bool is_ending = false;
    };

    const MapManagerOptions m_options;
    MapSettingsFile m_settings;
    mutable std::mutex m_store_mutex;  /**< Only for the pointer */
    std::shared_ptr<MapStore> m_store; /**< Use store(), the worker replaces it when the maps have moved */
    /** Only for the worker, by folder. The maps have moved, so the ones there are deleted. */
    std::map<QString, std::shared_ptr<MapStore>> m_last_stores;
    std::optional<QStringList> m_maps_in_use; /**< Only for the worker, see setMapsInUse() */

    bool m_is_loaded = false;
    bool m_is_open = false;      /**< Whether something can be changed. What waits for that is done by whenOpen(). */
    bool m_cleans_later = false; /**< As soon as the #m_job has ended */
    MapProblem m_problem;        /**< Why the folder can't be opened */
    MapProblem m_told_problem;   /**< The last problem() that somebody could have seen */
    std::map<QString, MapStore::Found> m_found;
    std::map<QString, MapStore::Broken> m_broken;
    std::map<QString, MapProblem> m_problems; /**< With the details, which aren't in installed.json */
    std::map<QString, MakerQuestion> m_questions;
    std::map<QString, QStringList> m_damaged;
    std::map<QString, QString> m_told_folders; /**< Of othersInstalled(), by region */
    bool m_shows_installed = false;
    MapSwapState m_swap = MapSwapState::Done;
    qint64 m_free_space = -1;
    std::map<QString, qint64> m_loaded; /**< MapRegion::loaded, from the same time as the #m_free_space or later */
    bool m_is_measuring = false, m_measures_again = false;

    std::optional<Job> m_job;
    int m_last_job = 0;
    std::optional<Check> m_check;
    std::unique_ptr<Downloader> m_downloader; /**< Only made when it is needed, it has a thread */
    QTimer m_tick;                            /**< While something happens that has a progress */
    QElapsedTimer m_since_tick;

    std::shared_ptr<const MapCatalog> m_catalog;
    QByteArray m_catalog_key; /**< Of another maker who was accepted, in hexadecimal */
    MapProblem m_catalog_problem;
    std::optional<CheckedCatalog> m_asked_catalog;
    std::optional<CatalogLoad> m_catalog_load;
    std::unique_ptr<SmallDownload> m_small_download;

    std::set<QString> m_goes_anyway; /**< The user has said that these don't have to wait */
    QTimer m_update_timer;
    QElapsedTimer m_since_answer; /**< Of the server, or since the start */
    QElapsedTimer m_since_try;
    QDateTime m_last_look;           /**< At the clock */
    bool m_is_clock_strange = false; /**< It has gone back since the start */

    std::optional<Move> m_move;
    MapProblem m_move_problem;

    /** A drive, with what is asked together with it */
    struct Drive : StorageDrive {
        bool can_write = false;
        bool has_maps = false; /**< There are some of Navit already */
        std::vector<PlacedMap> maps = {};
    };
    std::vector<Drive> m_drives;
    QByteArrayList m_known_manifests; /**< Of the maps that are installed, see PlacedMap::manifest */
    bool m_is_folder_empty = false;   /**< The folder of all maps is there, but Navit has nothing in it */
    qint64 m_inner_space = -1;        /**< Free bytes at MapManagerOptions::inner_folder */
    bool m_inner_has_maps = false;
    std::vector<MapFile> m_files;
    bool m_is_looking = false, m_reads_all = false, m_has_looked = false;
    std::atomic<bool> m_is_ending = false;

    /** What was found on the drives */
    struct Look {
        std::vector<Drive> drives = {};
        std::vector<MapFile> files = {};
        QByteArrayList known_manifests = {};
        qint64 inner_space = -1;
        bool inner_has_maps = false;
        bool is_folder_empty = false;
        bool has_read = false;
    };
    /** What the thread that looks for drives and files has together with this. A disk can hang for ever, so the thread
     * has nothing else, and nobody waits for it for long. */
    struct Looker {
        std::mutex mutex;
        MapManager *manager = nullptr; /**< `nullptr` when it is gone */
        std::atomic<bool> stop = false;
    };
    const std::shared_ptr<Looker> m_looker = std::make_shared<Looker>();
    /** One thread. Only a pointer, so that it can be left behind if it hangs. */
    std::unique_ptr<QThreadPool> m_look_thread = std::make_unique<QThreadPool>();
    /* They use everything above, and end before it. There is one thread each: a slow step must not delay that a pause
     * is written to the disk. */
    QThreadPool m_worker, m_saver;

    /** @brief Do something with the disk, and then something with its result here */
    template <class Work, class Done>
    void work(Work work, Done done);
    /** @brief Do something as soon as the folder can be changed. If it can't, that is the #problem and, if there is
     * one, the one of the region */
    void whenOpen(const QString &region, std::function<void()> function);
    /** @brief Use what was found on the disk
     * @return The regions with another active build than before, for announce() */
    QStringList useMaps(MapStore::Maps maps);
    /** Tells that there are other maps now, and that these ones are ready */
    void announce(const QStringList &ready);
    void tellProblem();
    /** @brief Without anything that waits, for all threads */
    std::shared_ptr<MapStore> store() const;
    static QString placeOn(const StorageDrive &drive);
    static Look look(
        const MapManagerOptions &options, const QString &used, const std::vector<Drive> &last, bool reads_all,
        const std::atomic<bool> &stop);
    void useLook(const Look &look, bool reads_all);
    void rememberMaps();
    /** @return The maps that were in the folder the last time */
    std::map<QString, MapSettings::KnownMap> rememberedMaps() const;
    /** Go on with a move that was interrupted by the end of the program */
    void resumeMove();
    void startMove(const QString &folder, const QString &name, bool goes_on, const QByteArrayList &accepted);
    /* for the worker */
    struct MoveOrder {
        QString folder, name;
        bool goes_on = false;
        bool leaves_maps = false; /**< They aren't there now */
        AcceptedMaps accepted;
    };
    MapProblem moveNow(const MoveOrder &order, const std::shared_ptr<Progress> &progress);
    bool isDriveThere(const QString &folder) const;
    MapProblem makeFolder(const QString &folder) const;
    void deleteMovedMaps();
    bool deleteMovedMaps(const QString &folder);
    /** @brief Look at all folders again, and delete old ones before that */
    void refresh();
    void save();
    void changeRegion(const QString &region, const std::function<void(InstalledRegion &)> &function);
    void tick();
    void updateTick();

    bool hasBetter(const QString &region, const CatalogRegion &offered, const QString &kind) const;
    QString kindFor(const QString &region, const CatalogRegion &offered) const;
    /** @return What is wrong with the active build of a region, `nullptr` if nothing is */
    const MapStore::Broken *brokenBuild(const QString &region) const;
    void want(const QString &region, const CatalogRegion &offered, const QString &kind, bool is_accepted);
    void wantInstead(const CatalogRegion &offered, const QString &chosen);
    void queue(const QString &region);
    void drop(const QString &region);

    void startNext();
    MapWatcher watcher() const;
    /** @return Whether an answer of the worker is still for the current job */
    bool isCurrent(int number) const { return m_job && m_job->number == number; }
    void stopJob();
    void endJob();
    void fail(const MapProblem &problem);
    void download(const DownloadRequest &request);
    void copyFile(const DownloadRequest &request);
    /** @return Bytes of the current file, and how that goes on */
    DownloadStatus fileStatus() const;
    void fileIsThere(qint64 size);
    void downloadChanged(const DownloadStatus &status);
    void prepare();
    void loadNextFile();
    void finish();
    void finished();
    void checkNext();

    void readLastCatalog();
    void catalogLoaded(DownloadFailure failure, const QByteArray &data);
    void loadCatalogFile(CatalogLoad::File file);
    void checkLoadedCatalog();
    void endCatalog(const MapProblem &problem);
    void useCatalog(const CheckedCatalog &checked);
    void startCatalog(bool accepts_older, bool is_automatic);

    void startUpdates();
    bool hasMapWithUpdates() const;
    /** Whether the network could cost something, and the user doesn't want that */
    bool mustWaitForWifi() const;
    void networkChanged();
    void lookForUpdates();
    bool isCheckDue();
    void serverHasAnswered();
    void saveSettings();
    /** On any thread. The key is the one from the server, it has 32 bytes or none. */
    CheckedCatalog checkCatalog(const QByteArray &json, const QByteArray &signature, const QByteArray &key) const;
};
