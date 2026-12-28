#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>

#include <QThreadPool>

#include "core/driver_alerts.h"
#include "core/map_set.h"
#include "core/only_way.h"
#include "core/opening_hours.h"
#include "core/route.h"
#include "core/vehicle_profile.h"
#include "navit_core_export.h"

class Router;
struct TrackingUpdate;

/**
 * @brief Looks ahead for DriverAlerts while the vehicle drives
 *
 * A thread of its own looks for the way and for what is on it, some kilometers in advance. This is done again if there
 * is another route, if there are other maps or settings, if the vehicle takes another way and before the known part of
 * it ends. The result is used from the next position on, so nobody ever waits for a map. Until then an alert that has
 * begun goes on, but no other one begins: it could be on a way that nobody takes any more.
 *
 * All functions are for the same thread.
 */
class NAVIT_CORE_EXPORT AlertWatcher {
   public:
    /** In meters, how much of the way is known in advance */
    static constexpr double reach = 3000;
    /** In meters, if less is left the next part is looked for. That is enough for the longest DriverAlerts::lead. */
    static constexpr double rest = 1200;

    AlertWatcher();
    ~AlertWatcher();
    AlertWatcher(const AlertWatcher &) = delete;
    AlertWatcher &operator=(const AlertWatcher &) = delete;

    void setMaps(const MapCollection &maps);
    void setSettings(const AlertSettings &settings);

    /**
     * @brief The vehicle has moved
     *
     * @param route The one of the vehicle, `nullptr` if it isn't on a route. It has to be the current one of the
     * router.
     * @param progress On the route
     * @param street The points of the street of the vehicle in the projection of the position, see
     * Tracking::currentStreetCoords()
     * @param profile Has to exist as long as this
     */
    std::optional<DriverAlert> update(
        const TrackingUpdate &position, const std::shared_ptr<const RouteResult> &route, const RouteProgress &progress,
        std::span<const Point2i> street, const VehicleProfile *profile, DriverAlerts::Time now);

    /** @brief See DriverAlerts::setSaid() */
    void setSaid(uint64_t number) { m_alerts.setSaid(number); }
    bool isSaid(uint64_t number) const { return m_alerts.isSaid(number); }

    /** @brief Stop looking for anything. Waits for the thread, which ends soon. */
    void stop();
    /** @brief Wait until everything is found that was looked for, only for tests */
    void waitForDone() { m_pool.waitForDone(); }
    const AlertWay &way() const { return m_alerts.way(); }

   private:
    /** What the thread needs to know, it doesn't share anything with the others */
    struct Question {
        std::shared_ptr<const RouteResult> route;
        RouteProgress progress;
        std::optional<OnlyWay::Street> street;
        MapCollection maps;
        const VehicleProfile *profile = nullptr;
        AlertSettings settings;
        GeoCoord place;
        qint64 time = 0; /**< In seconds since 1970 */
    };
    struct Answer {
        AlertWay way;
        PlaceClock clock;
    };

    DriverAlerts m_alerts;
    MapCollection m_maps;
    PlaceClock m_clock;
    const VehicleProfile *m_profile = nullptr;
    bool m_isOutdated = true;     /**< The last way was made for other maps, settings or vehicles */
    bool m_isBusy = false;        /**< There will be an #m_answer */
    uint64_t m_route = 0;         /**< See AlertWay::route, of the last question */
    DriverAlerts::Time m_asked{}; /**< When that was */
    std::shared_ptr<std::atomic<bool>> m_canceled;

    std::mutex m_mutex;
    std::optional<Answer> m_answer; /**< Protected by #m_mutex. The one of a canceled question isn't stored. */
    QThreadPool m_pool;             /**< Uses the ones above, so it is destroyed first */

    void cancel();
    void ask(Question question);
    static Answer find(const Question &question, const std::atomic<bool> &canceled);
};
