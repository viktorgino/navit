#include <QTest>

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
        g_free(text);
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
