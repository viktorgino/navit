#include "core/alert_places.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <optional>
#include <span>
#include <unordered_set>
#include <utility>

#include "core/geometry.h"
#include "core/street_flags.h"

namespace {

/** In meters, the coordinates of the drawn map are rounded */
constexpr double on_street = 3;
/** In meters, a street has a point of its own where it crosses a railway */
constexpr double same_point = 1;
/** In meters before and behind a crossing, there two streets that only cross there are away from each other */
constexpr double beside_crossing = 15;
/** In meters, the rail of a crossing goes through the same point */
constexpr double on_rail = 3;
/** In meters, traffic signals that are so close to a light rail are for its crossing */
constexpr double at_signals = 35;
/** In meters, the tracks of a railway that are so close together have the same barriers */
constexpr double same_crossing = 60;
/** In meters, cameras stand beside the street or above it */
constexpr double max_camera = 15;
/** In meters. A camera in the middle of two streets may belong to any of them. */
constexpr double camera_margin = 1;
/** In degrees. Cameras stand beside the street and look along it, but the numbers aren't exact. */
constexpr double camera_angle = 60;
/** In meters. The point is in the middle of the area of a school, so its gate is much closer. */
constexpr double max_school = 45;
/** In meters, for a school the driver only needs one sign */
constexpr double same_school = 200;
/** In km/h, a limit of 20 mph is 32 km/h */
constexpr int low_limit = 33;
/** In meters, how much of the way is read at once */
constexpr double piece = 400;

double angle_between(double a, double b) { return std::abs(std::remainder(a - b, 360)); }

/** Whether nobody drives there who isn't going to a place beside it */
bool is_minor(ItemType type) {
    switch (type) {
        case type_street_service:
        case type_street_parking_lane:
        case type_track_paved:
        case type_track_gravelled:
        case type_track_unpaved:
        case type_track_ground:
        case type_track_grass:
            return true;
        default:
            return false;
    }
}

bool is_town(ItemType type) {
    switch (type) {
        case type_street_0:
        case type_street_1_city:
        case type_street_2_city:
        case type_street_3_city:
        case type_street_4_city:
        case type_living_street:
            return true;
        default:
            return false;
    }
}

/** Whether there never is a level crossing */
bool is_motorway(ItemType type) { return type == type_highway_city || type == type_highway_land; }

/** Whether there are trains that somebody has to wait for. A disused line often still has its crossings on the map. */
bool has_trains(ItemType type) {
    switch (type) {
        case type_rail:
        case type_rail_light:
        case type_rail_narrow_gauge:
        case type_rail_preserved:
        case type_rail_subway:
            return true;
        default:
            return false;
    }
}

/** What the maps have near a way */
struct Nearby {
    struct Crossing {
        Point2i place;
        bool isOpen;
    };
    struct Camera {
        Point2i place;
        int limit;
        std::optional<int> direction;
    };
    struct Zone {
        PointList line;
        OpeningHours hours;
    };
    std::vector<Crossing> crossings;
    std::vector<Camera> cameras;
    std::vector<Point2i> schools;
    std::vector<Point2i> trafficSignals;
    std::vector<Zone> zones;
    std::vector<PointList> rails;
    std::vector<PointList> lightRails; /**< Some are like a railway, others are trams that the map doesn't tell */
    std::vector<PointList> streets;    /**< For the vehicle */
    std::vector<PointList> paths;      /**< All the other ones */
};

/** The way in small pieces, so that nobody has to read what is in the middle of a large bend */
std::vector<CoordRect> areas_around(const AlertWay &way) {
    std::vector<CoordRect> ret;
    std::size_t first = 0;
    for (std::size_t i = 1; i < way.line.size(); i++) {
        if (way.distances[i] - way.distances[first] < piece && i + 1 < way.line.size()) continue;
        CoordRect area = CoordRect::at(way.line[first]);
        for (std::size_t k = first; k <= i; k++) area.extend(way.line[k]);
        const int margin = static_cast<int>(std::ceil(max_school * mercator_scale(way.line[i].y)));
        area.left -= margin, area.bottom -= margin, area.right += margin, area.top += margin;
        ret.push_back(area);
        first = i;
    }
    return ret;
}

Nearby read(
    const std::vector<CoordRect> &areas, const MapCollection &maps, const VehicleProfile &profile,
    const AlertSettings &settings, const std::atomic<bool> *canceled) {
    Nearby ret;
    std::unordered_set<ItemRef, ItemRefHash> known;
    const std::vector<Map> active = maps.maps(MapUse::Display);
    for (const CoordRect &area : areas) {
        MapCursor cursor(active, {.area = area}, canceled);
        while (MapItem *item = cursor.next()) {
            const ItemType type = item->type();
            const bool isCrossing = type == type_poi_level_crossing, isRail = has_trains(type),
                       isSignal = type == type_traffic_signals;
            const std::optional<int> flags = type.defaultFlags();
            const bool isWanted = ((isCrossing || isRail || isSignal) && settings.levelCrossings) ||
                                  (type == type_tec_common && settings.speedCameras) ||
                                  (type == type_poi_school && settings.schools) ||
                                  (flags && (settings.levelCrossings || profile.road(type)));
            if (!isWanted || !known.insert(item->ref()).second) continue;
            const auto line = [&] {
                PointList points;
                std::ranges::copy(item->coords(), std::back_inserter(points));
                return points;
            };
            if (type.isPoint()) {
                const std::optional<Point2i> place = item->position();
                if (!place) continue;
                if (isCrossing)
                    ret.crossings.push_back({*place, item->text(attr_crossing_barrier) == QLatin1String("no")});
                else if (isSignal)
                    ret.trafficSignals.push_back(*place);
                else if (type == type_poi_school)
                    ret.schools.push_back(*place);
                else if (item->text(attr_camera_enforcement) != QLatin1String("traffic_signals"))
                    ret.cameras.push_back(
                        {*place, item->number(attr_maxspeed).value_or(0), item->number(attr_direction)});
            }
            else if (isRail) {
                /* nobody waits for a tram at barriers, and trains are rare on the tracks of a yard or factory */
                if (item->number(attr_rail_tram).value_or(0) || !item->text(attr_rail_service).isEmpty()) continue;
                (type == type_rail_light ? ret.lightRails : ret.rails).push_back(line());
            }
            else {
                const int street = item->number(attr_flags).value_or(*flags);
                if (!profile.road(type) || (!profile.allows(street, true) && !profile.allows(street, false))) {
                    if (settings.levelCrossings) ret.paths.push_back(line());
                    continue;
                }
                if (settings.schools && item->text(attr_street_hazard) == QLatin1String("school_zone"))
                    ret.zones.push_back({line(), OpeningHours::parse(item->text(attr_open_hours))});
                ret.streets.push_back(line());
            }
        }
    }
    return ret;
}

double distance_to(std::span<const Point2i> line, Point2i place) {
    const std::optional<ClosestPoint> closest = closest_point(line, place);
    return closest ? map_distance(projection_mg, closest->point, place) : INFINITY;
}

/**
 * @brief Whether the way goes through a level crossing, and not over it on a bridge or below it
 *
 * The street of the crossing has a point there. The line of the way can be a simplified one without it, then the drawn
 * street has it.
 */
bool leads_through(const AlertWay &way, double distance, Point2i crossing, const Nearby &nearby) {
    const AlertWay::Street *street = way.streetAt(distance);
    if (!street || (street->flags & AF_UNDERGROUND) || is_motorway(street->type)) return false;
    const auto hasPoint = [&](const PointList &line) {
        return std::ranges::any_of(
            line, [&](Point2i p) { return map_distance(projection_mg, p, crossing) <= same_point; });
    };
    if (hasPoint(way.line)) return true;
    const Point2i before = way.at(distance - beside_crossing), behind = way.at(distance + beside_crossing);
    bool isOfAnother = false;
    for (const std::vector<PointList> *lines : {&nearby.streets, &nearby.paths}) {
        for (const PointList &line : *lines) {
            if (!hasPoint(line)) continue;
            /* a street can end at the crossing, and another one goes on there */
            if (distance_to(line, before) <= on_street || distance_to(line, behind) <= on_street) return true;
            isOfAnother = true;
        }
    }
    return !isOfAnother;
}

/** Whether a light rail is a tram at a crossing, which nobody has to be told about: some of its track near it is in a
 * street, or there are traffic signals like at every other junction. */
bool is_tram(Point2i crossing, const Nearby &nearby) {
    const auto isWithin = [&](Point2i place, double distance) {
        return map_distance(projection_mg, place, crossing) <= distance;
    };
    if (std::ranges::any_of(nearby.trafficSignals, [&](Point2i signal) { return isWithin(signal, at_signals); }))
        return true;
    /* where it only crosses another street that is one or two steps for each of the tracks */
    constexpr double near = 60, step = 5;
    constexpr int in_street = 6;
    int count = 0;
    for (const PointList &rail : nearby.lightRails) {
        AlertWay track;
        track.add(rail, type_rail_light, 0, -1);
        for (double distance = 0; distance <= track.length(); distance += step) {
            const Point2i place = track.at(distance);
            if (!isWithin(place, near) || isWithin(place, 2 * step)) continue;
            const auto isHere = [&](const PointList &street) { return distance_to(street, place) <= on_street; };
            if (std::ranges::any_of(nearby.streets, isHere) && ++count >= in_street) return true;
        }
    }
    return false;
}

void add_crossings(const AlertWay &way, const Nearby &nearby, std::vector<AlertPlace> &places) {
    std::vector<AlertPlace> found;
    for (const Nearby::Crossing &crossing : nearby.crossings) {
        const std::optional<AlertWay::Spot> spot = way.closest(crossing.place);
        if (!spot || spot->beside > on_street) continue;
        const auto isAtRail = [&](const PointList &rail) { return distance_to(rail, crossing.place) <= on_rail; };
        if (std::ranges::none_of(nearby.rails, isAtRail) &&
            (std::ranges::none_of(nearby.lightRails, isAtRail) || is_tram(crossing.place, nearby)))
            continue;
        if (!leads_through(way, spot->distance, crossing.place, nearby)) continue;
        found.push_back(
            {.kind = AlertKind::LevelCrossing,
             .distance = spot->distance,
             .position = spot->point,
             .isOpen = crossing.isOpen});
    }
    std::ranges::sort(found, {}, &AlertPlace::distance);
    for (const AlertPlace &place : found) {
        if (!places.empty() && place.distance - places.back().distance < same_crossing) {
            /* one of them has barriers, so the others are only not known */
            places.back().isOpen = places.back().isOpen && place.isOpen;
            continue;
        }
        places.push_back(place);
    }
}

void add_cameras(const AlertWay &way, const Nearby &nearby, std::vector<AlertPlace> &places) {
    for (const Nearby::Camera &camera : nearby.cameras) {
        const std::optional<AlertWay::Spot> spot = way.closest(camera.place);
        if (!spot || spot->beside > max_camera) continue;
        if (camera.direction && angle_between(*camera.direction, way.directionAt(spot->distance)) > camera_angle)
            continue;
        const auto isCloser = [&](const PointList &street) {
            return distance_to(street, camera.place) < spot->beside - camera_margin;
        };
        if (std::ranges::any_of(nearby.streets, isCloser)) continue;
        places.push_back(
            {.kind = AlertKind::SpeedCamera,
             .distance = spot->distance,
             .position = spot->point,
             .speed = static_cast<double>(camera.limit)});
    }
}

/** The parts of the way that are in a school zone. A line of the map can go on where the driver turns off. */
void add_zones(const AlertWay &way, const Nearby &nearby, std::vector<AlertPlace> &places) {
    constexpr double step = 10;
    std::vector<AlertPlace> found;
    for (const Nearby::Zone &zone : nearby.zones) {
        std::optional<double> begin;
        for (double distance = 0; distance <= way.length() + step; distance += step) {
            /* a street that only crosses the way isn't beside it for so long */
            const bool isInside = distance <= way.length() && distance_to(zone.line, way.at(distance)) <= on_street;
            if (isInside && !begin) begin = distance;
            if (isInside || !begin) continue;
            const double length = (distance > way.length() ? way.length() : distance - step) - *begin;
            if (length >= 2 * step)
                found.push_back(
                    {.kind = AlertKind::School,
                     .distance = *begin,
                     .length = length,
                     .position = way.at(*begin),
                     .hours = zone.hours});
            begin.reset();
        }
    }
    /* a zone often has several streets, and the drawn ones also end at the borders of the tiles */
    std::ranges::sort(found, {}, &AlertPlace::distance);
    std::optional<std::size_t> last;
    for (AlertPlace &place : found) {
        if (last) {
            AlertPlace &before = places[*last];
            if (place.distance - before.distance - before.length <= 2 * step && place.hours == before.hours) {
                before.length = std::max(before.length, place.distance + place.length - before.distance);
                continue;
            }
        }
        last = places.size();
        places.push_back(std::move(place));
    }
}

void add_schools(const AlertWay &way, const Nearby &nearby, std::vector<AlertPlace> &places) {
    std::vector<AlertPlace> found;
    for (const Point2i school : nearby.schools) {
        const std::optional<AlertWay::Spot> spot = way.closest(school);
        if (!spot || spot->beside > max_school) continue;
        const AlertWay::Street *street = way.streetAt(spot->distance);
        if (!street || street->limit > low_limit || (street->limit <= 0 && !is_town(street->type))) continue;
        found.push_back({.kind = AlertKind::School, .distance = spot->distance, .position = spot->point});
    }
    std::ranges::sort(found, {}, &AlertPlace::distance);
    std::optional<double> last;
    for (const AlertPlace &place : found) {
        if (last && place.distance - *last < same_school) continue;
        last = place.distance;
        places.push_back(place);
    }
}

}  // namespace

AlertWay alert_way(const RouteResult &route, const RouteProgress &progress, double reach) {
    AlertWay ret{.route = route.number};
    if (progress.turnAround || progress.segment >= route.segments.size()) return ret;
    const auto to_mg = [&](Point2i p) {
        return route.pro == projection_mg ? p : convert_projection(p, route.pro, projection_mg);
    };
    const int leg = route.segments[progress.segment].legIndex;
    PointList line;
    for (std::size_t i = progress.segment; i < route.segments.size(); i++) {
        const RouteSegment &segment = route.segments[i];
        if (segment.legIndex != leg) break;
        if (ret.length() >= reach) {
            ret.goesOn = true;
            break;
        }
        const bool isFirst = i == progress.segment;
        line.clear();
        if (isFirst) line.push_back(to_mg(progress.position));
        for (std::size_t p = isFirst ? progress.point + 1 : 0; p < segment.coords.size(); p++)
            line.push_back(to_mg(segment.coords[p]));
        ret.add(line, segment.item.type, segment.flags, segment.speedLimit);
    }
    /* the lengths of the streets are rounded, so the place of the maneuver is better than its distance */
    constexpr double error = 100;
    const int driven = route.totalDistance - progress.remainingDistance;
    for (const RouteManeuver *maneuver : route.maneuversAhead(progress, 100)) {
        const double distance = maneuver->distanceTo - driven;
        if (distance - error > ret.length()) break;
        if (const auto spot = ret.closest(to_mg(maneuver->position), distance - error, distance + error))
            ret.turns.push_back(spot->distance);
        if (maneuver->lengthInside > 0) ret.turns.push_back(distance + maneuver->lengthInside);
    }
    return ret;
}

AlertWay alert_way(
    const MapCollection &maps, const VehicleProfile &profile, const OnlyWay::Street &street, double reach,
    const std::atomic<bool> *canceled) {
    AlertWay ret;
    const Map map = find_map(maps.all(), street.item.map);
    if (!map || street.line.size() < 2) return ret;
    ret.add(street.line, street.item.type, street.flags, street.limit, street.item);
    OnlyWay::Street last = street;
    /* a road can lead back to itself */
    for (int i = 0; i < 1000 && !(canceled && *canceled); i++) {
        if (ret.length() >= reach) {
            ret.goesOn = true;
            break;
        }
        std::vector<OnlyWay::Street> next = streets_after(map, profile, last);
        std::erase_if(next, [&](const OnlyWay::Street &other) {
            return !profile.allows(other.flags, other.direction > 0) ||
                   (is_minor(other.item.type) && !is_minor(last.item.type));
        });
        if (next.size() != 1) break;
        last = std::move(next.front());
        ret.add(last.line, last.item.type, last.flags, last.limit, last.item);
    }
    return ret;
}

std::vector<AlertPlace> find_alert_places(
    const AlertWay &way, const MapCollection &maps, const VehicleProfile &profile, const AlertSettings &settings,
    const std::atomic<bool> *canceled) {
    std::vector<AlertPlace> ret;
    if (settings.levelCrossings || settings.schools || settings.speedCameras) {
        const Nearby nearby = read(areas_around(way), maps, profile, settings, canceled);
        add_crossings(way, nearby, ret);
        add_cameras(way, nearby, ret);
        if (nearby.zones.empty())
            add_schools(way, nearby, ret);
        else
            add_zones(way, nearby, ret);
    }
    if (settings.sharpBends) std::ranges::move(find_sharp_bends(way), std::back_inserter(ret));
    std::ranges::sort(ret, {}, &AlertPlace::distance);
    return ret;
}
