#pragma once

#include <atomic>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include "core/map_set.h"
#include "core/routing_backend.h"
#include "navit_core_export.h"

/**
 * @brief Calculates routes on the data that is part of a map package
 *
 * The plugin for the data finds the way, see NavitRoutingData. This makes a RouteResult from its streets, so that
 * nobody has to know where a route comes from.
 *
 * Not there yet: what RouteTrafficPenalty tells about the traffic.
 */
class NAVIT_CORE_EXPORT PackageRouting : public RoutingBackend {
   public:
    /** @param package A map with a RegionPackage and with Map::routing() */
    explicit PackageRouting(Map package) : m_map(std::move(package)) {}

    /** @return One for each package that has data for routes, in their order */
    static std::vector<std::shared_ptr<RoutingBackend>> of(const MapCollection &maps);

    /**
     * @brief The kinds of roads that a driver can avoid on these maps
     *
     * The data of the packages doesn't tell which roads are closed in winter. So RoadKind::Seasonal is only there if
     * routes are calculated on other maps too, or if there are no maps yet.
     */
    static RoadKinds knownKinds(const MapCollection &maps);

    /**
     * @brief Why no package has a route for a trip, and what the driver can do
     *
     * @param places The vehicle, the stops and the destination
     * @param others Which of the places are in the other maps, empty if there are none
     * @return Short enough for a small screen. Empty if there is nothing special to tell.
     */
    static QString whyNoRoute(
        const MapCollection &maps, const VehicleProfile &profile, std::span<const GeoCoord> places,
        const std::vector<bool> &others = {});

    bool covers(std::span<const GeoCoord> places) const override;
    bool hasProfile(const VehicleProfile &profile) const override;
    bool hasStreet(const ItemRef &street) const override;
    Answer calculate(const Task &task, const std::atomic<bool> *canceled) override;

   private:
    const Map m_map;
};
