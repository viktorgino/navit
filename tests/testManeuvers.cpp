#include <QTest>

#include <cmath>
#include <numbers>
#include <vector>

#include "core/coordinates.h"
#include "core/geometry.h"
#include "core/item_type.h"
#include "core/maneuver.h"
#include "core/route.h"
#include "core/street_flags.h"

/** Maneuvers of routes that are written by hand. There is no map and no graph, they aren't needed. */
class TestManeuvers : public QObject {
    Q_OBJECT

    using enum ManeuverAction;

    static constexpr int around = AF_ONEWAY | AF_ROUNDABOUT;

    /** In meters, x to the east and y to the north */
    static Point2i at(double x, double y) {
        const double degree = 111195;
        return *from_geo(
            projection_mg, {.lat = 52 + y / degree, .lng = -1 + x / degree / std::cos(52 * std::numbers::pi / 180)});
    }

    /** A place on a circle around the origin, 0 is north and 90 is east */
    static Point2i onCircle(double angle, double radius) {
        const double a = angle * std::numbers::pi / 180;
        return at(std::sin(a) * radius, std::cos(a) * radius);
    }

    static RouteSegment street(
        ItemType type, const StreetNames &names, const PointList &coords, const std::vector<RouteBranch> &branches = {},
        int flags = 0) {
        RouteSegment ret;
        ret.item.type = type;
        ret.names = names;
        ret.coords = coords;
        ret.branches = branches;
        ret.flags = flags;
        ret.length = static_cast<int>(polyline_length(projection_mg, coords));
        ret.duration = ret.length;
        return ret;
    }

    static RouteResult route(const std::vector<RouteSegment> &segments) {
        RouteResult ret;
        ret.segments = segments;
        ret.finalize();
        return ret;
    }

    /** Without the ones at the start and at the end, which are always there */
    static std::vector<RouteManeuver> between(const RouteResult &route) {
        std::vector<RouteManeuver> ret = find_maneuvers(route);
        if (ret.size() < 2 || !ret.front().onlyTurnAround || ret.back().action != Arrive) return {{.action = None}};
        return {ret.begin() + 1, ret.end() - 1};
    }

   private slots:
    void crossing() {
        const PointList before{at(0, -500), at(0, 0)}, left{at(0, 0), at(-300, 0)}, ahead{at(0, 0), at(0, 500)};
        const RouteBranch toLeft{.type = type_street_1_city, .bearing = 270},
            toRight{.type = type_street_1_city, .bearing = 90}, straightOn{.type = type_street_3_city, .bearing = 0};
        const auto turns = between(route(
            {street(type_street_3_city, {.name = "Main Street"}, before, {straightOn, toRight}),
             street(type_street_1_city, {.name = "Side Street", .systematic = "B 1"}, left)}));
        QCOMPARE(turns.size(), std::size_t(1));
        QCOMPARE(turns[0].action, Left);
        QCOMPARE(turns[0].streetName, "Side Street");
        QCOMPARE(turns[0].streetNameSystematic, "B 1");
        QCOMPARE(turns[0].position, at(0, 0));
        QCOMPARE(turns[0].roadType, type_street_3_city);
        QCOMPARE(turns[0].nextRoadType, type_street_1_city);

        /* straight on, also if the street has another name there */
        for (const char *name : {"Main Street", "High Street"}) {
            const RouteResult straight = route(
                {street(type_street_3_city, {.name = "Main Street"}, before, {toLeft, toRight}),
                 street(type_street_3_city, {.name = name}, ahead)});
            QVERIFY(between(straight).empty());
        }
    }

    void fork_data() {
        QTest::addColumn<QString>("name");
        QTest::addColumn<int>("bend"); /**< Of the route in degrees */
        QTest::addColumn<QList<int>>("others");
        QTest::addColumn<ManeuverAction>("action"); /**< `None` if the driver isn't told anything */
        QTest::newRow("another street, slightly right") << "Hill Road" << 12 << QList{-12} << KeepRight;
        QTest::newRow("another street, slightly left") << "Hill Road" << -12 << QList{12} << KeepLeft;
        QTest::newRow("the same street with a small bend") << "Main Road" << 12 << QList{-12} << None;
        QTest::newRow("the same street with a bend") << "Main Road" << 30 << QList{-30} << SlightRight;
        QTest::newRow("only a bend") << "Main Road" << 30 << QList<int>() << None;
        QTest::newRow("only a bend with another name") << "Hill Road" << -60 << QList<int>() << None;
    }

    void fork() {
        QFETCH(QString, name);
        QFETCH(int, bend);
        QFETCH(QList<int>, others);
        QFETCH(ManeuverAction, action);
        std::vector<RouteBranch> branches;
        for (const int other : others) branches.push_back({.type = type_street_3_land, .bearing = (other + 360) % 360});
        const auto turns = between(route(
            {street(type_street_3_land, {.name = "Main Road"}, {onCircle(180, 500), at(0, 0)}, branches),
             street(type_street_3_land, {.name = name}, {at(0, 0), onCircle(bend, 500)})}));
        QCOMPARE(turns.size(), std::size_t(action == None ? 0 : 1));
        if (action != None) QCOMPARE(turns[0].action, action);
    }

    /** Both ends of the street meet at the junction, and the route stays in it */
    void closedStreet() {
        const RouteBranch access{.type = type_street_1_city, .bearing = 180},
            another{.type = type_street_1_city, .bearing = 90};
        const auto turns = [](int nextId, const std::vector<RouteBranch> &branches) {
            const StreetNames name{.name = "Kings Close"};
            RouteResult way = route(
                {street(type_street_1_city, name, {onCircle(300, 100), at(0, 0)}, branches),
                 street(type_street_1_city, name, {at(0, 0), onCircle(30, 100)})});
            way.segments[0].item.map = way.segments[1].item.map = MapId{1};
            way.segments[0].item.id_lo = 1;
            way.segments[1].item.id_lo = nextId;
            return between(way).size();
        };
        QCOMPARE(turns(1, {access}), std::size_t(0));
        QCOMPARE(turns(1, {access, another}), std::size_t(1));
        QCOMPARE(turns(2, {access}), std::size_t(1));
    }

    /** The carriageways join there. A road that one can't drive into, or the other carriageway, isn't another way. */
    void carriageways() {
        const auto turns = [](const RouteBranch &branch) {
            return between(route(
                               {street(
                                    type_street_4_land, {.systematic = "A 5"}, {onCircle(180, 300), at(0, 0)}, {branch},
                                    AF_ONEWAY),
                                street(type_street_4_land, {.systematic = "A 5"}, {at(0, 0), onCircle(30, 300)})}))
                .size();
        };
        QCOMPARE(turns({.type = type_street_4_land, .bearing = 230, .isOneway = true}), std::size_t(0));
        QCOMPARE(turns({.type = type_ramp, .bearing = 0, .isOneway = true, .isDrivable = false}), std::size_t(0));
        QCOMPARE(turns({.type = type_ramp, .bearing = 0, .isOneway = true}), std::size_t(1));
    }

    void roundabout_data() {
        QTest::addColumn<bool>("left");
        QTest::newRow("left-hand traffic") << true;
        QTest::newRow("right-hand traffic") << false;
    }

    /** From the south to the east or to the west, there are roads on both sides */
    void roundabout() {
        QFETCH(bool, left);
        const int side = left ? 1 : -1;
        const auto arc = [&](int from, int to) {
            PointList ret;
            for (int angle = from; angle <= to; angle += 15) ret.push_back(onCircle(side * angle, 30));
            return ret;
        };
        const auto away = [&](int angle) { return (side * angle + 360) % 360; };
        /* the first exit, a one-way street that only leads in, and another roundabout that begins there */
        const RouteBranch exit{.type = type_street_1_city, .bearing = away(270)},
            entry{.type = type_ramp, .bearing = away(300), .isOneway = true, .isDrivable = false},
            next{.type = type_street_1_city, .bearing = away(0), .isOneway = true, .isRoundabout = true};
        const std::vector<RouteSegment> segments = {
            street(type_street_3_city, {.name = "South Road"}, {onCircle(180, 400), onCircle(180, 30)}),
            street(type_street_3_city, {}, arc(180, 270), {exit}, around),
            street(type_street_3_city, {}, arc(270, 300), {entry}, around),
            street(type_street_3_city, {}, arc(300, 360), {next}, around),
            street(type_street_3_city, {}, arc(360, 450), {}, around),
            street(type_street_1_city, {.name = "Last Road"}, {onCircle(side * 90, 30), onCircle(side * 90, 400)})};
        RouteResult way = route(segments);
        /* the bends of the way are enough, but then the rest of the roundabout isn't known */
        for (const bool isWhole : {false, true}) {
            if (isWhole) way.roundabouts = {{.firstSegment = 1, .line = arc(180, 540)}};
            const auto turns = between(way);
            QCOMPARE(turns.size(), std::size_t(1));
            QCOMPARE(turns[0].action, RoundaboutExit);
            QCOMPARE(turns[0].exitNumber, 2);
            QCOMPARE(turns[0].roundaboutLeft, left);
            QVERIFY2(
                std::abs(turns[0].roundaboutTurn - side * 90) <= 3,
                qPrintable(QString::number(turns[0].roundaboutTurn)));
            QCOMPARE(turns[0].streetName, "Last Road");
            QCOMPARE(turns[0].segment, std::size_t(0));
        }

        /* the way inside is a straight line, only the whole roundabout tells the side */
        way = route(
            {street(type_street_3_city, {.name = "South Road"}, {onCircle(180, 400), onCircle(180, 30)}),
             street(type_street_3_city, {}, {onCircle(180, 30), onCircle(side * 200, 30)}, {}, around)});
        way.roundabouts = {{.firstSegment = 1, .line = arc(180, 540)}};
        QCOMPARE(between(way)[0].roundaboutLeft, left);
    }

    void newNameOnly() {
        const RouteResult way = route(
            {street(type_street_3_city, {.name = "High Street", .systematic = "A 1"}, {at(0, 0), at(0, 300)}),
             street(type_street_3_city, {.name = "London Road", .systematic = "A 2"}, {at(0, 300), at(40, 600)})});
        QVERIFY(between(way).empty());
    }

    void motorwayExit() {
        const RouteBranch motorway{.type = type_highway_land, .bearing = 0, .isOneway = true};
        const StreetNames m40{.systematic = "M 40"};
        const auto turns = between(route(
            {street(type_highway_land, m40, {at(0, -2000), at(0, 0)}, {motorway}, AF_ONEWAY),
             street(
                 type_ramp, {.systematic = "A 34", .destination = "Oxford;Newbury"}, {at(0, 0), at(-30, 400)}, {},
                 AF_ONEWAY),
             street(type_highway_land, {.systematic = "A 34"}, {at(-30, 400), at(-60, 2000)}, {}, AF_ONEWAY)}));
        QCOMPARE(turns.size(), std::size_t(2));
        QCOMPARE(turns[0].action, ExitLeft);
        QCOMPARE(turns[0].streetNameSystematic, "A 34");
        QCOMPARE(turns[0].destination, "Oxford;Newbury");
        QCOMPARE(turns[1].action, MergeRight);
        QCOMPARE(turns[1].streetNameSystematic, "A 34");
    }

    /** The name comes with the route, the map may be closed already */
    void turnAtAWaypointThatWasReached() {
        RouteResult way = route(
            {street(type_street_3_city, {.name = "High Street"}, {at(0, 0), at(0, 300)}),
             street(type_street_3_city, {.name = "Station Road"}, {at(0, 300), at(300, 300)})});
        way.waypoints = {{at(0, 300), projection_mg, {}}, {at(300, 300), projection_mg, {}}};
        way.segments[1].legIndex = 1;
        way.maneuvers = find_maneuvers(way);
        QCOMPARE(way.maneuvers[1].action, Waypoint);
        const RouteResult rest = skip_waypoint(way);
        QCOMPARE(rest.maneuvers.size(), std::size_t(3));
        QCOMPARE(rest.maneuvers[1].action, Right);
        QCOMPARE(rest.maneuvers[1].streetName, "Station Road");
    }
};

QTEST_GUILESS_MAIN(TestManeuvers)
#include "testManeuvers.moc"
