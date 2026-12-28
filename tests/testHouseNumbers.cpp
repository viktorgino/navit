/**
 * @file
 * @brief The page with the house numbers of a street, in the whole program
 *
 * Which numbers a street has and in which order is in testStreetHouses.cpp.
 */

#include <algorithm>

#include "core/core_thread.h"
#include "graphics/gui/drivingstate.h"
#include "graphics/gui/placecontroller.h"
#include "graphics/gui/routecontroller.h"
#include "graphics/gui/savedplaces.h"
#include "graphics/gui/searchcontroller.h"
#include "gui_fixture.h"
#include "index_map.h"
#include "limited_map.h"
#include "sanitizers.h"
#include "signal_counter.h"
#include "test_parts.h"

using Entry = MemoryPlaceIndex::Entry;

class TestHouseNumbers : public QObject {
    Q_OBJECT

    GuiFixture m_gui;
    Navit *m_navit = nullptr;
    QQuickItem *m_layout = nullptr, *m_drawer = nullptr, *m_field = nullptr, *m_sheet = nullptr;
    SearchController *m_controller = nullptr;
    NavitHousesModel *m_houses = nullptr;
    DrivingState *m_state = nullptr;
    PlaceController *m_place = nullptr;
    SavedPlaces *m_places = nullptr;

    /** A street with these houses, one every 10 m to the north */
    static Entry &addStreet(IndexMap &map, const QString &name, const QStringList &houses, double lat = 48.1012) {
        Entry &ret = map.index.add(
            {.type = PlaceIndex::Type::Street,
             .names = {name},
             .town = "Neustadt",
             .town_id = 1,
             .context = {"Neustadt"},
             .position = {.lat = lat, .lng = 11.501},
             .has_numbers = !houses.isEmpty()});
        ret.towns = {1};
        for (const QString &house : houses) {
            ret.houses.push_back(
                {.number = house,
                 .position = {.lat = lat + 0.0001 * static_cast<double>(ret.houses.size() + 1), .lng = 11.501},
                 .postcode = "80331"});
        }
        return ret;
    }
    /** With a street that has the odd numbers up to 399 in two rows, some others, and two texts */
    static std::shared_ptr<IndexMap> sampleTown() {
        auto ret = IndexMap::sampleTown();
        QStringList first = {"12a", "12", "14-16", "120", "The Lodge", "Flat 1;Flat 2"}, second;
        for (int i = 1; i < 200; i += 2) {
            first += QString::number(i);
            second += QString::number(200 + i);
        }
        addStreet(*ret, "Lange Straße", first);
        addStreet(*ret, "Lange Straße", second, 48.104);
        addStreet(*ret, "Kurze Gasse", {});
        return ret;
    }
    static Map package(const std::shared_ptr<IndexMap> &map = sampleTown()) {
        return IndexMap::package(map, "Sampleland", {.lat = 47.6, .lng = 11}, 1);
    }
    void setMaps(std::vector<Map> maps) {
        SignalCounter changes(&m_navit->getSignals(), &NavitSignals::mapsChanged);
        m_navit->setMaps(MapCollection(std::move(maps)));
        QTRY_VERIFY(changes.count() > 0);
    }

    QQuickItem *child(const char *name) const {
        for (QQuickItem *item : GuiFixture::findItems(m_layout, "")) {
            if (item->isVisible() && item->objectName() == name) return item;
        }
        return nullptr;
    }
    QString textOf(const char *name) const {
        const QQuickItem *item = child(name);
        return item ? item->property("text").toString() : QString();
    }
    QQuickItem *findRow(const QString &name) const {
        for (QQuickItem *row : GuiFixture::findItems(m_drawer, "PlaceRow")) {
            const bool is_shown =
                row->isVisible() && (GuiFixture::rect(row) & GuiFixture::rect(m_drawer)).height() > row->height() / 2;
            if (is_shown && row->property("name").toString() == name) return row;
        }
        return nullptr;
    }
    /** The buttons that can be seen, in their order */
    QList<QQuickItem *> buttons() const {
        QList<QQuickItem *> ret;
        const QQuickItem *list = child("houseNumbers");
        if (!list) return ret;
        for (QQuickItem *item : GuiFixture::findItems(m_drawer, "")) {
            const bool is_shown = item->objectName() == "houseNumber" && item->isVisible() &&
                                  (GuiFixture::rect(item) & GuiFixture::rect(list)).height() > item->height() / 2;
            if (is_shown) ret += item;
        }
        std::ranges::sort(ret, {}, [](const QQuickItem *item) {
            return std::pair(std::round(GuiFixture::rect(item).top()), GuiFixture::rect(item).left());
        });
        return ret;
    }
    static QString numberOf(const QQuickItem *button) {
        return button->property("house").toMap().value("text").toString();
    }
    QStringList numbers() const {
        QStringList ret;
        for (const QQuickItem *button : buttons()) ret += numberOf(button);
        return ret;
    }
    QQuickItem *findNumber(const QString &number) const {
        for (QQuickItem *button : buttons()) {
            if (numberOf(button) == number) return button;
        }
        return nullptr;
    }

    void clickButton(const char *name) {
        m_gui.clickSettled([&] { return m_gui.findButton(name); }, name);
    }
    void clickChild(const char *name) {
        m_gui.clickSettled([&] { return child(name); }, name);
    }
    void clickRow(const char *name) {
        m_gui.clickSettled([&] { return findRow(name); }, name);
    }
    void clickNumber(const char *number) {
        m_gui.clickSettled([&] { return findNumber(number); }, number);
    }
    /** See TestSearchField::clickTwice() */
    template <class Find>
    void clickTwice(Find find, const char *name) {
        QPoint finger;
        QElapsedTimer since_first;
        m_gui.clickSettled(
            [&] {
                since_first.start();
                QQuickItem *item = find();
                if (item) finger = GuiFixture::rect(item).center().toPoint();
                return item;
            },
            name);
        QTest::qWait(250);
        if (since_first.elapsed() >= 390) QSKIP("The second tap would be too late");
        QTest::mouseClick(m_gui.window, Qt::LeftButton, {}, finger);
    }
    void type(const QByteArray &text) const {
        for (const char c : text) QTest::keyClick(m_gui.window, c);
    }
    void openSearch() {
        m_gui.clickSettled(
            [&] { return GuiFixture::findItems(m_gui.findItem("MapNavigationBar"), "QQuickMouseArea").value(0); },
            "search");
        QTRY_COMPARE(m_drawer->x(), 0);
    }
    /** Search something, in the drawer that is open */
    void find(const char *text) {
        m_gui.clickSettled([&] { return m_field; }, "field");
        QTRY_VERIFY(m_field->hasActiveFocus());
        type(text);
        QTRY_COMPARE(m_controller->results()->searchedText(), text);
        QTRY_VERIFY(!m_controller->results()->isSearching());
        QTRY_COMPARE(m_drawer->width(), m_layout->width());
    }
    /** Go to the page of a street like the user does it */
    void openNumbers(const char *text = "lange strasse", const char *street = "Lange Straße") {
        openSearch();
        find(text);
        if (QTest::currentTestFailed()) return;
        clickRow(street);
        QCOMPARE(m_drawer->state(), "numbersOpen");
        QTRY_VERIFY(m_houses->isLoaded() && child("houseNumbers"));
    }
    void chooseHome() {
        openSearch();
        QVERIFY(QMetaObject::invokeMethod(m_drawer, "choose", Q_ARG(QVariant, "home")));
        QTRY_COMPARE(m_drawer->width(), m_layout->width());
    }
    /** A screen of 7 inches, see TestHomeAndWork
     * @return changes it back */
    auto useSmallScreen(QSize size) const {
        auto *theme = m_gui.engine->singletonInstance<QObject *>("NavitGUI", "Theme");
        const QVariant density = theme->property("density");
        theme->setProperty("density", 5.2);
        m_gui.window->resize(size);
        return qScopeGuard([this, theme, density] {
            theme->setProperty("density", density);
            m_gui.window->resize(1280, 800);
        });
    }
    double touchSize() const {
        return m_gui.engine->singletonInstance<QObject *>("NavitGUI", "Theme")->property("touchSize").toDouble();
    }

    QStringList destinations() const { return m_layout->findChild<RouteController *>()->destinations(); }
    double latitude() const {
        return to_geo(projection_mg, {m_place->coordinate().x(), m_place->coordinate().y()}).lat;
    }
    bool hasCard() const { return m_sheet->isVisible() && !m_drawer->isVisible(); }

    void drive() {
        QVERIFY(m_gui.setVehicle("Moving"));
        QTRY_VERIFY(m_state->isReduced());
    }
    void park() {
        QVERIFY(m_gui.setVehicle("Parked"));
        QTRY_VERIFY(m_navit->getVehicleState().valid && m_navit->getVehicleState().speed < 1);
        QTRY_VERIFY(!m_state->isReduced());
    }

   private slots:
    void initTestCase() {
        for (const auto &[name, speed] : {std::pair("Parked", 0.), {"Moving", 55.}}) {
            std::vector<PositionRecord> records;
            for (int i = 0; i < 20; i++) {
                PositionRecord record;
                record.fix = {
                    .coord = {48.1012 + (speed > 0 ? 0.00005 * i : 0), 11.503},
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
            for (const char *name : {"Parked", "Moving"}) {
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
        m_sheet = m_gui.findItem("PlaceSheet");
        m_field = GuiFixture::findItems(m_drawer, "TextField").value(0);
        m_controller = m_drawer->findChild<SearchController *>();
        m_houses = m_controller->houses();
        m_state = m_layout->findChild<DrivingState *>();
        m_place = m_layout->findChild<PlaceController *>();
        m_places = m_layout->findChild<SavedPlaces *>();
        QVERIFY(m_field && m_sheet && m_state && m_place && m_places);
        m_gui.window->resize(1280, 800);
        QTRY_COMPARE(m_layout->size().toSize(), QSize(1280, 800));
    }

    void init() {
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(m_gui.destinationCount(), 0);
        park();
        QVERIFY(QMetaObject::invokeMethod(m_layout, "leavePlace"));
        QVERIFY(QMetaObject::invokeMethod(m_drawer, "close"));
        QVERIFY(QMetaObject::invokeMethod(m_drawer, "forgetAddress"));
        QVERIFY(QMetaObject::invokeMethod(m_gui.findItem("SavePlace"), "cancel"));
        m_layout->setState("");
        QTRY_VERIFY(!m_drawer->isVisible() && !m_layout->findChild<QQuickItem *>("overlay")->isVisible());
        QTRY_VERIFY(!m_places->home()->isSaving());
        BookmarksStore &store = m_navit->getBookmarks();
        QVERIFY(store.setHome({}));
        store.clearRecents();
        while (!store.favourites().isEmpty()) store.removeFavourite(0);
        setMaps({package()});
        QTRY_VERIFY(m_controller->results()->isAvailable());
        QCOMPARE(m_houses->title(), "");
    }

    /** To the card of a house, and all of the way back */
    void choosesAHouse() {
        openNumbers();
        if (QTest::currentTestFailed()) return;
        QTRY_COMPARE(textOf("fieldPrefix"), "Lange Straße, Neustadt");
        QVERIFY(child("fieldPrefix")->width() > 100);
        QCOMPARE(m_field->property("text").toString(), "");
        QCOMPARE(m_field->property("placeholderText").toString(), "House number");
        const QStringList first = {"1", "3", "5", "7", "9", "11", "12", "12a", "13", "14-16", "15"};
        QTRY_COMPARE(numbers().mid(0, first.size()), first);
        QCOMPARE(textOf("missingNumber"), "");
        QCOMPARE(textOf("housesProblem"), "");

        /* the texts are rows at the end */
        QQuickItem *list = child("houseNumbers");
        QMetaObject::invokeMethod(list, "positionViewAtEnd");
        QTRY_COMPARE(
            numbers().mid(std::max<qsizetype>(numbers().size() - 3, 0)),
            (QStringList{"399", "Flat 1;Flat 2", "The Lodge"}));
        QVERIFY(findNumber("The Lodge")->width() > list->width() * 0.9);
        const double position = list->property("contentY").toDouble();
        QVERIFY(position > 0);

        clickNumber("397");
        QTRY_VERIFY(hasCard());
        QCOMPARE(m_place->title(), "Lange Straße 397");
        QCOMPARE(m_place->kind(), "");
        QCOMPARE(m_place->label(), "Lange Straße 397, 80331 Neustadt");
        QVERIFY(std::abs(latitude() - 48.1139) < 0.0001);
        clickButton("md-arrow-back.svg");
        QTRY_COMPARE(m_drawer->x(), 0);
        QCOMPARE(m_drawer->state(), "numbersOpen");
        QCOMPARE(child("houseNumbers")->property("contentY").toDouble(), position);

        clickButton("md-arrow-back.svg");
        QCOMPARE(m_drawer->state(), "resultsOpen");
        QCOMPARE(m_field->property("text").toString(), "lange strasse");
        QTRY_VERIFY(findRow("Lange Straße"));
        QCOMPARE(textOf("fieldPrefix"), "");
        QVERIFY(m_gui.warnings.isEmpty());
    }

    /** The results are still where they were */
    void backToTheSamePlace() {
        const auto map = IndexMap::sampleTown();
        for (int i = 10; i < 50; i++) addStreet(*map, QString("Weg %1").arg(i), {"1", "2"}, 48.1 + 0.001 * i);
        setMaps({package(map)});
        openSearch();
        find("weg");
        QQuickItem *list = GuiFixture::findItems(m_gui.findItem("SearchResults"), "GlanceList").value(0);
        QVERIFY(list);
        QTest::qWait(300);
        QMetaObject::invokeMethod(list, "positionViewAtEnd");
        const double position = list->property("contentY").toDouble();
        QVERIFY(position > 0);
        QTRY_VERIFY(findRow("Weg 49"));
        clickRow("Weg 49");
        QTRY_COMPARE(numbers(), (QStringList{"1", "2"}));
        QTest::keyClick(m_gui.window, Qt::Key_Escape);
        QCOMPARE(m_drawer->state(), "resultsOpen");
        QCOMPARE(m_controller->results()->text(), "weg");
        QCOMPARE(list->property("contentY").toDouble(), position);
        QTRY_VERIFY(findRow("Weg 49"));
    }

    void filters() {
        openNumbers();
        if (QTest::currentTestFailed()) return;
        QMetaObject::invokeMethod(child("houseNumbers"), "positionViewAtEnd");
        /* the field still has the keys of a real keyboard */
        type("12");
        QTRY_COMPARE(numbers(), (QStringList{"12", "12a", "120", "121", "123", "125", "127", "129"}));
        QCOMPARE(m_houses->filter(), "12");
        QCOMPARE(m_controller->results()->text(), "lange strasse");
        QCOMPARE(child("houseNumbers")->property("contentY").toDouble(), 0.);
        QCOMPARE(textOf("missingNumber"), "");
        type("a");
        QTRY_COMPARE(numbers(), QStringList{"12a"});
        clickChild("clearButton");
        QTRY_VERIFY(numbers().size() > 20);
        QCOMPARE(m_drawer->state(), "numbersOpen");
        QVERIFY(m_field->hasActiveFocus());
        /* also in a range, and in a text */
        type("15");
        QVERIFY(QTest::qWaitFor([&] { return numbers().value(0) == "14-16"; }) || numbers().contains("14-16"));
        clickChild("clearButton");
        type("lodge");
        QTRY_COMPARE(numbers(), QStringList{"The Lodge"});
        QCOMPARE(textOf("missingNumber"), "");
        type("x");
        QTRY_COMPARE(numbers(), QStringList());
        QCOMPARE(textOf("missingNumber"), "lodgex isn't in the map");
        QVERIFY(!child("nearNumber"));
    }

    /** Enter only opens what was really typed */
    void enterOpensTheHouse() {
        openNumbers();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(500);
        for (const char *text : {"", "4", "48"}) {
            m_houses->setFilter(text);
            QTest::keyClick(m_gui.window, Qt::Key_Return);
            QVERIFY(m_drawer->isVisible() && !m_sheet->isVisible());
        }
        m_houses->setFilter("");
        type("12");
        QTest::keyClick(m_gui.window, Qt::Key_Return);
        QTRY_VERIFY(hasCard());
        QCOMPARE(m_place->title(), "Lange Straße 12");
    }

    /** The user has typed the whole address, but the map doesn't have the number */
    void numberThatIsMissing() {
        openNumbers("lange strasse 48");
        if (QTest::currentTestFailed()) return;
        QTRY_COMPARE(textOf("missingNumber"), "48 isn't in the map");
        QCOMPARE(m_field->property("text").toString(), "48");
        /* the closest even one is far away */
        QCOMPARE(textOf("nearNumber"), "Near 14-16");
        QCOMPARE(numbers(), QStringList());
        clickChild("clearButton");
        type("50");
        QTRY_COMPARE(textOf("missingNumber"), "50 isn't in the map");
        type("1");
        QTRY_COMPARE(textOf("missingNumber"), "501 isn't in the map");
        QVERIFY(!child("nearNumber"));
        clickChild("clearButton");
        type("401");
        QTRY_COMPARE(textOf("nearNumber"), "Near 399");
        clickChild("nearNumber");
        QTRY_VERIFY(hasCard());
        QCOMPARE(m_place->title(), "Lange Straße 399");
        QCOMPARE(m_place->kind(), "No number 401");
        QCOMPARE(m_place->label(), "Lange Straße 399, 80331 Neustadt");
        clickButton("md-arrow-back.svg");
        QTRY_COMPARE(m_drawer->x(), 0);
        QCOMPARE(m_field->property("text").toString(), "401");
        QCOMPARE(textOf("missingNumber"), "401 isn't in the map");
    }

    void estimatedNumbers() {
        const auto map = IndexMap::sampleTown();
        Entry &street = addStreet(*map, "Dorfstraße", {"1", "3", "5", "7"});
        for (std::size_t i = 1; i < 4; i++) street.houses[i].estimated = true;
        setMaps({package(map)});
        openNumbers("dorfstrasse", "Dorfstraße");
        if (QTest::currentTestFailed()) return;
        QTRY_COMPARE(numbers(), (QStringList{"1", "~3", "~5", "~7"}));
        type("9");
        QTRY_COMPARE(textOf("nearNumber"), "Near 7 (approximate)");
        clickChild("nearNumber");
        QTRY_VERIFY(hasCard());
        QCOMPARE(m_place->kind(), "No number 9 \u00b7 Approximate");
        clickButton("md-arrow-back.svg");
        QTRY_COMPARE(m_drawer->x(), 0);
        clickChild("clearButton");
        clickNumber("~3");
        QTRY_VERIFY(hasCard());
        QCOMPARE(m_place->title(), "Dorfstraße 3");
        QCOMPARE(m_place->kind(), "Approximate");
    }

    void middleOfTheStreet() {
        openNumbers("lange strasse 48");
        if (QTest::currentTestFailed()) return;
        clickChild("middleOfStreet");
        QTRY_VERIFY(hasCard());
        QCOMPARE(m_place->title(), "Lange Straße");
        QCOMPARE(m_place->kind(), "");
        QCOMPARE(m_place->label(), "Lange Straße, Neustadt");
        clickButton("md-arrow-back.svg");
        QTRY_COMPARE(m_drawer->x(), 0);
        QCOMPARE(m_drawer->state(), "numbersOpen");
        QCOMPARE(m_houses->filter(), "48");
    }

    /** The destination and the lists of the user have the whole address */
    void savesTheAddress() {
        openNumbers();
        if (QTest::currentTestFailed()) return;
        const QString address = "Lange Straße 12a, 80331 Neustadt";
        clickNumber("12a");
        QTRY_VERIFY(hasCard());
        clickButton("Save");
        QTRY_COMPARE(m_navit->getBookmarks().favourites().size(), 1);
        QCOMPARE(m_navit->getBookmarks().favourites()[0].label, address);
        clickButton("Navigate");
        QTRY_COMPARE(destinations(), QStringList{address});
        QTRY_COMPARE(m_navit->getBookmarks().recents().size(), 1);
        QCOMPARE(m_navit->getBookmarks().recents()[0].label, address);
        /* back from the route to the page */
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        clickButton("Back");
        QTRY_COMPARE(m_drawer->x(), 0);
        QCOMPARE(m_drawer->state(), "numbersOpen");
        QTRY_COMPARE(m_gui.destinationCount(), 0);
    }

    /** The arrow is for somebody who doesn't want a number */
    void arrowGoesToTheStreet() {
        openSearch();
        find("lange strasse");
        m_gui.clickSettled(
            [&]() -> QQuickItem * {
                QQuickItem *row = findRow("Lange Straße");
                return row ? GuiFixture::findItems(row, "QQuickMouseArea").last() : nullptr;
            },
            "arrow");
        QTRY_COMPARE(destinations(), QStringList{"Lange Straße, Neustadt"});
        QCOMPARE(m_drawer->state(), "resultsOpen");
    }

    void homeWithANumber() {
        chooseHome();
        find("lange strasse");
        if (QTest::currentTestFailed()) return;
        clickRow("Lange Straße");
        QCOMPARE(m_drawer->state(), "numbersOpen");
        QCOMPARE(textOf("choiceTitle"), "Choose your home");
        clickTwice([&] { return findNumber("12a"); }, "12a");
        if (QTest::currentTestResolved()) return;
        QTRY_VERIFY(m_places->home()->isSet() && !m_places->home()->isSaving());
        QCOMPARE(m_places->home()->label(), "Lange Straße 12a, 80331 Neustadt");
        QTRY_VERIFY(!m_controller->isChoosing());
        QCOMPARE(destinations(), QStringList());
        QVERIFY(!m_sheet->isVisible());

        /* another one: there is a question, and the page stays if the answer is no */
        chooseHome();
        find("lange strasse 48");
        if (QTest::currentTestFailed()) return;
        clickRow("Lange Straße");
        clickChild("middleOfStreet");
        clickButton("Cancel");
        QCOMPARE(m_places->home()->label(), "Lange Straße 12a, 80331 Neustadt");
        QCOMPARE(m_drawer->state(), "numbersOpen");
        clickChild("nearNumber");
        clickButton("Replace");
        QTRY_COMPARE(m_places->home()->label(), "Lange Straße 14-16, 80331 Neustadt");
        QCOMPARE(destinations(), QStringList());
    }

    /** The second tap isn't for what is under the finger now */
    void doubleTaps() {
        openSearch();
        find("lange strasse");
        clickTwice([&] { return findRow("Lange Straße"); }, "street");
        if (QTest::currentTestResolved()) return;
        QCOMPARE(m_drawer->state(), "numbersOpen");
        QTest::qWait(100);
        QVERIFY(!m_sheet->isVisible() && m_drawer->isVisible());
        clickTwice([&] { return findNumber("1"); }, "house");
        if (QTest::currentTestResolved()) return;
        QTRY_VERIFY(hasCard());
        QCOMPARE(m_place->title(), "Lange Straße 1");
        QCOMPARE(destinations(), QStringList());
        clickTwice([&] { return m_gui.findButton("md-arrow-back.svg"); }, "back");
        if (QTest::currentTestResolved()) return;
        QTRY_COMPARE(m_drawer->x(), 0);
        QCOMPARE(m_drawer->state(), "numbersOpen");
        clickTwice([&] { return m_gui.findButton("md-arrow-back.svg"); }, "back");
        if (QTest::currentTestResolved()) return;
        QTest::qWait(100);
        QCOMPARE(m_drawer->state(), "resultsOpen");
    }

    /** There is no page for a driver, a tap shows the route */
    void whileDriving() {
        openNumbers();
        if (QTest::currentTestFailed()) return;
        drive();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_drawer->state(), "resultsOpen");
        QTRY_VERIFY(!child("houseNumbers"));
        clickRow("Lange Straße");
        QTRY_COMPARE(destinations(), QStringList{"Lange Straße, Neustadt"});
        QVERIFY(m_drawer->state() != "numbersOpen");
    }

    /** The page is behind the card, it must not come back either */
    void drivesAwayFromTheCard() {
        openNumbers();
        if (QTest::currentTestFailed()) return;
        clickNumber("5");
        QTRY_VERIFY(hasCard());
        drive();
        if (QTest::currentTestFailed()) return;
        clickButton("md-arrow-back.svg");
        QTRY_COMPARE(m_drawer->x(), 0);
        QCOMPARE(m_drawer->state(), "resultsOpen");
        QTRY_VERIFY(findRow("Lange Straße") && !child("houseNumbers"));
    }

    /** The user updates or removes the map while he looks at the page */
    void otherMaps() {
        openNumbers();
        if (QTest::currentTestFailed()) return;
        type("1");
        const auto next = IndexMap::sampleTown();
        next->index.add({.type = PlaceIndex::Type::Place, .names = {"Another town"}});
        addStreet(*next, "Lange Straße", {"1", "2", "10"});
        const int old = findNumber("1") ? findNumber("1")->property("house").toMap().value("houseId").toInt() : 0;
        setMaps({package(next)});
        QTRY_COMPARE(numbers(), (QStringList{"1", "10"}));
        QCOMPARE(m_houses->filter(), "1");
        /* a button that was there before */
        m_houses->choose(old);
        QVERIFY(!m_sheet->isVisible());
        /* no map at all, but the houses are still in the world */
        setMaps({});
        QTest::qWait(100);
        QCOMPARE(numbers(), (QStringList{"1", "10"}));
        clickNumber("10");
        QTRY_VERIFY(hasCard());
        QCOMPARE(m_place->label(), "Lange Straße 10, 80331 Neustadt");
    }

    /** Then nobody knows whether a number is missing */
    void damagedMap() {
        const auto map = sampleTown();
        setMaps({package(map)});
        openSearch();
        find("lange strasse 48");
        if (QTest::currentTestFailed()) return;
        map->index.is_broken = true;
        clickRow("Lange Straße");
        QCOMPARE(m_drawer->state(), "numbersOpen");
        QTRY_COMPARE(textOf("housesProblem"), "The map of Sampleland can't be searched");
        QCOMPARE(textOf("missingNumber"), "");
        QVERIFY(!child("nearNumber") && child("middleOfStreet"));
        map->index.is_broken = false;
        clickButton("Try again");
        QTRY_COMPARE(textOf("missingNumber"), "48 isn't in the map");
        QCOMPARE(textOf("housesProblem"), "");
    }

    /** The search of a package at the border can't even be opened, so nobody knows what is on the other side */
    void damagedPackageNearby() {
        const auto map = sampleTown();
        const auto damaged = [&](const GeoCoord &corner) {
            const Map other = IndexMap::package(IndexMap::sampleTown(), "Brokenland", corner, 1);
            const auto package = std::make_shared<RegionPackage>(*other.package());
            package->lacks_search = true;
            return Map(
                std::make_shared<LimitedMap>(other, std::vector{MapUse::Display}),
                {.type = "package", .path = "damaged"}, package);
        };
        /* the street is 100 m away from the border of the first one */
        for (const bool is_near : {true, false}) {
            const auto open = [&](const char *text) {
                init();
                setMaps({package(map), damaged({.lat = is_near ? 48.102 : 49.5, .lng = 11})});
                openSearch();
                find(text);
            };
            open("kurze gasse");
            if (QTest::currentTestFailed()) return;
            clickRow("Kurze Gasse");
            QTRY_VERIFY(hasCard());
            QTest::qWait(300);
            QCOMPARE(textOf("summaryLine"), is_near ? m_place->position() : "No house numbers in the map");
            open("lange strasse 48");
            if (QTest::currentTestFailed()) return;
            clickRow("Lange Straße");
            QCOMPARE(m_drawer->state(), "numbersOpen");
            QTRY_VERIFY(m_houses->isLoaded());
            QCOMPARE(textOf("housesProblem"), is_near ? "The map of Brokenland can't be searched" : "");
            QCOMPARE(textOf("missingNumber"), is_near ? "" : "48 isn't in the map");
            QVERIFY(child("nearNumber"));
        }
    }

    /** The map is removed before it has answered. Then the page must not say that there are no numbers. */
    void removedMap() {
        const auto map = sampleTown();
        setMaps({package(map)});
        openSearch();
        find("lange strasse 48");
        if (QTest::currentTestFailed()) return;
        std::atomic<bool> is_slow = true;
        map->index.asked = [&] {
            for (int i = 0; is_slow && i < 1000; i++) QThread::msleep(1);
        };
        clickRow("Lange Straße");
        QCOMPARE(m_drawer->state(), "numbersOpen");
        setMaps({});
        is_slow = false;
        QTRY_VERIFY(m_houses->isLoaded());
        QVERIFY(!m_houses->isEmpty() && !m_houses->isComplete());
        QCOMPARE(textOf("housesProblem"), "Some house numbers can be missing");
        QCOMPARE(textOf("missingNumber"), "");
        map->index.asked = [] {};
    }

    /** The user goes back before the map has answered, and it is never shown for another street */
    void leavesWhileItIsRead() {
        const auto map = sampleTown();
        addStreet(*map, "Lange Gasse", {"2"});
        setMaps({package(map)});
        openSearch();
        find("lange");
        if (QTest::currentTestFailed()) return;
        std::atomic<bool> is_slow = true;
        map->index.asked = [&] {
            for (int i = 0; is_slow && i < 1000; i++) QThread::msleep(1);
        };
        clickRow("Lange Straße");
        QCOMPARE(m_drawer->state(), "numbersOpen");
        QTRY_VERIFY(m_houses->isSearching() && child("searchingLine"));
        QVERIFY(!m_houses->isLoaded());
        clickButton("md-arrow-back.svg");
        clickRow("Lange Gasse");
        QCOMPARE(m_houses->title(), "Lange Gasse, Neustadt");
        is_slow = false;
        QTRY_COMPARE(numbers(), QStringList{"2"});
        QTRY_VERIFY(!m_houses->isSearching());
        map->index.asked = [] {};
    }

    /** The card opens at once. It only says that there are no numbers if that is known. */
    void streetWithoutNumbers() {
        const auto map = sampleTown();
        const auto broken = IndexMap::sampleTown();
        broken->index.is_broken = true;
        const Map other = IndexMap::package(broken, "Brokenland", {.lat = 47.6, .lng = 11}, 1);
        for (const bool is_known : {true, false}) {
            for (const bool has_number : {true, false}) {
                init();
                setMaps(is_known ? std::vector{package(map)} : std::vector{package(map), other});
                openSearch();
                find(has_number ? "kurze gasse 7" : "kurze gasse");
                if (QTest::currentTestFailed()) return;
                clickRow("Kurze Gasse");
                QCOMPARE(m_drawer->state(), "resultsOpen");
                QTRY_VERIFY(hasCard());
                QCOMPARE(m_place->title(), "Kurze Gasse");
                QTest::qWait(300);
                const QString unknown = has_number ? "No number 7" : "";
                QCOMPARE(m_place->kind(), is_known ? "" : unknown);
                QVERIFY(!m_place->hasNumbers());
                QCOMPARE(textOf("summaryLine"), is_known ? "No house numbers in the map" : m_place->position());
            }
        }
    }

    /** The result is a piece without houses, but another one in the town has some */
    void numbersFromTheCard() {
        const auto map = sampleTown();
        addStreet(*map, "Lange Straße", {"1", "2"}, 48.1012).row.district = "Nord";
        addStreet(*map, "Lange Straße", {}, 48.1202).row.district = "Hafen";
        for (int i = 0; i < 4; i++) addStreet(*map, "Lange Straße", {QString::number(500 + i)}, 48.121 + 0.005 * i);
        const auto restore = useSmallScreen({800, 480});
        const FoundPlace piece = {
            .kind = FoundPlace::Kind::Street,
            .name = "Lange Straße",
            .address = {.street = "Lange Straße", .town = "Neustadt"},
            .town_row = 1,
            .context = "Neustadt",
            .position = {.lat = 48.1202, .lng = 11.501}};
        setMaps({package(map)});
        openSearch();
        find("lange strasse");
        if (QTest::currentTestFailed()) return;
        const Point2i point = from_geo(projection_mg, piece.position).value();
        emit m_controller->results()->placeRequested({point.x, point.y}, "Lange Straße, Neustadt", piece);
        QVERIFY(m_place->isDescribedLater());
        QTRY_VERIFY(hasCard());
        const double height = m_sheet->height();
        QTRY_VERIFY(m_place->hasNumbers());
        QTRY_COMPARE(textOf("summaryLine"), "House number...");
        QCOMPARE(m_sheet->height(), height);
        clickChild("detailsArea");
        QTRY_COMPARE(m_drawer->x(), 0);
        QCOMPARE(m_drawer->state(), "numbersOpen");
        QTRY_VERIFY(numbers().contains("500"));

        /* the page is already behind the card if the user comes from there */
        clickChild("middleOfStreet");
        QTRY_VERIFY(hasCard());
        QTRY_COMPARE(textOf("summaryLine"), "House number...");
        QCOMPARE(m_sheet->height(), height);
        clickChild("detailsArea");
        QTRY_COMPARE(m_drawer->x(), 0);
        QCOMPARE(m_drawer->state(), "numbersOpen");
        clickButton("md-arrow-back.svg");
        QCOMPARE(m_drawer->state(), "resultsOpen");
        QTRY_VERIFY(findRow("Lange Straße"));

        /* a driver has no page, and the card of a house has no numbers */
        clickRow("Lange Straße");
        clickChild("middleOfStreet");
        QTRY_VERIFY(hasCard());
        drive();
        if (QTest::currentTestFailed()) return;
        QVERIFY(!child("detailsArea") && textOf("summaryLine") != "House number...");
    }

    /** All buttons can be touched, and none is outside of the page */
    void fitsOnSmallScreens() {
        for (const QSize size : {QSize(800, 480), QSize(480, 800), QSize(1280, 720)}) {
            init();
            const auto restore = useSmallScreen(size);
            QTRY_COMPARE(m_layout->size().toSize(), size);
            openNumbers();
            if (QTest::currentTestFailed()) return;
            for (int i = 0; i < 2; i++) {
                QTRY_VERIFY(numbers().size() > 5);
                QTest::qWait(300);
                const QRectF page = GuiFixture::rect(child("houseNumbers"));
                for (const QQuickItem *button : buttons()) {
                    const QRectF rect = GuiFixture::rect(button);
                    QVERIFY(rect.width() >= touchSize() && rect.height() >= touchSize());
                    QVERIFY(rect.left() >= page.left() - 0.5 && rect.right() <= page.right() + 0.5);
                }
                QMetaObject::invokeMethod(child("houseNumbers"), "positionViewAtEnd");
            }
            type("48");
            QTRY_VERIFY(child("nearNumber"));
            QTest::qWait(300);
            for (const char *name : {"nearNumber", "middleOfStreet", "missingNumber"}) {
                const QRectF rect = GuiFixture::rect(child(name));
                QVERIFY2(rect.left() >= 0 && rect.right() <= size.width() && rect.width() > 0, name);
                QVERIFY2(!child(name)->property("truncated").toBool(), name);
            }
        }
    }

    /** A page must not wait for the longest street, neither when it opens nor for a letter */
    void hugeStreet() {
        const auto map = IndexMap::sampleTown();
        QStringList numbers;
        for (int i = 1; i <= 20'000; i++) numbers += QString::number(i);
        addStreet(*map, "Lange Straße", numbers);
        setMaps({package(map)});
        openNumbers();
        if (QTest::currentTestFailed()) return;
        /* there is a limit for the time to read them, which can be too short with the tools that check memory */
        for (int i = 0; i < 5 && !m_houses->isComplete(); i++) {
            SignalCounter changes(m_houses, &NavitHousesModel::housesChanged);
            m_houses->search();
            QTRY_VERIFY(changes.count() > 0);
        }
        if (slower > 1 && !m_houses->isComplete()) QSKIP("This computer is too slow for so many houses");
        QVERIFY(m_houses->isComplete() && !m_houses->isEmpty());
        qint64 longest = 0;
        QElapsedTimer timer;
        for (const char *text : {"1", "12", "123", "1234", "", "9", ""}) {
            timer.start();
            m_houses->setFilter(text);
            longest = std::max(longest, timer.elapsed());
            m_gui.window->grabWindow();
        }
        qInfo() << "20,000 houses: at most" << longest << "ms for a letter";
        QVERIFY(longest < 200 * slower);
        /* only the buttons that can be seen are made */
        qsizetype count = 0;
        for (const QQuickItem *item : GuiFixture::findItems(m_drawer, "")) count += item->objectName() == "houseNumber";
        QVERIFY(count > 0 && count < 1000);
    }
};

int main(int argc, char *argv[]) {
    GuiFixture::prepareEnvironment();
    QGuiApplication app(argc, argv);
    GuiFixture::prepareApplication(app);
    TestHouseNumbers test;
    return run_test_part(test);
}

#include "testHouseNumbers.moc"
