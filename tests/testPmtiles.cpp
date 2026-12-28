/**
 * @file
 * @brief The driver for maps with vector tiles, with small maps that are made by the tests
 *
 * What all drivers have in common is tested in testMapDrivers.cpp.
 *
 * `survivesDamage` always reads the same damaged maps. To look for more, for example with AddressSanitizer:
 *
 * - `NAVIT_TEST_FUZZ_SECONDS`: how long to go on with other ones
 * - `NAVIT_TEST_FUZZ_SEED`: a number, so that several processes don't do the same
 * - `NAVIT_TEST_FUZZ_MAP`: a real map, its tiles are damaged, too
 */

#include <QElapsedTimer>
#include <QLoggingCategory>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <numbers>
#include <set>
#include <thread>

#include "core/map_set.h"
#include "core/street_flags.h"
#include "map/pmtiles/vector_tile.h"
#include "map_fixture.h"
#include "vector_map.h"

using VectorMap::Archive;
using VectorMap::Feature;
using VectorMap::Kind;
using VectorMap::toMap;

namespace {

constexpr int no_cut = std::numeric_limits<int>::max();

struct ReadItem {
    ItemRef ref;
    PointList coords;
    QString label;
    std::optional<int> flags, height;
    std::vector<PointList> holes;
    std::optional<CoordRect> cut;
    QString numbers = {}, networks = {}; /**< Of a road */
    std::optional<int> min_height = {};
    QString building = {};
    std::optional<int> ground_size = {};

    bool operator==(const ReadItem &) const = default;
};

std::vector<ReadItem> read(const Map &map, const std::optional<MapSelection> &selection = std::nullopt) {
    std::vector<ReadItem> ret;
    const std::unique_ptr<ItemReader> reader = map.driver().read(selection);
    for (ItemReader::Step step; (step = reader->next()) != ItemReader::Step::End;) {
        if (step != ItemReader::Step::Item) continue;
        MapItem item(*reader);
        const std::span<const Point2i> coords = item.coords();
        ret.push_back(
            {.ref = item.ref(),
             .coords = {coords.begin(), coords.end()},
             .label = item.text(attr_label),
             .flags = item.number(attr_flags),
             .height = item.number(attr_height),
             .holes = item.holes(),
             .cut = reader->cutAt(),
             .numbers = item.text(attr_street_name_systematic),
             .networks = item.text(attr_street_network),
             .min_height = item.number(attr_min_height),
             .building = item.text(attr_building),
             .ground_size = item.number(attr_ground_size)});
    }
    return ret;
}

std::vector<ReadItem> of_type(const std::vector<ReadItem> &items, enum item_type type) {
    std::vector<ReadItem> ret;
    std::ranges::copy_if(items, std::back_inserter(ret), [&](const ReadItem &item) { return item.ref.type == type; });
    return ret;
}

Feature fuel(Point2i place, const char *name = "Fuel") {
    return {Kind::Points, {{"type", "poi_fuel"}, {"name", name}}, {{place}}};
}

}  // namespace

class TestPmtiles : public QObject {
    Q_OBJECT

    static constexpr TileAddress left{.zoom = 14, .x = 8100, .y = 5400}, right{.zoom = 14, .x = 8101, .y = 5400};
    QTemporaryDir m_dir;
    int m_files = 0;

    /** The cache of the files knows them by name, size and time, so each one gets a new name */
    QString newPath() { return m_dir.filePath(QString("map%1.pmtiles").arg(m_files++)); }
    Map open(const Archive &archive) {
        const QString path = newPath();
        return archive.write(path) ? MapFixture::open("pmtiles", path) : Map();
    }
    Map openTile(const std::vector<Feature> &features) {
        Archive archive;
        archive.tile(left) = VectorMap::layer(features);
        return open(archive);
    }

    /** Two tiles with an overlap of 20 units */
    static Archive twoTiles() {
        Archive ret;
        ret.tile(left) = VectorMap::layer({
            {Kind::Lines,
             {{"type", "street_1_city"}, {"name", "High Street"}, {"ref", "A1"}, {"oneway", 1.}},
             {{{3000, 1000}, {4116, 1000}}}},
            {Kind::Areas, {{"type", "poly_wood"}}, {{{4000, 2000}, {4116, 2000}, {4116, 2500}, {4000, 2500}}}},
            fuel({4090, 3000}),
            {Kind::Points, {{"type", "house_number"}, {"housenumber", "12a"}}, {{{5, 5}}}},
        });
        ret.tile(right) = VectorMap::layer({
            {Kind::Lines, {{"type", "street_1_city"}, {"name", "High Street"}}, {{{-20, 1000}, {500, 1500}}}},
            {Kind::Areas, {{"type", "poly_wood"}}, {{{-20, 2000}, {300, 2000}, {300, 2500}, {-20, 2500}}}},
            fuel({-6, 3000}),
        });
        return ret;
    }

    static void ignoreDamage(const char *problem) {
        QTest::ignoreMessage(
            QtCriticalMsg, QRegularExpression(QString("Some parts of the map .* are missing:.*%1").arg(problem)));
    }

   private slots:
    void initTestCase() { QVERIFY(m_dir.isValid() && MapFixture::init()); }

    void numbersTilesLikeTheSpecification() {
        QCOMPARE((TileAddress{0, 0, 0}.number()), 0u);
        QCOMPARE((TileAddress{1, 0, 0}.number()), 1u);
        QCOMPARE((TileAddress{1, 0, 1}.number()), 2u);
        QCOMPARE((TileAddress{1, 1, 1}.number()), 3u);
        QCOMPARE((TileAddress{1, 1, 0}.number()), 4u);
        QCOMPARE((TileAddress{2, 0, 0}.number()), 5u);
        QCOMPARE((TileAddress{12, 3423, 1763}.number()), 19078479u);
        std::set<std::uint64_t> numbers;
        for (std::uint32_t x = 0; x < 32; x++) {
            for (std::uint32_t y = 0; y < 32; y++) {
                const TileAddress tile{5, x, y};
                numbers.insert(tile.number());
                QVERIFY(TileAddress::fromNumber(tile.number()) == tile);
            }
        }
        QCOMPARE(numbers.size(), 1024u);
        QCOMPARE(*numbers.begin(), 341u);
        QCOMPARE(*numbers.rbegin(), 1364u);
        const TileAddress last{15, 32767, 0};
        QVERIFY(TileAddress::fromNumber(last.number()) == last);
        QVERIFY(!TileAddress::fromNumber(last.number() + 1));
        QVERIFY(!TileAddress::fromNumber(UINT64_MAX));
    }

    /** The range is found with a few steps, and no tile of it is left out */
    void skipsWhatIsOutsideOfTheRange() {
        const std::uint64_t first = TileAddress::firstNumber(8), end = TileAddress::firstNumber(9);
        for (const TileRange &range :
             {TileRange{0, 0, 255, 255},
              {0, 0, 0, 0},
              {120, 120, 135, 135},
              {255, 0, 255, 255},
              {3, 200, 90, 201},
              {},
              {300, 300, 310, 310}}) {
            std::int64_t found = 0;
            int skipped = 0;
            for (std::uint64_t number = first; number < end;) {
                const TileAddress tile = *TileAddress::fromNumber(number);
                if (range.contains(tile)) {
                    found++;
                    number++;
                    continue;
                }
                const std::uint64_t next = range.skip(tile);
                QVERIFY(next > number && next <= end);
                number = next;
                skipped++;
            }
            QCOMPARE(found, range.intersected({0, 0, 255, 255}).count());
            /* 65536 tiles are outside of the empty one */
            QVERIFY2(skipped <= 1200, qPrintable(QString::number(skipped)));
        }
        QCOMPARE(TileRange().skip({8, 17, 4}), end);
    }

    void readsItemsWithTheirAttributes() {
        const std::vector<ReadItem> items = read(openTile({
            {Kind::Lines,
             {{"type", "street_1_city"}, {"ref", "B7;E1"}, {"network", "gb:b-road;e-road"}, {"tunnel", true}},
             {{{0, 0}, {10, 20}, {30, 5}}}},
            {Kind::Areas,
             {{"type", "poly_building"}, {"height", 12.4}, {"levels", std::int64_t(2)}},
             {{{100, 100}, {200, 100}, {200, 200}, {100, 200}},
              {{120, 120}, {120, 140}, {140, 140}, {140, 120}},
              {{300, 300}, {310, 300}, {310, 310}}}},
            {Kind::Areas, {{"type", "poly_building"}, {"levels", 4.}}, {{{400, 400}, {410, 400}, {410, 410}}}},
            {Kind::Points, {{"type", "town_label_2e4"}, {"name", "Tref\xc3\xaf"}}, {{{50, 60}}, {{70, 80}}}},
            /* the centre of an area that is much larger than the tile */
            {Kind::Points, {{"type", "town_label_2e4"}}, {{{-300000, 90000}}}},
        }));
        QCOMPARE(items.size(), 6u);

        QVERIFY(items[0].ref.type == type_street_1_city);
        QVERIFY(items[0].coords == PointList({toMap(left, {0, 0}), toMap(left, {10, 20}), toMap(left, {30, 5})}));
        QCOMPARE(items[0].label, "B7;E1");
        QCOMPARE(items[0].numbers, "B7;E1");
        QCOMPARE(items[0].networks, "gb:b-road;e-road");
        QCOMPARE(items[1].networks, QString());
        QCOMPARE(items[0].flags, *ItemType(type_street_1_city).defaultFlags() | AF_UNDERGROUND);

        /* a feature with two buildings, the first one has a courtyard */
        QCOMPARE(items[1].coords.size(), 5u);
        QVERIFY(items[1].coords.front() == items[1].coords.back());
        QCOMPARE(items[1].holes.size(), 1u);
        QCOMPARE(items[1].height, 12);
        QCOMPARE(items[2].coords.size(), 4u);
        QVERIFY(items[2].holes.empty());
        QCOMPARE(items[2].height, 12);
        QCOMPARE(items[3].height, 12);

        QCOMPARE(items[4].label, QString::fromUtf8("Tref\xc3\xaf"));
        QVERIFY(items[5].coords == PointList({toMap(left, {70, 80})}));
        for (const ReadItem &item : items) QVERIFY(!item.cut);
    }

    void readsWhatIsKnownOfBuildings() {
        using Attributes = decltype(Feature::attributes);
        const auto read_one = [this](const Attributes &attributes) {
            Attributes all{{"type", "poly_building"}};
            all.insert(all.end(), attributes.begin(), attributes.end());
            return read(openTile({{Kind::Areas, all, {{{100, 100}, {200, 100}, {200, 200}}}}})).at(0);
        };
        const ReadItem all = read_one(
            {{"height", 12.4},
             {"levels", std::int64_t(9)},
             {"min_height", 3.6},
             {"min_level", std::int64_t(2)},
             {"building", "house"},
             {"layer", std::int64_t(1)}});
        QCOMPARE(all.height, 12);
        QCOMPARE(all.min_height, 4);
        QCOMPARE(all.building, "house");
        const ReadItem levels = read_one({{"levels", std::int64_t(5)}, {"min_level", std::int64_t(2)}});
        QCOMPARE(levels.height, 15);
        QCOMPARE(levels.min_height, 6);
        QCOMPARE(levels.building, QString());
        /* older packages have none of it */
        const ReadItem none = read_one({});
        QVERIFY(!none.height && !none.min_height && none.building.isEmpty());
        for (const double wrong : {0., -3., 1001., 1e300, std::numeric_limits<double>::quiet_NaN()}) {
            const ReadItem item = read_one({{"height", wrong}, {"min_height", wrong}});
            QVERIFY2(!item.height && !item.min_height, qPrintable(QString::number(wrong)));
            /* the number of floors can still be right */
            const ReadItem floors = read_one(
                {{"height", wrong},
                 {"levels", std::int64_t(6)},
                 {"min_height", wrong},
                 {"min_level", std::int64_t(1)}});
            QCOMPARE(floors.height, 18);
            QCOMPARE(floors.min_height, 3);
        }
        /* a thin roof stays above what is below it, although the numbers are rounded */
        using Heights = std::pair<double, double>;
        for (const auto &[exact, rounded] :
             {std::pair(Heights(4.5, 5), Heights(4, 5)),
              {{4.6, 5.4}, {4, 5}},
              {{5, 5.4}, {4, 5}},
              {{2.5, 3.2}, {2, 3}},
              {{4.4, 5.5}, {4, 6}}}) {
            const ReadItem roof = read_one({{"min_height", exact.first}, {"height", exact.second}});
            QCOMPARE(roof.min_height, int(rounded.first));
            QCOMPARE(roof.height, int(rounded.second));
        }
        /* it stands on the ground */
        QVERIFY(!read_one({{"min_height", 0.3}, {"height", 4.}}).min_height);
        QVERIFY(!read_one({{"min_height", 0.6}, {"height", 1.2}}).min_height);
    }

    /** Its height can depend on that, and has to be the same in all tiles that have a part of it */
    void knowsTheSizeOfBuildingsAtTheBorder_data() {
        QTest::addColumn<PointList>("ring"); /* in the units of the left tile */
        QTest::addColumn<bool>("known");
        const auto rectangle = [](int x0, int y0, int x1, int y1) {
            return PointList{{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
        };
        QTest::newRow("shed") << rectangle(4090, 100, 4100, 110) << true;
        QTest::newRow("house") << rectangle(4040, 100, 4159, 140) << true;
        QTest::newRow("goes far into the left one") << rectangle(4000, 100, 4100, 140) << false;
        QTest::newRow("goes far into the right one") << rectangle(4090, 100, 4170, 140) << false;
        QTest::newRow("long, but not across the border") << rectangle(4090, 100, 4100, 900) << true;
        QTest::newRow("inside") << rectangle(3000, 100, 3010, 110) << false; /* nobody has to know it */
    }
    void knowsTheSizeOfBuildingsAtTheBorder() {
        QFETCH(PointList, ring);
        QFETCH(bool, known);
        PointList shifted = ring;
        for (Point2i &p : shifted) p.x -= 4096;
        Archive archive;
        archive.tile(left) = VectorMap::layer({{Kind::Areas, {{"type", "poly_building"}}, {ring}}});
        archive.tile(right) = VectorMap::layer({{Kind::Areas, {{"type", "poly_building"}}, {shifted}}});
        const std::vector<ReadItem> items = read(open(archive));
        const double unit = (toMap(left, {4096, 0}).x - toMap(left, {0, 0}).x) / 4096.;
        const double size = double(ring[2].x - ring[0].x) * (ring[2].y - ring[0].y) * unit * unit;
        QVERIFY(!items.empty());
        for (const ReadItem &item : items) {
            QCOMPARE(item.ground_size.has_value(), known);
            if (known) QVERIFY(std::abs(*item.ground_size - size) <= 1 + size / 500);
        }
        if (known) QCOMPARE(items.size(), 2u);
    }

    /** Today's maps don't have them, see docs/pmtiles.rst */
    void readsWhatIsForAlerts() {
        const Map map = openTile({
            {Kind::Points, {{"type", "tec_common"}, {"maxspeed", 80.}, {"direction", 359.7}}, {{{10, 10}}}},
            {Kind::Points, {{"type", "tec_common"}, {"maxspeed", 5000.}, {"direction", -5.}}, {{{20, 10}}}},
            {Kind::Points, {{"type", "tec_common"}}, {{{30, 10}}}},
            {Kind::Points, {{"type", "poi_level_crossing"}, {"barrier", "no"}}, {{{40, 10}}}},
            {Kind::Points, {{"type", "poi_fuel"}, {"barrier", "no"}, {"maxspeed", 80.}}, {{{50, 10}}}},
            {Kind::Lines,
             {{"type", "street_1_city"}, {"hazard", "school_zone"}, {"hours", "Mo-Fr 08:00-09:00"}, {"maxspeed", 30.}},
             {{{0, 100}, {500, 100}}}},
            {Kind::Lines, {{"type", "street_1_city"}, {"hours", "Mo-Fr 08:00-09:00"}}, {{{0, 200}, {500, 200}}}},
            {Kind::Points, {{"type", "tec_common"}, {"enforcement", "traffic_signals"}}, {{{60, 10}}}},
            {Kind::Lines, {{"type", "rail_light"}, {"tram", true}}, {{{0, 300}, {500, 300}}}},
            {Kind::Lines, {{"type", "rail"}, {"tram", true}, {"service", "yard"}}, {{{0, 400}, {500, 400}}}},
            {Kind::Lines, {{"type", "street_1_city"}, {"tram", true}, {"service", "alley"}}, {{{0, 500}, {500, 500}}}},
        });
        struct Found {
            std::optional<int> limit, direction, tram;
            QString barrier, hazard, hours, enforcement, service;
        };
        std::vector<Found> found;
        const std::unique_ptr<ItemReader> reader = map.driver().read(std::nullopt);
        for (ItemReader::Step step; (step = reader->next()) != ItemReader::Step::End;) {
            if (step != ItemReader::Step::Item) continue;
            MapItem item(*reader);
            found.push_back(
                {.limit = item.number(attr_maxspeed),
                 .direction = item.number(attr_direction),
                 .tram = item.number(attr_rail_tram),
                 .barrier = item.text(attr_crossing_barrier),
                 .hazard = item.text(attr_street_hazard),
                 .hours = item.text(attr_open_hours),
                 .enforcement = item.text(attr_camera_enforcement),
                 .service = item.text(attr_rail_service)});
        }
        QCOMPARE(found.size(), 11u);
        QCOMPARE(found[0].limit, 80);
        QCOMPARE(found[0].direction, 0);
        for (const int without : {1, 2, 4, 5, 6}) {
            QVERIFY(!found[without].limit && !found[without].direction);
            QCOMPARE(found[without].barrier, QString());
        }
        QCOMPARE(found[3].barrier, "no");
        QCOMPARE(found[5].hazard, "school_zone");
        QCOMPARE(found[5].hours, "Mo-Fr 08:00-09:00");
        QCOMPARE(found[6].hours, QString());
        QCOMPARE(found[7].enforcement, "traffic_signals");
        QCOMPARE(found[8].tram, 1);
        QCOMPARE(found[9].service, "yard");
        for (const int without : {0, 9, 10}) QVERIFY(!found[without].tram);
        for (const int without : {0, 8, 10}) QCOMPARE(found[without].service, QString());
    }

    /** The map can be newer than Navit, or not be made for it */
    void leavesOutWhatItDoesNotKnow() {
        const std::vector<ReadItem> items = read(openTile({
            {Kind::Points, {{"type", "unknown_type"}, {"name", "X"}}, {{{50, 60}}}},
            {Kind::Points, {{"name", "without a type"}}, {{{50, 60}}}},
            {Kind::Points, {{"type", std::int64_t(5)}}, {{{50, 60}}}},
            {Kind::Points, {{"type", "street_1_city"}}, {{{50, 60}}}},
            {static_cast<Kind>(4), {{"type", "street_1_city"}}, {{{50, 60}, {70, 80}}}},
            {Kind::Points, {{"type", "poi_fuel"}, {"new", "attribute"}, {"name", 5.}, {"height", "high"}}, {{{1, 2}}}},
        }));
        QCOMPARE(items.size(), 1u);
        QVERIFY(items[0].ref.type == type_poi_fuel);
        QCOMPARE(items[0].label, "");
        QVERIFY(!items[0].height);
    }

    /** Tilemaker turns the areas around when it simplifies them */
    void readsAreasInBothDirections() {
        std::vector<PointList> rings{
            {{100, 100}, {200, 100}, {200, 200}, {100, 200}},
            {{120, 120}, {120, 140}, {140, 140}, {140, 120}},
            {{300, 300}, {310, 300}, {310, 310}}};
        for (int i = 0; i < 2; i++) {
            const std::vector<ReadItem> items = read(openTile({{Kind::Areas, {{"type", "poly_wood"}}, rings}}));
            QCOMPARE(items.size(), 2u);
            QCOMPARE(items[0].holes.size(), 1u);
            QCOMPARE(items[1].holes.size(), 0u);
            for (auto &ring : rings) std::ranges::reverse(ring);
        }
    }

    void continuesInTheNextTile() {
        const std::vector<ReadItem> items = read(open(twoTiles()));
        /* the overlap has it twice */
        QCOMPARE(of_type(items, type_poi_fuel).size(), 1u);
        const std::vector<ReadItem> houses = of_type(items, type_house_number);
        QCOMPARE(houses.size(), 1u);
        QCOMPARE(houses[0].label, "12a");

        const std::vector<ReadItem> streets = of_type(items, type_street_1_city);
        QCOMPARE(streets.size(), 2u);
        QCOMPARE(streets[0].flags.value_or(0) & AF_ONEWAY, AF_ONEWAY);
        QVERIFY(streets[0].coords.back().x == streets[1].coords.front().x);
        QVERIFY(std::abs(streets[0].coords.back().y - streets[1].coords.front().y) <= 12);
        QVERIFY(streets[0].coords.back() == toMap(left, {4096, 1000}));

        const std::vector<ReadItem> woods = of_type(items, type_poly_wood);
        QCOMPARE(woods.size(), 2u);
        const int border = toMap(right, {0, 0}).x;
        QCOMPARE(border, toMap(left, {4096, 0}).x);
        QVERIFY(woods[0].cut == (CoordRect{-no_cut, -no_cut, border, no_cut}));
        QVERIFY(woods[1].cut == (CoordRect{border, -no_cut, no_cut, no_cut}));
        /* the parts only touch each other, they would be darker where they overlap if they are a bit transparent */
        for (const Point2i &p : woods[0].coords) QCOMPARE_LE(p.x, border);
        for (const Point2i &p : woods[1].coords) QCOMPARE_GE(p.x, border);
    }

    /** Two tiles have the same point where a line or an area goes from one to the other, whatever its angle is */
    void hasTheSamePointsOnBothSidesOfABorder() {
        QRandomGenerator random(1);
        for (int i = 0; i < 100; i++) {
            const bool below = i % 2;
            const TileAddress other = below ? TileAddress{14, left.x, left.y + 1} : right;
            const auto place = [&](int from, int to) {
                const Point2i p{random.bounded(from, to), random.bounded(200, 3800)};
                return below ? Point2i{p.y, p.x} : p;
            };
            PointList line{place(3000, 4000), place(4200, 5000)}, area = line;
            area.push_back(place(6000, 7000));
            area.push_back(place(2000, 2900));
            const auto features = [](const PointList &line, const PointList &area) {
                return VectorMap::layer(
                    {{Kind::Lines, {{"type", "street_1_city"}}, {line}},
                     {Kind::Areas, {{"type", "poly_wood"}}, {area}}});
            };
            Archive archive;
            archive.tile(left) = features(line, area);
            for (PointList *points : {&line, &area}) {
                for (Point2i &p : *points) (below ? p.y : p.x) -= 4096;
            }
            /* simplified areas can have the other direction */
            if (random.bounded(2)) std::ranges::reverse(area);
            archive.tile(other) = features(line, area);

            const std::vector<ReadItem> items = read(open(archive));
            const Point2i corner = toMap(other, {0, 0});
            const auto points_on_border = [&](const ReadItem &item) {
                std::set<std::pair<int, int>> ret;
                for (const Point2i &p : item.coords) {
                    if (below ? p.y == corner.y : p.x == corner.x) ret.emplace(p.x, p.y);
                }
                return ret;
            };
            for (const enum item_type type : {type_street_1_city, type_poly_wood}) {
                const std::vector<ReadItem> parts = of_type(items, type);
                QCOMPARE(parts.size(), 2u);
                QCOMPARE(points_on_border(parts[0]).size(), type == type_poly_wood ? 2u : 1u);
                QVERIFY(points_on_border(parts[0]) == points_on_border(parts[1]));
            }
        }
    }

    void tellsWhereAreasWereCut_data() {
        QTest::addColumn<PointList>("ring");
        QTest::addColumn<int>("sides");
        const auto rectangle = [](int x0, int y0, int x1, int y1) {
            return PointList{{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
        };
        using enum VectorTile::Side;
        QTest::newRow("inside") << rectangle(10, 10, 100, 100) << 0;
        QTest::newRow("ends exactly at all sides") << rectangle(0, 0, 4096, 4096) << 0;
        QTest::newRow("west") << rectangle(-64, 0, 100, 4096) << int(West);
        QTest::newRow("north") << rectangle(0, -1, 100, 100) << int(North);
        QTest::newRow("east") << rectangle(10, 10, 4097, 100) << int(East);
        QTest::newRow("south") << rectangle(10, 10, 100, 4160) << int(South);
        QTest::newRow("corner") << rectangle(4000, -64, 4160, 100) << (North | East);
        QTest::newRow("everything") << rectangle(-64, -64, 4160, 4160) << (West | North | East | South);
    }
    void tellsWhereAreasWereCut() {
        QFETCH(PointList, ring);
        QFETCH(int, sides);
        const std::vector<ReadItem> items = read(openTile({{Kind::Areas, {{"type", "poly_wood"}}, {ring}}}));
        QCOMPARE(items.size(), 1u);
        QCOMPARE(items[0].cut.has_value(), sides != 0);
        if (!sides) return;
        const Point2i north_west = toMap(left, {0, 0}), south_east = toMap(left, {4096, 4096});
        const CoordRect expected{
            sides & VectorTile::West ? north_west.x : -no_cut, sides & VectorTile::South ? south_east.y : -no_cut,
            sides & VectorTile::East ? south_east.x : no_cut, sides & VectorTile::North ? north_west.y : no_cut};
        QVERIFY(items[0].cut == expected);
    }

    /** An area that goes over a side in several places has several parts. A line that connects them would be visible.
     */
    void cutsAreasIntoSeveralParts() {
        /* the back of a comb is in the next tile in the west, two of its three teeth have a hole in this one */
        const PointList comb = {{-50, 100}, {3000, 100}, {3000, 200}, {-20, 200},  {-20, 300},  {500, 300},
                                {500, 400}, {-20, 400},  {-20, 1000}, {900, 1000}, {900, 2000}, {-50, 2000}};
        const PointList first_hole = {{100, 120}, {100, 180}, {200, 180}, {200, 120}},
                        cut_hole = {{-10, 1100}, {-10, 1200}, {500, 1200}, {500, 1100}};
        for (int side = 0; side < 4; side++) {
            const auto turned = [&](PointList ring) {
                for (Point2i &p : ring) {
                    for (int i = 0; i < side; i++) p = {4096 - p.y, p.x};
                }
                return ring;
            };
            const std::vector<ReadItem> items = read(openTile(
                {{Kind::Areas,
                  {{"type", "poly_wood"}, {"name", "Wood"}},
                  {turned(comb), turned(cut_hole), turned(first_hole)}}}));
            QCOMPARE(items.size(), 3u);
            std::vector<std::pair<int, std::size_t>> parts; /* the length and the number of holes */
            for (const ReadItem &item : items) {
                QCOMPARE(item.label, "Wood");
                QVERIFY(item.cut.has_value());
                CoordRect bounds = CoordRect::at(item.coords.front());
                for (const Point2i &p : item.coords) bounds.extend(p);
                parts.emplace_back(static_cast<int>(std::max(bounds.width(), bounds.height())), item.holes.size());
            }
            std::ranges::sort(parts);
            const auto length = [](int units) {
                return static_cast<int>(std::lround((toMap(left, {units, 0}).x - toMap(left, {0, 0}).x)));
            };
            const std::pair<int, std::size_t> expected[] = {{length(500), 0}, {length(1000), 1}, {length(3000), 1}};
            for (int i = 0; i < 3; i++) {
                QCOMPARE_LE(std::abs(parts[i].first - expected[i].first), 1);
                QCOMPARE(parts[i].second, expected[i].second);
            }
        }
    }

    /** Every place in an area is in one part of one tile, and the parts have no border that isn't one */
    void cutsAnyAreaCorrectly() {
        QRandomGenerator random(1);
        constexpr int size = 4096;
        using Doubles = std::pair<double, double>;
        const auto is_inside = [](const auto &ring, Doubles p) {
            bool ret = false;
            for (std::size_t i = 0; i < ring.size(); i++) {
                const auto &a = ring[i], &b = ring[(i + 1) % ring.size()];
                if ((a.y > p.second) != (b.y > p.second) &&
                    p.first < a.x + (p.second - a.y) / (b.y - a.y) * (b.x - a.x))
                    ret = !ret;
            }
            return ret;
        };
        for (int i = 0; i < 300; i++) {
            /* around the corner of four tiles, with a hole that is a smaller copy */
            const int corners = random.bounded(5, 40);
            PointList border, hole;
            for (int j = 0; j < corners; j++) {
                const double angle = 2 * std::numbers::pi * j / corners, radius = random.bounded(300, 3000);
                const Point2i p{static_cast<int>(radius * std::cos(angle)), static_cast<int>(radius * std::sin(angle))};
                border.push_back(p);
                hole.insert(hole.begin(), {p.x / 2, p.y / 2});
            }
            std::vector<std::vector<std::vector<Point2i>>> parts;
            for (int tile = 0; tile < 4; tile++) {
                const Point2i offset{tile % 2 * size, tile / 2 * size};
                std::vector<PointList> rings{border, hole};
                for (PointList &ring : rings) {
                    for (Point2i &p : ring) p = {p.x + offset.x, p.y + offset.y};
                }
                const QByteArray data = VectorMap::layer({{Kind::Areas, {{"type", "poly_wood"}}, rings}});
                const char *problem = nullptr;
                const CachedFile::Made made = VectorTile::decode(
                    {reinterpret_cast<const unsigned char *>(data.data()), std::size_t(data.size())}, problem);
                QVERIFY(!problem);
                const VectorTile decoded(made.bytes.get());
                for (std::size_t j = 0; j < decoded.size(); j++) {
                    auto &part = parts.emplace_back();
                    for (std::size_t k = 0; k < decoded.parts(j); k++) {
                        auto &ring = part.emplace_back();
                        for (const VectorTile::Point p : decoded.part(j, k))
                            ring.push_back({p.x - offset.x, p.y - offset.y});
                    }
                    /* along a side of the tile, right beside it has to be the area */
                    for (std::size_t k = 1; k < part[0].size(); k++) {
                        const Point2i a = part[0][k - 1], b = part[0][k];
                        const bool vertical = a.x == b.x && a.x == 0, horizontal = a.y == b.y && a.y == 0;
                        if ((!vertical && !horizontal) || std::abs(a.x - b.x) + std::abs(a.y - b.y) < 8) continue;
                        QVERIFY(is_inside(border, {(a.x + b.x) / 2. + 1e-3, (a.y + b.y) / 2. + 1e-3}));
                    }
                }
            }
            for (int j = 0; j < 100; j++) {
                const Doubles p{random.bounded(6000) - 2999.5, random.bounded(6000) - 2999.5};
                /* the new points on the cut are rounded */
                bool is_near = false;
                for (const PointList &ring : {border, hole}) {
                    for (const double dx : {-1., 1.}) {
                        for (const double dy : {-1., 1.})
                            is_near |= is_inside(ring, {p.first + dx, p.second + dy}) != is_inside(ring, p);
                    }
                }
                if (is_near) continue;
                int count = 0;
                for (const auto &part : parts) {
                    bool inside = is_inside(part[0], p);
                    for (std::size_t k = 1; k < part.size(); k++) {
                        if (!is_inside(part[k], p)) continue;
                        /* the hole belongs to this part */
                        QVERIFY(is_inside(part[0], p));
                        inside = false;
                    }
                    count += inside;
                }
                QCOMPARE(count, is_inside(border, p) && !is_inside(hole, p) ? 1 : 0);
            }
        }
    }

    /** What is outside of the tile isn't there twice, also if it only touches the border */
    void leavesOutAreasOutsideOfTheTile() {
        const auto area = [](PointList ring) { return Feature{Kind::Areas, {{"type", "poly_wood"}}, {ring}}; };
        QVERIFY(read(openTile({
                         area({{-60, 100}, {0, 100}, {0, 200}, {-60, 200}}),
                         area({{100, 4096}, {200, 4096}, {200, 4160}}),
                         area({{-50, 20}, {20, -50}, {-50, -50}}),
                         /* it goes around the tile */
                         area({{-60, -60}, {5000, -60}, {5000, -30}, {-30, -30}, {-30, 5000}, {-60, 5000}}),
                         /* no area at all */
                         area({{10, 10}, {20, 20}, {30, 30}}),
                         area({{10, 10}, {20, 20}}),
                         area({{10, 10}}),
                     }))
                    .empty());
    }

    void readsTheZoomForTheOrder() {
        Archive archive;
        archive.min_zoom = 5;
        for (const int zoom : {5, 6, 9, 12, 14}) {
            const std::uint32_t shift = 14 - zoom;
            archive.tile({zoom, left.x >> shift, left.y >> shift}) =
                VectorMap::layer({fuel({10, 10}, qPrintable(QString::number(zoom)))});
        }
        const Map map = open(archive);
        for (const auto &[order, zoom] : {std::pair(0, 5), {5, 5}, {7, 9}, {9, 9}, {10, 12}, {14, 14}, {18, 14}}) {
            const std::vector<ReadItem> items =
                read(map, MapSelection{.area = {-20000000, -20000000, 20000000, 20000000}, .order = order});
            QCOMPARE(items.size(), 1u);
            QCOMPARE(items[0].label, QString::number(zoom));
        }
    }

    /** Nothing has to be read for that, only the directory */
    void knowsWhichTilesAreMissing() {
        Archive archive = twoTiles();
        archive.min_zoom = 12;
        archive.tile({12, left.x >> 2, left.y >> 2}) = VectorMap::layer({fuel({9, 9})});
        const Map map = open(archive);
        const auto has = [&](const Point2i &from, const Point2i &to, int order, bool is_elsewhere = false) {
            CoordRect area = CoordRect::at(from);
            area.extend(to);
            const auto elsewhere = [&](std::uint64_t number, const CoordRect &) {
                return is_elsewhere && number != left.number();
            };
            return map.driver().hasTiles({.area = area, .order = order, .is_elsewhere = elsewhere});
        };
        const Point2i in_left = toMap(left, {2000, 2000}), in_right = toMap(right, {2000, 2000}),
                      below = toMap(left, {2000, 6000});
        QVERIFY(has(in_left, in_right, 14));
        QVERIFY(!has(in_left, below, 14));
        QVERIFY(has(in_left, below, 14, true)); /* the ones that somebody else has don't matter */
        QVERIFY(has(in_left, below, 12));
        QVERIFY(has(in_left, in_left, 13)); /* it is drawn with the next level */
    }

    /** They are only noticed when they are read, because looking for them takes too long */
    void remembersDamagedTiles() {
        const QRegularExpression missing("Some parts of the map.*are missing: tile 14/");
        const Point2i in_left = toMap(left, {2000, 2000}), in_right = toMap(right, {2000, 2000});
        const auto has = [](const Map &map, const Point2i &place, int margin = 0) {
            return map.driver().hasTiles(
                {.area = {place.x - margin, place.y - margin, place.x + margin, place.y + margin}, .order = 14});
        };
        const auto readAt = [](const Map &map, const Point2i &place) {
            return read(map, MapSelection{CoordRect::at(place), 14}).size();
        };
        Archive archive = twoTiles();
        archive.tile(left) = "damaged";
        QTest::ignoreMessage(QtCriticalMsg, missing);
        const Map map = open(archive);
        QVERIFY(has(map, in_left));
        QCOMPARE(readAt(map, in_left), 0u);
        QVERIFY(!has(map, in_left));
        readAt(map, in_right);
        QVERIFY(has(map, in_right));
        /* so many aren't looked for, but the damaged ones are known */
        QVERIFY(!has(map, in_left, 50000));
        QVERIFY(map.driver().hasTiles(
            {.area = {in_left.x - 50000, in_left.y - 50000, in_left.x + 50000, in_left.y + 50000},
             .order = 14,
             .is_elsewhere = [](std::uint64_t number, const CoordRect &) { return number == left.number(); }}));

        /* both have the same content, and it is only decoded for the first one */
        archive.tile(right) = "damaged";
        QTest::ignoreMessage(QtCriticalMsg, missing);
        const Map both = open(archive);
        readAt(both, in_left);
        QVERIFY(!has(both, in_left) && has(both, in_right));
        readAt(both, in_right);
        QVERIFY(!has(both, in_right));

        /* a part of it can be used, but something is missing */
        archive.tile(left) = VectorMap::layer({fuel({9, 9})}) + "damaged";
        QTest::ignoreMessage(QtCriticalMsg, missing);
        const Map part = open(archive);
        QCOMPARE(readAt(part, toMap(left, {9, 9})), 1u);
        QVERIFY(!has(part, in_left));
    }

    void readsOnlyTheArea() {
        const Map map = open(twoTiles());
        const Point2i place = toMap(left, {4090, 3000});
        const std::vector<ReadItem> items = read(map, MapSelection{CoordRect::at(place)});
        QCOMPARE(items.size(), 1u);
        QCOMPARE(items[0].label, "Fuel");
        QVERIFY(read(map, MapSelection{{0, 0, 100, 100}}).empty());
        QVERIFY(read(map, MapSelection{CoordRect()}).empty());
        /* as far away as possible */
        const int max = std::numeric_limits<int>::max(), min = std::numeric_limits<int>::min();
        QCOMPARE(read(map, MapSelection{{min, min, max, max}}), read(map));
    }

    void readsLayersWithDifferentUnits() {
        Archive archive;
        archive.tile(left) = VectorMap::layer({{Kind::Points, {{"type", "poi_fuel"}}, {{{400, 400}}}}}) +
                             VectorMap::layer({{Kind::Points, {{"type", "poi_bank"}}, {{{400, 400}}}}}, 512);
        const Map map = open(archive);
        for (const auto &[type, p] : {std::pair(type_poi_fuel, Point2i{400, 400}), {type_poi_bank, {3200, 3200}}}) {
            const std::vector<ReadItem> items = read(map, MapSelection{CoordRect::at(toMap(left, p))});
            QCOMPARE(items.size(), 1u);
            QVERIFY(items[0].ref.type == type);
            QVERIFY(items[0].coords == PointList{toMap(left, p)});
        }
    }

    /** A big area is read in the order of the file, without going through all tiles of the map */
    void readsABigArea() {
        Archive archive;
        for (std::uint32_t x = 8000; x < 8100; x++) {
            for (std::uint32_t y = 5000; y < 5100; y++) archive.tile({14, x, y}) = VectorMap::layer({fuel({9, 9})});
        }
        const Map map = open(archive);
        const Point2i first = toMap({14, 8040, 5059}, {9, 9}), last = toMap({14, 8059, 5040}, {9, 9});
        const std::unique_ptr<ItemReader> reader =
            map.driver().read(MapSelection{.area = {first.x, first.y, last.x, last.y}, .order = 14});
        int items = 0, steps = 0;
        for (ItemReader::Step step; (step = reader->next()) != ItemReader::Step::End; steps++)
            items += step == ItemReader::Step::Item;
        QCOMPARE(items, 400);
        QVERIFY2(steps < 1200, qPrintable(QString::number(steps)));
    }

    /** Tiles with the same content are only once in the file, and are items of their own */
    void readsRepeatedTiles() {
        Archive archive;
        const std::uint64_t first = left.number();
        for (int i = 0; i < 50; i++) archive.tiles[first + i] = VectorMap::layer({fuel({9, 9})});
        QCOMPARE_LT(archive.data().size(), 500);
        const std::vector<ReadItem> items = read(open(archive));
        QCOMPARE(items.size(), 50u);
        for (int i = 0; i < 50; i++) {
            QCOMPARE(items[i].ref.id_hi, static_cast<int>(first) + i);
            const TileAddress tile = *TileAddress::fromNumber(first + i);
            QVERIFY(items[i].coords == PointList{toMap(tile, {9, 9})});
        }
    }

    /** There is no data for anything else, see testMapCollection.cpp for what that means */
    void canOnlyBeDrawn() {
        const Map map = open(twoTiles());
        const MapCollection maps({map});
        QCOMPARE(maps.maps().size(), 1u);
        QVERIFY(maps.maps(MapUse::Route).empty());
        QVERIFY(maps.maps(MapUse::Search).empty());
        QVERIFY(!map.driver().hasTiledSea());
    }

    void doesNotFindOtherIds() {
        const Map map = open(twoTiles());
        const std::unique_ptr<ItemReader> reader = map.driver().read(std::nullopt);
        const int tile = read(map).front().ref.id_hi;
        QVERIFY(reader->find({tile, 0}));
        for (const ItemId id : {ItemId{tile, 1000}, {tile, -1}, {-1, 0}, {3, 0}, {std::numeric_limits<int>::max(), 0}})
            QVERIFY(!reader->find(id));
        QVERIFY(reader->find({tile, 0}));
    }

    void readsDirectoriesOfDirectories() {
        Archive archive;
        archive.leaf_size = 7;
        for (std::uint32_t i = 0; i < 100; i++) {
            archive.tile({14, 8000 + 3 * i, 5000 + i % 13}) =
                VectorMap::layer({fuel({7, 7}, qPrintable(QString::number(i)))});
        }
        const Map map = open(archive);
        for (std::uint32_t i = 0; i < 100; i++) {
            const Point2i p = toMap({14, 8000 + 3 * i, 5000 + i % 13}, {7, 7});
            const std::vector<ReadItem> items = read(map, MapSelection{CoordRect::at(p)});
            QCOMPARE(items.size(), 1u);
            QCOMPARE(items[0].label, QString::number(i));
            QVERIFY(read(map, MapSelection{CoordRect::at(toMap({14, 8001 + 3 * i, 5000 + i % 13}, {7, 7}))}).empty());
        }
    }

    /** The offsets need more than 32 bits, also if they had a sign */
    void readsLargeFiles() {
        Archive archive = twoTiles();
        archive.leaf_size = 1;
        const std::size_t count = read(open(archive)).size();
        for (const qint64 gap : {qint64(3) << 30, qint64(5) << 30}) {
            archive.gap = gap;
            const QString path = newPath();
            if (!archive.write(path)) QSKIP("The file system doesn't have sparse files, or no space");
            QCOMPARE(read(MapFixture::open("pmtiles", path)).size(), count);
            QVERIFY(QFile::remove(path));
        }
    }

    /** Windows can only delete a file if nobody has opened it */
    void closesTheFile() {
        const QString path = m_dir.filePath(QStringLiteral("Zürich 東京 Москва.pmtiles"));
        QVERIFY(twoTiles().write(path));
        QVERIFY(!read(MapFixture::open("pmtiles", path)).empty());
        QVERIFY(QFile::remove(path));
    }

    /** Somebody writes to the file of a map that is open. That is a mistake, but not a reason to crash. */
    void survivesAChangedFile() {
        const QString path = newPath();
        Archive archive;
        archive.leaf_size = 1;
        for (std::uint32_t x = 8100; x < 8110; x++) archive.tile({14, x, 5400}) = VectorMap::layer({fuel({9, 9})});
        QVERIFY(archive.write(path));
        const Map map = MapFixture::open("pmtiles", path);
        QCOMPARE(read(map, MapSelection{CoordRect::at(toMap(left, {9, 9}))}).size(), 1u);
        ignoreDamage("a directory can't be read");
        QVERIFY(QFile::resize(path, 200));
        /* there may be something in the cache */
        QCOMPARE_LT(read(map).size(), 10u);
    }

    void refusesOtherFiles_data() {
        QTest::addColumn<int>("offset");
        QTest::addColumn<int>("value");
        QTest::addColumn<QString>("error");
        QTest::newRow("no archive") << 0 << int('X') << "the file is not a map";
        QTest::newRow("other version") << 7 << 4 << "has version 4";
        QTest::newRow("directories outside of the file") << 14 << 1 << "a part of the file is missing";
        QTest::newRow("size that overflows") << 23 << 0xff << "a part of the file is missing";
        QTest::newRow("no directory") << 16 << 0 << "the directory is damaged";
        QTest::newRow("tiles outside of the file") << 69 << 1 << "a part of the file is missing";
        QTest::newRow("unknown compression") << 98 << 4 << "unknown compression";
        QTest::newRow("pictures") << 99 << 2 << "no vector tiles";
        QTest::newRow("minimum above maximum") << 100 << 15 << "zoom levels 15 to 14";
        QTest::newRow("too much zoom") << 101 << 16 << "zoom levels 14 to 16";
        QTest::newRow("no tiles") << 101 << 13 << "the directory is damaged";
    }
    void refusesOtherFiles() {
        QFETCH(int, offset);
        QFETCH(int, value);
        QFETCH(QString, error);
        QByteArray data = twoTiles().data();
        data[offset] = static_cast<char>(value);
        if (offset == 101 && value == 13) data[100] = 13;
        const QString path = newPath();
        QVERIFY(Archive::writeFile(path, data));
        QTest::ignoreMessage(QtCriticalMsg, QRegularExpression("Can't open the map.*" + error));
        QVERIFY(!MapFixture::open("pmtiles", path));
    }
    void refusesMissingFiles() {
        QTest::ignoreMessage(QtCriticalMsg, QRegularExpression("Can't open the map.*the file can't be read"));
        QVERIFY(!MapFixture::open("pmtiles", newPath()));
    }

    void refusesDamagedDirectories_data() {
        QTest::addColumn<QList<quint64>>("numbers");
        const quint64 first = left.number(), end = TileAddress::firstNumber(15);
        QTest::newRow("no entries") << QList<quint64>{0};
        QTest::newRow("more entries than there are") << QList<quint64>{3, first, 1, 5, 1};
        QTest::newRow("huge number of entries") << QList<quint64>{UINT64_MAX, first, 1, 5, 1};
        QTest::newRow("the same tile twice") << QList<quint64>{2, first, 0, 1, 1, 5, 5, 1, 0};
        QTest::newRow("numbers that overflow") << QList<quint64>{2, first, UINT64_MAX, 1, 1, 5, 5, 1, 0};
        QTest::newRow("tile behind the last zoom") << QList<quint64>{1, end, 1, 5, 1};
        QTest::newRow("run behind the last zoom") << QList<quint64>{1, end - 2, 3, 5, 1};
        QTest::newRow("run over the next tile") << QList<quint64>{2, first, 2, 3, 1, 5, 5, 1, 0};
        QTest::newRow("no size") << QList<quint64>{1, first, 1, 0, 1};
        QTest::newRow("too big") << QList<quint64>{1, first, 1, 1000000, 1};
        QTest::newRow("behind the last one, but there is none") << QList<quint64>{1, first, 1, 5, 0};
        QTest::newRow("outside of the file") << QList<quint64>{1, first, 1, 5, 1000000};
        QTest::newRow("offset that overflows") << QList<quint64>{1, first, 1, 5, UINT64_MAX};
    }
    void refusesDamagedDirectories() {
        QFETCH(QList<quint64>, numbers);
        const Archive archive;
        QByteArray root;
        for (const quint64 number : numbers) VectorMap::addVarint(root, number);
        const QString path = newPath();
        QVERIFY(Archive::writeFile(path, archive.data(archive.compress(root), {}, QByteArray(100, 'x'))));
        QTest::ignoreMessage(QtCriticalMsg, QRegularExpression("Can't open the map.*the directory is damaged"));
        QVERIFY(!MapFixture::open("pmtiles", path));
    }

    /** They could keep the program busy forever */
    void survivesDirectoriesThatReferToThemselves() {
        Archive archive;
        archive.compressed = false;
        const QByteArray tile = VectorMap::layer({fuel({9, 9})});
        /* the first directory refers to itself, the second one is all right */
        const Archive::Entry good{right.number(), 0, tile.size(), 1};
        const QByteArray second = archive.directory({good});
        QByteArray first;
        for (int i = 0; i < 5; i++) first = archive.directory({{left.number(), 0, first.size(), 0}});
        const QByteArray root =
            archive.directory({{left.number(), 0, first.size(), 0}, {right.number(), first.size(), second.size(), 0}});
        const QString path = newPath();
        QVERIFY(Archive::writeFile(path, archive.data(root, first + second, tile)));
        const Map map = MapFixture::open("pmtiles", path);
        ignoreDamage("the directories refer to each other");
        QVERIFY(read(map, MapSelection{CoordRect::at(toMap(left, {9, 9}))}).empty());
        QCOMPARE(read(map).size(), 1u);
    }

    /** What is read as a directory first must not be used as a tile, or the other way round */
    void survivesTilesThatAreDirectories() {
        Archive archive;
        archive.compressed = false;
        const QByteArray tile = VectorMap::layer({fuel({9, 9})}),
                         leaf = archive.directory({{left.number(), 0, tile.size(), 1}});
        /* the section of the tiles begins with the leaf */
        const auto file = [&](qint64 tile_offset, qint64 tile_size) {
            const QByteArray root =
                archive.directory({{left.number(), 0, leaf.size(), 0}, {right.number(), tile_offset, tile_size, 1}});
            QByteArray ret = archive.data(root, leaf, tile);
            const qint64 leaves = qFromLittleEndian<qint64>(ret.constData() + 40);
            qToLittleEndian<qint64>(leaves, ret.data() + 56);
            qToLittleEndian<qint64>(leaf.size() + tile.size(), ret.data() + 64);
            return ret;
        };
        const QString path = newPath();
        QVERIFY(Archive::writeFile(path, file(0, leaf.size())));
        const Map map = MapFixture::open("pmtiles", path);
        QLoggingCategory::setFilterRules("navit.map*=false");
        for (int i = 0; i < 2; i++) {
            for (const TileAddress &address : {left, right})
                read(map, MapSelection{CoordRect::at(toMap(address, {9, 9}))});
        }
        QLoggingCategory::setFilterRules({});
    }

    /** The other features of a damaged tile are still there, and the log isn't filled */
    void leavesOutDamagedFeatures_data() {
        QTest::addColumn<QByteArray>("geometry");
        const auto numbers = [](std::initializer_list<std::uint64_t> values) {
            QByteArray ret;
            for (const std::uint64_t value : values) VectorMap::addVarint(ret, value);
            return ret;
        };
        constexpr std::uint64_t move = 1 << 3 | 1, line = 1 << 3 | 2;
        QTest::newRow("ends too early") << numbers({move, 5, 5, line, 5});
        QTest::newRow("huge number of points") << numbers({move, 5, 5, UINT64_MAX << 3 | 2, 5, 5});
        QTest::newRow("unknown command") << numbers({move, 5, 5, 1 << 3 | 3, 5, 5});
        QTest::newRow("line without a beginning") << numbers({line, 5, 5});
        QTest::newRow("number that isn't a coordinate") << numbers({move, 5, 5, line, UINT64_MAX, 5});
        QTest::newRow("coordinates that overflow") << numbers({move, 0xfffffffe, 5, line, 0xfffffffe, 5});
        QTest::newRow("number without an end") << QByteArray("\x09\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff");
    }
    void leavesOutDamagedFeatures() {
        QFETCH(QByteArray, geometry);
        const auto damaged = [&](Kind kind, const char *type) {
            return Feature{.kind = kind, .attributes = {{"type", type}}, .parts = {}, .encoded = geometry};
        };
        Archive archive;
        for (const TileAddress &tile : {left, right}) {
            archive.tile(tile) = VectorMap::layer(
                {fuel({1, 1}, "first"), damaged(Kind::Lines, "street_1_city"), damaged(Kind::Areas, "poly_wood"),
                 fuel({2, 2}, "last")});
        }
        const Map map = open(archive);
        int messages = 0;
        static int *count;
        count = &messages;
        const QtMessageHandler handler =
            qInstallMessageHandler([](QtMsgType, const QMessageLogContext &, const QString &text) {
                *count += text.contains("a feature has wrong coordinates");
            });
        std::vector<ReadItem> items = read(map);
        FileCache::instance()->setCapacity(0);
        items = read(map);
        qInstallMessageHandler(handler);
        FileCache::instance()->setCapacity(FileCache::default_capacity);
        QCOMPARE(messages, 1);
        QCOMPARE(items.size(), 4u);
        QCOMPARE(items[0].label, "first");
        QCOMPARE(items[3].label, "last");
    }

    /** A layer that ends too early doesn't matter for the other ones */
    void leavesOutDamagedLayers() {
        const QByteArray good = VectorMap::layer({fuel({1, 1})});
        QByteArray damaged, tile;
        VectorMap::addBytes(damaged, 3, "type");
        VectorMap::addVarint(damaged, 4 << 3 | 2);
        VectorMap::addVarint(damaged, 1000);
        VectorMap::addBytes(tile, 3, damaged);
        for (const QByteArray &wrong : {tile, VectorMap::layer({fuel({1, 1})}, 0), VectorMap::layer({}, 100000)}) {
            Archive archive;
            archive.tile(left) = good + wrong + good;
            const Map map = open(archive);
            ignoreDamage("a layer");
            QCOMPARE(read(map).size(), 2u);
        }
    }

    /** They are gone, but not the other tiles */
    void leavesOutTilesWithAWrongChecksum() {
        Archive archive = twoTiles();
        QByteArray data = archive.data();
        data[data.size() - 6] = static_cast<char>(data[data.size() - 6] + 1);
        const QString path = newPath();
        QVERIFY(Archive::writeFile(path, data));
        ignoreDamage("it can't be uncompressed");
        QCOMPARE(read(MapFixture::open("pmtiles", path)).size(), 4u);
    }

    void refusesTilesThatNeedTooMuchMemory_data() {
        QTest::addColumn<QByteArray>("tile");
        constexpr int count = (4 << 20) + 1;
        const auto repeated = [](Kind kind, const char *type) {
            QByteArray geometry;
            VectorMap::addVarint(geometry, count << 3 | 1);
            geometry += QByteArray(2 * count, '\0');
            return VectorMap::layer(
                {{.kind = kind, .attributes = {{"type", type}, {"name", "Fuel"}}, .parts = {}, .encoded = geometry}});
        };
        /* each of them is a new item at the same place */
        QTest::newRow("points") << repeated(Kind::Points, "poi_fuel");
        QTest::newRow("rings") << repeated(Kind::Areas, "poly_wood");
        /* empty values without a feature that uses them */
        QByteArray layer, tile;
        for (int i = 0; i < count; i++) layer.append("\x22\0", 2);
        VectorMap::addBytes(tile, 3, layer);
        QTest::newRow("values") << tile;
        QTest::newRow("content") << QByteArray(33 << 20, '\0');
    }
    void refusesTilesThatNeedTooMuchMemory() {
        QFETCH(QByteArray, tile);
        Archive archive = twoTiles();
        archive.tile(left) = tile;
        const Map map = open(archive);
        ignoreDamage(tile.size() > 32 << 20 ? "it can't be uncompressed" : "it is too big");
        /* only the other tile */
        QCOMPARE(read(map).size(), 2u);
    }

    /** To draw it could take minutes */
    void leavesOutAreasWithTooManyPoints() {
        PointList comb;
        for (int i = 0; i < 40000; i++)
            comb.push_back({i < 20000 ? i / 5 : 7999 - i / 5, (i < 20000 ? 10 : 3000) + i % 2});
        const Map map = openTile({fuel({1, 1}), {Kind::Areas, {{"type", "poly_wood"}}, {comb}}, fuel({2, 2})});
        ignoreDamage("an area has too many points");
        QCOMPARE(read(map).size(), 2u);
    }

    /** Looking for the part of the area that each of them is in could take minutes */
    void leavesOutAreasWithTooManyHoles() {
        PointList comb;
        for (int i = 0; i < 1500; i++) {
            for (const Point2i &p : {Point2i{-10, i}, {2000, i + 2000}, {-10, i + 1}}) comb.push_back(p);
        }
        Feature feature{Kind::Areas, {{"type", "poly_wood"}}, {comb}};
        const auto size = [](const PointList &ring) {
            double ret = 0;
            for (std::size_t i = 0; i < ring.size(); i++) {
                const Point2i a = ring[i], b = ring[(i + 1) % ring.size()];
                ret += double(a.x) * b.y - double(b.x) * a.y;
            }
            return ret;
        };
        PointList hole{{100, 1600}, {110, 1600}, {100, 1610}};
        if ((size(hole) > 0) == (size(comb) > 0)) std::ranges::reverse(hole);
        feature.parts.insert(feature.parts.end(), 9000, hole);
        const Map map = openTile({fuel({1, 1}), feature, fuel({2, 2})});
        ignoreDamage("an area has too many holes");
        QCOMPARE(read(map).size(), 2u);
    }

    /** A few hundred bytes are enough to say that the same tile is everywhere */
    void readsOnlyAsMuchAsCanBeSeen_data() {
        QTest::addColumn<int>("features");
        QTest::newRow("small tiles") << 1;
        QTest::newRow("full tiles") << 2000;
    }
    void readsOnlyAsMuchAsCanBeSeen() {
        QFETCH(int, features);
        const Archive archive;
        const QByteArray content = archive.compress(VectorMap::layer(std::vector<Feature>(features, fuel({9, 9}))));
        const QByteArray root = archive.directory({{TileAddress::firstNumber(14), 0, content.size(), 1 << 2 * 14}});
        const QString path = newPath();
        const QByteArray data = archive.data(root, {}, content);
        QCOMPARE_LT(data.size(), 20000);
        QVERIFY(Archive::writeFile(path, data));
        const Map map = MapFixture::open("pmtiles", path);
        QVERIFY(map);
        /* near enough */
        const Point2i place = toMap(left, {9, 9});
        QCOMPARE(read(map, MapSelection{.area = CoordRect::at(place), .order = 14}).size(), std::size_t(features));

        ignoreDamage("an area has too many tiles");
        const std::unique_ptr<ItemReader> reader =
            map.driver().read(MapSelection{.area = {-20000000, -20000000, 20000000, 20000000}, .order = 0});
        int items = 0;
        QElapsedTimer time;
        time.start();
        for (ItemReader::Step step; (step = reader->next()) != ItemReader::Step::End;)
            items += step == ItemReader::Step::Item;
        QVERIFY(reader->next() == ItemReader::Step::End);
        qInfo("%d items in %lld ms", items, time.elapsed());
        QCOMPARE_GT(items, 1000);
        QCOMPARE_LT(items, 1000000);
    }

    /** Whatever is in the file, it is read to its end without a crash */
    void survivesDamage() {
        QLoggingCategory::setFilterRules("navit.map*=false");
        const int seconds = qEnvironmentVariableIntValue("NAVIT_TEST_FUZZ_SECONDS");
        QRandomGenerator random(static_cast<quint32>(qEnvironmentVariableIntValue("NAVIT_TEST_FUZZ_SEED") + 1));
        const auto damage = [&](QByteArray data) {
            for (int i = random.bounded(1, 4); i && !data.isEmpty(); i--) {
                const int place = random.bounded(static_cast<int>(data.size()));
                switch (random.bounded(8)) {
                    case 0: /* a longer number */
                        data[place] = static_cast<char>(data[place] | 0x80);
                        break;
                    case 1:
                        data[place] = static_cast<char>(0xff);
                        break;
                    case 2:
                        data.remove(place, random.bounded(1, 9));
                        break;
                    case 3:
                        data.insert(place, data.mid(random.bounded(static_cast<int>(data.size())), 8));
                        break;
                    default:
                        data[place] = static_cast<char>(random.bounded(256));
                }
            }
            if (!random.bounded(10)) data.truncate(random.bounded(static_cast<int>(data.size()) + 1));
            return data;
        };

        /* the file: the header, the directories and the tiles, also without the checksums of the compression */
        Archive plain = twoTiles();
        plain.leaf_size = 1;
        plain.compressed = false;
        Archive compressed = plain;
        compressed.compressed = true;
        const QByteArray files[] = {plain.data(), compressed.data()};
        const auto check_file = [&](const QByteArray &data) {
            const QString path = newPath();
            if (!Archive::writeFile(path, data)) qFatal("The file can't be written");
            {
                const Map map = MapFixture::open("pmtiles", path);
                if (map) {
                    read(map, MapSelection{CoordRect::at(toMap(left, {4090, 3000})), 14});
                    /* a few numbers are enough to say that there are millions of the same tile */
                    int items = 0;
                    MapCursor cursor({map}, {.area = CoordRect{-1000000, 0, 1000000, 9000000}, .order = 14});
                    for (int i = 0; i < 1000 && cursor.step() != MapCursor::Step::End; i++) items++;
                }
            }
            QFile::remove(path);
        };
        for (qsizetype size = 0; size < files[0].size(); size += 7) check_file(files[0].first(size));

        /* the tiles, without files because that is faster */
        std::vector<QByteArray> tiles;
        for (const auto &[number, tile] : plain.tiles) tiles.push_back(tile);
        addRealTiles(tiles, random);
        const auto check_tile = [](const QByteArray &data) {
            const char *problem = nullptr;
            const CachedFile::Made made = VectorTile::decode(
                {reinterpret_cast<const unsigned char *>(data.data()), std::size_t(data.size())}, problem);
            const VectorTile tile(made.bytes.get());
            for (std::size_t i = 0; i < tile.size(); i++) {
                const VectorTile::Item &item = tile.item(i);
                const int margin = std::max(item.extent / 512, 1);
                if (!tile.parts(i)) return false;
                for (std::size_t j = 0; j < tile.parts(i); j++) {
                    if (tile.part(i, j).empty()) return false;
                    for (const VectorTile::Point p : tile.part(i, j)) {
                        if (std::min(p.x, p.y) < -margin || std::max(p.x, p.y) > item.extent + margin) return false;
                    }
                }
                for (const VectorTile::Property &property : tile.properties(i)) {
                    if (property.isText()) tile.text(property);
                }
            }
            return true;
        };

        QElapsedTimer time;
        time.start();
        int count = 0, file_count = 0;
        for (; count < 5000 || time.elapsed() < seconds * 1000; count++) {
            if (count % 25 == 0) check_file(damage(files[file_count++ % 2]));
            const QByteArray tile = damage(tiles[random.bounded(static_cast<int>(tiles.size()))]);
            if (check_tile(tile)) continue;
            Archive::writeFile("damaged_tile.mvt", tile);
            QFAIL("The result is wrong, the tile is in damaged_tile.mvt");
        }
        qInfo("%d damaged files and %d tiles", file_count, count);
        QLoggingCategory::setFilterRules({});
    }

    /** They need the same tiles at the same time, and the cache is too small for them */
    void severalThreadsCanRead() {
        Archive archive = twoTiles();
        for (std::uint32_t x = 8200; x < 8240; x++) archive.tile({14, x, 5400}) = VectorMap::layer({fuel({9, 9})});
        archive.leaf_size = 3;
        const Map map = open(archive);
        const std::vector<ReadItem> expected = read(map);
        QCOMPARE(expected.size(), 46u);
        std::atomic<int> wrong = 0;
        for (const std::size_t capacity : {FileCache::default_capacity, std::size_t(2000)}) {
            FileCache::instance()->setCapacity(capacity);
            std::vector<std::thread> threads;
            for (int i = 0; i < 8; i++) {
                threads.emplace_back([&] {
                    for (int j = 0; j < 100; j++) wrong += read(map) != expected;
                });
            }
            for (std::thread &thread : threads) thread.join();
        }
        FileCache::instance()->setCapacity(FileCache::default_capacity);
        QCOMPARE(wrong.load(), 0);
    }

   private:
    /** Tiles of NAVIT_TEST_FUZZ_MAP. This reads it on its own, a simple way that needs a good map. */
    static void addRealTiles(std::vector<QByteArray> &tiles, QRandomGenerator &random) {
        QFile file(qEnvironmentVariable("NAVIT_TEST_FUZZ_MAP"));
        if (file.fileName().isEmpty()) return;
        QVERIFY2(file.open(QFile::ReadOnly), qPrintable(file.errorString()));
        const QByteArray header = file.read(127);
        const auto offset = qFromLittleEndian<qint64>(header.constData() + 56),
                   size = qFromLittleEndian<qint64>(header.constData() + 64);
        /* the tiles are streams of gzip, look for them */
        while (tiles.size() < 200) {
            QVERIFY(file.seek(offset + static_cast<qint64>(random.generateDouble() * (size - 300000))));
            QByteArray data = file.read(300000);
            const qsizetype begin = data.indexOf(QByteArray("\x1f\x8b\x08\x00", 4));
            if (begin < 0) continue;
            const QByteArray tile = VectorMap::gunzip(data.sliced(begin));
            if (!tile.isEmpty()) tiles.push_back(tile);
        }
    }
};

QTEST_GUILESS_MAIN(TestPmtiles)
#include "testPmtiles.moc"
