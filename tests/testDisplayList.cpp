#include <QTest>

#include <glib.h>
#include "graphics_displaylist.h"

extern "C" {
#include "item.h"
}

class TestDisplayList : public QObject {
    Q_OBJECT

   private slots:
    void displayItemStoresCoordsByValue() {
        displayitem di;
        di.coords = {{0, 0}, {100, 0}, {100, 100}, {0, 100}};
        di.holes.push_back({{20, 20}, {80, 20}, {80, 80}, {20, 80}});

        const displayitem copy = di;
        di.coords[0] = {5, 5};
        di.holes.clear();

        QCOMPARE(copy.coords.size(), size_t(4));
        QVERIFY(copy.coords[0] == (Point2i{0, 0}));
        QCOMPARE(copy.holes.size(), size_t(1));
        QCOMPARE(copy.holes[0].size(), size_t(4));
    }

    void cmpZOrderSortsHigherFirst() {
        displayitem low;
        low.z_order = 1;
        displayitem high;
        high.z_order = 10;

        QCOMPARE(GraphicsDisplayList::cmp_zorder(&high, &low), -1);
        QCOMPARE(GraphicsDisplayList::cmp_zorder(&low, &high), 1);
        QCOMPARE(GraphicsDisplayList::cmp_zorder(&low, &low), 0);
    }

    void hashLookupAndFreeSafety() {
        // Construct a GraphicsDisplayList with a null reference ONLY for pure hash/list ops
        // that never dereference m_graphics.
        alignas(Graphics) unsigned char dummyStorage[sizeof(Graphics)]{};
        Graphics *dummyGra = reinterpret_cast<Graphics *>(dummyStorage);
        GraphicsDisplayList dl(*dummyGra);

        // Empty list operations must be safe no-ops
        dl.xdisplay_free();
        QVERIFY(dl.get_clicked_list({0, 0}, 5) == nullptr);
        QVERIFY(dl.next(nullptr) == nullptr);

        struct hash_entry *e1 = dl.set_hash_entry(type_street_1_city);
        struct hash_entry *e2 = dl.set_hash_entry(type_poi_charging_station);
        QVERIFY(e1 != nullptr);
        QVERIFY(e2 != nullptr);
        QVERIFY(dl.get_hash_entry(type_street_1_city) == e1);
        QVERIFY(dl.get_hash_entry(type_poi_charging_station) == e2);
        QVERIFY(dl.get_hash_entry(type_poly_water) == nullptr);

        auto *di = new displayitem();
        di->item.type = type_street_1_city;
        di->z_order = 5;
        di->coords = {{10, 10}, {50, 50}};
        e1->di = di;

        struct displaylist_handle *dlh = dl.open();
        QVERIFY(dlh != nullptr);
        struct displayitem *iter = dl.next(dlh);
        QCOMPARE(iter, di);
        QVERIFY(dl.next(dlh) == nullptr);
        dl.close(dlh);

        dl.xdisplay_free();
        QVERIFY(e1->di == nullptr);
    }
};

QTEST_GUILESS_MAIN(TestDisplayList)
#include "testDisplayList.moc"
