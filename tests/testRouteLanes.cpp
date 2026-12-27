#include <QTest>

#include <cstdlib>
#include <vector>

#include "core/maneuver.h"
#include "core/route.h"
#include "core/route_lanes.h"
#include "drawn_route.h"
#include "lane_text.h"

using namespace DrawnRoute;

/** The lanes that the driver needs on a route that is written by hand */
class TestRouteLanes : public QObject {
    Q_OBJECT

    static constexpr ItemType road = type_street_3_city, side = type_street_1_city;
    static const StreetNames high, station;

    static void addSides() {
        QTest::addColumn<bool>("left");
        QTest::newRow("left-hand traffic") << true;
        QTest::newRow("right-hand traffic") << false;
    }

    static RouteLanes lanes(const Drawing &d, std::size_t segment, const QByteArray &text) {
        RouteLanes ret{.segment = segment, .lanes = {}};
        for (const LaneArrows arrows : LaneText::parse(text))
            ret.lanes.push_back({.arrows = d.left ? arrows : LaneText::mirror(arrows)});
        if (!d.left) std::ranges::reverse(ret.lanes);
        return ret;
    }

    /** @return Like "0: *L|T", all of it as it is with left-hand traffic */
    static QByteArrayList find(const Drawing &d, RouteResult route, const std::vector<RouteLanes> &known) {
        route.lanes = known;
        route.maneuvers = find_maneuvers(route);
        QByteArrayList ret;
        for (RouteLanes found : find_route_lanes(route)) {
            if (!d.left) std::ranges::reverse(found.lanes);
            for (Lane &lane : found.lanes) lane.arrows = d.left ? lane.arrows : LaneText::mirror(lane.arrows);
            ret << QByteArray::number(static_cast<int>(found.segment)) + ": " + LaneText::of(found.lanes);
        }
        return ret;
    }

   private slots:
    void nothingKnown() {
        QVERIFY(find_route_lanes({}).empty());
        const Drawing d{true};
        QCOMPARE(
            find(d, route({street(road, high, d.line({{0, 0}, {0, 300}}))}), {lanes(d, 0, "L|T")}), QByteArrayList());
    }

    void motorwaySplit_data() { addSides(); }
    void motorwaySplit() {
        QFETCH(bool, left);
        const Drawing d{left};
        const ItemType motorway = type_highway_land;
        const auto way = [&](double x, int other) {
            return route(
                {street(
                     motorway, {.systematic = "M4"}, d.line({{0, -2000}, {0, 0}}), {d.branch(motorway, other, true)},
                     AF_ONEWAY),
                 street(motorway, {.systematic = "M48"}, d.line({{0, 0}, {x, 900}}), {}, AF_ONEWAY)});
        };
        QCOMPARE(find(d, way(-150, 9), {lanes(d, 0, "sl|sl;sr|sr")}), QByteArrayList{"0: *sl|*sl;sr|sr"});
        QCOMPARE(find(d, way(150, 351), {lanes(d, 0, "sl|sl;sr|sr")}), QByteArrayList{"0: sl|*sl;sr|*sr"});
        /* contradictory */
        QCOMPARE(find(d, way(-150, 9), {lanes(d, 0, "sr|sl;sr|sl")}), QByteArrayList());
    }

    /** With two lanes for it, and for who stays on the motorway */
    void motorwayExit_data() { addSides(); }
    void motorwayExit() {
        QFETCH(bool, left);
        const Drawing d{left};
        const ItemType motorway = type_highway_land;
        const StreetNames m4{.systematic = "M4"};
        const RouteSegment before = street(motorway, m4, d.line({{0, -2000}, {0, 0}}), {}, AF_ONEWAY);
        const RouteLanes known = lanes(d, 0, "sl|sl;T|T|T");

        RouteResult way = route({before, street(type_ramp, {}, d.line({{0, 0}, {-40, 400}}), {}, AF_ONEWAY)});
        way.segments[0].branches = {d.branch(motorway, 0, true)};
        QCOMPARE(find(d, way, {known}), QByteArrayList{"0: *sl|*sl;T|T|T"});

        way = route({before, street(motorway, m4, d.line({{0, 0}, {0, 900}}), {}, AF_ONEWAY)});
        way.segments[0].branches = {d.branch(type_ramp, 354, true)};
        QCOMPARE(find(d, way, {known}), QByteArrayList{"0: sl|*sl;T|*T|*T"});
        /* the driver doesn't have to choose */
        QCOMPARE(find(d, way, {lanes(d, 0, "sl;T|T")}), QByteArrayList());
        /* these are for another junction */
        QCOMPARE(find(d, way, {lanes(d, 0, "T|T|R")}), QByteArrayList());
        QCOMPARE(find(d, way, {lanes(d, 0, "R|R|R")}), QByteArrayList());
    }

    /** Who drives on a lane for a while has to know where it goes, but not if it has just begun */
    void lengthOfTheLanes() {
        const Drawing d{true};
        const ItemType motorway = type_highway_land;
        const StreetNames m4{.systematic = "M4"};
        const auto length = [&](const QByteArray &first, const QByteArray &second, bool hasExit) {
            RouteResult way = route(
                {street(motorway, m4, d.line({{0, -2000}, {0, -900}}), {}, AF_ONEWAY),
                 street(motorway, m4, d.line({{0, -900}, {0, -300}}), {}, AF_ONEWAY),
                 street(motorway, m4, d.line({{0, -300}, {0, 0}}), {d.branch(type_ramp, 354, true)}, AF_ONEWAY),
                 street(motorway, m4, d.line({{0, 0}, {0, 900}}), {}, AF_ONEWAY)});
            if (hasExit) way.segments[1].branches = {d.branch(type_ramp, 354, true)};
            way.lanes = {lanes(d, 1, first), lanes(d, 2, second)};
            const std::vector<RouteLanes> found = find_route_lanes(way);
            return found.empty() ? 0 : found.back().length;
        };
        QCOMPARE_LE(std::abs(length("sl|T|T", "sl|T|T", false) - 900), 2);
        QCOMPARE_LE(std::abs(length("T|T", "sl|T|T", false) - 300), 2);
        QCOMPARE_LE(std::abs(length("sl|T|T", "sl|T|T", true) - 300), 2);
    }

    /** Left, and at once right */
    void twoTurnsInARow_data() { addSides(); }
    void twoTurnsInARow() {
        QFETCH(bool, left);
        const Drawing d{left};
        const auto way = [&](double distance) {
            return route(
                {street(road, high, d.line({{0, -300}, {0, 0}}), {d.branch(road, 0)}),
                 street(road, station, d.line({{0, 0}, {-distance, 0}}), {d.branch(side, 270), d.branch(side, 180)}),
                 street(road, high, d.line({{-distance, 0}, {-distance, 300}}))});
        };
        const RouteLanes first = lanes(d, 0, "L|L|T"), second = lanes(d, 1, "L;T|R");
        QCOMPARE(find(d, way(100), {first}), QByteArrayList{"0: ?L|*L|T"});
        QCOMPARE(find(d, way(100), {first, second}), (QByteArrayList{"0: ?L|*L|T", "1: L;T|*R"}));
        /* there is time to change the lane */
        QCOMPARE(find(d, way(400), {first, second}), (QByteArrayList{"0: *L|*L|T", "1: L;T|*R"}));
        /* the arrows at the second one can't be right, but the driver still has to be there */
        QCOMPARE(find(d, way(100), {first, lanes(d, 1, "R|L")}), QByteArrayList{"0: ?L|*L|T"});
    }

    /** Over a road with two carriageways: the driver crosses the first one */
    void wideJunction_data() { addSides(); }
    void wideJunction() {
        QFETCH(bool, left);
        const Drawing d{left};
        const RouteSegment before = street(
                               road, high, d.line({{0, -300}, {0, 0}}),
                               {d.branch(road, 270, true), d.branch(road, 90, true, false)}),
                           link = street(road, high, d.line({{0, 0}, {0, 15}}));
        const RouteLanes known = lanes(d, 0, "L|T|R");
        RouteResult way = route({before, link, street(road, station, d.line({{0, 15}, {300, 15}}), {}, AF_ONEWAY)});
        way.segments[1].branches = {d.branch(road, 0), d.branch(road, 270, true, false)};
        QCOMPARE(find(d, way, {known}), QByteArrayList{"0: L|T|*R"});

        way = route({before, link, street(road, high, d.line({{0, 15}, {0, 300}}))});
        way.segments[1].branches = {d.branch(road, 90, true)};
        QCOMPARE(find(d, way, {known}), QByteArrayList{"0: L|*T|R"});

        /* back on the other carriageway */
        way = route(
            {street(
                 road, high, d.line({{-300, 15}, {0, 15}}), {d.branch(road, 90, true), d.branch(side, 0)}, AF_ONEWAY),
             street(side, station, d.line({{0, 15}, {0, 0}}), {d.branch(road, 90, true, false), d.branch(side, 180)}),
             street(road, high, d.line({{0, 0}, {-300, 0}}), {}, AF_ONEWAY)});
        QCOMPARE(find(d, way, {lanes(d, 0, "L;T|T|R")}), QByteArrayList());
        QCOMPARE(find(d, way, {lanes(d, 0, "L;T|T|R;U")}), QByteArrayList{"0: L;T|T|*R;U"});
    }

    /** The lanes can end before the junction, but not a long way before it */
    void lanesEndBeforeTheJunction() {
        const Drawing d{true};
        const auto way = [&](double distance) {
            return route(
                {street(road, high, {at(0, -300), at(0, -distance)}),
                 street(road, high, {at(0, -distance), at(0, 0)}, {d.branch(side, 0)}),
                 street(road, station, {at(0, 0), at(-300, 0)})});
        };
        QCOMPARE(find(d, way(20), {lanes(d, 0, "L|T")}), QByteArrayList{"1: *L|T"});
        QCOMPARE(find(d, way(60), {lanes(d, 0, "L|T")}), QByteArrayList());
        QCOMPARE(find(d, way(20), {lanes(d, 0, "L|T"), lanes(d, 1, "T|R")}), QByteArrayList());
    }

    void roundabout_data() { addSides(); }
    void roundabout() {
        QFETCH(bool, left);
        const Drawing d{left};
        const int sign = left ? 1 : -1;
        const auto arc = [&](int from, int to) {
            PointList ret;
            for (int angle = from; angle <= to; angle += 15) ret.push_back(onCircle(sign * angle, 30));
            return ret;
        };
        /* from the south, there are roads to all sides */
        const auto way = [&](int exits) {
            const int end = 180 + 90 * exits;
            RouteResult ret = route(
                {street(road, high, {onCircle(180, 400), onCircle(180, 30)}, {d.branch(road, 90, true, false)}),
                 street(road, {}, arc(180, end), {d.branch(road, 0, true)}, around),
                 street(road, station, {onCircle(sign * end, 30), onCircle(sign * end, 400)})});
            ret.segments[0].branches[0].isRoundabout = true;
            const int quarter = static_cast<int>(polyline_length(projection_mg, arc(180, 270)));
            ret.roundabouts = {
                {.firstSegment = 1, .line = arc(180, 540), .exits = {quarter, 2 * quarter, 3 * quarter}}};
            return ret;
        };
        const std::vector<RouteLanes> known{lanes(d, 0, "L;T|T|R")};
        QCOMPARE(find(d, way(1), known), QByteArrayList{"0: *L;T|T|R"});
        QCOMPARE(find(d, way(2), known), QByteArrayList{"0: *L;T|*T|R"});
        QCOMPARE(find(d, way(3), known), QByteArrayList{"0: L;T|T|*R"});
        QCOMPARE(find(d, way(3), {lanes(d, 0, "L|T")}), QByteArrayList());
        /* the rest of it is somewhere else on the map */
        RouteResult unknown = way(3);
        unknown.roundabouts[0].line.pop_back();
        QCOMPARE(find(d, unknown, known), QByteArrayList());
    }
};

const StreetNames TestRouteLanes::high{.name = "High Street"}, TestRouteLanes::station{.name = "Station Road"};

QTEST_GUILESS_MAIN(TestRouteLanes)
#include "testRouteLanes.moc"
