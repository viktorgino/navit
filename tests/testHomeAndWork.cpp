/**
 * @file
 * @brief The start page of the search with home and work, in the whole program
 *
 * The file with the places is in testBookmarks.cpp, and all sizes of the pages are in testScreens.cpp.
 */

#include <QSignalSpy>
#include <algorithm>

#include "core/bookmarks_store.h"
#include "core/core_thread.h"
#include "graphics/gui/drivingstate.h"
#include "graphics/gui/placecontroller.h"
#include "graphics/gui/routecontroller.h"
#include "graphics/gui/savedplaces.h"
#include "graphics/gui/searchcontroller.h"
#include "gui_fixture.h"
#include "index_map.h"
#include "test_parts.h"

static const SavedPlace old_home{"Hafenweg 3, 80331 Alphastadt", {48.1020, 11.5020}};
/** So far away from both vehicles that no trip to it ends by itself */
static const SavedPlace far_place{"Trip", {48.1036, 11.5010}};

/** Has nothing, but it takes a moment to see that */
struct SlowMap : MapDriver {
    std::atomic<bool> is_slow = false;

    bool supports(MapUse use) const override { return use == MapUse::Search; }
    std::unique_ptr<ItemReader> read(const std::optional<MapSelection> &) const override {
        if (is_slow) QThread::msleep(600);
        return nullptr;
    }
};

class TestHomeAndWork : public QObject {
    Q_OBJECT

    GuiFixture m_gui;
    Navit *m_navit = nullptr;
    QQuickItem *m_layout = nullptr, *m_drawer = nullptr, *m_field = nullptr, *m_sheet = nullptr;
    SearchController *m_controller = nullptr;
    DrivingState *m_state = nullptr;
    SavedPlaces *m_places = nullptr;
    std::vector<Map> m_binfile; /**< The map of the fixture, it only has the search step by step */

    BookmarksStore &store() const { return m_navit->getBookmarks(); }
    QString file() const { return m_gui.dir.filePath("bookmarks.json"); }
    /** What the program would find after the next start */
    QString savedHome() const {
        const std::optional<SavedPlace> home = BookmarksStore(file()).home();
        return home ? home->label : QString();
    }

    static Map package(const std::shared_ptr<IndexMap> &map = IndexMap::sampleTown()) {
        return IndexMap::package(map, "Sampleland", {.lat = 47.6, .lng = 11}, 1);
    }
    void setMaps(std::vector<Map> maps, bool with_binfile = false) {
        if (with_binfile) maps.insert(maps.end(), m_binfile.begin(), m_binfile.end());
        const bool available = std::ranges::any_of(maps, [](const Map &map) { return map.driver().placeIndex(); });
        const bool others = std::ranges::any_of(maps, [](const Map &map) { return !map.driver().placeIndex(); });
        m_navit->setMaps(MapCollection(std::move(maps)));
        const auto *results = m_controller->results();
        QTRY_VERIFY(results->isAvailable() == available && results->hasOtherMaps() == others);
    }

    QQuickItem *child(const char *name) const {
        /* the buttons of a list only have a parent item */
        for (QQuickItem *item : GuiFixture::findItems(m_layout, "")) {
            if (item->isVisible() && item->objectName() == name) return item;
        }
        return nullptr;
    }
    /** An entry of a menu that is open */
    QQuickItem *findEntry(const QString &text) const {
        for (QQuickItem *item : GuiFixture::findItems(m_gui.window->contentItem(), "QQuickMenuItem")) {
            if (item->isVisible() && item->property("text").toString() == text) return item;
        }
        return nullptr;
    }
    QQuickItem *findRow(const QString &name) const {
        for (QQuickItem *row : GuiFixture::findItems(m_drawer, "PlaceRow")) {
            const bool is_shown =
                row->isVisible() && (GuiFixture::rect(row) & GuiFixture::rect(m_drawer)).height() > row->height() / 2;
            if (is_shown && row->property("name").toString() == name) return row;
        }
        return nullptr;
    }
    /** The text of a place on its button, null if there is no button */
    QString nameOf(const char *kind) const {
        const QQuickItem *tile = child(kind);
        return tile ? tile->property("name").toString() : QString();
    }

    void clickButton(const char *name) {
        m_gui.clickSettled([&] { return m_gui.findButton(name); }, name);
    }
    void clickRow(const char *name) {
        m_gui.clickSettled([&] { return findRow(name); }, name);
    }
    void clickArrow(const char *name) {
        const auto arrow = [&]() -> QQuickItem * {
            QQuickItem *row = findRow(name);
            return row ? GuiFixture::findItems(row, "QQuickMouseArea").last() : nullptr;
        };
        m_gui.clickSettled(arrow, name);
    }
    void clickChild(const char *name, Qt::MouseButton button = Qt::LeftButton) {
        m_gui.clickSettled([&] { return child(name); }, name, button);
    }
    /** The menus are above everything, so nothing else can be clicked at the same time */
    void clickEntry(const char *text) {
        QTRY_VERIFY2(findEntry(text), text);
        QTest::qWait(300); /* it is still opening */
        m_gui.click(findEntry(text));
    }
    void type(const QByteArray &text) const {
        for (const char c : text) QTest::keyClick(m_gui.window, c);
    }
    void clickField() {
        m_gui.clickSettled([&] { return m_field; }, "field");
        QTRY_VERIFY(m_field->hasActiveFocus());
    }
    void openSearch() {
        m_gui.clickSettled(
            [&] { return GuiFixture::findItems(m_gui.findItem("MapNavigationBar"), "QQuickMouseArea").value(0); },
            "search");
        QTRY_COMPARE(m_drawer->x(), 0);
    }
    /** A screen of 7 inches, there are only the small buttons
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
    /** Begin to look for the home like the user does it */
    void chooseHome() {
        openSearch();
        const bool is_set = m_places->home()->isSet();
        QTRY_VERIFY(child("homeTile") || child("homeButton"));
        clickChild(child("homeTile") ? "homeTile" : "homeButton", is_set ? Qt::RightButton : Qt::LeftButton);
        if (is_set) clickEntry("Change home");
        QTRY_VERIFY(isChoosing());
        QTRY_VERIFY(child("choiceTitle"));
        QCOMPARE(child("choiceTitle")->property("text").toString(), "Choose your home");
        QCOMPARE(m_layout->state(), "searchDrawerSearchActive");
        QTRY_COMPARE(m_drawer->width(), m_layout->width());
    }
    bool isChoosing() const {
        const bool ret = m_drawer->property("choosing").toString() == "home";
        return ret && m_controller->property("choosing").toBool();
    }

    /** Where the vehicle goes, also what the core has changed until now */
    QString trip() const {
        CoreThread::run([] {}, true);
        QCoreApplication::processEvents();
        QString ret;
        for (const QString &name : m_layout->findChild<RouteController *>()->destinations()) ret += name + ";";
        return ret;
    }
    void startTrip() {
        struct pcoord end = GuiFixture::place(far_place.geo.lat, far_place.geo.lng);
        m_navit->set_destination(&end, "Trip", 1);
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QVERIFY(QMetaObject::invokeMethod(m_gui.findItem("RoutePreview"), "started"));
        QCOMPARE(m_layout->state(), "");
        QTRY_COMPARE(trip(), "Trip;");
    }

    void drive() {
        QVERIFY(m_navit->setVehicle("Moving"));
        QTRY_VERIFY(m_state->isReduced());
    }
    void park() {
        QVERIFY(m_navit->setVehicle("Parked"));
        QTRY_VERIFY(m_navit->getVehicleState().valid && m_navit->getVehicleState().speed < 1);
        QTRY_VERIFY(!m_state->isReduced());
    }
    QString message() const {
        const QQuickItem *hint = child("placeMessage");
        return hint ? hint->property("text").toString() : QString();
    }
    /** Something is in the way of the file, like a disk that is full */
    void breakFile() {
        QFile::remove(file());
        QVERIFY(QDir().mkpath(file()));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Can't save"));
    }

    /** The rows of a long function. Each half has a function of its own, so that they can be in different parts. */
    static void addButtons(std::initializer_list<const char *> buttons) {
        QTest::addColumn<QString>("button");
        QTest::addColumn<QSize>("size");
        for (const char *button : buttons) {
            for (const QSize size : {QSize(1280, 800), {800, 480}, {480, 800}})
                QTest::addRow("%s, %dx%d", button, size.width(), size.height()) << button << size;
        }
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
        m_state = m_layout->findChild<DrivingState *>();
        m_places = m_layout->findChild<SavedPlaces *>();
        QVERIFY(m_field && m_sheet && m_controller && m_state && m_places);
        const MapCollection maps = m_navit->getMaps();
        m_binfile.assign(maps.all().begin(), maps.all().end());
        /* so high that there is space for the large buttons */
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
        m_layout->setProperty("choosingOnMap", "");
        m_layout->setState("");
        QTRY_VERIFY(!m_drawer->isVisible() && !m_layout->findChild<QQuickItem *>("overlay")->isVisible());
        QTRY_VERIFY(!m_places->home()->isSaving() && !m_places->work()->isSaving());
        if (QFileInfo(file()).isDir()) QVERIFY(QDir().rmdir(file()));
        QVERIFY(store().setHome({}) && store().setWork({}));
        store().clearRecents();
        store().addRecent({"Recent place", {48.1005, 11.5010}});
        while (!store().favourites().isEmpty()) store().removeFavourite(0);
        store().addFavourite({"Favourite place", {48.1006, 11.5010}});
        QTRY_VERIFY(!m_places->home()->isSet() && !m_places->work()->isSet());
        setMaps({package()}, true);
        for (QObject *timer : m_layout->findChild<QQuickItem *>("placeMessage")->findChildren<QObject *>()) {
            if (timer->inherits("QQmlTimer")) QMetaObject::invokeMethod(timer, "stop");
        }
        QCOMPARE(message(), "");
        CoreThread::run([this] { m_navit->setFollowVehicle(true); }, true);
    }

    /** A place is only saved, however the user gets to it. There is a trip that must stay as it is. */
    void savesHome_data() {
        QTest::addColumn<QString>("label"); /**< How it begins */
        QTest::addColumn<double>("lat");
        QTest::newRow("result") << "Neue Straße 7, Neustadt" << 48.1019;
        QTest::newRow("arrow of a result") << "Neue Straße 7, Neustadt" << 48.1019;
        QTest::newRow("enter") << "Neue Straße 7, Neustadt" << 48.1019;
        QTest::newRow("town") << "Neudorf 12" << 48.1036;
        QTest::newRow("petrol station") << "Mill Garage" << 48.1026;
        QTest::newRow("list of a category") << "Mill Garage" << 48.1026;
        QTest::newRow("arrow in the list") << "Mill Garage" << 48.1026;
        QTest::newRow("recent place") << "Recent place" << 48.1005;
        QTest::newRow("favourite") << "Favourite place" << 48.1006;
        QTest::newRow("my position") << "" << 48.1012;
        QTest::newRow("map") << "" << 0.;
        QTest::newRow("steps") << "Hafenweg 1, 80331 Alphastadt" << 0.;
        QTest::newRow("steps, town") << "80331 Alphastadt" << 0.;
    }
    void savesHome() {
        QFETCH(QString, label);
        QFETCH(double, lat);
        const QString way = QTest::currentDataTag();
        const bool is_result = way.contains("result") || way == "enter";
        const bool is_list = way.contains("list");
        if (way.startsWith("steps")) setMaps({}, true);
        startTrip();
        chooseHome();
        if (QTest::currentTestFailed()) return;
        QSignalSpy trips(m_layout->findChild<RouteController *>(), SIGNAL(destinationsChanged()));

        if (is_result || is_list || way == "town" || way == "petrol station") {
            clickField();
            const char *text = is_result ? "neue strasse 7" : way == "town" ? "neudorf 12" : "petrol";
            type(text);
            QTRY_COMPARE(m_controller->results()->searchedText(), text);
            QTRY_VERIFY(!m_controller->results()->isSearching());
        }
        if (is_list) {
            clickChild("category");
            QCOMPARE(m_drawer->state(), "poiView");
            QTRY_VERIFY(m_controller->pois()->isComplete());
        }
        if (way == "result")
            clickRow("Neue Straße 7");
        else if (way == "arrow of a result")
            clickArrow("Neue Straße 7");
        else if (way == "enter")
            QTest::keyClick(m_gui.window, Qt::Key_Return);
        else if (way == "town")
            clickRow("Neudorf 12");
        else if (way == "arrow in the list")
            clickArrow("Mill Garage");
        else if (is_list || way == "petrol station")
            clickRow("Mill Garage");
        else if (way == "recent place")
            clickRow("Recent place");
        else if (way == "favourite") {
            m_gui.clickSettled([&] { return GuiFixture::findItems(m_drawer, "QQuickTabButton").value(1); }, "tab");
            clickRow("Favourite place");
        }
        else if (way == "my position")
            clickButton("My position");
        else if (way == "map") {
            clickButton("Choose on the map");
            QTRY_VERIFY(!m_drawer->isVisible());
            QCOMPARE(m_layout->state(), "mapControlsVisible");
            QTest::qWait(300);
            QTest::mousePress(m_gui.window, Qt::LeftButton, {}, {640, 300});
            QTRY_VERIFY(m_sheet->isVisible());
            QTest::mouseRelease(m_gui.window, Qt::LeftButton, {}, {640, 300});
            /* nothing else can be done with it */
            QVERIFY(!m_gui.findButton("Navigate") && !m_gui.findButton("Save") && !m_gui.findButton("More"));
            clickButton("Save as home");
        }
        else {
            clickField();
            /* the country of this PC is there already */
            m_controller->addresses()->setProperty("currentSearchType", 0);
            type("ger");
            clickRow("Germany");
            type("al");
            clickRow("Alphastadt");
            if (way == "steps, town") {
                clickButton("md-arrow-forward.svg");
            }
            else {
                type("haf");
                clickRow("Hafenweg");
                clickRow("1");
            }
        }

        QTRY_VERIFY(m_places->home()->isSet());
        QTRY_COMPARE(message(), "Home is saved");
        QVERIFY2(m_places->home()->label().startsWith(label), qPrintable(m_places->home()->label()));
        QVERIFY(!m_places->home()->label().isEmpty());
        QCOMPARE(savedHome(), m_places->home()->label());
        if (lat > 0) QVERIFY(std::abs(store().home()->geo.lat - lat) < 0.0002);

        /* back on the start page */
        QTRY_COMPARE(m_layout->state(), "searchDrawerOpen");
        QCOMPARE(m_drawer->state(), "");
        QCOMPARE(m_drawer->property("choosing").toString(), "");
        QCOMPARE(m_layout->property("choosingOnMap").toString(), "");
        QCOMPARE(m_controller->property("choosing").toBool(), false);
        QTRY_COMPARE(nameOf("homeTile"), "Home");
        QCOMPARE(child("homeTile")->property("detail").toString(), m_places->home()->label());
        QCOMPARE(m_field->property("text").toString(), "");
        QVERIFY(!m_sheet->isVisible());
        QCOMPARE(trip(), "Trip;");
        QCOMPARE(trips.size(), 0);
        QCOMPARE(m_places->work()->isSet(), false);
    }

    void usesHomeAndWork() {
        QVERIFY(store().setHome(old_home));
        openSearch();
        QTRY_COMPARE(nameOf("homeTile"), "Home");
        QCOMPARE(nameOf("workTile"), "Set work");
        clickChild("homeTile");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QTRY_COMPARE(trip(), old_home.label + ";");

        /* the other one */
        m_layout->setState("");
        openSearch();
        clickChild("workTile");
        QTRY_COMPARE(m_drawer->property("choosing").toString(), "work");
        QCOMPARE(child("choiceTitle")->property("text").toString(), "Choose where you work");
        clickRow("Recent place");
        QTRY_COMPARE(message(), "Work is saved");
        QCOMPARE(m_places->home()->label(), old_home.label);
        QCOMPARE(m_places->work()->label(), "Recent place");
        clickChild("workTile");
        QTRY_COMPARE(trip(), "Recent place;");
    }

    /** The menu has the same entries as the one of the places below it */
    void menuOfHome() {
        QVERIFY(store().setHome(old_home));
        startTrip();
        openSearch();
        clickChild("homeTile", Qt::RightButton);
        clickEntry("Add a stop");
        QTRY_COMPARE(m_gui.destinationCount(), 2);
        QVERIFY(trip().contains(old_home.label));
    }

    void asksBeforeItReplacesHome() {
        QVERIFY(store().setHome(old_home));
        QTRY_VERIFY(m_places->home()->isSet());
        chooseHome();
        if (QTest::currentTestFailed()) return;
        clickRow("Recent place");
        QTRY_VERIFY(child("placeQuestion"));
        const auto texts = GuiFixture::findItems(child("placeQuestion"), "QQuickText");
        QCOMPARE(texts.value(0)->property("text").toString(), "Replace home, Hafenweg 3, 80331 Alphastadt?");
        /* the second tap isn't an answer */
        QTest::mouseClick(m_gui.window, Qt::LeftButton, {}, {5, 5});
        QVERIFY(child("placeQuestion"));
        QTRY_VERIFY(!m_gui.isSettling());
        clickButton("Cancel");
        QVERIFY(!child("placeQuestion"));
        QVERIFY(isChoosing());
        QCOMPARE(savedHome(), old_home.label);

        clickRow("Recent place");
        QTRY_VERIFY(child("placeQuestion"));
        QTest::keyClick(m_gui.window, Qt::Key_Escape);
        QVERIFY(!child("placeQuestion"));
        QVERIFY(isChoosing());

        clickRow("Recent place");
        QTRY_VERIFY(child("placeQuestion"));
        clickButton("Replace");
        QTRY_COMPARE(message(), "Home is saved");
        QCOMPARE(savedHome(), "Recent place");
        QTRY_COMPARE(child("homeTile")->property("detail").toString(), "Recent place");

        /* there is nothing to ask for the same place */
        clickChild("homeTile", Qt::RightButton);
        clickEntry("Change home");
        clickRow("Recent place");
        QTRY_COMPARE(m_drawer->property("choosing").toString(), "");
        QVERIFY(!child("placeQuestion"));
        QCOMPARE(m_gui.destinationCount(), 0);
    }

    /** Somebody taps twice, and the second tap isn't for what has come below the finger */
    void ignoresTheSecondTap_data() { addButtons({"My position", "Save as home", "Replace"}); }
    void ignoresTheSecondTap() {
        QFETCH(QString, button);
        QFETCH(QSize, size);
        for (int i = 0; i < 12; i++) store().addRecent({QString("Place %1").arg(i), {48.1005 + 0.0001 * i, 11.5010}});
        const bool is_menu = button.startsWith("Delete"), is_question = button == "Replace" || button == "Cancel";
        const bool is_set = is_menu || is_question;
        if (is_set) QVERIFY(store().setHome(old_home));
        QTRY_COMPARE(m_places->home()->isSet(), is_set);
        startTrip();
        std::optional<decltype(useSmallScreen({}))> small;
        if (size.width() < 1280) small.emplace(useSmallScreen(size));
        if (is_menu) {
            openSearch();
            QTRY_VERIFY(child("homeTile") || child("homeButton"));
            if (button == "Delete")
                clickChild(child("homeTile") ? "homeTile" : "homeButton", Qt::RightButton);
            else
                m_gui.clickSettled([&] { return findRow("Place 11"); }, "Place 11", Qt::RightButton);
            QTRY_VERIFY(findEntry("Delete"));
        }
        else {
            chooseHome();
            if (QTest::currentTestFailed()) return;
            if (is_question) {
                clickRow("Place 11");
                QTRY_VERIFY(child("placeQuestion"));
            }
            else if (button == "Save as home") {
                clickButton("Choose on the map");
                const struct pcoord c = GuiFixture::place(48.1004, 11.502);
                QVERIFY(QMetaObject::invokeMethod(m_layout, "openPlace", QVariant(QPoint(c.x, c.y)), QVariant("Zoo")));
            }
        }
        const auto find = [&]() -> QQuickItem * {
            return is_menu ? findEntry("Delete") : m_gui.findButton(button.toUtf8().constData());
        };
        QTRY_VERIFY(find() && !m_gui.isSettling());
        QTest::qWait(300);
        m_gui.window->grabWindow();
        const QPoint finger = GuiFixture::rect(find()).center().toPoint();
        QTest::mouseClick(m_gui.window, Qt::LeftButton, {}, finger);
        /* the button isn't there any more */
        QTRY_VERIFY(!find());
        QTest::qWait(50);
        QTest::mouseClick(m_gui.window, Qt::LeftButton, {}, finger);
        QTest::qWait(500);
        QCOMPARE(trip(), "Trip;");
        QCOMPARE(m_layout->state(), button == "Cancel" ? "searchDrawerSearchActive" : "searchDrawerOpen");
        QCOMPARE(m_drawer->state(), button == "Cancel" ? "textOpen" : "");
        QCOMPARE(m_drawer->property("choosing").toString(), button == "Cancel" ? "home" : "");
        QCOMPARE(m_places->home()->isSet(), button != "Delete");
        QCOMPARE(m_places->home()->label() == old_home.label, button == "Cancel" || button == "Delete recent");
        QVERIFY(!child("placeQuestion"));
    }
    void ignoresTheSecondTapInMenus_data() { addButtons({"Cancel", "Delete", "Delete recent"}); }
    void ignoresTheSecondTapInMenus() { ignoresTheSecondTap(); }

    /** It takes a moment to find the address of the vehicle. Until then the user can choose something else. */
    void forgetsMyPosition_data() {
        QTest::addColumn<bool>("is_set");
        QTest::addColumn<bool>("other_place"); /**< or he begins to type */
        QTest::newRow("another place") << true << true;
        QTest::newRow("type, home isn't set") << false << false;
        QTest::newRow("type, home is set") << true << false;
    }
    void forgetsMyPosition() {
        QFETCH(bool, is_set);
        QFETCH(bool, other_place);
        const auto slow = std::make_shared<SlowMap>();
        setMaps({package(), Map(slow, {})}, true);
        if (is_set) QVERIFY(store().setHome(old_home));
        QTRY_COMPARE(m_places->home()->isSet(), is_set);
        chooseHome();
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY(m_gui.findButton("My position") && findRow("Recent place") && !m_gui.isSettling());
        QTest::qWait(300);
        slow->is_slow = true;
        m_gui.click(m_gui.findButton("My position"));
        m_gui.click(other_place ? findRow("Recent place") : m_field);
        QCOMPARE(child("placeQuestion") != nullptr, other_place);
        QTest::qWait(1200); /* it is found after 0.6 s, and nobody waits longer than 1 s */
        QCOMPARE(child("placeQuestion") != nullptr, other_place);
        QVERIFY(isChoosing());
        QCOMPARE(savedHome(), is_set ? old_home.label : "");
        if (!other_place) return;
        clickButton("Replace");
        QTRY_COMPARE(message(), "Home is saved");
        QCOMPARE(savedHome(), "Recent place");
    }

    void deletesHome() {
        QVERIFY(store().setHome(old_home) && store().setWork(old_home));
        openSearch();
        clickChild("homeTile", Qt::RightButton);
        clickEntry("Delete");
        QTRY_COMPARE(message(), "Home is deleted");
        QTRY_COMPARE(nameOf("homeTile"), "Set home");
        QCOMPARE(nameOf("workTile"), "Work");
        QCOMPARE(savedHome(), "");
        QCOMPARE(BookmarksStore(file()).work()->label, old_home.label);

        clickChild("homeTile");
        clickRow("Recent place");
        QTRY_COMPARE(savedHome(), "Recent place");
        QTRY_COMPARE(nameOf("homeTile"), "Home");
    }

    /** A long press is the only way for a finger */
    void longPress() {
        QVERIFY(store().setHome(old_home));
        const auto finished = useSmallScreen({800, 480});
        openSearch();
        QTRY_VERIFY(child("homeButton") && child("workButton"));
        QVERIFY(!child("homeTile"));
        QTRY_VERIFY(!m_gui.isSettling());
        QTest::qWait(300);
        const QPoint finger = GuiFixture::rect(child("homeButton")).center().toPoint();
        QTest::mousePress(m_gui.window, Qt::LeftButton, {}, finger);
        QTRY_VERIFY(findEntry("Change home"));
        QTest::mouseRelease(m_gui.window, Qt::LeftButton, {}, finger);
        QCOMPARE(m_gui.destinationCount(), 0);
        QVERIFY(findEntry("Change home"));
        clickEntry("Delete");
        QTRY_COMPARE(savedHome(), "");
        /* and the other one can be set */
        clickChild("workButton");
        QTRY_COMPARE(m_drawer->property("choosing").toString(), "work");
    }

    void leavesWithoutSaving_data() {
        QTest::addColumn<QString>("way");
        for (const char *way :
             {"back", "back from the results", "back from the list", "close", "escape", "beside", "drive",
              "drive with a finger", "map, cancel", "map, search", "map, drive"})
            QTest::newRow(way) << way;
    }
    void leavesWithoutSaving() {
        QFETCH(QString, way);
        startTrip();
        chooseHome();
        if (QTest::currentTestFailed()) return;
        if (way.contains("from")) {
            clickField();
            type("petrol");
            QTRY_VERIFY(findRow("Mill Garage"));
        }
        if (way == "back from the list") {
            clickChild("category");
            QCOMPARE(m_drawer->state(), "poiView");
            clickButton("md-arrow-back.svg");
            QCOMPARE(m_drawer->state(), "resultsOpen");
            QVERIFY(isChoosing());
        }

        if (way.startsWith("back"))
            clickButton("md-arrow-back.svg");
        else if (way == "close")
            clickButton("md-close.svg");
        else if (way == "escape") {
            clickField();
            QTest::keyClick(m_gui.window, Qt::Key_Escape);
        }
        else if (way == "beside") {
            QVERIFY(QMetaObject::invokeMethod(m_drawer, "closeDrawer"));
        }
        else if (way == "drive")
            drive();
        else if (way == "drive with a finger") {
            QTRY_VERIFY(findRow("Recent place") && !m_gui.isSettling());
            QTest::qWait(300);
            const QPoint finger = GuiFixture::rect(findRow("Recent place")).center().toPoint();
            QTest::mousePress(m_gui.window, Qt::LeftButton, {}, finger);
            QVERIFY(findRow("Recent place")->property("pressed").toBool());
            drive();
            QTest::mouseRelease(m_gui.window, Qt::LeftButton, {}, finger);
        }
        else {
            clickButton("Choose on the map");
            QTRY_VERIFY(!m_drawer->isVisible());
            QCOMPARE(m_layout->property("choosingOnMap").toString(), "home");
            QVERIFY(child("cancelHint"));
            QTest::qWait(300);
            if (way == "map, cancel") {
                clickChild("cancelHint");
            }
            else if (way == "map, search") {
                openSearch();
            }
            else {
                const QPoint place(640, 300);
                QTest::mousePress(m_gui.window, Qt::LeftButton, {}, place);
                QTRY_VERIFY(m_sheet->isVisible());
                QTest::mouseRelease(m_gui.window, Qt::LeftButton, {}, place);
                drive();
                QVERIFY(!m_sheet->isVisible());
            }
            QCOMPARE(m_layout->property("choosingOnMap").toString(), "");
        }
        QTest::qWait(300);
        QVERIFY(!isChoosing());
        QCOMPARE(m_drawer->property("choosing").toString(), "");
        QCOMPARE(m_controller->property("choosing").toBool(), false);
        QCOMPARE(m_controller->results()->text(), "");
        QCOMPARE(savedHome(), "");
        QVERIFY(!m_places->home()->isSet() && !m_places->home()->isSaving());
        QCOMPARE(message(), "");
        QCOMPARE(trip(), "Trip;");

        /* a place is a destination again */
        if (way.startsWith("map") || m_state->isReduced()) return;
        if (m_layout->state().isEmpty()) openSearch();
        clickRow("Recent place");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QTRY_COMPARE(trip(), "Recent place;");
    }

    /** The driver only sees what he can use */
    void whileDriving() {
        QVERIFY(store().setWork(far_place));
        drive();
        openSearch();
        QTRY_VERIFY(child("workTile") || child("workButton"));
        QVERIFY(!child("homeTile") && !child("homeButton"));
        const char *name = child("workTile") ? "workTile" : "workButton";
        clickChild(name, Qt::RightButton);
        QTest::qWait(100);
        QVERIFY(!findEntry("Delete") && !findEntry("Change work"));
        clickChild(name);
        QTRY_COMPARE(trip(), "Trip;");
    }

    /** The question is gone, too, and nobody has said yes */
    void drivesAwayFromTheQuestion() {
        QVERIFY(store().setHome(old_home));
        QTRY_VERIFY(m_places->home()->isSet());
        chooseHome();
        if (QTest::currentTestFailed()) return;
        clickRow("Recent place");
        QTRY_VERIFY(child("placeQuestion"));
        drive();
        QVERIFY(!child("placeQuestion"));
        QVERIFY(!isChoosing());
        QCOMPARE(savedHome(), old_home.label);
        QCOMPARE(m_gui.destinationCount(), 0);
    }

    void tellsThatItIsNotSaved() {
        chooseHome();
        if (QTest::currentTestFailed()) return;
        breakFile();
        if (QTest::currentTestFailed()) return;
        QSignalSpy changed(m_places->home(), SIGNAL(changed()));
        clickRow("Recent place");
        QTRY_COMPARE(message(), "Home couldn't be saved");
        QCOMPARE(changed.size(), 0);
        QVERIFY(!m_places->home()->isSet() && !m_places->home()->isSaving());
        QTRY_COMPARE(nameOf("homeTile"), "Set home");

        /* the old one stays */
        QVERIFY(QDir().rmdir(file()));
        QVERIFY(store().setHome(old_home));
        QTRY_COMPARE(nameOf("homeTile"), "Home");
        breakFile();
        clickChild("homeTile", Qt::RightButton);
        clickEntry("Delete");
        QTRY_COMPARE(message(), "Home couldn't be deleted");
        QCOMPARE(nameOf("homeTile"), "Home");
    }

    /** The interface goes on while the file is written, and the last change wins */
    void savesInOrder() {
        breakFile();
        if (QTest::currentTestFailed()) return;
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Can't save"));
        QSignalSpy failed(m_places->home(), SIGNAL(failed(bool)));
        QSignalSpy saved(m_places->home(), SIGNAL(saved()));
        const struct pcoord c = GuiFixture::place(48.1, 11.5);
        QElapsedTimer passed;
        passed.start();
        m_places->home()->set("First", {c.x, c.y});
        m_places->home()->set("Second", {c.x, c.y});
        QVERIFY(m_places->home()->isSaving());
        QVERIFY(!m_places->home()->isSet());
        QVERIFY2(passed.elapsed() < 100, qPrintable(QString::number(passed.elapsed())));
        QTRY_COMPARE(failed.size(), 2);
        QVERIFY(!m_places->home()->isSaving());

        QVERIFY(QDir().rmdir(file()));
        for (int i = 0; i < 20; i++) m_places->home()->set(QString("Place %1").arg(i), {c.x, c.y});
        QTRY_COMPARE(saved.size(), 20);
        QCOMPARE(m_places->home()->label(), "Place 19");
        QCOMPARE(savedHome(), "Place 19");
    }

    /** The card of a place */
    void savesFromTheCard() {
        const struct pcoord c = GuiFixture::place(48.1004, 11.502);
        QVERIFY(QMetaObject::invokeMethod(m_layout, "openPlace", QVariant(QPoint(c.x, c.y)), QVariant("")));
        clickButton("More");
        const QRectF rect = GuiFixture::rect(m_sheet);
        clickButton("Save as work");
        QTRY_COMPARE(message(), "Work is saved");
        QVERIFY(m_places->work()->label().startsWith("Hauptstra\u00dfe"));
        QVERIFY(m_sheet->isVisible());
        QVERIFY(m_gui.findButton("Navigate"));
        QCOMPARE(GuiFixture::rect(m_sheet), rect);

        QVERIFY(QMetaObject::invokeMethod(m_layout, "openPlace", QVariant(QPoint(c.x, c.y + 500)), QVariant("Zoo")));
        clickButton("More");
        clickButton("Save as work");
        QTRY_VERIFY(child("placeQuestion"));
        clickButton("Replace");
        QTRY_COMPARE(m_places->work()->label(), "Zoo");
        QCOMPARE(m_gui.destinationCount(), 0);

        /* nobody can change it while driving */
        QTRY_VERIFY(!m_gui.isSettling());
        clickButton("More");
        QVERIFY(m_gui.findButton("Save as home"));
        drive();
        QVERIFY(!m_gui.findButton("Save as home") && !m_gui.findButton("More") && m_gui.findButton("Save"));
    }

    void settings() {
        QQuickItem *menu = m_gui.findItem("MenuDrawer");
        const auto open = [&](const char *action) {
            m_layout->setState("menuDrawerOpen");
            QVERIFY(QMetaObject::invokeMethod(
                menu, "menuItemClicked", QVariant("Title"), QVariant(action), QVariant(), QVariant(0)));
        };
        open("chooseHome");
        QTRY_VERIFY(isChoosing());
        QVERIFY(!menu->isVisible() || m_layout->state() == "searchDrawerSearchActive");
        clickRow("Recent place");
        QTRY_COMPARE(savedHome(), "Recent place");
        open("deleteHome");
        QTRY_COMPARE(savedHome(), "");
        QTRY_COMPARE(message(), "Home is deleted");
    }

    /** Only what the maps have. The kinds are typed ones, so the list has the same places as for the word. */
    void categories() {
        setMaps({package()});
        openSearch();
        QTRY_VERIFY(m_gui.findButton("gasoline_pump"));
        QVERIFY(!m_gui.findButton("charging_station_with_bolt") && !m_gui.findButton("hospital_h"));
        clickButton("gasoline_pump");
        QCOMPARE(m_drawer->state(), "poiView");
        QTRY_VERIFY(findRow("Harbour Fuels") && findRow("Mill Garage"));
        QVERIFY(findRow("Mill Garage")->property("icon").toUrl().fileName().startsWith("gasoline_pump-"));
        clickButton("md-arrow-back.svg");
        QTRY_VERIFY(m_gui.findButton("gasoline_pump"));

        const auto map = IndexMap::sampleTown();
        const auto add = [&](const char *tag, const char *name) {
            PlaceIndex::Row row;
            row.type = PlaceIndex::Type::Poi;
            row.tag = tag;
            row.names = {name};
            row.position = {.lat = 48.1014, .lng = 11.5012};
            map->index.add(std::move(row));
        };
        add("amenity=charging_station", "Alpha Charge");
        add("amenity=hospital", "Alpha Hospital");
        add("amenity=dentist", "Dr. Dent");
        setMaps({package(map)});
        QTRY_VERIFY(m_gui.findButton("charging_station_with_bolt") && m_gui.findButton("hospital_h"));

        /* the page with all of them, and back to it */
        clickChild("allCategories");
        QCOMPARE(m_drawer->state(), "categories");
        clickRow("Hospitals");
        QTRY_VERIFY(findRow("Alpha Hospital"));
        QVERIFY(!findRow("Mill Garage"));
        clickButton("md-arrow-back.svg");
        QCOMPARE(m_drawer->state(), "categories");
        clickRow("Points of Interest");
        QTRY_VERIFY(findRow("Dr. Dent"));
        QVERIFY(findRow("Dr. Dent")->property("icon").toUrl().fileName().startsWith("molar_tooth-"));
        clickButton("md-arrow-back.svg");
        QTRY_VERIFY(findRow("Hospitals"));
        clickButton("md-arrow-back.svg");
        QCOMPARE(m_drawer->state(), "");
        QTRY_VERIFY(child("allCategories"));

        /* other maps can't tell what they have */
        setMaps({}, true);
        QTRY_VERIFY(m_gui.findButton("gasoline_pump") && m_gui.findButton("hospital_h"));
        setMaps({});
        QTRY_VERIFY(!m_gui.findButton("gasoline_pump") && !child("allCategories"));
    }

    /** The map is only behind the drawer */
    void categoriesAroundTheVehicle() {
        openSearch();
        QTRY_VERIFY(m_gui.findButton("gasoline_pump"));
        clickButton("gasoline_pump");
        QTRY_VERIFY(m_controller->pois()->isComplete() && findRow("Harbour Fuels"));
        /* the vehicle is 150 m beside it */
        const int distance = findRow("Harbour Fuels")->property("distance").toString().section(' ', 0, 0).toInt();
        QVERIFY2(std::abs(distance - 150) <= 20, qPrintable(QString::number(distance)));
    }

    void cleanupTestCase() {
        QVERIFY2(m_gui.warnings.isEmpty(), qPrintable(m_gui.warnings.join('\n')));
        /* the program ends right after somebody has saved a place, and the disk has a problem for a moment */
        QTRY_VERIFY(!m_places->home()->isSaving() && !m_places->work()->isSaving());
        if (!QFileInfo(file()).isDir()) QFile::remove(file());
        QVERIFY(QDir().mkpath(file()));
        const struct pcoord c = GuiFixture::place(48.1, 11.5);
        m_places->home()->set("Last home", {c.x, c.y});
        m_places->work()->set("Last work", {c.x, c.y});
        QTest::qSleep(50);
        QVERIFY(QDir().rmdir(file()));
        m_gui.stop();
        QCOMPARE(savedHome(), "Last home");
        QCOMPARE(BookmarksStore(file()).work()->label, "Last work");
    }
};

int main(int argc, char *argv[]) {
    GuiFixture::prepareEnvironment();
    QGuiApplication app(argc, argv);
    GuiFixture::prepareApplication(app);
    TestHomeAndWork test;
    return run_test_part(test);
}

#include "testHomeAndWork.moc"
