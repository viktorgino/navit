#include "core/item_type.h"

#include "core/street_flags.h"

namespace {

struct ItemName {
    enum item_type type;
    const char *name;
};

constexpr ItemName item_names[] = {
#define ITEM2(x, y) ITEM(y)
#define ITEM(x) {type_##x, #x},
#include "item_def.h"
#undef ITEM2
#undef ITEM
};

}  // namespace

ItemType ItemType::fromName(std::string_view name) {
    for (const ItemName &item : item_names) {
        if (name == item.name) return item.type;
    }
    return type_none;
}

const char *ItemType::name() const {
    for (const ItemName &item : item_names) {
        if (item.type == m_type) return item.name;
    }
    return nullptr;
}

std::optional<int> ItemType::defaultFlags() const {
    switch (m_type) {
        case type_street_0:
        case type_street_1_city:
        case type_street_2_city:
        case type_street_3_city:
        case type_street_4_city:
        case type_street_1_land:
        case type_street_2_land:
        case type_street_3_land:
        case type_street_4_land:
        case type_roundabout:
        case type_ferry:
        case type_track_paved:
        case type_track_gravelled:
        case type_track_unpaved:
        case type_track_ground:
        case type_track_grass:
        case type_living_street:
        case type_street_service:
        case type_street_parking_lane:
            return AF_ALL;
        case type_highway_city:
        case type_highway_land:
        case type_street_n_lanes:
        case type_ramp:
            return AF_MOTORIZED_FAST;
        case type_street_nopass:
        case type_cycleway:
        case type_footway:
        case type_bridleway:
        case type_path:
        case type_steps:
        case type_street_pedestrian:
            return AF_PBH;
        case type_hiking:
        case type_hiking_mountain:
        case type_hiking_mountain_demanding:
        case type_hiking_alpine:
        case type_hiking_alpine_demanding:
        case type_hiking_alpine_difficult:
            return AF_PEDESTRIAN;
        default:
            return std::nullopt;
    }
}
