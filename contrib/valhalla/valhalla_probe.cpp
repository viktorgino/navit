#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include <QCoreApplication>
#include <QElapsedTimer>

#include <google/protobuf/repeated_field.h>
#include <valhalla/config.h>
#include <valhalla/midgard/encoded.h>
#include <valhalla/midgard/pointll.h>
#include <valhalla/proto/api.pb.h>
#include <valhalla/tyr/actor.h>

#ifdef _WIN32
#include <windows.h>

#include <psapi.h>
#endif

#include "core/geometry.h"
#include "core/map_set.h"
#include "core/plugin_registry.h"
#include "core/route.h"
#include "core/street_flags.h"

/* For decision G3: is everything that a RouteResult needs in the result of Valhalla, and can its streets be found
 * again in the map that is drawn? Not part of Navit, see README.md. */

namespace {

struct Memory {
    double resident = 0, peak = 0, allocated = 0; /**< In MB */

    static Memory now() {
#ifdef _WIN32
        PROCESS_MEMORY_COUNTERS_EX counters{};
        GetProcessMemoryInfo(
            GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&counters), sizeof(counters));
        return {counters.WorkingSetSize / 1e6, counters.PeakWorkingSetSize / 1e6, counters.PrivateUsage / 1e6};
#else
        return {};
#endif
    }
};

/** The type that decides how Navit draws and announces a street */
ItemType item_type(const valhalla::TripLeg::Edge &edge) {
    using Leg = valhalla::TripLeg;
    if (edge.use() == Leg::kFerryUse || edge.use() == Leg::kRailFerryUse) return type_ferry;
    if (edge.use() == Leg::kRampUse) return type_ramp;
    const bool town = edge.is_urban();
    switch (edge.road_class()) {
        case valhalla::kMotorway:
            return town ? type_highway_city : type_highway_land;
        case valhalla::kTrunk:
            return type_street_n_lanes;
        case valhalla::kPrimary:
            return town ? type_street_4_city : type_street_4_land;
        case valhalla::kSecondary:
            return town ? type_street_3_city : type_street_3_land;
        case valhalla::kTertiary:
            return town ? type_street_2_city : type_street_2_land;
        case valhalla::kServiceOther:
            return type_street_service;
        default:
            return type_street_1_city;
    }
}

int flags(const valhalla::TripLeg::Edge &edge) {
    int ret = AF_CAR;
    if (edge.traversability() != valhalla::TripLeg::kBoth) ret |= AF_ONEWAY;
    if (edge.roundabout()) ret |= AF_ROUNDABOUT;
    if (edge.toll()) ret |= AF_TOLL;
    if (edge.unpaved()) ret |= AF_UNPAVED;
    if (edge.tunnel()) ret |= AF_UNDERGROUND;
    if (edge.speed_limit()) ret |= AF_SPEED_LIMIT;
    return ret;
}

/** One segment for each edge. The ItemRef stays empty, because there is no item: this is what RoadRef is for. */
RouteResult convert(const valhalla::Trip &trip) {
    RouteResult ret;
    ret.status = RouteStatus::Done;
    int legIndex = 0;
    for (const valhalla::TripLeg &leg : trip.routes(0).legs()) {
        PointList shape;
        for (const valhalla::midgard::PointLL &p :
             valhalla::midgard::decode<std::vector<valhalla::midgard::PointLL>>(leg.shape()))
            shape.push_back(from_geo(projection_mg, {.lat = p.lat(), .lng = p.lng()}).value_or(Point2i{}));
        for (int i = 0; i + 1 < leg.node_size(); i++) {
            const valhalla::TripLeg::Edge &edge = leg.node(i).edge();
            RouteSegment segment;
            segment.item.type = item_type(edge);
            segment.coords.assign(shape.begin() + edge.begin_shape_index(), shape.begin() + edge.end_shape_index() + 1);
            segment.length = static_cast<int>(std::lround(edge.length_km() * 1000));
            /* Valhalla counts the time for a turn to the edge after it, so this is the turn into this segment and the
             * drive to its end. The time to a maneuver doesn't have the wait at its junction yet. */
            segment.duration = static_cast<int>(std::lround(
                (leg.node(i + 1).cost().elapsed_cost().seconds() - leg.node(i).cost().elapsed_cost().seconds()) * 10));
            segment.speed = static_cast<int>(std::lround(edge.speed()));
            segment.speedLimit =
                edge.speed_limit() && edge.speed_limit() < 255 ? static_cast<int>(edge.speed_limit()) : -1;
            segment.flags = flags(edge);
            segment.direction = edge.forward() ? 1 : -1;
            segment.legIndex = legIndex;
            ret.segments.push_back(std::move(segment));
        }
        legIndex++;
    }
    ret.finalize();
    return ret;
}

/** What Navit doesn't know today */
void print_extras(const valhalla::Trip &trip) {
    double length = 0, named = 0, limit = 0, lanes = 0;
    int edges = 0, turn_lanes = 0, active_lanes = 0, signs = 0, exits = 0;
    std::string examples;
    for (const valhalla::TripLeg &leg : trip.routes(0).legs()) {
        for (const valhalla::TripLeg::Node &node : leg.node()) {
            if (!node.has_edge()) continue;
            const valhalla::TripLeg::Edge &edge = node.edge();
            edges++;
            length += edge.length_km();
            if (edge.name_size()) named += edge.length_km();
            if (edge.speed_limit()) limit += edge.length_km();
            if (edge.lane_count() > 1) lanes += edge.length_km();
            if (edge.turn_lanes_size()) turn_lanes++;
            if (std::ranges::any_of(
                    edge.turn_lanes(), [](const auto &l) { return l.state() == valhalla::TurnLane::kActive; }))
                active_lanes++;
            const valhalla::TripSign &sign = edge.sign();
            if (sign.exit_toward_locations_size() || sign.guide_toward_locations_size()) {
                if (signs++ < 3) {
                    examples += " [";
                    for (const auto &e : sign.exit_numbers()) examples += "exit " + e.text() + " ";
                    for (const auto &e : sign.exit_onto_streets()) examples += e.text() + " ";
                    for (const auto &e : sign.exit_toward_locations()) examples += e.text() + ", ";
                    for (const auto &e : sign.guide_toward_locations()) examples += e.text() + ", ";
                    examples += "]";
                }
            }
            if (sign.exit_numbers_size()) exits++;
        }
    }
    std::printf(
        "%d edges, of the length: %.0f %% with a name, %.0f %% with a speed limit, %.0f %% with more than one lane\n"
        "%d edges with turn lanes, %d of them know the right one; %d with a signpost, %d with an exit number:%s\n",
        edges, 100 * named / length, 100 * limit / length, 100 * lanes / length, turn_lanes, active_lanes, signs, exits,
        examples.c_str());
}

/** Look for each edge in the map: by the id of the way in OpenStreetMap, and by its place */
void find_in_map(const valhalla::Trip &trip, const RouteResult &route, const std::vector<Map> &maps) {
    constexpr int around = 20;
    double length = 0, by_id = 0, by_place = 0, wrong = 0, neither = 0;
    std::size_t index = 0;
    QElapsedTimer timer;
    timer.start();
    for (const valhalla::TripLeg &leg : trip.routes(0).legs()) {
        for (int i = 0; i + 1 < leg.node_size(); i++) {
            const RouteSegment &segment = route.segments[index++];
            const auto way = static_cast<long long>(leg.node(i).edge().way_id());
            const std::size_t half = segment.coords.size() / 2;
            const Point2i a = segment.coords[half ? half - 1 : 0], b = segment.coords[half];
            const Point2i middle{a.x + (b.x - a.x) / 2, a.y + (b.y - a.y) / 2};
            MapCursor cursor(
                maps, {.area = CoordRect{middle.x - around, middle.y - around, middle.x + around, middle.y + around}});
            bool has_id = false, closest_has_id = false;
            int closest = around * around;
            bool found = false;
            while (MapItem *item = cursor.next()) {
                if (!item->type().isStreet()) continue;
                const std::optional<ClosestPoint> point = closest_point(item->coords(), middle);
                if (!point || point->distance_squared > around * around) continue;
                bool same = false;
                item->forEach(attr_osm_wayid, [&](const Attribute &attribute) {
                    const auto *id = std::get_if<long long>(&attribute.value);
                    same |= id && *id == way;
                });
                has_id |= same;
                if (point->distance_squared <= closest) {
                    closest = point->distance_squared;
                    closest_has_id = same;
                    found = true;
                }
            }
            length += segment.length;
            if (has_id) by_id += segment.length;
            if (found) by_place += segment.length;
            if (found && has_id && !closest_has_id) wrong += segment.length;
            if (!found && !has_id) neither += segment.length;
        }
    }
    std::printf(
        "Found in the map, of the length: %.2f %% by the OSM id, %.2f %% by the place (%.2f %% is another street than "
        "the "
        "one with the id), %.2f %% not at all; %.0f ms for %zu edges\n",
        100 * by_id / length, 100 * by_place / length, 100 * wrong / length, 100 * neither / length,
        timer.nsecsElapsed() / 1e6, route.segments.size());
}

}  // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    std::vector<const char *> requests;
    PluginRegistry::instance().add("map_binfile");
    std::vector<Map> maps;
    for (int i = 2; i < argc; i++) {
        if (argv[i][0] == '{') {
            requests.push_back(argv[i]);
            continue;
        }
        Map map = Map::open({.type = "binfile", .path = QString::fromLocal8Bit(argv[i])});
        if (!map) {
            std::fprintf(stderr, "Can't open the map %s\n", argv[i]);
            return 2;
        }
        maps.push_back(std::move(map));
    }
    if (requests.empty()) {
        std::fprintf(stderr, "valhalla_probe <valhalla.json> <request as json>... [map.bin]...\n");
        return 2;
    }
    try {
        const Memory idle = Memory::now();
        valhalla::tyr::actor_t actor(valhalla::config(argv[1]), false);
        valhalla::Api api;
        QElapsedTimer timer;
        /* All of them in this process, as in a program that keeps running: only the first one is a cold start */
        for (const char *request : requests) {
            api.Clear();
            timer.start();
            const std::string json = actor.route(request, nullptr, &api);
            const double ms = timer.nsecsElapsed() / 1e6;
            actor.cleanup();
            const Memory memory = Memory::now();
            std::printf(
                "route: %.1f ms; above idle: %.1f MB resident now, %.1f MB at most, %.1f MB allocated\n", ms,
                memory.resident - idle.resident, memory.peak - idle.resident, memory.allocated - idle.allocated);
            std::fflush(stdout);
        }

        /* The rest is about the last one */
        timer.start();
        const RouteResult route = convert(api.trip());
        std::printf(
            "RouteResult: %zu segments, %.1f km, %.1f min, %.2f ms to convert\n", route.segments.size(),
            route.totalDistance / 1000.0, route.totalTime / 600.0, timer.nsecsElapsed() / 1e6);
        if (route.totalDistance <= 0) return 0; /* start and destination are the same place */
        print_extras(api.trip());
        if (!maps.empty()) find_in_map(api.trip(), route, maps);
    } catch (const std::exception &error) {
        /* no route, a wrong request or a missing file */
        std::fflush(stdout);
        std::fprintf(stderr, "Valhalla: %s\n", error.what());
        return 1;
    }
}
