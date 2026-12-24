#pragma once

#include <map>
#include <memory>
#include <utility>
#include <vector>

#include <QDateTime>
#include <QObject>
#include <QTimer>

#include "NavitTrafficPlugin.h"
#include "core/map_set.h"
#include "navit_core_export.h"

class Router;

/**
 * @brief Knows the current traffic events, and lets the router avoid them
 *
 * Only exists if Navit is built with the CMake option NAVIT_ENABLE_TRAFFIC. The router doesn't depend on it, it only
 * gets a list of RouteTrafficPenalty.
 *
 * Belongs to the same thread as the router. The providers are used by the thread that adds them.
 */
class NAVIT_CORE_EXPORT TrafficService : public QObject {
    Q_OBJECT

   public:
    /** @param router Has to exist as long as this object */
    explicit TrafficService(Router &router, QObject *parent = nullptr);
    ~TrafficService() override;

    /** Start a provider and use its events. @return `false` if it can't be started */
    bool addProvider(std::unique_ptr<NavitTrafficProvider> provider);
    /** Has to be called by the thread that added them. The events that are known already are kept. */
    void stopProviders();

    /** Set the maps with the streets that the events are matched to */
    void setMaps(MapCollection maps);
    /** Match all events again, needed after the vehicle profile of the router has changed */
    void refresh();

    /** @param source Identifies the provider, the ids of the events are only unique for each of them */
    void update(const TrafficUpdate &update, int source = 0);
    /** Remove the events that are over at a time, also called automatically */
    void removeExpired(const QDateTime &now = QDateTime::currentDateTimeUtc());

    std::vector<TrafficEvent> events() const;

   signals:
    /** Events were added, changed or removed */
    void eventsChanged();

   private:
    /** A street that is affected by an event */
    struct Match {
        ItemRef street;
        int direction = 1;  /**< +1 = along the street, -1 = in the opposite direction */
        double share = 1.0; /**< Part of the delay that belongs to this street */
        int usualSpeed = 0; /**< In km/h, 0 if it isn't known */
    };
    struct Entry {
        TrafficEvent event;
        std::vector<Match> matches;
        bool outdated = false; /**< The matches are for other maps, or for another vehicle */
        bool isNear = false;   /**< The current route, or another one to the same place. They are matched first. */
    };
    using Key = std::pair<int, QString>;

    Router &m_router;
    MapCollection m_maps;
    std::vector<std::unique_ptr<NavitTrafficProvider>> m_providers;
    int m_last_source = 0;
    std::map<Key, Entry> m_events;
    QTimer m_expiry_timer{this};
    QTimer m_match_timer{this};       /**< Runs as long as some events are outdated */
    bool m_waits_for_matches = false; /**< Some of the ones that are near are outdated */

    std::vector<Match> match(const TrafficLocation &location) const;
    std::vector<Match> match(const TrafficLocation &location, const std::vector<Map> &maps) const;
    std::vector<Match> matchLine(const PointList &line, const std::vector<Map> &maps) const;
    std::vector<Match> matchPoint(Point2i point, const std::vector<Map> &maps) const;
    bool matchOutdated(bool onlyNear);
    void continueMatching();
    void applyToRouter();
    void startExpiryTimer();
};
