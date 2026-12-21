#pragma once

#include "item.h"

#ifdef __cplusplus
extern "C" {
#endif

    /** Which streets a route may use, see `vehicleprofile::mode` */
    enum route_mode {
        route_mode_auto = 0,    /**< Streets, unless the destination is closer than the next street */
        route_mode_onroad = 1,  /**< Only streets */
        route_mode_offroad = 2, /**< Straight to the destination */
    };

    /** How a vehicle uses one type of streets */
    struct roadprofile {
        int speed;        /**< The usual speed of the vehicle in km/h */
        int route_weight; /**< The speed the route is calculated with, lower than `speed` for streets to avoid */
    };

    /**
     * @brief The part of a VehicleProfile that is used by the C code of the route, the tracking and the navigation
     *
     * Only VehicleProfile creates these.
     */
    struct vehicleprofile {
        enum route_mode mode;
        int flags;                   /**< Flags (AF_...) a street needs to have */
        int flags_forward_mask;      /**< Only `flags` may be set of these to use a street in its direction */
        int flags_reverse_mask;      /**< The same for the opposite direction */
        int static_speed;            /**< The vehicle doesn't move if it is slower than this, in km/h ... */
        int static_distance;         /**< ... and closer to its last position than this, in m */
        int width;                   /**< In cm, -1 if unknown */
        int height;                  /**< In cm, -1 if unknown */
        int length;                  /**< In cm, -1 if unknown */
        int weight;                  /**< In kg, -1 if unknown */
        int axle_weight;             /**< In kg, -1 if unknown */
        int dangerous_goods;         /**< Flags (AF_DG_...) of the dangerous goods the vehicle has loaded */
        int through_traffic_penalty; /**< For using a street that is closed for through traffic, in 0.1 s */
        int turn_around_penalty;     /**< For turning around at the current position, in 0.1 s */
        int turn_around_penalty2;    /**< For turning around later, in 0.1 s. 0 if that isn't possible */
    };

    /** @return `NULL` if the vehicle can't use streets of this type */
    const struct roadprofile *vehicleprofile_get_roadprofile(const struct vehicleprofile *profile, enum item_type type);

    /**
     * @brief Which streets to load for the calculation of a route
     *
     * @return A list of `order:distance` around each waypoint in m, or `order:percent%` for the area of the route
     */
    const char *vehicleprofile_get_route_depth(const struct vehicleprofile *profile);

#ifdef __cplusplus
}
#endif
