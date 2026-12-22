#pragma once

#include <limits>

/**
 * @file
 * @brief The bits of attr_flags (AF_*) and attr_vehicle_dangerous_goods (AF_DG_*) of a street
 *
 * The numbers are part of the binfile maps.
 */

inline constexpr int AF_ONEWAY = 1 << 0;
inline constexpr int AF_ONEWAYREV = 1 << 1;
inline constexpr int AF_SEGMENTED = 1 << 2;
inline constexpr int AF_ROUNDABOUT = 1 << 3;
inline constexpr int AF_ROUNDABOUT_VALID = 1 << 4;
inline constexpr int AF_ONEWAY_EXCEPTION = 1 << 5;
inline constexpr int AF_SPEED_LIMIT = 1 << 6;
inline constexpr int AF_SIZE_OR_WEIGHT_LIMIT = 1 << 8;
inline constexpr int AF_THROUGH_TRAFFIC_LIMIT = 1 << 9;
inline constexpr int AF_TOLL = 1 << 10;
inline constexpr int AF_SEASONAL = 1 << 11;
inline constexpr int AF_UNPAVED = 1 << 12;
inline constexpr int AF_FORD = 1 << 13;
inline constexpr int AF_UNDERGROUND = 1 << 14;
inline constexpr int AF_HIGH_OCCUPANCY_CAR_ONLY = 1 << 18;

/* who may use it */
inline constexpr int AF_DANGEROUS_GOODS = 1 << 19;
inline constexpr int AF_EMERGENCY_VEHICLES = 1 << 20;
inline constexpr int AF_TRANSPORT_TRUCK = 1 << 21;
inline constexpr int AF_DELIVERY_TRUCK = 1 << 22;
inline constexpr int AF_PUBLIC_BUS = 1 << 23;
inline constexpr int AF_TAXI = 1 << 24;
inline constexpr int AF_HIGH_OCCUPANCY_CAR = 1 << 25;
inline constexpr int AF_CAR = 1 << 26;
inline constexpr int AF_MOTORCYCLE = 1 << 27;
inline constexpr int AF_MOPED = 1 << 28;
inline constexpr int AF_HORSE = 1 << 29;
inline constexpr int AF_BIKE = 1 << 30;
inline constexpr int AF_PEDESTRIAN = std::numeric_limits<int>::min(); /**< Bit 31 */

inline constexpr int AF_PBH = AF_PEDESTRIAN | AF_BIKE | AF_HORSE;
inline constexpr int AF_MOTORIZED_FAST = AF_MOTORCYCLE | AF_CAR | AF_HIGH_OCCUPANCY_CAR | AF_TAXI | AF_PUBLIC_BUS |
                                         AF_DELIVERY_TRUCK | AF_TRANSPORT_TRUCK | AF_EMERGENCY_VEHICLES;
inline constexpr int AF_ALL = AF_PBH | AF_MOPED | AF_MOTORIZED_FAST;

inline constexpr int AF_DG_ANY = 1 << 0;
inline constexpr int AF_DG_WATER_HARMFUL = 1 << 1;
inline constexpr int AF_DG_EXPLOSIVE = 1 << 2;
inline constexpr int AF_DG_FLAMMABLE = 1 << 3;
