#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <valhalla/baldr/directededge.h>
#include <valhalla/baldr/graphid.h>
#include <valhalla/baldr/graphreader.h>
#include <valhalla/baldr/graphtile.h>
#include <valhalla/baldr/timedomain.h>

#include "road_clock.h"

/** @brief Who may use a road, the later ones are stricter */
enum class RoadAccess {
    Open,
    Local,    /**< Only who has a destination there, at all hours */
    LocalNow, /**< The same, but at other hours it is open for everybody */
    Closed,   /**< At other hours it is open. A road that is never open isn't one for this vehicle. */
};

/** @brief Whether a rule holds at a local time. The last minute doesn't belong to it. */
bool holds(const valhalla::baldr::TimeDomain &rule, std::int64_t local);

/**
 * @brief The hours in which a road isn't open for everybody
 *
 * The data has three kinds of rules. It doesn't tell the reason: "only with a permit", "only for residents" and "only
 * for destinations" are the same, and a rule that isn't known counts as a closed road. "Only for deliveries at these
 * hours" is the same as "open at these hours". In a pedestrian zone the first one is meant nearly always, so it is
 * never open for everybody because of such a rule.
 */
class RoadHours {
   public:
    /**
     * @param mode The bit of the vehicle in valhalla::baldr::k...Access
     * @param isLocal Whether the road is only for destinations if there is no other rule
     */
    RoadHours(
        const valhalla::baldr::DirectedEdge &road, const valhalla::baldr::GraphTile &tile,
        const valhalla::baldr::GraphId &id, std::uint32_t mode, bool isLocal);

    /** Whether it is the same at all hours */
    bool isEmpty() const { return m_rules.empty(); }
    RoadAccess at(std::int64_t local) const;
    /** If nobody knows the time: as if each restriction was active */
    RoadAccess strictest() const;
    /** @return The next time with another access than at `local`, nothing if there is none up to the limit */
    std::optional<std::int64_t> nextChange(std::int64_t local, std::int64_t limit) const;
    /** @return Since when it is like at `local`, nothing if that is before the limit */
    std::optional<std::int64_t> lastChange(std::int64_t local, std::int64_t limit) const;

   private:
    struct Rule {
        valhalla::baldr::AccessType type;
        valhalla::baldr::TimeDomain hours;
    };
    std::vector<Rule> m_rules;
    std::vector<int> m_minutes; /**< Of a day, when a rule can begin or end */
    bool m_isLocal, m_isPedestrian;
};

/**
 * @brief What is known about the hours of the roads on a trip, for DrivingCosts
 *
 * The search goes forwards from the start and backwards from the destination, so it doesn't know when the vehicle gets
 * to a road. Most of them are open or closed during the whole trip. If it changes, the road counts as open first. The
 * RouteEngine knows the time for the roads on the route, and calculates again without the ones that are closed then.
 */
struct TripHours {
    using Id = valhalla::baldr::GraphId;
    using Turns = std::unordered_map<Id, std::unordered_set<Id>>;

    RoadClock clock;
    std::int64_t last = 0;           /**< The vehicle is at the destination before this time, UTC */
    bool through = false;            /**< Roads with RoadAccess::LocalNow are open */
    std::unordered_set<Id> accepted; /**< The same for these, in both directions */

    std::unordered_map<Id, RoadAccess> late; /**< Are like this when the vehicle gets there */
    std::unordered_set<Id> banned;           /**< Aren't used at all */
    /** From the first road to the second one, and the same for the search that goes backwards */
    Turns turns, turnsBack;
    /** Roads at the start and the destinations that aren't open for everybody */
    std::unordered_set<Id> places;

    valhalla::baldr::GraphReader *reader = nullptr; /**< Of the search */

    /* set by DrivingCosts */
    std::uint32_t mode = 0;
    bool isTruck = false;
    bool leftOut = false; /**< Another way would only be possible with a road that has RoadAccess::LocalNow */

    bool isLocal(const valhalla::baldr::DirectedEdge &road) const {
        return isTruck ? road.destonly_hgv() : road.destonly();
    }
    RoadHours of(
        const valhalla::baldr::DirectedEdge &road, const valhalla::baldr::GraphTile &tile, const Id &id) const {
        return {road, tile, id, mode, isLocal(road)};
    }
    /** For the search, see above */
    RoadAccess during(const RoadHours &road, const Id &id) const;
    /**
     * @brief Whether a road is open for everybody during the search because of its hours
     *
     * Then its mark for destinations doesn't count. Valhalla takes the mark for its labels in any case.
     *
     * @param isBackwards The search goes backwards, so the vehicle drives in the opposite direction of this road
     */
    bool isOpened(Id id, bool isBackwards) const;
    /** For a vehicle that is there at this time, or some seconds earlier or later */
    RoadAccess at(const RoadHours &road, std::int64_t utc, std::int64_t tolerance) const;
};
