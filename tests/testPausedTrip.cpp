/**
 * @file
 * @brief What becomes of a trip while the driver looks at the route to another place, see core/paused_trip.h
 */

#include <QtTest>

#include "core/geometry.h"
#include "core/paused_trip.h"
#include "core/router.h"
#include "core/tracking.h"
#include "memory_map.h"

class TestPausedTrip : public QObject {
    Q_OBJECT

    static constexpr double reached = 50;

    /** A street of the test. The unit of the map is about a meter at the equator. */
    struct Street {
        int id;
        Point2i from, to;
        int leg = 0;
    };
    static ItemRef item(int id) { return {.id_hi = 0, .id_lo = id, .map = MapId{1}}; }
    static RouteWaypoint waypoint(const char *name, Point2i point) { return {point, projection_mg, name}; }

    static std::shared_ptr<const RouteResult> route(
        const std::vector<Street> &streets, const std::vector<RouteWaypoint> &waypoints, uint64_t number = 1) {
        auto ret = std::make_shared<RouteResult>();
        ret->number = number;
        ret->status = RouteStatus::Done;
        ret->waypoints = waypoints;
        ret->isUsual = true;
        for (const Street &street : streets) {
            RouteSegment segment;
            segment.item = item(std::abs(street.id));
            segment.direction = street.id < 0 ? -1 : 1;
            segment.coords = {street.from, street.to};
            segment.length = qRound(map_distance(projection_mg, street.from, street.to));
            segment.speed = 50;
            segment.legIndex = street.leg;
            ret->segments.push_back(segment);
        }
        ret->finalize();
        return ret;
    }
    static RouteState state(const std::shared_ptr<const RouteResult> &route) {
        return {.route = route, .progress = route->start(), .status = route->status};
    }
    static TrackingUpdate at(Point2i point, int street = 0) {
        TrackingUpdate ret;
        ret.snappedMapCoord = point;
        if (street) ret.matchedItem = item(std::abs(street));
        ret.streetDirection = street < 0 ? -1 : street > 0 ? 1 : 0;
        return ret;
    }
    static QStringList names(const PausedTrip &trip) {
        QStringList ret;
        for (const RouteWaypoint &destination : trip.destinations()) ret << destination.description;
        return ret;
    }

    const std::vector<RouteWaypoint> m_stops{
        waypoint("Market", {2000, 0}), waypoint("Bridge", {4000, 0}), waypoint("Zoo", {5000, 0})};
    const std::vector<Street> m_streets{
        {1, {0, 0}, {1000, 0}}, {2, {1000, 0}, {2000, 0}}, {3, {2000, 0}, {4000, 0}, 1}, {4, {4000, 0}, {5000, 0}, 2}};

   private slots:
    void passesTheStops() {
        PausedTrip trip(m_stops, state(route(m_streets, m_stops)), reached);
        for (int x = 0; x <= 1900; x += 30) QVERIFY(!trip.update(at({x, 0}, x <= 1000 ? 1 : 2)));
        QVERIFY(trip.update(at({1960, 0}, 2)));
        QCOMPARE(names(trip), (QStringList{"Bridge", "Zoo"}));
        /* no position was close to it, for example in a tunnel */
        for (int x = 2030; x <= 3900; x += 30) QVERIFY(!trip.update(at({x, 0}, 3)));
        QVERIFY(trip.update(at({4200, 0}, 4)));
        QCOMPARE(names(trip), QStringList{"Zoo"});
        for (int x = 4230; x <= 4930; x += 30) QVERIFY(!trip.update(at({x, 0}, 4)));
        QVERIFY(trip.update(at({4960, 0}, 4)));
        QVERIFY(trip.destinations().empty());
        QVERIFY(!trip.update(at({4990, 0}, 4)));
    }

    /** It was already on its way when the driver has tapped the other place */
    void beginsInTheMiddle() {
        RouteState last = state(route(m_streets, m_stops));
        last.progress = *RouteLocator(last.route).find(last.progress, {1800, 0}, item(2), 10);
        PausedTrip trip(m_stops, last, reached);
        QVERIFY(!trip.update(at({1900, 0}, 2)));
        QVERIFY(trip.update(at({1960, 0}, 2)));
    }

    void otherStreetsDoNotCount() {
        PausedTrip trip(m_stops, state(route(m_streets, m_stops)), reached);
        /* a motorway beside the stop */
        for (int x = 0; x <= 2500; x += 30) QVERIFY(!trip.update(at({x, 40}, 9)));
        QCOMPARE(names(trip).size(), 3);
        /* the driver has taken another way to it, and comes from the other side */
        QVERIFY(trip.update(at({2000, 0}, 2)));
        QCOMPARE(names(trip), (QStringList{"Bridge", "Zoo"}));
    }

    /** The stop is at the end of a street, and the route comes back on it. The first way isn't the one back. */
    void sameStreetTwice() {
        const std::vector<RouteWaypoint> stops{waypoint("Farm", {1000, 300}), waypoint("Zoo", {2000, 0})};
        const auto there = route(
            {{1, {0, 0}, {1000, 0}},
             {2, {1000, 0}, {1000, 300}},
             {-2, {1000, 300}, {1000, 0}, 1},
             {3, {1000, 0}, {2000, 0}, 1}},
            stops);
        PausedTrip trip(stops, state(there), reached);
        for (int x = 0; x <= 990; x += 30) QVERIFY(!trip.update(at({x, 0}, 1)));
        for (int y = 10; y <= 240; y += 10) QVERIFY(!trip.update(at({1000, y}, 2)));
        QVERIFY(trip.update(at({1000, 260}, 2)));
        QCOMPARE(names(trip), QStringList{"Zoo"});
    }

    /** The route wasn't calculated yet, or it is still the one to other stops */
    void withoutARoute() {
        for (const auto &last : {route({}, m_stops), route(m_streets, {m_stops[0]})}) {
            PausedTrip trip(m_stops, state(last), reached);
            QVERIFY(!trip.update(at({1900, 0}, 2)));
            QVERIFY(trip.update(at({1960, 0}, 2)));
            QCOMPARE(names(trip), (QStringList{"Bridge", "Zoo"}));
            QVERIFY(!trip.chosenRoute());
        }
    }

    void remembersWhatWasChosen() {
        const auto usual = route(m_streets, m_stops);
        auto other = std::make_shared<RouteResult>(*usual);
        other->isUsual = false;
        QVERIFY(!PausedTrip(m_stops, state(usual), reached).chosenRoute());
        other->number = 7;
        const PausedTrip trip(m_stops, state(other), reached);
        QVERIFY(trip.chosenRoute());
        QCOMPARE(trip.chosenRoute()->number, other->number);
        QCOMPARE(trip.chosenRoute()->segments.size(), other->segments.size());
        /* the router is still looking for it */
        QCOMPARE(PausedTrip(m_stops, state(usual), reached, other).chosenRoute(), other);
    }

    /** Then other maps can be used, and the files of the last ones are deleted */
    void needsNoOpenMaps() {
        const auto map = std::make_shared<const MemoryMap>();
        auto chosen = std::make_shared<RouteResult>(*route(m_streets, m_stops));
        chosen->isUsual = false;
        chosen->maps = {Map(map, {})};
        QCOMPARE(map.use_count(), 2);
        PausedTrip trip(m_stops, state(chosen), reached);
        chosen.reset();
        QCOMPARE(map.use_count(), 1);
        QVERIFY(trip.chosenRoute());

        /* the same streets have other numbers there, and can have the other direction */
        const auto now = [](Point2i point) {
            TrackingUpdate ret = at(point, -7);
            ret.matchedItem->map = MapId{2};
            return ret;
        };
        for (int x = 0; x <= 1900; x += 30) QVERIFY(!trip.update(now({x, 3})));
        QVERIFY(trip.update(now({1970, 3})));
        QCOMPARE(names(trip), (QStringList{"Bridge", "Zoo"}));
        /* a motorway beside the next stop isn't the way to it */
        for (int x = 2030; x <= 4000; x += 30) QVERIFY(!trip.update(now({x, 40})));
        QVERIFY(trip.update(now({4000, 10})));
        QCOMPARE(names(trip), QStringList{"Zoo"});
    }

    void findsTheSameWay() {
        const auto way = [](uint64_t number, const std::vector<int> &streets, int start = 0) {
            std::vector<Street> ret;
            int x = start;
            for (const int street : streets) {
                ret.push_back({street, {x, 0}, {(x / 1000 + 1) * 1000, 0}});
                x = ret.back().to.x;
            }
            return route(ret, {}, number);
        };
        const auto chosen = way(1, {1, 2, 3, 4, 5});
        const auto usual = way(11, {1, 12, 13, 14, 5}), other = way(12, {1, 2, 23, 4, 5});
        const auto same = way(13, {2, 3, 4, 5}, 1500); /* the vehicle has moved */
        const auto find = [&](const std::vector<std::shared_ptr<const RouteResult>> &routes, uint64_t current) {
            return find_same_way(routes, current, *chosen);
        };
        QCOMPARE(find({usual, other, same}, 11), std::optional<uint64_t>(13));
        QCOMPARE(find({usual, other, same}, 13), std::nullopt);
        /* one that is only similar isn't what the driver wanted */
        QCOMPARE(find({usual, other}, 11), std::nullopt);
        QCOMPARE(find({usual}, 11), std::nullopt);
        QCOMPARE(find({}, 0), std::nullopt);
        /* the maps were replaced, so all streets have other numbers but are at the same places */
        const auto line = [](uint64_t number, int first, std::vector<Point2i> points) {
            std::vector<Street> ret;
            for (std::size_t i = 1; i < points.size(); i++)
                ret.push_back({first + static_cast<int>(i), points[i - 1], points[i]});
            auto changed = std::make_shared<RouteResult>(*route(ret, {}, number));
            for (RouteSegment &segment : changed->segments)
                segment.item.map = MapId{static_cast<std::uint32_t>(first / 10)};
            return std::shared_ptr<const RouteResult>(changed);
        };
        const auto hill = line(31, 30, {{0, 0}, {1000, 0}, {1500, 900}, {2000, 0}, {3000, 0}});
        const auto new_hill = line(32, 40, {{800, 0}, {1000, 0}, {1500, 900}, {2000, 0}, {3000, 0}});
        const auto new_usual = line(33, 40, {{800, 0}, {1000, 0}, {1500, 100}, {2000, 0}, {3000, 0}});
        const std::vector<std::shared_ptr<const RouteResult>> new_routes{new_usual, new_hill};
        QCOMPARE(find_same_way(new_routes, 33, *hill), std::optional<uint64_t>(32));
        QCOMPARE(find_same_way(new_routes, 32, *hill), std::nullopt);
        QCOMPARE(find_same_way(std::span(new_routes).first(1), 33, *hill), std::nullopt);
        /* The vehicle is in the middle of a long street, so the first line of the new routes begins somewhere on it.
         * The place is rounded. */
        const auto motorway = line(31, 30, {{0, 0}, {5000, 1000}, {5500, 1900}, {9000, 5000}, {12000, 1000}});
        for (const Point2i start : {Point2i{0, 0}, {1001, 200}, {3500, 701}, {4990, 998}}) {
            const auto new_way = line(42, 40, {start, {5000, 1000}, {5500, 1900}, {9000, 5000}, {12000, 1000}});
            const auto new_usual = line(43, 40, {start, {5000, 1000}, {12000, 1000}});
            const std::vector<std::shared_ptr<const RouteResult>> routes{new_usual, new_way};
            QCOMPARE(find_same_way(routes, 43, *motorway), std::optional<uint64_t>(42));
            /* He has chosen it on the way, and a vehicle that stands can also jump back a bit */
            const auto later = line(32, 30, {{3000, 600}, {5000, 1000}, {5500, 1900}, {9000, 5000}, {12000, 1000}});
            QCOMPARE(find_same_way(routes, 43, *later), std::optional<uint64_t>(42));
        }
        /* another street that leads to the same junction */
        const auto beside = line(42, 40, {{1000, 900}, {5000, 1000}, {5500, 1900}, {9000, 5000}, {12000, 1000}});
        const auto direct = line(43, 40, {{1000, 900}, {12000, 1000}});
        QCOMPARE(find_same_way(std::vector{direct, beside}, 43, *motorway), std::nullopt);
        /* only its last part is the same */
        const auto longer = line(42, 40, {{-3000, 0}, {5000, 1000}, {5500, 1900}, {9000, 5000}, {12000, 1000}});
        QCOMPARE(find_same_way(std::vector{direct, longer}, 43, *motorway), std::nullopt);
        /* two are as good, for example because only the end is left */
        QCOMPARE(find({way(21, {5}, 4000), way(22, {5}, 4000)}, 22), std::nullopt);
    }
};

QTEST_GUILESS_MAIN(TestPausedTrip)
#include "testPausedTrip.moc"
