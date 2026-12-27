#include <QSignalSpy>
#include <QTest>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <optional>
#include <random>
#include <vector>

#include "config_loader.h"
#include "core/along_route.h"
#include "core/clock.h"
#include "core/geometry.h"
#include "core/route_corridor.h"
#include "core/router.h"
#include "core/search_service.h"
#include "core/stop_detour.h"
#include "core/stop_position.h"
#include "core/vehicle_profile.h"
#include "index_map.h"
#include "indexed_package.h"
#include "sanitizers.h"
#include "street_network.h"

/** Places along a route: how far away they are, which ones are found, and how much longer the trip takes with them */
class TestAlongRoute : public QObject {
    Q_OBJECT

    VehicleProfile m_car;
    std::shared_ptr<StreetNetwork> m_country = country();

    static constexpr double lat = 48.1;
    static Point2i at(double latitude, double lng) { return *from_geo(projection_mg, {latitude, lng}); }

    /** The areas beside the motorway, for the direction to the east and the one to the west */
    static constexpr GeoCoord east_services{lat - 0.0008, 11.65}, west_services{lat + 0.0018, 11.65};
    /** Where the motorway can be left. Degrees are 74 km. */
    static constexpr double exits[] = {11.52, 11.60, 11.70, 11.80};

    /**
     * A road to a motorway with four exits, and one behind it. The motorway has a street for each direction, and
     * between two exits there is a service area at each of them.
     */
    static std::shared_ptr<StreetNetwork> country() {
        auto map = std::make_shared<StreetNetwork>();
        const double other = lat + 0.001;
        const auto street = [&](ItemType type, const std::vector<Point2i> &line, int flags = AF_ALL) {
            map->add({.type = type, .coords = line, .flags = flags});
        };
        street(type_street_4_land, {at(lat, 11.45), at(lat, exits[0])});
        street(type_street_4_land, {at(lat, exits[3]), at(lat, 11.85)});
        const std::vector<double> nodes = {exits[0], exits[1], 11.649, 11.651, exits[2], exits[3]};
        for (std::size_t i = 1; i < nodes.size(); i++) {
            street(type_highway_land, {at(lat, nodes[i - 1]), at(lat, nodes[i])}, AF_ALL | AF_ONEWAY);
            street(type_highway_land, {at(other, nodes[i]), at(other, nodes[i - 1])}, AF_ALL | AF_ONEWAY);
        }
        for (const double exit : exits) street(type_ramp, {at(lat, exit), at(other, exit)});
        const auto services = [&](double begin, double end, double road, double place) {
            street(type_ramp, {at(road, begin), at(place, 11.65)}, AF_ALL | AF_ONEWAY);
            street(type_ramp, {at(place, 11.65), at(road, end)}, AF_ALL | AF_ONEWAY);
        };
        services(11.649, 11.651, lat, east_services.lat);
        services(11.651, 11.649, other, west_services.lat);
        return map;
    }

    struct Trip {
        Router router;
        explicit Trip(
            const VehicleProfile &car, std::shared_ptr<MapDriver> map, Point2i start,
            const std::vector<Point2i> &stops) {
            router.setMaps(MapCollection({Map(std::move(map), {})}));
            router.setProfile(&car);
            router.setPosition(start, projection_mg);
            std::vector<RouteWaypoint> waypoints;
            for (const Point2i &stop : stops) waypoints.push_back({stop, projection_mg, {}});
            router.setDestinations(waypoints, false);
        }
        RoutePlan plan() const { return *router.plan(); }
        /** The whole trip, in seconds */
        std::optional<double> seconds() const {
            const auto route = router.result();
            return route->status == RouteStatus::Done ? std::optional(route->totalTime / 10.) : std::nullopt;
        }
    };
    /** From the road before the motorway to the one behind it */
    Trip trip(double begin = 11.46) const { return Trip(m_car, m_country, at(lat, begin), {at(lat, 11.84)}); }

    static std::optional<StopDetour> detour_to(const RoutePlan &plan, const RouteCorridor &corridor, Point2i place) {
        const auto spot = corridor.find(place);
        return spot ? calculate_detour(plan, corridor, place, *spot, nullptr) : std::nullopt;
    }

    static MemoryPlaceIndex::Entry &fuel(IndexMap &map, double latitude, double lng, const QString &name) {
        return map.index.add(
            {.type = PlaceIndex::Type::Poi, .tag = "amenity=fuel", .names = {name}, .position = {latitude, lng}});
    }
    static Map package(const std::shared_ptr<IndexMap> &map) {
        return IndexMap::package(map, "Sampleland", {.lat = 47.6, .lng = 11.2}, 1);
    }
    static QStringList names(const AlongResults &results) {
        QStringList ret;
        for (const PlaceAlong &place : results.places) ret += place.place.name;
        return ret;
    }
    static AlongResults find(const RoutePlan &plan, const Map &map, const AlongRequest &request) {
        return find_along_route(
            MapCollection({map}), request, RouteCorridor(plan.route, plan.progress), plan.request.departure, nullptr);
    }

   private slots:
    void initTestCase() {
        NavitVehicleProfilesConfig config;
        QVERIFY(ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config));
        m_car = VehicleProfile::fromConfig(config).front();
        QCOMPARE(m_car.name, "car");
    }

    void knowsTheSideOfTheMotorway() {
        const Trip there = trip();
        QVERIFY(there.router.hasPlan());
        const RoutePlan plan = there.plan();
        const RouteCorridor corridor(plan.route, plan.progress);
        const Point2i here = at(east_services.lat, east_services.lng),
                      beyond = at(west_services.lat, west_services.lng);

        const auto east = corridor.find(here), west = corridor.find(beyond);
        QVERIFY(east && west);
        QVERIFY(east->beside < 150 && west->beside < 300);
        QVERIFY2(east->detour < 60, qPrintable(QString::number(east->detour)));
        QVERIFY2(west->detour > east->detour + 60, qPrintable(QString::number(west->detour)));

        const auto toEast = detour_to(plan, corridor, here), toWest = detour_to(plan, corridor, beyond);
        QVERIFY(toEast && toEast->isReachable && toWest && toWest->isReachable);
        QVERIFY2(toEast->seconds < 30, qPrintable(QString::number(toEast->seconds)));
        /* to the next exit, back on the other side, and there once more */
        QVERIFY2(toWest->seconds > 300, qPrintable(QString::number(toWest->seconds)));
        for (const auto &[place, detour] : {std::pair(here, *toEast), std::pair(beyond, *toWest)}) {
            const Trip with(m_car, m_country, at(lat, 11.46), {place, at(lat, 11.84)});
            QVERIFY(std::abs(detour.seconds - (*with.seconds() - *there.seconds())) <= 3);
            /* the first leg ends at the place */
            int arrival = 0;
            for (const RouteSegment &segment : with.router.result()->segments)
                if (segment.legIndex == 0) arrival += segment.duration;
            QVERIFY(std::abs(detour.arrival - arrival / 10.) <= 3);
        }
    }

    void onlyLooksAhead() {
        Trip car = trip();
        const Point2i behind = at(lat + 0.002, 11.47), ahead = at(lat + 0.002, 11.83);
        const auto isInCorridor = [&](Point2i place) {
            const RoutePlan plan = car.plan();
            return RouteCorridor(plan.route, plan.progress).find(place).has_value();
        };
        QVERIFY(isInCorridor(behind));
        QVERIFY(isInCorridor(ahead));
        QVERIFY(!isInCorridor(at(lat + 0.06, 11.60))); /* 6.7 km */
        const double before = RouteCorridor(car.plan().route, car.plan().progress).begin();
        for (double lng = 11.46; lng < 11.75; lng += 0.005) car.router.setPosition(at(lat, lng), projection_mg);
        QVERIFY(!isInCorridor(behind));
        QVERIFY(isInCorridor(ahead));
        const RouteCorridor corridor(car.plan().route, car.plan().progress);
        QVERIFY(corridor.begin() > before + 20'000);
        QVERIFY(corridor.find(ahead)->leave > corridor.begin());
        for (const CoordRect &area : corridor.areas()) QVERIFY(!area.contains(behind));
    }

    /** It is in the corridor, but nobody wants to turn around for it */
    void leavesOutWhatIsBehind() {
        auto map = std::make_shared<IndexMap>();
        fuel(*map, lat + 0.001, 11.50, "Behind");
        fuel(*map, lat + 0.003, 11.53, "Ahead");
        Trip car = trip();
        const auto list = [&] { return names(find(car.plan(), package(map), {.categories = {"fuel"}})); };
        const auto isBehind = [&](double lng) {
            const RoutePlan plan = car.plan();
            const auto spot = RouteCorridor(plan.route, plan.progress).find(at(lat + 0.001, lng));
            return spot && spot->isBehind;
        };
        QCOMPARE(list(), QStringList({"Behind", "Ahead"}));
        QVERIFY(!isBehind(11.50));
        /* the driver sees it beside him */
        for (double lng = 11.46; lng < 11.5005; lng += 0.005) car.router.setPosition(at(lat, lng), projection_mg);
        car.router.setPosition(at(lat, 11.501), projection_mg);
        QCOMPARE(list(), QStringList("Ahead"));
        QVERIFY(isBehind(11.50) && !isBehind(11.5015));
        /* a new route that begins there knows nothing about the way before it */
        const RoutePlan rest = trip(11.51).plan();
        QCOMPARE(names(find(rest, package(map), {.categories = {"fuel"}})), QStringList("Ahead"));

        /* the first streets of a route can lead around a house */
        auto corner = country();
        corner->add({.type = type_street_4_land, .coords = {at(lat, 11.48), at(lat - 0.002, 11.48)}});
        corner->add({.type = type_street_4_land, .coords = {at(lat - 0.002, 11.48), at(lat - 0.002, 11.47)}});
        const Trip around(m_car, corner, at(lat - 0.002, 11.478), {at(lat, 11.84)});
        QCOMPARE(around.router.result()->status, RouteStatus::Done);
        const RoutePlan plan = around.plan();
        const RouteCorridor corridor(plan.route, plan.progress);
        QVERIFY(!corridor.find(at(lat, 11.50))->isBehind);
        QVERIFY(corridor.find(at(lat - 0.02, 11.47))->isBehind);
    }

    /** After one tap the driver goes back to the list for the next stop */
    void leavesOutTheStops() {
        auto map = std::make_shared<IndexMap>();
        fuel(*map, lat + 0.0005, 11.47, "First");
        fuel(*map, lat + 0.0005, 11.50, "Second");
        /* the same one, as a point and as an area */
        fuel(*map, lat + 0.0005, 11.5005, "Second");
        fuel(*map, lat + 0.0005, 11.8405, "Last");
        Trip car = trip();
        const auto list = [&] { return names(find(car.plan(), package(map), {.categories = {"fuel"}})); };
        QCOMPARE(list(), QStringList({"First", "Second", "Last"}));
        const RouteWaypoint end{at(lat + 0.0005, 11.8405), projection_mg, "Anything"};
        car.router.setDestinations(
            {{at(lat + 0.0005, 11.50), projection_mg, "Second, Valley Road, Sampleton"}, end}, false);
        QCOMPARE(car.router.result()->status, RouteStatus::Done);
        QCOMPARE(list(), QStringList("First"));
    }

    /** The router leads to the closest street, and the driver walks from there. Nobody can drive to a petrol station
     * like that, so the list has to know how far it is. */
    void mountainsCanBeStops() {
        const Trip car = trip();
        const Point2i top = at(lat - 0.02, 11.55);
        const auto detour = detour_to(car.plan(), RouteCorridor(car.plan().route, car.plan().progress), top);
        QVERIFY(detour && detour->isReachable);
        QVERIFY2(std::abs(detour->missing - 2224) < 30, qPrintable(QString::number(detour->missing)));
        const Trip with(m_car, m_country, at(lat, 11.46), {top, at(lat, 11.84)});
        QVERIFY(std::abs(detour->seconds - (*with.seconds() - *car.seconds())) <= 3);
        const auto near = detour_to(
            car.plan(), RouteCorridor(car.plan().route, car.plan().progress), at(east_services.lat, east_services.lng));
        QVERIFY(near && near->missing < 20);
    }

    /** While the vehicle drives, the detour is the same until it has passed the place where it has to turn off */
    void knowsWhereTheWayBegins() {
        Trip car = trip();
        const Point2i place = at(west_services.lat, west_services.lng);
        const auto now = [&] {
            const RoutePlan plan = car.plan();
            return *detour_to(plan, RouteCorridor(plan.route, plan.progress), place);
        };
        const StopDetour first = now();
        QVERIFY(first.isReachable);
        /* over the next exit behind it, or over one that is before it */
        const double degree = map_distance(projection_mg, at(lat, 11), at(lat, 12)), start = 11.46;
        const double exit = start + first.leave / degree;
        QVERIFY2(exit > 11.51 && exit < 11.81, qPrintable(QString::number(exit)));
        const auto driveTo = [&](double lng) {
            const RouteState state = car.router.state();
            for (double at_lng = to_geo(projection_mg, state.progress.position).lng; at_lng < lng; at_lng += 0.004)
                car.router.setPosition(at(lat, at_lng), projection_mg);
            car.router.setPosition(at(lat, lng), projection_mg);
        };
        driveTo(exit - 0.003);
        QVERIFY(std::abs(now().seconds - first.seconds) <= 2);
        QVERIFY(std::abs(now().leave - first.leave) <= 20);
        driveTo(exit + 0.003);
        QVERIFY(!now().isReachable || now().leave > first.leave);

        /* the list asks for it again, and the area is behind the vehicle by now. Another place is still ahead. */
        const Point2i ahead = at(lat + 0.003, 11.83);
        SearchService service;
        QSignalSpy finished(&service, &SearchService::finished), detours(&service, &SearchService::detourFound);
        service.updateDetours(car.plan(), {{3, place}, {5, ahead}});
        QVERIFY(finished.wait(10'000 * slower));
        QCOMPARE(detours.size(), 2);
        QCOMPARE(detours[0][0].toInt(), 3);
        QVERIFY(!detours[0][1].value<StopDetour>().isReachable);
        QCOMPARE(detours[1][0].toInt(), 5);
        QVERIFY(detours[1][1].value<StopDetour>().isReachable);
    }

    /** In a slow town a straight line from the first crossing would be faster than the route. But the place is still at
     * the other end of the town. */
    void placesInASlowTown() {
        auto town = std::make_shared<StreetNetwork>();
        for (int i = 0; i < 20; i++)
            town->add(
                {.type = type_living_street,
                 .coords = {at(lat, 11.45 + 0.002 * i), at(lat, 11.452 + 0.002 * i)},
                 .flags = AF_ALL});
        const Trip car(m_car, town, at(lat, 11.4505), {at(lat, 11.4895)});
        const RoutePlan plan = car.plan();
        const RouteCorridor corridor(plan.route, plan.progress);
        const auto spot = corridor.find(at(lat + 0.001, 11.485));
        QVERIFY(spot);
        QVERIFY(std::abs(spot->nearest - 2560) < 20);
        QCOMPARE(spot->leave, spot->nearest);
        QCOMPARE(spot->comeBack, spot->nearest);
        QVERIFY(std::abs(spot->place - spot->nearest - 111) < 5);
        QVERIFY(spot->detour > 20);
    }

    /** The way goes to the first stop and back on the same road: the straight lines don't know that */
    void findsThePositionAmongTheStops() {
        const std::vector<Point2i> stops = {at(lat, 11.84), at(west_services.lat, 11.65), at(lat, 11.46)};
        const Trip car(m_car, m_country, at(lat, 11.455), stops);
        QCOMPARE(car.router.result()->status, RouteStatus::Done);
        const RoutePlan plan = car.plan();
        QCOMPARE(best_stop_position(plan, {at(east_services.lat, 11.65), projection_mg}), 0);
        QCOMPARE(best_stop_position(plan, {at(lat + 0.0015, 11.75), projection_mg}).value_or(-1) <= 1, true);
        QCOMPARE(best_stop_position(plan, {at(lat + 0.1, 11.65), projection_mg}), std::nullopt);
    }

    /** The local calculation has to be the same as one of the whole trip */
    void detoursAreExact() {
        const auto map = StreetNetwork::random(5, 60);
        std::mt19937 random(3);
        std::vector<double> errors;
        for (int i = 0; i < 40; i++) {
            const auto anywhere = [&] { return map->middle(std::uniform_int_distribution<int>(0, 6000)(random)); };
            const Point2i start = anywhere(), end = anywhere();
            const Trip without(m_car, map, start, {end});
            if (!without.seconds() || !without.router.hasPlan()) continue;
            const RoutePlan plan = without.plan();
            const RouteCorridor corridor(plan.route, plan.progress);
            for (int j = 0; j < 40; j++) {
                const Point2i place = anywhere();
                const auto detour = detour_to(plan, corridor, place);
                if (!detour) continue;
                const Trip with(m_car, map, start, {place, end});
                QCOMPARE(detour->isReachable, with.seconds().has_value());
                if (detour->isReachable)
                    errors.push_back(std::abs(detour->seconds - (*with.seconds() - *without.seconds())));
            }
        }
        QVERIFY2(errors.size() > 100, qPrintable(QString::number(errors.size())));
        std::ranges::sort(errors);
        const auto part = [&](double share) { return errors[static_cast<std::size_t>(share * (errors.size() - 1))]; };
        qInfo(
            "%zu detours, error in s: median %.1f, 90 %% %.1f, worst %.1f", errors.size(), part(0.5), part(0.9),
            part(1));
        QVERIFY(part(0.5) < 5);
        QVERIFY(part(0.9) < 60);
    }

    /** Not ten of the first town */
    void placesAreSpread() {
        auto map = std::make_shared<IndexMap>();
        for (int i = 0; i < 60; i++)
            fuel(*map, lat + 0.0005 * (i % 6), 11.47 + 0.0005 * i, QStringLiteral("Town %1").arg(i));
        fuel(*map, lat - 0.001, 11.65, "Services");
        fuel(*map, lat + 0.003, 11.803, "Exit");
        fuel(*map, lat + 0.002, 11.83, "Village");
        fuel(*map, lat + 0.08, 11.65, "Far away");
        const RoutePlan plan = trip().plan();
        const AlongResults results = find(plan, package(map), {.categories = {"fuel"}, .limit = 6});
        QCOMPARE(results.route, plan.route->number);
        QVERIFY(results.isComplete);
        QCOMPARE(results.places.size(), std::size_t(6));
        const QStringList found = names(results);
        QVERIFY(found.contains("Services") && found.contains("Exit") && found.contains("Village"));
        QCOMPARE(found.filter("Town").size(), 3);
        QVERIFY(std::ranges::is_sorted(results.places, {}, &PlaceAlong::distance));
        QCOMPARE(found.last(), "Village");

        /* a driver, and somebody who is nearly there */
        QCOMPARE(find(plan, package(map), {.categories = {"fuel"}, .limit = 2}).places.size(), std::size_t(2));
        const RoutePlan rest = trip(11.81).plan();
        /* the exit is half a kilometer behind him */
        QCOMPARE(names(find(rest, package(map), {.categories = {"fuel"}})), QStringList("Village"));
        QVERIFY(find(plan, package(map), {}).places.empty());
        QVERIFY(find(plan, package(map), {.categories = {"parking"}}).places.empty());

        /* the name of one, the kind of place in other words, and something that isn't there */
        QCOMPARE(names(find(plan, package(map), {.text = "village"})), QStringList("Village"));
        QCOMPARE(find(plan, package(map), {.text = "petrol station"}).places.size(), std::size_t(10));
        QVERIFY(find(plan, package(map), {.text = "harbour"}).places.empty());

        map->index.is_broken = true;
        const AlongResults broken = find(plan, package(map), {.categories = {"fuel"}});
        QVERIFY(broken.places.empty() && !broken.isComplete);
        QCOMPARE(broken.failed, QStringList("Sampleland"));
    }

    void prefersWhatIsOpenThen() {
        auto map = std::make_shared<IndexMap>();
        const auto add = [&](double lng, const char *name, const char *hours) {
            MemoryPlaceIndex::Entry &entry = fuel(*map, lat - 0.001, lng, name);
            entry.details.push_back({.poi = entry.row.id, .key = "hours", .value = hours});
        };
        add(11.82, "Closed", "540-541");
        add(11.83, "Open", "0-10080");
        const Map hours = IndexedPackage::of(
            std::shared_ptr<const PlaceIndex>(map, &map->index),
            {{{.lat = 47.6, .lng = 11.2}, {.lat = 48.6, .lng = 12.2}}});
        Clock::set(QDateTime::fromString("2026-11-18T12:00:00Z", Qt::ISODate));
        const RoutePlan plan = trip().plan();
        Clock::set({});
        QCOMPARE(names(find(plan, hours, {.categories = {"fuel"}, .limit = 1})), QStringList("Open"));
        /* it is still better than nothing, and the list tells it */
        QCOMPARE(names(find(plan, hours, {.categories = {"fuel"}})), QStringList({"Closed", "Open"}));
    }

    /** The other maps have to be read, but only near the route */
    void searchesMapsWithoutIndex() {
        auto map = country();
        for (const double lng : {11.47, 11.65, 11.83})
            map->add({.type = type_poi_fuel, .coords = {at(lat + 0.001, lng)}});
        map->add({.type = type_poi_fuel, .coords = {at(lat + 0.1, 11.65)}});
        map->add({.type = type_poi_shopping, .coords = {at(lat + 0.001, 11.6)}});
        const RoutePlan plan = trip().plan();
        const AlongResults results = find(plan, Map(map, {}), {.categories = {"fuel"}});
        QCOMPARE(results.places.size(), std::size_t(3));
        QVERIFY(results.isComplete);
        QVERIFY(results.places[0].distance < 5'000 && results.places[2].distance > 20'000);
    }

    void tellsDetoursOneByOne() {
        auto map = std::make_shared<IndexMap>();
        fuel(*map, east_services.lat, east_services.lng, "East");
        fuel(*map, west_services.lat, west_services.lng, "West");
        /* the other one of both would be left out, they are 300 m apart */
        const RoutePlan plan = trip().plan();
        SearchService service;
        QSignalSpy finished(&service, &SearchService::finished), detours(&service, &SearchService::detourFound);
        std::vector<AlongResults> results;
        connect(&service, &SearchService::alongFound, &service, [&](const AlongResults &found) {
            QVERIFY(detours.isEmpty());
            results.push_back(found);
        });
        service.searchAlong(MapCollection({package(map)}), {.categories = {"fuel"}}, plan);
        QVERIFY(finished.wait(10'000 * slower));
        QCOMPARE(results.size(), std::size_t(1));
        QCOMPARE(results[0].places.size(), std::size_t(2));
        QCOMPARE(detours.size(), 2);
        for (const auto &detour : detours) {
            const PlaceAlong &place = results[0].places[detour[0].toInt()];
            const auto seconds = detour[1].value<StopDetour>().seconds;
            QVERIFY(place.place.name == "East" ? seconds < 30 : seconds > 300);
        }

        /* the card of a place */
        std::optional<StopOnRoute> last;
        connect(&service, &SearchService::stopFound, &service, [&](const StopOnRoute &stop) { last = stop; });
        service.findStop(plan, west_services);
        QVERIFY(finished.wait(10'000 * slower));
        QVERIFY(last && last->detour && last->detour->seconds > 300);
        last.reset();
        service.findStop(plan, {.lat = lat + 0.1, .lng = 11.65});
        QVERIFY(finished.wait(10'000 * slower));
        QVERIFY(!last);
    }

    /** The route ends, the maps are swapped or the program ends while something is searched */
    void canEndAtAnyTime() {
        auto index = std::make_shared<IndexMap>();
        for (int i = 0; i < 200; i++) fuel(*index, lat + 0.0005, 11.46 + 0.0018 * i, QString::number(i));
        for (int i = 0; i < 40; i++) {
            Trip car = trip();
            auto service = std::make_unique<SearchService>();
            const QSignalSpy found(service.get(), &SearchService::alongFound);
            service->searchAlong(MapCollection({package(index)}), {.categories = {"fuel"}}, car.plan());
            QTest::qWait(i % 5);
            car.router.setMaps({});
            car.router.setDestinations({});
            if (i % 2) {
                service->cancel();
                const qsizetype before = found.size();
                QTest::qWait(1);
                QCOMPARE(found.size(), before);
            }
            service.reset();
        }
    }
};

QTEST_GUILESS_MAIN(TestAlongRoute)
#include "testAlongRoute.moc"
