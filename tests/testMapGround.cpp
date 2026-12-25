#include <QTest>

#include <algorithm>
#include <memory>
#include <vector>

#include "core/map_ground.h"
#include "core/map_set.h"
#include "region_map.h"

using RegionMap::package;
using RegionMap::rectangle;
using RegionMap::toMap;

/** Where the maps know what is land and what is sea, and what of a binfile is left beside a package */
class TestMapGround : public QObject {
    Q_OBJECT

    static constexpr int details = 14;
    static constexpr double pixel = 1;
    static constexpr double meter = 1 / 111195.; /**< In degrees of latitude */

    static CoordRect area(double west, double south, double east, double north) {
        const Point2i a = *from_geo(projection_mg, {south, west}), b = *from_geo(projection_mg, {north, east});
        return {a.x, a.y, b.x, b.y};
    }

    static GroundPart groundOf(const std::vector<Map> &maps, const CoordRect &area) {
        return MapGround(maps).at(area, details, pixel);
    }

    /** A map without a border, with the land of a neighbour and a street in the area of the package */
    static std::shared_ptr<MemoryMap> binfile() {
        auto ret = std::make_shared<MemoryMap>();
        ret->add({.type = type_street_3_city, .points = toMap({{48.05, 11.02}, {48.05, 11.04}}), .label = "inside"});
        ret->add({.type = type_street_3_city, .points = toMap({{48.05, 11.08}, {48.05, 11.12}}), .label = "across"});
        ret->add({.type = type_street_3_city, .points = toMap({{48.05, 11.12}, {48.05, 11.14}}), .label = "outside"});
        return ret;
    }

    static QStringList labels(const std::vector<Map> &maps, const CoordRect &area) {
        const GroundPart ground = groundOf(maps, area);
        MapCursor cursor(maps, {.area = area, .order = details, .merge_sea = true, .ground = &ground});
        QStringList ret;
        while (MapItem *item = cursor.next()) ret << item->text(attr_label);
        return ret;
    }

   private slots:
    void onlyPackagesHaveABorder() {
        const CoordRect place = area(11.01, 48.01, 11.02, 48.02);
        const Map bin(binfile(), {});
        QVERIFY(groundOf({bin}, place).isPlain());
        /* a trip or a list of places isn't the map of a region */
        QVERIFY(groundOf({Map(std::make_shared<MemoryMap>(projection_mg, false), {})}, place).isPlain());
        QVERIFY(groundOf({}, place).has_gaps);

        const Map region = package({{rectangle(11, 48, 11.1, 48.1)}});
        GroundPart ground = groundOf({region}, place);
        QVERIFY(ground.isPlain() && ground.is_complete);
        ground = groundOf({region}, area(11.05, 48.01, 11.15, 48.02));
        QVERIFY(ground.has_gaps && !ground.is_complete);
        QCOMPARE(ground.areas.size(), size_t(1));
        ground = groundOf({region}, area(11.2, 48.01, 11.3, 48.02));
        QVERIFY(ground.has_gaps && ground.areas.empty());
        /* the binfile may have it */
        ground = groundOf({bin, region}, area(11.05, 48.01, 11.15, 48.02));
        QVERIFY(!ground.has_gaps && !ground.is_complete);
        QCOMPARE(ground.areas.size(), size_t(1));
        QVERIFY(ground.isBelow(bin.id()) && !ground.isBelow(region.id()));
        QVERIFY(groundOf({bin, region}, area(11.2, 48.01, 11.3, 48.02)).isPlain());
    }

    void onlyReadsWhatIsNeeded() {
        const auto below = binfile();
        const std::vector<Map> maps = {Map(below, {}), package({{rectangle(11, 48, 11.1, 48.1)}})};
        QCOMPARE(labels(maps, area(11.01, 48.01, 11.09, 48.09)), QStringList());
        QCOMPARE(below->reads.load(), 0);
        QCOMPARE(labels(maps, area(11.01, 48.01, 11.15, 48.09)), QStringList({"across", "outside"}));
        QVERIFY(below->reads.load() > 0);
        QCOMPARE(labels(maps, area(11.11, 48.01, 11.15, 48.09)), QStringList({"across", "outside"}));
        QCOMPARE(labels({maps[0]}, area(11.01, 48.01, 11.09, 48.09)), QStringList({"inside", "across"}));
    }

    /** A map that isn't the one of a region adds something that the package doesn't have, like height lines */
    void otherContentIsDrawnAbove() {
        const auto lines = std::make_shared<MemoryMap>(projection_mg, false);
        lines->add({.type = type_height_line_2, .points = toMap({{48.05, 11.02}, {48.05, 11.04}}), .label = "500 m"});
        const Map heights(lines, {}), region = package({{rectangle(11, 48, 11.1, 48.1)}});
        const CoordRect inside = area(11.01, 48.01, 11.09, 48.09), across = area(11.01, 48.01, 11.15, 48.09);
        for (const CoordRect &place : {inside, across}) {
            QCOMPARE(labels({heights, region}, place), QStringList("500 m"));
            QVERIFY(!groundOf({heights, region}, place).isBelow(heights.id()));
        }
        /* it doesn't know what is around the package */
        QVERIFY(groundOf({heights, region}, across).has_gaps);
    }

    /** The other map is better than nothing, for example if a package has no tiles for a level */
    void missingTilesAreInTheOtherMap() {
        const auto tiles = std::make_shared<RegionMap::Tiles>();
        tiles->has_all = false;
        const Map region = package({{rectangle(11, 48, 11.1, 48.1)}}, tiles);
        const CoordRect place = area(11.01, 48.01, 11.05, 48.09);
        QCOMPARE(labels({Map(binfile(), {}), region}, place), QStringList("inside"));
        QVERIFY(groundOf({Map(binfile(), {}), region}, place).isPlain());
        /* without another one it is still not a place without a map */
        QVERIFY(groundOf({region}, place).is_complete);
    }

    /** A tile can be damaged. This is only known when somebody has read it, and then the other map is needed. */
    void damageIsNoticedWhileReading() {
        const auto tiles = std::make_shared<RegionMap::Tiles>();
        const Map region = package({{rectangle(11, 48, 11.1, 48.1)}}, tiles), bin(binfile(), {});
        const std::vector<Map> both{bin, region}, one{region};
        const MapGround ground(both), alone(one);
        const auto reads_enough = [](const MapGround &ground, const GroundPart &part) {
            return !ground.isOutdated(part);
        };
        for (const CoordRect &place : {area(11.01, 48.01, 11.05, 48.09), area(11.05, 48.01, 11.15, 48.09)}) {
            tiles->has_all = true;
            const GroundPart before = ground.at(place, details, pixel), only = alone.at(place, details, pixel);
            QVERIFY(reads_enough(ground, before));
            tiles->has_all = false;
            QVERIFY(!reads_enough(ground, before));
            const GroundPart after = ground.at(place, details, pixel);
            QVERIFY(after.isPlain() && !after.is_complete);
            QVERIFY(reads_enough(ground, after));
            QVERIFY(reads_enough(alone, only)); /* there is nothing else */
        }
    }

    void areaCanHaveHolesAndIslands() {
        const std::vector<Map> maps = {package(
            {{rectangle(11, 48, 11.1, 48.1), rectangle(11.04, 48.04, 11.06, 48.06)},
             {rectangle(11.045, 48.045, 11.05, 48.05)},
             {rectangle(11.2, 48, 11.21, 48.01)}})};
        QVERIFY(groundOf(maps, area(11.01, 48.01, 11.03, 48.09)).is_complete);
        GroundPart ground = groundOf(maps, area(11.051, 48.051, 11.055, 48.055)); /* in the hole */
        QVERIFY(ground.has_gaps && !ground.is_complete);
        QVERIFY(groundOf(maps, area(11.046, 48.046, 11.049, 48.049)).is_complete); /* an island in it */
        ground = groundOf(maps, area(11.01, 48.01, 11.09, 48.09));
        QVERIFY(ground.has_gaps && !ground.is_complete);
        QCOMPARE(ground.areas.size(), size_t(2));
        QCOMPARE(ground.areas[0]->size() + ground.areas[1]->size(), size_t(3));
        QVERIFY(groundOf(maps, area(11.201, 48.001, 11.209, 48.009)).is_complete);
    }

    void neighboursHaveNoGap_data() {
        QTest::addColumn<double>("gap");
        QTest::addColumn<bool>("closed");
        QTest::newRow("overlap") << -50. << true;
        QTest::newRow("exact") << 0. << true;
        QTest::newRow("50 m") << 50. << true;
        QTest::newRow("100 m") << 100. << true;
        QTest::newRow("500 m") << 500. << false;
    }
    void neighboursHaveNoGap() {
        QFETCH(double, gap);
        QFETCH(bool, closed);
        const Map south = package({{rectangle(11, 48, 11.1, 48.05)}}),
                  north = package(
                      {{rectangle(11, 48.05 + gap * meter, 11.1, 48.1)}}, std::make_shared<RegionMap::Tiles>(),
                      "xx-two");
        /* the whole area is known, so that a binfile isn't needed there */
        QCOMPARE(groundOf({south, north}, area(11.01, 48.02, 11.09, 48.08)).is_complete, closed);
        const auto below = binfile();
        labels({south, Map(below, {}), north}, area(11.01, 48.02, 11.09, 48.08));
        QCOMPARE(below->reads.load() == 0, closed);

        /* where another border is near, there have to be seams */
        const GroundPart ground = groundOf({south, north}, area(11.05, 48.02, 11.15, 48.08));
        QVERIFY(ground.has_gaps && !ground.is_complete);
        QCOMPARE(!ground.seams.empty(), closed);
        for (const PointList &seam : ground.seams) {
            for (const Point2i &p : seam) {
                const std::optional<GeoCoord> geo = to_geo(projection_mg, p);
                QVERIFY(geo && std::abs(geo->lat - 48.05) < 300 * meter && geo->lng < 11.1 + 400 * meter);
            }
        }
    }

    /** The border to nobody isn't a seam, the package would look larger there */
    void otherBordersStay() {
        QVERIFY(groundOf({package({{rectangle(11, 48, 11.1, 48.1)}})}, area(11.05, 48.05, 11.15, 48.15)).seams.empty());
    }

    void areaIsSplitAtTheDateLine() {
        const std::vector<Map> maps = {
            package({{rectangle(179, -18, 180, -16)}, {rectangle(-180, -18, -179, -16)}}), Map(binfile(), {})};
        QVERIFY(groundOf(maps, area(179.5, -17.5, 179.99, -17)).is_complete);
        QVERIFY(groundOf(maps, area(-179.99, -17.5, -179.5, -17)).is_complete);
        GroundPart ground = groundOf(maps, area(178.5, -17.5, 179.99, -17));
        QVERIFY(!ground.is_complete);
        QCOMPARE(ground.areas.size(), size_t(1));
        ground = groundOf(maps, area(-180, -80, 180, 80));
        QCOMPARE(ground.areas.size(), size_t(2));
    }

    /** RegionPackage has checked the numbers, but the lines can still be anything */
    void damagedAreas() {
        const GeoCoord p{48, 11};
        const std::vector<RegionPackage::Polygon> areas = {
            {},
            {{}},
            {{p}},
            {{p, p, p, p, p}},
            {{p, {48, 12}, p}},
            {{}, rectangle(11, 48, 12, 49)},
            {rectangle(11, 48, 12, 49), {}, {p, p}},
            {{{48, 11}, {49, 12}, {49, 11}, {48, 12}, {48, 11}}},
            {rectangle(-180, -90, 180, 90)},
            {{{90, 0}, {-90, 0}, {90, 0.000001}, {90, 0}}}};
        for (const RegionPackage::Polygon &polygon : areas) {
            const std::vector<Map> maps = {package({polygon}), package({polygon, polygon}), Map(binfile(), {})};
            for (const CoordRect &place :
                 {area(11.01, 48.01, 11.02, 48.02), area(10, 47, 13, 50), area(-180, -85, 180, 85)}) {
                const GroundPart ground = groundOf(maps, place);
                for (const auto &rings : ground.areas) QVERIFY(!rings->empty() && rings->front().size() >= 4);
                labels(maps, place);
            }
        }
        /* a package without an area doesn't hide anything */
        QCOMPARE(labels({package({}), Map(binfile(), {})}, area(11.01, 48.01, 11.05, 48.09)), QStringList("inside"));
        QVERIFY(groundOf({package({{rectangle(-180, -90, 180, 90)}})}, area(-170, -80, 170, 80)).is_complete);
    }

    /** The sea that maptool puts on the land beside its region is only noticed if the package has replaced the rest */
    void wrongSeaBesideAPackageIsLeftOut() {
        const GeoCoord border{48.5, 11.5};
        const SeaSquare large = RegionMap::squareAt(border, 7);
        const CoordRect square = large.area();
        const auto below = std::make_shared<MemoryMap>();
        below->addSea(large);
        /* a strip of land to the east of the border */
        std::vector<SeaSquare> land;
        for (double north = -0.5; north <= 0.5; north += 0.02) {
            for (const double east : {0.03, 0.12}) {
                const SeaSquare place = RegionMap::squareAt({border.lat + north, border.lng + east}, 12);
                if (std::ranges::count(land, place)) continue;
                land.push_back(place);
                below->addLand(place);
            }
        }
        const Map region = package({{rectangle(5, 40, border.lng, 60)}});
        const auto isSea = [&](const std::vector<Map> &maps, const GeoCoord &geo) {
            const Point2i p = *from_geo(projection_mg, geo);
            /* far away, where a square is much smaller than the screen */
            const GroundPart ground = MapGround(maps).at(square, 5, 256);
            MapCursor cursor(maps, {.area = square, .order = 5, .merge_sea = true, .ground = &ground});
            bool ret = false;
            while (MapItem *item = cursor.next()) {
                if (item->type() != type_poly_water_tiled) continue;
                CoordRect bounds = CoordRect::at(item->coordsInArea().front());
                for (const Point2i &c : item->coordsInArea()) bounds.extend(c);
                ret |= bounds.contains(p);
            }
            return ret;
        };
        const GeoCoord beside{48.5, 11.53}, open_sea{48.5, 12.5};
        QVERIFY(square.contains(*from_geo(projection_mg, open_sea)));
        QVERIFY(isSea({Map(below, {})}, beside)); /* nothing has changed if there is only this map */
        QVERIFY(!isSea({Map(below, {}), region}, beside));
        QVERIFY(isSea({Map(below, {}), region}, open_sea));
    }
};

QTEST_GUILESS_MAIN(TestMapGround)
#include "testMapGround.moc"
