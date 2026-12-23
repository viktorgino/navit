#pragma once

#include <cstddef>
#include <functional>
#include <memory>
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

    struct Result {
        Status status = Status::Failed;
        std::string error;   /**< The message of Valhalla in English */
        double length = 0;   /**< In meters */
        double duration = 0; /**< In seconds */
        std::vector<Coordinate> line;
        std::vector<std::string> streets; /**< In UTF-8 */
    };

    /** @param tiles What read_tile_index() has found, the data has to exist as long as the engine */
    explicit RouteEngine(std::span<const RoutingTile> tiles);
    ~RouteEngine();
    RouteEngine(const RouteEngine &) = delete;
    RouteEngine &operator=(const RouteEngine &) = delete;

    /**
     * @brief Calculate a route
     *
     * @param costing The profile, with the name that Valhalla has for it
     * @param canceled Is called every few milliseconds, the calculation ends when it returns `true`. Can be empty.
     */
    Result calculate(
        const std::vector<Coordinate> &places, const std::string &costing, const std::function<bool()> &canceled);

   private:
    struct Workers;
    std::unique_ptr<Workers> m_workers;
};
