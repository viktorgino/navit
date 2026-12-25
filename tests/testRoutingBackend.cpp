#include <QTest>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <thread>
#include <utility>
#include <vector>

#include "config_loader.h"
#include "core/geometry.h"
#include "core/graph_routing.h"
#include "core/navigation.h"
#include "core/router.h"
#include "core/vehicle_profile.h"
#include "limited_map.h"
#include "street_network.h"

using Route = std::shared_ptr<const RouteResult>;

namespace {

Point2i at(double lng, double lat = 48.1) { return *from_geo(projection_mg, {lat, lng}); }
RouteWaypoint stop(double lng) { return {at(lng), projection_mg, {}}; }

/** Waits, but not forever if something is wrong */
bool wait_until(const std::function<bool()> &condition) {
    for (int i = 0; i < 5000 && !condition(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return condition();
}

/**
 * @brief Calculates routes without any streets, straight from one place to the next one
 *
 * It knows a region, like the data of a map package does.
 */
class InventedBackend : public RoutingBackend {
   public:
    /** What was done with it. It exists longer than the backend. */
    struct Log {
        std::atomic<int> calculations = 0, canceled = 0, attempts = 0;
        std::atomic<bool> closed = false;
        std::atomic<std::thread::id> closedBy;
        std::atomic<bool> usedClosed = false; /**< The backend was gone while something was calculated */
        /** Nothing is finished as long as this is set, unless it is canceled */
        std::atomic<bool> stopped = false, stoppedMore = false;
        std::vector<Task> tasks; /**< Only to be read if nothing is calculated */
    };
    struct Settings {
        double west = 11.50, east = 11.70; /**< The region that it covers */
        QStringList profiles{"car"};
        int others = 0;                /**< How many other routes there are, negative if it can't look for them */
        bool missesBetterOnes = false; /**< The others cost less than the first one */
        QString error = {};
    };

    InventedBackend(Map map, Settings settings) : m_map(std::move(map)), m_settings(std::move(settings)) {}
    ~InventedBackend() override {
        m_log->closedBy = std::this_thread::get_id();
        m_log->closed = true;
    }

    const std::shared_ptr<Log> &log() const { return m_log; }

    bool covers(std::span<const GeoCoord> places) const override {
        return m_map.isEnabled() && std::ranges::all_of(places, [this](const GeoCoord &place) {
                   return place.lng >= m_settings.west && place.lng <= m_settings.east;
               });
    }
    bool hasProfile(const VehicleProfile &profile) const override { return m_settings.profiles.contains(profile.name); }

    Answer calculate(const Task &task, const std::atomic<bool> *canceled) override {
        m_log->tasks.push_back(task);
        ++m_log->calculations;
        Answer ret;
        if (!proceed(*m_log, m_log->stopped, canceled)) return ret;
        ret.route = route(m_map, task.request, 0);
        ret.kept = std::make_shared<const Places>();
        if (!m_settings.error.isEmpty()) {
            ret.route.status = RouteStatus::NotFound;
            ret.route.error = m_settings.error;
            ret.route.segments.clear();
        }
        else if (task.wantsMore && m_settings.others >= 0) {
            ret.more = std::make_shared<Others>(m_map, task.request, m_settings, m_log);
        }
        return ret;
    }

   private:
    struct Places : Kept {
        /** Only the tolls need something new */
        bool fits(const RouteOptions &, const RouteOptions &next) const override {
            return !next.avoid.testFlag(RoadKind::Toll);
        }
    };

    class Others : public MoreRoutes {
       public:
        Others(Map map, RouteRequest request, const Settings &settings, std::shared_ptr<Log> log)
            : m_map(std::move(map)),
              m_request(std::move(request)),
              m_count(settings.others),
              m_isBetter(settings.missesBetterOnes),
              m_log(std::move(log)) {}
        ~Others() override { m_log->usedClosed = m_log->usedClosed || m_log->closed; }

        std::optional<RouteResult> next(const std::atomic<bool> *canceled) override {
            ++m_log->attempts;
            if (!proceed(*m_log, m_log->stoppedMore, canceled) || m_found == m_count) return std::nullopt;
            RouteResult ret = route(m_map, m_request, ++m_found);
            if (m_isBetter) ret.cost /= 2;
            return ret;
        }

       private:
        Map m_map;
        RouteRequest m_request;
        int m_count, m_found = 0;
        bool m_isBetter;
        std::shared_ptr<Log> m_log;
    };

    Map m_map;
    const Settings m_settings;
    std::shared_ptr<Log> m_log = std::make_shared<Log>();

    static bool proceed(Log &log, const std::atomic<bool> &stopped, const std::atomic<bool> *canceled) {
        const auto isCanceled = [&] { return canceled && canceled->load(); };
        wait_until([&] { return !stopped || isCanceled(); });
        if (log.closed) log.usedClosed = true;
        if (isCanceled()) ++log.canceled;
        return !isCanceled();
    }

    /** @param detour The number of the route, each one is longer */
    static RouteResult route(const Map &map, const RouteRequest &request, int detour) {
        RouteResult ret;
        ret.status = RouteStatus::Done;
        ret.pro = request.pro;
        ret.maps = {map};
        ret.startPos = request.start.point;
        ret.waypoints = request.waypoints;
        ret.options = request.options;
        const std::vector<Point2i> places = request.points();
        for (std::size_t i = 0; i + 1 < places.size(); ++i) {
            const Point2i from = places[i], to = places[i + 1];
            const Point2i middle{(from.x + to.x) / 2, (from.y + to.y) / 2 + detour * 500};
            for (const PointList &line : {PointList{from, middle}, PointList{middle, to}}) {
                RouteSegment segment;
                segment.item = {type_street_3_city, 0, static_cast<int>(ret.segments.size()), map.id()};
                segment.coords = line;
                segment.length = static_cast<int>(map_distance(ret.pro, line[0], line[1]));
                segment.speed = 50;
                segment.duration = segment.routeCost = travel_time(segment.length, segment.speed, 0);
                segment.legIndex = static_cast<int>(i);
                segment.names.name = "Invented Road";
                ret.cost += segment.routeCost;
                ret.segments.push_back(std::move(segment));
            }
        }
        ret.finalize();
        return ret;
    }
};

}  // namespace

/** The router with a way to calculate routes that isn't our own one */
class TestRoutingBackend : public QObject {
    Q_OBJECT

    VehicleProfile m_car, m_truck;

    /** A long road to the east */
    static std::shared_ptr<StreetNetwork> road() {
        auto map = std::make_shared<StreetNetwork>();
        for (int i = 0; i < 30; ++i) {
            map->add({.coords = {at(11.50 + i * 0.01), at(11.51 + i * 0.01)}});
            map->add({.coords = {at(11.50 + i * 0.01), at(11.50 + i * 0.01, 48.11)}});
        }
        return map;
    }

    struct Car {
        std::shared_ptr<StreetNetwork> streets = road();
        Map map{streets, {}};
        /** Only has something to draw, the backend knows its streets */
        std::shared_ptr<StreetNetwork> region = std::make_shared<StreetNetwork>();
        Map package = LimitedMap::of(Map(region, {}), {MapUse::Display});
        std::shared_ptr<InventedBackend> backend;
        std::shared_ptr<InventedBackend::Log> log;
        Router router;
        Navigation navigation;
        std::vector<Route> current;      /**< Each time that it has changed */
        std::vector<std::size_t> counts; /**< Of the routes, each time that they have changed */
        std::vector<RouteStatus> statuses;

        explicit Car(const VehicleProfile &profile, InventedBackend::Settings settings = {}, int alternatives = 0)
            : backend(std::make_shared<InventedBackend>(package, std::move(settings))), log(backend->log()) {
            connect(&router, &Router::routeChanged, &router, [this](const Route &route) { current.push_back(route); });
            connect(&router, &Router::routesChanged, &router, [this] { counts.push_back(router.routes().size()); });
            connect(&router, &Router::statusChanged, &router, [this](RouteStatus s) { statuses.push_back(s); });
            navigation.setRouter(&router);
            router.setAlternatives(alternatives);
            router.setMaps(MapCollection({map, package}), {backend});
            router.setProfile(&profile);
            router.setPosition(at(11.51), projection_mg);
        }
        /** Everything was calculated */
        void wait() {
            for (int i = 0; i < 6; ++i) {
                router.waitForIdle();
                QCoreApplication::processEvents();
            }
            QVERIFY(!router.isRunning());
        }
        void goTo(const std::vector<RouteWaypoint> &places) {
            router.setDestinations(places);
            wait();
        }
        bool isInvented() const { return isFrom(package); }
        bool isOurs() const { return isFrom(map); }

       private:
        /** All of it, never a part */
        bool isFrom(const Map &from) const {
            const Route route = router.result();
            return route->status == RouteStatus::Done && !route->segments.empty() &&
                   std::ranges::all_of(
                       route->segments, [&](const RouteSegment &segment) { return segment.item.map == from.id(); });
        }
    };

   private slots:
    void initTestCase() {
        NavitVehicleProfilesConfig config;
        QVERIFY(ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config));
        for (const VehicleProfile &profile : VehicleProfile::fromConfig(config)) {
            if (profile.name == "car") m_car = profile;
            if (profile.name == "Truck") m_truck = profile;
        }
        QVERIFY(!m_car.roads.empty() && !m_truck.roads.empty());
    }

    /** It has to have all of the trip, a route is never put together */
    void isUsedInItsRegion() {
        Car car(m_car);
        car.goTo({stop(11.65)});
        QVERIFY(car.isInvented());
        QCOMPARE(car.streets->areasRead(), 0);
        car.goTo({stop(11.60), stop(11.65)});
        QVERIFY(car.isInvented());
        QCOMPARE(car.router.result()->segments.back().legIndex, 1);
        QCOMPARE(car.navigation.maneuvers().back().action, ManeuverAction::Arrive);

        car.goTo({stop(11.75)});
        QVERIFY(car.isOurs());
        car.goTo({stop(11.75), stop(11.65)});
        QVERIFY(car.isOurs());
        QCOMPARE(car.log->calculations.load(), 2);

        /* the same if somebody waits for it */
        car.router.setDestinations({stop(11.65)}, false);
        QVERIFY(car.isInvented());
    }

    void isUsedForItsVehicles() {
        Car car(m_car);
        car.goTo({stop(11.65)});
        QVERIFY(car.isInvented());
        car.router.setProfile(&m_truck);
        car.wait();
        QVERIFY(car.isOurs());
        car.router.setProfile(&m_car);
        car.wait();
        QVERIFY(car.isInvented());
    }

    void theFirstOneIsPreferred() {
        Car car(m_car);
        const auto small =
            std::make_shared<InventedBackend>(car.package, InventedBackend::Settings{.west = 11.5, .east = 11.6});
        car.router.setMaps(MapCollection({car.map, car.package}), {small, car.backend});
        car.goTo({stop(11.55)});
        QCOMPARE(small->log()->calculations.load(), 1);
        QCOMPARE(car.log->calculations.load(), 0);
        car.goTo({stop(11.65)});
        QCOMPARE(small->log()->calculations.load(), 1);
        QCOMPARE(car.log->calculations.load(), 1);
    }

    /** The user can switch off the map that it belongs to, the router isn't told that */
    void isNotUsedWithoutItsMap() {
        Car car(m_car);
        car.package.setActive(false);
        car.goTo({stop(11.65)});
        QVERIFY(car.isOurs());
        car.package.setActive(true);
        car.goTo({stop(11.60)});
        QVERIFY(car.isInvented());
    }

    /** Without streets for our own one there is no route outside of the region */
    void hasNoRouteAnywhereElse() {
        Car car(m_car);
        car.router.setMaps(MapCollection({car.package}), {car.backend});
        car.goTo({stop(11.75)});
        QCOMPARE(car.router.result()->status, RouteStatus::NotFound);
        QCOMPARE(car.navigation.status(), NavigationStatus::NoRoute);
        car.goTo({stop(11.65)});
        QVERIFY(car.isInvented());
    }

    /** The vehicle leaves the route and then also the region */
    void isAskedAgainAfterLeavingTheRoute() {
        Car car(m_car);
        car.goTo({stop(11.65)});
        car.router.setPosition(at(11.55), projection_mg);
        car.wait();
        QCOMPARE(car.log->calculations.load(), 1);
        QVERIFY(car.router.state().progress.onRoute);

        car.router.setPosition(at(11.55, 48.12), projection_mg);
        car.wait();
        QCOMPARE(car.log->calculations.load(), 2);
        QVERIFY(car.isInvented());

        car.router.setPosition(at(11.72), projection_mg);
        car.wait();
        QCOMPARE(car.log->calculations.load(), 2);
        QVERIFY(car.isOurs());
        car.router.setPosition(at(11.55, 48.12), projection_mg);
        car.wait();
        QCOMPARE(car.log->calculations.load(), 3);
        QVERIFY(car.isInvented());
    }

    /** It gets what it has kept as long as that is for the same trip, and never waits for an answer that is outdated */
    void getsWhatItHasKept() {
        Car car(m_car);
        const auto keeps = [&] { return car.log->tasks.back().kept != nullptr; };
        car.goTo({stop(11.65)});
        QVERIFY(!keeps());
        QCOMPARE(car.statuses, std::vector({RouteStatus::BuildingGraph, RouteStatus::Done}));
        car.statuses.clear();
        car.router.setPosition(at(11.55, 48.12), projection_mg);
        car.wait();
        QVERIFY(keeps());
        QCOMPARE(car.statuses, std::vector({RouteStatus::BuildingPath, RouteStatus::Done}));
        car.router.setOptions({RoadKind::Ferry});
        car.wait();
        QVERIFY(keeps());
        QCOMPARE(car.log->tasks.back().request.options, RouteOptions{RoadKind::Ferry});
        car.router.setOptions({RoadKind::Toll});
        car.wait();
        QVERIFY(!keeps());
        car.goTo({stop(11.60)});
        QVERIFY(!keeps());

        /* a trip that isn't calculated to the end */
        car.log->stopped = true;
        car.router.setDestinations({stop(11.64)});
        QVERIFY(wait_until([&] { return car.log->calculations == 6; }));
        car.router.setTrafficPenalties({{.item = {type_street_3_city, 0, 0, car.package.id()}, .delay = 100}});
        car.log->stopped = false;
        car.wait();
        QVERIFY(!keeps());
        QCOMPARE(car.log->tasks.back().request.penalties.size(), std::size_t(1));
        QCOMPARE(car.log->canceled.load(), 1);
        QCOMPARE(car.log->calculations.load(), 7);
    }

    /** What another one has kept is of no use for ours */
    void ourOwnKeepsItsGraph() {
        const auto streets = road();
        GraphRouting routing({Map(streets, {})});
        QVERIFY(routing.covers(std::vector<GeoCoord>{{0, 0}, {48, 11}}) && routing.hasProfile(m_truck));
        RoutingBackend::Task task{
            .request = {.start = {at(11.51)}, .waypoints = {stop(11.65)}, .profile = m_car}, .wantsMore = true};
        Car other(m_car);
        task.kept = other.backend->calculate(task, nullptr).kept;
        QVERIFY(task.kept);

        const RoutingBackend::Answer first = routing.calculate(task, nullptr);
        QCOMPARE(first.route.status, RouteStatus::Done);
        QVERIFY(first.kept && first.kept != task.kept);
        QCOMPARE(first.route.segments.front().names.name, "Street 2");
        QVERIFY(!first.route.segments.front().branches.empty());
        QVERIFY(first.more && !first.more->next(nullptr));
        const int read = streets->areasRead();

        task.kept = first.kept;
        task.wantsMore = false;
        task.request.start.point = at(11.55);
        const RoutingBackend::Answer second = routing.calculate(task, nullptr);
        QCOMPARE(second.route.status, RouteStatus::Done);
        QCOMPARE(second.kept, first.kept);
        QVERIFY(!second.more);
        QCOMPARE(streets->areasRead(), read);

        QVERIFY(first.kept->fits({}, {RoadKind::Unpaved}));
        QVERIFY(!first.kept->fits({}, {RoadKind::Toll}));
        QVERIFY(first.kept->fits({RoadKind::Toll}, {RoadKind::Motorway}));

        const std::atomic<bool> canceled = true;
        task.kept.reset();
        QVERIFY(!routing.calculate(task, &canceled).kept);
    }

    void isCanceled() {
        Car car(m_car);
        car.log->stopped = true;
        car.router.setDestinations({stop(11.60)});
        QVERIFY(wait_until([&] { return car.log->calculations == 1; }));
        QCOMPARE(car.router.state().status, RouteStatus::BuildingGraph);
        car.router.setDestinations({stop(11.65)});
        QVERIFY(wait_until([&] { return car.log->calculations == 2; }));
        QCOMPARE(car.log->canceled.load(), 1);
        car.log->stopped = false;
        car.wait();
        /* nobody has seen the first one */
        QCOMPARE(car.current.size(), std::size_t(1));
        QCOMPARE(car.router.result()->waypoints, std::vector{stop(11.65)});

        car.log->stopped = true;
        car.router.setDestinations({stop(11.60)});
        QVERIFY(wait_until([&] { return car.log->calculations == 3; }));
        car.router.setDestinations({});
        car.router.waitForIdle();
        QCOMPARE(car.log->canceled.load(), 2);
        QCOMPARE(car.router.state().status, RouteStatus::NoDestination);
    }

    /** The router waits for its thread */
    void routerIsDestroyedDuringTheCalculation() {
        for (const bool more : {false, true}) {
            std::shared_ptr<InventedBackend::Log> log;
            {
                Car car(m_car, {.others = 1}, 2);
                log = car.log;
                (more ? log->stoppedMore : log->stopped) = true;
                car.router.setDestinations({stop(11.65)});
                if (more)
                    QTRY_COMPARE(log->attempts.load(), 1);
                else
                    QVERIFY(wait_until([&] { return log->calculations == 1; }));
            }
            QCOMPARE(log->canceled.load(), 1);
            QVERIFY(log->closed && !log->usedClosed);
        }
    }

    void tellsWhyThereIsNoRoute() {
        const QString error = "There is no street near the destination.";
        Car car(m_car, {.error = error}, 2);
        car.goTo({stop(11.65)});
        QCOMPARE(car.router.state().status, RouteStatus::NotFound);
        QCOMPARE(car.router.result()->error, error);
        QCOMPARE(car.navigation.status(), NavigationStatus::NoRoute);
        QVERIFY(car.router.routes().empty());
        /* Our own one isn't a replacement, it has found a way that the other one knows, too. That one doesn't allow it.
         */
        QVERIFY(car.streets->areasRead() > 0);

        /* outside there is a route, the message was only for the other one */
        car.goTo({stop(11.75)});
        QVERIFY(car.isOurs());
        QCOMPARE(car.router.result()->error, QString());
    }

    /** The other one can't know the way if it leads out of its region */
    void wayLeadsOutOfTheRegion() {
        Car car(m_car, {.error = "There is no route to the destination."}, 2);
        const auto around = std::make_shared<StreetNetwork>();
        around->add({.coords = {at(11.65), at(11.75), at(11.75, 48.2), at(11.55, 48.2), at(11.55)}});
        const Map other(around, {});
        car.router.setMaps(MapCollection({other, car.package}), {car.backend});
        car.router.setPosition(at(11.65), projection_mg);
        car.goTo({stop(11.55)});
        QCOMPARE(car.router.state().status, RouteStatus::Done);
        QVERIFY(car.router.result()->maps == std::vector{other});
        QCOMPARE(car.router.result()->error, QString());
        QCOMPARE(car.router.routes().size(), std::size_t(1));
        QVERIFY(car.log->calculations > 0);
    }

    /** The driver can use the first one before the others are there */
    void otherRoutesComeLater() {
        Car car(m_car, {.others = 5}, 2);
        car.log->stoppedMore = true;
        car.router.setDestinations({stop(11.65)});
        QTRY_VERIFY(!car.current.empty());
        QTRY_COMPARE(car.log->attempts.load(), 1);
        QCOMPARE(car.counts, std::vector<std::size_t>{1});
        car.router.setPosition(at(11.511), projection_mg);
        QCOMPARE(car.log->calculations.load(), 1);
        car.log->stoppedMore = false;
        car.wait();
        QCOMPARE(car.counts, std::vector<std::size_t>({1, 2, 3}));
        QCOMPARE(car.current.size(), std::size_t(1));

        /* the choice is told to the backend when the costs change */
        const std::vector<Route> routes = car.router.routes();
        QVERIFY(car.router.chooseRoute(routes[1]->number));
        QCOMPARE(car.router.result(), routes[1]);
        QVERIFY(!routes[1]->maneuvers.empty());
        car.router.setTrafficPenalties({{.item = routes[0]->segments[0].item, .delay = 100}});
        car.wait();
        QCOMPARE(car.log->calculations.load(), 2);
        QCOMPARE(car.log->tasks.back().chosen, routes[1]);
        QVERIFY(car.log->tasks.back().stay > 0);

        /* they aren't needed any more */
        car.log->stoppedMore = true;
        car.log->attempts = 0;
        car.router.setDestinations({stop(11.60)});
        QTRY_COMPARE(car.log->attempts.load(), 1);
        car.goTo({});
        QCOMPARE(car.log->canceled.load(), 1);
        QVERIFY(car.router.routes().empty());
    }

    /** The first one doesn't need to have the lowest cost, it stays the first in the list. Another one that costs less
     * is still a choice. */
    void remembersAChoiceThatCostsLess() {
        Car car(m_car, {.others = 1, .missesBetterOnes = true}, 1);
        car.goTo({stop(11.65)});
        const Route usual = car.router.result();
        const std::vector<Route> routes = car.router.routes();
        QCOMPARE(routes.size(), std::size_t(2));
        QCOMPARE(routes[0], usual);
        QVERIFY(routes[1]->cost < usual->cost);
        const auto change = [&](int delay) {
            car.router.setTrafficPenalties({{.item = usual->segments[0].item, .delay = delay}});
            car.wait();
            return car.log->tasks.back().chosen;
        };
        QVERIFY(car.router.chooseRoute(routes[1]->number));
        QCOMPARE(change(100), routes[1]);
        QVERIFY(car.router.chooseRoute(car.router.result()->number));
        const Route again = car.router.result();
        QCOMPARE(change(200), again);

        /* without a choice it is the usual one again, and that is the one to go back to */
        car.goTo({stop(11.60)});
        QCOMPARE(car.log->tasks.back().chosen, Route());
        const Route first = car.router.result();
        QCOMPARE(car.router.routes().front(), first);
        for (const Route &route : {car.router.routes().back(), first}) QVERIFY(car.router.chooseRoute(route->number));
        QCOMPARE(car.router.result(), first);
        QCOMPARE(change(300), Route());
    }

    /** The backend decides whether a new route is better enough, but not if the driver wants something else */
    void tellsTheLastRoute() {
        Car car(m_car, {.others = 1}, 1);
        const auto last = [&] { return car.log->tasks.back().last; };
        const auto change = [&](int delay) {
            car.router.setTrafficPenalties({{.delay = delay}});
            car.wait();
        };
        car.goTo({stop(11.65)});
        QCOMPARE(last(), Route());
        for (const int delay : {100, 200}) {
            const Route current = car.router.result();
            change(delay);
            QCOMPARE(last(), current);
            QVERIFY(car.router.result() != current);
        }
        /* a choice is more than that */
        const Route other = car.router.routes().back();
        QVERIFY(car.router.chooseRoute(other->number));
        change(300);
        QCOMPARE(car.log->tasks.back().chosen, other);
        QCOMPARE(last(), Route());

        car.router.setOptions({.avoid = RoadKind::Motorway});
        car.wait();
        QCOMPARE(last(), Route());
        change(400);
        QVERIFY(last());
        car.goTo({stop(11.60)});
        QCOMPARE(last(), Route());
    }

    void hasNoOtherRoutes_data() {
        QTest::addColumn<int>("others");
        QTest::newRow("can't look for them") << -1;
        QTest::newRow("there are none") << 0;
    }
    void hasNoOtherRoutes() {
        QFETCH(int, others);
        Car car(m_car, {.others = others}, 2);
        car.goTo({stop(11.65)});
        QVERIFY(car.log->tasks.back().wantsMore);
        QVERIFY(car.isInvented());
        QCOMPARE(car.router.routes(), std::vector{car.router.result()});
        QCOMPARE(car.counts, std::vector<std::size_t>{1});
    }

    void comesBackToTheRoute_data() { hasNoOtherRoutes_data(); }
    /** The vehicle was only beside it for a moment, so there is no reason for another one */
    void comesBackToTheRoute() {
        QFETCH(int, others);
        Car car(m_car, {.others = others}, 2);
        car.goTo({stop(11.65)});
        const Route route = car.router.result();
        car.router.setPosition(at(11.55), projection_mg);
        car.log->stopped = true;
        car.router.setPosition(at(11.55, 48.12), projection_mg);
        QVERIFY(wait_until([&] { return car.log->calculations == 2; }));
        QVERIFY(!car.log->tasks.back().wantsMore);
        car.router.setPosition(at(11.551), projection_mg);
        QVERIFY(!car.router.isRunning());
        QCOMPARE(car.router.state().status, RouteStatus::Done);
        car.log->stopped = false;
        car.wait();
        QCOMPARE(car.log->canceled.load(), 1);
        QCOMPARE(car.current, std::vector{route});

        /* the user may want to choose again after he has changed something */
        car.router.setOptions({RoadKind::Ferry});
        car.wait();
        QVERIFY(car.log->tasks.back().wantsMore);
    }

    /** Its data stays open until the calculation has ended, and not longer */
    void mapIsReplacedDuringTheCalculation() {
        for (const bool more : {false, true}) {
            Car car(m_car, {.others = 1}, 2);
            const std::weak_ptr<StreetNetwork> region = car.region;
            (more ? car.log->stoppedMore : car.log->stopped) = true;
            car.router.setDestinations({stop(11.65)});
            if (more)
                QTRY_COMPARE(car.log->attempts.load(), 1);
            else
                QVERIFY(wait_until([&] { return car.log->calculations == 1; }));
            car.backend.reset();
            car.region.reset();
            car.package = {};
            QVERIFY(!car.log->closed && !region.expired());

            car.router.setMaps(MapCollection({car.map}));
            /* the last route is used until there is a new one */
            QCOMPARE(car.router.hasPath(), more);
            car.wait();
            QCOMPARE(car.log->canceled.load(), 1);
            QVERIFY(car.log->closed && !car.log->usedClosed);
            QVERIFY(car.isOurs());
            car.current.clear();
            car.log->tasks.clear();
            QVERIFY(region.expired());
        }
    }

    /** Closing it can take some time, so that is done on the other thread, also if nothing is calculated */
    void isClosedOnTheOtherThread() {
        Car car(m_car);
        car.goTo({stop(11.65)});
        car.backend.reset();
        QVERIFY(!car.log->closed);
        car.router.setMaps(MapCollection({car.map}));
        car.wait();
        QVERIFY(car.log->closed);
        QVERIFY(car.log->closedBy.load() != std::this_thread::get_id());
    }

    /** The new version of a map comes with another backend, the route is followed until that has a new one */
    void anotherBackendComesWithTheMaps() {
        Car car(m_car);
        car.goTo({stop(11.65)});
        const Route old = car.router.result();
        const Map next = LimitedMap::of(Map(std::make_shared<StreetNetwork>(), {}), {MapUse::Display});
        const auto backend = std::make_shared<InventedBackend>(next, InventedBackend::Settings());
        backend->log()->stopped = true;
        car.router.setMaps(MapCollection({car.map, next}), {backend});
        QVERIFY(wait_until([&] { return backend->log()->calculations == 1; }));
        QVERIFY(!backend->log()->tasks.back().kept);
        QCOMPARE(car.router.result(), old);
        backend->log()->stopped = false;
        car.wait();
        QCOMPARE(car.router.result()->maps, std::vector{next});
        QCOMPARE(car.log->calculations.load(), 1);

        /* the last route is better than none */
        const auto broken = std::make_shared<InventedBackend>(
            car.package, InventedBackend::Settings{.error = "The routing data is damaged."});
        const Route used = car.router.result();
        car.router.setMaps(MapCollection({car.map, car.package}), {broken});
        car.wait();
        QCOMPARE(car.router.result(), used);
        QVERIFY(car.router.state().outdated);
        QCOMPARE(car.router.state().status, RouteStatus::NotFound);
    }
};

QTEST_GUILESS_MAIN(TestRoutingBackend)
#include "testRoutingBackend.moc"
