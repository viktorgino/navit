#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <deque>
#include <numbers>
#include <optional>
#include <random>
#include <span>
#include <vector>

#include <QObject>
#include <QPointF>
#include <QString>

#include "core/coordinates.h"
#include "core/geometry.h"
#include "core/map_set.h"
#include "core/route.h"
#include "core/router.h"
#include "core/street_flags.h"
#include "core/tracking.h"
#include "core/vehicle_profile.h"

/**
 * @file
 * @brief Drives with the right street for each position, to find out how good Tracking is
 *
 * A DrivenWay is where the vehicle really is, Receiver makes the wrong positions of it that a receiver has, and
 * RoadDrive gives them to the tracking and to the router and compares the streets. All random numbers are fixed.
 */

/** @brief The way that a vehicle really takes, street by street */
class DrivenWay {
   public:
    struct Street {
        ItemRef item;      /**< `MapId::None` if it isn't on a street */
        int direction = 1; /**< 1 like the item, -1 against it */
        PointList line;    /**< In projection_mg and in the direction of the vehicle */
        double speed = 50; /**< In km/h, how fast people drive there */
        double begin = 0;  /**< From the start of the way in meters */
    };
    struct Position {
        QPointF place; /**< In units of the map, but not rounded */
        double heading = 0;
        std::size_t street = 0;
    };

    /** @brief How fast a car usually is on a type of streets, in km/h */
    static double usualSpeed(ItemType type) {
        switch (type) {
            case type_highway_land:
            case type_street_n_lanes:
                return 110;
            case type_highway_city:
                return 80;
            case type_street_4_land:
            case type_street_3_land:
                return 80;
            case type_street_2_land:
            case type_street_1_land:
            case type_ramp:
                return 60;
            case type_street_4_city:
            case type_street_3_city:
            case type_street_2_city:
                return 48;
            case type_street_service:
            case type_street_parking_lane:
            case type_living_street:
                return 15;
            case type_ferry:
                return 25;
            default:
                return 32;
        }
    }

    void add(Street street) {
        if (street.line.size() < 2) return;
        street.begin = length();
        for (const Point2i &p : street.line) {
            const QPointF place(p.x, p.y);
            if (!m_points.empty()) {
                const double step = map_distance(projection_mg, toPoint(m_points.back().place), p);
                if (step <= 0) continue;
                m_points.push_back({place, m_points.back().driven + step});
            }
            else
                m_points.push_back({place, 0});
        }
        m_streets.push_back(std::move(street));
    }
    /** @param until In meters, without the streets that begin later */
    static DrivenWay along(const RouteResult &route, double until = INFINITY) {
        DrivenWay ret;
        for (const RouteSegment &segment : route.segments) {
            if (ret.length() >= until) break;
            ret.add(
                {.item = segment.item,
                 .direction = segment.direction,
                 .line = segment.coords,
                 .speed = usualSpeed(segment.item.type)});
        }
        return ret;
    }

    const std::vector<Street> &streets() const { return m_streets; }
    double length() const { return m_points.empty() ? 0 : m_points.back().driven; }

    Position at(double driven) const {
        Position ret{.place = placeAt(driven), .street = streetAt(driven)};
        /* a car doesn't turn at once */
        const QPointF step = placeAt(driven + 3) - placeAt(driven - 3);
        ret.heading = std::atan2(step.x(), step.y()) * 180 / std::numbers::pi;
        if (ret.heading < 0) ret.heading += 360;
        return ret;
    }
    /** @brief Whether a street is a part of the way close to a place on it */
    bool isRight(const std::optional<ItemRef> &item, int direction, double driven, double tolerance) const {
        const std::size_t last = streetAt(driven + tolerance);
        for (std::size_t i = streetAt(driven - tolerance); i <= last; i++) {
            const Street &street = m_streets[i];
            if (street.item.map == MapId::None ? !item : item == street.item && direction * street.direction >= 0)
                return true;
        }
        return false;
    }

    /** @brief How fast the vehicle is at a place in m/s, it brakes before a bend */
    std::vector<double> speeds(double step) const {
        std::vector<double> ret;
        for (double driven = 0; driven < length(); driven += step) {
            const double limit = m_streets[streetAt(driven)].speed / 3.6;
            const double bend = std::abs(std::remainder(at(driven + 8).heading - at(driven - 8).heading, 360));
            const double radius = 16 / std::max(bend * std::numbers::pi / 180, 1e-3);
            ret.push_back(std::clamp(std::sqrt(2.5 * radius), 3., limit));
        }
        for (std::size_t i = ret.size(); i-- > 1;)
            ret[i - 1] = std::min(ret[i - 1], std::sqrt(ret[i] * ret[i] + 4 * step));
        return ret;
    }

    static Point2i toPoint(QPointF p) {
        return {static_cast<int>(std::lround(p.x())), static_cast<int>(std::lround(p.y()))};
    }

   private:
    struct Point {
        QPointF place;
        double driven;
    };
    std::vector<Street> m_streets;
    std::vector<Point> m_points;

    std::size_t streetAt(double driven) const {
        const auto it = std::ranges::upper_bound(m_streets, driven, {}, &Street::begin);
        return it == m_streets.begin() ? 0 : it - m_streets.begin() - 1;
    }
    QPointF placeAt(double driven) const {
        driven = std::clamp(driven, 0., length());
        const auto end = std::max(std::ranges::lower_bound(m_points, driven, {}, &Point::driven), m_points.begin() + 1);
        const Point &a = *(end - 1), &b = *end;
        return a.place + (b.place - a.place) * ((driven - a.driven) / (b.driven - a.driven));
    }
};

/**
 * @brief What a receiver makes of the real positions
 *
 * The errors of the satellites and of the reflections change slowly, so that ten positions in a second are wrong in the
 * same way. The error is a random walk that is pulled back to the middle.
 */
struct Receiver {
    enum class Accuracy {
        Right,
        Missing,
        TooSmall, /**< It believes that it is much better than it is */
        TooLarge,
    };

    const char *name = "";
    int rate = 1;       /**< Positions per second, a divisor of 20 */
    double error = 3;   /**< Standard deviation to the north and to the east in meters */
    double drift = 40;  /**< How long the error stays similar in seconds */
    double noise = 0.3; /**< What is different for each position in meters */
    double shift = 0;   /**< In meters, always into the same direction */
    double lane = 2;    /**< In meters to the right of the line of the street, to the left if it is negative */
    double jumps = 0;   /**< Share of the positions that are 40 to 100 m away from the others */
    /** How often reflections shift all positions for 2 to 7 s, per second, and the least and the most in meters */
    double reflections = 0, minReflection = 15, maxReflection = 40;
    double delay = 0.3;     /**< The direction is so old in seconds */
    double noDirection = 5; /**< In km/h. If the vehicle is slower the last direction is repeated. */
    double gaps = 0;        /**< Share of the time without a position, there is none for 3 to 8 s then */
    Accuracy accuracy = Accuracy::Right;
    bool knowsDirection = true; /**< Otherwise it never tells one */

    /** @brief The ones that each way is driven with */
    static std::span<const Receiver> all() {
        static const std::vector<Receiver> receivers{
            {.name = "good", .error = 2.5},
            {.name = "shifted", .error = 2, .shift = 6},
            {.name = "high houses", .error = 7, .drift = 25, .noise = 1},
            {.name = "jumps", .error = 2.5, .jumps = 0.02},
            {.name = "late direction", .error = 3, .delay = 2, .noDirection = 10},
            {.name = "5 per second", .rate = 5, .error = 3},
            {.name = "10 per second", .rate = 10, .error = 3},
            {.name = "10 per second, high houses", .rate = 10, .error = 6, .drift = 25, .noise = 0.5},
            {.name = "no accuracy", .error = 4, .accuracy = Accuracy::Missing},
            {.name = "accuracy too small", .error = 4, .accuracy = Accuracy::TooSmall},
            {.name = "accuracy too large", .error = 3, .accuracy = Accuracy::TooLarge},
            {.name = "gaps", .error = 3, .gaps = 0.1},
            {.name = "rare reflections", .error = 2.5, .reflections = 0.005},
            {.name = "reflections", .error = 2.5, .reflections = 0.02},
            {.name = "10 per second, reflections", .rate = 10, .error = 2.5, .reflections = 0.02},
            {.name = "noise", .error = 2, .noise = 3},
            {.name = "strong noise", .error = 2, .noise = 5},
            {.name = "no direction", .error = 3, .knowsDirection = false},
        };
        return receivers;
    }
};

/** @brief A vehicle on its way, and what Navit thinks about it */
class RoadDrive : public QObject {
   public:
    struct Position {
        double driven = 0; /**< In meters */
        double time = 0;   /**< In seconds */
        VehicleFix fix;
        TrackingUpdate update;
        bool isRight = false; /**< The street is the one of the way, see #tolerance */
        bool onRoute = false;
        int routes = 0; /**< How many new ones there were up to now */
    };

    /** Who is wrong by some meters on the right street isn't wrong. That is needed at each junction. */
    double tolerance = 15;
    /** A traffic light: how far from the start in meters, and how long in seconds */
    struct Stop {
        double driven, seconds;
    };
    std::vector<Stop> stops;
    double end = INFINITY; /**< In meters */
    /** Stop so many seconds after the first new route */
    std::optional<double> afterNewRoute;

    std::vector<Position> positions;
    /** @brief The time that Tracking::update() has needed in microseconds, only if it is wanted */
    std::vector<double> *times = nullptr;

    RoadDrive(Tracking &tracking, Router *router) : m_tracking(tracking), m_router(router) {
        if (router) connect(router, &Router::routeChanged, this, [this] { m_routes++; });
    }

    /** @param unit The random numbers */
    void run(const DrivenWay &way, const Receiver &receiver, unsigned seed) {
        std::mt19937 random(seed);
        /* the distributions of the standard library aren't the same everywhere */
        const auto uniform = [&] { return (random() + 0.5) / 4294967296.; };
        const auto normal = [&] {
            return std::sqrt(-2 * std::log(uniform())) * std::cos(2 * std::numbers::pi * uniform());
        };
        constexpr double step = 1, tick = 0.05;
        const std::vector<double> limits = way.speeds(step);
        const double angle = 2 * std::numbers::pi * uniform();
        QPointF error(receiver.error * normal(), receiver.error * normal());
        const QPointF shift(receiver.shift * std::cos(angle), receiver.shift * std::sin(angle));
        const double keep = std::exp(-tick / receiver.drift), change = receiver.error * std::sqrt(1 - keep * keep);

        const int every = static_cast<int>(std::lround(1 / tick / receiver.rate));
        std::deque<double> headings;
        double driven = 0, speed = limits.front(), direction = way.at(0).heading, gap = 0, reflected = 0;
        QPointF reflection;
        std::vector<Stop> left = stops;
        std::optional<double> newRoute;
        const double last = std::min(end, way.length() - 1);
        for (int i = 0; driven < last; i++) {
            const double time = i * tick;
            error = error * keep + QPointF(change * normal(), change * normal());
            const DrivenWay::Position real = way.at(driven);
            headings.push_back(real.heading);
            if (headings.size() > receiver.delay / tick + 1) headings.pop_front();
            if (speed * 3.6 >= receiver.noDirection) direction = headings.front();
            gap -= tick;
            reflected -= tick;
            if (receiver.reflections > 0 && reflected <= 0 && uniform() < receiver.reflections * tick) {
                reflected = 2 + 5 * uniform();
                const double from = 2 * std::numbers::pi * uniform();
                reflection = std::lerp(receiver.minReflection, receiver.maxReflection, uniform()) *
                             QPointF(std::cos(from), std::sin(from));
            }
            if (i % every == 0) {
                const double jump = uniform(), side = 2 * std::numbers::pi * uniform(), length = 40 + 60 * uniform();
                if (gap < -10 && uniform() < receiver.gaps / 5 / receiver.rate) gap = 3 + 5 * uniform();
                QPointF wrong = error + shift + QPointF(receiver.noise * normal(), receiver.noise * normal());
                if (jump < receiver.jumps) wrong += QPointF(length * std::cos(side), length * std::sin(side));
                if (reflected > 0) wrong += reflection;
                const double right = (real.heading + 90) * std::numbers::pi / 180;
                wrong += receiver.lane * QPointF(std::sin(right), std::cos(right));
                const VehicleFix fix{
                    .coord = geo_from_mercator(real.place + wrong * mercator_scale(real.place.y())),
                    .speed = std::max(speed * 3.6 + 0.5 * normal(), 0.),
                    .direction = receiver.knowsDirection ? std::fmod(direction + 2 * normal() + 360, 360) : 0,
                    .valid = true,
                    .timestampSecs = 1'700'000'000 + static_cast<qint64>(time),
                    .accuracy = accuracyOf(receiver),
                    .hasDirection = receiver.knowsDirection};
                if (gap <= 0) use(fix, way, driven, time);
                /* the trip is over */
                if (m_router && m_router->destinationReached() == 2) return;
                if (m_routes && !newRoute) newRoute = time;
                if (newRoute && afterNewRoute && time - *newRoute >= *afterNewRoute) return;
            }
            double limit = limits[std::min(static_cast<std::size_t>(driven / step), limits.size() - 1)];
            for (Stop &stop : left) {
                const double distance = stop.driven - driven;
                if (distance < -2 || stop.seconds <= 0) continue;
                if (distance < 1) stop.seconds -= tick;
                limit = std::min(limit, distance < 1 ? 0 : std::sqrt(4 * distance));
            }
            speed = std::clamp(limit, std::max(speed - 4 * tick, 0.), speed + 1.5 * tick);
            driven += speed * tick;
        }
    }

    int routes() const { return m_routes; }

   private:
    Tracking &m_tracking;
    Router *m_router;
    int m_routes = 0;

    static double accuracyOf(const Receiver &receiver) {
        switch (receiver.accuracy) {
            case Receiver::Accuracy::Missing:
                return 0;
            case Receiver::Accuracy::TooSmall:
                return 1;
            case Receiver::Accuracy::TooLarge:
                return 40;
            default:
                /* it doesn't know about reflections */
                return 1.5 * std::hypot(receiver.error, receiver.shift, receiver.noise);
        }
    }

    void use(const VehicleFix &fix, const DrivenWay &way, double driven, double time) {
        const auto begin = std::chrono::steady_clock::now();
        m_tracking.update(fix);
        if (times)
            times->push_back(
                std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - begin).count());
        const TrackingUpdate &update = m_tracking.current();
        if (m_router && update.validity == TrackingValidity::Valid) m_router->setPositionFromTracking(update, false);
        positions.push_back(
            {.driven = driven,
             .time = time,
             .fix = fix,
             .update = update,
             .isRight = way.isRight(update.matchedItem, update.streetDirection, driven, tolerance),
             .onRoute = m_router && m_router->state().progress.onRoute,
             .routes = m_routes});
    }
};
