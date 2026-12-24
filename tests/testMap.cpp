#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

#include <algorithm>
#include <atomic>
#include <thread>

#include "core/address.h"
#include "core/map_set.h"
#include "limited_map.h"
#include "map_fixture.h"

/** Everything that can be read of the current item */
struct ItemContent {
    ItemRef ref;
    PointList coords;
    QString label;
    size_t attributes = 0;
    size_t holes = 0;

    bool operator==(const ItemContent &) const = default;

    static ItemContent read(ItemReader &reader) {
        ItemContent ret{.ref = reader.item()};
        const std::span<const Point2i> coords = reader.coords();
        ret.coords.assign(coords.begin(), coords.end());
        Attribute attribute;
        for (size_t position = 0; reader.attribute(attr_any, position, attribute);) ret.attributes++;
        size_t position = 0;
        if (reader.attribute(attr_label, position, attribute)) ret.label = QString::fromUtf8(attribute.text());
        for (position = 0; reader.attribute(attr_poly_hole, position, attribute);) ret.holes++;
        return ret;
    }
};

static std::vector<ItemContent> read(const Map &map, const std::optional<MapSelection> &selection = std::nullopt) {
    std::vector<ItemContent> ret;
    const std::unique_ptr<ItemReader> reader = map.driver().read(selection);
    while (reader->next() == ItemReader::Step::Item) ret.push_back(ItemContent::read(*reader));
    return ret;
}

class TestMap : public QObject {
    Q_OBJECT

   private slots:
    void initTestCase() { QVERIFY(MapFixture::init()); }

    void classifiesItemTypes() {
        QCOMPARE(ItemType::fromName("street_2_city").name(), "street_2_city");
        QVERIFY(ItemType::fromName("no such type") == type_none);
        QVERIFY(ItemType(type_street_2_city).isStreet() && !ItemType(type_street_2_city).isPoint());
        QVERIFY(ItemType(type_town_label).isTown() && !ItemType(type_town_label).isDistrict());
        QVERIFY(ItemType(type_district_label).isTown() && ItemType(type_district_label).isDistrict());
        QVERIFY(ItemType(type_house_number).isHouseNumber());
        QVERIFY(ItemType(type_poi_fuel).isPoi() && ItemType(type_poi_fuel).isPoint());
        QVERIFY(ItemType(type_poi_custom0).isCustomPoi());
        QVERIFY(ItemType(type_poly_water).isArea());
    }

    void cursorReadsTheSameAsTheDriver() {
        const Map sample = MapFixture::open("binfile", "sample_test.bin");
        const Map search = MapFixture::open("binfile", "search_test.bin");
        std::vector<ItemContent> expected = read(sample);
        std::ranges::copy(read(search), std::back_inserter(expected));

        size_t i = 0;
        MapCursor cursor({sample, search});
        while (MapItem *item = cursor.next()) {
            QVERIFY(i < expected.size());
            const ItemContent &e = expected[i++];
            QVERIFY(item->ref() == e.ref);
            /* all of it can be read more than once, and in any order */
            QCOMPARE(item->text(attr_label), e.label);
            QCOMPARE(item->holes().size(), e.holes);
            for (int again = 0; again < 2; again++) QVERIFY(std::ranges::equal(item->coords(), e.coords));
            QCOMPARE(item->text(attr_label), e.label);
            QCOMPARE(item->has(attr_label), !e.label.isEmpty());
            QCOMPARE(item->position().has_value(), !e.coords.empty());
        }
        QCOMPARE(i, expected.size());
        QVERIFY(i > 30);
    }

    void cursorConvertsProjections() {
        const Map map = MapFixture::open("binfile", "sample_test.bin");
        const CoordRect area{1287000, 6128000, 1289000, 6130000};
        const auto read_all = [&](const MapQuery &query) {
            std::vector<PointList> ret;
            MapCursor cursor({map}, query);
            while (MapItem *item = cursor.next()) {
                const std::span<const Point2i> coords = item->coordsInArea();
                if (!coords.empty()) ret.emplace_back(coords.begin(), coords.end());
                for (PointList &hole : item->holes()) ret.push_back(std::move(hole));
            }
            return ret;
        };
        const std::vector<PointList> mg = read_all({.area = area});
        const std::vector<PointList> garmin =
            read_all({.area = convert_area(area, projection_mg, projection_garmin), .pro = projection_garmin});
        QVERIFY(!mg.empty());
        /* the area can be slightly different because of rounding */
        QVERIFY(std::abs(static_cast<int>(garmin.size()) - static_cast<int>(mg.size())) <= 2);
        if (garmin.size() != mg.size()) return;
        for (size_t i = 0; i < mg.size(); i++) {
            QCOMPARE(garmin[i].size(), mg[i].size());
            for (size_t j = 0; j < mg[i].size(); j++)
                QVERIFY(garmin[i][j] == convert_projection(mg[i][j], projection_mg, projection_garmin));
        }
    }

    void cursorLeavesOutItemsOutsideOfTheArea() {
        const Map map = MapFixture::open("binfile", "sample_test.bin");
        const CoordRect area{1287800, 6128800, 1288000, 6129000};
        MapCursor cursor({map}, {.area = area});
        int inside = 0, outside = 0;
        while (MapItem *item = cursor.next()) {
            const std::span<const Point2i> coords = item->coordsInArea();
            if (coords.empty()) {
                outside++;
                continue;
            }
            inside++;
            CoordRect bounds = CoordRect::at(coords.front());
            for (const Point2i &c : coords) bounds.extend(c);
            QVERIFY(bounds.intersects(area));
        }
        QVERIFY(inside > 0);
        QVERIFY(outside > 0);
    }

    void cursorCanBeCanceled() {
        const Map map = MapFixture::open("binfile", "search_test.bin");
        std::atomic<bool> canceled = false;
        MapCursor cursor({map, map}, {}, &canceled);
        for (int i = 0; i < 10; i++) QVERIFY(cursor.next());
        canceled = true;
        QVERIFY(!cursor.next());
        canceled = false;
        QVERIFY(!cursor.next());
        QVERIFY(cursor.step() == MapCursor::Step::End);
    }

    void severalThreadsReadTheSameMap() {
        const Map map = MapFixture::open("binfile", "search_test.bin");
        const auto checksum = [&] {
            size_t ret = 0;
            MapCursor cursor({map});
            while (MapItem *item = cursor.next()) {
                for (const Point2i &c : item->coords()) ret = ret * 31 + static_cast<size_t>(c.x) * 7 + c.y;
                ret += qHash(item->text(attr_label));
            }
            return ret;
        };
        const size_t expected = checksum();
        std::vector<size_t> results(4);
        std::vector<std::thread> threads;
        for (size_t &result : results) threads.emplace_back([&] { result = checksum(); });
        for (std::thread &thread : threads) thread.join();
        for (size_t result : results) QCOMPARE(result, expected);
    }

    void collectionHasTheEnabledMaps() {
        Map sample = MapFixture::open("binfile", "sample_test.bin");
        const Map search = MapFixture::open("binfile", "search_test.bin");
        const MapCollection maps({sample, search});
        /* a copy of a map is the same map */
        sample.setActive(false, MapUse::Search);

        QCOMPARE(maps.maps().size(), size_t(2));
        QCOMPARE(maps.maps().front().options().type, "binfile");
        QCOMPARE(maps.maps(MapUse::Route).size(), size_t(2));
        QCOMPARE(maps.maps(MapUse::Search).size(), size_t(1));
        QVERIFY(maps.maps(MapUse::Search).front() == search);

        sample.setActive(false);
        QCOMPARE(maps.maps().size(), size_t(1));
        QCOMPARE(maps.maps(MapUse::Route).size(), size_t(1));
        QCOMPARE(maps.maps(MapUse::Any).size(), size_t(2));
        QVERIFY(MapCollection().maps().empty());
    }

    /** What a map has no data for can't be enabled either */
    void isOnlyUsedForWhatItHas() {
        const Map all = MapFixture::open("binfile", "search_test.bin");
        Map drawn = LimitedMap::of(all, {MapUse::Display}),
            streets = LimitedMap::of(all, {MapUse::Route, MapUse::Streets});
        const MapCollection maps({drawn, streets, all});
        QCOMPARE(maps.maps(), (std::vector<Map>{drawn, all}));
        QCOMPARE(maps.maps(MapUse::Route), (std::vector<Map>{streets, all}));
        QCOMPARE(maps.maps(MapUse::Search), std::vector<Map>{all});
        QCOMPARE(maps.maps(MapUse::Streets), maps.maps(MapUse::Route));
        QCOMPARE(maps.streetSources(), (std::vector<std::vector<Map>>{{streets, all}}));
        QCOMPARE(MapCollection({drawn}).streetSources(), std::vector<std::vector<Map>>(1));
        QCOMPARE(maps.maps(MapUse::Any).size(), size_t(3));

        drawn.setActive(true, MapUse::Route);
        drawn.setActive(true, MapUse::Search);
        QCOMPARE(maps.maps(MapUse::Route), (std::vector<Map>{streets, all}));
        QCOMPARE(maps.maps(MapUse::Search), std::vector<Map>{all});

        /* the user can also switch off a map that isn't drawn */
        QVERIFY(streets.isEnabled() && !streets.isActive());
        streets.setActive(false);
        QVERIFY(!streets.isEnabled() && !streets.isActive(MapUse::Route));
        streets.setActive(true);
        QVERIFY(streets.isEnabled() && streets.isActive(MapUse::Route));

        /* the user has one switch for the route and the position */
        streets.setActive(false, MapUse::Route);
        QVERIFY(streets.isEnabled() && !streets.isActive(MapUse::Streets));
    }

    void findsAddress() {
        const Map map = MapFixture::open("binfile", "search_test.bin");
        const std::vector<Map> maps = {map};
        /* everything that is needed to find the address of a house is in the file */
        MapCursor cursor(maps);
        int houses = 0;
        while (MapItem *item = cursor.next()) {
            if (item->type() != type_house_number || !item->has(attr_street_name)) continue;
            const Address address = find_address(maps, *item->position(), projection_mg);
            QCOMPARE(address.house_number, item->text(attr_house_number));
            QCOMPARE(address.street, item->text(attr_street_name));
            QVERIFY(!address.near_street);
            QVERIFY(address.toString().startsWith(address.street + ' ' + address.house_number));
            houses++;
        }
        QVERIFY(houses > 0);
        QCOMPARE(find_address(maps, {0, 0}, projection_mg).toString(), "");
    }

    void formatsAddress() {
        QCOMPARE((Address{"5", "Main Street", "West", "Town"}).toString(), "Main Street 5, West, Town");
        QCOMPARE((Address{"", "Main Street", "", "Town"}).toString(), "Main Street, Town");
        QCOMPARE((Address{"", "Main Street", "", "", true}).toString(), "Near Main Street");
        const Address address{
            .house_number = "5", .street = "Main Street", .town = "Town", .postal = "123", .country = "Germany"};
        QCOMPARE(address.toString(), "Main Street 5, 123 Town, Germany");
        QCOMPARE((Address{.district = "Town", .town = "Town"}).toString(), "Town");
        QCOMPARE((Address{.town = "Town", .near_town = true, .country = "Germany"}).toString(), "Near Town, Germany");
        /* the name of the street is enough */
        QCOMPARE((Address{.street = "A 1", .town = "Town", .near_town = true}).toString(), "A 1, Town");
        QCOMPARE(Address{}.toString(), "");
    }

    void readsOnlyWhatIsSelected() {
        const Map map = MapFixture::open("binfile", "sample_test.bin");
        const CoordRect inside{1287000, 6128000, 1289000, 6130000};
        QCOMPARE(read(map, MapSelection{inside, 14}).size(), size_t(2));
        /* the tile is not for this level of detail */
        QVERIFY(read(map, MapSelection{inside, 19}).empty());
        QVERIFY(read(map, MapSelection{{5000000, 5000000, 5001000, 5001000}, 14}).empty());
        /* the corner of the tile */
        QCOMPARE(read(map, MapSelection{{1300000, 6140000, 1400000, 6200000}, 14}).size(), size_t(2));
    }

    void textfileHasTypedValues() {
        QTemporaryDir dir;
        const QString path = dir.filePath("map.txt");
        /* the file may be created after the map is opened */
        const Map map = MapFixture::open("textfile", path);
        QVERIFY(map);
        QVERIFY(read(map).empty());
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(
            "type=street_0 label=\"a \\\"b\\\" \\\\\" street_name=c maxspeed=-5 order=3-17 speed_range=-9 "
            "angle_range=7 "
            "sequence_range=4- item_type=poi_fuel position_coord_geo=\"11.5 48.25\"\n"
            "11.5 48.25\n");
        file.close();

        const std::unique_ptr<ItemReader> reader = map.driver().read({});
        QVERIFY(reader->next() == ItemReader::Step::Item);
        QVERIFY(reader->item().type == type_street_0);
        const auto value = [&](enum attr_type type) {
            Attribute ret;
            size_t position = 0;
            return reader->attribute(type, position, ret) ? ret.value : AttributeValue();
        };
        const auto is = [&](enum attr_type type, const auto &expected) {
            const AttributeValue actual = value(type);
            const auto *typed = std::get_if<std::decay_t<decltype(expected)>>(&actual);
            return typed && *typed == expected;
        };
        QVERIFY(is(attr_label, std::string_view("a \"b\" \\")));
        QVERIFY(is(attr_street_name, std::string_view("c")));
        QVERIFY(is(attr_maxspeed, -5));
        QVERIFY(is(attr_order, AttributeRange{3, 17}));
        QVERIFY(is(attr_speed_range, AttributeRange{0, 9}));
        QVERIFY(is(attr_angle_range, AttributeRange{7, 7}));
        QVERIFY(is(attr_sequence_range, AttributeRange{4, 32767}));
        QVERIFY(is(attr_item_type, ItemType(type_poi_fuel)));
        const AttributeValue position = value(attr_position_coord_geo);
        const auto *geo = std::get_if<GeoCoord>(&position);
        QVERIFY(geo && geo->lat == 48.25 && geo->lng == 11.5);
        QVERIFY(value(attr_town_name).index() == 0);
        QVERIFY(reader->next() == ItemReader::Step::End);
    }

    void readsSplitMap() {
        QFile sample(NAVIT_TEST_DATA_DIR "/sample_test.bin");
        QVERIFY(sample.open(QIODevice::ReadOnly));
        const QByteArray content = sample.readAll();
        QTemporaryDir dir;
        const auto write = [&](const char *name, const QByteArray &data) {
            QFile file(dir.filePath(name));
            return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
        };
        /* the first file has the tile, the second one the index. The other one of each is damaged. */
        const qsizetype end = content.size() - 22;
        const auto directory = qFromLittleEndian<quint32>(content.constData() + end + 16);
        const auto name_size = qFromLittleEndian<quint16>(content.constData() + directory + 28);
        const auto extra_size = qFromLittleEndian<quint16>(content.constData() + directory + 30);
        const qsizetype index_entry = directory + 46 + name_size + extra_size;
        const auto index = qFromLittleEndian<quint32>(content.constData() + index_entry + 42);
        QByteArray first = content.left(index), second = content;
        second.replace(4, index - 4, QByteArray(index - 4, 'X'));
        second[end + 4] = second[end + 6] = 2;
        second[index_entry + 34] = 1;
        QVERIFY(write("map.b01", first));
        QVERIFY(write("map.bin", second));

        const Map map = MapFixture::open("binfile", dir.filePath("map.bin"));
        QVERIFY(map);
        const std::vector<ItemContent> items = read(map),
                                       expected = read(MapFixture::open("binfile", "sample_test.bin"));
        QCOMPARE(items.size(), expected.size());
        for (size_t i = 0; i < items.size(); i++) {
            QVERIFY(items[i].coords == expected[i].coords);
            QCOMPARE(items[i].label, expected[i].label);
        }

        QVERIFY(write("incomplete.bin", second));
        QVERIFY(!MapFixture::open("binfile", dir.filePath("incomplete.bin")));
    }

    void readsItemById() {
        const Map map = MapFixture::open("binfile", "search_test.bin");
        QVERIFY(map);
        const std::unique_ptr<ItemReader> single = map.driver().read({});
        const std::vector<ItemContent> all = read(map);
        QVERIFY(all.size() > 10);
        for (const ItemContent &expected : all) {
            QVERIFY(single->find({expected.ref.id_hi, expected.ref.id_lo}));
            QVERIFY(ItemContent::read(*single) == expected);
            const SingleItem item(std::span(&map, 1), expected.ref);
            QVERIFY(item);
        }
    }

    /* the memory of a closed map is often used for the next one, so an address would be the same */
    void itemsOfAClosedMapAreNeverTheOnesOfAnother() {
        std::vector<ItemRef> last;
        for (int i = 0; i < 20; i++) {
            const Map map = MapFixture::open("binfile", "search_test.bin");
            std::vector<ItemRef> items;
            for (const ItemContent &item : read(map)) items.push_back(item.ref);
            QVERIFY(!items.empty());
            for (std::size_t j = 0; j < last.size(); j++) {
                QCOMPARE(items[j].id_lo, last[j].id_lo);
                QVERIFY(items[j] != last[j]);
                QVERIFY(!SingleItem(std::span(&map, 1), last[j]));
            }
            last = std::move(items);
        }
        QVERIFY(!SingleItem({}, last.front()));
    }
};

QTEST_GUILESS_MAIN(TestMap)
#include "testMap.moc"
