#include <QTest>

#include <algorithm>
#include <atomic>
#include <thread>

#include "core/address.h"
#include "core/c_memory.h"
#include "core/map_set.h"
#include "map_fixture.h"

using MapFixture::MapPtr;

/** Describe an item with everything that can be read from the C interface */
static QByteArray describe(struct item *item) {
    QByteArray ret =
        QByteArray(item_to_name(item->type)) + QString::asprintf(" %x:%x", item->id_hi, item->id_lo).toUtf8();
    struct coord c;
    while (item_coord_get(item, &c, 1)) ret += QString::asprintf(" %d,%d", c.x, c.y).toUtf8();
    struct attr attr;
    item_attr_rewind(item);
    while (item_attr_get(item, attr_any, &attr)) {
        ret += QByteArray(" ") + attr_to_name(attr.type) + "=";
        if (attr.type == attr_poly_hole) {
            for (int i = 0; i < attr.u.poly_hole->coord_count; i++)
                ret +=
                    QString::asprintf(
                        "%s%d,%d", i ? ";" : "", int(attr.u.poly_hole->coord[i].x), int(attr.u.poly_hole->coord[i].y))
                        .toUtf8();
            continue;
        }
        char *text = attr_to_text(&attr, item->map, 1);
        ret += text ? text : "?";
        c_free(text);
    }
    return ret;
}

static QList<QByteArray> read(struct map *map, struct map_selection *selection) {
    QList<QByteArray> ret;
    struct map_rect *mr = map_rect_new(map, selection);
    while (struct item *item = mr ? map_rect_get_item(mr) : nullptr) {
        if (item != &busy_item) ret << describe(item);
    }
    map_rect_destroy(mr);
    return ret;
}

static struct map_selection select(int left, int bottom, int right, int top, int order) {
    struct map_selection ret{};
    ret.u.c_rect = {{left, top}, {right, bottom}};
    ret.order = order;
    ret.range = item_range_all;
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

    void cursorReadsTheSameAsTheCInterface() {
        const MapPtr sample = MapFixture::open("binfile", "sample_test.bin");
        const MapPtr search = MapFixture::open("binfile", "search_test.bin");
        struct Expected {
            ItemRef ref;
            PointList coords;
            QString label;
            size_t holes = 0;
        };
        std::vector<Expected> expected;
        for (struct map *map : {sample.get(), search.get()}) {
            struct map_rect *mr = map_rect_new(map, nullptr);
            while (struct item *item = map_rect_get_item(mr)) {
                Expected &e = expected.emplace_back(ItemRef{item->type, item->id_hi, item->id_lo, item->map});
                struct coord c;
                while (item_coord_get(item, &c, 1)) e.coords.push_back({c.x, c.y});
                struct attr attr;
                item_attr_rewind(item);
                if (item_attr_get(item, attr_label, &attr)) e.label = attr.u.str;
                item_attr_rewind(item);
                while (item_attr_get(item, attr_poly_hole, &attr)) e.holes++;
            }
            map_rect_destroy(mr);
        }

        size_t i = 0;
        MapCursor cursor({Map(sample.get()), Map(search.get())});
        while (MapItem *item = cursor.next()) {
            QVERIFY(i < expected.size());
            const Expected &e = expected[i++];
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
        const MapPtr map = MapFixture::open("binfile", "sample_test.bin");
        const CoordRect area{1287000, 6128000, 1289000, 6130000};
        const auto read_all = [&](const MapQuery &query) {
            std::vector<PointList> ret;
            MapCursor cursor({Map(map.get())}, query);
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
        const MapPtr map = MapFixture::open("binfile", "sample_test.bin");
        const CoordRect area{1287800, 6128800, 1288000, 6129000};
        MapCursor cursor({Map(map.get())}, {.area = area});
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
        const MapPtr map = MapFixture::open("binfile", "search_test.bin");
        std::atomic<bool> canceled = false;
        MapCursor cursor({Map(map.get()), Map(map.get())}, {}, &canceled);
        for (int i = 0; i < 10; i++) QVERIFY(cursor.next());
        canceled = true;
        QVERIFY(!cursor.next());
        canceled = false;
        QVERIFY(!cursor.next());
        QVERIFY(cursor.step() == MapCursor::Step::End);
    }

    void severalThreadsReadTheSameMap() {
        const MapPtr map = MapFixture::open("binfile", "search_test.bin");
        const auto checksum = [&] {
            size_t ret = 0;
            MapCursor cursor({Map(map.get())});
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

    void mapSetHasTheEnabledMaps() {
        const MapPtr sample = MapFixture::open("binfile", "sample_test.bin");
        const MapPtr search = MapFixture::open("binfile", "search_test.bin");
        const MapFixture::MapsetPtr mapset = MapFixture::mapset({sample.get(), search.get()});
        struct attr attr{};
        attr.type = attr_search_active;
        attr.u.num = 0;
        QVERIFY(map_set_attr(sample.get(), &attr));

        const MapSet maps(mapset.get());
        QCOMPARE(maps.maps().size(), size_t(2));
        QCOMPARE(maps.files().size(), size_t(2));
        QCOMPARE(maps.maps().front().type(), "binfile");
        QCOMPARE(maps.maps(MapUse::Search).size(), size_t(1));
        QVERIFY(maps.maps(MapUse::Search).front() == Map(search.get()));
        QVERIFY(MapSet().maps().empty());
    }

    void findsAddress() {
        const MapPtr map = MapFixture::open("binfile", "search_test.bin");
        const std::vector<Map> maps = {Map(map.get())};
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
        QCOMPARE(Address{}.toString(), "");
    }

    void binfileMatchesGolden() {
        QList<QByteArray> lines;
        for (const char *name : {"sample_test.bin", "search_test.bin"}) {
            const MapPtr map = MapFixture::open("binfile", name);
            QVERIFY2(map, name);
            lines << QByteArray("# ") + name + " everything" << read(map.get(), nullptr);

            /* the other one consists of a single tile, which is always read as a whole */
            if (name != QByteArray("sample_test.bin")) continue;
            struct {
                const char *text;
                struct map_selection selection;
            } const queries[] = {
                {"inside", select(1287000, 6128000, 1289000, 6130000, 14)},
                {"order too high", select(1287000, 6128000, 1289000, 6130000, 19)},
                {"outside", select(5000000, 5000000, 5001000, 5001000, 14)},
                {"touching the corner", select(1300000, 6140000, 1400000, 6200000, 14)},
            };
            for (auto query : queries)
                lines << QByteArray("# ") + name + " " + query.text << read(map.get(), &query.selection);
        }
        MapFixture::compareWithGolden(lines, "map_golden.txt");
    }

    void readsItemById() {
        const MapPtr map = MapFixture::open("binfile", "search_test.bin");
        QVERIFY(map);
        struct map_rect *all = map_rect_new(map.get(), nullptr), *single = map_rect_new(map.get(), nullptr);
        int count = 0;
        while (struct item *item = map_rect_get_item(all)) {
            struct item *same = map_rect_get_item_byid(single, item->id_hi, item->id_lo);
            QVERIFY(same);
            QCOMPARE(describe(same), describe(item));
            count++;
        }
        QVERIFY(count > 10);
        map_rect_destroy(single);
        map_rect_destroy(all);
    }
};

QTEST_GUILESS_MAIN(TestMap)
#include "testMap.moc"
