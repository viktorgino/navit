#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "core/lane_guidance.h"
#include "road_clock.h"
#include "tile_index.h"

namespace valhalla {
class Api;
class Options;
}  // namespace valhalla
struct TripHours;

/** @brief Calculates routes with Valhalla. Can be used by any thread, but only by one at a time. */
class RouteEngine {
   public:
    using Coordinate = std::pair<double, double>; /**< Latitude and longitude in degrees */

    enum class Status {
        Done,
        Canceled,
        NoStreet, /**< There is no street near one of the places */
        NoRoute,  /**< The places aren't connected */
        TooFar,   /**< For this profile */
        Failed,   /**< See Result::error */
    };

    /** Where the route can begin */
    struct Start {
        std::uint64_t edge;
        double begin;     /**< From 0 to 1 on the edge */
        Coordinate place; /**< The same place */
        double cost;      /**< In seconds, only to compare it with the others */
    };

    /** How many times longer the driver wants to drive instead of using such a road, at least 1 */
    struct Avoid {
        float toll = 1, motorway = 1, ferry = 1, unpaved = 1;
    };

    /** Makes roads more expensive, to find another way than the best one */
    struct ExtraCosts {
        std::vector<std::pair<std::uint64_t, float>> edges{}; /**< How much more they cost, 0.5 is half more. The
                                                                   opposite direction is meant too. */
        float others = 0;                                     /**< How much more all other edges cost */
        float leaving = 0; /**< To change between one of the edges and the others, in seconds */
    };

    struct Request {
        std::vector<Coordinate> places;
        std::string costing;          /**< The profile, with the name that Valhalla has for it */
        std::string options = "{}";   /**< Of the costing, as JSON */
        bool shortest = false;        /**< The options ask for the shortest way, not for the fastest */
        std::vector<Start> starts{};  /**< Instead of the streets near the first place, if there is a route */
        std::optional<int> heading{}; /**< At the first place in degrees, the other streets are the second choice */
        Avoid avoid{};                /**< Only for vehicles with an engine */
        ExtraCosts extra{};           /**< The same */
        RoadClock clock{};            /**< For roads that are closed at certain hours, only vehicles with an engine */
        /** Also use roads that are only for destinations now, but for everybody at other hours */
        bool through = false;
        std::vector<std::uint64_t> accepted{}; /**< The same, but only these ones in both directions */
    };

    /** The hours in which a road is closed, or only for destinations. The route doesn't end there. */
    struct Closure {
        bool active;                          /**< When the vehicle gets there. If not, these are the next hours. */
        std::optional<std::int64_t> from, to; /**< UTC, nothing if it is far away or not known */
        /** It isn't active, but the vehicle mustn't get there before this time (UTC) */
        std::optional<std::int64_t> opened{};
    };

    /** What is on the signs where a road begins, in UTF-8 */
    struct Sign {
        std::string exit; /**< Several numbers have a '/' between them */
        std::vector<std::string> roads, places;
    };

    /** A part of a road between two junctions, or a part of that */
    struct Edge {
        std::uint64_t id;
        double begin, end;   /**< The part that is used, from 0 to 1 */
        int leg;             /**< Between two of the places */
        double length;       /**< In meters */
        double duration;     /**< In seconds */
        double waiting;      /**< How long the junction at its end takes in addition */
        double cost;         /**< To compare routes, in seconds. With the junction before it, without Request::extra */
        bool avoided;        /**< It is a kind of road that Request::avoid has */
        bool inTown;         /**< There are many streets around it */
        std::string towards; /**< What is on the signs in UTF-8, with a ';' between the places */
        std::optional<Closure> closure{};
        Sign sign{};
        std::vector<LaneArrows> lanes{}; /**< Of the junction at its end, empty if they aren't known or contradictory */
    };

    struct Result {
        Status status = Status::Failed;
        std::string error;   /**< The message of Valhalla in English */
        double length = 0;   /**< In meters */
        double duration = 0; /**< In seconds */
        std::vector<Edge> edges;
        /** The search hasn't used a road because of its hours, Request::through would allow it. That doesn't mean that
         * the route would be better. */
        bool leftOut = false;
    };

    /**
     * @brief How long to look for a better route than the one that is there already, see calculate()
     *
     * Valhalla may stop every 5000 steps of a search, that is about 7 ms. All searches for a route are counted
     * together. If the start or the destination is behind something that costs a lot, like a gate or a long private
     * track, the search from the other end goes on until it has cost as much. With all roads that was 5 million steps
     * in the middle of England, 10 seconds and 900 MB, and nearly never found something better.
     */
    static constexpr int usual_steps = 75;

    /**
     * @param tiles What read_tile_index() has found, the data has to exist as long as the engine
     * @param maxSteps See usual_steps, the tests have another number
     */
    explicit RouteEngine(std::span<const RoutingTile> tiles, int maxSteps = usual_steps);
    ~RouteEngine();
    RouteEngine(const RouteEngine &) = delete;
    RouteEngine &operator=(const RouteEngine &) = delete;

    /**
     * @brief Calculate a route
     *
     * Far away from the places, only the main roads are searched. If the route looks as if a smaller road would be
     * better, it is calculated again with more roads, which takes longer.
     *
     * Larger roads and fewer turns are preferred, but not at any price: if a route is clearly faster (45 seconds and
     * 5 %) and not longer (5 % and at most 500 m don't matter), that one is the result. Not for Request::shortest and
     * Request::extra.
     *
     * It is also calculated again if it comes to a road in the hours in which that is closed, or a minute before or
     * after them. Only a place that can't be reached in another way has a route over such a road, with
     * Closure::active.
     *
     * @param canceled Is called every few milliseconds, the calculation ends when it returns `true`. Can be empty.
     */
    Result calculate(const Request &request, const std::function<bool()> &canceled);

    /** Which roads are searched far away from the places, each one has the ones before it */
    enum class Roads {
        Main,      /**< Motorways and primary roads */
        Secondary, /**< Also tertiary ones */
        All,
    };

   private:
    struct Workers;
    struct Found;
    std::unique_ptr<Workers> m_workers;
    const int m_maxSteps;

    void findOpenRoute(const Request &request, valhalla::Api &api, Found &result);
    void findFasterRoute(const Request &request, const valhalla::Options &places, Found &result);
    Result calculateOnce(
        const Request &request, TripHours &hours, Roads roads, int &steps, const std::function<bool()> &canceled);
};
