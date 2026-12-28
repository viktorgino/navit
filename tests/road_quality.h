#pragma once

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <vector>

#include "core/geometry.h"
#include "core/map_set.h"
#include "core/package_routing.h"
#include "core/route.h"
#include "core/router.h"
#include "core/tracking.h"
#include "core/vehicle_profile.h"
#include "road_drive.h"
#include "road_situations.h"

/** @file
 * @brief Counts how good the positions of a RoadDrive are */

/** @brief What was counted for one kind of place */
struct Quality {
    double seconds = 0, right = 0;
    int drives = 0;                      /**< With a route that the vehicle follows */
    int newRoutes = 0;                   /**< On these */
    int leaving = 0;                     /**< Drives that leave their route */
    std::vector<double> noticed;         /**< In seconds from the junction until the new route */
    std::vector<double> noticedDistance; /**< The same from where the vehicle is 10 m beside the route */

    /** A receiver with more positions per second isn't more important */
    void count(const RoadDrive::Position &position, const Receiver &receiver) {
        seconds += 1. / receiver.rate;
        if (position.isRight) right += 1. / receiver.rate;
    }
    void add(const Quality &other) {
        seconds += other.seconds;
        right += other.right;
        drives += other.drives;
        newRoutes += other.newRoutes;
        leaving += other.leaving;
        noticed.insert(noticed.end(), other.noticed.begin(), other.noticed.end());
        noticedDistance.insert(noticedDistance.end(), other.noticedDistance.begin(), other.noticedDistance.end());
    }
};

/** @brief What finds the street of a vehicle and its route */
struct Car {
    Tracking tracking;
    Router router;
    Car(const MapCollection &maps, const VehicleProfile &profile, const TrackingConfig &config) : tracking(config) {
        router.setMaps(maps, PackageRouting::of(maps));
        router.setProfile(&profile);
        tracking.setMaps(maps);
        tracking.setProfile(&profile);
        tracking.setRouter(&router);
    }
};

/** @brief When the driver is told about a new route after he has left the last one, both numbers of Quality */
inline void countLeaving(
    Quality &quality, const DrivenWay &way, double leaves, const RouteResult &route, const RoadDrive &drive) {
    /* there is no wrong turn on another route */
    const auto first =
        std::ranges::find_if(drive.positions, [](const RoadDrive::Position &position) { return position.routes > 0; });
    if (first != drive.positions.end() && first->driven < leaves - drive.tolerance) {
        quality.drives++;
        quality.newRoutes++;
        return;
    }
    std::optional<double> since, away, noticed;
    std::vector<PointList> lines = route.geometryAhead(route.start());
    for (const RoadDrive::Position &position : drive.positions) {
        if (position.routes && !noticed) noticed = position.time;
        if (position.driven < leaves) continue;
        if (!since) since = position.time;
        const Point2i place = DrivenWay::toPoint(way.at(position.driven).place);
        const bool isAway = std::ranges::all_of(lines, [&](const PointList &line) {
            const auto closest = closest_point(line, place);
            return !closest || map_distance(projection_mg, closest->point, place) >= 10;
        });
        if (isAway && !away) away = position.time;
    }
    if (!since) return;
    quality.leaving++;
    const double never = 99;
    quality.noticed.push_back(noticed ? *noticed - *since : never);
    /* who turns around stays on the line of the route */
    quality.noticedDistance.push_back(noticed ? *noticed - away.value_or(*since) : never);
}

/** @brief Whether it says something: the route is either followed or left, and leaving it needs one */
inline bool canDrive(const RoadSituation &situation, bool hasRoute) {
    return hasRoute ? situation.destination.has_value() : !situation.leaves.has_value();
}

/** @brief One drive through invented streets, and what came out of it */
struct SituationDrive {
    std::vector<RoadDrive::Position> positions;
    Quality quality;

    SituationDrive(
        const RoadSituation &situation, const MapCollection &maps, const VehicleProfile &profile,
        const TrackingConfig &config, bool hasRoute, const Receiver &receiver, unsigned seed,
        std::vector<double> *times = nullptr) {
        Car car(maps, profile, config);
        if (hasRoute) {
            car.router.setPosition(DrivenWay::toPoint(situation.way.at(0).place), projection_mg, false);
            car.router.setDestination({*situation.destination, projection_mg, {}}, false);
        }
        const std::shared_ptr<const RouteResult> route = car.router.result();
        RoadDrive drive(car.tracking, hasRoute ? &car.router : nullptr);
        drive.stops = situation.stops;
        drive.times = times;
        drive.run(situation.way, receiver, seed);
        for (const RoadDrive::Position &position : drive.positions) quality.count(position, receiver);
        if (hasRoute && situation.leaves)
            countLeaving(quality, situation.way, *situation.leaves, *route, drive);
        else if (hasRoute) {
            quality.drives++;
            quality.newRoutes += drive.routes();
        }
        positions = std::move(drive.positions);
    }
};
