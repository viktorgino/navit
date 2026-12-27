#include <QTest>

#include <vector>

#include "core/maneuver.h"
#include "core/route.h"
#include "core/signpost.h"
#include "drawn_route.h"

using namespace DrawnRoute;

/** Which signs the driver sees at the maneuvers of a route that is written by hand */
class TestRouteSigns : public QObject {
    Q_OBJECT

    static Signpost sign(const QString &exit, const QStringList &roads, const QStringList &places) {
        Signpost ret{.exit = exit, .places = places, .country = 826};
        for (const QString &road : roads) ret.roads.push_back({.text = road});
        return ret;
    }

    /** A motorway, a slip road in two pieces that has other roads in between if `isSplit`, and a road to the coast */
    static RouteResult exitRoute(bool isSplit = false) {
        const RouteBranch motorway{.type = type_highway_land, .bearing = 0, .isOneway = true},
            other{.type = type_ramp, .bearing = 20, .isOneway = true}, side{.type = type_street_1_city, .bearing = 270};
        std::vector<RouteBranch> middle;
        if (isSplit) middle.push_back(other);
        return route(
            {street(type_highway_land, {.systematic = "M4"}, {at(0, -2000), at(0, 0)}, {motorway}, AF_ONEWAY),
             street(type_ramp, {}, {at(0, 0), at(-30, 400)}, middle, AF_ONEWAY),
             street(type_ramp, {}, {at(-30, 400), at(-60, 700)}, {side}, AF_ONEWAY),
             street(type_street_n_lanes, {.systematic = "A48;A4054"}, {at(-60, 700), at(900, 700)}, {side}),
             street(type_street_4_land, {.systematic = "A4060"}, {at(900, 700), at(900, 2000)})});
    }

    static const RouteManeuver &maneuver(const RouteResult &route, std::size_t segment) {
        for (const RouteManeuver &maneuver : route.maneuvers) {
            if (maneuver.segment == segment && !maneuver.onlyTurnAround) return maneuver;
        }
        qFatal("There is no maneuver after segment %d", static_cast<int>(segment));
    }

    static Signpost signAfter(RouteResult route, std::size_t segment) {
        route.maneuvers = find_maneuvers(route);
        return maneuver(route, segment).sign;
    }

   private slots:
    void withoutSigns() { QVERIFY(signAfter(exitRoute(), 0).isEmpty()); }

    void motorwayExit() {
        RouteResult way = exitRoute();
        way.signs = {{1, sign("33", {"A4232"}, {"Cardiff West", "Barry"})}, {2, sign("", {}, {"Penarth"})}};
        const Signpost found = signAfter(way, 0);
        QCOMPARE(found.exit, "33");
        QCOMPARE(found.roads, QList<RoadNumber>{{"A4232"}}); /* the route doesn't use it */
        QCOMPARE(found.places, (QStringList{"Cardiff West", "Barry"}));
        QCOMPARE(found.road, RoadClass::Motorway);
        QCOMPARE(found.country, 826);
        /* it isn't repeated where the slip road ends */
        QVERIFY(signAfter(way, 2).isEmpty());
    }

    void roadsOfTheRoute() {
        RouteResult way = exitRoute();
        way.signs = {{1, sign("", {"A470", "A4060", "B4262", "A48"}, {})}};
        const QList<RoadNumber> expected{{"A4060", RoadClass::Primary}, {"A48", RoadClass::Trunk}};
        QCOMPARE(signAfter(way, 0).roads, expected);
    }

    /** The driver looks for the ones that he will see again, and nobody reads ten names */
    void manyPlaces() {
        RouteResult way = exitRoute();
        way.signs = {{1, sign("", {}, {"Barry", "Penarth", "Cardiff West", "Llantrisant", "Merthyr Tydfil"})}};
        QCOMPARE(signAfter(way, 0).places, (QStringList{"Barry", "Penarth", "Cardiff West"}));
        way.signs.push_back({4, sign("", {}, {"Merthyr Tydfil", "Brecon"})});
        QCOMPARE(signAfter(way, 0).places, (QStringList{"Barry", "Penarth", "Merthyr Tydfil"}));
        way.signs.push_back({4, sign("", {}, {"Llantrisant"})});
        QCOMPARE(signAfter(way, 0).places, (QStringList{"Barry", "Llantrisant", "Merthyr Tydfil"}));
    }

    /** The slip road leads to what is on the sign of its second piece, unless it splits before that */
    void signFartherAlongTheSlipRoad() {
        for (const bool isSplit : {false, true}) {
            RouteResult way = exitRoute(isSplit);
            way.signs = {{1, sign("33", {}, {})}, {2, sign("34", {"A48"}, {"Cardiff West"})}};
            const Signpost found = signAfter(way, 0);
            QCOMPARE(found.exit, "33");
            QCOMPARE(found.places, isSplit ? QStringList() : QStringList{"Cardiff West"});
            QCOMPARE(found.roads.size(), isSplit ? 0 : 1);
        }
    }

    /** They have the colours of the road that the slip road leads to */
    void signsAtTheEndOfTheSlipRoad() {
        RouteResult way = exitRoute(true);
        way.signs = {{2, sign("", {"A48"}, {})}, {3, sign("", {"A48"}, {"Cardiff"})}, {4, sign("", {}, {"Brecon"})}};
        QCOMPARE(signAfter(way, 2).road, RoadClass::Trunk);
        QCOMPARE(signAfter(way, 2).places, QStringList{"Cardiff"});
        QCOMPARE(signAfter(way, 3).road, RoadClass::Trunk);
        QCOMPARE(signAfter(way, 3).places, QStringList{"Brecon"});
    }

    /** The sign comes with the route, like the names */
    void afterAWaypoint() {
        RouteResult way = exitRoute();
        way.signs = {{3, sign("", {"A48"}, {"Cardiff"})}};
        way.segments[3].legIndex = way.segments[4].legIndex = 1;
        way.waypoints = {{at(-60, 700), projection_mg, {}}, {at(900, 2000), projection_mg, {}}};
        way.maneuvers = find_maneuvers(way);
        QCOMPARE(maneuver(way, 2).action, ManeuverAction::Waypoint);
        QVERIFY(maneuver(way, 2).sign.isEmpty());
        const RouteResult rest = skip_waypoint(way);
        QCOMPARE(maneuver(rest, 2).sign.places, QStringList{"Cardiff"});
    }
};

QTEST_GUILESS_MAIN(TestRouteSigns)
#include "testRouteSigns.moc"
