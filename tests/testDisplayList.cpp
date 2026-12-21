#include <QTest>

#include <glib.h>
#include "graphics_displaylist.h"

extern "C" {
#include "item.h"
}

class TestDisplayList : public QObject {
    Q_OBJECT

   private slots:
    void displayItemOwnsCoordsAndHoles() {
        auto *di = new displayitem();
        di->item.type = type_poly_water;
        di->label = QStringLiteral("Test Lake");
        di->z_order = 10;
        di->coords.append(new LayoutCoord(0, 0));
        di->coords.append(new LayoutCoord(100, 0));
        di->coords.append(new LayoutCoord(100, 100));
        di->coords.append(new LayoutCoord(0, 100));

        QVector<LayoutCoord *> hole;
        hole.append(new LayoutCoord(20, 20));
        hole.append(new LayoutCoord(80, 20));
        hole.append(new LayoutCoord(80, 80));
        hole.append(new LayoutCoord(20, 80));
        di->holes.append(hole);

        QCOMPARE(di->coords.size(), 4);
        QCOMPARE(di->holes.size(), 1);
        QCOMPARE(di->holes[0].size(), 4);
        QCOMPARE(di->label, QStringLiteral("Test Lake"));

        delete di;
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
        QVERIFY(dl.get_clicked_list(nullptr, 5) == nullptr);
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
        di->coords.append(new LayoutCoord(10, 10));
        di->coords.append(new LayoutCoord(50, 50));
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
