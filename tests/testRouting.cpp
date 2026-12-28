#include <QElapsedTimer>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <vector>

#include "config_loader.h"
#include "core/coordinates.h"
#include "core/geometry.h"
#include "core/indexed_heap.h"
#include "core/route_graph.h"
#include "core/router.h"
#include "core/tracking.h"
#include "core/vehicle_profile.h"
#include "map_fixture.h"
#include "street_network.h"
#include "tracking_ways.h"

#include "core/street_flags.h"
#include "core/item_type.h"

namespace {

Point2i makePoint(double lat, double lng) {
    const std::optional<Point2i> c = from_geo(projection_mg, {lat, lng});
    return *c;
}

RouteWaypoint makeWaypoint(double lat, double lng, const QString &desc = {}) {
    return {makePoint(lat, lng), projection_mg, desc};
}

QByteArray flagsAttr(int flags) { return " flags=" + QByteArray::number(flags); }

/**
 * The simple way to follow a route: go through all of it with each position, and make a new route without the part that
 * was driven. RouteLocator has to find the same.
 */
class FullSearch {
   public:
    explicit FullSearch(const RouteResult &route)
        : m_pro(route.pro), m_segments(route.segments), m_line_start(route.segments.front().coords.front()) {}

    bool advance(Point2i position, const std::optional<ItemRef> &street, double distance) {
        std::optional<std::size_t> found;
        ClosestPoint closest;
        for (std::size_t i = 0; i < m_segments.size(); ++i) {
            if (street && m_segments[i].item != *street) continue;
            const std::optional<ClosestPoint> candidate =
                i ? closest_point(m_segments[i].coords, position) : closestOnFirst(position);
            if (!candidate || map_distance(m_pro, position, candidate->point) >= distance) continue;
            distance = map_distance(m_pro, position, candidate->point);
            found = i;
            closest = *candidate;
        }
        if (!found) return false;

        m_segments.erase(m_segments.begin(), m_segments.begin() + static_cast<std::ptrdiff_t>(*found));
        RouteSegment &first = m_segments.front();
        PointList rest{closest.point};
        /* a line from the position to itself isn't ahead */
        const auto next = std::find_if(
            first.coords.begin() + closest.segment + 1, first.coords.end() - 1,
            [&](Point2i p) { return p != closest.point; });
        const auto start = next - 1;
        if (*found || start != first.coords.begin()) m_line_start = *start;
        rest.insert(rest.end(), next, first.coords.end());
        first.coords = rest;
        first.length = static_cast<int>(polyline_length(m_pro, rest));
        first.duration = travel_time(first.length, first.speed, first.delay);
        return true;
    }

    int distance() const {
        int ret = 0;
        for (const RouteSegment &segment : m_segments) ret += segment.length;
        return ret;
    }
    int time() const {
        int ret = 0;
        for (const RouteSegment &segment : m_segments) ret += segment.duration;
        return ret;
    }
    std::vector<PointList> geometry() const {
        std::vector<PointList> ret;
        for (const RouteSegment &segment : m_segments) {
            if (ret.empty() || ret.back().back() != segment.coords.front()) ret.push_back({segment.coords.front()});
            for (const Point2i &p : segment.coords) {
                if (ret.back().back() != p) ret.back().push_back(p);
            }
        }
        std::erase_if(ret, [](const PointList &line) { return line.size() < 2; });
        return ret;
    }
    bool contains(const ItemRef &street) const {
        return std::any_of(m_segments.begin(), m_segments.end(), [&](const auto &s) { return s.item == street; });
    }

   private:
    projection m_pro;
    std::vector<RouteSegment> m_segments;
    Point2i m_line_start{}; /**< Of the first line, the first segment begins somewhere on it */

    /** The position is rounded, so the line that is left isn't exactly the one of the street */
    std::optional<ClosestPoint> closestOnFirst(Point2i position) const {
        const PointList &coords = m_segments.front().coords;
        std::optional<ClosestPoint> ret = closest_point(PointList{m_line_start, coords[1]}, position);
        const auto left = [&](Point2i p) { return std::hypot(double(coords[1].x) - p.x, double(coords[1].y) - p.y); };
        if (ret && left(ret->point) > left(coords[0]))
            ret = ClosestPoint{coords[0], distance_squared(coords[0], position), 0};
        for (std::size_t i = 1; i + 1 < coords.size(); ++i) {
            std::optional<ClosestPoint> next = closest_point(PointList{coords[i], coords[i + 1]}, position);
            if (!next || (ret && next->distance_squared >= ret->distance_squared)) continue;
            next->segment = static_cast<int>(i);
            ret = next;
        }
        return ret;
    }
};

}  // namespace

class TestRouting : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    std::vector<VehicleProfile> m_profiles;

    const VehicleProfile *profile(const QString &name) const {
        for (const VehicleProfile &p : m_profiles) {
            if (p.name == name) return &p;
        }
        return nullptr;
    }

    struct SyntheticMap {
        Map map;
        MapCollection mapset;
    };

    SyntheticMap openTextMap(const QString &filename, const QByteArray &content) {
        const QString path = m_dir.filePath(filename);
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) return {};
        file.write(content);
        file.close();
        Map map = MapFixture::open("textfile", path);
        if (!map) return {};
        return {map, MapCollection({map})};
    }

    QByteArray runRouter(
        const MapCollection &mapset, const char *label, const VehicleProfile &prof, Point2i start,
        const std::vector<RouteWaypoint> &dests) {
        Router router;
        router.setMaps(mapset);
        router.setProjection(projection_mg);
        router.setProfile(&prof);
        router.setPosition(start, projection_mg, false);
        router.setDestinations(dests, false);

        const std::shared_ptr<const RouteResult> res = router.result();
        const int length = res->segments.empty() ? -1 : res->totalDistance;
        const int eta = res->segments.empty() ? -1 : res->totalTime;
        return QString::asprintf(
                   "%s status=%d len=%d time=%d segs=%d", label, static_cast<int>(res->status), length, eta,
                   static_cast<int>(res->segments.size()))
            .toUtf8();
    }

   private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        QVERIFY(MapFixture::init());

        NavitVehicleProfilesConfig config;
        QString error;
        QVERIFY2(
            ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config, &error),
            qPrintable(error));
        m_profiles = VehicleProfile::fromConfig(config);
        QVERIFY(profile("car") != nullptr);
        QVERIFY(profile("pedestrian") != nullptr);
        QVERIFY(profile("car_shortest") != nullptr);
    }

    /** Verifies exact parity with legacy route.c golden baseline on search_test.bin */
    void goldenRoutes() {
        const Map map = MapFixture::open("binfile", "search_test.bin");
        QVERIFY(map);
        const MapCollection mapset({map});

        QList<QByteArray> lines;

        // 1. Ringallee south -> Hafenweg north (car)
        lines << runRouter(
            mapset, "car_ringallee_to_hafenweg", *profile("car"), makePoint(48.0970, 11.4993),
            {makeWaypoint(48.1030, 11.5031)});

        // 2. Reverse: Hafenweg north -> Ringallee south (car)
        lines << runRouter(
            mapset, "car_hafenweg_to_ringallee", *profile("car"), makePoint(48.1030, 11.5031),
            {makeWaypoint(48.0970, 11.4993)});

        // 3. Hauptstraße west -> Am Markt footway (pedestrian uses footway)
        lines << runRouter(
            mapset, "ped_to_footway", *profile("pedestrian"), makePoint(48.1002, 11.5010),
            {makeWaypoint(48.1039, 11.5045)});

        // 4. Multi-waypoint: Ringallee -> Hafenweg -> Hauptstraße east (car)
        lines << runRouter(
            mapset, "car_multi_waypoint", *profile("car"), makePoint(48.0970, 11.4993),
            {makeWaypoint(48.1025, 11.5031), makeWaypoint(48.1011, 11.5055)});

        // 5. Disconnected component (Alphastadt -> Dorfstraße in Alphaville, no connecting road)
        lines << runRouter(
            mapset, "car_unreachable", *profile("car"), makePoint(48.1002, 11.5010), {makeWaypoint(48.1502, 11.6015)});

        MapFixture::compareWithGolden(lines, "routing_golden.txt");
    }

    /** Stress test for IndexedMinHeap push, decreaseKey, ignore larger keys, and pop ordering */
    void indexedMinHeap() {
        constexpr uint32_t kCount = 2000;
        IndexedMinHeap heap;
        heap.reset(kCount);

        std::mt19937 rng(42);
        std::uniform_int_distribution<int> dist(0, 100000);
        std::vector<int> expected(kCount, INT_MAX);

        for (uint32_t i = 0; i < kCount; ++i) {
            const int v = dist(rng);
            expected[i] = v;
            heap.pushOrDecrease(i, v);
        }
        // Perform random decrease-key and larger-key no-ops
        for (uint32_t iter = 0; iter < kCount * 2; ++iter) {
            const uint32_t id = iter % kCount;
            const int v = dist(rng);
            heap.pushOrDecrease(id, v);
            if (v < expected[id]) expected[id] = v;
        }
        QCOMPARE(heap.size(), std::size_t(kCount));

        int prev = -1;
        uint32_t popped = 0;
        while (!heap.empty()) {
            const IndexedMinHeap::Entry e = heap.popMin();
            QVERIFY(e.key >= prev);
            QCOMPARE(e.key, expected[e.id]);
            prev = e.key;
            ++popped;
        }
        QCOMPARE(popped, kCount);
    }

    /** Turn restrictions: both type_street_turn_restriction_no and type_street_turn_restriction_only */
    void turnRestrictionsNoAndOnly() {
        // Junction layout:
        //   A(11.500, 48.100) -- B(11.502, 48.100) -- C(11.504, 48.100)
        //                           |                    |
        //                        D(11.502, 48.102) -- E(11.504, 48.102)
        // Going A -> B -> D is short (~370m). Going A -> B -> C -> E -> D is longer (~670m).
        const QByteArray baseRoads =
            "type=street_3_city label=\"AB\"\n11.5000 48.1000\n11.5020 48.1000\n"
            "type=street_3_city label=\"BC\"\n11.5020 48.1000\n11.5040 48.1000\n"
            "type=street_3_city label=\"BD\"\n11.5020 48.1000\n11.5020 48.1020\n"
            "type=street_3_city label=\"CE\"\n11.5040 48.1000\n11.5040 48.1020\n"
            "type=street_3_city label=\"DE\"\n11.5020 48.1020\n11.5040 48.1020\n";

        // 1. Unrestricted baseline: takes direct left turn A -> B -> D
        const SyntheticMap open = openTextMap("tr_open.txt", baseRoads);
        QVERIFY(open.map);
        Router rOpen;
        rOpen.setMaps(open.mapset);
        rOpen.setProfile(profile("car"));
        rOpen.setPosition(makePoint(48.1000, 11.5005), projection_mg, false);
        rOpen.setDestination(makeWaypoint(48.1018, 11.5020), false);
        const int directDist = rOpen.result()->totalDistance;
        QCOMPARE(rOpen.result()->status, RouteStatus::Done);
        QVERIFY2(directDist > 250 && directDist < 400, QByteArray::number(directDist));

        // 2. 'no' restriction: A -> B -> D is forbidden, must detour via C -> E -> D
        const SyntheticMap noLeft = openTextMap(
            "tr_no.txt",
            baseRoads + "type=street_turn_restriction_no\n11.5000 48.1000\n11.5020 48.1000\n11.5020 48.1020\n");
        QVERIFY(noLeft.map);
        Router rNo;
        rNo.setMaps(noLeft.mapset);
        rNo.setProfile(profile("car"));
        rNo.setPosition(makePoint(48.1000, 11.5005), projection_mg, false);
        rNo.setDestination(makeWaypoint(48.1018, 11.5020), false);
        QCOMPARE(rNo.result()->status, RouteStatus::Done);
        QVERIFY2(
            rNo.result()->totalDistance > directDist + 200,
            qPrintable(QString("Expected detour > %1, got %2").arg(directDist + 200).arg(rNo.result()->totalDistance)));

        // 3. 'only' restriction: A -> B -> C is the only allowed exit from B when arriving from A
        const SyntheticMap onlyStraight = openTextMap(
            "tr_only.txt",
            baseRoads + "type=street_turn_restriction_only\n11.5000 48.1000\n11.5020 48.1000\n11.5040 48.1000\n");
        QVERIFY(onlyStraight.map);
        Router rOnly;
        rOnly.setMaps(onlyStraight.mapset);
        rOnly.setProfile(profile("car"));
        rOnly.setPosition(makePoint(48.1000, 11.5005), projection_mg, false);
        rOnly.setDestination(makeWaypoint(48.1018, 11.5020), false);
        QCOMPARE(rOnly.result()->status, RouteStatus::Done);
        QCOMPARE(rOnly.result()->totalDistance, rNo.result()->totalDistance);
    }

    void takesTheShortestWayAndOneWayStreets() {
        // Two ways from A to B: "direct", and "detour" to the north that is more than twice as long
        const auto distance = [&](const QByteArray &direct_flags, const char *name, const QString &profile_name) {
            const SyntheticMap map = openTextMap(
                QString("oneway_%1.txt").arg(name),
                "type=street_3_city label=\"start\"\n11.4980 48.1000\n11.5000 48.1000\n"
                "type=street_3_city label=\"direct\"" +
                    direct_flags +
                    "\n11.5000 48.1000\n11.5040 48.1000\n"
                    "type=street_3_city label=\"detour\"\n11.5000 48.1000\n11.5000 48.1030\n11.5040 48.1030\n11.5040 "
                    "48.1000\n"
                    "type=street_3_city label=\"end\"\n11.5040 48.1000\n11.5060 48.1000\n");
            Router router;
            router.setMaps(map.mapset);
            router.setProfile(profile(profile_name));
            router.setPosition(makePoint(48.1000, 11.4990), projection_mg, false);
            router.setDestination(makeWaypoint(48.1000, 11.5050), false);
            return router.result()->segments.empty() ? -1 : router.result()->totalDistance;
        };
        const int direct = distance({}, "both", "car");
        QVERIFY2(direct > 400 && direct < 500, QByteArray::number(direct));
        QCOMPARE(distance(flagsAttr(AF_ALL | AF_ONEWAY), "forward", "car"), direct);
        const int detour = distance(flagsAttr(AF_ALL | AF_ONEWAYREV), "backward", "car");
        QVERIFY2(detour > direct + 600, QByteArray::number(detour));
        QCOMPARE(distance(flagsAttr(AF_ALL | AF_ONEWAYREV), "walking", "pedestrian"), direct);
    }

    /** Upstream ETA model: car_shortest chooses short slow road via route_weight, estimates ETA via real speed */
    void upstreamEtaVsRouteWeight() {
        const SyntheticMap m = openTextMap(
            "eta.txt",
            "type=street_1_city label=\"SlowDirect\"\n11.5000 48.1000\n11.5100 48.1000\n"
            "type=highway_land label=\"FastDetour\"\n11.5000 48.1000\n11.5050 48.1050\n11.5100 48.1000\n");
        QVERIFY(m.map);

        // car_shortest has route_weight=60 on both, so it takes the shorter SlowDirect (~740m),
        // but SlowDirect has speed=10 km/h -> ETA should be ~740 * 36 / 10 = ~2664 (266s), NOT 444 (44s)!
        Router router;
        router.setMaps(m.mapset);
        router.setProfile(profile("car_shortest"));
        router.setPosition(makePoint(48.1000, 11.5001), projection_mg, false);
        router.setDestination(makeWaypoint(48.1000, 11.5099), false);

        const std::shared_ptr<const RouteResult> res = router.result();
        QCOMPARE(res->status, RouteStatus::Done);
        QVERIFY(res->totalDistance < 800);
        // At 10 km/h (~2.78 m/s), ~730 m takes ~260 s (~2600 tenths of a second)
        QVERIFY2(res->totalTime > 2000, QByteArray::number(res->totalTime));
    }

    /** Traffic edge penalties force a reroute and restore original route when cleared */
    void trafficEdgePenalties() {
        const SyntheticMap m = openTextMap(
            "traffic.txt",
            "type=street_3_city label=\"Start\"\n11.4950 48.1000\n11.5000 48.1000\n"
            "type=street_3_city label=\"Direct\"\n11.5000 48.1000\n11.5100 48.1000\n"
            "type=street_3_city label=\"Detour\"\n11.5000 48.1000\n11.5050 48.1050\n11.5100 48.1000\n"
            "type=street_3_city label=\"End\"\n11.5100 48.1000\n11.5150 48.1000\n");
        QVERIFY(m.map);

        Router router;
        router.setMaps(m.mapset);
        router.setProfile(profile("car"));
        router.setPosition(makePoint(48.1000, 11.4975), projection_mg, false);
        router.setDestination(makeWaypoint(48.1000, 11.5125), false);

        const std::shared_ptr<const RouteResult> base = router.result();
        QCOMPARE(base->status, RouteStatus::Done);
        QCOMPARE(base->segments.size(), std::size_t(3));
        const ItemRef directItem = base->segments[1].item;

        // Add severe delay on Direct -> must switch to Detour
        router.setTrafficPenalties({RouteTrafficPenalty{.item = directItem, .delay = 5000}}, false);
        const std::shared_ptr<const RouteResult> rerouted = router.result();
        QCOMPARE(rerouted->status, RouteStatus::Done);
        QVERIFY(rerouted->totalDistance > base->totalDistance + 300);
        QVERIFY(!router.contains(directItem));

        // Clear penalties -> returns to Direct
        router.clearTrafficPenalties(false);
        QCOMPARE(router.result()->totalDistance, base->totalDistance);
        QVERIFY(router.contains(directItem));
    }

    /** Traffic information that arrives while the graph is being built must not bring back the graph of the old route
     */
    void trafficDuringGraphBuild() {
        const auto map = StreetNetwork::random(3, 30);
        const int streets = static_cast<int>(map->streets().size());

        Router router;
        router.setMaps(MapCollection({Map(map, {})}));
        router.setProfile(profile("car"));
        router.setPosition(map->middle(3), projection_mg, false);
        router.setDestination({map->middle(streets / 3), projection_mg, {}}, false);
        QCOMPARE(router.result()->status, RouteStatus::Done);
        const int read = map->areasRead();
        const ItemRef first = router.result()->segments.front().item;

        /* the old graph only has the streets around the old route */
        router.setDestination({map->middle(streets / 2), projection_mg, {}}, true);
        router.setTrafficPenalties({RouteTrafficPenalty{.item = first, .delay = 100}}, true);
        QTRY_VERIFY(!router.isRunning());
        QCOMPARE(router.result()->status, RouteStatus::Done);
        const int readAgain = map->areasRead();
        QCOMPARE_GE(readAgain, 2 * read);

        /* the graph is kept if only the traffic changes */
        router.setTrafficPenalties({RouteTrafficPenalty{.item = first, .delay = 200}}, true);
        QTRY_VERIFY(!router.isRunning());
        QCOMPARE(map->areasRead(), readAgain);

        /* nothing to do if nothing has changed */
        router.setTrafficPenalties({RouteTrafficPenalty{.item = first, .delay = 200}}, true);
        QVERIFY(!router.isRunning());
    }

    /** A long drive through a small town, so that the route uses all streets many times and in both directions */
    void findsTheSameAsAFullSearch() {
        const Map map = MapFixture::open("binfile", "search_test.bin"); /* only needed as the map of the streets */
        QVERIFY(map);
        std::mt19937 random(1);
        const auto number = [&](int min, int max) { return std::uniform_int_distribution<int>(min, max)(random); };
        constexpr int size = 6, streetLength = 150;
        const Point2i corner = makePoint(48.1, 11.5);

        for (const bool useStreets : {true, false}) {
            RouteResult route;
            int x = 0, y = 0;
            for (int i = 0; i < 1000; ++i) {
                const bool horizontal = number(0, 1);
                int &coordinate = horizontal ? x : y;
                const int direction = coordinate == 0 ? 1 : coordinate == size ? -1 : number(0, 1) * 2 - 1;
                const auto point = [&] { return Point2i{corner.x + x * streetLength, corner.y + y * streetLength}; };
                RouteSegment segment;
                segment.item = {type_street_3_city, horizontal, std::min(coordinate, coordinate + direction), map.id()};
                segment.item.id_lo += 100 * (horizontal ? y : x);
                segment.direction = direction;
                const Point2i from = point();
                coordinate += direction;
                const Point2i to = point();
                const int bend = number(-7, 7);
                /* some streets have the same point twice, and sometimes there is a gap */
                segment.coords = {from, {(from.x + to.x) / 2 + bend, (from.y + to.y) / 2 + bend}, to};
                if (number(0, 9) == 0) segment.coords.push_back(to);
                if (number(0, 99) == 0) segment.coords.front().x += 5;
                segment.length = static_cast<int>(polyline_length(route.pro, segment.coords));
                segment.speed = number(10, 60);
                segment.delay = number(0, 9) == 0 ? 100 : 0;
                segment.duration = travel_time(segment.length, segment.speed, segment.delay);
                route.segments.push_back(segment);
            }
            route.finalize();

            const auto shared = std::make_shared<const RouteResult>(route);
            const RouteLocator locator(shared);
            int found = 0, lost = 0;
            for (int drive = 0; drive < 50; ++drive) {
                FullSearch expected(route);
                RouteProgress progress = shared->start();
                QCOMPARE(progress.remainingDistance, expected.distance());
                QCOMPARE(progress.remainingTime, expected.time());
                QVERIFY(shared->geometryAhead(progress) == expected.geometry());

                while (progress.segment + 5 < route.segments.size()) {
                    /* mostly further along the route, sometimes behind the vehicle or somewhere else */
                    const std::size_t ahead = progress.segment + number(0, 9) / 6;
                    const RouteSegment &segment = route.segments[number(0, 30) ? ahead : number(0, 999)];
                    const Point2i a = segment.coords[0], b = segment.coords[2];
                    const int part = number(0, 10);
                    const Point2i position{
                        a.x + (b.x - a.x) * part / 10 + number(-9, 9), a.y + (b.y - a.y) * part / 10 + number(-9, 9)};
                    const std::optional<ItemRef> street = useStreets ? std::make_optional(segment.item) : std::nullopt;
                    const double distance = number(0, 3) ? 50 : 5;

                    const std::optional<RouteProgress> next = locator.find(progress, position, street, distance);
                    QCOMPARE(next.has_value(), expected.advance(position, street, distance));
                    next ? ++found : ++lost;
                    if (!next) continue;
                    progress = *next;
                    QCOMPARE(progress.remainingDistance, expected.distance());
                    QCOMPARE(progress.remainingTime, expected.time());
                    QVERIFY(shared->geometryAhead(progress) == expected.geometry());
                    QCOMPARE(locator.isAhead(segment.item, progress), expected.contains(segment.item));
                    const ItemRef other = route.segments[number(0, 999)].item;
                    QCOMPARE(locator.isAhead(other, progress), expected.contains(other));
                }
            }
            QVERIFY2(found > 1000, QByteArray::number(found));
            QVERIFY2(lost > 100, QByteArray::number(lost));
        }
    }

    /** At a corner the line before it is done, only the one after it is ahead */
    void leavesTheLineBeforeACornerBehind() {
        const Point2i start{1278951, 6116744}, corner{1278987, 6116764}, end{1279034, 6116777};
        RouteResult route;
        RouteSegment segment;
        segment.coords = {start, corner, corner, end};
        segment.length = static_cast<int>(polyline_length(route.pro, segment.coords));
        segment.speed = 50;
        segment.duration = travel_time(segment.length, segment.speed, 0);
        route.segments.push_back(segment);
        route.finalize();
        const RouteLocator locator(std::make_shared<const RouteResult>(route));

        const std::optional<RouteProgress> atCorner = locator.find(route.start(), corner, std::nullopt, 50);
        QVERIFY(atCorner);
        QCOMPARE(atCorner->position, corner);
        QCOMPARE(atCorner->point, std::size_t(2));

        const Point2i position{1278983, 6116785};
        const std::optional<RouteProgress> next = locator.find(*atCorner, position, std::nullopt, 50);
        QVERIFY(next);
        QCOMPARE(next->position, closest_point(PointList{corner, end}, position)->point);

        const std::optional<RouteProgress> atEnd = locator.find(*next, end, std::nullopt, 50);
        QVERIFY(atEnd);
        QCOMPARE(atEnd->position, end);
        QCOMPARE(atEnd->point, std::size_t(2));
        QCOMPARE(atEnd->remainingDistance, 0);
        QVERIFY(route.geometryAhead(*atEnd).empty());
    }

    void givesAPartOfTheLineAhead() {
        const Point2i a = makePoint(48.1, 11.5);
        const auto point = [&](int meters) { return point_in_direction(a, meters, 90); };
        RouteResult route;
        for (int i = 0; i < 5; ++i) {
            RouteSegment segment;
            segment.coords = {point(i * 100), point(i * 100 + 50), point(i * 100 + 100)};
            route.segments.push_back(segment);
        }
        RouteProgress progress = route.start();
        QCOMPARE(route.geometryAhead(progress).size(), std::size_t(1));
        QCOMPARE(route.geometryAhead(progress)[0].size(), std::size_t(11));
        progress.segment = 1;
        progress.point = 1;
        progress.position = point(170);
        QVERIFY(
            route.geometryAhead(progress, 100) ==
            (std::vector<PointList>{{point(170), point(200), point(250), point(300)}}));
        progress.segment = 4;
        QVERIFY(route.geometryAhead(progress, 300) == (std::vector<PointList>{{point(170), point(500)}}));
        QVERIFY(RouteResult().geometryAhead({}).empty());
    }

    void findsWhereARouteTurnsOff() {
        const Point2i a = makePoint(48.1, 11.5);
        const auto route = [&](const std::vector<double> &directions) {
            RouteResult ret;
            Point2i from = a;
            for (const double direction : directions) {
                RouteSegment segment;
                const Point2i to = point_in_direction(from, 100, direction);
                segment.coords = {from, to};
                segment.length = 100;
                segment.duration = 60;
                ret.segments.push_back(segment);
                from = to;
            }
            ret.finalize();
            return ret;
        };
        const RouteResult straight = route({90, 90, 90, 90}), left = route({90, 90, 0, 0, 90});
        const RouteProgress fork = left.forkFrom(straight);
        QCOMPARE(fork.segment, std::size_t(2));
        QCOMPARE(fork.position, straight.segments[1].coords.back());
        QCOMPARE(fork.remainingDistance, 300);
        QCOMPARE(fork.remainingTime, 180);
        QCOMPARE(left.geometryAhead(fork)[0].front(), fork.position);
        QVERIFY(route({0, 90}).forkFrom(straight) == route({0, 90}).start());
        QVERIFY(left.forkFrom({}) == left.start());
        QVERIFY(RouteResult().forkFrom(left) == RouteProgress());
    }

    /** All readers get the same route. Only the progress changes as long as the vehicle follows it. */
    void sharesTheRoute() {
        const Map map = MapFixture::open("binfile", "search_test.bin");
        QVERIFY(map);
        Router router;
        router.setMaps(MapCollection({map}));
        router.setProfile(profile("car"));
        QVERIFY(router.result());
        QVERIFY(router.result()->segments.empty());

        std::vector<std::shared_ptr<const RouteResult>> routes;
        std::vector<RouteProgress> progress;
        std::vector<RouteStatus> status;
        connect(&router, &Router::routeChanged, this, [&](const auto &route) { routes.push_back(route); });
        connect(&router, &Router::progressChanged, this, [&](const RouteProgress &p) { progress.push_back(p); });
        connect(&router, &Router::statusChanged, this, [&](RouteStatus s) { status.push_back(s); });

        router.setPosition(makePoint(48.1001, 11.5005), projection_mg, false);
        QVERIFY(routes.empty() && progress.empty());
        router.setDestination(makeWaypoint(48.1011, 11.5055), false);
        QCOMPARE(routes.size(), std::size_t(1));
        QCOMPARE(progress.size(), std::size_t(1));
        QVERIFY(status == std::vector{RouteStatus::Done});
        QCOMPARE(routes[0], router.result());
        QCOMPARE(progress[0], routes[0]->start());
        QCOMPARE(progress[0].route, routes[0]->number);

        router.setPosition(makePoint(48.1004, 11.5020), projection_mg, false);
        QCOMPARE(routes.size(), std::size_t(1));
        QCOMPARE(status.size(), std::size_t(1));
        QCOMPARE(progress.size(), std::size_t(2));
        QCOMPARE(progress[1].route, routes[0]->number);
        QVERIFY(progress[1].remainingDistance < routes[0]->totalDistance - 90);
        QVERIFY(progress[1].remainingTime < routes[0]->totalTime);
        const RouteState state = router.state();
        QCOMPARE(state.route, routes[0]);
        QCOMPARE(state.progress, progress[1]);
        QCOMPARE(state.status, RouteStatus::Done);

        /* the old route stays as it is for those who still use it */
        router.setDestinations({}, false);
        QCOMPARE(routes.size(), std::size_t(2));
        QCOMPARE(progress.size(), std::size_t(2));
        QVERIFY(routes[1]->number != routes[0]->number);
        QVERIFY(routes[1]->segments.empty());
        QVERIFY(!routes[0]->segments.empty());
        QCOMPARE(router.state().status, RouteStatus::NoDestination);
    }

    /** The old route can still be used while a new one is calculated, but there is no progress on it */
    void keepsTheRouteDuringACalculation() {
        const Map map = MapFixture::open("binfile", "search_test.bin");
        QVERIFY(map);
        Router router;
        router.setMaps(MapCollection({map}));
        router.setProfile(profile("car"));
        router.setPosition(makePoint(48.1001, 11.5005), projection_mg, false);
        router.setDestination(makeWaypoint(48.1011, 11.5055), false);
        const RouteState before = router.state();
        QCOMPARE(before.status, RouteStatus::Done);

        QStringList signal_order;
        connect(&router, &Router::statusChanged, this, [&](RouteStatus status) {
            signal_order << QString("status %1").arg(static_cast<int>(status));
        });
        connect(&router, &Router::routeChanged, this, [&](const auto &route) {
            QCOMPARE(route, router.result());
            signal_order << "route";
        });
        connect(&router, &Router::progressChanged, this, [&](const RouteProgress &progress) {
            QCOMPARE(progress.route, router.result()->number);
            signal_order << "progress";
        });
        router.setDestination(makeWaypoint(48.1030, 11.5031), true);
        router.setPosition(makePoint(48.1004, 11.5020), projection_mg, true);
        const RouteState during = router.state();
        QCOMPARE(during.route, before.route);
        QCOMPARE(during.progress, before.progress);
        QCOMPARE(during.status, RouteStatus::BuildingGraph);
        QCOMPARE(signal_order, QStringList({"status 13", "status 13"}));

        signal_order.clear();
        QTRY_VERIFY(!router.isRunning());
        QCOMPARE(signal_order, QStringList({"status 17", "route", "progress"}));
        const RouteState after = router.state();
        QCOMPARE(after.status, RouteStatus::Done);
        QVERIFY(after.route != before.route);
        QCOMPARE(after.progress, after.route->start());
    }

    /** Nobody is left with an old route if a signal is answered with another destination or position */
    void changesTheRouteFromASlot() {
        const Map map = MapFixture::open("binfile", "search_test.bin");
        QVERIFY(map);
        Router router;
        router.setMaps(MapCollection({map}));
        router.setProfile(profile("car"));
        router.setPosition(makePoint(48.1001, 11.5005), projection_mg, false);

        std::shared_ptr<const RouteResult> last_route;
        std::optional<RouteProgress> last_progress;
        connect(&router, &Router::routeChanged, this, [&](const auto &route) { last_route = route; });
        connect(&router, &Router::progressChanged, this, [&](const RouteProgress &p) { last_progress = p; });

        const RouteWaypoint second = makeWaypoint(48.1030, 11.5031, "Second");
        const auto once = [&](auto signal, const std::function<void()> &answer) {
            connect(&router, signal, this, answer, Qt::SingleShotConnection);
        };
        once(&Router::statusChanged, [&] { router.setDestination(second, false); });
        router.setDestination(makeWaypoint(48.1011, 11.5055, "First"), false);
        QCOMPARE(router.destinationDescription(0), QString("Second"));
        QCOMPARE(router.result()->waypoints, std::vector{second});
        QCOMPARE(last_route, router.result());
        QCOMPARE(last_progress, router.state().progress);

        once(&Router::routeChanged, [&] { router.setPosition(makePoint(48.1004, 11.5020), projection_mg, false); });
        router.setDestination(makeWaypoint(48.1011, 11.5055, "Third"), false);
        QCOMPARE(last_route, router.result());
        QCOMPARE(last_progress, router.state().progress);
        QVERIFY(last_progress->remainingDistance < last_route->totalDistance - 90);
    }

    /** Multi-waypoint removal, incremental tracking updates, off-route reroute, and destinationReached */
    void multiWaypointTrackingAndOffRoute_data() { add_tracking_ways(); }
    void multiWaypointTrackingAndOffRoute() {
        QFETCH(bool, useHistory);
        const Map map = MapFixture::open("binfile", "search_test.bin");
        QVERIFY(map);
        const MapCollection mapset({map});

        Tracking tracking({.useHistory = useHistory});
        tracking.setMaps(mapset);
        tracking.setProfile(profile("car"));

        Router router(50);
        router.setMaps(mapset);
        router.setProfile(profile("car"));
        tracking.setRouter(&router);

        // Start on Hauptstraße west, route via Hafenweg mid to Hauptstraße east
        tracking.update(VehicleFix{
            .coord = {48.1001, 11.5005}, .speed = 40, .direction = 73, .valid = true, .timestampSecs = 1'700'000'000});
        router.setPositionFromTracking(tracking.current(), false);
        router.setDestinations({makeWaypoint(48.1020, 11.5032, "WP1"), makeWaypoint(48.1011, 11.5055, "Final")}, false);

        QCOMPARE(router.destinationCount(), 2);
        QCOMPARE(router.destinationDescription(0), QString("WP1"));
        const std::shared_ptr<const RouteResult> route = router.result();
        QVERIFY(route->totalDistance > 500);

        // Advance along Hauptstraße (still on route) -> incremental update with shorter remaining distance
        tracking.update(VehicleFix{
            .coord = {48.1004, 11.5020}, .speed = 40, .direction = 73, .valid = true, .timestampSecs = 1'700'000'010});
        router.setPositionFromTracking(tracking.current(), false);
        QCOMPARE(router.result(), route);
        QVERIFY(router.state().progress.remainingDistance < route->totalDistance);

        // Reach WP1 on Hafenweg -> destinationReached() returns 1 (intermediate waypoint)
        tracking.update(VehicleFix{
            .coord = {48.1019, 11.5032}, .speed = 25, .direction = 5, .valid = true, .timestampSecs = 1'700'000'040});
        router.setPositionFromTracking(tracking.current(), false);
        QCOMPARE(router.destinationReached(), 1);

        // Remove first waypoint -> only "Final" remains
        router.removeWaypoint(false);
        QCOMPARE(router.destinationCount(), 1);
        QCOMPARE(router.destinationDescription(0), QString("Final"));

        // Go off-route onto Ringallee south -> triggers full recalculation
        const std::shared_ptr<const RouteResult> left = router.result();
        tracking.update(VehicleFix{
            .coord = {48.0970, 11.4993}, .speed = 40, .direction = 350, .valid = true, .timestampSecs = 1'700'000'140});
        router.setPositionFromTracking(tracking.current(), false);
        QVERIFY(router.result() != left);
        QCOMPARE(router.result()->status, RouteStatus::Done);
        QVERIFY(router.result()->totalDistance > 600);

        // Arrive at Final -> destinationReached() returns 2
        tracking.update(VehicleFix{
            .coord = {48.10105, 11.5053}, .speed = 20, .direction = 73, .valid = true, .timestampSecs = 1'700'000'300});
        router.setPositionFromTracking(tracking.current(), false);
        QCOMPARE(router.destinationReached(), 2);
    }

    /** Async route calculation and rapid mid-flight cancellation */
    void asyncRoutingAndCancellation() {
        const Map map = MapFixture::open("binfile", "search_test.bin");
        QVERIFY(map);
        const MapCollection mapset({map});

        // 1. Pre-canceled token aborts RouteGraph::build immediately
        std::atomic<bool> alreadyCanceled{true};
        const std::vector<Map> files = mapset.maps(MapUse::Route);
        QVERIFY(
            RouteGraph::build(
                files,
                {.start = {.point = makePoint(48.0970, 11.4993)},
                 .waypoints = {makeWaypoint(48.1030, 11.5031)},
                 .profile = *profile("car")},
                &alreadyCanceled) == nullptr);

        // 2. Rapidly replace destinations asynchronously: only the final destination's route must win
        Router router;
        router.setMaps(mapset);
        router.setProfile(profile("car"));
        router.setPosition(makePoint(48.0970, 11.4993), projection_mg, false);

        QSignalSpy updatedSpy(&router, &Router::routeChanged);
        for (int i = 0; i < 15; ++i) {
            const double lat = (i % 2 == 0) ? 48.1030 : 48.1011;
            const double lng = (i % 2 == 0) ? 11.5031 : 11.5055;
            router.setDestination(makeWaypoint(lat, lng, QString("Dest %1").arg(i)), true);
        }
        // Final target: Hafenweg north
        router.setDestination(makeWaypoint(48.1030, 11.5031, "Winner"), true);

        QTRY_VERIFY_WITH_TIMEOUT(
            !router.isRunning() && router.result()->status == RouteStatus::Done &&
                router.destinationDescription(0) == "Winner",
            5000);
        QVERIFY(updatedSpy.count() >= 1);
        QCOMPARE(router.result()->totalDistance, 845);
        QCOMPARE(router.result()->totalTime, 1404);
    }
};

QTEST_GUILESS_MAIN(TestRouting)
#include "testRouting.moc"
