#include <QLoggingCategory>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <set>
#include <thread>

#include "config_loader.h"
#include "core/map_set.h"
#include "core/router.h"
#include "core/street_flags.h"
#include "core/vehicle_profile.h"
#include "map_fixture.h"
#include "vector_map.h"

using VectorMap::Archive;
using VectorMap::Feature;
using VectorMap::Kind;

/** The tile with a coordinate of the map */
static TileAddress tileAt(Point2i p, int zoom) {
    const double world = 2 * M_PI * earth_radius, unit = world / std::ldexp(1, zoom);
    return {
        zoom, static_cast<std::uint32_t>((p.x + world / 2) / unit),
        static_cast<std::uint32_t>((world / 2 - p.y) / unit)};
}

/** The coordinate of the map for a place in the units of a tile */
static Point2i toMap(const TileAddress &tile, Point2i p) {
    const double world = 2 * M_PI * earth_radius, unit = world / std::ldexp(4096, tile.zoom);
    return {
        static_cast<int>(std::lround((tile.x * 4096. + p.x) * unit - world / 2)),
        static_cast<int>(std::lround(world / 2 - (tile.y * 4096. + p.y) * unit))};
}

struct ReadItem {
    ItemRef ref;
    PointList coords;
    QString label;
    std::optional<int> flags, height;
    std::size_t holes = 0;
    std::optional<std::vector<PointList>> border;

    bool operator==(const ReadItem &) const = default;
};

static std::vector<ReadItem> read(const Map &map, const MapQuery &query = {}) {
    std::vector<ReadItem> ret;
    MapCursor cursor({map}, query);
    while (MapItem *item = cursor.next()) {
        const std::span<const Point2i> coords = item->coords();
        ret.push_back(
            {.ref = item->ref(),
             .coords = {coords.begin(), coords.end()},
             .label = item->text(attr_label),
             .flags = item->number(attr_flags),
             .height = item->number(attr_height),
             .holes = item->holes().size(),
             .border = item->cutBorder()});
    }
    return ret;
}

class TestPmtiles : public QObject {
    Q_OBJECT

    static constexpr TileAddress left{.zoom = 14, .x = 8100, .y = 5400}, right{.zoom = 14, .x = 8101, .y = 5400};
    QTemporaryDir m_dir;

    QString path(const char *name) const { return m_dir.filePath(name); }
    Map open(const Archive &archive, const char *name = "map.pmtiles") const {
        return archive.write(path(name)) ? MapFixture::open("pmtiles", path(name)) : Map();
    }

    /** Two tiles with an overlap of 20 units */
    static Archive twoTiles() {
        Archive ret;
        ret.tile(left) = VectorMap::layer({
            {Kind::Lines,
             {{"type", "street_1_city"}, {"name", "High Street"}, {"ref", "A1"}, {"oneway", 1.}},
             {{{3000, 1000}, {4116, 1000}}}},
            {Kind::Areas, {{"type", "poly_wood"}}, {{{4000, 2000}, {4116, 2000}, {4116, 2500}, {4000, 2500}}}},
            {Kind::Points, {{"type", "poi_fuel"}, {"name", "Fuel"}}, {{{4090, 3000}}}},
            {Kind::Points, {{"type", "house_number"}, {"housenumber", "12a"}, {"street", "High Street"}}, {{{5, 5}}}},
        });
        ret.tile(right) = VectorMap::layer({
            {Kind::Lines, {{"type", "street_1_city"}, {"name", "High Street"}}, {{{-20, 1000}, {500, 1500}}}},
            {Kind::Areas, {{"type", "poly_wood"}}, {{{-20, 2000}, {300, 2000}, {300, 2500}, {-20, 2500}}}},
            {Kind::Points, {{"type", "poi_fuel"}, {"name", "Fuel"}}, {{{-6, 3000}}}},
        });
        return ret;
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
        Archive archive;
        archive.tile(left) = VectorMap::layer({
            {Kind::Lines, {{"type", "street_1_city"}, {"ref", "B7"}, {"tunnel", true}}, {{{0, 0}, {10, 20}, {30, 5}}}},
            {Kind::Areas,
             {{"type", "poly_building"}, {"height", 12.4}, {"levels", std::int64_t(2)}},
             {{{100, 100}, {200, 100}, {200, 200}, {100, 200}},
              {{120, 120}, {120, 140}, {140, 140}, {140, 120}},
              {{300, 300}, {310, 300}, {310, 310}}}},
            {Kind::Areas, {{"type", "poly_building"}, {"levels", 4.}}, {{{400, 400}, {410, 400}, {410, 410}}}},
            {Kind::Points, {{"type", "town_label_2e4"}, {"name", "Tref\xc3\xaf"}}, {{{50, 60}, {70, 80}}}},
            /* not for this version of Navit */
            {Kind::Points, {{"type", "unknown_type"}, {"name", "X"}}, {{{50, 60}}}},
            {Kind::Points, {{"name", "without a type"}}, {{{50, 60}}}},
            {Kind::Points, {{"type", "street_1_city"}}, {{{50, 60}}}},
            /* the center of an area that is much larger than the tile */
            {Kind::Points, {{"type", "town_label_2e4"}}, {{{-300000, 90000}}}},
        });
        const std::vector<ReadItem> items = read(open(archive));
        QCOMPARE(items.size(), 6u);

        QVERIFY(items[0].ref.type == type_street_1_city);
        QVERIFY(items[0].coords == PointList({toMap(left, {0, 0}), toMap(left, {10, 20}), toMap(left, {30, 5})}));
        QCOMPARE(items[0].label, "B7");
        QCOMPARE(items[0].flags, *ItemType(type_street_1_city).defaultFlags() | AF_UNDERGROUND);
        QVERIFY(!items[0].border);

        /* a feature with two buildings, the first one has a courtyard */
        QCOMPARE(items[1].coords.size(), 5u);
        QVERIFY(items[1].coords.front() == items[1].coords.back());
        QCOMPARE(items[1].holes, 1u);
        QCOMPARE(items[1].height, 12);
        QVERIFY(!items[1].border);
        QCOMPARE(items[2].coords.size(), 4u);
        QCOMPARE(items[2].holes, 0u);
        QCOMPARE(items[2].height, 12);
        QCOMPARE(items[3].height, 12);

        QCOMPARE(items[4].label, QString::fromUtf8("Tref\xc3\xaf"));
        QVERIFY(items[5].coords == PointList({toMap(left, {70, 80})}));
    }

    /** Tilemaker turns the areas around when it simplifies them */
    void readsAreasInBothDirections() {
        std::vector<PointList> rings{
            {{100, 100}, {200, 100}, {200, 200}, {100, 200}},
            {{120, 120}, {120, 140}, {140, 140}, {140, 120}},
            {{300, 300}, {310, 300}, {310, 310}}};
        for (int i = 0; i < 2; i++) {
            Archive archive;
            archive.tile(left) = VectorMap::layer({{Kind::Areas, {{"type", "poly_wood"}}, rings}});
            const std::vector<ReadItem> items = read(open(archive));
            QCOMPARE(items.size(), 2u);
            QCOMPARE(items[0].holes, 1u);
            QCOMPARE(items[1].holes, 0u);
            for (auto &ring : rings) std::ranges::reverse(ring);
        }
    }

    void continuesInTheNextTile() {
        const std::vector<ReadItem> items = read(open(twoTiles()));
        const auto find = [&](enum item_type type) {
            std::vector<ReadItem> ret;
            std::ranges::copy_if(
                items, std::back_inserter(ret), [type](const ReadItem &item) { return item.ref.type == type; });
            return ret;
        };
        /* the overlap has it twice */
        QCOMPARE(find(type_poi_fuel).size(), 1u);
        QCOMPARE(find(type_house_number).size(), 1u);
        QCOMPARE(find(type_house_number)[0].label, "12a");

        std::vector<ReadItem> streets = find(type_street_1_city);
        QCOMPARE(streets.size(), 2u);
        QCOMPARE(streets[0].flags.value_or(0) & AF_ONEWAY, AF_ONEWAY);
        QVERIFY(streets[0].coords.back().x == streets[1].coords.front().x);
        QVERIFY(std::abs(streets[0].coords.back().y - streets[1].coords.front().y) <= 12);
        QVERIFY(streets[0].coords.back() == toMap(left, {4096, 1000}));

        /* the parts touch each other, without a line where they were cut */
        const std::vector<ReadItem> woods = find(type_poly_wood);
        QCOMPARE(woods.size(), 2u);
        for (const ReadItem &wood : woods) {
            QCOMPARE(wood.coords.size(), 5u);
            const bool is_left = &wood == &woods[0];
            for (const Point2i &p : wood.coords)
                QVERIFY(is_left ? p.x <= toMap(right, {0, 0}).x : p.x >= toMap(right, {0, 0}).x);
            QVERIFY(wood.border);
            for (const PointList &line : *wood.border) {
                for (std::size_t i = 1; i < line.size(); i++) {
                    const int border = toMap(right, {0, 0}).x;
                    QVERIFY(line[i - 1].x != border || line[i].x != border);
                }
            }
        }
        QVERIFY(
            woods[0].border ==
            std::vector<PointList>(
                {{toMap(left, {4000, 2000}), toMap(left, {4096, 2000})},
                 {toMap(left, {4096, 2500}), toMap(left, {4000, 2500}), toMap(left, {4000, 2000})}}));
    }

    void readsTheZoomForTheOrder() {
        Archive archive;
        archive.min_zoom = 5;
        for (const int zoom : {5, 6, 9, 12, 14}) {
            const std::uint32_t shift = 14 - zoom;
            archive.tile({zoom, left.x >> shift, left.y >> shift}) = VectorMap::layer(
                {{Kind::Points, {{"type", "poi_fuel"}, {"name", qPrintable(QString::number(zoom))}}, {{{10, 10}}}}});
        }
        const Map map = open(archive);
        for (const auto &[order, zoom] : {std::pair(0, 5), {5, 5}, {7, 9}, {9, 9}, {10, 12}, {14, 14}, {18, 14}}) {
            const std::vector<ReadItem> items =
                read(map, {.area = CoordRect{-20000000, -20000000, 20000000, 20000000}, .order = order});
            QCOMPARE(items.size(), 1u);
            QCOMPARE(items[0].label, QString::number(zoom));
        }
    }

    void readsOnlyTheArea() {
        const Map map = open(twoTiles());
        const Point2i fuel = toMap(left, {4090, 3000});
        const std::vector<ReadItem> items = read(map, {.area = CoordRect{fuel.x, fuel.y, fuel.x, fuel.y}, .order = 18});
        QCOMPARE(items.size(), 1u);
        QCOMPARE(items[0].label, "Fuel");
        QVERIFY(read(map, {.area = CoordRect{0, 0, 100, 100}, .order = 18}).empty());
        QVERIFY(read(map, {.area = CoordRect{}, .order = 18}).empty());
        /* as far away as possible */
        const int max = std::numeric_limits<int>::max(), min = std::numeric_limits<int>::min();
        QCOMPARE(read(map, {.area = CoordRect{min, min, max, max}, .order = 18}).size(), read(map).size());
    }

    void readsLayersWithDifferentUnits() {
        Archive archive;
        archive.tile(left) = VectorMap::layer({{Kind::Points, {{"type", "poi_fuel"}}, {{{400, 400}}}}}) +
                             VectorMap::layer({{Kind::Points, {{"type", "poi_bank"}}, {{{400, 400}}}}}, 512);
        const Map map = open(archive);
        for (const auto &[type, p] : {std::pair(type_poi_fuel, Point2i{400, 400}), {type_poi_bank, {3200, 3200}}}) {
            const std::vector<ReadItem> items = read(map, {.area = CoordRect::at(toMap(left, p))});
            QCOMPARE(items.size(), 1u);
            QVERIFY(items[0].ref.type == type);
            QVERIFY(items[0].coords == PointList{toMap(left, p)});
        }
    }

    /** A big area is read in the order of the file, without going through all tiles of the map */
    void readsABigArea() {
        Archive archive;
        for (std::uint32_t x = 8000; x < 8100; x++) {
            for (std::uint32_t y = 5000; y < 5100; y++)
                archive.tile({14, x, y}) = VectorMap::layer({{Kind::Points, {{"type", "poi_fuel"}}, {{{9, 9}}}}});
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

    /** They would only be in the way of a map that has the data */
    void isNotUsedForRoutes() {
        const auto point = [](double lat, double lng) { return *from_geo(projection_mg, {lat, lng}); };
        const Point2i from = point(48.0970, 11.4993), to = point(48.1030, 11.5031);
        const TileAddress tile = tileAt(from, 14);
        /* a street that is next to the position, but not connected with anything */
        const Point2i corner = toMap(tile, {0, 0});
        const double unit = toMap(tile, {4096, 0}).x - corner.x;
        const int x = std::lround((from.x - corner.x) * 4096 / unit),
                  y = std::lround((corner.y - from.y) * 4096 / unit);
        Archive archive;
        archive.tile(tile) = VectorMap::layer({{Kind::Lines, {{"type", "street_1_city"}}, {{{x - 5, y}, {x + 5, y}}}}});
        const Map tiles = open(archive);
        QCOMPARE(read(tiles, {.area = CoordRect::at(from)}).size(), 1u);
        const MapSet maps({MapFixture::open("binfile", "search_test.bin"), tiles});
        QCOMPARE(maps.maps().size(), 2u);
        QCOMPARE(maps.maps(MapUse::Route).size(), 1u);
        QCOMPARE(maps.maps(MapUse::Search).size(), 1u);
        Map(tiles).setActive(true, MapUse::Route);
        QCOMPARE(maps.maps(MapUse::Route).size(), 1u);

        NavitVehicleProfilesConfig config;
        QString error;
        QVERIFY2(
            ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config, &error),
            qPrintable(error));
        const std::vector<VehicleProfile> profiles = VehicleProfile::fromConfig(config);
        const auto car = std::ranges::find(profiles, "car", &VehicleProfile::name);
        QVERIFY(car != profiles.end());

        Router router;
        router.setMapSet(maps);
        router.setProfile(&*car);
        router.setPosition(from, projection_mg);
        router.setDestination({to, projection_mg, "End"});
        router.waitForIdle();
        QTRY_VERIFY(!router.isRunning() && router.result()->status == RouteStatus::Done);
    }

    void findsItemsAgain() {
        const Map map = open(twoTiles());
        const std::vector<ReadItem> items = read(map);
        QVERIFY(items.size() > 5);
        const std::unique_ptr<ItemReader> reader = map.driver().read(std::nullopt);
        for (const ReadItem &item : items) {
            SingleItem single(item.ref);
            QVERIFY(single);
            QCOMPARE(single->text(attr_label), item.label);
            QVERIFY(std::ranges::equal(single->coords(), item.coords));
            QVERIFY(reader->find({item.ref.id_hi, item.ref.id_lo}));
            QVERIFY(reader->item() == item.ref);
        }
        const int tile = items.front().ref.id_hi;
        for (const ItemId id : {ItemId{tile, 1000}, {tile, -1}, {-1, 0}, {3, 0}, {std::numeric_limits<int>::max(), 0}})
            QVERIFY(!reader->find(id));
        /* the same map that is opened again has the same ids */
        const std::vector<ReadItem> again = read(MapFixture::open("pmtiles", path("map.pmtiles")));
        QCOMPARE(again.size(), items.size());
        for (std::size_t i = 0; i < items.size(); i++) {
            QCOMPARE(again[i].ref.id_hi, items[i].ref.id_hi);
            QCOMPARE(again[i].ref.id_lo, items[i].ref.id_lo);
        }
    }

    void readsDirectoriesOfDirectories() {
        Archive archive;
        archive.leaf_size = 7;
        for (std::uint32_t i = 0; i < 100; i++) {
            const std::string name = std::to_string(i);
            archive.tile({14, 8000 + 3 * i, 5000 + i % 13}) =
                VectorMap::layer({{Kind::Points, {{"type", "poi_fuel"}, {"name", name.c_str()}}, {{{7, 7}}}}});
        }
        const Map map = open(archive);
        for (std::uint32_t i = 0; i < 100; i++) {
            const Point2i p = toMap({14, 8000 + 3 * i, 5000 + i % 13}, {7, 7});
            const std::vector<ReadItem> items = read(map, {.area = CoordRect::at(p)});
            QCOMPARE(items.size(), 1u);
            QCOMPARE(items[0].label, QString::number(i));
            QVERIFY(read(map, {.area = CoordRect::at(toMap({14, 8001 + 3 * i, 5000 + i % 13}, {7, 7}))}).empty());
        }
    }

    void refusesOtherFiles_data() {
        QTest::addColumn<int>("offset");
        QTest::addColumn<int>("value");
        QTest::newRow("no archive") << 0 << int('X');
        QTest::newRow("other version") << 7 << 4;
        QTest::newRow("directories outside of the file") << 14 << 1;
        QTest::newRow("no directory") << 16 << 0;
        QTest::newRow("tiles outside of the file") << 69 << 1;
        QTest::newRow("unknown compression") << 98 << 4;
        QTest::newRow("pictures") << 99 << 2;
        QTest::newRow("minimum above maximum") << 100 << 15;
        QTest::newRow("too much zoom") << 101 << 16;
        QTest::newRow("wrong borders") << 105 << 0x7f;
    }
    void refusesOtherFiles() {
        QFETCH(int, offset);
        QFETCH(int, value);
        QByteArray data = twoTiles().data();
        data[offset] = static_cast<char>(value);
        QVERIFY(Archive::writeFile(path("other.pmtiles"), data));
        QTest::ignoreMessage(QtCriticalMsg, QRegularExpression("Can't open the map"));
        QVERIFY(!MapFixture::open("pmtiles", path("other.pmtiles")));
    }

    void refusesTilesThatNeedTooMuchMemory_data() {
        QTest::addColumn<QByteArray>("tile");
        constexpr int count = 4 << 20;
        /* each of them is a new item at the same place */
        QByteArray points;
        VectorMap::addVarint(points, count << 3 | 1);
        points += QByteArray(2 * count, '\0');
        QTest::newRow("points") << VectorMap::layer(
            {{.kind = Kind::Points,
              .attributes = {{"type", "poi_fuel"}, {"name", "Fuel"}},
              .parts = {},
              .encoded = points}});
        /* empty values without a feature that uses them */
        QByteArray layer, tile;
        for (int i = 0; i < count; i++) layer.append("\x22\0", 2);
        VectorMap::addBytes(tile, 3, layer);
        QTest::newRow("values") << tile;
    }
    void refusesTilesThatNeedTooMuchMemory() {
        QFETCH(QByteArray, tile);
        Archive archive = twoTiles();
        archive.tile(left) = tile;
        const Map map = open(archive, qPrintable(QString("%1.pmtiles").arg(QTest::currentDataTag())));
        QTest::ignoreMessage(QtCriticalMsg, QRegularExpression("is damaged, some parts are missing.*it is too big"));
        /* only the other tile */
        QCOMPARE(read(map).size(), 2u);
    }

    /** Whatever is in the file, it is read to its end without a crash */
    void survivesDamage() {
        QLoggingCategory::setFilterRules("navit.map*=false");
        Archive archive = twoTiles();
        archive.leaf_size = 1;
        const QByteArray good = archive.data();
        const auto check = [&](const QByteArray &data, int number) {
            /* the cache of the files knows them by name, size and time */
            const QString name = path(qPrintable(QString("damaged%1.pmtiles").arg(number)));
            if (!Archive::writeFile(name, data)) return false;
            {
                const Map map = MapFixture::open("pmtiles", name);
                if (map) read(map, {.area = CoordRect::at(toMap(left, {4090, 3000})), .order = 14});
                if (map && data[100] == 14) read(map, {.area = CoordRect{-1000000, 0, 1000000, 9000000}, .order = 14});
            }
            QFile::remove(name);
            return true;
        };
        int number = 0;
        for (qsizetype size = 0; size < good.size(); size += 7) QVERIFY(check(good.first(size), number++));
        QRandomGenerator random(1);
        for (int i = 0; i < 400; i++) {
            QByteArray data = good;
            for (int j = random.bounded(1, 4); j; j--)
                data[random.bounded(static_cast<int>(data.size()))] = static_cast<char>(random.bounded(256));
            QVERIFY(check(data, number++));
        }
        /* damage that is behind the compression */
        const QByteArray tile = archive.tiles.begin()->second;
        for (int i = 0; i < 1500; i++) {
            QByteArray data = tile;
            for (int j = random.bounded(1, 4); j; j--)
                data[random.bounded(static_cast<int>(data.size()))] = static_cast<char>(random.bounded(256));
            if (i % 5 == 0) data.truncate(random.bounded(static_cast<int>(data.size())));
            archive.tiles.begin()->second = data;
            QVERIFY(check(archive.data(), number++));
        }
        QLoggingCategory::setFilterRules({});
    }

    /** A thread for each corner, they need the same tiles at the same time */
    void severalThreadsCanRead() {
        const Map map = open(twoTiles(), "threads.pmtiles");
        const std::vector<ReadItem> expected = read(MapFixture::open("pmtiles", path("threads.pmtiles")));
        std::atomic<int> wrong = 0;
        {
            std::vector<std::jthread> threads;
            for (int i = 0; i < 8; i++) {
                threads.emplace_back([&] {
                    for (int j = 0; j < 200; j++) {
                        const std::vector<ReadItem> items = read(map);
                        if (items.size() != expected.size() || items.back().coords != expected.back().coords) wrong++;
                    }
                });
            }
        }
        QCOMPARE(wrong.load(), 0);
    }
};

QTEST_GUILESS_MAIN(TestPmtiles)
#include "testPmtiles.moc"
