#pragma once

#include <cstddef>
#include <functional>

extern "C" {
#include "item.h"
}

class MapDriver;

/**
 * @brief The type of an item of the map, for example a street or a restaurant
 *
 * The types are the ones of item_def.h, so that it can be used everywhere instead of `enum item_type`.
 */
class ItemType {
   public:
    constexpr ItemType(enum item_type type = type_none) : type(type) {}
    constexpr operator enum item_type() const { return type; }

    /** @return `type_none` if there is no such type */
    static ItemType fromName(const char *name) { return item_from_name(name); }
    /** @return Its name in the configuration, `nullptr` for an unknown type */
    const char *name() const { return item_to_name(type); }

    constexpr bool isPoint() const { return item_is_point(*this); }
    constexpr bool isArea() const { return item_type_is_area(type); }
    constexpr bool isStreet() const { return item_is_street(*this); }
    /** This includes districts */
    constexpr bool isTown() const { return item_is_town(*this); }
    constexpr bool isDistrict() const { return item_is_district(*this); }
    /** A house number, or a line with the numbers between the ones at its ends */
    constexpr bool isHouseNumber() const { return item_is_house_number(*this); }
    constexpr bool isPoi() const { return item_is_poi(*this); }
    /** The item has its own icon */
    constexpr bool isCustomPoi() const { return item_is_custom_poi(*this); }

   private:
    enum item_type type; /* the macros of item.h need this name */
};

/**
 * @brief Identifies an item of a map
 *
 * The map is not owned, and is only there to tell items of different maps apart. It is not to be used after its mapset
 * has been destroyed.
 */
struct ItemRef {
    ItemType type;
    int id_hi = 0;
    int id_lo = 0;
    const MapDriver *map = nullptr;

    bool operator==(const ItemRef &) const = default;
};

struct ItemRefHash {
    std::size_t operator()(const ItemRef &r) const noexcept {
        const std::size_t h1 = std::hash<int>{}(r.id_hi);
        const std::size_t h2 = std::hash<int>{}(r.id_lo);
        const std::size_t h3 = std::hash<const void *>{}(r.map);
        return h1 ^ (h2 << 1) ^ (h3 << 2);
    }
};
