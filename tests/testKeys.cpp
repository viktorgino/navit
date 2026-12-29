/**
 * @file
 * @brief The user interface with a knob, with the keys of a car, and with a keyboard. Nothing is touched here.
 */

#include <QScopeGuard>
#include <QSignalSpy>
#include <QStyleHints>
#include <QWheelEvent>

#include "graphics/gui/drivingstate.h"
#include "graphics/gui/keynavigator.h"
#include "graphics/gui/linkcontroller.h"
#include "graphics/gui/navigationstate.h"
#include "graphics/gui/onscreenkeyboard.h"
#include "graphics/gui/returntimer.h"
#include "graphics/gui/routecontroller.h"
#include "graphics/gui/searchcontroller.h"
#include "gui_fixture.h"
#include "indexed_package.h"
#include "test_parts.h"

class TestKeys : public QObject {
    Q_OBJECT

    GuiFixture m_gui;
    KeyNavigator *m_keys = nullptr;
    QList<QRectF> m_places; /**< See isSettled() */
    QElapsedTimer m_rests;

    QString state() const { return m_gui.layout->property("state").toString(); }
    QObject *map() const { return m_gui.layout->property("navit1").value<QObject *>(); }
    QQuickItem *drawer() const { return m_gui.findItem("SearchDrawer"); }
    QQuickItem *field() const { return GuiFixture::findItems(drawer(), "QQuickTextField").value(0); }

    void key(Qt::Key key, int count = 1) {
        for (int i = 0; i < count; i++) {
            QTest::keyClick(m_gui.window, key);
            QCoreApplication::processEvents();
        }
    }
    /** What somebody would read below the frame */
    static QString nameOf(const QQuickItem *item) {
        for (const QQuickItem *it = item; it && it->window(); it = it->parentItem()) {
            for (const char *name : {"text", "name", "icon"}) {
                const QVariant value = it->property(name);
                const QString text = value.typeId() == QMetaType::QUrl ? value.toUrl().fileName() : value.toString();
                if (!text.isEmpty()) return text;
            }
            if (it->property("modelData").isValid()) {
                const QVariantMap key = it->property("modelData").toMap();
                if (key.contains("label")) return key["label"].toString() + key["action"].toString();
            }
            for (const char *type : {"PlainText", "Icon"}) {
                for (const QQuickItem *part : GuiFixture::findItems(it->parentItem(), type)) {
                    const QString text =
                        part->property("text").toString() + part->property("source").toUrl().fileName();
                    if (part->isVisible() && !text.isEmpty()) return text;
                }
            }
        }
        return item ? item->objectName() : QString("nothing");
    }
    QString current() const { return nameOf(m_keys->current()); }
    /** Everything has its place, and the frame is there if there is something to use */
    bool isSettled() {
        m_gui.window->grabWindow();
        const bool moves = std::ranges::any_of(
            GuiFixture::findItems(m_gui.layout, "QQuickStackView"),
            [](const QQuickItem *pages) { return pages->isVisible() && pages->property("busy").toBool(); });
        /* the map can still be on its way to the zoom of another vehicle */
        QList<QRectF> places{m_keys->frame(), QRectF(0, 0, m_gui.view().scale(), 0)};
        for (const char *panel :
             {"MapNavigationBar", "SearchDrawer", "MenuDrawer", "RoutePreview", "PlaceSheet", "TourSheet", "KeyPad"}) {
            const QQuickItem *item = m_gui.findItem(panel);
            places << (item->isVisible() ? GuiFixture::rect(item) : QRectF());
        }
        const bool is_same = places == m_places;
        m_places = places;
        /* somebody who uses keys always has a place in a drawer */
        const bool is_lost = m_keys->isUsed() && !m_keys->current() && state() != "" && state() != "mapControlsVisible";
        if (moves || m_gui.isSettling() || !is_same || is_lost) m_rests.start();
        return m_rests.isValid() && m_rests.elapsed() > 150;
    }
    void settle() {
        m_rests.invalidate();
        m_places.clear();
        QTRY_VERIFY(isSettled());
    }

    /** Turn the knob until something has the frame */
    void turnTo(const QString &name, Qt::Key key = Qt::Key_Tab) {
        settle();
        QStringList seen;
        for (const Qt::Key turn : {key, key == Qt::Key_Tab ? Qt::Key_Backtab : Qt::Key_Tab}) {
            const QQuickItem *last = nullptr;
            while (!current().startsWith(name) && m_keys->current() != last) {
                last = m_keys->current();
                seen << current();
                QTest::keyClick(m_gui.window, turn);
            }
        }
        QVERIFY2(current().startsWith(name), qPrintable(name + ": " + seen.join(", ")));
        checkFrame();
    }
    void choose(const QString &name, Qt::Key key = Qt::Key_Tab) {
        turnTo(name, key);
        if (QTest::currentTestFailed()) return;
        this->key(Qt::Key_Select);
    }
    /** It is around the item, and all of it is on the screen */
    void checkFrame() {
        m_gui.window->grabWindow();
        const auto *frame = m_gui.window->findChild<QQuickItem *>("focusFrame");
        QVERIFY(frame && frame->isVisible());
        const QRectF rect = GuiFixture::rect(frame);
        QVERIFY(QRectF(QPointF(), m_gui.window->size()).contains(rect));
        QVERIFY2(rect.contains(GuiFixture::rect(m_keys->current()).center()), qPrintable(current()));
    }

    /** The rows of a long list are deleted when they aren't visible any more, so this is what is known about them later
     */
    static QString placeOf(const QQuickItem *item) {
        const QQuickItem *list = GuiFixture::listOf(item);
        const auto *content = list ? list->property("contentItem").value<QQuickItem *>() : nullptr;
        const QRectF all(QPointF(), item->size());
        const QRectF rect = content ? item->mapRectToItem(content, all) : item->mapRectToScene(all);
        return nameOf(item) + QDebug::toString(rect.toRect());
    }
    /** Turn the knob to the left until nothing is before it, and then to the right through all of it */
    QSet<QString> visitAll() {
        const auto turn = [&](Qt::Key key, const auto &visit) {
            QRectF last;
            for (int i = 0; i < 400; i++) {
                const QQuickItem *before = m_keys->current();
                last = m_keys->frame();
                /* rows of a long list are left out if the knob is turned fast */
                const QQuickItem *list = key == Qt::Key_Tab ? GuiFixture::listOf(before) : nullptr;
                if (list && list->property("contentHeight").toDouble() > 3 * list->height()) QTest::qWait(100);
                QTest::keyClick(m_gui.window, key);
                visit(m_keys->current());
                if (m_keys->current() == before && m_keys->frame() == last) return true;
            }
            return false;
        };
        QSet<QString> ret;
        if (!turn(Qt::Key_Backtab, [](const QQuickItem *) {})) return ret;
        const auto add = [&](const QQuickItem *item) {
            if (item) ret << placeOf(item);
        };
        add(m_keys->current());
        turn(Qt::Key_Tab, add);
        return ret;
    }
    /** Whatever can be touched on this page also gets the frame */
    void checkPage(const char *page) {
        settle();
        QSet<QString> expected;
        for (const QQuickItem *item : m_gui.touchable()) expected << placeOf(item);
        QVERIFY2(!expected.isEmpty(), page);
        const QStringList missing = (expected - visitAll()).values();
        QVERIFY2(missing.isEmpty(), qPrintable(QString("%1: %2").arg(page, missing.join(", "))));
    }

    static std::shared_ptr<MemoryPlaceIndex> places() {
        auto ret = std::make_shared<MemoryPlaceIndex>();
        const auto add = [&](const char *tag, const QByteArray &name, double lng) {
            PlaceIndex::Row row;
            row.type = PlaceIndex::Type::Poi;
            row.tag = tag;
            row.names = {name};
            row.street = "Valley Road";
            row.town = "Alphastadt";
            row.position = {.lat = 51.5002, .lng = lng};
            ret->add(std::move(row));
        };
        add("shop=supermarket", "Harbour Market", 2.08);
        add("amenity=restaurant", "Valley Kitchen", 2.03);
        for (int i = 0; i < 45; i++) add("amenity=fuel", "Fuels " + QByteArray::number(100 + i), 2.01 + 0.002 * i);
        return ret;
    }
    void openSearch() {
        key(Qt::Key_Search);
        QTRY_COMPARE(state(), "searchDrawerOpen");
        settle();
        QCOMPARE(m_keys->current(), field());
    }
    /** With the keys on the screen, from one letter to the next one */
    void typeWithKnob(const QString &text) {
        for (const QChar letter : text) {
            /* the results can come in between, and take the item with the frame away */
            for (const Qt::Key turn : {Qt::Key_Tab, Qt::Key_Backtab, Qt::Key_Tab}) {
                for (int i = 0; i < 60 && current() != letter; i++) QTest::keyClick(m_gui.window, turn);
            }
            QCOMPARE(current(), letter);
            key(Qt::Key_Select);
        }
        QCOMPARE(field()->property("text").toString(), text);
    }
    void waitForResults(const QString &text) {
        const auto *results = drawer()->findChild<SearchController *>()->results();
        QTRY_COMPARE(results->searchedText(), text);
        QTRY_VERIFY(!results->isSearching() && results->rowCount() > 0);
    }
    void openMenu(const QString &first = "Display Settings") {
        key(Qt::Key_Menu);
        QTRY_COMPARE(state(), "menuDrawerOpen");
        QTRY_COMPARE(current(), first);
        settle();
    }

   private slots:
    void initTestCase() {
        std::vector<PositionRecord> records;
        for (int i = 0; i < 400; i++) {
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
            m_gui.addRoads(config);
            QJsonArray vehicles = config["vehicle"].toArray();
            vehicles.append(QJsonObject{
                {"name", "Moving"},
                {"enabled", true},
                {"profilename", "car"},
                {"source", "file:" + m_gui.dir.filePath("moving.nmea")},
                {"interval", 50},
                {"follow", 1}});
            config["vehicle"] = vehicles;
            config["on_screen_keyboard"] = "on";
            config["driving_restrictions"] = QJsonObject{{"enabled", true}};
            m_gui.addSearchWords();
        });
        if (QTest::currentTestFailed()) return;
        m_keys = m_gui.layout->findChild<KeyNavigator *>();
        QVERIFY(m_keys);
        std::vector<Map> maps;
        const MapCollection now = m_gui.navit->getMaps();
        for (const Map &map : now.all()) maps.push_back(map);
        maps.push_back(IndexedPackage::of(places(), {{{.lat = 51.4, .lng = 1.9}, {.lat = 51.6, .lng = 2.2}}}));
        m_gui.navit->setMaps(MapCollection(std::move(maps)));
        QTRY_VERIFY(drawer()->findChild<SearchController *>()->results()->isAvailable());
    }

    void init() {
        QVERIFY(m_gui.setVehicle("Village"));
        QTRY_VERIFY(m_gui.navit->getVehicleState().valid);
        /* the results are sorted from the middle of the map if another test has moved it */
        QVERIFY(QMetaObject::invokeMethod(map(), "returnToVehicle"));
        QTRY_VERIFY(!map()->property("away").toBool());
        settle();
    }

    void cleanup() {
        for (int i = 0; i < 12 && (!state().isEmpty() || m_keys->current()); i++) key(Qt::Key_Escape);
        m_gui.navit->set_destination(nullptr, nullptr, 0);
        m_gui.layout->setState("");
        m_keys->setUsed(false);
        QTRY_COMPARE(m_gui.destinationCount(), 0);
        QVERIFY(QMetaObject::invokeMethod(drawer(), "close"));
        QVERIFY(QMetaObject::invokeMethod(drawer(), "forgetAddress"));
    }

    /** Without a drawer the keys are for the map */
    void movesTheMap() {
        const auto zoom = [&] { return m_gui.view().scale(); };
        const double before = zoom();
        key(Qt::Key_Backtab);
        QTRY_VERIFY(zoom() > before);
        key(Qt::Key_Minus);
        key(Qt::Key_Tab);
        key(Qt::Key_Plus);
        QTRY_COMPARE(zoom(), before);
        QVERIFY(!m_keys->current());

        QVERIFY(!map()->property("away").toBool());
        const auto *cross = m_gui.window->findChild<QQuickItem *>("mapCross");
        QVERIFY(cross && !cross->isVisible());
        QPoint start;
        QVERIFY(QMetaObject::invokeMethod(
            map(), "coordinateAt", Q_RETURN_ARG(QPoint, start), Q_ARG(int, 400), Q_ARG(int, 240)));
        const auto place = [&] {
            QVariant ret;
            QMetaObject::invokeMethod(map(), "positionOf", Q_RETURN_ARG(QVariant, ret), Q_ARG(QPoint, start));
            return ret.toPointF().toPoint();
        };
        /* a sixth of the height */
        key(Qt::Key_Right);
        QTRY_VERIFY((place() - QPoint(320, 240)).manhattanLength() < 6);
        QTRY_VERIFY(map()->property("away").toBool() && cross->isVisible());
        key(Qt::Key_Up);
        QTRY_VERIFY((place() - QPoint(320, 320)).manhattanLength() < 6);

        /* back to the vehicle, and nothing after it */
        key(Qt::Key_Back);
        QTRY_VERIFY(!map()->property("away").toBool() && !cross->isVisible());
        key(Qt::Key_Back, 3);
        QVERIFY(m_gui.window->isVisible() && state().isEmpty());
    }

    /** Nobody uses a key any more, and the map goes back while the vehicle is on its way */
    void mapReturnsByItself() {
        auto *timer = m_gui.layout->findChild<ReturnTimer *>();
        QVERIFY(timer);
        const double usual = timer->delay();
        const auto reset = qScopeGuard([&] { timer->setDelay(usual); });
        QVERIFY(m_gui.setVehicle("Moving"));
        QTRY_VERIFY(m_gui.navit->getVehicleState().valid);
        const auto *cross = m_gui.window->findChild<QQuickItem *>("mapCross");
        timer->setDelay(3);
        key(Qt::Key_Right);
        QTRY_VERIFY(map()->property("away").toBool());
        QTRY_VERIFY_WITH_TIMEOUT(!map()->property("away").toBool(), 15000 * slower);
        QTRY_VERIFY(!cross->isVisible());
        QVERIFY(!m_keys->isPanning());
    }

    /** Somebody who turns the knob slowly doesn't have to begin at the first button again */
    void buttonsOfTheMapStay() {
        const auto *timer = m_gui.layout->findChild<QObject *>("mapControlsTimer");
        QVERIFY(timer);
        const int usual = timer->property("interval").toInt();
        key(Qt::Key_Return);
        QTRY_COMPARE(state(), "mapControlsVisible");
        QVERIFY(timer->property("running").toBool());
        QVERIFY(timer->property("interval").toInt() >= 3 * usual);
        key(Qt::Key_Escape);
        QTRY_VERIFY(state().isEmpty());
    }

    void placeInTheMiddle() {
        key(Qt::Key_Right, 2);
        QTest::keyPress(m_gui.window, Qt::Key_Return);
        const QQuickItem *sheet = m_gui.findItem("PlaceSheet");
        QTRY_VERIFY(sheet->isVisible());
        QTest::keyRelease(m_gui.window, Qt::Key_Return);
        QTRY_COMPARE(current(), "Navigate");
        checkFrame();
        key(Qt::Key_Escape);
        QTRY_VERIFY(!sheet->isVisible() && !m_keys->current());
        QVERIFY(state().isEmpty());
    }

    /** Only with a knob that can be turned and pressed, and a key to go back */
    void trip() {
        key(Qt::Key_Return);
        QTRY_COMPARE(state(), "mapControlsVisible");
        QTRY_COMPARE(current(), "md-search.svg");
        checkFrame();
        key(Qt::Key_Return);
        QTRY_COMPARE(drawer()->x(), 0);
        QTRY_COMPARE(m_keys->current(), field());
        settle();
        checkFrame();
        key(Qt::Key_Return);
        const QQuickItem *pad = m_gui.findItem("KeyPad");
        QTRY_VERIFY(pad->isVisible());
        QTRY_COMPARE(m_keys->current()->objectName(), "key");
        checkFrame();
        typeWithKnob("harb");
        if (QTest::currentTestFailed()) return;
        waitForResults("harb");
        /* the keys go away, and the results have the frame */
        key(Qt::Key_Escape);
        QTRY_VERIFY(!pad->isVisible());
        QTRY_COMPARE(current(), "Harbour Market");
        settle();
        checkFrame();
        key(Qt::Key_Return);
        QTRY_COMPARE(current(), "Navigate");
        settle();
        checkFrame();

        /* back to the row where the user was */
        key(Qt::Key_Escape);
        QTRY_COMPARE(current(), "Harbour Market");
        settle();
        key(Qt::Key_Return);
        QTRY_COMPARE(current(), "Navigate");
        settle();
        key(Qt::Key_Return);
        QTRY_COMPARE(state(), "routeOverview");
        QTRY_COMPARE(current(), "Start");
        settle();
        checkFrame();
        const auto *route = m_gui.layout->findChild<RouteController *>();
        QVERIFY(!route->isStarted());
        key(Qt::Key_Return);
        QTRY_VERIFY(route->isStarted() && state().isEmpty());
        QTRY_VERIFY(!m_keys->current());

        openMenu("Show Route");
        choose("Cancel Route", Qt::Key_Backtab);
        QTRY_COMPARE(m_gui.destinationCount(), 0);
        QTRY_VERIFY(state().isEmpty() && !m_keys->current());
    }

    /** From a key to its neighbour, and not to another row at the end */
    void directions() {
        openSearch();
        key(Qt::Key_Return);
        QTRY_COMPARE(current(), "q");
        settle();
        key(Qt::Key_Left);
        QCOMPARE(current(), "q");
        key(Qt::Key_Right, 2);
        QCOMPARE(current(), "e");
        key(Qt::Key_Down);
        QVERIFY(current() == "s" || current() == "d");
        key(Qt::Key_Left, 5);
        QCOMPARE(current(), "a");
        key(Qt::Key_Down);
        QCOMPARE(current(), "z");
        key(Qt::Key_Left, 3);
        QCOMPARE(current(), "z");
        key(Qt::Key_Right, 20);
        QCOMPARE(current(), "backspace");
        key(Qt::Key_Down);
        QCOMPARE(current(), "hide");
        key(Qt::Key_Return);
        QTRY_VERIFY(!m_gui.findItem("KeyPad")->isVisible());
        QTRY_COMPARE(m_keys->current(), field());
    }

    /** It is connected, and nobody has to touch the field before */
    void realKeyboard() {
        for (const char c : QByteArray("harbour")) QTest::keyClick(m_gui.window, c);
        QVERIFY(!m_keys->isUsed());
        QTRY_COMPARE(field()->property("text").toString(), "harbour");
        waitForResults("harbour");
        /* these are for the text as long as somebody types */
        key(Qt::Key_Left);
        key(Qt::Key_Backspace);
        QCOMPARE(field()->property("text").toString(), "harbor");
        QTest::keyClick(m_gui.window, 'u');
        waitForResults("harbour");
        /* nobody wants to go through all the keys on the screen now. They stay away if they were closed before. */
        m_gui.engine->singletonInstance<OnScreenKeyboard *>("NavitGUI", "OnScreenKeyboard")->show();
        QVERIFY(m_gui.findItem("KeyPad")->isVisible());
        key(Qt::Key_Down);
        QVERIFY(!m_gui.findItem("KeyPad")->isVisible());
        QTRY_COMPARE(current(), "Harbour Market");
        settle();

        /* and back to the field */
        key(Qt::Key_End);
        QTest::keyClick(m_gui.window, Qt::Key_Space);
        QCOMPARE(field()->property("text").toString(), "harbour ");
        QVERIFY(!m_keys->current());
        key(Qt::Key_Down);
        QTRY_COMPARE(current(), "Harbour Market");
        checkFrame();
        settle();
        /* it isn't for the text while something else has the frame */
        QTest::keyClick(m_gui.window, Qt::Key_Space);
        QTRY_COMPARE(current(), "Navigate");
        QCOMPARE(field()->property("text").toString(), "harbour ");
    }

    /** Some knobs and keypads are a keyboard for the system, which only has a few letters */
    void mappedLetters() {
        NavitKeysConfig config;
        config.actions = {{"M", "menu"}, {"8", "up"}, {"Plus", "turnRight"}, {"Minus", "turnLeft"}, {"P", "press"}};
        m_keys->setMapping(KeyMapping(config));
        const auto usual = qScopeGuard([this] { m_keys->setMapping(KeyMapping()); });
        QTest::keyClick(m_gui.window, '8');
        QVERIFY(m_keys->isPanning() && state().isEmpty());
        QTest::keyClick(m_gui.window, 'm');
        QTRY_COMPARE(state(), "menuDrawerOpen");
        QTest::keyClick(m_gui.window, 'm');
        QTRY_VERIFY(state().isEmpty());

        openSearch();
        QTest::keyClick(m_gui.window, 'p');
        QTRY_COMPARE(current(), "q");
        settle();
        QTest::keyClick(m_gui.window, '+');
        QTest::keyClick(m_gui.window, '+');
        QCOMPARE(current(), "e");
        QTest::keyClick(m_gui.window, '-');
        QCOMPARE(current(), "w");
        QVERIFY(field()->property("text").toString().isEmpty());
        QTest::keyClick(m_gui.window, 'p');
        QCOMPARE(field()->property("text").toString(), "w");
        /* the other ones are still typed, and these aren't in between */
        for (const char c : QByteArray("amles")) QTest::keyClick(m_gui.window, c);
        QTRY_VERIFY(state() != "menuDrawerOpen");
        QCOMPARE(field()->property("text").toString(), "wales");
    }

    void menu() {
        openMenu();
        key(Qt::Key_Return);
        QTRY_COMPARE(current(), "Layout");
        settle();
        key(Qt::Key_Return);
        QTRY_VERIFY(current().startsWith("Car"));
        choose("Car-dark");
        /* the same row as before has the frame again */
        QTRY_COMPARE(current(), "Layout");
        const auto *theme = m_gui.engine->singletonInstance<QObject *>("NavitGUI", "Theme");
        QTRY_VERIFY(theme->property("dark").toBool());
        settle();
        key(Qt::Key_Back);
        QTRY_COMPARE(current(), "Display Settings");
        settle();
        turnTo("Settings");
        key(Qt::Key_Menu);
        QTRY_VERIFY(state().isEmpty());
        /* the next time it begins at the top */
        settle();
        openMenu();
        m_gui.navit->set_layout_by_name("Car");
    }

    /** Whatever a finger can do */
    void everyPageOfTheMenu() {
        openMenu();
        checkPage("menu");
        QStringList pages;
        for (const QQuickItem *item : m_keys->reachable()) {
            /* see trip() for that one */
            if (!nameOf(item).endsWith(".svg") && nameOf(item) != "Cancel Route") pages << nameOf(item);
        }
        for (const QString &page : pages) {
            if (state().isEmpty()) openMenu();
            choose(page, Qt::Key_Backtab);
            if (current() == page) turnTo(page);
            if (QTest::currentTestFailed()) return;
            settle();
            checkPage(qPrintable(page));
            if (QTest::currentTestFailed()) return;
            const QStringList below =
                page == "Display Settings" ? QStringList{"Layout", "Layers"}
                : page == "Settings"
                    ? QStringList{"Maps in use", "Vehicle", "Position Source", "Alerts", "Home and Work", "Voice"}
                    : QStringList();
            for (const QString &name : below) {
                choose(name, Qt::Key_Backtab);
                settle();
                checkPage(qPrintable(name));
                if (QTest::currentTestFailed()) return;
                key(Qt::Key_Escape);
                QTRY_COMPARE(current(), name);
            }
            settle();
            key(Qt::Key_Escape);
            settle();
        }
    }

    void everyPageOfTheSearch() {
        openSearch();
        checkPage("start");
        /* the rows of the history have such a button as well */
        turnTo("gasoline_pump", Qt::Key_Backtab);
        choose("md-more.svg");
        settle();
        checkPage("categories");
        choose("Petrol stations", Qt::Key_Backtab);
        settle();
        checkPage("fuel");
        if (QTest::currentTestFailed()) return;
        key(Qt::Key_Escape);
        settle();
        key(Qt::Key_Escape);
        settle();
        /* the first page has what had the focus there again */
        turnTo("md-search.svg", Qt::Key_Backtab);
        key(Qt::Key_Return);
        QTRY_VERIFY(m_gui.findItem("KeyPad")->isVisible());
        typeWithKnob("va");
        if (QTest::currentTestFailed()) return;
        waitForResults("va");
        checkPage("keyboard");
        key(Qt::Key_Escape);
        settle();
        checkPage("results");
        choose("Other maps: search step by step");
        settle();
        QVERIFY2(current() != "United Kingdom", "this goes one step back");
        checkPage("steps");
    }

    void everyPageOfATrip() {
        QTest::keyPress(m_gui.window, Qt::Key_Return);
        QTRY_VERIFY(m_gui.findItem("PlaceSheet")->isVisible());
        QTest::keyRelease(m_gui.window, Qt::Key_Return);
        checkPage("card");
        choose("More", Qt::Key_Backtab);
        checkPage("more");
        key(Qt::Key_Escape);
        choose("Navigate", Qt::Key_Backtab);
        QTRY_COMPARE(state(), "routeOverview");
        QTRY_COMPARE(current(), "Start");
        checkPage("overview");
        choose("Avoid...", Qt::Key_Backtab);
        checkPage("options");
        key(Qt::Key_Escape);
        QTRY_COMPARE(current(), "Avoid...");
        choose("Start");
        QTRY_VERIFY(state().isEmpty());
        key(Qt::Key_Return);
        const auto search = m_gui.findItem("MapNavigationBar")->property("searchButton");
        QTRY_COMPARE(m_keys->current(), search.value<QQuickItem *>());
        checkPage("map");
    }

    /** Long lists don't have all their rows from the beginning */
    void longList() {
        openSearch();
        choose("gasoline_pump");
        QTRY_VERIFY(current().startsWith("Fuels"));
        settle();
        const auto row = [&] { return current().startsWith("Fuels") ? QStringView(current()).mid(6).toInt() : 0; };
        const auto *list = GuiFixture::listOf(m_keys->current());
        QVERIFY(list);
        const auto is_visible = [&] {
            m_gui.window->grabWindow();
            const QRectF rect = GuiFixture::rect(m_keys->current());
            return GuiFixture::rect(list).contains(rect) && m_keys->frame() == rect;
        };
        /* calmly from one to the next one */
        int before = row();
        for (int i = 0; i < 12; i++) {
            key(Qt::Key_Down);
            QCOMPARE(row(), before + 1);
            QVERIFY2(is_visible(), qPrintable(current()));
            before = row();
        }
        key(Qt::Key_Up);
        QCOMPARE(row(), before - 1);
        key(Qt::Key_PageDown);
        QVERIFY(row() > before + 1);
        QVERIFY(is_visible());
        key(Qt::Key_PageUp, 20);
        QCOMPARE(row(), 100);
        /* a knob that is turned fast goes further with each step, up to the end */
        const auto turned = [&] {
            int ret = 0;
            for (; row() < 144 && ret < 200; ret++) QTest::keyClick(m_gui.window, Qt::Key_Tab);
            return ret;
        };
        const int steps = turned();
        QVERIFY(is_visible());
        /* each row has a button as well. A computer that is very busy can't turn fast. */
        QVERIFY2(steps <= 90, qPrintable(QString::number(steps)));
        /* and the row is still there after its card */
        key(Qt::Key_Return);
        QTRY_COMPARE(current(), "Navigate");
        settle();
        key(Qt::Key_Escape);
        QTRY_COMPARE(row(), 144);
        settle();
        QVERIFY(is_visible());
    }

    /** What has the focus can disappear at any time */
    void rowsDisappear() {
        openSearch();
        QTest::keyClick(m_gui.window, 'f');
        for (const char c : QByteArray("uels")) QTest::keyClick(m_gui.window, c);
        waitForResults("fuels");
        key(Qt::Key_Down, 4);
        QTRY_VERIFY(current().startsWith("Fuels"));
        /* there are others now */
        field()->setProperty("text", "harbour");
        waitForResults("harbour");
        QTRY_VERIFY(m_keys->current() && !current().startsWith("Fuels"));
        settle();
        checkFrame();
        turnTo("Harbour Market");

        /* after a trip it is in the history, until the user deletes it there */
        key(Qt::Key_Return);
        QTRY_COMPARE(current(), "Navigate");
        settle();
        key(Qt::Key_Return);
        QTRY_COMPARE(m_gui.destinationCount(), 1);
        QTRY_COMPARE(state(), "routeOverview");
        for (int i = 0; i < 6 && !state().isEmpty(); i++) {
            settle();
            key(Qt::Key_Escape);
        }
        QTRY_VERIFY(state().isEmpty());
        openSearch();
        turnTo("Harbour Market");
        /* the menu of a row, with its own key or with a long press */
        key(Qt::Key_Menu);
        QTRY_COMPARE(current(), "Set as destination");
        settle();
        /* only what is in it, a touch beside it closes it */
        QCOMPARE(visitAll().size(), 4);
        key(Qt::Key_Escape);
        QTRY_COMPARE(current(), "Harbour Market");
        settle();
        QTest::keyPress(m_gui.window, Qt::Key_Return);
        QTRY_COMPARE(current(), "Set as destination");
        QTest::keyRelease(m_gui.window, Qt::Key_Return);
        settle();
        QCOMPARE(current(), "Set as destination");
        choose("Delete");
        QTRY_VERIFY(m_keys->current() && current() != "Delete" && current() != "Harbour Market");
        settle();
        QVERIFY(m_keys->current());
        checkFrame();
    }

    /** The knob is turned in the moment in which the first page of the search makes room for the results */
    void turnedWhenItIsGone() {
        openSearch();
        key(Qt::Key_Return);
        QTRY_VERIFY(m_gui.findItem("KeyPad")->isVisible());
        turnTo("Favourites");
        const QPointer<QQuickItem> tab = m_keys->current();
        field()->setProperty("text", "harbour");
        QTRY_VERIFY(!tab || !tab->isVisible());
        QTest::keyClick(m_gui.window, Qt::Key_Backtab);
        QVERIFY(m_keys->current() && m_keys->current() != tab);
        QVERIFY(m_keys->current()->isVisible());
        /* he has chosen that himself, so the next press is for it at once */
        turnTo("q");
        QTest::keyClick(m_gui.window, Qt::Key_Return);
        QCOMPARE(field()->property("text").toString(), "harbourq");
    }

    /** The driver can't type, but he doesn't have to look for the frame either */
    void whileDriving() {
        openSearch();
        key(Qt::Key_Return);
        QTRY_COMPARE(m_keys->current() ? m_keys->current()->objectName() : QString(), "key");
        const auto *driving = m_gui.layout->findChild<DrivingState *>();
        QVERIFY(m_gui.setVehicle("Moving"));
        QTRY_VERIFY(driving->isReduced());
        QTRY_VERIFY(!m_gui.findItem("KeyPad")->isVisible());
        QTRY_VERIFY(m_keys->current());
        settle();
        QVERIFY(m_keys->current());
        checkPage("search while driving");
        for (int i = 0; i < 3 && !state().isEmpty(); i++) key(Qt::Key_Escape);
        QTRY_VERIFY(state().isEmpty());
        settle();

        QTest::keyClick(m_gui.window, 'h');
        settle();
        QVERIFY(state().isEmpty() && field()->property("text").toString().isEmpty());
        key(Qt::Key_Menu);
        QTRY_VERIFY(m_keys->current());
        checkPage("menu while driving");
    }

    /** The row that has the frame is gone then. The next press was still meant for that one. */
    void drivingBeginsInTheSettings() {
        const auto *driving = m_gui.layout->findChild<DrivingState *>();
        openMenu();
        choose("Settings", Qt::Key_Backtab);
        turnTo("Alerts");
        key(Qt::Key_Return);
        settle();
        turnTo("Say alerts, too");
        QVERIFY(m_gui.setVehicle("Moving"));
        /* somebody who presses again and again leaves the page after a moment, and doesn't end the restrictions */
        QElapsedTimer reduced;
        while (!reduced.isValid() || reduced.elapsed() < 2000) {
            QTest::keyClick(m_gui.window, Qt::Key_Return);
            QTest::qWait(60);
            if (driving->isReduced() && !reduced.isValid()) reduced.start();
            QVERIFY(driving->isReduced() || !reduced.isValid());
            QVERIFY(!current().startsWith("I'm a passenger"));
        }
        /* he can still say so if he wants to */
        for (int i = 0; i < 8 && !state().isEmpty(); i++) {
            settle();
            key(Qt::Key_Escape);
        }
    }

#ifdef NAVIT_ENABLE_DOWNLOADS
    /** The press was for something else */
    void questionThatAppears() {
        auto *links = m_gui.layout->findChild<LinkController *>();
        QVERIFY(links);
        openMenu();
        QTest::qWait(1600); /* what comes now isn't the answer to the last key */
        QCOMPARE(current(), "Display Settings");
        links->open("https://maps.app.goo.gl/AbC123");
        QTRY_COMPARE(links->state(), LinkController::Asking);
        key(Qt::Key_Return);
        QCOMPARE(links->state(), LinkController::Asking);
        QTRY_VERIFY(current() == "Cancel" || current() == "Open link");
        settle();
        checkPage("question");
        turnTo("Cancel");
        QTest::qWait(500);
        key(Qt::Key_Return);
        QCOMPARE(links->state(), LinkController::Idle);
        QTRY_COMPARE(current(), "Display Settings");
        QCOMPARE(state(), "menuDrawerOpen");

        QTest::qWait(1600);
        links->open("https://maps.app.goo.gl/AbC124");
        QTRY_COMPARE(links->state(), LinkController::Asking);
        /* somebody has just wanted to leave the menu, and hasn't seen the question */
        key(Qt::Key_Escape);
        QCOMPARE(links->state(), LinkController::Asking);
        QTest::qWait(500);
        key(Qt::Key_Escape);
        QCOMPARE(links->state(), LinkController::Idle);
        QCOMPARE(state(), "menuDrawerOpen");
        QTest::qWait(500);
        key(Qt::Key_Escape);
        QTRY_VERIFY(state().isEmpty());
        settle();

        /* a long press on the map doesn't open a card behind it */
        QTest::keyPress(m_gui.window, Qt::Key_Return);
        links->open("https://maps.app.goo.gl/AbC125");
        QTRY_COMPARE(links->state(), LinkController::Asking);
        QTest::qWait(2 * QGuiApplication::styleHints()->mousePressAndHoldInterval());
        QTest::keyRelease(m_gui.window, Qt::Key_Return);
        QVERIFY(!m_gui.findItem("PlaceSheet")->isVisible());
        QCOMPARE(links->state(), LinkController::Asking);
        links->close();
    }
#endif

    /** Some controllers are a wheel for the system. The frame is only for somebody who uses keys. */
    void wheelAndTouch() {
        const auto turn = [&](int direction) {
            const QPointF p(400, 240);
            QWheelEvent event(
                p, m_gui.window->mapToGlobal(p), {}, {0, -120 * direction}, Qt::NoButton, {}, Qt::NoScrollPhase, false);
            QSpontaneKeyEvent::setSpontaneous(&event);
            QCoreApplication::instance()->notify(m_gui.window, &event); /* sendEvent() would take the mark away */
        };
        openMenu();
        turn(1);
        QCOMPARE(current(), "Voice");
        turn(-1);
        QCOMPARE(current(), "Display Settings");
        const auto *frame = m_gui.window->findChild<QQuickItem *>("focusFrame");
        QTRY_VERIFY(frame->isVisible());

        /* the row only knows the left button */
        QTest::mouseClick(m_gui.window, Qt::RightButton, {}, m_keys->frame().center().toPoint());
        QVERIFY(!m_keys->current());
        QTRY_VERIFY(!frame->isVisible());
        /* the first key only shows where it is */
        settle();
        QCOMPARE(state(), "menuDrawerOpen");
        key(Qt::Key_Down);
        QTRY_COMPARE(current(), "Display Settings");
        QTRY_VERIFY(frame->isVisible());
        key(Qt::Key_Escape);
        QTRY_VERIFY(state().isEmpty());
        settle();

        NavitKeysConfig config;
        config.wheel = "turn";
        m_keys->setMapping(KeyMapping(config));
        const double before = m_gui.view().scale();
        /* the map can be as close as it gets after a trip */
        turn(-1);
        QTRY_VERIFY(m_gui.view().scale() > before);
        turn(1);
        QTRY_COMPARE(m_gui.view().scale(), before);
        m_keys->setMapping(KeyMapping());
    }

    /** Home is looked for with the cross */
    void homeOnTheMap() {
        openSearch();
        choose("Set home");
        settle();
        checkPage("home");
        choose("Choose on the map", Qt::Key_Backtab);
        QTRY_VERIFY(state() == "" || state() == "mapControlsVisible");
        const auto *cross = m_gui.window->findChild<QQuickItem *>("mapCross");
        QTRY_VERIFY(cross->isVisible());
        settle();
        key(Qt::Key_Right);
        key(Qt::Key_Return);
        const QQuickItem *sheet = m_gui.findItem("PlaceSheet");
        QTRY_VERIFY(sheet->isVisible());
        QTRY_COMPARE(current(), "Save as home");
        settle();
        QVERIFY(!cross->isVisible());
        checkPage("card for home");
        key(Qt::Key_Escape);
        QTRY_VERIFY(!sheet->isVisible());
        QTRY_VERIFY(cross->isVisible());
        key(Qt::Key_Escape);
        QTRY_VERIFY(!cross->isVisible());
    }

    void cleanupTestCase() {
        m_gui.stop();
        QVERIFY2(m_gui.warnings.isEmpty(), qPrintable(m_gui.warnings.join('\n')));
    }
};

int main(int argc, char *argv[]) {
    GuiFixture::prepareEnvironment();
    QGuiApplication app(argc, argv);
    GuiFixture::prepareApplication(app);
    TestKeys test;
    return run_test_part(test);
}

#include "testKeys.moc"
