#include <QTest>

#include <algorithm>
#include <atomic>
#include <memory>
#include <optional>
#include <tuple>
#include <vector>

#include "core/map_set.h"
#include "core/sea_merger.h"
#include "memory_map.h"

/** The sea of several maps, each of which has sea where the others are */
class TestSeaMerger : public QObject {
    Q_OBJECT

    using Maps = std::vector<std::shared_ptr<MemoryMap>>;

    /** A place far from the borders of the world. It has 16 squares of level 12, land is looked for in these. */
    static constexpr SeaSquare region = {10, 510, 730};
    static constexpr SeaSquare west = region.child(0), east = region.child(1);
    static constexpr int details = 14; /**< The order in which a map has everything */

    static std::vector<Map> open(const Maps &maps) {
        std::vector<Map> ret;
        for (const auto &map : maps) ret.emplace_back(map, MapOptions{});
        return ret;
    }

    /** What is drawn as sea */
    static std::vector<PointList> sea(
        const std::vector<Map> &maps, const SeaSquare &square = region, int order = details, bool merge = true) {
        MapCursor cursor(maps, {.area = square.area(), .order = order, .merge_sea = merge});
        std::vector<PointList> ret;
        while (MapItem *item = cursor.next()) {
            if (item->type() != type_poly_water_tiled) continue;
            const std::span<const Point2i> points = item->coordsInArea();
            if (!points.empty()) ret.emplace_back(points.begin(), points.end());
        }
        return ret;
    }

    /** Whether the middle of a square is drawn as sea */
    static bool isSea(const std::vector<PointList> &polygons, const SeaSquare &square) {
        const CoordRect area = square.area();
        const double x = area.left / 2. + area.right / 2. + 0.25, y = area.bottom / 2. + area.top / 2. + 0.25;
        return std::ranges::any_of(polygons, [&](const PointList &points) {
            bool is_inside = false;
            for (std::size_t i = 0, j = points.size() - 1; i < points.size(); j = i++) {
                const Point2i &a = points[i], &b = points[j];
                if ((a.y > y) != (b.y > y) && x < (double(b.x) - a.x) * (y - a.y) / (double(b.y) - a.y) + a.x)
                    is_inside = !is_inside;
            }
            return is_inside;
        });
    }

    static std::vector<SeaSquare> parts(const SeaSquare &square, int level) {
        std::vector<SeaSquare> ret = {square};
        while (ret.front().level < level) {
            std::vector<SeaSquare> smaller;
            for (const SeaSquare &s : ret) {
                for (int i = 0; i < 4; i++) smaller.push_back(s.child(i));
            }
            ret = std::move(smaller);
        }
        return ret;
    }

    static bool isSeaEverywhere(const std::vector<PointList> &polygons, const SeaSquare &square, int level = 14) {
        return std::ranges::all_of(parts(square, level), [&](const SeaSquare &s) { return isSea(polygons, s); });
    }
    static bool isLandEverywhere(const std::vector<PointList> &polygons, const SeaSquare &square, int level = 14) {
        return std::ranges::none_of(parts(square, level), [&](const SeaSquare &s) { return isSea(polygons, s); });
    }

    /** A map with land in one square, and with sea in all of the others around it */
    static std::shared_ptr<MemoryMap> country(const SeaSquare &land, int streets = LandCounter::max_count) {
        auto map = std::make_shared<MemoryMap>();
        for (const SeaSquare &square : parts(land, 12)) map->addLand(square, streets);
        for (int level = land.level; level > 0; level--) {
            for (int i = 0; i < 4; i++) {
                const SeaSquare square = land.ancestor(level - 1).child(i);
                if (square != land.ancestor(level)) map->addSea(square);
            }
        }
        return map;
    }

    /** A map with a coast in the first square of level 14 in @p square, and land in the rest of it */
    static std::shared_ptr<MemoryMap> coast(const SeaSquare &square) {
        auto map = std::make_shared<MemoryMap>();
        map->add(type_poly_water_tiled, coastline(square));
        for (const SeaSquare &part : parts(square, 14)) {
            if (part != square.child(0).child(0)) map->addLand(part, 10);
        }
        return map;
    }
    static PointList coastline(const SeaSquare &square) {
        const CoordRect a = square.child(0).child(0).area();
        return {{a.left, a.bottom}, {a.right, a.bottom}, {a.left + 300, a.top - 700}, {a.left, a.bottom}};
    }

   private slots:
    void findsTheSquares() {
        QVERIFY(SeaSquare::from({-20000000, -20000000, 20000000, 20000000}) == SeaSquare());
        for (const SeaSquare square : {SeaSquare{1, 1, 0}, {5, 17, 30}, region, {14, 8191, 12345}, {14, 0, 16383}}) {
            const CoordRect area = square.area();
            QVERIFY(SeaSquare::from(area) == square);
            QVERIFY(SeaSquare::from({area.left, area.bottom + 1, area.right - 1, area.top}) == square);
            QVERIFY(!SeaSquare::from({area.left + 500, area.bottom, area.right + 500, area.top}));
            QVERIFY(!SeaSquare::from({area.left, area.bottom, area.right, area.top - 500}));
            for (int i = 0; i < 4; i++) {
                const SeaSquare child = square.child(i);
                QVERIFY(child.ancestor(square.level) == square);
                const CoordRect part = child.area();
                QVERIFY(area.contains({part.left, part.bottom}) && area.contains({part.right, part.top}));
            }
        }
        QVERIFY(!SeaSquare::from({}));
        QVERIFY(!SeaSquare::from({5, 5, 5, 5}));
        QVERIFY(!SeaSquare::from({0, 0, 1000, 1000}));
    }

    /** That is what a single map looks like, everything else is sea */
    void doesNotChangeASingleMap() {
        const std::vector<Map> maps = open({country(west)});
        const std::vector<PointList> single = sea(maps);
        QVERIFY(isLandEverywhere(single, west));
        QVERIFY(isSeaEverywhere(single, east));
        QVERIFY(single == sea(maps, region, details, false));
    }

    void showsTheLandOfEachMap() {
        for (const Maps &maps : {Maps{country(west), country(east)}, Maps{country(east), country(west)}}) {
            const std::vector<PointList> before = sea(open(maps), region, details, false);
            QVERIFY(isSeaEverywhere(before, region));
            const std::vector<PointList> after = sea(open(maps));
            QVERIFY(isLandEverywhere(after, west));
            QVERIFY(isLandEverywhere(after, east));
            /* none of them has anything there */
            QVERIFY(isSeaEverywhere(after, region.child(2)));
            QVERIFY(isSeaEverywhere(after, region.child(3)));
        }
        const std::vector<PointList> three = sea(open({country(west), country(east), country(region.child(3))}));
        QVERIFY(isLandEverywhere(three, west));
        QVERIFY(isLandEverywhere(three, east));
        QVERIFY(isSeaEverywhere(three, region.child(2)));
        QVERIFY(isLandEverywhere(three, region.child(3)));
    }

    /** One item in the area is enough if the map says that there is no sea, there is not much in the mountains */
    void showsTheLandOfAnEmptyRegion() {
        const std::vector<PointList> polygons = sea(open({country(west, 1), country(east, 1)}));
        QVERIFY(isLandEverywhere(polygons, west));
        QVERIFY(isLandEverywhere(polygons, east));
    }

    void showsTheSameAtEachZoomLevel() {
        const std::vector<Map> maps = open({country(west), country(east)});
        for (int order = 0; order <= 18; order++) {
            const std::vector<PointList> polygons = sea(maps, region, order);
            /* there is no more than one answer for a square that is so small on the screen */
            const int level = std::min(order + 4, 12);
            if (level < west.level) continue;
            QVERIFY2(isLandEverywhere(polygons, west), qPrintable(QString("order %1").arg(order)));
            QVERIFY(isLandEverywhere(polygons, east));
            QVERIFY(isSeaEverywhere(polygons, region.child(2)));
        }
    }

    /** The parts of the screen are read separately, there must be no steps between them */
    void doesNotDependOnTheArea() {
        const auto east_coast = coast(east.child(2));
        east_coast->addSea(east.child(0));
        const std::vector<Map> maps = open({country(west), country(region.child(3)), east_coast});
        const std::vector<PointList> all = sea(maps);
        for (const SeaSquare &square : parts(region, 13)) {
            const std::vector<PointList> single = sea(maps, square);
            for (const SeaSquare &part : parts(square, 14)) QCOMPARE(isSea(single, part), isSea(all, part));
        }
    }

    /** A coast is much better than the squares of the other maps, it has to stay as it is */
    void keepsTheCoast() {
        const SeaSquare square = east.child(0);
        const auto map = coast(square);
        const SeaSquare small_sea = square.child(3).child(3);
        map->addSea(small_sea);
        for (const Maps &maps : {Maps{map, country(west)}, Maps{country(west), map}}) {
            const std::vector<PointList> polygons = sea(open(maps), square);
            QCOMPARE(std::ranges::count(polygons, coastline(square)), 1);
            for (const SeaSquare &part : parts(square, 14)) {
                if (part != square.child(0).child(0)) QCOMPARE(isSea(polygons, part), part == small_sea);
            }
        }
    }

    /**
     * At the border of a region the coast is cut off, and the rest of the square can be sea on the land of the other
     * map. The one that has more there is right.
     */
    void showsTheCoastOfTheMapWithTheMostLand() {
        const SeaSquare square = east.child(0), small = square.child(0).child(0);
        const CoordRect a = small.area();
        const PointList cut = {
            {a.left, a.bottom}, {a.right, a.bottom}, {a.right, a.top}, {a.left + 1, a.top}, {a.left, a.bottom}};
        /* more than what is enough to be sure that there is land */
        for (const auto &[streets, others, expected] :
             {std::tuple(300, 60, coastline(square)), {60, 300, cut}, {20, 0, coastline(square)}}) {
            const auto map = coast(square);
            map->addLand(small, streets);
            const auto neighbour = std::make_shared<MemoryMap>();
            neighbour->add(type_poly_water_tiled, cut);
            neighbour->addLand(small, others);
            for (const Maps &maps : {Maps{map, neighbour}, Maps{neighbour, map}})
                QVERIFY(sea(open(maps), small) == std::vector<PointList>{expected});
        }
    }

    /** The coast of the region ends in the square, but for the other map all of it is land */
    void showsTheLandUnderACoast() {
        const SeaSquare square = east.child(0), small = square.child(0).child(0);
        const auto map = coast(square);
        map->addLand(small, 20);
        for (const auto &[streets, is_land] : {std::pair(100, true), {10, false}, {2, false}}) {
            const auto other = std::make_shared<MemoryMap>();
            other->addLand(small, streets);
            for (const Maps &maps : {Maps{map, other}, Maps{other, map}}) {
                const std::vector<PointList> polygons = sea(open(maps), small);
                QVERIFY(polygons == (is_land ? std::vector<PointList>() : std::vector<PointList>{coastline(square)}));
            }
        }
    }

    /** Maps can have a part of the world in common */
    void showsACoastOfTwoMapsOnce() {
        const SeaSquare square = east.child(0);
        QCOMPARE(std::ranges::count(sea(open({coast(square), coast(square)}), square), coastline(square)), 1);
    }

    /** It isn't mistaken for a square if it only has points at the corners */
    void keepsACoastFromCornerToCorner() {
        const CoordRect a = east.child(0).child(0).child(0).area();
        const PointList line = {{a.left, a.bottom}, {a.right, a.bottom}, {a.right, a.top}, {a.left, a.bottom}};
        const auto map = std::make_shared<MemoryMap>();
        map->add(type_poly_water_tiled, line);
        QCOMPARE(std::ranges::count(sea(open({country(west), map})), line), 1);
    }

    /** There can be a gap between the squares of sea of a map. Nothing is there, so the map doesn't know anything. */
    void ignoresGapsInTheSea() {
        const auto map = country(west);
        const auto other = std::make_shared<MemoryMap>();
        other->addLand(region.child(3).child(0));
        const std::vector<PointList> polygons = sea(open({map, other}));
        QVERIFY(isSeaEverywhere(polygons, region.child(3).child(1)));
        QVERIFY(isLandEverywhere(polygons, region.child(3).child(0)));
    }

    void ignoresWhatCrossesTheSea_data() {
        QTest::addColumn<int>("type");
        QTest::newRow("ferry") << int(type_ferry);
        QTest::newRow("border") << int(type_border_country);
        QTest::newRow("cable") << int(type_powerline);
        QTest::newRow("lighthouse") << int(type_poi_custom0);
        QTest::newRow("trip with a ferry") << int(type_tracking_30);
        QTest::newRow("trip without a speed") << int(type_track_tracked);
        QTest::newRow("old route") << int(type_former_itinerary);
        QTest::newRow("route") << int(type_street_route);
    }
    void ignoresWhatCrossesTheSea() {
        QFETCH(int, type);
        const auto other = std::make_shared<MemoryMap>();
        other->addLand(east, 100, static_cast<enum item_type>(type));
        QVERIFY(isSeaEverywhere(sea(open({country(west), other})), east));
    }

    /** maptool also makes such squares where the map has streets, at the border of its region */
    void showsTheLandUnderLargeSquares() {
        const SeaSquare square = east.child(0);
        for (const auto &[streets, is_land] : {std::pair(LandCounter::max_count, true), {10, false}}) {
            const auto map = std::make_shared<MemoryMap>();
            map->addSea(square);
            map->addLand(square, streets); /* a few of them can be a bridge or a tunnel */
            QCOMPARE(isLandEverywhere(sea(open({map, country(west)})), square), is_land);
            QCOMPARE(isSeaEverywhere(sea(open({map, country(west)})), square), !is_land);
        }
    }

    /** The map knows where its coast is, a few things next to it are a bridge or a pier */
    void keepsSmallSquaresAtTheCoast() {
        const SeaSquare square = east.child(0), small = square.child(1).child(1);
        const auto map = coast(square);
        map->addSea(small);
        map->addLand(small);
        for (const auto &[streets, is_sea] : {std::pair(2, true), {20, false}}) {
            const auto other = std::make_shared<MemoryMap>();
            other->addLand(small, streets);
            const std::vector<PointList> polygons = sea(open({map, other}), square);
            QCOMPARE(isSea(polygons, small), is_sea);
            QVERIFY(!isSea(polygons, square.child(1).child(0)));
        }
    }

    /** From a map that wasn't made by maptool */
    void keepsOtherPolygons() {
        const auto map = std::make_shared<MemoryMap>();
        const CoordRect a = region.area();
        const PointList lake = {{a.left, a.bottom}, {a.right, a.bottom}, {a.right, a.top}, {a.left, a.bottom}};
        map->add(type_poly_water_tiled, lake);
        QVERIFY(sea(open({map, std::make_shared<MemoryMap>()})) == std::vector<PointList>{lake});
    }

    void needsMapsOfTheSameProjection() {
        const auto other = std::make_shared<MemoryMap>(projection_garmin);
        const auto map = country(west);
        QCOMPARE(sea(open({map, other})).size(), sea(open({map})).size());
        QCOMPARE(other->reads, 1);
    }

    /** A text file with a recorded trip doesn't know where land is, also if a part of it was on a ferry */
    void ignoresOtherKindsOfMaps() {
        const auto trip = std::make_shared<MemoryMap>(projection_mg, false);
        trip->addLand(region.child(3), 100, type_track);
        const PointList lake = coastline(west);
        trip->add(type_poly_water_tiled, lake);
        for (Maps maps : {Maps{country(west)}, Maps{country(west), country(east)}}) {
            std::vector<PointList> expected = sea(open(maps));
            QVERIFY(isSeaEverywhere(expected, region.child(3)));
            maps.insert(maps.begin(), trip);
            std::vector<PointList> polygons = sea(open(maps));
            QCOMPARE(std::ranges::count(polygons, lake), 1);
            std::erase(polygons, lake);
            QVERIFY(polygons == expected);
        }
        QCOMPARE(trip->reads, 2);
    }

    /** The land is counted once, not for each part of the screen */
    void remembersTheLand() {
        const Maps drivers = {country(west), country(east)};
        const std::vector<Map> maps = open(drivers);
        const std::vector<PointList> first = sea(maps);
        const int reads = drivers[0]->reads + drivers[1]->reads;
        QVERIFY(reads > 2);
        QVERIFY(sea(maps) == first);
        QCOMPARE(drivers[0]->reads + drivers[1]->reads, reads + 2);
    }

    void countsAsMuchAsNeeded() {
        const auto map = std::make_shared<MemoryMap>();
        map->addLand(west, 80);
        LandCounter counter;
        QVERIFY(!counter.count(west));
        counter.read(*map, west, 50);
        QCOMPARE(counter.count(west, 50), std::optional(50));
        QCOMPARE(counter.count(west, 5), std::optional(5));
        QVERIFY(!counter.count(west, 60)); /* there can be more */
        counter.read(*map, west, 1000);
        QCOMPARE(counter.count(west, 1000), std::optional(80));
        QCOMPARE(counter.count(west, 2000), std::optional(80));
    }

    /** The whole coast of a country has thousands of small squares, but they are not visible then */
    void readsLittleIfTheCountryIsVisible() {
        const auto map = std::make_shared<MemoryMap>(), other = std::make_shared<MemoryMap>();
        for (const SeaSquare &square : parts(region, 12)) map->addSea(square.child(0));
        map->addLand(region.child(0).child(0));
        other->addSea(region);
        const std::vector<Map> maps = open({map, other});
        const auto reads = [&](int order) {
            const int before = map->reads + other->reads;
            const std::vector<PointList> polygons = sea(maps, region, order);
            return map->reads + other->reads - before;
        };
        const int all = reads(4);
        QVERIFY2(all <= 8, qPrintable(QString::number(all)));
        QVERIFY(reads(details) >= 16); /* here it has to be exact */
    }

    /** Loading must not block the user interface, and must stop if the result isn't needed any more */
    void canBeInterrupted() {
        const std::vector<Map> maps = open({country(west), country(east)});
        std::atomic<bool> canceled = false;
        MapCursor cursor(maps, {.area = region.area(), .order = details, .merge_sea = true}, &canceled);
        MapCursor::Step step;
        do {
            step = cursor.step();
        } while (step == MapCursor::Step::Item);
        QVERIFY(step == MapCursor::Step::Busy);
        canceled = true;
        QVERIFY(cursor.step() == MapCursor::Step::End);
        QVERIFY(cursor.step() == MapCursor::Step::End);
    }
};

QTEST_GUILESS_MAIN(TestSeaMerger)
#include "testSeaMerger.moc"
