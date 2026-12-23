#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>

/** The numbers are part of the binfile maps. The types of lines and areas don't fit into an `int`. */
enum item_type : unsigned int {
#define ITEM2(x, y) type_##y = x,
#define ITEM(x) type_##x,
#include "item_def.h"
#undef ITEM2
#undef ITEM
};

/**
 * @brief The type of an item of the map, for example a street or a restaurant
 *
 * The types are the ones of item_def.h, so that it can be used everywhere instead of `enum item_type`.
 */
class ItemType {
   public:
    constexpr ItemType(enum item_type type = type_none) : m_type(type) {}
    constexpr operator enum item_type() const { return m_type; }

    /** @return `type_none` if there is no such type */
    static ItemType fromName(std::string_view name);
    /** @return Its name in the configuration, `nullptr` for an unknown type */
    const char *name() const;

    constexpr bool isPoint() const { return m_type < type_line; }
    constexpr bool isArea() const { return m_type >= type_area; }
    constexpr bool isStreet() const {
        return between(type_street_nopass, type_roundabout) || m_type == type_street_service ||
               between(type_street_pedestrian, type_track_grass) || m_type == type_living_street ||
               m_type == type_street_construction || m_type == type_path || m_type == type_street_parking_lane ||
               m_type == type_footway;
    }
    /**
     * This includes districts: `place=suburb` of OpenStreetMap is a district in the map, and in some countries many of
     * them are towns for their inhabitants
     */
    constexpr bool isTown() const { return between(type_town_label, type_district_label_1e7); }
    constexpr bool isDistrict() const { return between(type_district_label, type_district_label_1e7); }
    /** A house number, or a line with the numbers between the ones at its ends */
    constexpr bool isHouseNumber() const {
        return m_type == type_house_number ||
               between(type_house_number_interpolation_even, type_house_number_interpolation_alphabetic);
    }
    constexpr bool isPoi() const {
        return between(type_poi_lake, type_poi) || between(type_poi_land_feature, type_poi_zoo) ||
               between(type_poi_gc_multi, type_poi_cafe) || between(type_poi_peak, type_poi_image) ||
               between(type_poi_townhall, type_poi_ruins) || between(type_poi_post_box, type_poi_tennis) ||
               between(type_poi_vending_machine, type_poi_shop_shoes) || between(type_poi_tree, type_poi_shop_photo) ||
               between(type_poi_pub, type_poi_bahai) || between(type_poi_customh, type_poi_customf);
    }
    /** The item has its own icon */
    constexpr bool isCustomPoi() const { return m_type >= type_poi_customg && isPoint(); }

    /**
     * @brief Who may use a street that has no attr_flags
     *
     * @return AF_* of core/street_flags.h, nothing if this isn't a type that a route can use
     */
    std::optional<int> defaultFlags() const;

   private:
    constexpr bool between(enum item_type first, enum item_type last) const {
        return m_type >= first && m_type <= last;
    }

    enum item_type m_type;
};

/**
 * @brief Tells the maps apart that were opened since the program was started
 *
 * No other map ever gets the number of a map that was closed. The address of the driver can't be used for this, the
 * next one is often at the same place.
 */
enum class MapId : std::uint32_t { None = 0 };

/**
 * @brief Identifies an item of a map
 *
 * It can always be compared with others, also after the map was closed: it is only equal to an item of the same map
 * then. It doesn't keep the map open. Who wants to read the item again needs the maps, see SingleItem, and has to keep
 * them together with the reference.
 */
struct ItemRef {
    ItemType type;
    int id_hi = 0;
    int id_lo = 0;
    MapId map = MapId::None;

    bool operator==(const ItemRef &) const = default;
};

struct ItemRefHash {
    std::size_t operator()(const ItemRef &r) const noexcept {
        const std::size_t h1 = std::hash<int>{}(r.id_hi);
        const std::size_t h2 = std::hash<int>{}(r.id_lo);
        const std::size_t h3 = std::hash<MapId>{}(r.map);
        return h1 ^ (h2 << 1) ^ (h3 << 2);
    }
};
