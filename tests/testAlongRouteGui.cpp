#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonObject>

#include <atomic>
#include <memory>
#include <thread>
#include <vector>

#include "core/core_thread.h"
#include "core/router.h"
#include "graphics/gui/drivingstate.h"
#include "graphics/gui/navithelper.h"
#include "graphics/gui/placecontroller.h"
#include "graphics/gui/routecontroller.h"
#include "graphics/gui/searchcontroller.h"
#include "graphics/gui/stopsuggestion.h"
#include "gui_fixture.h"
#include "indexed_package.h"
#include "sanitizers.h"

/** The search along the route as somebody uses it: a route, petrol stations, a tap, and the stop is part of the route
 */
class TestAlongRouteGui : public QObject {
    Q_OBJECT

    GuiFixture m_gui;
    Navit *m_navit = nullptr;
    QQuickItem *m_layout = nullptr, *m_drawer = nullptr;
    NavitAlongModel *m_along = nullptr;
    NavitPOIModel *m_pois = nullptr;
    std::shared_ptr<MemoryPlaceIndex> m_index;

    /** Between the two villages of GuiFixture::addRoads(), and one that is nearer to the vehicle but behind it */
    static std::shared_ptr<MemoryPlaceIndex> places() {
        auto ret = std::make_shared<MemoryPlaceIndex>();
        const auto add = [&](const char *tag, const char *name, double lat, double lng) {
            PlaceIndex::Row row;
            row.type = PlaceIndex::Type::Poi;
            row.tag = tag;
            row.names = {name};
            row.street = "Valley Road";
            row.town = "Alphastadt";
            row.position = {.lat = lat, .lng = lng};
            ret->add(std::move(row));
        };
        add("amenity=fuel", "First Fuels", 51.5002, 2.02);
        add("amenity=fuel", "Second Fuels", 51.4998, 2.05);
        add("amenity=fuel", "Last Fuels", 51.5002, 2.095);
        add("amenity=fuel", "Farm Fuels", 51.519, 2.1002);
        add("amenity=fuel", "Far Fuels", 51.56, 2.05);
        add("shop=supermarket", "Harbour Market", 51.5002, 2.08);
        add("amenity=restaurant", "Valley Kitchen", 51.5002, 2.03);
        add("amenity=cafe", "Hill Rooms", 51.5002, 2.07);
        return ret;
    }
    void setIndex(std::shared_ptr<MemoryPlaceIndex> index) {
        m_index = std::move(index);
        std::vector<Map> maps;
        const MapCollection now = m_navit->getMaps();
        for (const Map &map : now.all()) {
            if (!map.package()) maps.push_back(map);
        }
        maps.push_back(IndexedPackage::of(m_index, {{{.lat = 51.4, .lng = 1.9}, {.lat = 51.6, .lng = 2.2}}}));
        m_navit->setMaps(MapCollection(std::move(maps)));
        QTRY_VERIFY(m_drawer->findChild<SearchController *>()->results()->isAvailable());
    }

    /** The first part of their names */
    QStringList destinations() const {
        QStringList ret;
        CoreThread::run(
            [&] {
                for (const RouteWaypoint &stop : m_navit->get_route()->destinations())
                    ret += stop.description.section(',', 0, 0);
            },
            true);
        return ret;
    }
    std::shared_ptr<const RouteResult> route() const {
        std::shared_ptr<const RouteResult> ret;
        CoreThread::run([&] { ret = m_navit->get_route()->result(); }, true);
        return ret;
    }
    void goTo(double lng, const char *name = "East Village") {
        struct pcoord end = GuiFixture::place(51.5, lng);
        m_navit->set_destination(&end, name, 1);
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QTRY_VERIFY(m_along->isAvailable());
    }
    /** The look at the route with one more stop has begun, and the list or the card is closed */
    void waitForRoute(std::size_t stops) {
        QTRY_COMPARE(route()->waypoints.size(), stops);
        QTRY_COMPARE(route()->status, RouteStatus::Done);
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QTRY_VERIFY(!m_gui.findItem("PlaceSheet")->isVisible() && !m_drawer->isVisible());
        QTRY_VERIFY(m_along->isAvailable());
    }
    void startTrip() {
        QVERIFY(QMetaObject::invokeMethod(m_gui.findItem("RoutePreview"), "started"));
        QTRY_COMPARE(m_layout->state(), "");
    }
    /** All petrol stations, like after a tap on the button for them */
    void openFuel() {
        m_layout->setState("searchDrawerOpen");
        QVERIFY(QMetaObject::invokeMethod(m_drawer, "openNearby", QVariant("fuel")));
        QCOMPARE(m_drawer->state(), "poiView");
    }

    QQuickItem *findRow(const QString &name) const {
        for (QQuickItem *row : GuiFixture::findItems(m_drawer, "PlaceRow")) {
            if (row->isVisible() && row->property("name").toString() == name) return row;
        }
        return nullptr;
    }
    QStringList rows() const {
        QMap<double, QString> ret;
        const QRectF drawer = GuiFixture::rect(m_drawer);
        for (const QQuickItem *row : GuiFixture::findItems(m_drawer, "PlaceRow")) {
            const QRectF rect = GuiFixture::rect(row);
            if (row->isVisible() && (rect & drawer).height() > rect.height() / 2)
                ret[rect.top()] = row->property("name").toString();
        }
        return ret.values();
    }
    /** All of the list, also what isn't on the screen */
    QStringList names() const {
        QStringList ret;
        for (int row = 0; row < m_along->rowCount(); row++) ret += value(row, NavitAlongModel::NameRole).toString();
        return ret;
    }
    QQuickItem *alongSwitch() const { return shown("alongRoute"); }
    QQuickItem *shown(const char *name) const {
        for (QQuickItem *item : m_layout->findChildren<QQuickItem *>(name)) {
            if (item->isVisible()) return item;
        }
        return nullptr;
    }
    QQuickItem *findText(const QString &text) const {
        for (QQuickItem *item : GuiFixture::findItems(m_layout, "QQuickText")) {
            if (item->isVisible() && item->property("text").toString() == text) return item;
        }
        return nullptr;
    }
    void clickRow(const char *name) {
        m_gui.clickSettled([&] { return findRow(name); }, name);
    }
    /** The button at the end of the row */
    void clickPlus(const char *name) {
        m_gui.clickSettled(
            [&] {
                const auto areas =
                    findRow(name) ? GuiFixture::findItems(findRow(name), "QQuickMouseArea") : QList<QQuickItem *>();
                return areas.size() > 1 && areas.last()->isVisible() ? areas.last() : nullptr;
            },
            name);
    }
    void clickButton(const char *name) {
        m_gui.clickSettled([&] { return m_gui.findButton(name); }, name);
    }
    void clickSwitch() {
        m_gui.clickSettled([&] { return alongSwitch(); }, "alongRoute");
    }
    QVariant value(int row, int role) const { return m_along->data(m_along->index(row), role); }
    bool areDetoursKnown() const {
        for (int row = 0; row < m_along->rowCount(); row++) {
            if (value(row, NavitAlongModel::SecondsRole).toInt() < 0) return false;
        }
        return m_along->isComplete() && m_along->rowCount() > 0;
    }

   private slots:
    void initTestCase() {
        std::vector<PositionRecord> records;
        for (int i = 0; i < 20; i++) {
            PositionRecord record;
            record.fix = {
                .coord = {51.5, 1.991 + 0.00005 * i},
                .speed = 55,
                .direction = 90,
                .valid = true,
                .timestampSecs = 1718966400 + i};
            records.push_back(record);
        }
        m_gui.writeTrack("moving.nmea", records);
        m_gui.start([this](QJsonObject &config) {
            config["vehicle"] = QJsonArray();
            m_gui.addRoads(config);
            QFile farm(m_gui.dir.filePath("farm.txt"));
            QVERIFY(farm.open(QIODevice::WriteOnly));
            farm.write("type=street_4_land label=\"Farm Road\"\n2.1000 51.5000\n2.1000 51.5200\n");
            QJsonObject mapset = config["mapsets"].toArray()[0].toObject();
            QJsonArray maps = mapset["maps"].toArray();
            maps.append(QJsonObject{{"type", "textfile"}, {"data", "farm.txt"}});
            mapset["maps"] = maps;
            config["mapsets"] = QJsonArray{mapset};
            QJsonArray vehicles = config["vehicle"].toArray();
            vehicles.append(QJsonObject{
                {"name", "Moving"},
                {"enabled", true},
                {"profilename", "car"},
                {"source", "file:" + m_gui.dir.filePath("moving.nmea")},
                {"interval", 50},
                {"follow", 1}});
            config["vehicle"] = vehicles;
            config["driving_restrictions"] = QJsonObject{{"enabled", true}};
            m_gui.addSearchWords();
        });
        if (QTest::currentTestFailed()) return;
        m_navit = m_gui.navit.get();
        m_layout = m_gui.layout;
        m_drawer = m_gui.findItem("SearchDrawer");
        auto *controller = m_drawer->findChild<SearchController *>();
        m_along = controller->along();
        m_pois = controller->pois();
    }

    void init() {
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(m_gui.destinationCount(), 0);
        QVERIFY(m_navit->setVehicle("Village"));
        QTRY_VERIFY(!m_layout->findChild<DrivingState *>()->isReduced());
        QTRY_VERIFY(std::abs(m_navit->getVehicleState().position.lng - 1.991) < 0.001);
        QVERIFY(QMetaObject::invokeMethod(m_layout, "leavePlace"));
        QVERIFY(QMetaObject::invokeMethod(m_drawer, "close"));
        QVERIFY(QMetaObject::invokeMethod(m_drawer, "forgetAddress"));
        m_layout->setState("");
        QTRY_VERIFY(!m_drawer->isVisible() && !m_along->isAvailable());
        setIndex(places());
    }

    void nothingWithoutARoute() {
        openFuel();
        QTRY_COMPARE(m_pois->rowCount(), 5);
        QTRY_VERIFY(findRow("First Fuels"));
        QVERIFY(!alongSwitch());
        QCOMPARE(m_along->rowCount(), 0);
        QVERIFY(findText("Petrol stations nearby"));
    }

    void addsAStop() {
        goTo(2.109);
        startTrip();
        const auto before = route();
        openFuel();
        QTRY_VERIFY(areDetoursKnown());
        QTRY_COMPARE(
            rows(), QStringList({"First Fuels", "Second Fuels", "Last Fuels", "Farm Fuels"}).mid(0, rows().size()));
        QVERIFY(rows().size() >= 2);
        QVERIFY(findText("Petrol stations"));
        QVERIFY(alongSwitch() && alongSwitch()->property("active").toBool());
        QCOMPARE(m_along->rowCount(), 4);
        QCOMPARE(value(0, NavitAlongModel::NameRole).toString(), "First Fuels");
        QCOMPARE(value(0, NavitAlongModel::DetourRole).toString(), "On the way");
        QCOMPARE(value(0, NavitAlongModel::DistanceRole).toString(), "in 2.0 km");
        /* it is at the end of another road, the vehicle has to come back from there */
        QCOMPARE(value(3, NavitAlongModel::NameRole).toString(), "Farm Fuels");
        QVERIFY(value(3, NavitAlongModel::SecondsRole).toInt() > 120);
        QVERIFY(value(3, NavitAlongModel::DetourRole).toString().startsWith("+"));

        clickPlus("Second Fuels");
        QTRY_COMPARE(destinations(), QStringList({"Second Fuels", "East Village"}));
        waitForRoute(2);
        if (QTest::currentTestFailed()) return;

        /* back to the list with the route that was there before */
        clickButton("Back");
        QTRY_COMPARE(destinations(), QStringList("East Village"));
        QCOMPARE(route(), before);
        QTRY_VERIFY(findRow("First Fuels"));
        QCOMPARE(m_along->rowCount(), 4);

        /* two stops, the second one is chosen first */
        clickPlus("Second Fuels");
        QTRY_COMPARE(destinations().size(), 2);
        waitForRoute(2);
        if (QTest::currentTestFailed()) return;
        QVERIFY(QMetaObject::invokeMethod(m_layout, "forgetResults"));
        openFuel();
        QTRY_VERIFY(areDetoursKnown());
        /* it is a stop already */
        QCOMPARE(names(), QStringList({"First Fuels", "Last Fuels", "Farm Fuels"}));
        clickPlus("First Fuels");
        QTRY_COMPARE(destinations().size(), 3);
        QCOMPARE(destinations().value(0), "First Fuels");
        QCOMPARE(destinations().value(2), "East Village");
    }

    /** The list is open while the vehicle drives. What it has passed disappears, and where it has passed only the best
     * way to a place the time is another one. */
    void followsTheVehicle() {
        goTo(2.109);
        startTrip();
        openFuel();
        QTRY_VERIFY(areDetoursKnown());
        QCOMPARE(names(), QStringList({"First Fuels", "Second Fuels", "Last Fuels", "Farm Fuels"}));
        const auto drive = [&](double lng) {
            const struct pcoord place = GuiFixture::place(51.5, lng);
            NavitHelper::setPosition(*m_navit, place.x, place.y);
        };
        const auto number = route()->number;
        drive(2.01);
        /* the texts are only changed every five seconds */
        QTRY_COMPARE_WITH_TIMEOUT(value(0, NavitAlongModel::DistanceRole).toString(), "in 700 m", 30000 * slower);
        QCOMPARE(names().size(), 4);
        /* the straight way to it is still longer than what the vehicle has driven behind it */
        drive(2.0202);
        QTRY_COMPARE(names(), QStringList({"Second Fuels", "Last Fuels", "Farm Fuels"}));
        drive(2.0953);
        QTRY_COMPARE(names(), QStringList("Farm Fuels"));
        const int before = value(0, NavitAlongModel::SecondsRole).toInt();
        /* it has to turn around now */
        drive(2.104);
        QTRY_VERIFY(m_along->rowCount() == 0 || value(0, NavitAlongModel::SecondsRole).toInt() > before + 10);
        QCOMPARE(route()->number, number);
        QVERIFY(m_navit->setVehicle("Moving"));
    }

    /** The title doesn't tell that one of them is a café */
    void tellsWhatItIs() {
        goTo(2.109);
        m_along->searchCategories({"food"});
        QTRY_COMPARE(names(), QStringList({"Valley Kitchen", "Hill Rooms"}));
        const QString restaurant = value(0, NavitAlongModel::DetailRole).toString(),
                      cafe = value(1, NavitAlongModel::DetailRole).toString();
        QVERIFY2(restaurant.contains("Valley Road") && !restaurant.contains(" · "), qPrintable(restaurant));
        QVERIFY2(cafe.endsWith(" · " + restaurant), qPrintable(cafe));
        m_along->reset();
    }

    void switchesToWhatIsNearby() {
        goTo(2.06, "Middle");
        openFuel();
        QTRY_VERIFY(areDetoursKnown());
        QTRY_VERIFY(findRow("First Fuels"));
        const QStringList along = names();
        clickSwitch();
        QTRY_VERIFY(m_pois->rowCount() == 5 && findText("Petrol stations nearby"));
        QVERIFY(!alongSwitch()->property("active").toBool());
        QCOMPARE(m_along->rowCount(), 0);
        /* the next list is the same kind of list */
        clickButton("md-arrow-back.svg");
        openFuel();
        QTRY_COMPARE(m_pois->rowCount(), 5);
        clickSwitch();
        QTRY_VERIFY(areDetoursKnown());
        QCOMPARE(names(), along);
        QCOMPARE(m_pois->rowCount(), 0);

        /* the route ends, and the list goes on with what is nearby */
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_VERIFY(m_pois->rowCount() == 5 && !alongSwitch());
        QCOMPARE(m_along->rowCount(), 0);
    }

    void searchesForAText() {
        auto *results = m_drawer->findChild<SearchController *>()->results();
        const auto type = [&](const char *text) {
            QVERIFY(QMetaObject::invokeMethod(m_drawer, "open"));
            results->setText(text);
            /* a tap is ignored for a moment if something is added later */
            QTRY_VERIFY(results->searchedText() == text && results->rowCount() > 0 && results->isComplete());
            QTRY_COMPARE(m_drawer->state(), "resultsOpen");
        };
        m_layout->setState("searchDrawerOpen");
        type("harbour market");
        if (QTest::currentTestFailed()) return;
        QVERIFY(!shown("searchAlong"));
        QVERIFY(QMetaObject::invokeMethod(m_drawer, "close"));
        m_layout->setState("");

        goTo(2.109);
        m_layout->setState("searchDrawerOpen");
        type("harbour market");
        if (QTest::currentTestFailed()) return;
        m_gui.clickSettled([&] { return shown("searchAlong"); }, "searchAlong");
        QTRY_VERIFY(areDetoursKnown());
        QTRY_VERIFY(findRow("Harbour Market") && findText("\"harbour market\""));
        QVERIFY(!alongSwitch());
        clickRow("Harbour Market");
        QTRY_VERIFY(m_gui.findItem("PlaceSheet")->isVisible());
        clickButton("md-arrow-back.svg");
        QTRY_VERIFY(findRow("Harbour Market"));
        clickButton("md-arrow-back.svg");
        QTRY_COMPARE(m_drawer->state(), "resultsOpen");
        QTRY_VERIFY(shown("searchAlong"));

        /* a kind of place has its list, which begins with the places along the route */
        type("petrol station");
        if (QTest::currentTestFailed()) return;
        QVERIFY(!shown("searchAlong"));
        m_gui.clickSettled([&] { return shown("category"); }, "category");
        QTRY_VERIFY(areDetoursKnown());
        QTRY_VERIFY(alongSwitch() && findRow("First Fuels"));
    }

    void theCardAddsItWithOneTap() {
        goTo(2.109);
        startTrip();
        const auto open = [&](double lat, double lng, const char *name) {
            const struct pcoord c = GuiFixture::place(lat, lng);
            QVERIFY(QMetaObject::invokeMethod(m_layout, "openPlace", QVariant(QPoint(c.x, c.y)), QVariant(name)));
        };
        auto *suggestion = m_layout->findChild<StopSuggestion *>();
        QVERIFY(suggestion);
        QVERIFY(!suggestion->isActive());
        open(51.519, 2.1002, "Farm Fuels");
        QTRY_VERIFY(suggestion->detour().startsWith('+'));
        QCOMPARE(suggestion->position(), 0);
        const QQuickItem *button = m_gui.findButton("Add stop");
        QVERIFY(button);
        QCOMPARE(button->property("note").toString(), suggestion->detour());
        /* as in the list, and not the straight line */
        QCOMPARE(suggestion->distance(), "in 9.7 km");
        const QQuickItem *kind = m_layout->findChild<QQuickItem *>("kindLine");
        QVERIFY2(
            kind->property("text").toString().contains("in 9.7 km"), qPrintable(kind->property("text").toString()));
        clickButton("Add stop");
        QTRY_COMPARE(destinations(), QStringList({"Farm Fuels", "East Village"}));

        /* somebody who wants another order still can have it */
        waitForRoute(2);
        if (QTest::currentTestFailed()) return;
        open(51.5002, 2.02, "First Fuels");
        QTRY_VERIFY(!suggestion->detour().isEmpty());
        QCOMPARE(suggestion->position(), 0);
        clickButton("More");
        clickButton("Choose the order of the stops");
        clickButton("Later");
        clickButton("Add stop");
        QTRY_COMPARE(destinations(), QStringList({"Farm Fuels", "First Fuels", "East Village"}));
        /* the overview shows where they are, in this order */
        const auto marks = [&] {
            QList<const QQuickItem *> ret;
            for (const QQuickItem *stops : GuiFixture::findItems(m_layout, "RouteStops")) {
                for (const QQuickItem *mark : stops->childItems()) {
                    if (mark->objectName() == "routeStop" && mark->isVisible()) ret << mark;
                }
            }
            return ret;
        };
        QTRY_COMPARE(marks().size(), 3);
        const auto east = [&](int index) { return marks().value(index)->x(); };
        QTRY_VERIFY(east(1) < east(0) && east(0) < east(2));

        /* too far away to be sure, so the user is asked */
        waitForRoute(3);
        if (QTest::currentTestFailed()) return;
        open(51.59, 2.05, "North");
        QTRY_VERIFY(m_gui.findItem("PlaceSheet")->isVisible());
        clickButton("Add stop");
        QTRY_COMPARE(m_gui.findItem("PlaceSheet")->property("choosingStop").toBool(), true);
        QVERIFY(suggestion->detour().isEmpty());
    }

    /** A tap does everything, and there is nothing to type */
    void whileDriving() {
        goTo(2.109);
        startTrip();
        QVERIFY(m_navit->setVehicle("Moving"));
        QTRY_VERIFY(m_along->isReduced());
        openFuel();
        QTRY_VERIFY(areDetoursKnown());
        QTRY_VERIFY(findRow("First Fuels") && alongSwitch());
        for (const QQuickItem *row : GuiFixture::findItems(m_drawer, "PlaceRow")) {
            if (row->isVisible()) QCOMPARE(row->property("buttonIcon").toUrl(), QUrl());
        }
        clickRow("First Fuels");
        QTRY_COMPARE(destinations().value(0), "First Fuels");
        QCOMPARE(destinations().size(), 2);
        QTRY_VERIFY(!m_gui.findItem("PlaceSheet")->isVisible());
    }

    /** Another route, other maps, the end of the route, and all of that while something is searched */
    void changesDuringTheSearch() {
        auto slow = places();
        /* a search that was canceled can still ask when this function has ended */
        static std::atomic<bool> mayGoOn = false;
        static std::atomic<int> asked = 0;
        slow->asked = [] {
            asked++;
            while (!mayGoOn) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        };
        const auto release = qScopeGuard([] { mayGoOn = true; });
        goTo(2.109);
        startTrip();
        setIndex(slow);
        QTRY_VERIFY(m_along->isAvailable());
        openFuel();
        QTRY_VERIFY(asked > 0);
        /* the destination is another one now, the old search ends without a result */
        struct pcoord end = GuiFixture::place(51.5, 2.03);
        m_navit->set_destination(&end, "Near", 1);
        QTRY_COMPARE(destinations(), QStringList("Near"));
        QTRY_COMPARE(route()->waypoints.size(), std::size_t(1));
        QCOMPARE(m_along->rowCount(), 0);
        m_layout->setState("searchDrawerOpen");
        QVERIFY(QMetaObject::invokeMethod(m_drawer, "openNearby", QVariant("fuel")));
        mayGoOn = true;
        QTRY_VERIFY(areDetoursKnown());
        QCOMPARE(value(0, NavitAlongModel::NameRole).toString(), "First Fuels");
        QTRY_VERIFY(m_along->rowCount() >= 1);

        /* the maps are swapped while the next search runs */
        mayGoOn = false;
        asked = 0;
        m_along->searchCategories({"fuel"});
        QTRY_VERIFY(asked > 0);
        m_index = places();
        CoreThread::run([] {}, true);
        std::vector<Map> maps;
        const MapCollection now = m_navit->getMaps();
        for (const Map &map : now.all()) {
            if (!map.package()) maps.push_back(map);
        }
        maps.push_back(IndexedPackage::of(m_index, {{{.lat = 51.4, .lng = 1.9}, {.lat = 51.6, .lng = 2.2}}}));
        m_navit->setMaps(MapCollection(std::move(maps)));
        mayGoOn = true;
        QTRY_VERIFY(areDetoursKnown());

        /* the route ends while it is searched again */
        mayGoOn = false;
        m_along->searchCategories({"fuel"});
        m_navit->set_destination(nullptr, nullptr, 0);
        mayGoOn = true;
        QTRY_VERIFY(!m_along->isAvailable() && !alongSwitch());
        QTRY_COMPARE(m_pois->rowCount(), 5);
    }

    void cleanupTestCase() {
        /* the program ends in the middle of a search */
        if (m_along && !QTest::currentTestFailed()) {
            init();
            goTo(2.109);
            openFuel();
        }
        m_gui.stop();
        QVERIFY2(m_gui.warnings.isEmpty(), qPrintable(m_gui.warnings.join('\n')));
    }
};

int main(int argc, char *argv[]) {
    GuiFixture::prepareEnvironment();
    QGuiApplication app(argc, argv);
    GuiFixture::prepareApplication(app);
    TestAlongRouteGui test;
    return QTest::qExec(&test, argc, argv);
}

#include "testAlongRouteGui.moc"
