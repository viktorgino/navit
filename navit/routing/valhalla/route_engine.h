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

#include "tile_index.h"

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

    struct Request {
        std::vector<Coordinate> places;
        std::string costing;          /**< The profile, with the name that Valhalla has for it */
        std::string options = "{}";   /**< Of the costing, as JSON */
        std::vector<Start> starts{};  /**< Instead of the streets near the first place, if there is a route */
        std::optional<int> heading{}; /**< At the first place in degrees, the other streets are the second choice */
    };

    /** A part of a road between two junctions, or a part of that */
    struct Edge {
        std::uint64_t id;
        double begin, end;   /**< The part that is used, from 0 to 1 */
        int leg;             /**< Between two of the places */
        double duration;     /**< In seconds */
        double waiting;      /**< How long the junction at its end takes in addition */
        std::string towards; /**< What is on the signs in UTF-8, with a ';' between the places */
    };

    struct Result {
        Status status = Status::Failed;
        std::string error;   /**< The message of Valhalla in English */
        double length = 0;   /**< In meters */
        double duration = 0; /**< In seconds */
        std::vector<Edge> edges;
    };

    /** @param tiles What read_tile_index() has found, the data has to exist as long as the engine */
    explicit RouteEngine(std::span<const RoutingTile> tiles);
    ~RouteEngine();
    RouteEngine(const RouteEngine &) = delete;
    RouteEngine &operator=(const RouteEngine &) = delete;

    /**
     * @brief Calculate a route
     *
     * @param canceled Is called every few milliseconds, the calculation ends when it returns `true`. Can be empty.
     */
    Result calculate(const Request &request, const std::function<bool()> &canceled);

   private:
    struct Workers;
    std::unique_ptr<Workers> m_workers;
};
