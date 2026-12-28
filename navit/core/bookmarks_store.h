#pragma once

#include <mutex>
#include <optional>

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>

#include "core/driver_alerts.h"
#include "core/geo_coord.h"
#include "core/route_options.h"
#include "navit_core_export.h"

/** @brief A place with a name that was given by the user */
struct SavedPlace {
    QString label;
    GeoCoord geo;
    /** The name of the list that it came with, only for favourites. Empty for the ones that the user has added. */
    QString folder = {};

    /** Places that are less than about a meter apart are the same */
    bool isAt(const GeoCoord &other) const;
};

/** @brief The way to a waypoint that the user follows as it is, see GivenWay */
struct SavedWay {
    int waypoint = 0; /**< Index into SavedDestination::waypoints */
    QList<GeoCoord> line;
    double done = 0; /**< In meters, about where the vehicle was */
};

/** @brief Where the user is navigating to */
struct SavedDestination {
    QList<SavedPlace> waypoints; /**< The last one is the destination */
    QList<SavedWay> ways = {};
};

/**
 * @brief The places of the user: favourites, home and work, recent destinations and the current destination. Also what
 * the user wants of a route, and which alerts he wants to have.
 *
 * Every change is written to a file right away, in a way that a power failure can't damage it. Who makes a change waits
 * for the disk, and for the changes that others make at the same time. Reading never waits for that. All functions can
 * be called by any thread.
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

    /** First the ones without a SavedPlace::folder, then one folder after the other */
    QList<SavedPlace> favourites() const;
    /** @return false if there already is a favourite with this name at the same place */
    bool addFavourite(const SavedPlace &place);
    /**
     * @brief Add many of them at once, for example the ones of a file. Only writes the file once.
     * @param folder Replaces the one of the places
     * @return How many there are more now. The others were there already, in any folder.
     */
    int addFavourites(const QList<SavedPlace> &places, const QString &folder);
    /** @return How many places were in it */
    int removeFolder(const QString &folder);
    bool renameFavourite(int index, const QString &label);
    bool removeFavourite(int index);
    bool moveFavourite(int from, int to);

    std::optional<SavedPlace> home() const;
    /** @return `false` if it couldn't be saved, it is still the old one then */
    bool setHome(const std::optional<SavedPlace> &place);
    std::optional<SavedPlace> work() const;
    /** The same as setHome() */
    bool setWork(const std::optional<SavedPlace> &place);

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

    /** The same for what the driver is told about on his way */
    std::optional<AlertSettings> alertSettings() const;
    void setAlertSettings(const AlertSettings &settings);

    /** Whether the driver has muted the voice */
    bool isVoiceMuted() const;
    void setVoiceMuted(bool muted);

    /** Whether the map shows buildings with their height. Nothing if the user hasn't chosen it, it depends on the
     * device then. */
    std::optional<bool> showBuildings() const;
    void setShowBuildings(bool show);

    /** How much the map shows, see Performance::toString(). Empty if the user hasn't chosen anything. */
    QString mapDetails() const;
    void setMapDetails(const QString &details);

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
    /** Held during a change and until it is in the file. Only who has it writes to the members below, so he can read
     * them without the #m_mutex. */
    std::mutex m_change;
    mutable std::mutex m_mutex; /**< For the members below, never held while the disk is used */
    QJsonObject m_unknown;      /**< Things that a newer version has saved, they are kept */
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
    std::optional<AlertSettings> m_alert_settings;
    bool m_voice_muted = false;
    std::optional<bool> m_show_buildings;
    QString m_map_details;

    qsizetype endOfFolder(const QString &folder) const;
    void load();
    QJsonObject toJson() const;
    /** @return Whether everything is on the disk */
    bool write(const QJsonObject &root) const;
    void save() const;
    /** Nobody sees the new place before it is saved */
    bool replace(std::optional<SavedPlace> &place, const QString &key, const std::optional<SavedPlace> &value);
    void limitRecents();
};
