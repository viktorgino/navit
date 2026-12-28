#pragma once

#include <atomic>
#include <memory>
#include <optional>
#include <vector>

#include "core/coordinates.h"
#include "core/geo_coord.h"
#include "navit_core_export.h"

/**
 * @brief A way that somebody else has made, and that the vehicle follows as it is
 *
 * It is the way to a RouteWaypoint, so a trip with it is like any other one: it can have more stops, and it can be
 * paused. See calculate_with_given_ways() for how it becomes a route.
 *
 * Only done() changes. Everybody who has the trip shares it, so it can be used by any thread.
 */
class NAVIT_CORE_EXPORT GivenWay {
   public:
    /** Nobody follows a longer one at once, in meters. The search for its streets has to end some time. */
    static constexpr double max_length = 3'000'000;

    /**
     * @brief Make one of the lines of a track
     *
     * Points that make no difference are left out, so that it doesn't matter how often the position was recorded. A gap
     * between two lines becomes a straight line.
     *
     * @return `nullptr` if one can't follow it: it has no length, it is too long, or it leads over the date line
     */
    static std::shared_ptr<const GivenWay> of(const std::vector<std::vector<GeoCoord>> &lines);

    /** @param line In projection_mg, has a length */
    explicit GivenWay(PointList line);

    const PointList &line() const { return m_line; } /**< In projection_mg */
    double length() const { return m_distances.back(); }
    /** @brief How far the vehicle has got in meters, it doesn't go back. 0 if it hasn't been there yet. */
    double done() const { return m_done.load(std::memory_order_relaxed); }
    void setDone(double distance) const;

    /** @brief Get the point in a distance in meters from the start */
    Point2i at(double distance) const;
    /** @brief Get the part between two distances, at least two points */
    PointList part(double from, double to) const;

    struct Near {
        double at;       /**< In meters from the start */
        double distance; /**< To it in meters */
        /** Whether he is on the way, or has been. Otherwise it is the start, and nothing may be left out. */
        bool has_begun;
    };
    /**
     * @brief Find where somebody who isn't on it gets back to it
     *
     * That is the nearest point ahead. But if the way comes back to the same place later, he isn't led there because
     * it is some meters nearer, he would miss everything between them. Who hasn't been on it yet begins where he is if
     * that is on the way, and otherwise at the start.
     */
    Near whereToJoin(Point2i position) const;

   private:
    PointList m_line;
    std::vector<double> m_distances; /**< From the start to each point */
    mutable std::atomic<double> m_done = 0;

    std::size_t indexAt(double distance) const;
};
