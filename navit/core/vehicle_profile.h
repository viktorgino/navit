#pragma once

#include <optional>
#include <unordered_map>
#include <vector>

#include <QByteArray>
#include <QString>

#include "core/item_type.h"

struct NavitVehicleProfileConfig;
struct NavitVehicleProfilesConfig;

/** Which streets a route may use */
enum route_mode {
    route_mode_auto,    /**< Streets, unless the destination is closer than the next street */
    route_mode_onroad,  /**< Only streets */
    route_mode_offroad, /**< Straight to the destination */
};

/** How a vehicle uses one type of streets */
struct RoadProfile {
    int speed;        /**< The usual speed of the vehicle in km/h */
    int route_weight; /**< The speed the route is calculated with, lower than `speed` for streets to avoid */
};

/**
 * @brief Which streets a type of vehicle can use, and how fast it is there
 *
 * Read from navit_vehicleprofiles.json. A profile doesn't change afterwards, so that it can be used by any thread.
 */
struct VehicleProfile {
    QString name;
    enum route_mode mode = route_mode_auto;
    int flags = 0;                      /**< Flags (AF_...) a street needs to have */
    int flags_forward_mask = 0;         /**< Only `flags` may be set of these to use a street in its direction */
    int flags_reverse_mask = 0;         /**< The same for the opposite direction */
    int static_speed = 3;               /**< The vehicle doesn't move if it is slower than this, in km/h ... */
    int static_distance = 10;           /**< ... and closer to its last position than this, in m */
    int width = -1;                     /**< In cm, -1 if unknown */
    int height = -1;                    /**< In cm, -1 if unknown */
    int length = -1;                    /**< In cm, -1 if unknown */
    int weight = -1;                    /**< In kg, -1 if unknown */
    int axle_weight = -1;               /**< In kg, -1 if unknown */
    int dangerous_goods = 0;            /**< Flags (AF_DG_...) of the dangerous goods the vehicle has loaded */
    int through_traffic_penalty = 9000; /**< For using a street that is closed for through traffic, in 0.1 s */
    int turn_around_penalty = 0;        /**< For turning around at the current position, in 0.1 s */
    int turn_around_penalty2 = 0;       /**< For turning around later, in 0.1 s. 0 if that isn't possible */
    /** Which streets to load for a route: a list of `order:distance` around each waypoint in m, or `order:percent%` for
     * the area of the route */
    QByteArray route_depth = "4:25%,8:40000,18:10000";
    std::unordered_map<enum item_type, RoadProfile> roads;

    /** @param error Set if there is no profile because the configuration is invalid */
    static std::optional<VehicleProfile> fromConfig(const NavitVehicleProfileConfig &config, QString *error = nullptr);

    /** Get the valid profiles, writes a warning for the other ones */
    static std::vector<VehicleProfile> fromConfig(const NavitVehicleProfilesConfig &config);

    /** @return `nullptr` if the vehicle can't use streets of this type */
    const RoadProfile *road(enum item_type type) const;

    /**
     * @brief Whether the vehicle may use a street
     *
     * @param street_flags The flags (AF_...) of the street
     * @param forward In the direction of the street, or in the opposite one
     */
    bool allows(int street_flags, bool forward) const;
};
