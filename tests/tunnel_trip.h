#pragma once

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <QObject>
#include <QString>

#include "core/geometry.h"
#include "core/navigation.h"
#include "core/router.h"
#include "core/tracking.h"
#include "core/tunnel_drive.h"
#include "core/way_ahead.h"
#include "renderer3d/vehicle_motion.h"

/**
 * @brief A vehicle that follows the route of a router, with a receiver that doesn't work in a tunnel
 *
 * The positions go the same way as in Navit::updateVehiclePosition(), but the time is invented.
 */
class TunnelTrip : public QObject {
   public:
    /** What the program knows in one second */
    struct Second {
        double time;       /**< In seconds */
        double driven;     /**< Where the vehicle really is on the way, in meters */
        double shown;      /**< Where the core thinks that it is */
        double seen;       /**< Where the arrow on the map is, it moves between the positions */
        bool estimated;    /**< There was no position */
        bool valid;        /**< The core has a position, or an estimated one */
        double speed;      /**< In km/h, the one that is told */
        int arrival;       /**< In seconds from the start */
        double toManeuver; /**< In meters, negative without one */
    };
    struct Prompt {
        QString text;
        double time, driven;
    };

    /** How fast the vehicle is, in km/h */
    std::function<double(double driven, double time)> speed = [](double, double) { return 80.; };
    /** What the receiver makes of the real position, nothing if it doesn't send anything */
    std::function<std::optional<VehicleFix>(const VehicleFix &real, double driven, double time)> receiver =
        [](const VehicleFix &real, double, double) { return real; };

    /** The time between two positions of the receiver in milliseconds, a multiple of 50 */
    qint64 period = 1000;

    std::vector<Second> seconds;
    std::vector<Prompt> prompts;
    int newRoutes = 0;          /**< Since the start */
    double largestStepBack = 0; /**< Of the arrow on the map between two pictures, in meters */
    double largestStep = 0;     /**< The same forwards, together with how fast it is then */

    TunnelTrip(Router &router, Tracking &tracking, Navigation &navigation)
        : m_router(router), m_tracking(tracking), m_navigation(navigation) {
        connect(&router, &Router::routeChanged, this, [this] { newRoutes++; });
        connect(&navigation, &Navigation::announceRequested, this, [this](const QString &text) {
            prompts.push_back({text, now(), m_driven});
        });
    }

    /** Drive on a line in projection_mg up to a place on it */
    void run(const PointList &way, double end, double start = 0) {
        m_way = way;
        m_driven = start;
        for (; m_driven < end && m_ms < 3600 * 1000; m_ms += step) {
            const double fast = speed(m_driven, now());
            if (m_ms % period == 0) {
                const auto [place, direction] = at(m_driven);
                const VehicleFix real{
                    .coord = to_geo(projection_mg, place),
                    .speed = fast,
                    .direction = direction,
                    .valid = true,
                    .timestampSecs = 1'700'000'000 + m_ms / 1000};
                if (const std::optional<VehicleFix> fix = receiver(real, m_driven, now())) use(*fix);
            }
            if (m_timer && m_ms >= *m_timer) estimate();
            look();
            if (m_ms % 1000 == 0) note();
            m_driven += fast / 3.6 * step / 1000;
        }
    }

    double now() const { return m_ms / 1000.; }
    double driven() const { return m_driven; }
    const Second &last() const { return seconds.back(); }
    /** The first second for which something is true, nothing if there is none */
    template <class Condition>
    const Second *find(Condition condition) const {
        const auto it = std::ranges::find_if(seconds, condition);
        return it == seconds.end() ? nullptr : &*it;
    }

    /** The whole line of the current route in projection_mg */
    PointList line() const {
        PointList ret;
        for (const RouteSegment &segment : m_router.result()->segments) {
            for (const Point2i &p : segment.coords) {
                if (ret.empty() || ret.back() != p) ret.push_back(p);
            }
        }
        return ret;
    }

   private:
    static constexpr int step = 50; /**< In milliseconds, there are 20 pictures per second */

    Router &m_router;
    Tracking &m_tracking;
    Navigation &m_navigation;
    TunnelDrive m_tunnel;
    VehicleMotion m_motion;
    NavitVehicleState m_state;
    PointList m_way;
    qint64 m_ms = 0;
    std::optional<qint64> m_timer;
    double m_driven = 0;
    std::optional<double> m_seen;

    TunnelDrive::Time time() const { return TunnelDrive::Time(m_ms + 5000); }
    OnlyWay findWay() const { return only_way(&m_router, m_tracking); }

    std::pair<Point2i, double> at(double driven) const {
        for (std::size_t i = 1; i < m_way.size(); i++) {
            const Point2i a = m_way[i - 1], b = m_way[i];
            const double length = map_distance(projection_mg, a, b);
            if (driven <= length || i + 1 == m_way.size()) {
                const double part = length > 0 ? std::min(driven / length, 1.) : 0;
                return {
                    {a.x + static_cast<int>(std::lround(part * (b.x - a.x))),
                     a.y + static_cast<int>(std::lround(part * (b.y - a.y)))},
                    static_cast<double>(bearing(a, b))};
            }
            driven -= length;
        }
        return {m_way.back(), 0};
    }
    /** The place on the way next to a position */
    double onWay(Point2i position) const {
        const std::optional<ClosestPoint> closest = closest_point(m_way, position);
        double ret = 0;
        for (int i = 1; i <= closest->segment; i++) ret += map_distance(projection_mg, m_way[i - 1], m_way[i]);
        return ret + map_distance(projection_mg, m_way[closest->segment], closest->point);
    }

    void use(const VehicleFix &fix) {
        const bool wasEstimating = m_tunnel.isEstimating();
        if (!m_tunnel.canUse(fix, time(), [this] { return findWay(); })) {
            if (!wasEstimating) estimate();
            return;
        }
        m_tracking.update(fix);
        show(false);
        if (m_state.valid && fix.speed >= TunnelDrive::minSpeed) {
            m_tunnel.setPosition(fix, time(), is_on_route(&m_router, m_tracking));
            m_timer = m_ms + TunnelDrive::lostAfter.count();
        }
        else {
            m_tunnel.reset();
            m_timer.reset();
        }
    }

    void estimate() {
        m_timer.reset();
        const bool wasEstimating = m_tunnel.isEstimating();
        const auto find = [this] { return findWay(); };
        if (wasEstimating && m_tunnel.route() != m_router.result()->number) m_tunnel.changeWay(time(), find);
        if (const auto estimate = m_tunnel.estimate(time(), find)) {
            m_timer = m_ms + TunnelDrive::interval.count();
            m_tracking.useEstimate(*estimate);
            show(true, estimate->ahead);
        }
        else if (wasEstimating) {
            m_tracking.update({.valid = false, .fixType = 0});
            show(false);
        }
    }

    void show(bool estimated, const PointList &ahead = {}) {
        const TrackingUpdate &position = m_tracking.current();
        const bool valid = position.validity == TrackingValidity::Valid;
        m_navigation.setSpeed(valid ? position.speed : 0, time());
        m_state.valid = position.validity != TrackingValidity::Invalid;
        m_state.time = std::chrono::steady_clock::time_point(time());
        if (!valid) {
            m_state.speed = 0;
            return;
        }
        m_router.setPositionFromTracking(position, false);
        m_state.position = {.lng = position.snappedCoord.lng, .lat = position.snappedCoord.lat};
        m_state.direction = position.direction;
        m_state.speed = position.speed;
        m_state.estimated = estimated;
        const RouteState route = m_router.state();
        WayAhead way = find_way_ahead(
            position.snappedMapCoord, position.direction, position.speed, &route, &position,
            m_tracking.currentStreetCoords());
        m_state.ahead = estimated && !way.progress ? ahead : std::move(way.line);
        m_state.progress = way.progress;
        m_state.lead = way.lead;
        m_motion.addFix(m_state);
    }

    void look() {
        if (!m_motion.isValid()) return;
        const QPointF place = m_motion.sample(std::chrono::steady_clock::time_point(time())).position;
        const double seen = onWay({qRound(place.x()), qRound(place.y())});
        if (m_seen) {
            largestStepBack = std::max(largestStepBack, *m_seen - seen);
            largestStep = std::max(largestStep, seen - *m_seen);
        }
        m_seen = seen;
    }

    void note() {
        const std::optional<Maneuver> next = m_navigation.nextManeuver();
        const RouteState route = m_router.state();
        seconds.push_back(
            {.time = now(),
             .driven = m_driven,
             .shown = m_state.valid ? onWay(m_tracking.current().snappedMapCoord) : -1,
             .seen = m_seen.value_or(-1),
             .estimated = m_state.estimated,
             .valid = m_state.valid,
             .speed = m_state.speed,
             .arrival = static_cast<int>(now()) + route.progress.remainingTime / 10,
             .toManeuver = next ? next->distance : -1.});
    }
};
