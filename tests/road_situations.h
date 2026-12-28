#pragma once

#include <cmath>
#include <initializer_list>
#include <memory>
#include <numbers>
#include <optional>
#include <random>
#include <utility>
#include <vector>

#include "core/coordinates.h"
#include "core/geometry.h"
#include "core/map_set.h"
#include "core/street_flags.h"
#include "road_drive.h"
#include "street_network.h"

/** @brief Invented streets where it is hard to tell on which one a vehicle is, and a way through them */
struct RoadSituation {
    /** In meters to the east and the north of 48 N 11 E */
    struct Place {
        double east, north;
    };

    const char *name;
    std::shared_ptr<StreetNetwork> streets = std::make_shared<StreetNetwork>();
    DrivenWay way;
    /** Where the driver told Navit to go. If it isn't where he drives the route is left, see #leaves. */
    std::optional<Point2i> destination;
    std::optional<double> leaves; /**< In meters from the start */
    std::vector<RoadDrive::Stop> stops;

    MapCollection maps() const { return MapCollection({Map(streets, {})}); }

    static Point2i at(Place place) {
        const Point2i origin = *from_geo(projection_mg, {48, 11});
        static const double unit = map_distance(projection_mg, origin, {origin.x + 10000, origin.y}) / 10000;
        return {
            origin.x + static_cast<int>(std::lround(place.east / unit)),
            origin.y + static_cast<int>(std::lround(place.north / unit))};
    }
    int add(ItemType type, const std::vector<Place> &line, int flags = 0) {
        StreetNetwork::Street street{.type = type, .flags = AF_ALL | flags};
        for (const Place &place : line) street.coords.push_back(at(place));
        return streets->add(std::move(street));
    }
    struct Part {
        int street;
        int direction = 1;
    };
    void drive(std::initializer_list<Part> parts) {
        for (const Part &part : parts) {
            const StreetNetwork::Street &street = streets->streets()[part.street];
            PointList line = street.coords;
            if (part.direction < 0) std::ranges::reverse(line);
            way.add(
                {.item = {.type = street.type, .id_lo = part.street, .map = streets->id()},
                 .direction = part.direction,
                 .line = line,
                 .speed = DrivenWay::usualSpeed(street.type)});
        }
    }
    /** Where the map has nothing */
    void driveBesideTheStreets(const std::vector<Place> &places, double speed) {
        PointList line;
        for (const Place &place : places) line.push_back(at(place));
        way.add({.item = {}, .line = line, .speed = speed});
    }
    /** The rest of the way isn't on the route */
    void leaveTheRoute() { leaves = way.length(); }

    /** @brief Everything that the matching has to know */
    static std::vector<RoadSituation> all() {
        std::vector<RoadSituation> ret;
        for (const bool isMain : {true, false}) ret.push_back(besideAServiceRoad(isMain));
        ret.push_back(motorwayExit("motorway, straight on at an exit", false, false));
        ret.push_back(motorwayExit("motorway, taking an exit", true, true));
        ret.push_back(motorwayExit("missed exit", true, false));
        ret.push_back(motorwayExit("wrong exit", false, true));
        ret.push_back(motorwayEntry());
        for (const bool isMotorway : {false, true}) ret.push_back(motorwayAboveAStreet(isMotorway));
        ret.push_back(bridge(90));
        ret.push_back(bridge(20));
        ret.push_back(carriageways());
        for (unsigned seed = 1; seed <= 4; seed++) ret.push_back(town(seed));
        ret.push_back(crossing("wrong turn at a crossing", 90, true));
        ret.push_back(crossing("straight on instead of a turn", 90, false));
        ret.push_back(crossing("wrong way at a fork", 25, true));
        for (const double radius : {12, 30}) ret.push_back(roundabout(radius));
        ret.push_back(uTurn());
        ret.push_back(carPark());
        ret.push_back(deadEnd());
        ret.push_back(edgeOfTheMap());
        ret.push_back(ferry());
        ret.push_back(trafficJam());
        return ret;
    }

    static RoadSituation besideAServiceRoad(bool isMain) {
        RoadSituation ret{.name = isMain ? "road beside a service road" : "service road beside a road"};
        const double links[] = {0, 300, 700, 1200, 1700, 2100};
        std::vector<int> main, service, across;
        for (int i = 0; i < 5; i++) {
            main.push_back(ret.add(type_street_4_city, {{0, links[i]}, {0, links[i + 1]}}));
            if (i > 0) across.push_back(ret.add(type_street_service, {{0, links[i]}, {14, links[i] + 6}}));
            if (i > 0 && i < 4) {
                service.push_back(ret.add(type_street_service, {{14, links[i] + 6}, {14, links[i + 1] + 6}}));
            }
        }
        if (isMain) {
            for (const int street : main) ret.drive({{street}});
            ret.destination = at({0, 2050});
        }
        else {
            ret.drive({{main[0]}, {across[0]}, {service[0]}, {service[1]}, {service[2]}, {across[3], -1}, {main[4]}});
        }
        return ret;
    }

    /** Most of the time slower than a receiver needs for the direction */
    static RoadSituation trafficJam() {
        RoadSituation ret = besideAServiceRoad(true);
        ret.name = "traffic jam beside a service road";
        DrivenWay slow;
        for (DrivenWay::Street street : ret.way.streets()) {
            street.speed = 8;
            slow.add(std::move(street));
        }
        ret.way = std::move(slow);
        for (int i = 0; i < 12; i++) ret.stops.push_back({150. + 170 * i, 10. + 5 * (i % 3)});
        return ret;
    }

    /** The carriageways of a motorway with an exit to a street after 1000 m, like the ones for 110 km/h */
    static RoadSituation motorwayExit(const char *name, bool isRouteLeaving, bool isLeaving) {
        RoadSituation ret{.name = name};
        const int before = ret.add(type_highway_land, {{0, 0}, {0, 1000}}, AF_ONEWAY);
        const int after = ret.add(type_highway_land, {{0, 1000}, {0, 3500}}, AF_ONEWAY);
        ret.add(type_highway_land, {{-20, 3500}, {-20, 0}}, AF_ONEWAY);
        const int ramp = ret.add(
            type_ramp, {{0, 1000}, {4, 1080}, {12, 1170}, {25, 1270}, {50, 1380}, {95, 1480}, {150, 1540}}, AF_ONEWAY);
        const int street = ret.add(type_street_4_land, {{150, 1540}, {900, 1500}});
        ret.add(type_street_4_land, {{150, 1540}, {60, 1545}, {-60, 1550}, {-600, 1550}});
        /* the route has to find a way back */
        ret.add(type_street_4_land, {{0, 3500}, {900, 3500}, {900, 1500}});
        ret.drive({{before}});
        ret.destination = isRouteLeaving ? at({800, 1505}) : at({0, 3400});
        if (isRouteLeaving != isLeaving) ret.leaveTheRoute();
        if (isLeaving)
            ret.drive({{ramp}, {street}});
        else
            ret.drive({{after}});
        return ret;
    }

    static RoadSituation motorwayEntry() {
        RoadSituation ret{.name = "motorway, entering it"};
        const int street = ret.add(type_street_4_land, {{600, 20}, {200, 0}});
        ret.add(type_street_4_land, {{200, 0}, {60, 0}, {-300, 0}});
        const int ramp =
            ret.add(type_ramp, {{200, 0}, {130, 30}, {80, 100}, {45, 210}, {24, 320}, {10, 430}, {0, 560}}, AF_ONEWAY);
        ret.add(type_highway_land, {{0, -500}, {0, 560}}, AF_ONEWAY);
        const int motorway = ret.add(type_highway_land, {{0, 560}, {0, 2500}}, AF_ONEWAY);
        ret.add(type_highway_land, {{-20, 2500}, {-20, -500}}, AF_ONEWAY);
        ret.drive({{street}, {ramp}, {motorway}});
        ret.destination = at({0, 2400});
        return ret;
    }

    /** It goes on above the same street for 800 m, its carriageways are 6 m beside the middle of the street */
    static RoadSituation motorwayAboveAStreet(bool isMotorway) {
        RoadSituation ret{.name = isMotorway ? "motorway above a street" : "street below a motorway"};
        const int north = ret.add(type_highway_land, {{6, -900}, {6, -100}, {6, 1000}, {6, 2200}}, AF_ONEWAY);
        ret.add(type_highway_land, {{-6, 2200}, {-6, 1000}, {-6, -100}, {-6, -900}}, AF_ONEWAY);
        const int first = ret.add(type_street_3_city, {{-400, -300}, {-60, -40}, {0, 40}, {0, 400}});
        const int second = ret.add(type_street_3_city, {{0, 400}, {0, 820}, {60, 920}, {500, 1200}});
        ret.add(type_street_1_city, {{0, 400}, {250, 400}});
        if (isMotorway)
            ret.drive({{north}});
        else
            ret.drive({{first}, {second}});
        ret.destination = isMotorway ? at({6, 2100}) : at({450, 1168});
        return ret;
    }

    /** A motorway over a street without a connection */
    static RoadSituation bridge(double angle) {
        RoadSituation ret{
            .name = angle > 45 ? "street crosses a motorway" : "street crosses a motorway at a small angle"};
        const double a = angle * std::numbers::pi / 180;
        ret.add(type_highway_land, {{0, -1000}, {0, 1000}}, AF_ONEWAY);
        ret.add(type_highway_land, {{-18, 1000}, {-18, -1000}}, AF_ONEWAY);
        const int street = ret.add(
            type_street_3_land, {{-600 * std::sin(a), -600 * std::cos(a)}, {600 * std::sin(a), 600 * std::cos(a)}});
        ret.drive({{street}});
        ret.destination = at({580 * std::sin(a), 580 * std::cos(a)});
        return ret;
    }

    /** They are 9 m apart, with crossings where one could change to the other one */
    static RoadSituation carriageways() {
        RoadSituation ret{.name = "both carriageways"};
        for (int i = 0; i < 4; i++) {
            const double from = i * 400, to = from + 400;
            const int there = ret.add(type_street_4_city, {{0, from}, {0, to}}, AF_ONEWAY);
            ret.add(type_street_4_city, {{-9, to}, {-9, from}}, AF_ONEWAY);
            if (i > 0) {
                ret.add(type_street_1_city, {{0, from}, {-9, from}});
                ret.add(type_street_1_city, {{0, from}, {200, from}});
            }
            ret.drive({{there}});
        }
        ret.stops = {{398, 20}, {1195, 30}};
        ret.destination = at({0, 1550});
        return ret;
    }

    /** Crossings every 45 m, streets of any angle, some of them one-way. The way turns at every third one. */
    static RoadSituation town(unsigned seed) {
        RoadSituation ret{.name = "narrow streets of a town"};
        std::mt19937 random(seed);
        constexpr int size = 14;
        std::vector<Place> nodes;
        const auto shift = [&] { return static_cast<int>(random() % 17) - 8.; };
        for (int y = 0; y < size; y++) {
            for (int x = 0; x < size; x++) nodes.push_back({x * 45 + shift(), y * 45 + shift()});
        }
        std::vector<std::vector<Part>> from(nodes.size());
        const auto connect = [&](int a, int b) {
            const int oneway = random() % 6 ? 0 : AF_ONEWAY;
            const int street = ret.add(type_street_1_city, {nodes[a], nodes[b]}, oneway);
            from[a].push_back({street, 1});
            if (!oneway) from[b].push_back({street, -1});
        };
        for (int i = 0; i < size * size; i++) {
            if (i % size + 1 < size) connect(i, i + 1);
            if (i + size < size * size) connect(i, i + size);
        }
        const auto endOf = [&](const Part &part) {
            const PointList &line = ret.streets->streets()[part.street].coords;
            const Point2i end = part.direction > 0 ? line.back() : line.front();
            for (std::size_t i = 0; i < nodes.size(); i++) {
                if (at(nodes[i]) == end) return static_cast<int>(i);
            }
            return -1;
        };
        int node = size * (size / 2) + size / 2, last = -1;
        for (int i = 0; i < 30; i++) {
            std::vector<Part> next;
            for (const Part &part : from[node]) {
                if (part.street != last) next.push_back(part);
            }
            if (next.empty()) break;
            const Part part = next[random() % next.size()];
            ret.drive({part});
            last = part.street;
            node = endOf(part);
        }
        ret.stops = {{ret.way.length() / 2, 15}};
        return ret;
    }

    static RoadSituation crossing(const char *name, double angle, bool isTurning) {
        RoadSituation ret{.name = name};
        const double a = angle * std::numbers::pi / 180;
        const Place side{700 * std::sin(a), 600 + 700 * std::cos(a)};
        const int before = ret.add(type_street_3_city, {{0, 0}, {0, 600}});
        const int after = ret.add(type_street_3_city, {{0, 600}, {0, 1300}});
        const int turn = ret.add(type_street_3_city, {{0, 600}, side});
        ret.add(type_street_2_city, {{0, 1300}, side});
        ret.drive({{before}});
        ret.leaveTheRoute();
        ret.drive({{isTurning ? turn : after}});
        ret.destination = isTurning ? at({0, 1200}) : at({600 * std::sin(a), 600 + 600 * std::cos(a)});
        return ret;
    }

    /** The third exit of a roundabout with four, with traffic on the right side */
    static RoadSituation roundabout(double radius) {
        RoadSituation ret{.name = radius > 20 ? "large roundabout" : "small roundabout"};
        const auto on = [&](double degrees) {
            const double a = degrees * std::numbers::pi / 180;
            return Place{radius * std::cos(a), radius * std::sin(a)};
        };
        std::vector<int> parts, arms;
        for (int i = 0; i < 4; i++) {
            std::vector<Place> line;
            for (int j = 0; j <= 6; j++) line.push_back(on(i * 90 + j * 15));
            parts.push_back(ret.add(type_street_3_city, line, AF_ONEWAY | AF_ROUNDABOUT));
            const double a = i * std::numbers::pi / 2;
            arms.push_back(ret.add(type_street_3_city, {on(i * 90), {500 * std::cos(a), 500 * std::sin(a)}}));
        }
        /* from the south over the east and the north to the west */
        ret.drive({{arms[3], -1}, {parts[3]}, {parts[0]}, {parts[1]}, {arms[2]}});
        ret.destination = at({-450, 0});
        return ret;
    }

    static RoadSituation uTurn() {
        RoadSituation ret{.name = "turning around"};
        const int first = ret.add(type_street_3_city, {{0, 0}, {0, 500}});
        ret.add(type_street_1_city, {{0, 500}, {300, 500}});
        /* he turns in the middle of the street, so it is cut there only for this test */
        const int second = ret.add(type_street_3_city, {{0, 500}, {0, 900}});
        ret.add(type_street_3_city, {{0, 900}, {0, 1600}});
        ret.drive({{first}, {second}});
        ret.leaveTheRoute();
        ret.drive({{second, -1}, {first, -1}});
        ret.destination = at({0, 1550});
        return ret;
    }

    /** It is between two streets, and the map doesn't have it */
    static RoadSituation carPark() {
        RoadSituation ret{.name = "car park"};
        const int before = ret.add(type_street_3_city, {{0, 0}, {0, 400}});
        const int after = ret.add(type_street_3_city, {{0, 400}, {0, 900}});
        ret.add(type_street_1_city, {{0, 400}, {300, 400}});
        ret.drive({{before}});
        ret.driveBesideTheStreets(
            {{0, 400},
             {-40, 402},
             {-60, 440},
             {-60, 520},
             {-85, 520},
             {-85, 440},
             {-110, 440},
             {-110, 520},
             {-60, 545},
             {0, 550}},
            12);
        /* the way back to the street */
        ret.way.add(
            {.item = {.type = type_street_3_city, .id_lo = after, .map = ret.streets->id()},
             .line = {at({0, 550}), at({0, 900})},
             .speed = 48});
        return ret;
    }

    /** A road goes on beside it */
    static RoadSituation deadEnd() {
        RoadSituation ret{.name = "dead end"};
        const int road = ret.add(type_street_3_city, {{0, 0}, {0, 400}});
        const int on = ret.add(type_street_3_city, {{0, 400}, {0, 900}});
        const int close = ret.add(type_street_1_city, {{0, 400}, {60, 410}, {80, 480}, {75, 620}});
        ret.add(type_street_1_city, {{0, 900}, {120, 900}, {110, 640}});
        ret.drive({{road}, {close}, {close, -1}, {on}});
        ret.stops = {{400 + 60 + 72 + 138, 20}};
        return ret;
    }

    static RoadSituation edgeOfTheMap() {
        RoadSituation ret{.name = "edge of the map"};
        const int road = ret.add(type_street_4_land, {{0, 0}, {0, 700}});
        ret.add(type_street_1_land, {{0, 700}, {-400, 650}});
        ret.drive({{road}});
        ret.driveBesideTheStreets({{0, 700}, {50, 1200}, {100, 2200}}, 80);
        return ret;
    }

    static RoadSituation ferry() {
        RoadSituation ret{.name = "ferry"};
        const int road = ret.add(type_street_3_land, {{0, 0}, {0, 500}});
        const int ferry = ret.add(type_ferry, {{0, 500}, {40, 700}, {60, 1300}, {0, 1600}});
        const int on = ret.add(type_street_3_land, {{0, 1600}, {0, 2300}});
        ret.add(type_street_2_land, {{0, 500}, {600, 520}});
        ret.drive({{road}, {ferry}, {on}});
        ret.stops = {{496, 60}};
        ret.destination = at({0, 2250});
        return ret;
    }
};
