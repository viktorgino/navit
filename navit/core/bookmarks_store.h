#pragma once

#include <mutex>
#include <optional>

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>

#include "core/geo_coord.h"
#include "core/route_options.h"
#include "navit_core_export.h"

/** @brief A place with a name that was given by the user */
struct SavedPlace {
    QString label;
    GeoCoord geo;

    /** Places that are less than about a meter apart are the same */
    bool isAt(const GeoCoord &other) const;
};

/** @brief Where the user is navigating to */
struct SavedDestination {
    QList<GeoCoord> waypoints; /**< The last one is the destination */
    QString label;
};

/**
 * @brief The places of the user: favourites, home and work, recent destinations and the current destination. Also what
 * the user wants of a route.
 *
 * Every change is written to a file right away, in a way that a power failure can't damage it. All functions can be
 * called by any thread.
 */
class NAVIT_CORE_EXPORT BookmarksStore : public QObject {
    Q_OBJECT

   public:
    /** @param file It is created when there is something to save */
    explicit BookmarksStore(const QString &file, QObject *parent = nullptr);

    /**
     * @brief Get the file to use, in the folder of the system for the data of applications
     *
     * It is in the folder NAVIT_USER_DATADIR if that isn't the default one.
     */
    static QString defaultFile();
    /** Whether there was a file with places. If not, the ones of an older version can be imported. */
    bool isNew() const { return m_new; }

    QList<SavedPlace> favourites() const;
    /** @return false if there already is a favourite with this name at the same place */
    bool addFavourite(const SavedPlace &place);
    bool renameFavourite(int index, const QString &label);
    bool removeFavourite(int index);
    bool moveFavourite(int from, int to);

    std::optional<SavedPlace> home() const;
    void setHome(const std::optional<SavedPlace> &place);
    std::optional<SavedPlace> work() const;
    void setWork(const std::optional<SavedPlace> &place);

    /** The last one is the first */
    QList<SavedPlace> recents() const;
    /** Moves the place to the front if it is already known. Its name can be empty then. */
    void addRecent(const SavedPlace &place);
    bool removeRecent(int index);
    void clearRecents();
    void setRecentsLimit(int limit);

    /** For resuming the navigation after a restart */
    std::optional<SavedDestination> destination() const;
    void setDestination(const std::optional<SavedDestination> &destination);

    /** What the map has shown last */
    std::optional<GeoCoord> center() const;
    void setCenter(const GeoCoord &center);

    /** Nothing if the user hasn't changed them, the ones of the configuration are used then */
    std::optional<RouteOptions> routeOptions() const;
    void setRouteOptions(const RouteOptions &options);

    /** Add places of an older version, only writes the file once. The signals are emitted if there are any. */
    void import(
        const QList<SavedPlace> &favourites, const QList<SavedPlace> &recents,
        const std::optional<SavedDestination> &destination);

   signals:
    /** The favourites, home or work */
    void bookmarksChanged();
    void recentsChanged();

   private:
    const QString m_file;
    mutable std::mutex m_mutex;
    QJsonObject m_unknown; /**< Things that a newer version has saved, they are kept */
    bool m_new = false;
    bool m_read_only = false;
    int m_recents_limit = 250;

    QList<SavedPlace> m_favourites;
    QList<SavedPlace> m_recents;
    std::optional<SavedPlace> m_home;
    std::optional<SavedPlace> m_work;
    std::optional<SavedDestination> m_destination;
    std::optional<GeoCoord> m_center;
    std::optional<RouteOptions> m_route_options;

    void load();
    void save() const;
    void limitRecents();
};
