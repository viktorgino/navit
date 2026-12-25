#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_set>
#include <vector>

#include "core/map_set.h"
#include "core/plugin_registry.h"
#include "map_fixture.h"
#include "package_folder.h"
#include "vector_map.h"

/**
 * What ItemReader promises, the same tests for all drivers
 *
 * The textfile, the vector tiles and the package have the same items, the binfile has the ones of search_test.osm. The
 * streets in the data for routes are the ones of town.osm.
 */
class TestMapDrivers : public QObject {
    Q_OBJECT

    using Step = ItemReader::Step;

    /** Everything that can be read of an item */
    struct Content {
        ItemRef ref;
        PointList coords;
        std::vector<std::pair<int, std::string>> attributes;
        std::string label;

        bool operator==(const Content &) const = default;

        static Content read(ItemReader &reader) {
            Content ret{.ref = reader.item()};
            const std::span<const Point2i> coords = reader.coords();
            ret.coords.assign(coords.begin(), coords.end());
            Attribute attribute;
            for (std::size_t position = 0; reader.attribute(attr_any, position, attribute);)
                ret.attributes.emplace_back(attribute.type, text(attribute));
            for (const enum attr_type type : {attr_label, attr_street_name}) {
                std::size_t position = 0;
                if (ret.label.empty() && reader.attribute(type, position, attribute)) ret.label = attribute.text();
            }
            return ret;
        }
        static std::string text(const Attribute &attribute) {
            if (const std::optional<int> number = attribute.number()) return std::to_string(*number);
            std::string ret(attribute.text());
            if (const auto *line = std::get_if<std::span<const Point2i>>(&attribute.value)) {
                for (const Point2i &p : *line) ret += std::to_string(p.x) + ' ' + std::to_string(p.y) + ' ';
            }
            return ret;
        }
        CoordRect bounds() const {
            if (coords.empty()) return {}; /* the information about a map has no place */
            CoordRect ret = CoordRect::at(coords.front());
            for (const Point2i &p : coords) ret.extend(p);
            return ret;
        }
    };

    static std::vector<Content> readAll(const Map &map, const std::optional<MapSelection> &selection = std::nullopt) {
        std::vector<Content> ret;
        const std::unique_ptr<ItemReader> reader = map.driver().read(selection);
        for (Step step; (step = reader->next()) != Step::End;) {
            if (step == Step::Item) ret.push_back(Content::read(*reader));
        }
        return ret;
    }

    QTemporaryDir m_dir;
    std::vector<std::pair<const char *, QString>> m_maps; /**< Type and path */

    static constexpr TileAddress first_tile{14, 8710, 5670};

    /** Items in 3 x 3 tiles, as a text and as tiles */
    void makeMaps() {
        QByteArray points, lines;
        VectorMap::Archive archive;
        const auto coordinate = [](const TileAddress &tile, Point2i p) {
            const Point2i c = VectorMap::toMap(tile, p);
            const auto number = [](int value) {
                return (value < 0 ? "-0x" : "0x") + QByteArray::number(std::abs(value), 16);
            };
            return number(c.x) + ' ' + number(c.y) + '\n';
        };
        for (std::uint32_t i = 0; i < 9; i++) {
            const TileAddress tile{14, first_tile.x + i % 3, first_tile.y + i / 3};
            const std::string name = "Street " + std::to_string(i);
            const PointList line{{100, 100}, {2000, 300}, {4000, 200}},
                area{{500, 1000}, {900, 1000}, {900, 1500}, {500, 1500}};
            const Point2i fuel{3000, 3000};
            archive.tile(tile) = VectorMap::layer({
                {VectorMap::Kind::Lines, {{"type", "street_1_city"}, {"name", name.c_str()}, {"ref", "A1"}}, {line}},
                {VectorMap::Kind::Areas, {{"type", "poly_wood"}}, {area}},
                {VectorMap::Kind::Points, {{"type", "poi_fuel"}, {"name", "Fuel"}}, {{fuel}}},
            });
            lines += "type=street_1_city label=\"" + name + "\" street_name_systematic=A1\n";
            for (const Point2i &p : line) lines += coordinate(tile, p);
            lines += "type=poly_wood\n";
            for (const Point2i &p : area) lines += coordinate(tile, p);
            lines += coordinate(tile, area[0]);
            points += coordinate(tile, fuel).trimmed() + " type=poi_fuel label=Fuel\n";
        }
        QVERIFY(VectorMap::Archive::writeFile(m_dir.filePath("map.txt"), points + lines));
        QVERIFY(archive.write(m_dir.filePath("map.pmtiles")));
        PackageFolder package;
        package.archive = archive;
        package.describeFiles();
        QVERIFY(package.write(m_dir.filePath("package")));
        m_maps = {
            {"binfile", NAVIT_TEST_DATA_DIR "/search_test.bin"},
            {"textfile", m_dir.filePath("map.txt")},
            {"pmtiles", m_dir.filePath("map.pmtiles")},
            {"package", m_dir.filePath("package")}};
        /* only if Navit is built with Valhalla */
        if (!PluginRegistry::instance().add("routing_valhalla")) return;
        PackageFolder town;
        town.routing = PackageFolder::dataOf("town.tar");
        town.describeFiles();
        QVERIFY(town.write(m_dir.filePath("town")));
        m_maps.emplace_back("streets of a package", m_dir.filePath("town"));
    }

    void addMaps() const {
        QTest::addColumn<QByteArray>("type");
        QTest::addColumn<QString>("path");
        for (const auto &[type, path] : m_maps) QTest::newRow(type) << QByteArray(type) << path;
    }
    static Map openMap() {
        QFETCH(QByteArray, type);
        QFETCH(QString, path);
        return type.startsWith("streets") ? MapFixture::open("package", path).forUse(MapUse::Streets)
                                          : MapFixture::open(type, path);
    }

   private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid() && MapFixture::init());
        makeMaps();
    }

    void readsTheSameEachTime_data() { addMaps(); }
    void readsTheSameEachTime() {
        const Map map = openMap();
        QVERIFY(map);
        const std::vector<Content> items = readAll(map);
        QCOMPARE_GE(items.size(), 27u);
        std::unordered_set<ItemRef, ItemRefHash> refs;
        for (const Content &item : items) {
            QVERIFY(item.ref.map == map.id());
            refs.insert(item.ref);
        }
        QCOMPARE(refs.size(), items.size());
        QVERIFY(readAll(map) == items);

        /* the same map that is opened again has the same ids, but is another one */
        const Map again = openMap();
        std::vector<Content> other = readAll(again);
        for (Content &item : other) {
            QVERIFY(item.ref.map == again.id() && item.ref.map != map.id());
            item.ref.map = map.id();
        }
        QVERIFY(other == items);
    }

    /** Vector tiles aren't a different map, their coordinates are only rounded */
    void hasTheItemsOfTheTextfile() {
        const auto sorted = [this](int i) {
            std::vector<Content> ret = readAll(MapFixture::open(m_maps[i].first, m_maps[i].second));
            std::ranges::sort(ret, {}, [](const Content &item) {
                return std::tuple(item.ref.type.name(), item.label, item.coords[0].x, item.coords[0].y);
            });
            return ret;
        };
        const std::vector<Content> text = sorted(1), tiles = sorted(2);
        QCOMPARE(text.size(), tiles.size());
        for (std::size_t i = 0; i < text.size(); i++) {
            QVERIFY(text[i].ref.type == tiles[i].ref.type);
            QCOMPARE(text[i].label, tiles[i].label);
            QVERIFY(text[i].coords == tiles[i].coords);
        }
    }

    void findsItemsAgain_data() { addMaps(); }
    void findsItemsAgain() {
        const Map map = openMap();
        const std::vector<Content> items = readAll(map);
        const std::unique_ptr<ItemReader> reader = map.driver().read(std::nullopt);
        /* in another order than the one of the file */
        for (std::size_t i = 0; i < items.size(); i++) {
            const Content &item = items[i * 7919 % items.size()];
            const ItemId id{item.ref.id_hi, item.ref.id_lo};
            QVERIFY(reader->find(id));
            QVERIFY(Content::read(*reader) == item);
            const SingleItem single(std::span(&map, 1), item.ref);
            QVERIFY(single);
        }
    }

    /** The map of a region has land where nothing is, see MapGround. Height lines or some places are only what they
     * are, they are drawn above the packages. */
    void onlyRegionsHaveGround_data() {
        QTest::addColumn<std::vector<item_type>>("types");
        QTest::addColumn<bool>("has_ground");
        QTest::newRow("height lines") << std::vector<item_type>{type_height_line_1, type_height_line_2} << false;
        QTest::newRow("places") << std::vector<item_type>{type_poi_customg, type_poi_fuel} << false;
        QTest::newRow("a street") << std::vector<item_type>{type_height_line_1, type_street_1_city} << true;
        QTest::newRow("sea") << std::vector<item_type>{type_poly_water_tiled} << true;
        QTest::newRow("a town") << std::vector<item_type>{type_town_label} << true;
    }
    void onlyRegionsHaveGround() {
        QFETCH(std::vector<item_type>, types);
        /* a binfile with a single tile */
        QByteArray data;
        for (const item_type type : types) {
            for (const int word : {8, static_cast<int>(type), 6, 1000, 1000, 2000, 1000, 2000, 2000}) {
                const qint32 value = qToLittleEndian(word);
                data.append(reinterpret_cast<const char *>(&value), sizeof(value));
            }
        }
        const QString path = m_dir.filePath("small.bin");
        QVERIFY(VectorMap::Archive::writeFile(path, data));
        const Map map = MapFixture::open("binfile", path);
        QVERIFY(map);
        QCOMPARE(readAll(map).size(), types.size());
        QTEST(map.driver().hasGround(), "has_ground");
        for (const auto &[type, path] : m_maps) {
            if (type == QByteArray("textfile") || type == QByteArray("streets of a package")) continue;
            QVERIFY2(Map::open({type, path}).driver().hasGround(), type);
        }
    }

    /** All of an area is there. There can be more: a textfile always has everything, a binfile whole tiles. */
    void readsAnArea_data() { addMaps(); }
    void readsAnArea() {
        const Map map = openMap();
        const std::vector<Content> items = readAll(map);
        std::optional<CoordRect> bounds;
        for (const Content &item : items) {
            for (const Point2i &p : item.coords) {
                if (!bounds) bounds = CoordRect::at(p);
                bounds->extend(p);
            }
        }
        QVERIFY(bounds);
        const CoordRect everything = *bounds;
        const auto check = [&](const CoordRect &area) {
            const std::vector<Content> found = readAll(map, MapSelection{area});
            std::unordered_set<ItemRef, ItemRefHash> refs;
            for (const Content &item : found) refs.insert(item.ref);
            QCOMPARE(refs.size(), found.size());
            for (const Content &item : items) QVERIFY(!item.bounds().intersects(area) || refs.contains(item.ref));
            for (const Content &item : found) QVERIFY(std::ranges::find(items, item) != items.end());
        };
        check(everything);
        for (int i = 0; i < 25; i++) {
            const int width = everything.width() / 5, height = everything.height() / 5;
            const Point2i corner{everything.left + i % 5 * width, everything.bottom + i / 5 * height};
            check({corner.x, corner.y, corner.x + width, corner.y + height});
        }
        for (const Content &item : items) {
            if (!item.coords.empty()) check(CoordRect::at(item.coords.back()));
        }
    }

    void readsAttributes_data() { addMaps(); }
    void readsAttributes() {
        const Map map = openMap();
        const std::unique_ptr<ItemReader> reader = map.driver().read(std::nullopt);
        int labels = 0;
        for (Step step; (step = reader->next()) != Step::End;) {
            if (step != Step::Item) continue;
            const Content item = Content::read(*reader);
            labels += !item.label.empty();
            Attribute attribute;
            /* each type on its own finds the same */
            for (const auto &[type, text] : item.attributes) {
                if (type == attr_label) continue;
                std::vector<std::string> expected, actual;
                for (const auto &[other, value] : item.attributes) {
                    if (other == type) expected.push_back(value);
                }
                std::size_t position = 0;
                while (reader->attribute(static_cast<enum attr_type>(type), position, attribute)) {
                    QCOMPARE(int(attribute.type), type);
                    actual.push_back(Content::text(attribute));
                }
                QCOMPARE(actual, expected);
                /* it stays at the end */
                QVERIFY(!reader->attribute(static_cast<enum attr_type>(type), position, attribute));
            }
            std::size_t position = 0;
            QVERIFY(!reader->attribute(attr_vehicle_width, position, attribute));
            /* none of this changed the item */
            QVERIFY(Content::read(*reader) == item);
        }
        QVERIFY(labels > 0);
    }

    void canBeCanceled_data() { addMaps(); }
    void canBeCanceled() {
        const Map map = openMap();
        std::atomic<bool> canceled = false;
        MapCursor cursor({map}, {}, &canceled);
        for (int i = 0; i < 5; i++) QVERIFY(cursor.next());
        canceled = true;
        QVERIFY(!cursor.next());
        /* the end is the end, also for a driver that is asked again */
        const std::unique_ptr<ItemReader> reader = map.driver().read(std::nullopt);
        while (reader->next() != Step::End) {
        }
        for (int i = 0; i < 3; i++) QVERIFY(reader->next() == Step::End);
    }

    void severalReadersWork_data() { addMaps(); }
    void severalReadersWork() {
        const Map map = openMap();
        const std::vector<Content> expected = readAll(map);
        /* in turns, by one thread */
        const std::unique_ptr<ItemReader> a = map.driver().read(std::nullopt), b = map.driver().read(std::nullopt);
        const auto next = [](ItemReader &reader) {
            Step step;
            while ((step = reader.next()) == Step::Busy) {
            }
            return step == Step::Item;
        };
        QVERIFY(next(*a));
        for (const Content &item : expected) {
            QVERIFY(next(*b));
            QVERIFY(Content::read(*b) == item);
            QVERIFY(Content::read(*a) == expected[0]);
        }
        QVERIFY(!next(*b));

        std::atomic<int> wrong = 0;
        std::vector<std::thread> threads;
        for (int i = 0; i < 8; i++) {
            threads.emplace_back([&] {
                for (int j = 0; j < 20; j++) wrong += readAll(map) != expected;
            });
        }
        for (std::thread &thread : threads) thread.join();
        QCOMPARE(wrong.load(), 0);
    }
};

QTEST_GUILESS_MAIN(TestMapDrivers)
#include "testMapDrivers.moc"
