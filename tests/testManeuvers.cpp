#include <QTest>

#include <cstdlib>
#include <vector>

#include "core/coordinates.h"
#include "core/item_type.h"
#include "core/maneuver.h"
#include "core/route.h"
#include "core/street_flags.h"
#include "drawn_route.h"

using namespace DrawnRoute;

/** Maneuvers of routes that are written by hand. There is no map and no graph, they aren't needed. */
class TestManeuvers : public QObject {
    Q_OBJECT

    using enum ManeuverAction;

    /** Without the ones at the start and at the end, which are always there */
    static std::vector<RouteManeuver> between(const RouteResult &route) {
        std::vector<RouteManeuver> ret = find_maneuvers(route);
        if (ret.size() < 2 || !ret.front().onlyTurnAround || ret.back().action != Arrive) return {{.action = None}};
        return {ret.begin() + 1, ret.end() - 1};
    }

    /** The ones that the driver knows about before he is there. The others are for who is already on the link between
     * two bends, or in a roundabout. */
    static std::vector<RouteManeuver> ahead(const RouteResult &route) {
        std::vector<RouteManeuver> ret = between(route);
        std::erase_if(ret, [](const RouteManeuver &maneuver) { return maneuver.firstSegment > 0; });
        return ret;
    }

    static QList<ManeuverAction> actionsOf(const std::vector<RouteManeuver> &maneuvers) {
        QList<ManeuverAction> ret;
        for (const RouteManeuver &maneuver : maneuvers) ret << maneuver.action;
        return ret;
    }

    /** The street that leads over a road with two carriageways */
    static void addLinkNames() {
        QTest::addColumn<bool>("left");
        QTest::addColumn<QString>("link");
        for (const bool left : {true, false}) {
            const char *side = left ? "left" : "right";
            QTest::addRow("%s-hand traffic, no name", side) << left << "";
            QTest::addRow("%s-hand traffic, name of the road", side) << left << "Castle Street";
            QTest::addRow("%s-hand traffic, name of the side street", side) << left << "Bridge Street";
            QTest::addRow("%s-hand traffic, another name", side) << left << "Westgate Street";
        }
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
        const StreetNames m1{.systematic = "M 1"};
        const auto turns = between(route(
            {street(type_highway_land, m1, {at(0, -2000), at(0, 0)}, {motorway}, AF_ONEWAY),
             street(
                 type_ramp, {.systematic = "A 46", .destination = "Lincoln;Newark"}, {at(0, 0), at(-30, 400)}, {},
                 AF_ONEWAY),
             street(type_highway_land, {.systematic = "A 46"}, {at(-30, 400), at(-60, 2000)}, {}, AF_ONEWAY)}));
        /* it begins there, so nobody comes from the side */
        QCOMPARE(turns.size(), std::size_t(2));
        QCOMPARE(turns[0].action, ExitLeft);
        QCOMPARE(turns[0].streetNameSystematic, "A 46");
        QCOMPARE(turns[0].destination, "Lincoln;Newark");
        QCOMPARE(turns[1].action, Straight);
        QCOMPARE(turns[1].streetNameSystematic, "A 46");
    }

    /** Where the motorway bends, the way of the driver bends to the same side at both exits */
    void sideOfTheExit_data() {
        QTest::addColumn<int>("exit"); /**< In degrees, to the right of the direction before it */
        QTest::addColumn<std::vector<RouteBranch>>("others");
        QTest::addColumn<ManeuverAction>("action");
        const auto to = [](int angle, ItemType type = type_highway_land) {
            return RouteBranch{.type = type, .bearing = (angle + 360) % 360, .isOneway = true};
        };
        QTest::newRow("left, straight on") << -5 << std::vector{to(0)} << ExitLeft;
        QTest::newRow("right, straight on") << 5 << std::vector{to(0)} << ExitRight;
        QTest::newRow("left, the motorway bends to the right") << 2 << std::vector{to(8)} << ExitLeft;
        QTest::newRow("right, the motorway bends to the left") << -2 << std::vector{to(-8)} << ExitRight;
        QTest::newRow("the other exit doesn't matter") << -3 << std::vector{to(-10, type_ramp), to(0)} << ExitLeft;
        QTest::newRow("the motorway ends") << 3 << std::vector{to(12, type_ramp)} << ExitLeft;
        QTest::newRow("the only way") << 10 << std::vector<RouteBranch>() << ExitRight;
    }

    void sideOfTheExit() {
        QFETCH(int, exit);
        QFETCH(std::vector<RouteBranch>, others);
        QFETCH(ManeuverAction, action);
        const auto turns = between(route(
            {street(type_highway_land, {.systematic = "M 1"}, {at(0, -2000), at(0, 0)}, others, AF_ONEWAY),
             street(type_ramp, {}, {at(0, 0), onCircle(exit, 400)}, {}, AF_ONEWAY)}));
        QCOMPARE(actionsOf(turns), QList{action});
    }

    /** The way of the driver can bend to any side, he merges to the side where the others are */
    void sideOfTheMotorway_data() {
        QTest::addColumn<PointList>("ramp"); /**< The motorway comes from the south, and they meet at 0, 0 */
        QTest::addColumn<int>("bend");       /**< Of the motorway behind it, in degrees */
        QTest::addColumn<std::vector<RouteBranch>>("others");
        QTest::addColumn<ManeuverAction>("action");
        const RouteBranch motorway{.type = type_highway_land, .bearing = 180, .isOneway = true, .isDrivable = false},
            otherCarriageway{.type = type_highway_land, .bearing = 178, .isOneway = true},
            nextExit{.type = type_ramp, .bearing = 350, .isOneway = true},
            trunkRoad{.type = type_street_n_lanes, .bearing = 180};
        const PointList left{at(-60, -800), at(-20, -200), at(0, 0)}, right{at(60, -800), at(20, -200), at(0, 0)};
        QTest::newRow("left-hand traffic") << left << 0 << std::vector{motorway} << MergeRight;
        QTest::newRow("left-hand traffic, bend to the left") << left << -8 << std::vector{motorway} << MergeRight;
        QTest::newRow("left-hand traffic, bend to the right") << left << 20 << std::vector{motorway} << MergeRight;
        QTest::newRow("right-hand traffic") << right << 0 << std::vector{motorway} << MergeLeft;
        QTest::newRow("right-hand traffic, bend to the right") << right << 8 << std::vector{motorway} << MergeLeft;
        QTest::newRow("right-hand traffic, bend to the left") << right << -20 << std::vector{motorway} << MergeLeft;
        QTest::newRow("the end is in line with it")
            << PointList{at(-20, -200), at(0, -30), at(0, 0)} << -5 << std::vector{motorway} << MergeRight;
        QTest::newRow("the end is in line with it, right-hand traffic")
            << PointList{at(20, -200), at(0, -30), at(0, 0)} << 5 << std::vector{motorway} << MergeLeft;
        QTest::newRow("another way out") << left << -8 << std::vector{nextExit, motorway} << MergeRight;
        QTest::newRow("the other carriageway") << right << 3 << std::vector{otherCarriageway, motorway} << MergeLeft;
        QTest::newRow("road without carriageways") << left << -3 << std::vector{trunkRoad} << MergeRight;
        /* it isn't certain where somebody comes from */
        QTest::newRow("the motorway begins") << left << -8 << std::vector<RouteBranch>() << Straight;
        QTest::newRow("the motorway begins at a fork") << left << 14 << std::vector{nextExit} << KeepRight;
        QTest::newRow("only straight lines")
            << PointList{at(0, -800), at(0, 0)} << -8 << std::vector{motorway} << Straight;
        QTest::newRow("junction") << PointList{at(-800, 0), at(0, 0)} << 0 << std::vector{trunkRoad} << Left;
    }

    void sideOfTheMotorway() {
        QFETCH(PointList, ramp);
        QFETCH(int, bend);
        QFETCH(std::vector<RouteBranch>, others);
        QFETCH(ManeuverAction, action);
        const auto turns = between(route(
            {street(type_ramp, {}, ramp, others, AF_ONEWAY),
             street(type_highway_land, {.systematic = "M 1"}, {at(0, 0), onCircle(bend, 800)}, {}, AF_ONEWAY)}));
        QCOMPARE(actionsOf(turns), QList{action});
        QCOMPARE(turns[0].streetNameSystematic, "M 1");
    }

    void uTurnOverTwoCarriageways_data() { addLinkNames(); }

    void uTurnOverTwoCarriageways() {
        QFETCH(bool, left);
        QFETCH(QString, link);
        const Drawing d{left};
        const StreetNames castle{.name = "Castle Street", .systematic = "A 1"},
            before{.name = "Cowbridge Road", .systematic = "A 1"};
        const ItemType road = type_street_4_city;
        const RouteResult way = route(
            {street(
                 road, before, d.line({{-300, 6}, {0, 6}}), {d.branch(road, 90, true), d.branch(type_street_1_city, 0)},
                 AF_ONEWAY),
             street(type_street_1_city, {.name = link}, d.line({{0, 6}, {0, -6}}), {d.branch(road, 90, true, false)}),
             street(road, castle, d.line({{0, -6}, {-300, -6}}), {d.branch(type_street_1_city, 180)}, AF_ONEWAY),
             street(type_street_1_city, {.name = "Side Street"}, d.line({{-300, -6}, {-300, -100}}))});
        const auto turns = ahead(way);
        QCOMPARE(actionsOf(turns), d.actions({UTurnRight, Left}));
        QCOMPARE(turns[0].streetName, "Castle Street");
        QCOMPARE(turns[0].streetNameSystematic, "A 1");
        QCOMPARE(turns[0].nextRoadType, road);
        QCOMPARE(turns[0].roadType, road);
        QCOMPARE(turns[0].segmentLength, way.segments[2].length);
        /* it begins at the first bend, and the rest of the way is as long as before */
        QCOMPARE(turns[0].segment, std::size_t(0));
        QCOMPARE(turns[0].position, d.line({{0, 6}})[0]);
        QCOMPARE(turns[0].distanceTo, way.segments[1].distanceTo);
        QCOMPARE(turns[0].durationTo, way.segments[1].durationTo);
        QCOMPARE(turns[0].distanceTo + turns[0].lengthInside, way.segments[2].distanceTo);
        QCOMPARE(turns[0].durationTo + turns[0].durationInside, way.segments[2].durationTo);
        QCOMPARE(turns[1].segment, std::size_t(2));
        QCOMPARE(turns[1].distanceTo, way.segments[3].distanceTo);
        QCOMPARE(find_maneuvers(way).back().distanceTo, way.totalDistance);

        /* who has to wait on the link sees the next bend */
        const std::vector<RouteManeuver> all = between(way);
        QCOMPARE(actionsOf(all), d.actions({UTurnRight, Right, Left}));
        QCOMPARE(all[1].firstSegment, std::size_t(1));
        QCOMPARE(all[1].segment, std::size_t(1));
        QCOMPARE(all[1].streetName, "Castle Street");
    }

    /** The road has two carriageways only near the junction, like Castle Street in Cardiff. The first bend is small. */
    void uTurnWhereTheRoadSplits() {
        const StreetNames castle{.name = "Castle Street", .systematic = "A 1"};
        const ItemType road = type_street_4_city;
        for (const bool left : {true, false}) {
            const Drawing d{left};
            const auto turns = ahead(route(
                {street(road, castle, d.line({{-200, 0}, {-20, 0}}), {d.branch(road, 113, true, false)}),
                 street(road, castle, d.line({{-20, 0}, {-12, 5}, {0, 5}}), {d.branch(road, 80, true)}, AF_ONEWAY),
                 street(
                     type_street_1_city, {.name = "Westgate Street"}, d.line({{0, 5}, {5, 3.5}, {12, -5}}),
                     {d.branch(type_street_1_city, 130), d.branch(road, 80, true, false)}, AF_ONEWAY),
                 street(road, castle, d.line({{12, -5}, {-8, -5}, {-20, 0}}), {d.branch(road, 60, true)}, AF_ONEWAY),
                 street(road, castle, d.line({{-20, 0}, {-200, 0}}))}));
            QCOMPARE(actionsOf(turns), d.actions({UTurnRight}));
            QCOMPARE(turns[0].streetName, "Castle Street");
            QCOMPARE(turns[0].segment, std::size_t(1));
        }
    }

    void turnOverTwoCarriageways_data() { addLinkNames(); }

    /** From the road into a side street and back again. Each bend is a part of the right angle. */
    void turnOverTwoCarriageways() {
        QFETCH(bool, left);
        QFETCH(QString, link);
        const Drawing d{left};
        const StreetNames castle{.name = "Castle Street"}, bridge{.name = "Bridge Street", .destination = "Station"};
        /* the types are different where a town begins */
        const ItemType road = type_street_4_city, outside = type_street_4_land, side = type_street_2_city;
        for (const double x : {0., 6., 12.}) {
            const auto leaves = ahead(route(
                {street(road, castle, d.line({{-300, 6}, {0, 6}}), {d.branch(road, 90, true)}, AF_ONEWAY),
                 street(
                     side, {.name = link}, d.line({{0, 6}, {x, -6}}),
                     {d.branch(outside, 270, true), d.branch(outside, 90, true, false)}),
                 street(side, bridge, d.line({{x, -6}, {x, -300}}))}));
            QCOMPARE(actionsOf(leaves), d.actions({Right}));
            QCOMPARE(leaves[0].streetName, "Bridge Street");
            QCOMPARE(leaves[0].destination, "Station");
            QCOMPARE(leaves[0].position, d.line({{0, 6}})[0]);

            const auto enters = ahead(route(
                {street(
                     side, bridge, d.line({{0, -300}, {0, -6}}),
                     {d.branch(road, 270, true), d.branch(road, 90, true, false)}),
                 street(
                     side, {.name = link}, d.line({{0, -6}, {x, 6}}),
                     {d.branch(outside, 270, true, false), d.branch(side, 0)}),
                 street(road, castle, d.line({{x, 6}, {300, 6}}), {}, AF_ONEWAY)}));
            QCOMPARE(actionsOf(enters), d.actions({Right}));
            QCOMPARE(enters[0].streetName, "Castle Street");
            /* who goes straight over the first carriageway turns at the second one */
            QCOMPARE(enters[0].segment, std::size_t(x == 0 ? 1 : 0));
        }
    }

    void severalTurns_data() {
        QTest::addColumn<bool>("left");
        QTest::newRow("left-hand traffic") << true;
        QTest::newRow("right-hand traffic") << false;
    }

    /** Bends that are close to each other, but the driver has to know about each of them */
    void severalTurns() {
        QFETCH(bool, left);
        const Drawing d{left};
        const ItemType road = type_street_4_city, side = type_street_1_city;
        const StreetNames high{.name = "High Street"}, mill{.name = "Mill Lane"}, hill{.name = "Hill Road"};
        const std::vector<RouteBranch> goesOn{d.branch(road, 90, true)}, comes{d.branch(road, 90, true, false)};
        const PointList east = d.line({{-300, 6}, {0, 6}}), over = d.line({{0, 6}, {0, -6}}),
                        west = d.line({{0, -6}, {-300, -6}});

        /* a short street between two others, back or on into the old direction */
        const RouteSegment first = street(side, high, east, {d.branch(side, 90)}),
                           middle = street(side, mill, over, {d.branch(side, 90)});
        QCOMPARE(actionsOf(ahead(route({first, middle, street(side, hill, west)}))), d.actions({Right, Right}));
        QCOMPARE(
            actionsOf(ahead(route({first, middle, street(side, hill, d.line({{0, -6}, {300, -6}}))}))),
            d.actions({Right, Left}));

        /* around a small block of one-way streets: they aren't the same road, or there is space for a house */
        const RouteSegment oneway = street(road, high, east, goesOn, AF_ONEWAY);
        QCOMPARE(
            actionsOf(
                between(route({oneway, street(side, mill, over, comes), street(road, hill, west, {}, AF_ONEWAY)}))),
            d.actions({Right, Right}));
        QCOMPARE(
            actionsOf(ahead(route(
                {oneway, street(side, mill, d.line({{0, 6}, {0, -29}}), comes),
                 street(road, high, d.line({{0, -29}, {-300, -29}}), {}, AF_ONEWAY)}))),
            d.actions({Right, Right}));
        /* it isn't the opposite direction either, and the second street may have no name */
        for (const PointList &back : {d.line({{0, -6}, {-300, -200}}), d.line({{0, -6}, {-300, -300}})}) {
            for (const StreetNames &names : {hill, StreetNames{}}) {
                const auto block =
                    ahead(route({oneway, street(side, mill, over, comes), street(road, names, back, {}, AF_ONEWAY)}));
                QCOMPARE(actionsOf(block), d.actions({Right, Right}));
                QCOMPARE(block[0].streetName, "Mill Lane");
            }
        }
        /* one-way streets that begin or end at the short street, none of them goes on over it */
        const auto old = ahead(route(
            {street(side, high, d.line({{0, -300}, {0, 0}}), {d.branch(side, 262, true)}, AF_ONEWAY),
             street(side, mill, d.line({{0, 0}, {4, 9}}), {d.branch(side, 5, true)}),
             street(side, hill, d.line({{4, 9}, {300, 20}}), {}, AF_ONEWAY)}));
        QCOMPARE(actionsOf(old), d.actions({SlightRight, Right}));
        /* a one-way street for the houses beside a large road, and two ways in a car park */
        QCOMPARE(
            actionsOf(ahead(route(
                {oneway, street(side, mill, over, {d.branch(side, 90, true, false)}),
                 street(side, high, west, {}, AF_ONEWAY)}))),
            d.actions({Right, Right}));
        const ItemType service = type_street_service;
        QCOMPARE(
            actionsOf(ahead(route(
                {street(service, {}, east, {d.branch(service, 90, true)}, AF_ONEWAY),
                 street(service, {}, over, {d.branch(service, 90, true, false)}),
                 street(service, {}, west, {}, AF_ONEWAY)}))),
            d.actions({Right, Right}));

        /* a side street that goes on some meters further, on the other side of the road */
        const auto staggered = ahead(route(
            {street(
                 side, mill, d.line({{0, -300}, {0, -6}}),
                 {d.branch(road, 270, true), d.branch(road, 90, true, false)}),
             street(side, {}, d.line({{0, -6}, {14, 6}}), {d.branch(road, 90, true), d.branch(road, 270, true, false)}),
             street(side, hill, d.line({{14, 6}, {14, 300}}))}));
        QCOMPARE(actionsOf(staggered), d.actions({Right, Left}));
        QCOMPARE(staggered[1].streetName, "Hill Road");

        /* the road ends with a loop, the driver only follows it */
        QVERIFY(!actionsOf(ahead(route(
                               {street(road, high, east, {d.branch(side, 0)}, AF_ONEWAY),
                                street(road, high, over, {d.branch(side, 180)}, AF_ONEWAY),
                                street(road, high, west, {}, AF_ONEWAY)})))
                     .contains(d.action(UTurnRight)));
    }

    void sideStreetWithAnIsland_data() { severalTurns_data(); }

    /** The street after a turn splits around a traffic island. No second carriageway is crossed there, and the bend
     * around the island doesn't make the turn a sharp one. */
    void sideStreetWithAnIsland() {
        QFETCH(bool, left);
        const Drawing d{left};
        const ItemType road = type_street_4_city, side = type_street_4_city;
        const StreetNames george{.name = "St George's Road"}, lambeth{.name = "Lambeth Road"};
        for (const bool toLeft : {true, false}) {
            /* north is ahead, the driver turns to one side by 60 degrees */
            const double s = toLeft ? -1 : 1;
            const auto angle = [s](int bearing) { return s > 0 ? bearing : 360 - bearing; };
            const auto turns = ahead(route(
                {street(road, george, d.line({{0, -300}, {0, 0}}), {d.branch(road, 0, true)}, AF_ONEWAY),
                 street(side, lambeth, d.line({{0, 0}, {s * 8.7, 5}}), {d.branch(side, angle(20), true, false)}),
                 street(side, lambeth, d.line({{s * 8.7, 5}, {s * 15.3, 0.5}, {s * 22, 5}}), {}, AF_ONEWAY),
                 street(side, lambeth, d.line({{s * 22, 5}, {s * 300, 150}}))}));
            QCOMPARE(actionsOf(turns), d.actions({toLeft ? Left : Right}));
            QCOMPARE(turns[0].streetName, "Lambeth Road");
            QCOMPARE(turns[0].lengthInside, 0);
        }

        /* here a carriageway is crossed, but the other street begins with some meters around an island */
        const auto turns = ahead(route(
            {street(road, george, d.line({{0, -300}, {0, 0}}), {d.branch(road, 0, true)}, AF_ONEWAY),
             street(
                 side, lambeth, d.line({{0, 0}, {8, -3}}), {d.branch(road, 180, true), d.branch(road, 0, true, false)},
                 AF_ONEWAY),
             street(side, lambeth, d.line({{8, -3}, {15, -9}}), {}, AF_ONEWAY),
             street(side, lambeth, d.line({{15, -9}, {300, -100}}))}));
        QCOMPARE(actionsOf(turns), d.actions({Right}));
        QVERIFY(turns[0].lengthInside > 0);
    }

    void backOrOnlyRound_data() { severalTurns_data(); }

    /** Into the opposite carriageway, but the driver doesn't go back where he came from */
    void backOrOnlyRound() {
        QFETCH(bool, left);
        const Drawing d{left};
        const ItemType road = type_street_4_city, side = type_street_1_city;
        const StreetNames port{.name = "Port Road", .systematic = "A 1"},
            harbour{.name = "Harbour Road", .systematic = "A 1"};
        const std::vector<RouteBranch> goesOn{d.branch(road, 90, true)}, comes{d.branch(road, 90, true, false)};
        const PointList east = d.line({{-300, 6}, {0, 6}}), over = d.line({{0, 6}, {0, -6}});

        /* the road goes on into another direction, 130 degrees from the first one */
        const auto harbourRoad = ahead(route(
            {street(road, port, east, goesOn, AF_ONEWAY), street(side, {}, over, comes),
             street(road, harbour, d.line({{0, -6}, {-9, -11}, {-250, -213}}), {}, AF_ONEWAY)}));
        QCOMPARE(actionsOf(harbourRoad), d.actions({SharpRight}));
        QCOMPARE(harbourRoad[0].streetName, "Harbour Road");

        /* one meter of the next street can't decide it, the road goes on at less than a right angle */
        const auto hatters = ahead(route(
            {street(road, port, d.line({{0, -300}, {0, 0}}), {d.branch(road, 0, true)}, AF_ONEWAY),
             street(road, port, d.line({{0, 0}, {7, 9}, {20, 9}}), {d.branch(road, 325, true, false)}, AF_ONEWAY),
             street(road, port, d.line({{20, 9}, {20.7, 8.2}}), {d.branch(road, 120, true)}, AF_ONEWAY),
             street(road, port, d.line({{20.7, 8.2}, {300, 30}}), {}, AF_ONEWAY)}));
        QCOMPARE(hatters[0].action, d.action(Right));
        QCOMPARE(hatters[0].segment, std::size_t(0));

        /* the carriageways split where the link ends, but the driver goes back */
        const auto kings = ahead(route(
            {street(road, port, east, {d.branch(type_street_service, 0)}, AF_ONEWAY),
             street(road, port, over, {d.branch(road, 90)}, AF_ONEWAY),
             street(road, port, d.line({{0, -6}, {-300, -6}}), {}, AF_ONEWAY)}));
        QCOMPARE(actionsOf(kings), d.actions({UTurnRight}));

        /* The driver has just come from a side street that is some meters beside the link. He turns right altogether,
         * and hears about both parts of it. */
        for (const double before : {8., 16.}) {
            const std::vector<RouteSegment> way{
                street(
                    side, {.name = "Stirling Road"}, d.line({{-before, 300}, {-before, 6}}),
                    {d.branch(road, 270, true, false)}),
                street(road, port, d.line({{-before, 6}, {0, 6}}), goesOn, AF_ONEWAY), street(side, {}, over, comes),
                street(road, port, d.line({{0, -6}, {-300, -6}}), {}, AF_ONEWAY)};
            const auto fromSide = ahead(route(way));
            QCOMPARE(actionsOf(fromSide), d.actions({Left, SharpRight}));
            QCOMPARE(fromSide[1].streetName, "Port Road");
            /* it is a U-turn for who was on that road already */
            QCOMPARE(actionsOf(ahead(route({way.begin() + 1, way.end()}))), d.actions({UTurnRight}));
            std::vector<RouteSegment> along = way;
            along[0] = street(road, port, d.line({{-300, 6}, {-before, 6}}), {d.branch(side, 0)}, AF_ONEWAY);
            QCOMPARE(actionsOf(ahead(route(along))), d.actions({UTurnRight}));
        }
    }

    /** A stop on the link or at one of its ends is between the bends */
    void waypointWithinATurn() {
        const StreetNames castle{.name = "Castle Street"};
        const ItemType road = type_street_4_city;
        const Drawing d{true};
        const std::vector<RouteSegment> segments{
            street(road, castle, d.line({{-300, 6}, {0, 6}}), {d.branch(road, 90, true)}, AF_ONEWAY),
            street(type_street_1_city, {}, d.line({{0, 6}, {0, -6}}), {d.branch(road, 90, true, false)}),
            street(road, castle, d.line({{0, -6}, {-300, -6}}), {}, AF_ONEWAY)};
        QCOMPARE(actionsOf(ahead(route(segments))), QList{UTurnRight});
        std::vector<RouteSegment> stops = segments;
        stops[2].legIndex = 1;
        QCOMPARE(actionsOf(ahead(route(stops))), (QList{Right, Waypoint}));
        stops[1].legIndex = 1;
        QCOMPARE(actionsOf(ahead(route(stops))), (QList{Waypoint, Right}));
    }

    /** Neither the entry and the exit of a roundabout nor the ones of a motorway are the bends of a turn */
    void roundaboutsAndRampsAreNoLinks() {
        const StreetNames castle{.name = "Castle Street"};
        const ItemType road = type_street_4_city;
        const Drawing d{true};
        const PointList east = d.line({{-300, 6}, {0, 6}}), over = d.line({{0, 6}, {0, -6}}),
                        west = d.line({{0, -6}, {-300, -6}});
        const std::vector<RouteBranch> goesOn{d.branch(road, 90, true)}, comes{d.branch(road, 90, true, false)};
        const auto small = between(route(
            {street(road, castle, east, goesOn, AF_ONEWAY), street(road, {}, over, comes, around),
             street(road, castle, west, {}, AF_ONEWAY)}));
        /* the last bend is only for who is in the roundabout already */
        QCOMPARE(actionsOf(small), (QList{RoundaboutExit, Right}));
        QCOMPARE(small[1].firstSegment, std::size_t(1));

        const ItemType motorway = type_highway_land;
        const auto exit = ahead(route(
            {street(motorway, {.systematic = "M 4"}, east, {d.branch(motorway, 90, true)}, AF_ONEWAY),
             street(type_ramp, {}, d.line({{0, 6}, {20, -6}}), {d.branch(motorway, 270, true, false)}, AF_ONEWAY),
             street(road, castle, d.line({{20, -6}, {20, -300}}))}));
        QCOMPARE(actionsOf(exit), (QList{ExitRight, Right}));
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
