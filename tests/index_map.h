#pragma once

#include <memory>
#include <optional>
#include <utility>

#include "core/map_driver.h"
#include "core/map_set.h"
#include "core/region_package.h"
#include "place_index_fixture.h"

/** @brief A map that only has an index of its names, in the memory */
class IndexMap : public MapDriver {
   public:
    MemoryPlaceIndex index;

    bool supports(MapUse use) const override { return use == MapUse::Search; }
    std::unique_ptr<ItemReader> read(const std::optional<MapSelection> &) const override { return nullptr; }
    const PlaceIndex *placeIndex() const override { return &index; }

    /** @return A package with this map, its area is a square with the size in degrees */
    static Map package(std::shared_ptr<IndexMap> map, const QString &name, const GeoCoord &corner, double size) {
        auto ret = std::make_shared<RegionPackage>();
        const double north = corner.lat + size, east = corner.lng + size;
        ret->region = "xx-one";
        ret->names = {{"en", name}};
        ret->languages = {"en"};
        ret->countries = {"DE"};
        ret->area = {
            {{corner,
              {.lat = corner.lat, .lng = east},
              {.lat = north, .lng = east},
              {.lat = north, .lng = corner.lng},
              corner}}};
        ret->bounds.extend(from_geo(projection_mg, corner).value_or(Point2i()));
        ret->bounds.extend(from_geo(projection_mg, {.lat = north, .lng = east}).value_or(Point2i()));
        return Map(std::move(map), {.type = "package", .path = "sampleland"}, std::move(ret));
    }
};
