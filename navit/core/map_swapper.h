#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <QTimer>

#include "core/map_set.h"
#include "navit_core_export.h"

/** @brief Whether the program will use other maps soon, and what it waits for */
enum class MapSwapState {
    Done,        /**< Nothing is to be done */
    Settling,    /**< Something has changed just now, more may follow */
    Calculation, /**< A route is being calculated */
    Maneuver,    /**< The driver has to do something soon, and should have his route for that */
    Opening      /**< The new maps are opened */
};

/** @brief Where the maps of the program come from */
struct MapSources {
    std::vector<MapOptions> maps; /**< The ones of the configuration */
    /** The one for installed maps, can be empty. What is there is used without an entry in #maps, unless that says that
     * it is off. */
    QString folder;

    /** @brief Open everything that is there now, see MapCollection::open() */
    NAVIT_CORE_EXPORT MapCollection
    open(const MapCollection &current = {}, const std::atomic<bool> *canceled = nullptr) const;

    /** @brief A place where maps can be later, like a card. It can always be there as an empty folder. */
    struct Place {
        /** One with more of it comes later. The list is the one of InstalledMaps, it can also be empty. */
        enum class Content { Nothing, Folder, List, Maps };
        QString path;
        bool is_package = false;
        bool is_folder = false;             /**< It is MapSources::folder */
        Content content = Content::Nothing; /**< See look() */

        /**
         * @brief Look what is there now
         *
         * It only asks for the names of files, so that a disk can sleep. If there is a list the MapManager tells about
         * new maps, so nothing else is looked at then.
         *
         * @return Whether that is a reason to open the maps again: there is more than the last time
         */
        NAVIT_CORE_EXPORT bool look();
    };
    /** @return All places, nobody has looked at them yet */
    NAVIT_CORE_EXPORT std::vector<Place> places() const;
};

/**
 * @brief Gives other maps to the program while it is used
 *
 * That happens when somebody has installed or removed one, see request(), when the disk of a map is gone, and when it
 * is there again. The sources are looked at again then, and only what isn't open yet is opened.
 *
 * All requests that come together are one change. While the vehicle drives on a route it waits until there is enough
 * time before the next maneuver, but not forever. What is gone is left out at once, it can't be used anyway.
 *
 * Every 10 seconds it looks whether the files of all open maps are still there, and whether there is something new
 * where a map is missing. This only asks the system for the names, which it usually has in the memory, so a disk can
 * sleep. A file is only read if somebody has failed to do so, see ReadFailures.
 *
 * It belongs to the thread that creates it, which needs an event loop. One thread of its own does everything that waits
 * for a disk. If the disk is broken in a way that a system call never returns, only this thread hangs, but the program
 * can't end then either.
 */
class NAVIT_CORE_EXPORT MapSwapper : public QObject {
    Q_OBJECT

   public:
    /** @brief What it needs from the program */
    struct Program {
        std::function<MapCollection()> maps; /**< The ones that are used now. Is called by any thread. */
        /** Use other ones, and call the function as soon as #maps has them. Any thread can do that, but not after this
         * object is destroyed. */
        std::function<void(const MapCollection &, std::function<void()> done)> use;
        /** Why this isn't a good moment, `Done` if it is one */
        std::function<MapSwapState()> obstacle;
    };
    /** Only tests need other ones */
    struct Times {
        using Time = std::chrono::milliseconds;
        Time settle = std::chrono::seconds(1);     /**< Until a request is handled, another one can follow */
        Time interval = std::chrono::seconds(1);   /**< Between two looks at Program::obstacle() */
        Time longest = std::chrono::minutes(3);    /**< It isn't waited longer for a good moment */
        Time look = std::chrono::seconds(10);      /**< Between two looks at the files */
        Time try_again = std::chrono::minutes(10); /**< For what fails again and again */
    };

    MapSwapper(MapSources sources, Program program, Times times, QObject *parent = nullptr);
    MapSwapper(MapSources sources, Program program, QObject *parent = nullptr)
        : MapSwapper(std::move(sources), std::move(program), Times(), parent) {}
    /** Waits for the thread that opens the maps, it stops before the next one */
    ~MapSwapper() override;

    /** @brief There are other maps in the sources */
    void request();
    /** @brief The program has other maps. Only needed if it has got them from somebody else. */
    void mapsChanged();
    /** @brief The installed maps are in another folder from now on, see MapSources::folder */
    void setFolder(const QString &folder);
    MapSwapState state() const { return m_state; }
    /** @return The packages whose files are open now, also the ones of the last maps that somebody still has */
    const QStringList &packagesInUse() const { return m_told_packages; }

   signals:
    void stateChanged();
    void packagesChanged(const QStringList &folders);
    /** The disk of some maps is gone, or it is there again */
    void storageChanged();
    /** The driver should know this. Once for each time that something is gone. */
    void noticed(const QString &text);

   private:
    struct Package {
        QString folder;
        std::function<bool()> isOpen;
        bool operator==(const Package &other) const { return folder == other.folder; }
    };
    /** A map whose files were open. Only for the #m_worker, like all functions of it. */
    struct Watched {
        MapOptions options;
        QString name = {};      /**< For the user */
        QString region = {};    /**< Of a package */
        QStringList files = {}; /**< The ones that were there when it was opened */
        Map::Enabled enabled = {};
        bool is_gone = false;
        bool is_back = false;               /**< It is requested to open it again */
        bool is_told = false;               /**< The driver knows that it is gone */
        QDeadlineTimer next_try = {};       /**< Only if the files are there, but can't be read or used */
        std::chrono::milliseconds delay{0}; /**< Until the next #next_try */
        QDeadlineTimer next_reopen = {};    /**< Before that a failure is only a bad place of the file */
        QDeadlineTimer next_notice = {};
    };
    struct Opened {
        MapCollection maps;
        QStringList gone;     /**< Names that the driver doesn't know yet */
        bool is_gone = false; /**< Something is gone that lookAtFiles() hasn't noticed */
    };
    struct Look {
        bool is_gone = false, is_back = false, reopens = false;
    };

    MapSources m_sources; /**< Only for the #m_worker */
    const Program m_program;
    const Times m_times;

    MapSwapState m_state = MapSwapState::Done;
    bool m_is_requested = false, m_is_urgent = false;
    bool m_is_opening = false, m_is_looking = false;
    QElapsedTimer m_since_first, m_since_last; /**< Requests */
    QTimer m_timer;                            /**< As long as something is requested */
    QTimer m_look_timer;
    std::vector<Package> m_last; /**< Of the maps before, as long as somebody has them */
    std::vector<Package> m_now;
    QTimer m_close_timer; /**< As long as there is something in #m_last */
    std::chrono::milliseconds m_close_delay{0};
    QStringList m_told_packages;

    std::vector<Watched> m_watched;
    std::vector<MapSources::Place> m_places;
    std::vector<MapId> m_watched_maps;

    const std::shared_ptr<std::atomic<bool>> m_canceled = std::make_shared<std::atomic<bool>>(false);
    /** Uses everything above and ends before it */
    QThreadPool m_worker;

    void setState(MapSwapState state);
    void ask(bool is_urgent);
    void proceed();
    void startOpening();
    void opened(const Opened &opened);
    void finished();
    void look();
    void tellPackages();

    /* for the worker */
    Opened openMaps();
    Look lookAtFiles();
    static Watched watch(const Map &map);
    bool isRemoved(const Watched &map) const;
    void delay(Watched &map) const;
};
