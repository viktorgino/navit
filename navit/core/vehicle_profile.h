#pragma once

#include <optional>
#include <unordered_map>
#include <vector>

#include <QByteArray>
#include <QString>

#include "core/vehicle_profile_c.h"

struct NavitVehicleProfileConfig;
struct NavitVehicleProfilesConfig;

using RoadProfile = struct roadprofile;

/**
 * @brief Which streets a type of vehicle can use, and how fast it is there
 *
 * Read from navit_vehicleprofiles.json. A profile doesn't change afterwards, so that it can be used by any thread.
 */
struct VehicleProfile : vehicleprofile {
    QString name;
    QByteArray route_depth = "4:25%,8:40000,18:10000"; /**< See vehicleprofile_get_route_depth() */
    std::unordered_map<enum item_type, RoadProfile> roads;

    VehicleProfile();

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
