/**
 * @file
 * @brief A tap on a symbol or a name on the map, in the whole program with the GPU renderer
 *
 * There is no picture of the scene here, but the names and symbols are above it and work as always. Which place of an
 * index belongs to a symbol is in testPlaceDetails.cpp, and which symbol a finger means in testRenderer3d.cpp.
 */

#include <algorithm>

#include "core/core_thread.h"
#include "graphics/gui/drivingstate.h"
#include "graphics/gui/navitpoimodel.h"
#include "graphics/gui/placecontroller.h"
#include "graphics/gui/routecontroller.h"
#include "graphics/gui/searchcontroller.h"
#include "gui_fixture.h"
#include "indexed_package.h"
#include "place_pins.h"

class TestMapSymbols : public QObject {
    Q_OBJECT

    static constexpr double lat = 48.1300, lng = 11.6300;
    /** Of the finger in the window, there is nothing else than the map */
    static constexpr QPoint middle{520, 170};
    static constexpr const char *hours = "Mo-Su 06:00-22:00";

    GuiFixture m_gui;
    Navit *m_navit = nullptr;
    QQuickItem *m_layout = nullptr, *m_sheet = nullptr, *m_map = nullptr;
    PlaceController *m_place = nullptr;
    RouteController *m_route = nullptr;
    DrivingState *m_state = nullptr;
    QObject *m_camera = nullptr;
    double m_reach = 0;
    std::vector<Map> m_binfile, m_symbols;
    std::shared_ptr<SlowPlaceIndex> m_index;

    /** All of them are in a street from the west to the east. 0.001 degrees are 74 m. */
    enum Place {
        Fuel,
        Restaurant,
        Charger,
        Lonely,
        Bridge,
        SameFuel,
        SameRestaurant,
        Left,
        Right,
        Known,
        Unknown,
        Own
    };
    static double east(Place place) {
        switch (place) {
            case Fuel:
                return lng;
            case Restaurant:
                return lng + 0.003;
            case Charger:
                return lng + 0.006;
            case Lonely:
                return lng + 0.009;
            case Bridge:
                return lng + 0.012;
            case SameFuel:
                return lng + 0.015;
            case SameRestaurant:
                return lng + 0.0156; /* 45 m */
            case Left:
                return lng + 0.018;
            case Right:
                return lng + 0.0181;
            case Known:
                return lng + 0.021;
            case Unknown:
                return lng + 0.0212; /* 15 m */
            case Own:
                return lng + 0.024;
        }
        return lng;
    }

    static std::shared_ptr<SlowPlaceIndex> places() {
        auto ret = std::make_shared<SlowPlaceIndex>();
        const auto add = [&](Place place, ItemType item, const char *tag, const QStringList &names,
                             const char *detail) {
            PlaceIndex::Row row;
            row.type = PlaceIndex::Type::Poi;
            row.item = item;
            row.tag = tag;
            row.names = names;
            row.street = "Hafenweg";
            row.town = "Alphastadt";
            row.position = {lat, east(place)};
            const QString text = detail;
            ret->add(std::move(row)).details = {
                {.poi = 0, .key = text.section('=', 0, 0), .value = text.section('=', 1)}};
        };
        add(Fuel, type_poi_fuel, "amenity=fuel", {"Alpha Fuel"}, "opening_hours=Mo-Su 06:00-22:00");
        add(Restaurant, type_poi_restaurant, "amenity=restaurant", {"Alpha Restaurant with a long Name"},
            "opening_hours=Mo-Su 06:00-22:00");
        add(Charger, type_poi_charging_station, "amenity=charging_station", {}, "socket:type2_combo:output=50 kW");
        /* what the map doesn't mean with its restaurant there */
        add(Lonely, type_poi_fuel, "amenity=fuel", {"Lonely"}, "opening_hours=24/7");
        ret->entries.back().row.position.lng += 0.0002;
        add(Lonely, type_poi_restaurant, "amenity=restaurant", {"Another one"}, "opening_hours=24/7");
        add(SameFuel, type_poi_fuel, "amenity=fuel", {"Harbour"}, "opening_hours=Mo 1:00-2:00");
        add(SameRestaurant, type_poi_restaurant, "amenity=restaurant", {"Harbour"}, "opening_hours=Tu 3:00-4:00");
        /* between two symbols, but closer to one of them */
        add(Known, type_poi_charging_station, "amenity=charging_station", {}, "fee=yes");
        ret->entries.back().row.position.lng += 0.00008;
        ret->may_go_on = true;
        return ret;
    }

    void setMaps(const std::vector<Map> &maps) const {
        m_navit->setMaps(MapCollection(maps));
        CoreThread::run([] {}, true);
        QCoreApplication::processEvents();
    }
    /** The symbols, and a package that knows more about them */
    std::vector<Map> withIndex() const {
        std::vector<Map> ret = m_symbols;
        ret.push_back(IndexedPackage::of(m_index, {{{.lat = 48.0, .lng = 11.4}, {.lat = 48.2, .lng = 11.8}}}));
        return ret;
    }

    static QPoint coordinate(Place place, double north = 0) {
        const struct pcoord c = GuiFixture::place(lat + north, east(place));
        return {c.x, c.y};
    }
    QPointF positionOf(QPoint coordinate) const {
        QVariant ret;
        QMetaObject::invokeMethod(m_map, "positionOf", Q_RETURN_ARG(QVariant, ret), QVariant(coordinate));
        return ret.toPointF();
    }
    QVariantMap poiAt(QPointF position) const {
        QVariant ret;
        QMetaObject::invokeMethod(m_map, "poiAt", Q_RETURN_ARG(QVariant, ret), QVariant(position));
        return ret.toMap();
    }
    void showAt(QPoint coordinate) const {
        QVERIFY(QMetaObject::invokeMethod(m_map, "showAt", QVariant(coordinate), QVariant(QPointF(middle))));
        QTRY_VERIFY(QLineF(positionOf(coordinate), middle).length() < 2);
    }
    /** Move the map to a place, and wait for its symbol */
    void show(Place place) const {
        showAt(coordinate(place));
        QTRY_VERIFY_WITH_TIMEOUT(poiAt(middle).value("exact").toBool() || place == Bridge, 20000);
        QTRY_VERIFY(!m_gui.isSettling());
    }
    /** From above, and as large as a symbol needs it */
    void showCloseUp() const {
        m_map->setProperty("followVehicle", false);
        m_map->setProperty("autoZoom", false);
        m_map->setProperty("orientation", 0);
        m_map->setProperty("pitch", 0);
        m_camera->setProperty("zoomLevel", 16);
    }
    void tap(QPointF position) const { QTest::mouseClick(m_gui.window, Qt::LeftButton, {}, position.toPoint()); }

    QString detail() const { return m_place->details().value(0).toMap().value("text").toString(); }
    QStringList destinations() const {
        CoreThread::run([] {}, true);
        QCoreApplication::processEvents();
        return m_route->destinations();
    }

   private slots:
    void initTestCase() {
        QStringList lines{"type=street_2_city label=\"Hafenweg\"", "11.6000 48.1304", "11.6800 48.1304"};
        const auto add = [&](Place place, const char *type, const char *name) {
            const QString label = *name ? QString(" label=\"%1\"").arg(name) : QString();
            lines << QString("type=%1%2").arg(type, label)
                  << QString("%1 %2").arg(east(place), 0, 'f', 5).arg(lat, 0, 'f', 5);
        };
        add(Fuel, "poi_fuel", "Alpha Fuel");
        add(Restaurant, "poi_restaurant", "Alpha Restaurant with a long Name");
        add(Charger, "poi_charging_station", "");
        add(Lonely, "poi_restaurant", "Lonely");
        add(Bridge, "poi_bridge", "");
        add(SameFuel, "poi_fuel", "Harbour");
        add(SameRestaurant, "poi_restaurant", "Harbour");
        add(Left, "poi_charging_station", "");
        add(Right, "poi_fuel", "");
        add(Known, "poi_charging_station", "");
        add(Unknown, "poi_charging_station", "");
        add(Own, "poi_custom0 icon_src=\"nav_destination_bk.svg\"", "My place");

        std::vector<PositionRecord> parked, moving;
        for (int i = 0; i < 20; i++) {
            PositionRecord record;
            record.fix = {
                .coord = {48.0912, 11.501}, .speed = 0, .direction = 0, .valid = true, .timestampSecs = 1718966400 + i};
            parked.push_back(record);
            record.fix.coord.lat += 0.00005 * i;
            record.fix.speed = 55;
            moving.push_back(record);
        }
        m_gui.writeTrack("Parked.nmea", parked);
        m_gui.writeTrack("Moving.nmea", moving);
        m_gui.start([&](QJsonObject &config) {
            QFile file(m_gui.dir.filePath("symbols.txt"));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(lines.join('\n').toUtf8() + '\n');
            QJsonArray maps{
                QJsonObject{{"type", "binfile"}, {"data", "map.bin"}},
                QJsonObject{{"type", "textfile"}, {"data", "symbols.txt"}}};
            config["mapsets"] = QJsonArray{QJsonObject{{"maps", maps}}};
            QJsonArray vehicles;
            for (const char *name : {"Parked", "Moving"}) {
                vehicles.append(QJsonObject{
                    {"name", name},
                    {"enabled", true},
                    {"active", vehicles.isEmpty() ? 1 : 0},
                    {"profilename", "car"},
                    {"source", "file:" + m_gui.dir.filePath(QString(name) + ".nmea")},
                    {"interval", 50},
                });
            }
            config["vehicle"] = vehicles;
            config["driving_restrictions"] = QJsonObject{{"enabled", true}};
        });
        if (QTest::currentTestFailed()) return;
        m_navit = m_gui.navit.get();
        m_layout = m_gui.layout;
        m_sheet = m_gui.findItem("PlaceSheet");
        /* the program doesn't use it without a graphics card */
        QQuickItem *usual = m_gui.findItem("MapView2D");
        QVERIFY(usual && usual->parentItem()->setProperty("source", QUrl("qrc:/NavitGUI/MapViewGpu.qml")));
        QTRY_VERIFY(!m_gui.findItem("MapView2D")); /* it is deleted later */
        m_map = m_gui.findItem("MapViewGpu");
        m_place = m_layout->findChild<PlaceController *>();
        m_route = m_layout->findChild<RouteController *>();
        m_state = m_layout->findChild<DrivingState *>();
        QVERIFY(m_sheet && m_map && m_place && m_route && m_state);
        m_camera = m_map->property("controller").value<QObject *>();
        m_reach = m_map->property("labelController").value<QObject *>()->property("reach").toDouble();
        QVERIFY(m_camera && m_reach > 20);
        const MapCollection maps = m_navit->getMaps();
        QCOMPARE(maps.all().size(), 2u);
        m_symbols.assign(maps.all().begin(), maps.all().end());
    }

    void init() {
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(destinations(), QStringList());
        QVERIFY(QMetaObject::invokeMethod(m_layout, "leavePlace"));
        m_layout->setState("");
        QVERIFY(m_navit->setVehicle("Parked"));
        QTRY_VERIFY(m_navit->getVehicleState().valid && !m_state->isReduced());
        m_index = places();
        setMaps(withIndex());
        showCloseUp();
        QTRY_VERIFY(!m_camera->property("animating").toBool());
    }

    void hitsThePlace_data() {
        QTest::addColumn<Place>("place");
        QTest::addColumn<QPointF>("beside"); /**< From the middle of the symbol, in parts of the reach */
        QTest::addColumn<bool>("hit");
        QTest::newRow("symbol") << Fuel << QPointF() << true;
        QTest::newRow("above") << Fuel << QPointF(0, -0.95) << true;
        QTest::newRow("left") << Fuel << QPointF(-0.95, 0) << true;
        QTest::newRow("diagonal") << Fuel << QPointF(-0.65, 0.65) << true;
        QTest::newRow("name") << Restaurant << QPointF(3, 0) << true;
        QTest::newRow("too far above") << Fuel << QPointF(0, -1.15) << false;
        QTest::newRow("too far left") << Fuel << QPointF(-1.15, 0) << false;
        QTest::newRow("without a name") << Charger << QPointF() << true;
        QTest::newRow("nobody knows what it is") << Bridge << QPointF() << false;
    }
    void hitsThePlace() {
        QFETCH(Place, place);
        QFETCH(QPointF, beside);
        QFETCH(bool, hit);
        show(place);
        if (QTest::currentTestFailed()) return;
        tap(middle + beside * m_reach);
        QCOMPARE(m_sheet->isVisible(), hit);
        /* what a tap on the map has always done */
        QCOMPARE(m_layout->state(), hit ? "" : "mapControlsVisible");
        if (hit) QVERIFY(QLineF(m_place->coordinate(), coordinate(place)).length() < 3);
        QCOMPARE(m_gui.findItem("MapPin")->isVisible(), hit);
        if (!hit) return;
        /* and with the card it closes that */
        QTRY_VERIFY(!m_gui.isSettling());
        const QPointF empty = positionOf(coordinate(place)) + QPointF(0, -1.5 * m_reach);
        tap(empty);
        QVERIFY(!m_sheet->isVisible());
    }

    /** The item that a tap means is the pin of its kind */
    void symbolsArePins() {
        show(Fuel);
        if (QTest::currentTestFailed()) return;
        const PlaceIcons &icons = PlaceIcons::instance();
        const std::optional<PlacePin> pin = icons.pin(type_poi_fuel, icons.colors(*m_navit->getCurrentLayout()));
        QVERIFY(pin && !pin->picture.isEmpty());
        const auto image = [&]() -> QQuickItem * {
            QList<QQuickItem *> items{m_map};
            while (!items.isEmpty()) {
                QQuickItem *item = items.takeLast();
                if (item->property("source").toUrl() == QUrl(pin->url())) return item;
                items += item->childItems();
            }
            return nullptr;
        };
        QTRY_VERIFY(image());
        QTRY_COMPARE(image()->implicitWidth(), 24);
        QVERIFY(QLineF(image()->mapToItem(m_map, {12, 12}), positionOf(coordinate(Fuel))).length() < 2);
    }

    /** The map itself says which picture its own places have. The card shows it, too, from the map and from the list.
     */
    void ownSymbols() {
        const auto is_own = [](const QUrl &icon) {
            return icon.toLocalFile().endsWith("/icons/nav_destination_bk.svg");
        };
        show(Own);
        if (QTest::currentTestFailed()) return;
        tap(middle);
        QVERIFY(m_sheet->isVisible());
        QCOMPARE(m_place->title(), "My place");
        QVERIFY2(is_own(m_place->icon()), qPrintable(m_place->icon().toString()));
        QVERIFY(QMetaObject::invokeMethod(m_layout, "leavePlace"));
        QVERIFY(m_place->icon().isEmpty());

        setMaps(m_symbols);
        NavitPOIModel *pois = m_layout->findChild<SearchController *>()->pois();
        pois->search("poi_custom0", "", 100'000);
        QTRY_COMPARE(pois->rowCount(), 1);
        QVERIFY(is_own(pois->index(0, 0).data(NavitPOIModel::IconRole).toUrl()));
        pois->viewOnMap(0);
        QVERIFY(m_sheet->isVisible());
        QCOMPARE(m_place->title(), "My place");
        QVERIFY2(is_own(m_place->icon()), qPrintable(m_place->icon().toString()));
        pois->reset();
    }

    void showsWhatTheIndexKnows() {
        m_index->may_go_on = false;
        show(Fuel);
        if (QTest::currentTestFailed()) return;
        tap(middle);
        /* at once, the rest follows */
        QVERIFY(m_sheet->isVisible());
        QCOMPARE(m_place->title(), "Alpha Fuel");
        QVERIFY(!m_place->kind().isEmpty());
        QVERIFY(m_place->details().isEmpty());
        m_gui.window->grabWindow();
        const double height = m_sheet->height();
        m_index->may_go_on = true;
        QTRY_COMPARE(detail(), hours);
        QCOMPARE(m_place->where(), "Near Hafenweg, Alphastadt");
        QCOMPARE(m_place->label(), "Alpha Fuel, Near Hafenweg, Alphastadt");
        m_gui.window->grabWindow();
        QCOMPARE(m_sheet->height(), height);

        QVERIFY(QMetaObject::invokeMethod(m_layout, "leavePlace"));
        show(Charger);
        if (QTest::currentTestFailed()) return;
        tap(middle);
        QTRY_COMPARE(m_place->summary(), "CCS 50 kW");
        QCOMPARE(m_place->title(), "Charging station");
    }

    /** One name for two places that aren't the same */
    void sameNameTwice() {
        for (const auto &[place, kind, text] :
             {std::tuple(SameFuel, "Petrol station", "Mo 01:00-02:00"),
              std::tuple(SameRestaurant, "Restaurant", "Tu 03:00-04:00")}) {
            show(place);
            if (QTest::currentTestFailed()) return;
            tap(middle);
            QTRY_VERIFY(!detail().isEmpty());
            QCOMPARE(m_place->title(), "Harbour");
            QCOMPARE(m_place->kind(), kind);
            const QString number = text;
            QVERIFY2(detail().startsWith(number.left(2)), qPrintable(detail()));
            QVERIFY(QMetaObject::invokeMethod(m_layout, "leavePlace"));
        }
    }

    /** The finger is on both of them */
    void twoCloseTogether() {
        show(Left);
        if (QTest::currentTestFailed()) return;
        const QPointF left = positionOf(coordinate(Left)), right = positionOf(coordinate(Right));
        QTRY_VERIFY(poiAt(right).value("exact").toBool());
        const double distance = QLineF(left, right).length();
        QVERIFY2(distance < 2 * m_reach, qPrintable(QString::number(distance)));
        const QPointF between = (left + right) / 2;
        for (const auto &[place, side] : {std::pair(Left, -4), std::pair(Right, 4)}) {
            tap(between + QPointF(side, 0));
            QVERIFY(m_sheet->isVisible());
            QVERIFY(QLineF(m_place->coordinate(), coordinate(place)).length() < 3);
            QVERIFY(QMetaObject::invokeMethod(m_layout, "leavePlace"));
            m_layout->setState("");
            show(Left);
        }
    }

    void withoutAMatch_data() {
        QTest::addColumn<bool>("package");
        QTest::newRow("another place in the index") << true;
        QTest::newRow("no index") << false;
    }
    /** Only what the map itself knows, and never something of another place */
    void withoutAMatch() {
        QFETCH(bool, package);
        if (!package) setMaps(m_symbols);
        show(Lonely);
        if (QTest::currentTestFailed()) return;
        tap(middle);
        QTRY_VERIFY(!m_place->isSearching());
        QCOMPARE(m_place->title(), "Lonely");
        QCOMPARE(m_place->kind(), "Restaurant");
        QVERIFY2(m_place->where().startsWith("Near Hafenweg"), qPrintable(m_place->where()));
        QVERIFY2(m_place->label().startsWith("Lonely, "), qPrintable(m_place->label()));
        QTest::qWait(50);
        QVERIFY(m_place->details().isEmpty());
    }

    /** What the index has belongs to the one beside it */
    void onlyOneIsInTheIndex() {
        m_camera->setProperty("zoomLevel", 18);
        for (const Place place : {Known, Unknown}) {
            show(place);
            if (QTest::currentTestFailed()) return;
            tap(middle);
            QTRY_VERIFY(!m_place->isSearching());
            QCOMPARE(m_place->title(), "Charging station");
            QVERIFY(QLineF(m_place->coordinate(), coordinate(place)).length() < 3);
            QCOMPARE(m_place->summary(), place == Known ? "Fee" : "");
            QVERIFY(QMetaObject::invokeMethod(m_layout, "leavePlace"));
        }
    }

    /** A driver waits for the last one, so the address isn't searched after the details */
    void searchesTheAddressAtOnce() {
        class BusyIndex : public SlowPlaceIndex {
           public:
            mutable std::atomic<bool> has_asked_for_address = false;
            Rows nearest(const Nearest &query, const SearchStop &stop) const override {
                while (query.restricted && !may_go_on && !stop.isDue())
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                return SlowPlaceIndex::nearest(query, stop);
            }
            Rows streetsAround(const GeoCoord &center, double distance, const SearchStop &stop) const override {
                has_asked_for_address = true;
                return SlowPlaceIndex::streetsAround(center, distance, stop);
            }
        };
        const auto index = std::make_shared<BusyIndex>();
        index->entries = places()->entries;
        m_index = index;
        setMaps(withIndex());
        for (const Place place : {Lonely, Fuel}) {
            index->may_go_on = false;
            index->has_asked_for_address = false;
            show(place);
            if (QTest::currentTestFailed()) return;
            tap(middle);
            QTRY_VERIFY(index->has_asked_for_address);
            QTest::qWait(100);
            /* the index may still know a better one */
            QVERIFY(m_place->isSearching());
            QCOMPARE(m_place->where(), "");
            index->may_go_on = true;
            QTRY_VERIFY(!m_place->isSearching());
            QVERIFY2(m_place->where().startsWith("Near Hafenweg"), qPrintable(m_place->where()));
            if (place == Fuel) QTRY_COMPARE(detail(), hours);
            QVERIFY(QMetaObject::invokeMethod(m_layout, "leavePlace"));
        }
    }

    void turnedAndTilted() {
        m_map->setProperty("pitch", 50);
        m_map->setProperty("orientation", 120);
        QTRY_VERIFY(m_map->property("pitch").toDouble() > 40 && !m_camera->property("animating").toBool());
        show(Fuel);
        if (QTest::currentTestFailed()) return;
        tap(middle + QPointF(0, -0.9 * m_reach));
        QCOMPARE(m_place->title(), "Alpha Fuel");
        QTRY_COMPARE(detail(), hours);
    }

    /** The driver has aimed at what was there when the finger came down */
    void theMapMoves() {
        show(Fuel);
        if (QTest::currentTestFailed()) return;
        QTest::mousePress(m_gui.window, Qt::LeftButton, {}, middle);
        showAt(coordinate(Fuel, 0.0005));
        QVERIFY(poiAt(middle).isEmpty());
        QTest::mouseRelease(m_gui.window, Qt::LeftButton, {}, middle);
        QCOMPARE(m_place->title(), "Alpha Fuel");

        QVERIFY(QMetaObject::invokeMethod(m_layout, "leavePlace"));
        QTRY_VERIFY(!m_gui.isSettling());
        showAt(coordinate(Fuel, 0.0005));
        QTest::mousePress(m_gui.window, Qt::LeftButton, {}, middle);
        show(Fuel);
        QTest::mouseRelease(m_gui.window, Qt::LeftButton, {}, middle);
        QVERIFY(!m_sheet->isVisible());
    }

    void theMapIsRemoved() {
        show(Fuel);
        if (QTest::currentTestFailed()) return;
        tap(middle);
        QTRY_COMPARE(detail(), hours);
        const QString label = m_place->label();
        setMaps({});
        QTest::qWait(50);
        QVERIFY(m_sheet->isVisible());
        QCOMPARE(m_place->label(), label);
        QCOMPARE(detail(), hours);

        /* in the moment when it is asked */
        QVERIFY(QMetaObject::invokeMethod(m_layout, "leavePlace"));
        /* a tap would still find the symbol of the old map otherwise, and miss it when it isn't there any more */
        QTRY_VERIFY(poiAt(middle).isEmpty());
        setMaps(withIndex());
        m_index->may_go_on = false;
        show(Fuel);
        if (QTest::currentTestFailed()) return;
        tap(middle);
        QTRY_VERIFY(m_index->waiting > 0);
        setMaps({});
        QTRY_VERIFY(!m_place->isSearching());
        QCOMPARE(m_place->title(), "Alpha Fuel");
        QVERIFY(m_place->details().isEmpty());
        QVERIFY(m_sheet->isVisible());
    }

    /** There is no card to read, but the route. The trip isn't lost. */
    void whileDriving() {
        const QStringList trip{"Market", "Zoo"};
        const auto waypoint = [](const char *name, double north) {
            const struct pcoord c = GuiFixture::place(north, 11.501);
            return RouteWaypoint{{c.x, c.y}, c.pro, name};
        };
        m_navit->setDestinations({waypoint("Market", 48.11), waypoint("Zoo", 48.12)});
        m_navit->startTrip();
        QTRY_COMPARE(destinations(), trip);
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        m_gui.clickSettled([&] { return m_gui.findButton("Close"); }, "Close");
        QTRY_COMPARE(m_layout->state(), "");
        QVERIFY(m_navit->setVehicle("Moving"));
        QTRY_VERIFY(m_state->isReduced());
        showCloseUp();
        show(Fuel);
        if (QTest::currentTestFailed()) return;
        const auto count_recents = [&] { return m_navit->getBookmarks().recents().size(); };
        const qsizetype recents = count_recents();
        tap(middle);
        QTRY_COMPARE(destinations(), QStringList{"Alpha Fuel, Near Hafenweg, Alphastadt"});
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QVERIFY(!m_sheet->isVisible());
        m_gui.clickSettled([&] { return m_gui.findButton("Cancel"); }, "Cancel");
        QTRY_COMPARE(destinations(), trip);
        QCOMPARE(m_layout->state(), "");
        QVERIFY(m_route->isStarted());
        /* it can have been a mistake */
        QCOMPARE(count_recents(), recents);

        /* its other buttons are there after it was held, for example for another stop */
        showCloseUp();
        show(Fuel);
        if (QTest::currentTestFailed()) return;
        QTest::mousePress(m_gui.window, Qt::LeftButton, {}, middle);
        showAt(coordinate(Fuel, 0.0005)); /* it moves while the finger is held */
        QTRY_VERIFY(m_sheet->isVisible());
        QTest::mouseRelease(m_gui.window, Qt::LeftButton, {}, middle);
        QCOMPARE(m_place->title(), "Alpha Fuel");
        QVERIFY(m_gui.findButton("Add stop"));
        QCOMPARE(destinations(), trip);
    }

    void cleanupTestCase() {
        QCOMPARE(m_gui.warnings, QStringList());
        m_symbols.clear();
        m_index.reset();
        m_gui.stop();
    }
};

int main(int argc, char **argv) {
    GuiFixture::prepareEnvironment();
    QGuiApplication app(argc, argv);
    GuiFixture::prepareApplication(app);
    TestMapSymbols test;
    return QTest::qExec(&test, argc, argv);
}

#include "testMapSymbols.moc"
