#include <QTest>

#include "graphics_displaylist.h"

#include "core/item_type.h"
#include "core/street_flags.h"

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

        QVERIFY(GraphicsDisplayList::cmp_zorder(&high, &low));
        QVERIFY(!GraphicsDisplayList::cmp_zorder(&low, &high));
        QVERIFY(!GraphicsDisplayList::cmp_zorder(&low, &low));
    }

    void keepsItemsOfAddedTypes() {
        GraphicsDisplayList dl(dummyGraphics());

        // Empty list operations must be safe no-ops
        dl.xdisplay_free();
        QVERIFY(dl.get_clicked_list({0, 0}, 5).empty());
        QVERIFY(dl.get_items(type_street_1_city) == nullptr);

        dl.add_type(type_street_1_city);
        dl.add_type(type_poi_charging_station);
        QVERIFY(dl.get_items(type_street_1_city));
        QVERIFY(dl.get_items(type_poi_charging_station));
        QVERIFY(dl.get_items(type_poly_water) == nullptr);

        dl.get_items(type_street_1_city)->push_back({.coords = {{10, 10}, {50, 50}}});
        // adding a type again keeps its items
        dl.add_type(type_street_1_city);
        QCOMPARE(dl.get_items(type_street_1_city)->size(), size_t(1));

        dl.xdisplay_free();
        QVERIFY(dl.get_items(type_street_1_city)->empty());

        dl.clear_types();
        QVERIFY(dl.get_items(type_street_1_city) == nullptr);
    }

    void addsItemFromMap() {
        GraphicsDisplayList dl(dummyGraphics());
        std::vector<displayitem> items;
        const PointList coords = {{1, 2}, {3, 4}};

        TestItem source(type_street_1_city, {{attr_label, "Main Street"}, {attr_flags, AF_ONEWAY}});
        MapItem street(source);
        dl.display_add(items, street, coords);
        QCOMPARE(items.size(), size_t(1));
        QCOMPARE(items[0].label, "Main Street");
        QCOMPARE(items[0].icon_src, "");
        QCOMPARE(items[0].flags, AF_ONEWAY);
        QVERIFY(items[0].item.type == type_street_1_city);
        QCOMPARE(items[0].coords.size(), size_t(2));
        QVERIFY(items[0].coords[1] == (Point2i{3, 4}));

        // the icon doesn't end up in the label, regardless of the order of the attributes
        TestItem poi(type_poi_custom0, {{attr_label, "My POI"}, {attr_icon_src, "shop.svg"}});
        MapItem custom(poi);
        dl.display_add(items, custom, std::span(coords).first(1));
        QCOMPARE(items[1].label, "My POI");
        QCOMPARE(items[1].icon_src, "shop.svg");
    }

   private:
    /** An item with a list of attributes */
    class TestItem : public ItemReader {
       public:
        TestItem(ItemType type, std::vector<Attribute> attributes)
            : ItemReader(nullptr), m_attributes(std::move(attributes)) {
            m_item.type = type;
        }
        Step next() override { return Step::End; }
        bool find(ItemId) override { return false; }
        std::span<const Point2i> coords() override { return {}; }
        bool attribute(enum attr_type type, std::size_t &position, Attribute &result) override {
            while (position < m_attributes.size()) {
                result = m_attributes[position++];
                if (type == attr_any || result.type == type) return true;
            }
            return false;
        }

       private:
        std::vector<Attribute> m_attributes;
    };

    /** Only for operations that never use the graphics */
    static Graphics &dummyGraphics() {
        alignas(Graphics) static unsigned char storage[sizeof(Graphics)]{};
        return reinterpret_cast<Graphics &>(storage);
    }
};

QTEST_GUILESS_MAIN(TestDisplayList)
#include "testDisplayList.moc"
