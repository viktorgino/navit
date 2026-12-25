#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/route_options.h"
#include "navit_core_export.h"

/** @brief What has to be known about a route to compare others with it, wherever it comes from */
struct RouteWay {
    struct Part {
        uint64_t street; /**< The same number for each route that uses it, in both directions */
        uint64_t end;    /**< The same number for each route that comes to this place, unused at the end of a leg */
        int leg;
        int length;   /**< In meters */
        int64_t cost; /**< RouteSegment::routeCost */
    };
    std::vector<Part> parts = {};
    int length = 0;   /**< RouteResult::totalDistance, like the next ones */
    int time = 0;     /**< RouteResult::totalTime */
    int64_t cost = 0; /**< RouteResult::cost */
    RoadKindLengths roads = {};
};

/**
 * @brief Decides whether another route to the same places is useful for the driver
 *
 * The rules are the same for all backends. A useful route has to
 *  - take at most 25 % longer than the best one (#max_longer),
 *  - not use more of the streets that the driver wants to avoid. A short one isn't expensive enough on a long way,
 *  - share less than 75 % of its length with each of the other ones (#max_shared),
 *  - have no needless detours: where it leaves another one and comes back to it, this part mustn't be much worse than
 *    the part it replaces (#max_detour).
 */
class NAVIT_CORE_EXPORT KnownRoutes {
   public:
    static constexpr int max_longer = 25;  /**< In percent, also for the cost and for each kind of streets to avoid */
    static constexpr int max_shared = 75;  /**< In percent */
    static constexpr int max_detour = 50;  /**< In percent, how much more a part may cost than the one it replaces */
    static constexpr int max_attempts = 5; /**< How often it is worth to look for another one */

    /** How much more a street costs in percent for each route that uses it, when another one is looked for. That one
     * leaves the known ones where the other way costs less than this. */
    static constexpr int used = 40;

    /** @param first The route that is known already, it doesn't have to be the best one */
    KnownRoutes(RoadKinds avoid, const RouteWay &first);

    /** @brief What it should cost to leave a known route or to come back to it. Without this, the next route would
     * leave the road at each exit and use the streets beside it. */
    int64_t leaving() const { return m_routes.front().cost / 100; }

    bool isUseful(const RouteWay &way) const;
    void add(const RouteWay &way);

   private:
    struct Place {
        int leg;
        uint64_t number;
        bool operator==(const Place &) const = default;
    };
    struct PlaceHash {
        std::size_t operator()(const Place &place) const {
            return std::hash<uint64_t>()(place.number * 31 + static_cast<uint64_t>(place.leg));
        }
    };
    struct Known {
        std::unordered_set<uint64_t> streets = {};
        std::unordered_map<Place, int64_t, PlaceHash> places = {}; /**< The cost from the start of the leg to them */
        std::vector<int64_t> legs = {};                            /**< The cost of each leg */
        int length;
        int time;
        int64_t cost;
        RoadKindLengths roads;
    };

    RoadKinds m_avoid;
    std::vector<Known> m_routes;

    bool hasDetour(const RouteWay &way, const Known &other) const;
};
