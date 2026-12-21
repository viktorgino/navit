#pragma once
#include <vector>

#include <QString>

/** One or more types of streets, see RoadProfile */
struct NavitRoadProfileConfig {
    QString item_types;
    int speed = 0;
    int route_weight = 0; /**< The same as the speed if it isn't set */

    static constexpr const char *configName = "NavitRoadProfileConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.required("item_types", item_types);
        f.required("speed", speed);
        f.optional("route_weight", route_weight);
    }
};

/** See VehicleProfile, everything that isn't set has the default of that class */
struct NavitVehicleProfileConfig {
    QString name;
    QString access;      /**< Whose access restrictions apply, for example "car" or "bike" */
    QString exclude;     /**< Streets that are never used, for example "toll,ford" */
    bool oneway = true;  /**< Whether the direction of one-way streets has to be respected */
    QString route_mode;  /**< "auto", "onroad" or "offroad" */
    QString route_depth; /**< See vehicleprofile_get_route_depth() */
    int max_speed = 0;   /**< Limits the speed on all streets, in km/h. 0 for no limit */
    int static_speed = -1;
    int static_distance = -1;
    int width = -1;
    int height = -1;
    int length = -1;
    int weight = -1;
    int axle_weight = -1;
    QString dangerous_goods; /**< What the vehicle has loaded, for example "explosive,flammable" */
    int through_traffic_penalty = -1;
    int turn_around_penalty = 0;
    int turn_around_penalty2 = 0;
    std::vector<NavitRoadProfileConfig> roads;

    static constexpr const char *configName = "NavitVehicleProfileConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.required("name", name);
        f.required("access", access);
        f.optional("exclude", exclude);
        f.optional("oneway", oneway);
        f.optional("route_mode", route_mode);
        f.optional("route_depth", route_depth);
        f.optional("max_speed", max_speed);
        f.optional("static_speed", static_speed);
        f.optional("static_distance", static_distance);
        f.optional("width", width);
        f.optional("height", height);
        f.optional("length", length);
        f.optional("weight", weight);
        f.optional("axle_weight", axle_weight);
        f.optional("dangerous_goods", dangerous_goods);
        f.optional("through_traffic_penalty", through_traffic_penalty);
        f.optional("turn_around_penalty", turn_around_penalty);
        f.optional("turn_around_penalty2", turn_around_penalty2);
        f.required("roads", roads);
    }
};

/** The content of navit_vehicleprofiles.json */
struct NavitVehicleProfilesConfig {
    std::vector<NavitVehicleProfileConfig> profiles;

    static constexpr const char *configName = "NavitVehicleProfilesConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.required("profiles", profiles);
    }
};
