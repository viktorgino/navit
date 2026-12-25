#include <QDateTime>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "NavitRoutingPlugin.h"
#include "config_loader.h"
#include "core/clock.h"
#include "core/geometry.h"
#include "core/map_set.h"
#include "core/navigation.h"
#include "core/package_routing.h"
#include "core/plugin_registry.h"
#include "core/router.h"
#include "core/street_closure.h"
#include "core/vehicle_profile.h"
#include "map_fixture.h"
#include "package_folder.h"

namespace {

Point2i at(const GeoCoord &place) { return *from_geo(projection_mg, place); }
RouteWaypoint stop(const GeoCoord &place) { return {at(place), projection_mg, {}}; }

/* The rows of data/routing/hours.osm, it has a drawing of them. In each one the street is two minutes away. */
constexpr double permit = 45, market = 45.05, school = 45.1;
GeoCoord west(double row) { return {row, -30.099}; }
GeoCoord east(double row) { return {row, -30.056}; }
GeoCoord yard(double row) { return {row - 0.0015, -30.0775}; }

const QString note = QStringLiteral("No through traffic 07:00\u201319:00");

/** @param time UTC, also the local time in winter */
void set_clock(const char *time) { Clock::set(QDateTime::fromString(QString(time) + 'Z', Qt::ISODate)); }

bool is_around(const RouteResult &route) {
    return std::ranges::any_of(route.segments, [](const RouteSegment &s) { return s.names.name == "Ring Road"; });
}

QString note_of(const RouteResult &route) {
    const std::optional<StreetClosure> closure = route.activeClosure();
    return closure ? closure->text() : QString();
}

}  // namespace

/** Streets that are closed at certain hours, on the data of a map package. test_road_hours has the rules. */
class TestPackageHours : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    VehicleProfile m_car;
    MapCollection m_maps;

    Map package(const char *name, const char *timezone) const {
        PackageFolder folder("xx-one", name);
        folder.routing = PackageFolder::dataOf("hours.tar");
        folder.set(
            "area", PackageFolder::area({{-30.2, 44.9}, {-30, 44.9}, {-30, 45.4}, {-30.2, 45.4}, {-30.2, 44.9}}));
        folder.set("timezones", QJsonArray{timezone});
        folder.describeFiles();
        const QString path = m_dir.filePath(name);
        return folder.write(path) ? Map::open({.type = "package", .path = path}) : Map();
    }

    void use(Router &router, GeoCoord from, GeoCoord to, int alternatives = 2) const {
        router.setAlternatives(alternatives);
        router.setMaps(m_maps, PackageRouting::of(m_maps));
        router.setProfile(&m_car);
        router.setPosition(at(from), projection_mg, false);
        router.setDestination(stop(to), false);
    }

   private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid() && MapFixture::init());
        QVERIFY(PluginRegistry::instance().add("routing_valhalla"));
        const Map map = package("hours", "Europe/London");
        QVERIFY(map && map.routing() && map.routing()->streets());
        m_maps = MapCollection({map});

        NavitVehicleProfilesConfig config;
        QVERIFY(ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config));
        for (const VehicleProfile &profile : VehicleProfile::fromConfig(config)) {
            if (profile.name == "car") m_car = profile;
        }
        QVERIFY(!m_car.roads.empty());
    }
    void cleanup() { Clock::set({}); }

    /** The driver can have a permit, but nobody else should be sent there */
    void offersAStreetThatIsClosed_data() {
        QTest::addColumn<double>("row");
        QTest::addColumn<QString>("time");
        QTest::addColumn<QStringList>("notes"); /* of the routes(), the current one is the first */
        QTest::addRow("permit") << permit << "2027-01-13T12:00:00" << QStringList{"", note};
        QTest::addRow("evening") << permit << "2027-01-13T20:00:00" << QStringList{""};
        QTest::addRow("only destinations") << market << "2027-01-17T12:00:00" << QStringList{"", note};
        QTest::addRow("only destinations, evening") << market << "2027-01-17T20:00:00" << QStringList{""};
        QTest::addRow("closed for everybody") << school << "2027-01-13T08:30:00" << QStringList{""};
        QTest::addRow("summer time, open") << permit << "2027-07-01T18:30:00" << QStringList{""};
        QTest::addRow("summer time, closed") << permit << "2027-07-01T06:30:00" << QStringList{"", note};
        QTest::addRow("wrong clock") << permit << "1970-01-01T00:05:00"
                                     << QStringList{"", "No through traffic at certain times"};
    }
    void offersAStreetThatIsClosed() {
        QFETCH(double, row);
        QFETCH(QString, time);
        QFETCH(QStringList, notes);
        set_clock(qPrintable(time));
        Router router;
        use(router, west(row), east(row));
        const auto routes = router.routes();
        QStringList found;
        for (const auto &route : routes) found.append(note_of(*route));
        QCOMPARE(found, notes);
        QCOMPARE(routes.front(), router.result());
        QVERIFY(routes.front()->isUsual);
        QCOMPARE(is_around(*routes.front()), notes.size() > 1 || row == school);
        if (routes.size() < 2) return;
        QVERIFY(!routes[1]->isUsual);
        QVERIFY(!is_around(*routes[1]));
        QVERIFY(routes[1]->totalTime < routes[0]->totalTime);
    }

    /** Whoever lives there isn't told anything, but a place behind the street has only this way */
    void reachesPlacesInside() {
        set_clock("2027-01-13T12:00:00");
        Router router;
        use(router, west(permit), {permit, -30.0785});
        QCOMPARE(router.routes().size(), 1);
        QVERIFY(!is_around(*router.result()));
        QVERIFY(router.result()->closures.empty());
        router.setDestination(stop(yard(permit)), false);
        QCOMPARE(router.routes().size(), 1);
        QCOMPARE(note_of(*router.result()), note);
    }

    /** Also when there is a new route on the way, but not if he hasn't chosen it */
    void usesItOnlyIfItWasChosen() {
        set_clock("2027-01-13T12:00:00");
        Router router;
        use(router, west(permit), east(permit));
        const auto drive = [&](double lng) {
            router.setPosition(at({permit, lng}), projection_mg, false);
            router.computeSync();
        };
        drive(-30.095);
        QVERIFY(is_around(*router.result()));
        router.setDestination(stop(east(permit)), false);
        QCOMPARE(router.routes().size(), 2);
        QVERIFY(router.chooseRoute(router.routes()[1]->number, false));
        QCOMPARE(note_of(*router.result()), note);
        drive(-30.09);
        QVERIFY(!is_around(*router.result()));
        QCOMPARE(note_of(*router.result()), note);
        /* he can change his mind, also if the usual way takes twice as long */
        PackageRouting routing(m_maps.all()[0]);
        const RouteRequest request{
            .start = {at(west(permit))},
            .waypoints = {stop(east(permit))},
            .profile = m_car,
            .departure = Clock::now()};
        const RoutingBackend::Answer answer =
            routing.calculate({.request = request, .chosen = router.result(), .stay = 50, .wantsMore = true}, nullptr);
        QCOMPARE(note_of(answer.route), note);
        const std::optional<RouteResult> usual = answer.more->next(nullptr);
        QVERIFY(usual && usual->isUsual && is_around(*usual));
        QVERIFY(!answer.more->next(nullptr));
        /* another trip starts over */
        router.setDestination(stop({permit, -30.057}), false);
        QVERIFY(is_around(*router.result()));
    }

    /** A vehicle that comes at the right time isn't told anything */
    void arrivesInTime() {
        set_clock("2027-01-13T06:50:00");
        Router router;
        use(router, west(permit), east(permit), 0);
        QVERIFY(!is_around(*router.result()));
        QSignalSpy changes(&router, &Router::routeChanged);
        for (int i = 0; i < 40; i++) {
            Clock::set(Clock::now().addSecs(5));
            router.setPosition(at({permit, -30.099 + i * 0.001}), projection_mg, false);
        }
        QCOMPARE(changes.size(), 0);
    }

    /** The driver has made a break */
    void changesOnceBeforeItIsClosed() {
        set_clock("2027-01-13T06:50:00");
        Router router;
        Navigation navigation;
        navigation.setRouter(&router);
        use(router, west(permit), east(permit), 0);
        QVERIFY(!is_around(*router.result()));
        QSignalSpy changes(&router, &Router::routeChanged), prompts(&navigation, &Navigation::announceRequested);
        std::vector<QTime> times;
        const Point2i place = at({permit, -30.095});
        for (int i = 0; i < 20 * 60; i++) {
            Clock::set(Clock::now().addSecs(1));
            /* a vehicle that stands has no new positions */
            if (i % 2)
                router.setPosition(place, projection_mg, false);
            else
                router.setStanding(false);
            if (static_cast<std::size_t>(changes.size()) > times.size()) times.push_back(Clock::now().time());
        }
        QCOMPARE(times.size(), 1);
        QVERIFY2(times[0] > QTime(6, 57) && times[0] < QTime(6, 59, 30), qPrintable(times[0].toString()));
        QVERIFY(is_around(*router.result()));
        QVERIFY(router.result()->closedAhead);
        const QString text = "New route: no through traffic from 07:00";
        QCOMPARE(router.result()->closedAhead->changeText(true), text);
        QCOMPARE(std::ranges::count(prompts, text, [](const QVariantList &args) { return args[0].toString(); }), 1);
        /* the next one has another reason */
        router.computeSync();
        QVERIFY(!router.result()->closedAhead);
    }

    /** Somebody with a permit still has the other way then. Who looks at both routes isn't told again. */
    void offersTheClosedStreetOnTheWay() {
        set_clock("2027-01-13T06:50:00");
        Router router;
        Navigation navigation;
        navigation.setRouter(&router);
        use(router, west(permit), east(permit));
        QCOMPARE(router.routes().size(), 1);
        QSignalSpy prompts(&navigation, &Navigation::announceRequested);
        const QString text = "New route: no through traffic from 07:00";
        const auto told = [&] {
            return std::ranges::count(prompts, text, [](const QVariantList &args) { return args[0].toString(); });
        };
        QCOMPARE(navigation.routeNotice(), QString());
        while (Clock::now().time() < QTime(7, 5)) {
            Clock::set(Clock::now().addSecs(5));
            router.setStanding(false);
        }
        const auto routes = router.routes();
        QCOMPARE(routes.size(), 2);
        QCOMPARE(routes[0], router.result());
        QVERIFY(is_around(*routes[0]) && !is_around(*routes[1]));
        QCOMPARE(note_of(*routes[1]), note);
        QCOMPARE(told(), 1);
        QCOMPARE(navigation.routeNotice(), text);
        QVERIFY(router.chooseRoute(routes[1]->number, false));
        QCOMPARE(navigation.routeNotice(), QString());
        QVERIFY(router.chooseRoute(routes[0]->number, false));
        QCOMPARE(router.result(), routes[0]);
        QCOMPARE(told(), 1);
        QCOMPARE(navigation.routeNotice(), QString());
    }

    /** The driver may use the street, so nothing changes for him */
    void isQuietAboutTheStreetOfTheDestination_data() {
        QTest::addColumn<double>("row");
        QTest::addColumn<QString>("time");
        QTest::addRow("permit") << permit << "2027-01-13T06:50:00";
        QTest::addRow("only destinations") << market << "2027-01-13T06:50:00";
        QTest::addRow("school") << school << "2027-01-13T07:50:00";
        QTest::addRow("opens") << permit << "2027-01-13T18:50:00";
    }
    void isQuietAboutTheStreetOfTheDestination() {
        QFETCH(double, row);
        QFETCH(QString, time);
        for (const GeoCoord &from : {west(row), east(row)}) {
            set_clock(qPrintable(time));
            Router router;
            use(router, from, {row, -30.0785});
            QVERIFY(!is_around(*router.result()));
            QSignalSpy changes(&router, &Router::routeChanged);
            for (int i = 0; i < 20 * 60 / 5; i++) {
                Clock::set(Clock::now().addSecs(5));
                router.setStanding(false);
            }
            QCOMPARE(changes.size(), 0);
        }
    }

    /** The street is still closed when a fast driver gets there, although it was planned to be open */
    void changesIfTheVehicleIsTooEarly() {
        set_clock("2027-01-13T18:59:25");
        Router router;
        Navigation navigation;
        navigation.setRouter(&router);
        use(router, west(permit), east(permit));
        QVERIFY(!is_around(*router.result()));
        QCOMPARE(router.routes().size(), 1);
        QSignalSpy changes(&router, &Router::routeChanged);
        /* three times as fast as planned */
        for (double lng = -30.099; lng < -30.081 && changes.empty(); lng += 0.0005) {
            Clock::set(Clock::now().addSecs(1));
            router.setPosition(at({permit, lng}), projection_mg, false);
        }
        QCOMPARE(changes.size(), 1);
        QVERIFY(Clock::now().time() < QTime(19, 0));
        QVERIFY(is_around(*router.result()));
        QCOMPARE(navigation.routeNotice(), QString("New route: no through traffic until 19:00"));
        QCOMPARE(router.routes().size(), 2);
        QCOMPARE(note_of(*router.routes()[1]), note);
        /* it isn't changed back when it is open, he has gone round already */
        for (int i = 0; i < 60; i++) {
            Clock::set(Clock::now().addSecs(5));
            router.setStanding(false);
        }
        QCOMPARE(changes.size(), 1);
    }

    /** A vehicle that is as fast as planned stays on its way */
    void arrivesAfterItIsOpened() {
        set_clock("2027-01-13T18:59:25");
        Router router;
        use(router, west(permit), east(permit));
        QSignalSpy changes(&router, &Router::routeChanged);
        const int seconds = router.result()->totalTime / 10;
        for (int i = 0; i < seconds; i += 5) {
            Clock::set(Clock::now().addSecs(5));
            router.setPosition(at({permit, -30.099 + 0.043 * i / seconds}), projection_mg, false);
        }
        QCOMPARE(changes.size(), 0);
    }

    /** He is told, but the route stays because there is no other one */
    void tellsThatThereIsNoOtherWay() {
        set_clock("2027-01-13T06:50:00");
        Router router;
        use(router, west(permit), yard(permit), 0);
        QCOMPARE(note_of(*router.result()), QString());
        QSignalSpy changes(&router, &Router::routeChanged);
        for (int i = 0; i < 20 * 60; i++) {
            Clock::set(Clock::now().addSecs(1));
            router.setStanding(false);
        }
        QCOMPARE(changes.size(), 1);
        QCOMPARE(note_of(*router.result()), note);
        QVERIFY(router.result()->closedAhead);
        QCOMPARE(
            router.result()->closedAhead->changeText(false),
            QString("No through traffic from 07:00, and there is no other way"));
    }

    /** Every time that a route is calculated around the limit, the last answer stays the same */
    void doesNotJumpAtTheLimit() {
        set_clock("2027-01-13T06:50:00");
        Router router;
        use(router, west(permit), east(permit), 0);
        int changes = 0;
        bool last = is_around(*router.result());
        for (int i = 0; i < 90; i++) {
            Clock::set(Clock::now().addSecs(10));
            router.computeSync();
            const bool next = is_around(*router.result());
            changes += next != last;
            last = next;
        }
        QCOMPARE(changes, 1);
        QVERIFY(last);
    }

    /** The other direction of the change needs no message, the next route is just better */
    void opensAgain() {
        set_clock("2027-01-13T18:50:00");
        Router router;
        use(router, west(permit), east(permit), 0);
        QVERIFY(is_around(*router.result()));
        QVERIFY(router.result()->closures.empty());
        set_clock("2027-01-13T19:00:00");
        router.computeSync();
        QVERIFY(!is_around(*router.result()));
        QVERIFY(!router.result()->closedAhead);
    }

    /** The package tells which clock counts, not the device. Without a known zone every restriction counts. */
    void usesTheZoneOfThePackage() {
        const auto around = [&](const Map &map, const char *time) {
            const RouteRequest request{
                .start = {at(west(permit))},
                .waypoints = {stop(east(permit))},
                .profile = m_car,
                .departure = QDateTime::fromString(QString(time) + 'Z', Qt::ISODate)};
            return is_around(PackageRouting(map).calculate({.request = request}, nullptr).route);
        };
        const Map tokyo = package("tokyo", "Asia/Tokyo"), nowhere = package("nowhere", "Nowhere/Land");
        QVERIFY(tokyo && nowhere);
        QVERIFY(around(tokyo, "2027-01-13T00:00:00"));  /* 9:00 */
        QVERIFY(!around(tokyo, "2027-01-13T12:00:00")); /* 21:00 */
        QVERIFY(around(nowhere, "2027-01-13T00:00:00"));
        QVERIFY(around(nowhere, "2027-01-13T12:00:00"));
        const RouteRequest request{.start = {at(west(permit))}, .waypoints = {stop(east(permit))}, .profile = m_car};
        QVERIFY(is_around(PackageRouting(m_maps.all()[0]).calculate({.request = request}, nullptr).route));
    }

    void hasTexts() {
        StreetClosure closure{.local_from = QTime(7, 0), .local_to = QTime(19, 0)};
        QCOMPARE(closure.text(), note);
        closure.reason = StreetClosure::Reason::Permit;
        QCOMPARE(closure.text(), QStringLiteral("Permit needed 07:00\u201319:00"));
        closure.local_to = {}; /* it is too far away */
        QCOMPARE(closure.text(), QString("Permit needed at certain times"));
        closure.local_from = closure.local_to = QTime(0, 0); /* the whole day */
        QVERIFY(!closure.hasHours());
        QVERIFY(StreetClosure().changeText(true).isEmpty());

        StreetClosure early{.active = false, .local_opened = QTime(19, 0)};
        QCOMPARE(early.changeText(true), QString("New route: no through traffic until 19:00"));
        QCOMPARE(early.changeText(false), QString("No through traffic until 19:00, and there is no other way"));
        early.reason = StreetClosure::Reason::Permit;
        QCOMPARE(early.changeText(true), QString("New route: permit needed until 19:00"));

        /* several ones with other hours have none */
        RouteResult route;
        StreetClosure first{.local_from = QTime(7, 0), .local_to = QTime(19, 0)}, second = first;
        route.closures = {{0, first}, {3, second}};
        QCOMPARE(route.activeClosure()->text(), note);
        route.closures[1].closure.local_to = QTime(20, 0);
        QCOMPARE(route.activeClosure()->text(), QString("No through traffic at certain times"));
        QCOMPARE(route.activeClosure(1)->text(), QStringLiteral("No through traffic 07:00\u201320:00"));
        route.closures[1].closure.active = false;
        QCOMPARE(route.activeClosure()->text(), note);
        QVERIFY(!route.activeClosure(1));
    }
};

QTEST_GUILESS_MAIN(TestPackageHours)
#include "testPackageHours.moc"
