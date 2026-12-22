#include "core/vehicle_profile.h"

#include <algorithm>
#include <utility>

#include <QRegularExpression>
#include <QStringList>

#include "config_loader_profiles.h"
#include "core/logging.h"

#include "core/street_flags.h"

namespace {

struct FlagName {
    const char *name;
    int flag;
};

constexpr FlagName access_names[] = {
    {"emergency_vehicles", AF_EMERGENCY_VEHICLES},
    {"transport_truck", AF_TRANSPORT_TRUCK},
    {"delivery_truck", AF_DELIVERY_TRUCK},
    {"public_bus", AF_PUBLIC_BUS},
    {"taxi", AF_TAXI},
    {"high_occupancy_car", AF_HIGH_OCCUPANCY_CAR},
    {"car", AF_CAR},
    {"motorcycle", AF_MOTORCYCLE},
    {"moped", AF_MOPED},
    {"horse", AF_HORSE},
    {"bike", AF_BIKE},
    {"pedestrian", int(AF_PEDESTRIAN)},
};

constexpr FlagName exclude_names[] = {
    {"toll", AF_TOLL}, {"seasonal", AF_SEASONAL},       {"unpaved", AF_UNPAVED},
    {"ford", AF_FORD}, {"underground", AF_UNDERGROUND}, {"high_occupancy_car_only", AF_HIGH_OCCUPANCY_CAR_ONLY},
};

constexpr FlagName dangerous_goods_names[] = {
    {"any", AF_DG_ANY},
    {"water_harmful", AF_DG_WATER_HARMFUL},
    {"explosive", AF_DG_EXPLOSIVE},
    {"flammable", AF_DG_FLAMMABLE},
};

constexpr FlagName route_mode_names[] = {
    {"auto", route_mode_auto},
    {"onroad", route_mode_onroad},
    {"offroad", route_mode_offroad},
};

QStringList split(const QString &list) {
    QStringList ret;
    for (const QString &name : list.split(',', Qt::SkipEmptyParts)) ret << name.trimmed();
    return ret;
}

template <size_t count>
std::optional<int> flag(const FlagName (&names)[count], const QString &name) {
    for (const FlagName &entry : names) {
        if (name == QLatin1String(entry.name)) return entry.flag;
    }
    return std::nullopt;
}

/** @param unknown Gets the first name that doesn't exist */
template <size_t count>
int flags(const FlagName (&names)[count], const QString &list, QString &unknown) {
    int ret = 0;
    for (const QString &name : split(list)) {
        const std::optional<int> value = flag(names, name);
        if (!value && unknown.isEmpty()) unknown = name;
        ret |= value.value_or(0);
    }
    return ret;
}

}  // namespace

VehicleProfile::VehicleProfile() : vehicleprofile{} {
    static_speed = 3;
    static_distance = 10;
    width = height = length = weight = axle_weight = -1;
    through_traffic_penalty = 9000;
}

std::optional<VehicleProfile> VehicleProfile::fromConfig(const NavitVehicleProfileConfig &config, QString *error) {
    const auto fail = [&](const QString &message) {
        if (error) *error = QStringLiteral("Vehicle profile '%1': %2").arg(config.name, message);
        return std::nullopt;
    };
    VehicleProfile ret;
    ret.name = config.name;
    if (ret.name.isEmpty()) return fail("the name is empty");

    const std::optional<int> access = flag(access_names, config.access);
    if (!access) return fail(QStringLiteral("unknown access '%1'").arg(config.access));
    QString unknown;
    const int exclude = ::flags(exclude_names, config.exclude, unknown);
    ret.dangerous_goods = ::flags(dangerous_goods_names, config.dangerous_goods, unknown);
    if (!unknown.isEmpty()) return fail(QStringLiteral("unknown flag '%1'").arg(unknown));
    ret.flags = *access;
    ret.flags_forward_mask = *access | exclude | (config.oneway ? AF_ONEWAYREV : 0);
    ret.flags_reverse_mask = *access | exclude | (config.oneway ? AF_ONEWAY : 0);

    if (!config.route_mode.isEmpty()) {
        const std::optional<int> mode = flag(route_mode_names, config.route_mode);
        if (!mode) return fail(QStringLiteral("unknown route mode '%1'").arg(config.route_mode));
        ret.mode = static_cast<enum route_mode>(*mode);
    }
    if (!config.route_depth.isEmpty()) {
        static const QRegularExpression valid("^\\d+:\\d+%?(,\\d+:\\d+%?)*$");
        if (!valid.match(config.route_depth).hasMatch())
            return fail(QStringLiteral("invalid route depth '%1'").arg(config.route_depth));
        ret.route_depth = config.route_depth.toLatin1();
    }

    if (config.static_speed >= 0) ret.static_speed = config.static_speed;
    if (config.static_distance >= 0) ret.static_distance = config.static_distance;
    if (config.through_traffic_penalty >= 0) ret.through_traffic_penalty = config.through_traffic_penalty;
    ret.width = config.width;
    ret.height = config.height;
    ret.length = config.length;
    ret.weight = config.weight;
    ret.axle_weight = config.axle_weight;
    ret.turn_around_penalty = config.turn_around_penalty;
    ret.turn_around_penalty2 = config.turn_around_penalty2;

    for (const NavitRoadProfileConfig &road : config.roads) {
        if (road.speed <= 0 || road.route_weight < 0)
            return fail(QStringLiteral("invalid speed for '%1'").arg(road.item_types));
        RoadProfile profile{road.speed, road.route_weight ? road.route_weight : road.speed};
        if (config.max_speed > 0) {
            profile.speed = std::min(profile.speed, config.max_speed);
            profile.route_weight = std::min(profile.route_weight, config.max_speed);
        }
        for (const QString &type_name : split(road.item_types)) {
            const ItemType type = ItemType::fromName(type_name.toLatin1().constData());
            if (type == type_none) return fail(QStringLiteral("unknown type of streets '%1'").arg(type_name));
            /* maptool doesn't write the access flags of other types, they would have to be added to
             * ItemType::defaultFlags() */
            if (!type.defaultFlags())
                qCWarning(lcConfig) << "Vehicle profile" << ret.name << "ignores the access restrictions of"
                                    << type_name;
            if (!ret.roads.emplace(type, profile).second)
                return fail(QStringLiteral("'%1' is used more than once").arg(type_name));
        }
    }
    if (ret.roads.empty()) return fail("there are no streets");
    return ret;
}

std::vector<VehicleProfile> VehicleProfile::fromConfig(const NavitVehicleProfilesConfig &config) {
    std::vector<VehicleProfile> ret;
    for (const NavitVehicleProfileConfig &profile_config : config.profiles) {
        QString error;
        std::optional<VehicleProfile> profile = fromConfig(profile_config, &error);
        const auto same_name = [&](const VehicleProfile &other) { return other.name == profile_config.name; };
        if (!profile)
            qCWarning(lcConfig).noquote() << error;
        else if (std::any_of(ret.begin(), ret.end(), same_name))
            qCWarning(lcConfig) << "There is more than one vehicle profile" << profile_config.name;
        else
            ret.push_back(std::move(*profile));
    }
    return ret;
}

const RoadProfile *VehicleProfile::road(enum item_type type) const {
    const auto found = roads.find(type);
    return found == roads.end() ? nullptr : &found->second;
}

bool VehicleProfile::allows(int street_flags, bool forward) const {
    return (street_flags & (forward ? flags_forward_mask : flags_reverse_mask)) == flags;
}

const struct roadprofile *vehicleprofile_get_roadprofile(const struct vehicleprofile *profile, enum item_type type) {
    return static_cast<const VehicleProfile *>(profile)->road(type);
}

const char *vehicleprofile_get_route_depth(const struct vehicleprofile *profile) {
    return static_cast<const VehicleProfile *>(profile)->route_depth.constData();
}
