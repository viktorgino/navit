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

    /**
     * @return A map with a town "Neustadt" around 48.1 N 11.5 E, where the other maps of the tests are, too: 12
     * villages and a street "Neue Straße" with the numbers 1 to 9 that begin like it, and two petrol stations. The
     * villages are in their order for somebody at 48.1012 N.
     */
    static std::shared_ptr<IndexMap> sampleTown() {
        using Type = PlaceIndex::Type;
        auto ret = std::make_shared<IndexMap>();
        const GeoCoord center{.lat = 48.1002, .lng = 11.5010};
        const auto add = [&](PlaceIndex::Row row, double north) -> MemoryPlaceIndex::Entry & {
            row.county = QStringLiteral("Sample County");
            row.context = QStringList{QStringLiteral("Neustadt")};
            row.position = {.lat = center.lat + north, .lng = center.lng};
            return ret->index.add(std::move(row));
        };
        add({.type = Type::Place, .tag = "place=town", .names = {"Neustadt"}}, 0).row.context.clear();
        for (int i = 1; i <= 12; i++) {
            add({.type = Type::Place, .tag = "place=village", .names = {QStringLiteral("Neudorf %1").arg(i)}},
                0.001 + 0.0002 * i)
                .row.context.clear();
        }
        MemoryPlaceIndex::Entry &street = add(
            {.type = Type::Street, .names = {QStringLiteral("Neue Straße")}, .town = "Neustadt", .town_id = 1}, 0.001);
        street.row.has_numbers = true;
        street.towns = {1};
        for (int i = 1; i <= 9; i++) {
            street.houses.push_back(
                {.number = QString::number(i),
                 .position = {.lat = center.lat + 0.001 + 0.0001 * i, .lng = center.lng + 0.0001}});
        }
        add({.type = Type::Poi,
             .tag = "amenity=fuel",
             .names = {"Harbour Fuels"},
             .street = "Neue Straße",
             .town = "Neustadt"},
            0.0012);
        add({.type = Type::Poi,
             .tag = "amenity=fuel",
             .names = {"Mill Garage"},
             .street = "Mill Lane",
             .town = "Neustadt"},
            0.0024);
        return ret;
    }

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
