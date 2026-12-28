#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "core/coordinates.h"
#include "core/item_type.h"
#include "navit_core_export.h"

struct VehicleProfile;

/**
 * @brief The streets around the vehicle and how they are connected, for Tracking
 *
 * Streets are connected where they have a common end, in all kinds of maps. A bridge only passes the street below it,
 * it has no end there.
 *
 * All memory is used again by the next streets. After connect() nothing is allocated any more.
 */
class NAVIT_CORE_EXPORT NearbyStreets {
   public:
    struct Street {
        ItemRef ref;
        int flags = 0;     /**< AF_* */
        int maxspeed = -1; /**< In km/h */
        CoordRect area;
        double length = 0; /**< In meters, only after connect() */

        std::size_t firstPoint = 0, pointCount = 0; /**< See points() */
        std::size_t firstAngle = 0;
        bool isForward = false, isBackward = false; /**< Which directions the vehicle may use */
    };
    /** A street together with the direction of a vehicle on it */
    struct Way {
        std::uint32_t street = 0;
        int direction = 1; /**< 1 like the item, -1 against it */

        bool operator==(const Way &) const = default;
    };
    /** Where the vehicle can get, see search() */
    struct Reached {
        Way way;
        double distance = 0;    /**< To its start in meters */
        int forbiddenTurns = 0; /**< On the way there. Some drivers do that, and a map can be wrong. */
    };

    NearbyStreets();

    void clear();
    void add(const ItemRef &ref, int flags, int maxspeed, std::span<const Point2i> line);
    /** @brief Add what `street_turn_restriction_no` and `_only` have: three places, the turn is at the second one */
    void addTurnRestriction(std::span<const Point2i> places, bool isOnly);
    /** @brief Has to be called after the last street, before search()
     * @param profile The vehicle, `nullptr` if it may use everything */
    void connect(projection pro, const VehicleProfile *profile);

    bool empty() const { return m_streets.empty(); }
    std::size_t size() const { return m_streets.size(); }
    std::span<const Street> all() const { return m_streets; }
    const Street &operator[](std::size_t street) const { return m_streets[street]; }
    std::span<const Point2i> points(const Street &street) const {
        return std::span(m_points).subspan(street.firstPoint, street.pointCount);
    }
    /** The direction of each line of the street in degrees, there is one less than there are points */
    std::span<const int> angles(const Street &street) const {
        return std::span(m_angles).subspan(street.firstAngle, street.pointCount - 1);
    }
    /** How far each point is from the first one along the street in meters, only after connect() */
    std::span<const double> distances(const Street &street) const {
        return std::span(m_distances).subspan(street.firstPoint, street.pointCount);
    }
    std::optional<std::uint32_t> find(const ItemRef &ref) const;

    /**
     * @brief Get the streets that a vehicle can reach
     *
     * It drives to the end of its street and doesn't turn around on the way. The shortest way to each one counts, and
     * the one of the vehicle is only there if it can come back to it.
     *
     * @param rest How far it is to the end of its street in meters
     * @param limit In meters, the streets that begin later are left out
     * @return Valid until the next call
     */
    std::span<const Reached> search(const Way &from, double rest, double limit);
    /** @brief Whether the end of a street is the start of another one */
    bool isConnected(const Way &from, const Way &to) const;

   private:
    /** The first or the last point of a street */
    struct End {
        std::uint64_t place;
        std::uint32_t way;
    };
    struct Restriction {
        std::uint64_t from, at, to;
        bool isOnly;
    };
    struct Entry {
        double cost; /**< The distance in meters, and more for each forbidden turn */
        std::uint32_t way;
        std::uint32_t forbiddenTurns;
        bool operator<(const Entry &other) const { return cost > other.cost; }
    };

    std::vector<Street> m_streets;
    std::vector<Point2i> m_points;
    std::vector<int> m_angles;
    std::vector<double> m_distances;
    std::vector<Restriction> m_restrictions; /**< In the order of the places where the turn is */

    /* the numbers of the ways are twice the ones of the streets, and one more for the opposite direction */
    std::vector<End> m_starts;               /**< The ways that begin at each place, in the order of the places */
    std::vector<std::uint32_t> m_first_next; /**< Of each way, the first one that begins where it ends */

    std::vector<Entry> m_queue;
    std::vector<Reached> m_reached;
    std::vector<std::uint32_t> m_done; /**< Of each way, the search that has found it */
    std::uint32_t m_search = 0;

    static std::uint32_t numberOf(const Way &way) { return 2 * way.street + (way.direction < 0 ? 1 : 0); }
    static Way wayOf(std::uint32_t number) { return {number / 2, number % 2 ? -1 : 1}; }
    std::uint64_t startOf(std::uint32_t way) const;
    std::uint64_t endOf(std::uint32_t way) const { return startOf(way ^ 1); }
    bool isForbidden(std::uint32_t from, std::uint32_t to) const;
};
