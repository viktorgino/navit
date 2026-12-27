#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include "config_loader.h"
#include "graphics_displaylist.h"
#include "memory_map.h"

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

        // the name of a shop would have no symbol there
        TestItem number(type_house_number, {{attr_label, "Shoe Shop"}, {attr_house_number, "12a"}});
        MapItem house(number);
        dl.display_add(items, house, std::span(coords).first(1));
        QCOMPARE(items[2].label, "12a");
    }

    /** Each map has sea where the other one has its land, both are visible */
    void loadsTheLandOfSeveralMaps() {
        const SeaSquare west = {12, 2070, 2654}, east = {12, 2071, 2654};
        std::vector<Map> maps;
        for (const auto &[land, sea] : {std::pair(west, east), {east, west}}) {
            const auto map = std::make_shared<MemoryMap>();
            map->addLand(land);
            map->addSea(sea);
            maps.emplace_back(map, MapOptions{});
        }
        NoGraphics factory;
        Graphics graphics(dummyNavit(), factory);
        Layout layout;
        layout.getLayers() = std::vector<LayoutLayer>(1);
        LayoutItemGraph &items = layout.getLayers()[0].getItemgraphs().emplace_back();
        items.getItemTypes() = {type_poly_water_tiled, type_street_1_city};

        const CoordRect area = west.area();
        Transform view({{area.right, area.bottom + area.height() / 2}, projection_mg}, 16 * 16, 0);
        view.setScreenSize(800, 600);
        QVERIFY(view.visibleArea().intersects(west.area()) && view.visibleArea().intersects(east.area()));
        GraphicsDisplayList dl(graphics);
        dl.load_mapset(MapCollection({maps[0]}), view, &layout, 0, 0);
        QCOMPARE(dl.get_items(type_poly_water_tiled)->size(), size_t(1));
        const size_t single = dl.get_items(type_street_1_city)->size();
        QVERIFY(single > 0);
        dl.load_mapset(MapCollection(maps), view, &layout, 0, 0);
        QCOMPARE(dl.get_items(type_poly_water_tiled)->size(), size_t(0));
        QVERIFY(dl.get_items(type_street_1_city)->size() > single);
    }

    /** Where a map was cut there is no border, but the item is still found by touch */
    void findsThePartsOfAnArea() {
        const Point2i center{1000000, 6700000};
        const auto map = std::make_shared<MemoryMap>();
        for (const int side : {-1, 1}) {
            const int x = center.x + side * 400;
            CoordRect tile{center.x - 5000, center.y - 5000, center.x + 5000, center.y + 5000};
            (side < 0 ? tile.right : tile.left) = center.x;
            const PointList points = {
                {center.x, center.y - 200},
                {x, center.y - 200},
                {x, center.y + 200},
                {center.x, center.y + 200},
                {center.x, center.y - 200}};
            map->add({.type = type_poly_wood, .points = points, .cut = tile});
        }
        map->add(
            type_poly_wood, {{center.x - 700, center.y},
                             {center.x - 600, center.y},
                             {center.x - 600, center.y + 100},
                             {center.x - 700, center.y}});
        NoGraphics factory;
        Graphics graphics(dummyNavit(), factory);
        Layout layout;
        layout.getLayers() = std::vector<LayoutLayer>(1);
        layout.getLayers()[0].getItemgraphs().emplace_back().getItemTypes() = {type_poly_wood};
        Transform view({center, projection_mg}, 2 * 16, 0);
        view.setScreenSize(800, 600);
        GraphicsDisplayList dl(graphics);
        dl.load_mapset(MapCollection({Map(map, {})}), view, &layout, 0, 0);
        std::vector<displayitem> *items = dl.get_items(type_poly_wood);
        QCOMPARE(items->size(), size_t(3));
        for (displayitem &di : *items) di.z_order = 1; /* as if it was drawn */

        const displayitem &left = items->at(0), &right = items->at(1), &whole = items->at(2);
        QVERIFY(!whole.border);
        QCOMPARE(
            left.border->outline, (std::vector<PointList>{
                                      {{center.x, center.y - 200},
                                       {center.x - 400, center.y - 200},
                                       {center.x - 400, center.y + 200},
                                       {center.x, center.y + 200}}}));
        QCOMPARE(right.border->outline.size(), size_t(1));
        QCOMPARE(left.coords.size(), size_t(5)); /* it is filled up to where it was cut */

        const auto found = [&](int x, int y) { return dl.get_clicked_list({400 + x, 300 + y}, 5); };
        QCOMPARE(found(-100, 0), std::vector<displayitem *>{&items->at(0)});
        QCOMPARE(found(100, 0), std::vector<displayitem *>{&items->at(1)});
        QCOMPARE(found(100, 98), std::vector<displayitem *>{&items->at(1)});
        QCOMPARE(found(0, 0).size(), size_t(2)); /* the finger is on both of them */
        QVERIFY(found(0, 150).empty());
    }

    /** The name of a place is beside its pin, whichever of them the layout draws first */
    void namesAreBesidePins() {
        const Point2i center{1000000, 6700000};
        const auto map = std::make_shared<MemoryMap>();
        map->add({.type = type_poi_church, .points = {center}, .label = "St. John"});
        NoGraphics factory;
        Graphics graphics(dummyNavit(), factory);
        QTemporaryDir dir;
        QFile file(dir.filePath("layout.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray name =
            R"({"item_types": "poi_church", "elements": [{"type": "circle", "radius": 0, "text_size": 10}]})";
        const QByteArray pin = R"({"item_types": "poi_church", "elements": [{"type": "icon"}]})";
        file.write(
            R"({"name": "a", "color": "#ffffff", "layers": [{"name": "1", "itemgraphs": [)" + name +
            R"(]}, {"name": "2", "itemgraphs": [)" + pin + R"(]}, {"name": "3", "itemgraphs": [)" + name + "]}]}");
        file.close();
        Layout layout;
        QString error;
        QVERIFY2(ConfigLoader::loadLayout(file.fileName(), layout, &error), qPrintable(error));
        Transform view({center, projection_mg}, 2 * 16, 0);
        view.setScreenSize(800, 600);
        GraphicsDisplayList dl(graphics);
        for (const bool has_pin : {true, false}) {
            layout.getLayers()[1].setActive(has_pin);
            factory.texts.clear();
            factory.images.clear();
            dl.load_mapset(MapCollection({Map(map, {})}), view, &layout, 0, 0);
            QCOMPARE(factory.images.size(), size_t(has_pin ? 1 : 0));
            QCOMPARE(factory.texts.size(), size_t(2));
            QCOMPARE(factory.texts[0], factory.texts[1]);
            /* the middle of the pin is at the place */
            if (has_pin) QCOMPARE_GT(factory.texts[0].x, 400 + (400 - factory.images[0].x));
        }
    }

   private:
    /** Draws nothing, and knows where it would be */
    class NoGraphics : public NavitGraphicsFactory {
        struct Context : NavitGraphicsContextInterface {
            void set_foreground(const QColor &) override {}
            void set_background(const QColor &) override {}
            void set_texture(const NavitGraphicsImageInterface *) override {}
            void set_linewidth(int) override {}
            void set_dashes(int, int, unsigned char[], int) override {}
        };
        struct Screen : NavitGraphicsInterface {
            NoGraphics &factory;
            explicit Screen(NoGraphics &f) : factory(f) {}
            using Gc = NavitGraphicsContextInterface;
            using Font = NavitGraphicsFontInterface;
            using Image = NavitGraphicsImageInterface;
            void draw_mode(DrawMode) override {}
            void draw_lines(Gc *, std::span<const Point2i>) override {}
            void draw_polygon(Gc *, std::span<const Point2i>) override {}
            void draw_rectangle(Gc *, struct point *, int, int) override {}
            void draw_circle(Gc *, struct point *, int) override {}
            void draw_text(Gc *, Gc *, const Font *, QString &, struct point *p, int, int) override {
                factory.texts.push_back({p->x, p->y});
            }
            void draw_image(Gc *, struct point *p, const Image *) override { factory.images.push_back({p->x, p->y}); }
            void draw_image_warp(Gc *, struct point *, int, const Image *) override {}
            void draw_polygon_with_holes(Gc *, std::span<const Point2i>, std::span<const PointList>) override {}
            void draw_drag(struct point *) override {}
            std::unique_ptr<Font> font_new(const QString &, int, int) override { return nullptr; }
            void background_gc(Gc *) override {}
            void overlay_disable(int) override {}
            void overlay_resize(struct point *, int, int, int) override {}
            std::unique_ptr<Image> image_new(const QString &, int *, int *, struct point *, int) override {
                return nullptr;
            }
            std::unique_ptr<Image> image_from(const QImage &) override { return nullptr; }
            void get_text_bbox(const Font *, QString &, int, int, struct point *, int) override {}
            int show_native_keyboard(struct graphics_keyboard *) override { return 0; }
            void hide_native_keyboard(struct graphics_keyboard *) override {}
            navit_float get_dpi() override { return 96; }
        };

       public:
        std::vector<Point2i> texts, images;
        std::unique_ptr<NavitGraphicsInterface> new_graphics(NavitInterface &, std::function<void(int, int)>) override {
            return std::make_unique<Screen>(*this);
        }
        std::unique_ptr<NavitGraphicsInterface> new_graphics_overlay(
            point, int, int, int, NavitGraphicsInterface &) override {
            return std::make_unique<Screen>(*this);
        }
        std::unique_ptr<NavitGraphicsContextInterface> new_graphics_context() override {
            return std::make_unique<Context>();
        }
    };

    /** An item with a list of attributes */
    class TestItem : public ItemReader {
       public:
        TestItem(ItemType type, std::vector<Attribute> attributes)
            : ItemReader(MapId::None), m_attributes(std::move(attributes)) {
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

    /** The graphics only keep a reference to it */
    static NavitInterface &dummyNavit() {
        alignas(NavitInterface) static unsigned char storage[sizeof(NavitInterface)]{};
        return reinterpret_cast<NavitInterface &>(storage);
    }
    /** Only for operations that never use the graphics */
    static Graphics &dummyGraphics() {
        alignas(Graphics) static unsigned char storage[sizeof(Graphics)]{};
        return reinterpret_cast<Graphics &>(storage);
    }
};

QTEST_GUILESS_MAIN(TestDisplayList)
#include "testDisplayList.moc"
