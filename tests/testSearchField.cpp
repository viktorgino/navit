/**
 * @file
 * @brief The one search field of the maps with an index, in the whole program
 *
 * What is found for a text is in testPlaceSearch.cpp, and the rows of the results are in testResultsModel.cpp.
 */

#include <QMutex>
#include <QSignalSpy>
#include <algorithm>

#include "core/core_thread.h"
#include "core/router.h"
#include "graphics/gui/drivingstate.h"
#include "graphics/gui/placecontroller.h"
#include "graphics/gui/routecontroller.h"
#include "graphics/gui/searchcontroller.h"
#include "graphics/gui/searchservicefinder.h"
#include "gui_fixture.h"
#include "index_map.h"
#include "test_parts.h"

static QMutex messages_mutex;
static QStringList messages;
static QtMessageHandler last_handler = nullptr;

/** The real search, it only remembers whether the words of the maps can be in the memory */
class ObservedFinder : public SearchServiceFinder {
   public:
    bool has_words = false;

    void search(int number, std::vector<Map> maps, TextRequest request) override {
        has_words = true;
        SearchServiceFinder::search(number, std::move(maps), std::move(request));
    }
    void prepare(std::vector<Map> maps) override {
        has_words = true;
        SearchServiceFinder::prepare(std::move(maps));
    }
    void release() override {
        has_words = false;
        SearchServiceFinder::release();
    }
};

class TestSearchField : public QObject {
    Q_OBJECT

    GuiFixture m_gui;
    Navit *m_navit = nullptr;
    QQuickItem *m_layout = nullptr, *m_drawer = nullptr, *m_field = nullptr;
    NavitResultsModel *m_results = nullptr;
    ObservedFinder *m_finder = nullptr;
    DrivingState *m_state = nullptr;
    PlaceController *m_place = nullptr;
    std::vector<Map> m_binfile; /**< The map of the fixture, it only has the search step by step */

    static Map package(const QString &name = "Sampleland", const GeoCoord &corner = {.lat = 47.6, .lng = 11}) {
        return IndexMap::package(IndexMap::sampleTown(), name, corner, 1);
    }
    void setMaps(std::vector<Map> maps, bool with_binfile = false) {
        if (with_binfile) maps.insert(maps.end(), m_binfile.begin(), m_binfile.end());
        const bool available = std::ranges::any_of(maps, [](const Map &map) { return map.driver().placeIndex(); });
        const bool others = std::ranges::any_of(maps, [](const Map &map) { return !map.driver().placeIndex(); });
        m_navit->setMaps(MapCollection(std::move(maps)));
        QTRY_VERIFY(m_results->isAvailable() == available && m_results->hasOtherMaps() == others);
    }

    NavitPOIModel *pois() const { return m_drawer->findChild<SearchController *>()->pois(); }
    /** The sample town with some more petrol stations, the first of them is 140 m away from it */
    static std::shared_ptr<IndexMap> manyStations(int count = 70) {
        const auto ret = IndexMap::sampleTown();
        for (int i = 1; i <= count; i++) {
            ret->index.add(
                {.type = PlaceIndex::Type::Poi,
                 .tag = "amenity=fuel",
                 .names = i == 1 ? QStringList() : QStringList{QString("Station %1").arg(i)},
                 .street = "Long Road",
                 .town = "Neustadt",
                 .town_id = 1,
                 .position = {.lat = 48.1014 + 0.0001 * i, .lng = 11.5012}});
        }
        return ret;
    }
    /** The list with all places of a category */
    QQuickItem *fullList() const {
        for (QQuickItem *item : GuiFixture::findItems(m_drawer, "GlanceList")) {
            if (item->property("model").value<QObject *>() == pois()) return item;
        }
        return nullptr;
    }
    void openFullList() {
        click([&] { return m_drawer->findChild<QQuickItem *>("category"); }, "category");
        QCOMPARE(m_drawer->state(), "poiView");
        QTRY_VERIFY(pois()->isComplete() && fullList());
    }

    static QRectF rect(const QQuickItem *item) { return GuiFixture::rect(item); }

    QQuickItem *findText(const QString &text) const {
        for (QQuickItem *item : GuiFixture::findItems(m_layout, "QQuickText")) {
            if (item->isVisible() && item->property("text").toString() == text) return item;
        }
        return nullptr;
    }
    QQuickItem *findRow(const QString &name) const {
        for (QQuickItem *row : GuiFixture::findItems(m_drawer, "PlaceRow")) {
            const bool is_shown = row->isVisible() && (rect(row) & rect(m_drawer)).height() > row->height() / 2;
            if (is_shown && row->property("name").toString() == name) return row;
        }
        return nullptr;
    }
    QQuickItem *list() const {
        const QQuickItem *page = m_gui.findItem("SearchResults");
        return page ? GuiFixture::findItems(m_drawer, "GlanceList").last() : nullptr;
    }
    /** The names of the rows that can be seen, from top to bottom */
    QStringList rows() const {
        QMap<double, QString> ret;
        for (const QQuickItem *row : GuiFixture::findItems(m_drawer, "PlaceRow")) {
            const QRectF shown = rect(row) & rect(m_drawer);
            if (row->isVisible() && shown.height() > row->height() / 2)
                ret[rect(row).top()] = row->property("name").toString();
        }
        return ret.values();
    }

    /** Click something as soon as it is there and doesn't move any more */
    template <class Find>
    void click(Find find, const char *name) {
        m_gui.clickSettled(find, name);
    }
    void clickButton(const char *name) {
        click([&] { return m_gui.findButton(name); }, name);
    }
    void clickRow(const char *name) {
        click([&] { return findRow(name); }, name);
    }
    void clickArrow(const char *name) {
        const auto arrow = [&]() -> QQuickItem * {
            QQuickItem *row = findRow(name);
            return row ? GuiFixture::findItems(row, "QQuickMouseArea").last() : nullptr;
        };
        click(arrow, name);
    }

    /* The rows of long functions. Each half has a function of its own, so that they can be in different parts. */
    static void addSecondTaps(int pause) {
        QTest::addColumn<QString>("way");
        QTest::addColumn<int>("pause");
        for (const char *way :
             {"row", "arrow", "card back", "overview back", "driving row", "driving back", "category", "list back",
              "only"})
            QTest::addRow("%s, %d ms", way, pause) << way << pause;
    }
    static void addTrips(bool started) {
        QTest::addColumn<bool>("started");
        QTest::addColumn<QString>("way");
        for (const char *way : {"arrow", "card", "stop", "full list"}) QTest::newRow(way) << started << way;
    }

    /**
     * Tap twice on the same place, like somebody who isn't sure whether the first one has worked. The test is skipped
     * if the computer is so slow that the second one comes when it counts again.
     */
    template <class Find>
    void clickTwice(Find find, const char *name, int pause) {
        QPoint finger;
        QElapsedTimer since_first;
        click(
            [&] {
                since_first.start();
                QQuickItem *item = find();
                if (item) finger = rect(item).center().toPoint();
                return item;
            },
            name);
        QTest::qWait(pause);
        if (since_first.elapsed() >= 390) QSKIP("The second tap would be too late");
        QTest::mouseClick(m_gui.window, Qt::LeftButton, {}, finger);
    }

    QStringList destinations() const { return m_layout->findChild<RouteController *>()->destinations(); }

    /** The buttons on the map: the search and the menu */
    void clickBar(int button) {
        click(
            [&] { return GuiFixture::findItems(m_gui.findItem("MapNavigationBar"), "QQuickMouseArea").value(button); },
            "bar");
    }

    /** Open the search like the user does it */
    void openField() {
        clickBar(0);
        QTRY_COMPARE(m_drawer->x(), 0);
        click([&] { return m_field; }, "field");
        QCOMPARE(m_layout->state(), "searchDrawerSearchActive");
        QTRY_VERIFY(m_field->hasActiveFocus());
    }
    void type(const QByteArray &text) const {
        for (const char c : text) QTest::keyClick(m_gui.window, c);
    }
    /** Type a text and wait for its results */
    void find(const char *text) {
        type(text);
        QTRY_COMPARE(m_results->searchedText(), text);
        QVERIFY(QTest::qWaitFor([&] { return !m_results->isSearching(); }));
        QTRY_COMPARE(m_drawer->width(), m_layout->width());
    }

    void drive() {
        QVERIFY(m_gui.setVehicle("Moving"));
        QTRY_VERIFY(m_state->isReduced());
    }
    /** There is no street here, so that the button can't be used */
    void start() const { QVERIFY(QMetaObject::invokeMethod(m_gui.findItem("RoutePreview"), "started")); }
    void park() {
        QVERIFY(m_gui.setVehicle("Parked"));
        QTRY_VERIFY(m_navit->getVehicleState().valid && m_navit->getVehicleState().speed < 1);
        QTRY_VERIFY(std::abs(m_navit->getVehicleState().position.lat - 48.1012) < 0.001);
        QTRY_VERIFY(!m_state->isReduced());
    }

   private slots:
    void initTestCase() {
        /* the last one is at the end of a drive of 33 km */
        for (const auto &[name, speed, lat] :
             {std::tuple("Parked", 0., 48.1012), {"Moving", 55., 48.1012}, {"Far", 0., 48.4}}) {
            std::vector<PositionRecord> records;
            for (int i = 0; i < 20; i++) {
                PositionRecord record;
                record.fix = {
                    .coord = {lat + (speed > 0 ? 0.00005 * i : 0), 11.503},
                    .speed = speed,
                    .direction = 0,
                    .valid = true,
                    .timestampSecs = 1718966400 + i};
                records.push_back(record);
            }
            m_gui.writeTrack(QString(name) + ".nmea", records);
        }
        m_gui.start([this](QJsonObject &config) {
            QJsonArray vehicles;
            for (const char *name : {"Parked", "Moving", "Far"}) {
                vehicles.append(QJsonObject{
                    {"name", name},
                    {"enabled", true},
                    {"active", vehicles.isEmpty() ? 1 : 0},
                    {"profilename", "car"},
                    {"source", "file:" + m_gui.dir.filePath(QString(name) + ".nmea")},
                    {"interval", 50},
                    {"follow", 1},
                });
            }
            config["vehicle"] = vehicles;
            config["driving_restrictions"] = QJsonObject{{"enabled", true}};
            m_gui.addSearchWords();
        });
        if (QTest::currentTestFailed()) return;
        m_navit = m_gui.navit.get();
        m_layout = m_gui.layout;
        m_drawer = m_gui.findItem("SearchDrawer");
        m_field = GuiFixture::findItems(m_drawer, "TextField").value(0);
        m_results = m_drawer->findChild<SearchController *>()->results();
        m_state = m_layout->findChild<DrivingState *>();
        m_place = m_layout->findChild<PlaceController *>();
        QVERIFY(m_field && m_results && m_state && m_place);
        auto finder = std::make_unique<ObservedFinder>();
        m_finder = finder.get();
        m_results->setFinder(std::move(finder));
        const MapCollection maps = m_navit->getMaps();
        m_binfile.assign(maps.all().begin(), maps.all().end());
        QCOMPARE(m_binfile.size(), std::size_t(1));
        m_navit->getBookmarks().addRecent({"Recent place", {48.1005, 11.5010}});
    }

    void init() {
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(m_gui.destinationCount(), 0);
        park();
        QVERIFY(QMetaObject::invokeMethod(m_layout, "leavePlace"));
        QVERIFY(QMetaObject::invokeMethod(m_drawer, "close"));
        QVERIFY(QMetaObject::invokeMethod(m_drawer, "forgetAddress"));
        m_layout->setState("");
        QTRY_VERIFY(!m_drawer->isVisible() && !m_layout->findChild<QQuickItem *>("overlay")->isVisible());
        /* the last destinations would be results, too */
        BookmarksStore &places = m_navit->getBookmarks();
        while (places.recents().size() > 1) places.removeRecent(0);
        setMaps({package()});
        QCOMPARE(m_results->text(), "");
        CoreThread::run([this] { m_navit->setFollowVehicle(true); }, true);
    }

    /** Everything that somebody does who doesn't find it at once */
    void findsTheWay() {
        openField();
        if (QTest::currentTestFailed()) return;
        /* the start page is still there */
        QCOMPARE(m_drawer->state(), "textOpen");
        QTRY_VERIFY(findRow("Recent place"));
        QVERIFY(m_gui.findItem("SearchStart")->isVisible());

        find("neu");
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_drawer->state(), "resultsOpen");
        QTRY_COMPARE(rows().value(0), "Neustadt");
        QTRY_VERIFY(!m_gui.findItem("SearchStart")->isVisible());
        QCOMPARE(m_results->rowCount(), 14);
        QVERIFY(!findRow("Other maps: search step by step"));
        /* the list isn't at its beginning */
        QTest::qWait(300); /* the page still gets higher */
        QMetaObject::invokeMethod(list(), "positionViewAtEnd");
        const double position = list()->property("contentY").toDouble();
        QVERIFY(position > 0);
        QTRY_VERIFY(findRow("Neudorf 12"));

        clickRow("Neudorf 12");
        QTRY_VERIFY(m_gui.findItem("PlaceSheet")->isVisible());
        QCOMPARE(m_layout->state(), "");
        QVERIFY(!m_field->hasActiveFocus());
        QCOMPARE(m_place->title(), "Neudorf 12");
        QCOMPARE(m_place->kind(), "Village");
        QCOMPARE(m_place->where(), "Sample County");
        QVERIFY(findText("Neudorf 12") && findText("Sample County") && findText(m_place->position()));
        const auto to_geo_place = [this] {
            return to_geo(projection_mg, {m_place->coordinate().x(), m_place->coordinate().y()});
        };
        QVERIFY(std::abs(to_geo_place().lat - 48.1036) < 0.0001);
        QTRY_VERIFY(!m_drawer->isVisible());

        /* back to where the list was */
        clickButton("md-arrow-back.svg");
        QTRY_COMPARE(m_drawer->x(), 0);
        QVERIFY(!m_gui.findItem("PlaceSheet")->isVisible());
        QCOMPARE(m_field->property("text").toString(), "neu");
        QCOMPARE(list()->property("contentY").toDouble(), position);
        QTRY_VERIFY(m_gui.findItem("MapView2D")->property("followVehicle").toBool());

        /* a route from the row */
        QMetaObject::invokeMethod(list(), "positionViewAtBeginning");
        clickArrow("Neustadt");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QCOMPARE(m_gui.destinationCount(), 1);
        QVERIFY(!m_gui.findItem("PlaceSheet")->isVisible());
        QTRY_VERIFY(!m_drawer->isVisible());
        clickButton("Back");
        QTRY_COMPARE(m_drawer->x(), 0);
        QCOMPARE(m_layout->state(), "searchDrawerSearchActive");
        QTRY_COMPARE(m_gui.destinationCount(), 0);
        QCOMPARE(rows().value(0), "Neustadt");

        /* the same from the card */
        clickRow("Neudorf 1");
        clickButton("Navigate");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        clickButton("Back");
        QTRY_COMPARE(m_layout->state(), "searchDrawerSearchActive");
        QTRY_VERIFY(findRow("Neustadt"));
        QTRY_COMPARE(m_gui.destinationCount(), 0);

        /* and to the start page, without a text */
        clickButton("md-arrow-back.svg");
        QTRY_COMPARE(m_layout->state(), "searchDrawerOpen");
        QCOMPARE(m_drawer->state(), "");
        QCOMPARE(m_field->property("text").toString(), "");
        QTRY_VERIFY(findRow("Recent place"));
    }

    /** What was found isn't needed any more, and must not be there the next time */
    void forgetsTheResults_data() {
        QTest::addColumn<QString>("way");
        for (const char *way : {"close", "map", "another place", "menu", "search", "start"}) QTest::newRow(way) << way;
    }
    void forgetsTheResults() {
        QFETCH(QString, way);
        openField();
        if (QTest::currentTestFailed()) return;
        find("neu");
        clickRow("Neudorf 1");
        QTRY_VERIFY(!m_drawer->isVisible());
        QCOMPARE(m_results->text(), "neu");
        QQuickItem *back = m_layout->findChild<QQuickItem *>("placeBack");
        QVERIFY(back && back->isVisible());
        if (way == "close") {
            clickButton("md-close.svg");
            QVERIFY(!m_gui.findItem("PlaceSheet")->isVisible());
        }
        else if (way == "map") {
            QTRY_VERIFY(!m_gui.isSettling());
            QTest::mouseClick(m_gui.window, Qt::LeftButton, {}, {600, 100});
            QTRY_VERIFY(!m_gui.findItem("PlaceSheet")->isVisible());
        }
        else if (way == "another place") {
            const struct pcoord c = GuiFixture::place(48.1, 11.5);
            QVERIFY(QMetaObject::invokeMethod(m_layout, "openPlace", QVariant(QPoint(c.x, c.y)), QVariant("Zoo")));
            QVERIFY(!back->isVisible());
            QCOMPARE(m_place->title(), "");
        }
        else if (way == "menu") {
            clickBar(1);
            QCOMPARE(m_layout->state(), "menuDrawerOpen");
        }
        else if (way == "search") {
            clickBar(0);
            QCOMPARE(m_layout->state(), "searchDrawerOpen");
            QTRY_VERIFY(findRow("Recent place"));
        }
        else {
            clickButton("Navigate");
            QTRY_COMPARE(m_layout->state(), "routeOverview");
            QCOMPARE(m_results->text(), "neu");
            start();
            QCOMPARE(m_layout->state(), "");
            QCOMPARE(m_gui.destinationCount(), 1);
        }
        QCOMPARE(m_results->text(), "");
        QCOMPARE(m_results->rowCount(), 0);
        QCOMPARE(m_drawer->state(), "");
        QCOMPARE(m_layout->property("resultsBehind").toBool(), false);
    }

    void openAndLeaveWithKeys() {
        openField();
        if (QTest::currentTestFailed()) return;
        QQuickItem *clear = m_drawer->findChild<QQuickItem *>("clearButton");
        QVERIFY(clear && !clear->isVisible());
        QTest::keyClick(m_gui.window, Qt::Key_Return); /* there is nothing to open */
        find("neudorf 7");
        QVERIFY(clear->isVisible());
        QTest::keyClick(m_gui.window, Qt::Key_Return);
        QTRY_VERIFY(m_gui.findItem("PlaceSheet")->isVisible());
        QCOMPARE(m_place->title(), "Neudorf 7");
        clickButton("md-arrow-back.svg");
        QTRY_COMPARE(m_drawer->x(), 0);

        click([&] { return clear; }, "clear");
        QCOMPARE(m_field->property("text").toString(), "");
        QVERIFY(m_field->hasActiveFocus());
        QCOMPARE(m_drawer->state(), "textOpen");
        QCOMPARE(m_layout->state(), "searchDrawerSearchActive");
        QTRY_VERIFY(findRow("Recent place") && !findRow("Neudorf 7"));
        /* the letters go on at once, there is nothing to show for the first one */
        type("n");
        QCOMPARE(m_drawer->state(), "textOpen");
        type("e");
        QCOMPARE(m_drawer->state(), "resultsOpen");
        QTRY_COMPARE(m_results->searchedText(), "ne");
        QTRY_VERIFY(findRow("Neustadt"));
        QTest::keyClick(m_gui.window, Qt::Key_Escape);
        QTRY_COMPARE(m_layout->state(), "searchDrawerOpen");
        QCOMPARE(m_results->text(), "");
    }

    /** The rows don't change while a finger is on one of them, but only as long as it is there */
    void looksForAFinger() {
        openField();
        if (QTest::currentTestFailed()) return;
        find("neu");
        QTRY_VERIFY(findRow("Neudorf 1"));
        QTest::qWait(300);
        const QPoint finger = rect(findRow("Neudorf 1")).center().toPoint();
        QTest::mousePress(m_gui.window, Qt::LeftButton, {}, finger);
        QVERIFY(m_results->isHeld());
        /* the results disappear below it */
        for (int i = 0; i < 3; i++) QTest::keyClick(m_gui.window, Qt::Key_Backspace);
        QCOMPARE(m_drawer->state(), "textOpen");
        QTRY_VERIFY(!m_results->isHeld());
        QTest::mouseRelease(m_gui.window, Qt::LeftButton, {}, finger);
        QCOMPARE(m_layout->state(), "searchDrawerSearchActive");
        find("neudorf 7");
        QTRY_VERIFY(findRow("Neudorf 7"));
    }

    /** The title and the second line of the card for each kind of result */
    void describesThePlace_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("title");
        QTest::addColumn<QString>("detail");
        QTest::addColumn<QString>("label");
        QTest::newRow("town") << "neustadt" << "Neustadt" << "Town \u00b7 Sample County" << "Neustadt, Sample County";
        QTest::newRow("street") << "neue strasse" << "Neue Straße" << "Neustadt, Sample County"
                                << "Neue Straße, Neustadt";
        QTest::newRow("house") << "neue strasse 7" << "Neue Straße 7" << "Neustadt, Sample County"
                               << "Neue Straße 7, Neustadt";
        QTest::newRow("shop") << "harbour fuels" << "Harbour Fuels"
                              << "Petrol station \u00b7 Near Neue Straße, Neustadt, Sample County"
                              << "Harbour Fuels, Near Neue Straße, Neustadt";
        QTest::newRow("coordinates") << "48.1003, 11.5012" << "" << "" << "48.10030, 11.50120";
    }
    void describesThePlace() {
        QFETCH(QString, text);
        openField();
        if (QTest::currentTestFailed()) return;
        find(text.toUtf8());
        QTest::keyClick(m_gui.window, Qt::Key_Return);
        if (QTest::currentDataTag() == QByteArray("street")) clickButton("Middle of the street");
        QTRY_VERIFY(m_gui.findItem("PlaceSheet")->isVisible());
        QTEST(m_place->title(), "title");
        QStringList detail{m_place->kind(), m_place->where()};
        detail.removeAll(QString());
        QTEST(detail.join(" \u00b7 "), "detail");
        QTRY_VERIFY(!m_place->isSearching());
        QTEST(m_place->label(), "label");
    }

    /** The closest ones around the town, below a title that isn't a row */
    void findsACategory() {
        openField();
        if (QTest::currentTestFailed()) return;
        find("petrol station near neustadt");
        QTRY_COMPARE(rows(), (QStringList{"Harbour Fuels", "Mill Garage"}));
        QVERIFY(findText("Petrol stations near Neustadt"));
        QCOMPARE(findRow("Harbour Fuels")->property("distance").toString(), "130 m");
        /* nothing was corrected */
        QVERIFY(!m_gui.findButton("Only \"petrol station near neustadt\""));
    }

    /** From the title to the list of all, to a card, and all of the way back */
    void listsAllPlacesOfACategory() {
        setMaps({IndexMap::package(manyStations(), "Sampleland", {.lat = 47.6, .lng = 11}, 1)}, true);
        openField();
        if (QTest::currentTestFailed()) return;
        find("petrol station near neustadt");
        QTRY_VERIFY(findRow("Harbour Fuels"));
        QTest::qWait(300);
        QMetaObject::invokeMethod(list(), "positionViewAtEnd");
        const double position = list()->property("contentY").toDouble();
        QVERIFY(position > 0);
        QCOMPARE(m_results->rowCount(), 20);

        openFullList();
        if (QTest::currentTestFailed()) return;
        QVERIFY(!m_field->hasActiveFocus());
        QTRY_COMPARE(m_drawer->width(), m_layout->width());
        QTRY_VERIFY(findText("Petrol stations near Neustadt"));
        QCOMPARE(pois()->rowCount(), 50);
        QTRY_COMPARE(rows().value(0), "Harbour Fuels");
        const QQuickItem *row = findRow("Harbour Fuels");
        QCOMPARE(row->property("distance").toString(), "130 m");
        QCOMPARE(row->property("detail").toString(), "Near Neue Stra\u00dfe, Neustadt");
        /* the one without a name */
        QCOMPARE(pois()->data(pois()->index(1), NavitPOIModel::NameRole).toString(), "Petrol station");
        QCOMPARE(pois()->data(pois()->index(1), NavitPOIModel::DetailRole).toString(), "Near Long Road, Neustadt");
        /* there are more of them */
        QTest::qWait(300);
        QMetaObject::invokeMethod(fullList(), "positionViewAtEnd");
        QTRY_COMPARE(pois()->rowCount(), 72);
        QTest::qWait(300);
        const double full_position = fullList()->property("contentY").toDouble();
        const QString name = rows().value(1);
        QVERIFY(full_position > position && name.startsWith("Station"));

        clickRow(qPrintable(name));
        QTRY_VERIFY(m_gui.findItem("PlaceSheet")->isVisible());
        QCOMPARE(m_place->title(), name);
        QCOMPARE(m_place->kind(), "Petrol station");
        QCOMPARE(m_place->where(), "Near Long Road, Neustadt");
        QCOMPARE(m_gui.destinationCount(), 0);
        QTRY_VERIFY(!m_drawer->isVisible());
        clickButton("md-arrow-back.svg");
        QTRY_COMPARE(m_drawer->x(), 0);
        QCOMPARE(m_layout->state(), "searchDrawerSearchActive");
        QTRY_VERIFY(findRow(name));
        QCOMPARE(fullList()->property("contentY").toDouble(), full_position);

        /* the route at once, and back */
        clickArrow(qPrintable(name));
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QCOMPARE(m_gui.destinationCount(), 1);
        QTRY_VERIFY(!m_drawer->isVisible());
        clickButton("Back");
        QTRY_VERIFY(findRow(name));
        QTRY_COMPARE(m_gui.destinationCount(), 0);
        QCOMPARE(fullList()->property("contentY").toDouble(), full_position);

        /* the results are where they were */
        clickButton("md-arrow-back.svg");
        QCOMPARE(m_drawer->state(), "resultsOpen");
        QCOMPARE(m_field->property("text").toString(), "petrol station near neustadt");
        QTRY_VERIFY(!fullList());
        QCOMPARE(list()->property("contentY").toDouble(), position);
        QCOMPARE(m_results->rowCount(), 20);
        clickButton("md-arrow-back.svg");
        QTRY_COMPARE(m_layout->state(), "searchDrawerOpen");
        QCOMPARE(m_results->text(), "");

        /* a "garage" can be two kinds, so each row has to tell it */
        const struct pcoord town = GuiFixture::place(48.1002, 11.5010);
        pois()->searchCategories({"fuel", "car_repair"}, {town.x, town.y});
        QTRY_VERIFY(pois()->isComplete());
        QCOMPARE(
            pois()->data(pois()->index(0), NavitPOIModel::DetailRole).toString(),
            "Petrol station \u00b7 Near Neue Stra\u00dfe, Neustadt");
        pois()->reset();
    }

    /** The heading of a text without a place, also after the vehicle has started */
    void listsPlacesAroundTheVehicle() {
        setMaps({IndexMap::package(manyStations(20), "Sampleland", {.lat = 47.6, .lng = 11}, 1)});
        openField();
        if (QTest::currentTestFailed()) return;
        find("petrol station");
        QTRY_VERIFY(findText("Petrol stations nearby"));
        openFullList();
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY(findText("Petrol stations nearby") && findRow("Harbour Fuels"));
        QCOMPARE(pois()->rowCount(), 22);
        QCOMPARE(pois()->data(pois()->index(0), NavitPOIModel::MetersRole).toInt() < 200, true);
        drive();
        QTRY_VERIFY(m_drawer->width() < m_layout->width() * 0.6);
        /* the next ones are already there, below the end of the list */
        const auto count_shown = [&] {
            return std::ranges::count_if(GuiFixture::findItems(m_drawer, "PlaceRow"), [&](const QQuickItem *row) {
                return row->isVisible() && (rect(row) & rect(fullList())).height() > 1;
            });
        };
        QTRY_VERIFY(count_shown() > 0 && count_shown() <= 6);
        QVERIFY(findText("More when parked"));
        for (const QQuickItem *row : GuiFixture::findItems(m_drawer, "PlaceRow")) {
            if (row->isVisible()) QCOMPARE(row->property("buttonIcon").toUrl(), QUrl());
        }
        clickRow("Harbour Fuels");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QCOMPARE(m_gui.destinationCount(), 1);
        QVERIFY(!m_gui.findItem("PlaceSheet")->isVisible());
        clickButton("Back");
        QTRY_VERIFY(findRow("Harbour Fuels"));
        QTRY_COMPARE(m_gui.destinationCount(), 0);
        /* the title of the results isn't a button for a driver */
        clickButton("md-arrow-back.svg");
        QTRY_VERIFY(findText("Petrol stations nearby") && !fullList());
        QTRY_VERIFY(!m_gui.isSettling());
        QTest::qWait(300);
        m_gui.click(m_drawer->findChild<QQuickItem *>("category"));
        QCOMPARE(m_layout->state(), "searchDrawerSearchActive"); /* nor does it close the drawer */
        QCOMPARE(m_drawer->state(), "resultsOpen");
        QVERIFY(!findText("Show all"));
    }

    /** Somebody types, drives 33 km and opens the list then */
    void listsPlacesWhereTheVehicleIsNow() {
        const auto map = manyStations(5);
        for (const auto &[name, lat] : {std::pair("North Fuels", 48.401), {"North Garage", 48.403}})
            map->index.add(
                {.type = PlaceIndex::Type::Poi,
                 .tag = "amenity=fuel",
                 .names = {name},
                 .position = {.lat = lat, .lng = 11.503}});
        setMaps({IndexMap::package(map, "Sampleland", {.lat = 47.6, .lng = 11}, 1)});
        openField();
        if (QTest::currentTestFailed()) return;
        find("petrol station");
        QTRY_VERIFY(findRow("Harbour Fuels"));
        const auto distances = [](const QAbstractItemModel &model, int name, int distance) {
            QMap<QString, QString> ret;
            for (int i = 0; i < model.rowCount(); i++)
                ret[model.index(i, 0).data(name).toString()] = model.index(i, 0).data(distance).toString();
            return ret;
        };
        QVERIFY(m_gui.setVehicle("Far"));
        QTRY_VERIFY(m_navit->getVehicleState().position.lat > 48.3);
        openFullList();
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY(findRow("North Fuels"));
        QCOMPARE(rows().mid(0, 2), (QStringList{"North Fuels", "North Garage"}));
        QCOMPARE(findRow("North Fuels")->property("distance").toString(), "110 m");
        const auto in_list = distances(*pois(), NavitPOIModel::NameRole, NavitPOIModel::DistanceRole);
        clickButton("md-arrow-back.svg");
        QTRY_VERIFY(!fullList() && findRow("North Fuels"));
        QTRY_COMPARE(rows().value(0), "North Fuels");
        const auto in_results = distances(*m_results, NavitResultsModel::NameRole, NavitResultsModel::DistanceRole);
        QCOMPARE(in_results["North Fuels"], "110 m");
        QCOMPARE(in_list["Harbour Fuels"], in_results["Harbour Fuels"]);
        QCOMPARE(m_results->text(), "petrol station");
    }

    /** What was found stays, but there can't be more of it. The results are searched again. */
    void losesThePackageOfTheList() {
        setMaps({IndexMap::package(manyStations(), "Sampleland", {.lat = 47.6, .lng = 11}, 1)});
        openField();
        if (QTest::currentTestFailed()) return;
        find("petrol station near neustadt");
        openFullList();
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY(findRow("Harbour Fuels"));
        setMaps({}, true);
        QCOMPARE(m_drawer->state(), "poiView");
        QMetaObject::invokeMethod(fullList(), "positionViewAtEnd");
        QTest::qWait(300);
        QCOMPARE(pois()->rowCount(), 50);
        const QString name = rows().value(1);
        clickRow(qPrintable(name));
        QTRY_VERIFY(m_gui.findItem("PlaceSheet")->isVisible());
        QCOMPARE(m_place->title(), name);
        clickButton("md-arrow-back.svg");
        QTRY_VERIFY(findRow(name));
        clickButton("md-arrow-back.svg");
        QTRY_VERIFY(findText("Nothing found for \"petrol station near neustadt\""));
        QVERIFY(m_gui.findButton("Search step by step"));
        clickButton("md-arrow-back.svg");
        QTRY_VERIFY(findRow("Recent place"));
    }

    /** A list that isn't empty also tells about the package beside it, below the entries */
    void tellsWhatTheListDoesNotHave() {
        const auto broken = manyStations();
        broken->index.is_broken = true;
        const Map good = IndexMap::package(manyStations(), "Sampleland", {.lat = 47.6, .lng = 11}, 1);
        const Map other = IndexMap::package(broken, "Westland", {.lat = 47.6, .lng = 11}, 1);
        setMaps({good, other});
        openField();
        if (QTest::currentTestFailed()) return;
        find("petrol station near neustadt");
        openFullList();
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY(findRow("Harbour Fuels"));
        QTRY_VERIFY(findText("The map of Westland can't be searched"));
        const QQuickItem *line = findText("The map of Westland can't be searched");
        QTRY_VERIFY(rect(fullList()).bottom() <= rect(line).top());
        QVERIFY(rect(line).bottom() <= rect(m_drawer).bottom());
        /* the whole space is for the entries without it */
        const double height = fullList()->height();
        clickButton("md-arrow-back.svg");
        setMaps({good});
        QTRY_VERIFY(findRow("Harbour Fuels"));
        openFullList();
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY(findRow("Harbour Fuels"));
        QVERIFY(!findText("The map of Westland can't be searched"));
        QTRY_VERIFY(fullList()->height() > height);
    }

    /** The buttons above the recent places work like before with only a binfile map, but a tap opens the card */
    void buttonsHaveTheSameRows() {
        setMaps({}, true);
        clickBar(0);
        QTRY_COMPARE(m_drawer->x(), 0);
        clickButton("gasoline_pump");
        QTRY_VERIFY(findRow("Tankstelle Nord"));
        clickRow("Tankstelle Nord");
        QTRY_VERIFY(m_gui.findItem("PlaceSheet")->isVisible());
        QCOMPARE(m_place->title(), "Tankstelle Nord");
        clickButton("md-arrow-back.svg");
        QTRY_VERIFY(findRow("Tankstelle Nord"));
        QCOMPARE(m_layout->state(), "searchDrawerOpen");
        clickArrow("Tankstelle Nord");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        /* the list is beside the overview of the route now, somebody looks for a stop */
        clickButton("Back");
        QTRY_VERIFY(findRow("Tankstelle Nord"));
        QTRY_COMPARE(m_gui.destinationCount(), 0);
        clickArrow("Tankstelle Nord");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QVERIFY(QMetaObject::invokeMethod(m_gui.findItem("RoutePreview"), "poisRequested"));
        QCOMPARE(m_layout->state(), "routeOverviewPOIs");
        QCOMPARE(m_gui.destinationCount(), 1);
        QTRY_VERIFY(findRow("Tankstelle Nord"));
        QTest::qWait(300); /* the recent places have the same row, until the list covers them */
        clickRow("Tankstelle Nord");
        QTRY_VERIFY(m_gui.findItem("PlaceSheet")->isVisible());
        QCOMPARE(m_layout->state(), "routeOverview");
        clickButton("md-arrow-back.svg");
        QCOMPARE(m_layout->state(), "routeOverviewPOIs");
        QTRY_VERIFY(findRow("Tankstelle Nord"));
        clickRow("Tankstelle Nord");
        m_gui.addStop([this](const char *name) { clickButton(name); });
        QTRY_COMPARE(m_gui.destinationCount(), 2);
        QCOMPARE(m_layout->state(), "routeOverview");
        /* only the stop is taken back */
        clickButton("Back");
        QTRY_COMPARE(m_gui.destinationCount(), 1);
        QCOMPARE(m_layout->state(), "routeOverviewPOIs");
        QTRY_VERIFY(findRow("Tankstelle Nord"));
    }

    /** Somebody looks for a stop beside the overview, but the arrow replaces the trip. That can be taken back. */
    void backToTheListBesideTheOverview_data() {
        QTest::addColumn<bool>("started");
        QTest::newRow("started") << true;
        QTest::newRow("not started") << false;
    }
    void backToTheListBesideTheOverview() {
        QFETCH(bool, started);
        setMaps({package()}, true);
        openField();
        if (QTest::currentTestFailed()) return;
        find("neustadt");
        clickArrow("Neustadt");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QTRY_VERIFY(!m_drawer->isVisible());
        if (started) {
            start();
            QCOMPARE(m_layout->state(), "");
            QVERIFY(QMetaObject::invokeMethod(m_gui.findItem("MenuDrawer"), "routeOverview"));
            QCOMPARE(m_layout->state(), "routeOverview");
        }
        const QStringList before = destinations();
        for (int i = 0; i < 2; i++) {
            if (i == 0) clickButton("md-pin.svg");
            QTRY_COMPARE(m_layout->state(), "routeOverviewPOIs");
            QTRY_VERIFY(findRow("Harbour Fuels"));
            QTest::qWait(300);
            clickArrow("Harbour Fuels");
            QTRY_VERIFY(destinations() != before && destinations().size() == 1);
            QTRY_COMPARE(m_layout->state(), "routeOverview");
            clickButton("Back");
            QTRY_COMPARE(destinations(), before);
            QCOMPARE(m_layout->state(), "routeOverviewPOIs");
            QCOMPARE(m_drawer->state(), "poiView");
            /* the route is still beside the list */
            QVERIFY(!m_gui.findItem("MapView2D")->property("followVehicle").toBool());
        }
        clickButton("md-close.svg");
        QTRY_VERIFY(!m_drawer->isVisible());
        QCOMPARE(m_layout->state(), "routeOverview");
        QCOMPARE(destinations(), before);
        /* the trip goes on, or was never started */
        clickButton(started ? "Close" : "Cancel");
        QTRY_COMPARE(m_gui.destinationCount(), started ? 1 : 0);
        QCOMPARE(m_layout->state(), "");
        QTRY_COMPARE(m_gui.findItem("MapNavigationBar")->state() == "navigationState", started);
        QVERIFY(m_gui.findItem("MapView2D")->property("followVehicle").toBool());
    }

    /** The line above the results tells what was searched, and its button has the text as it was typed */
    void tellsWhatWasCorrected() {
        setMaps({package()}, true);
        openField();
        if (QTest::currentTestFailed()) return;
        find("harbor fuels");
        QTRY_VERIFY(findText("Results for \"harbour fuels\""));
        QTRY_VERIFY(findRow("Harbour Fuels"));
        clickButton("Only \"harbor fuels\"");
        QTRY_VERIFY(findText("Nothing found for \"harbor fuels\""));
        QVERIFY(m_gui.findButton("Search step by step") && !m_gui.findButton("Only \"harbor fuels\""));
        clickButton("Results for \"harbour fuels\"");
        QTRY_VERIFY(findRow("Harbour Fuels"));
        /* the next letter is searched with a correction again */
        clickButton("Only \"harbor fuels\"");
        QTRY_VERIFY(findText("Nothing found for \"harbor fuels\""));
        click([&] { return m_field; }, "field");
        QTest::keyClick(m_gui.window, Qt::Key_End);
        QTest::keyClick(m_gui.window, Qt::Key_Backspace);
        QTRY_COMPARE(m_results->searchedText(), "harbor fuel");
        QTRY_VERIFY(findRow("Harbour Fuels"));

        /* there is nothing that has all words, so there is no button for it */
        click([&] { return m_drawer->findChild<QQuickItem *>("clearButton"); }, "clear");
        find("harbour fuels mill lane");
        QTRY_VERIFY(m_results->correctionTitle().startsWith("Nothing has all of the words. Results for \""));
        QVERIFY(findText(m_results->correctionTitle()));
        QTRY_VERIFY(!m_gui.findButton("Only \"harbour fuels mill lane\""));

        /* a driver can't type, and reads less */
        click([&] { return m_drawer->findChild<QQuickItem *>("clearButton"); }, "clear");
        find("harbor fuels");
        QTRY_VERIFY(m_gui.findButton("Only \"harbor fuels\""));
        drive();
        QVERIFY(findText("Results for \"harbour fuels\""));
        QVERIFY(!m_gui.findButton("Only \"harbor fuels\""));
        /* but nobody should drive with an empty list if there is something */
        park();
        clickButton("Only \"harbor fuels\"");
        QTRY_VERIFY(findText("Nothing found for \"harbor fuels\""));
        drive();
        QVERIFY(!m_gui.findButton("Choose on the map"));
        clickButton("Results for \"harbour fuels\"");
        QTRY_VERIFY(findRow("Harbour Fuels"));
    }

    /** With Enter nobody would see that it was another text, the card doesn't tell it */
    void enterShowsTheCorrectionFirst() {
        openField();
        if (QTest::currentTestFailed()) return;
        type("harbor fuels");
        QTest::keyClick(m_gui.window, Qt::Key_Return);
        QTRY_VERIFY(findText("Results for \"harbour fuels\""));
        QTest::qWait(300);
        QCOMPARE(m_layout->state(), "searchDrawerSearchActive");
        QVERIFY(!m_gui.findItem("PlaceSheet")->isVisible() && findRow("Harbour Fuels"));
        QTest::keyClick(m_gui.window, Qt::Key_Return);
        QTRY_VERIFY(m_gui.findItem("PlaceSheet")->isVisible());
        QCOMPARE(m_place->title(), "Harbour Fuels");
    }

    /** The words of the maps are only in the memory while the drawer is open, however fast somebody is */
    void readsTheWordsAgain() {
        setMaps({package()});
        openField();
        if (QTest::currentTestFailed()) return;
        find("harbor fuels");
        QTRY_VERIFY(findRow("Harbour Fuels"));
        QVERIFY(m_finder->has_words);
        clickRow("Harbour Fuels");
        QTRY_VERIFY(!m_drawer->isVisible());
        QVERIFY(!m_finder->has_words);
        clickButton("md-arrow-back.svg");
        QTRY_VERIFY(findRow("Harbour Fuels"));
        QVERIFY(m_finder->has_words);
        for (int i = 0; i < 20; i++) {
            m_layout->setState(i % 2 ? "searchDrawerSearchActive" : "");
            QTest::qWait(i % 5 * 20);
        }
        QTRY_COMPARE(m_drawer->x(), 0);
        QVERIFY(m_drawer->isVisible() && m_finder->has_words);
        QCOMPARE(m_results->text(), "harbor fuels");
        QTRY_VERIFY(findRow("Harbour Fuels"));
        clickButton("Only \"harbor fuels\"");
        QTRY_COMPARE(m_results->rowCount(), 0);
        clickButton("Results for \"harbour fuels\"");
        QTRY_VERIFY(findRow("Harbour Fuels"));
        /* closed in the moment when the search begins */
        click([&] { return m_drawer->findChild<QQuickItem *>("clearButton"); }, "clear");
        type("mill garag");
        m_layout->setState("");
        QTRY_VERIFY(!m_drawer->isVisible());
        QTest::qWait(200);
        QVERIFY(!m_finder->has_words);
        m_layout->setState("searchDrawerSearchActive");
        QTRY_VERIFY(findRow("Mill Garage"));
    }

    void findsNothing() {
        openField();
        if (QTest::currentTestFailed()) return;
        find("x");
        QTest::qWait(300);
        QCOMPARE(m_drawer->state(), "textOpen");
        QVERIFY(findRow("Recent place"));
        type("yz");
        QTRY_VERIFY(findText("Nothing found for \"xyz\""));
        QTest::keyClick(m_gui.window, Qt::Key_Backspace);
        QTest::keyClick(m_gui.window, Qt::Key_Backspace);
        QTRY_COMPARE(m_results->searchedText(), "x");
        QVERIFY(!findText("Nothing found for \"x\"") && rows().isEmpty());
        type("yz");
        QTRY_VERIFY(findText("Nothing found for \"xyz\""));
        QVERIFY(findText("Searched in: Sampleland"));
        QVERIFY(m_gui.findButton("Search step by step") && !m_gui.findButton("Try again"));
        clickButton("Choose on the map");
        QCOMPARE(m_layout->state(), "");
        QVERIFY(m_gui.findItem("MapHint")->isVisible());
        QCOMPARE(m_results->text(), "");
        QTRY_VERIFY(!m_drawer->isVisible());
        /* like the text says */
        QTest::mouseClick(m_gui.window, Qt::RightButton, {}, {600, 200});
        QTRY_VERIFY(m_gui.findItem("PlaceSheet")->isVisible());
        QVERIFY(!m_gui.findItem("MapHint")->isVisible());
    }

    void tellsWhatCouldNotBeSearched() {
        const auto broken = IndexMap::sampleTown();
        broken->index.is_broken = true;
        const Map other = IndexMap::package(broken, "Westland", {.lat = 47.6, .lng = 11}, 1);
        setMaps({other});
        openField();
        if (QTest::currentTestFailed()) return;
        find("neustadt");
        QTRY_VERIFY(findText("The map of Westland can't be searched"));
        QVERIFY(!findText("Nothing found for \"neustadt\""));
        QTRY_VERIFY(m_gui.findButton("Try again"));
        /* the other one can */
        setMaps({package(), other});
        QTRY_VERIFY(findRow("Neustadt"));
        QVERIFY(findText("The map of Westland can't be searched"));
        QVERIFY(!m_gui.findButton("Try again"));
        /* it only was a bad moment */
        setMaps({other});
        QTRY_VERIFY(m_gui.findButton("Try again"));
        broken->index.is_broken = false;
        clickButton("Try again");
        QTRY_VERIFY(findRow("Neustadt"));
        QVERIFY(!findText("The map of Westland can't be searched"));
    }

    /** A binfile map beside the package */
    void goesOnInTheOtherMaps() {
        const char *steps = "Other maps: search step by step";
        setMaps({package()}, true);
        openField();
        if (QTest::currentTestFailed()) return;
        /* it isn't there before the results, somebody who taps on the first one would get this instead */
        type("neue strasse");
        bool is_early = false;
        QTRY_VERIFY([&] {
            is_early = is_early || (m_results->rowCount() == 0 && findRow(steps));
            return m_results->rowCount() > 0;
        }());
        QVERIFY(!is_early);
        QTRY_COMPARE(rows(), (QStringList{"Neue Straße", steps}));
        QTRY_COMPARE(m_drawer->width(), m_layout->width());
        clickRow(steps);
        QCOMPARE(m_drawer->state(), "searchOpen");
        NavitSearchModel *addresses = m_drawer->findChild<SearchController *>()->addresses();
        QCOMPARE(m_field->property("text").toString(), "neue strasse");
        QCOMPARE(addresses->property("searchQuery").toString(), "neue strasse");
        QCOMPARE(m_layout->state(), "searchDrawerSearchActive");
        QTRY_VERIFY(!m_gui.findItem("SearchResults")->isVisible());
        /* the text belongs to the steps now */
        QTRY_VERIFY(!m_gui.isSettling());
        click([&] { return m_field; }, "field");
        QTest::keyClick(m_gui.window, Qt::Key_End);
        type("x");
        QCOMPARE(addresses->property("searchQuery").toString(), "neue strassex");
        QCOMPARE(m_results->text(), "neue strasse");

        clickButton("md-arrow-back.svg");
        QCOMPARE(m_drawer->state(), "resultsOpen");
        QCOMPARE(m_field->property("text").toString(), "neue strasse");
        QTRY_COMPARE(rows(), (QStringList{"Neue Straße", steps}));
        QCOMPARE(addresses->property("searchQuery").toString(), "");

        /* also if nothing is found */
        click([&] { return m_drawer->findChild<QQuickItem *>("clearButton"); }, "clear");
        type("xyz");
        clickButton("Search step by step");
        QCOMPARE(m_drawer->state(), "searchOpen");
        QCOMPARE(addresses->property("searchQuery").toString(), "xyz");
        clickButton("md-close.svg");
        QTRY_VERIFY(!m_drawer->isVisible());
        QCOMPARE(m_results->text(), "");
        QCOMPARE(addresses->property("searchQuery").toString(), "");

        /* nobody looks for a place at home in a package of another country */
        setMaps({package("Westland", {.lat = 51, .lng = -5})}, true);
        openField();
        find("neue strasse");
        QTRY_COMPARE(rows(), (QStringList{steps, "Neue Straße"}));
    }

    /** With only a package the steps are there as well, and they find the same places as the one field */
    void stepsInAPackage() {
        openField();
        if (QTest::currentTestFailed()) return;
        click([&] { return m_drawer->findChild<QQuickItem *>("searchSteps"); }, "searchSteps");
        QCOMPARE(m_drawer->state(), "searchOpen");
        QCOMPARE(m_layout->state(), "searchDrawerSearchActive");
        NavitSearchModel *addresses = m_drawer->findChild<SearchController *>()->addresses();
        const auto step = [&] { return addresses->getSearchType(); };
        /* the country of the package, whatever the language is */
        QCOMPARE(addresses->property("country").toString(), "Germany");
        QTRY_COMPARE(m_field->property("placeholderText").toString(), "Town");

        const auto typeStep = [&](const char *text) {
            click([&] { return m_field; }, "field");
            type(text);
        };
        typeStep("neust");
        QTRY_COMPARE(rows(), QStringList{"Neustadt"});
        clickRow("Neustadt");
        QCOMPARE(step(), NavitSearchModel::SearchStreet);
        QTRY_COMPARE(m_field->property("placeholderText").toString(), "Street");
        /* a typing error */
        typeStep("neuhe");
        QTRY_COMPARE(rows(), QStringList{"Neue Straße"});
        QVERIFY(findText("Results for \"neue\""));
        clickRow("Neue Straße");
        QCOMPARE(step(), NavitSearchModel::SearchHouse);
        /* all numbers without a text */
        QTRY_COMPARE(addresses->rowCount(), 9);
        typeStep("12");
        QTRY_VERIFY(findText("Nothing found for \"12\""));
        /* the street is close enough */
        QVERIFY(m_gui.findButton("Navigate to Neue Straße"));
        QTest::keyClick(m_gui.window, Qt::Key_Backspace);
        QTest::keyClick(m_gui.window, Qt::Key_Backspace);
        type("7");
        QTRY_COMPARE(rows(), QStringList{"7"});
        QVERIFY(!m_gui.findButton("Navigate to Neue Straße"));
        clickRow("7");
        /* it is the destination now */
        QTRY_COMPARE(m_gui.destinationCount(), 1);
        QTRY_VERIFY(!m_drawer->isVisible());
    }

    /** The last row of the results goes on with the text, and back */
    void stepsFromTheResults() {
        const char *steps = "Search step by step";
        openField();
        if (QTest::currentTestFailed()) return;
        find("neue strasse");
        QTRY_COMPARE(rows(), (QStringList{"Neue Straße", steps}));
        clickRow(steps);
        QCOMPARE(m_drawer->state(), "searchOpen");
        QCOMPARE(m_field->property("text").toString(), "neue strasse");
        clickButton("md-arrow-back.svg");
        QCOMPARE(m_drawer->state(), "resultsOpen");
        QCOMPARE(m_field->property("text").toString(), "neue strasse");
        QTRY_VERIFY(findRow(steps));
        /* a driver doesn't type */
        drive();
        QTRY_VERIFY(!findRow(steps));
    }

    /** Which search it is doesn't change under the fingers of somebody who types */
    void changesOnlyWithoutAText() {
        setMaps({}, true);
        QCOMPARE(m_drawer->property("oneField").toBool(), false);
        openField();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_drawer->state(), "searchOpen");
        type("ne");
        setMaps({package()}, true);
        QCOMPARE(m_drawer->state(), "searchOpen");
        type("u");
        QCOMPARE(m_drawer->findChild<SearchController *>()->addresses()->property("searchQuery").toString(), "neu");
        QCOMPARE(m_results->text(), "");
        clickButton("md-close.svg");
        QTRY_VERIFY(!m_drawer->isVisible());

        openField();
        QCOMPARE(m_drawer->state(), "textOpen");
        find("neu");
        QTRY_VERIFY(findRow("Neustadt"));
        /* the package is on a disk that is removed */
        setMaps({}, true);
        QCOMPARE(m_drawer->state(), "resultsOpen");
        QTRY_COMPARE(m_results->rowCount(), 0);
        QTRY_VERIFY(m_gui.findButton("Search step by step"));
        QCOMPARE(m_field->property("text").toString(), "neu");
        QTest::keyClick(m_gui.window, Qt::Key_Backspace);
        QCOMPARE(m_drawer->state(), "resultsOpen");
        click([&] { return m_drawer->findChild<QQuickItem *>("clearButton"); }, "clear");
        QCOMPARE(m_drawer->state(), "searchOpen");
        type("Ger");
        QCOMPARE(m_drawer->findChild<SearchController *>()->addresses()->property("searchQuery").toString(), "Ger");
    }

    /** The keyboard would be in front of the route otherwise, and Enter would open a card there */
    void releasesTheKeyboard() {
        openField();
        if (QTest::currentTestFailed()) return;
        find("neu");
        QVERIFY(m_field->hasActiveFocus());
        clickArrow("Neudorf 1");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QVERIFY(!m_field->hasActiveFocus());
        QTest::keyClick(m_gui.window, Qt::Key_Return);
        QCOMPARE(m_layout->state(), "routeOverview");
        QVERIFY(!m_gui.findItem("PlaceSheet")->isVisible());
        clickButton("Back");

        /* the same for a row while driving, the field can be used again when the vehicle stops */
        click([&] { return m_field; }, "field");
        QTRY_VERIFY(m_field->hasActiveFocus());
        drive();
        clickRow("Neudorf 1");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        park();
        QCOMPARE(m_layout->state(), "routeOverview");
        QVERIFY(!m_field->hasActiveFocus());
        clickButton("Back");

        /* and for the list of a category, which has no field */
        clickButton("md-arrow-back.svg");
        click([&] { return m_field; }, "field");
        QTRY_VERIFY(m_field->hasActiveFocus());
        clickButton("gasoline_pump");
        QCOMPARE(m_drawer->state(), "poiView");
        QVERIFY(!m_field->hasActiveFocus());
    }

    /** Only what was chosen in the list is taken back, and not the trip that was there before */
    void backKeepsTheLastTrip_data() { addTrips(true); }
    void backKeepsTheLastTrip() {
        QFETCH(bool, started);
        QFETCH(QString, way);
        openField();
        if (QTest::currentTestFailed()) return;
        find("neustadt");
        clickArrow("Neustadt");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        if (started) {
            start();
            QCOMPARE(m_layout->state(), "");
            openField();
        }
        else {
            /* the search is above the overview now */
            clickButton("md-pin.svg");
            QTRY_COMPARE(m_drawer->x(), 0);
            click([&] { return m_drawer->findChild<QQuickItem *>("toField"); }, "search");
            click([&] { return m_field; }, "field");
            QTRY_VERIFY(m_field->hasActiveFocus());
        }
        /* the list of all places of a category is the same */
        const bool in_list = way == "full list";
        const char *text = in_list ? "petrol station near neustadt" : "harbour fuels";
        find(text);
        if (in_list) {
            openFullList();
            if (QTest::currentTestFailed()) return;
        }
        const QStringList before = destinations();
        QCOMPARE(before, QStringList{"Neustadt, Sample County"});
        for (int i = 0; i < (way == "arrow" || in_list ? 2 : 1); i++) {
            if (way == "arrow" || in_list) {
                clickArrow("Harbour Fuels");
            }
            else {
                clickRow("Harbour Fuels");
                if (way == "stop")
                    m_gui.addStop([this](const char *name) { clickButton(name); });
                else
                    clickButton("Navigate");
            }
            QTRY_VERIFY(destinations() != before && !destinations().isEmpty());
            QTRY_COMPARE(m_layout->state(), "routeOverview");
            QCOMPARE(destinations().size(), way == "stop" ? 2 : 1);
            QTRY_VERIFY(!m_gui.findItem("PlaceSheet")->isVisible());
            clickButton("Back");
            QTRY_COMPARE(destinations(), before);
            QCOMPARE(m_layout->state(), "searchDrawerSearchActive");
            QCOMPARE(m_results->text(), text);
            QCOMPARE(m_drawer->state(), in_list ? "poiView" : "resultsOpen");
            QTRY_VERIFY(findRow("Harbour Fuels"));
        }
        QCOMPARE(m_gui.destinationCount(), 1);
        clickButton("md-close.svg");
        QTRY_VERIFY(!m_drawer->isVisible());
        QCOMPARE(m_layout->state(), started ? "" : "routeOverview");
        QCOMPARE(destinations(), before);
        if (started) {
            QCOMPARE(m_gui.findItem("MapNavigationBar")->state(), "navigationState");
        }
        else {
            /* nobody has started it, so it ends */
            QVERIFY(!m_gui.findItem("MapView2D")->property("followVehicle").toBool());
            clickButton("Cancel");
            QTRY_COMPARE(m_gui.destinationCount(), 0);
        }
    }
    void backKeepsAPlannedTrip_data() { addTrips(false); }
    void backKeepsAPlannedTrip() { backKeepsTheLastTrip(); }

    /** What appears below the finger was never meant */
    void ignoresTheSecondTap_data() { addSecondTaps(0); }
    void ignoresTheSecondTap() {
        QFETCH(QString, way);
        QFETCH(int, pause);
        openField();
        if (QTest::currentTestFailed()) return;
        find("neu");
        QQuickItem *sheet = m_gui.findItem("PlaceSheet");
        const auto button = [this](const char *name) { return [this, name] { return m_gui.findButton(name); }; };
        const auto row = [this] { return findRow("Neudorf 1"); };
        QTRY_VERIFY(row());
        const auto has_results = [&] {
            QTest::qWait(500);
            QCOMPARE(m_layout->state(), "searchDrawerSearchActive");
            QVERIFY(m_drawer->isVisible() && !sheet->isVisible());
            QCOMPARE(m_results->text(), "neu");
            QVERIFY(row());
            QTRY_COMPARE(m_gui.destinationCount(), 0);
        };
        if (way == "row") {
            clickTwice(row, "row", pause);
            if (QTest::currentTestResolved()) return;
            QTest::qWait(500);
            QCOMPARE(m_layout->state(), "");
            QTRY_VERIFY(sheet->isVisible() && !m_drawer->isVisible());
            QCOMPARE(m_place->title(), "Neudorf 1");
            QCOMPARE(m_results->text(), "neu");
            clickButton("md-arrow-back.svg");
            has_results();
        }
        else if (way == "arrow" || way == "driving row") {
            if (way == "arrow") {
                clickTwice([&] { return GuiFixture::findItems(row(), "QQuickMouseArea").last(); }, "arrow", pause);
            }
            else {
                drive();
                clickTwice(row, "row", pause);
            }
            if (QTest::currentTestResolved()) return;
            QTest::qWait(500);
            QCOMPARE(m_layout->state(), "routeOverview");
            QCOMPARE(destinations(), QStringList{"Neudorf 1, Sample County"});
            clickButton("Back");
            has_results();
        }
        else if (way == "overview back") {
            clickArrow("Neudorf 1");
            QTRY_COMPARE(m_layout->state(), "routeOverview");
            clickTwice(button("Back"), "Back", pause);
            if (QTest::currentTestResolved()) return;
            has_results();
        }
        else if (way == "category" || way == "list back") {
            click([&] { return m_drawer->findChild<QQuickItem *>("clearButton"); }, "clear");
            find("petrol station near neustadt");
            const auto heading = [this] { return m_drawer->findChild<QQuickItem *>("category"); };
            if (way == "category")
                clickTwice(heading, "category", pause);
            else {
                openFullList();
                if (QTest::currentTestFailed()) return;
                QTest::qWait(500);
                clickTwice(button("md-arrow-back.svg"), "back", pause);
            }
            if (QTest::currentTestResolved()) return;
            QTest::qWait(500);
            QCOMPARE(m_layout->state(), "searchDrawerSearchActive");
            QCOMPARE(m_drawer->state(), way == "category" ? "poiView" : "resultsOpen");
            QCOMPARE(m_results->text(), "petrol station near neustadt");
            QVERIFY(!sheet->isVisible());
        }
        else if (way == "only") {
            click([&] { return m_drawer->findChild<QQuickItem *>("clearButton"); }, "clear");
            find("harbor fuels");
            clickTwice(button("Only \"harbor fuels\""), "only", pause);
            if (QTest::currentTestResolved()) return;
            QTest::qWait(500);
            QVERIFY(m_results->property("exact").toBool());
            QVERIFY(findText("Nothing found for \"harbor fuels\""));
        }
        else {
            clickRow("Neudorf 1");
            QTRY_VERIFY(sheet->isVisible());
            if (way == "driving back") drive();
            clickTwice(button("md-arrow-back.svg"), "back", pause);
            if (QTest::currentTestResolved()) return;
            has_results();
        }
    }
    void ignoresALaterTap_data() {
        addSecondTaps(300);
        QTest::newRow("row, 120 ms") << "row" << 120; /* the drawer is on its way */
    }
    void ignoresALaterTap() { ignoresTheSecondTap(); }

    /** The one for the last letters comes when the user has already decided for something else */
    void enterIsForgotten() {
        openField();
        if (QTest::currentTestFailed()) return;
        find("neu");
        QTRY_VERIFY(findRow("Neudorf 2"));
        QTest::qWait(300);
        QQuickItem *row = findRow("Neudorf 2");
        /* all before its results, which can't come as long as no events are handled */
        m_results->setText("neud");
        m_results->openBest();
        QVERIFY(QMetaObject::invokeMethod(row, "clicked"));
        QCOMPARE(m_place->title(), "Neudorf 2");
        QTest::qWait(400);
        QCOMPARE(m_place->title(), "Neudorf 2");
        QCOMPARE(m_results->text(), "neud");
    }

    /** With only a binfile map nothing is new */
    void keepsTheSteps() {
        setMaps({}, true);
        openField();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_drawer->state(), "searchOpen");
        QVERIFY(m_gui.findItem("SearchSteps")->isVisible());
        QCOMPARE(m_field->property("placeholderText").toString(), "Town");
        QCOMPARE(m_field->property("inputMethodHints").toInt(), 0);
        type("Ger");
        QVERIFY(!m_drawer->findChild<QQuickItem *>("clearButton")->isVisible());
        QTest::keyClick(m_gui.window, Qt::Key_Return);
        QCOMPARE(m_drawer->state(), "searchOpen");
        QCOMPARE(m_results->text(), "");
        clickButton("md-arrow-back.svg");
        QCOMPARE(m_layout->state(), "searchDrawerOpen");
        QCOMPARE(m_field->property("text").toString(), "");

        /* the key does the same */
        openField();
        if (QTest::currentTestFailed()) return;
        type("Ger");
        QTest::keyClick(m_gui.window, Qt::Key_Escape);
        QCOMPARE(m_layout->state(), "searchDrawerOpen");
        QCOMPARE(m_field->property("text").toString(), "");
    }

    void driveBeginsWithAnEmptyField() {
        openField();
        if (QTest::currentTestFailed()) return;
        drive();
        QVERIFY(!m_field->isVisible() && !m_field->hasActiveFocus());
        QVERIFY(findText("Addresses and more when parked"));
        QTRY_VERIFY(m_drawer->width() < m_layout->width() * 0.6);
        QTRY_VERIFY(findRow("Recent place"));
        park();
        QVERIFY(m_field->isVisible());
        find("neu");
        QTRY_VERIFY(findRow("Neustadt"));
    }

    void driveBeginsWithResults() {
        setMaps({package()}, true);
        openField();
        if (QTest::currentTestFailed()) return;
        find("neu");
        QTRY_VERIFY(findRow("Neudorf 5"));
        drive();
        QTRY_VERIFY(m_drawer->width() < m_layout->width() * 0.6);
        QVERIFY(m_field->isVisible() && !m_field->isEnabled());
        QCOMPARE(m_field->property("text").toString(), "neu");
        QVERIFY(findText("Addresses and more when parked"));
        QVERIFY(!m_drawer->findChild<QQuickItem *>("clearButton")->isVisible());
        QTRY_VERIFY(rows().size() <= 6 && rows().value(0) == "Neustadt");
        /* it needs a text for the next step */
        QVERIFY(!findRow("Other maps: search step by step"));
        for (const QQuickItem *row : GuiFixture::findItems(m_drawer, "PlaceRow")) {
            if (row->isVisible()) QCOMPARE(row->property("buttonIcon").toUrl(), QUrl());
        }
        clickRow("Neudorf 1");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QCOMPARE(m_gui.destinationCount(), 1);
        QVERIFY(!m_gui.findItem("PlaceSheet")->isVisible());
        clickButton("Back");
        QTRY_VERIFY(findRow("Neustadt"));
        QTRY_COMPARE(m_gui.destinationCount(), 0);

        /* a passenger has everything */
        clickButton("I'm a passenger");
        QTRY_VERIFY(!m_state->isReduced());
        QVERIFY(m_field->isEnabled());
        QTRY_COMPARE(m_drawer->width(), m_layout->width());
        clickRow("Neudorf 1");
        QTRY_VERIFY(m_gui.findItem("PlaceSheet")->isVisible());
    }

    /** Somebody who had to stop typing goes on later, like in the steps */
    void keepsTheTextWhileDriving() {
        openField();
        if (QTest::currentTestFailed()) return;
        find("neud");
        drive();
        clickButton("md-close.svg");
        QTRY_VERIFY(!m_drawer->isVisible());
        park();
        QCOMPARE(m_results->text(), "neud");
        clickBar(0);
        QTRY_COMPARE(m_drawer->x(), 0);
        QTRY_VERIFY(findRow("Recent place"));
        QCOMPARE(m_field->property("text").toString(), "neud");
        /* emptying it is the same as beginning to type */
        click([&] { return m_drawer->findChild<QQuickItem *>("clearButton"); }, "clear");
        QCOMPARE(m_layout->state(), "searchDrawerSearchActive");
        QCOMPARE(m_drawer->state(), "textOpen");
        QVERIFY(m_field->hasActiveFocus());
        find("neud");
        drive();
        clickButton("md-close.svg");
        QTRY_VERIFY(!m_drawer->isVisible());
        park();
        clickBar(0);
        QTRY_COMPARE(m_drawer->x(), 0);
        click([&] { return m_field; }, "field");
        QTRY_VERIFY(findRow("Neudorf 1"));
        /* the next destination ends it */
        clickArrow("Neudorf 1");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        start();
        QCOMPARE(m_results->text(), "");
    }

    /** The text of the field is what stays, and not a step that somebody has begun after it */
    void drivesAwayFromTheSteps() {
        setMaps({package()}, true);
        openField();
        if (QTest::currentTestFailed()) return;
        find("alph");
        clickButton("Search step by step");
        QTest::qWait(300);
        drive();
        QVERIFY(m_field->isVisible() && !m_field->isEnabled());
        QCOMPARE(m_drawer->state(), "searchOpen");
        clickButton("md-close.svg");
        QTRY_VERIFY(!m_drawer->isVisible());
        park();
        QCOMPARE(m_drawer->findChild<SearchController *>()->addresses()->property("searchQuery").toString(), "");
        openField();
        QCOMPARE(m_drawer->state(), "resultsOpen");
        QCOMPARE(m_field->property("text").toString(), "alph");
    }

    void driveBeginsWithACard() {
        openField();
        if (QTest::currentTestFailed()) return;
        find("neu");
        clickRow("Neudorf 1");
        QTRY_VERIFY(m_gui.findItem("PlaceSheet")->isVisible());
        drive();
        QVERIFY(m_gui.findItem("PlaceSheet")->isVisible());
        QCOMPARE(m_place->title(), "Neudorf 1");
        clickButton("md-arrow-back.svg");
        QTRY_VERIFY(rows().size() <= 6 && findRow("Neustadt"));
        clickRow("Neustadt");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
    }

    /** The package is replaced or removed while somebody looks at what was found in it */
    void losesThePackage() {
        openField();
        if (QTest::currentTestFailed()) return;
        find("neu");
        QTRY_VERIFY(findRow("Neudorf 1"));
        setMaps({package("Newer")});
        QTRY_COMPARE(m_results->searchedRegions(), QStringList{"Newer"});
        clickRow("Neudorf 1");
        QTRY_VERIFY(m_gui.findItem("PlaceSheet")->isVisible());
        /* the place is still where it was */
        setMaps({});
        QVERIFY(m_gui.findItem("PlaceSheet")->isVisible());
        QCOMPARE(m_place->title(), "Neudorf 1");
        clickButton("md-arrow-back.svg");
        QTRY_VERIFY(m_gui.findItem("SearchResults")->isVisible());
        QTRY_COMPARE(m_results->rowCount(), 0);
        QVERIFY(!m_gui.findButton("Search step by step"));
        QVERIFY(m_gui.findButton("Choose on the map"));
        clickButton("md-arrow-back.svg");
        QTRY_VERIFY(findRow("Recent place"));
    }

    /** There is no other way to test it without a real keyboard */
    void leavesSpaceForTheKeyboard() {
        openField();
        if (QTest::currentTestFailed()) return;
        find("neu");
        QCOMPARE(m_drawer->height(), 480);
        m_layout->setProperty("keyboard", QRectF(0, 280, 800, 200));
        QCOMPARE(m_drawer->height(), 280);
        QTRY_VERIFY(list()->height() > 100 && rect(list()).bottom() < 280);
        m_layout->setProperty("keyboard", QRectF());
        QCOMPARE(m_drawer->height(), 480);
    }

    /** Where somebody wants to go is nobody else's business */
    void logsNothing() {
        QLoggingCategory::setFilterRules("*.debug=true\nqt.*.debug=false");
        {
            /* other threads can have a message at once, they need the last handler */
            const QMutexLocker lock(&messages_mutex);
            messages.clear();
            last_handler =
                qInstallMessageHandler([](QtMsgType type, const QMessageLogContext &context, const QString &text) {
                    QtMessageHandler next = nullptr;
                    {
                        const QMutexLocker lock(&messages_mutex);
                        messages += text;
                        next = last_handler;
                    }
                    next(type, context, text);
                });
        }
        const auto finished = qScopeGuard([] {
            qInstallMessageHandler(last_handler);
            QLoggingCategory::setFilterRules({});
        });
        setMaps({package()}, true);
        openField();
        if (QTest::currentTestFailed()) return;
        find("neudorf 7");
        clickRow("Neudorf 7");
        QTRY_VERIFY(m_gui.findItem("PlaceSheet")->isVisible());
        clickButton("md-arrow-back.svg");
        QTRY_VERIFY(findRow("Neudorf 7"));
        click([&] { return m_drawer->findChild<QQuickItem *>("clearButton"); }, "clear");
        /* corrected, exactly, all places of a kind, and the way to one of them */
        find("harbor fuels");
        clickButton("Only \"harbor fuels\"");
        QTRY_COMPARE(m_results->rowCount(), 0);
        clickButton("Results for \"harbour fuels\"");
        QTRY_VERIFY(findRow("Harbour Fuels"));
        click([&] { return m_drawer->findChild<QQuickItem *>("clearButton"); }, "clear");
        find("petrol station near neustadt");
        openFullList();
        if (QTest::currentTestFailed()) return;
        clickArrow("Mill Garage");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        clickButton("Back");
        QTRY_VERIFY(findRow("Mill Garage"));
        clickButton("md-arrow-back.svg");
        QTRY_VERIFY(!fullList());
        click([&] { return m_drawer->findChild<QQuickItem *>("clearButton"); }, "clear");
        find("nowhere at all");
        clickButton("Search step by step");
        QTest::qWait(300);
        clickButton("md-close.svg");
        const QMutexLocker lock(&messages_mutex);
        for (const QString &message : std::as_const(messages)) {
            for (const char *typed :
                 {"neudorf", "nowhere", "neud", "nowh", "harbo", "fuels", "petrol", "neustadt", "mill garage",
                  "mill lane"})
                QVERIFY2(!message.contains(typed, Qt::CaseInsensitive), qPrintable(message));
        }
    }

    void cleanupTestCase() {
        QVERIFY2(m_gui.warnings.isEmpty(), qPrintable(m_gui.warnings.join('\n')));
        m_gui.stop();
    }
};

int main(int argc, char *argv[]) {
    GuiFixture::prepareEnvironment();
    QGuiApplication app(argc, argv);
    GuiFixture::prepareApplication(app);
    TestSearchField test;
    return run_test_part(test);
}

#include "testSearchField.moc"
