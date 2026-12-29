/**
 * @file
 * @brief The keyboard of Navit for devices that have none: its layouts, its keys, and when it is there
 */

#include <QPointingDevice>
#include <QSignalSpy>
#include <algorithm>
#include <cmath>

#include "core/translations.h"
#include "graphics/gui/drivingstate.h"
#include "graphics/gui/onscreenkeyboard.h"
#include "graphics/gui/placecontroller.h"
#include "graphics/gui/searchcontroller.h"
#include "gui_fixture.h"
#include "index_map.h"
#include "keyboard_files.h"
#include "test_parts.h"

class TestKeyboard : public QObject {
    Q_OBJECT

    GuiFixture m_gui;
    Navit *m_navit = nullptr;
    QQuickItem *m_layout = nullptr, *m_drawer = nullptr, *m_field = nullptr, *m_pad = nullptr;
    OnScreenKeyboard *m_keyboard = nullptr;
    SearchController *m_controller = nullptr;
    DrivingState *m_state = nullptr;
    MapCollection m_binfile; /**< The map of the fixture, it only has the search step by step */
    std::unique_ptr<QPointingDevice> m_screen{QTest::createTouchDevice()};

    static std::optional<KeyboardLayout> shipped(const char *name) {
        return KeyboardLayout::parse(read_keyboard(name), nullptr);
    }
    void setLayout(const std::optional<KeyboardLayout> &layout) {
        QVERIFY(layout);
        m_keyboard->setLayout(*layout);
        m_gui.window->grabWindow();
    }
    static QRectF rect(const QQuickItem *item) { return GuiFixture::rect(item); }
    QList<QQuickItem *> keys() const {
        QList<QQuickItem *> ret;
        for (QQuickItem *item : GuiFixture::findItems(m_pad, "")) {
            if (item->objectName() == "key" && item->isVisible()) ret += item;
        }
        return ret;
    }
    static QVariant valueOf(const QQuickItem *key, const char *name) {
        return key->property("modelData").toMap().value(name);
    }
    /** @param name The text or the label of a key, or what it does */
    QQuickItem *key(const QString &name) const {
        for (QQuickItem *key : keys()) {
            for (const char *property : {"text", "label", "action"}) {
                if (valueOf(key, property) == name) return key;
            }
        }
        return nullptr;
    }
    QPoint placeOf(const QString &name) const {
        const QQuickItem *found = key(name);
        return found ? rect(found).center().toPoint() : QPoint(-1, -1);
    }
    auto touch() const { return QTest::touchEvent(m_gui.window, m_screen.get()); }
    void tap(const QString &name) const {
        QVERIFY2(key(name), qPrintable(name));
        const QPoint place = placeOf(name);
        touch().press(0, place);
        touch().release(0, place);
    }
    void tapAll(const QString &text) const {
        for (const QChar c : text) tap(c);
    }
    QString text() const { return m_field->property("text").toString(); }
    /** The letter that is shown above a finger */
    QStringList shownLetters() const {
        QStringList ret;
        for (const QQuickItem *key : keys()) {
            for (const QQuickItem *item : GuiFixture::findItems(key->childItems().value(1), "QQuickText")) {
                if (item->isVisible()) ret += item->property("text").toString();
            }
        }
        return ret;
    }

    QQuickItem *findRow(const QString &name) const {
        for (QQuickItem *row : GuiFixture::findItems(m_drawer, "PlaceRow")) {
            const bool is_shown = row->isVisible() && (rect(row) & rect(m_drawer)).height() > row->height() / 2;
            if (is_shown && row->property("name").toString() == name) return row;
        }
        return nullptr;
    }
    QQuickItem *list() const { return GuiFixture::findItems(m_gui.findItem("SearchResults"), "GlanceList").value(0); }
    void clickButton(const char *name) {
        m_gui.clickSettled([&] { return m_gui.findButton(name); }, name);
    }
    void openField() {
        m_gui.clickSettled(
            [&] { return GuiFixture::findItems(m_gui.findItem("MapNavigationBar"), "QQuickMouseArea").value(0); },
            "search");
        QTRY_COMPARE(m_drawer->x(), 0);
        QVERIFY(!m_pad->isVisible());
        touchField();
        QTRY_COMPARE(m_drawer->width(), m_layout->width());
    }
    void touchField() {
        m_gui.clickSettled([&] { return m_field; }, "field");
        QTRY_VERIFY(m_field->hasActiveFocus());
        QVERIFY(m_pad->isVisible());
        m_gui.window->grabWindow();
    }
    void waitForResults(const QString &text) {
        QTRY_COMPARE(m_controller->results()->searchedText(), text);
        QTRY_VERIFY(!m_controller->results()->isSearching() && m_controller->results()->rowCount() > 0);
        QTRY_VERIFY(m_gui.findItem("SearchResults") && list());
    }
    /** With the keys of the test */
    void search(const QString &text) {
        openField();
        if (QTest::currentTestFailed()) return;
        tapAll(text);
        QCOMPARE(this->text(), text);
        waitForResults(text);
    }
    /** With a finger, which closes the keyboard */
    void moveList(const QQuickItem *list) {
        const QPoint finger = rect(list).center().toPoint();
        touch().press(0, finger);
        for (int y = 10; y <= 60; y += 10) {
            touch().move(0, finger - QPoint(0, y));
            QTest::qWait(20);
        }
        QTRY_VERIFY(!m_pad->isVisible());
        touch().release(0, finger - QPoint(0, 60));
    }
    void drive() {
        QVERIFY(m_gui.setVehicle("Moving"));
        QTRY_VERIFY(m_state->isReduced());
    }
    void park() {
        QVERIFY(m_gui.setVehicle("Parked"));
        QTRY_VERIFY(m_navit->getVehicleState().valid && m_navit->getVehicleState().speed < 1);
        QTRY_VERIFY(!m_state->isReduced());
    }
    auto useSmallScreen(QSize size, double density) const {
        auto *theme = m_gui.engine->singletonInstance<QObject *>("NavitGUI", "Theme");
        const QVariant before = theme->property("density");
        theme->setProperty("density", density);
        m_gui.window->resize(size);
        return qScopeGuard([this, theme, before] {
            theme->setProperty("density", before);
            m_gui.window->resize(800, 480);
        });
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
            QCOMPARE(config["on_screen_keyboard"].toString(), "auto");
            QCOMPARE(config["keyboard_layout"].toString(), "auto");
            config["on_screen_keyboard"] = "on";
            m_gui.addSearchWords();
        });
        if (QTest::currentTestFailed()) return;
        m_navit = m_gui.navit.get();
        m_layout = m_gui.layout;
        m_drawer = m_gui.findItem("SearchDrawer");
        m_pad = m_gui.findItem("KeyPad");
        m_field = GuiFixture::findItems(m_drawer, "TextField").value(0);
        m_controller = m_drawer->findChild<SearchController *>();
        m_state = m_layout->findChild<DrivingState *>();
        m_keyboard = m_gui.engine->singletonInstance<OnScreenKeyboard *>("NavitGUI", "OnScreenKeyboard");
        QVERIFY(m_field && m_pad && m_controller && m_state && m_keyboard);
        QVERIFY(m_keyboard->isAvailable());
        m_binfile = m_navit->getMaps();
    }

    void init() {
        park();
        QVERIFY(QMetaObject::invokeMethod(m_layout, "leavePlace"));
        QVERIFY(QMetaObject::invokeMethod(m_drawer, "close"));
        QVERIFY(QMetaObject::invokeMethod(m_drawer, "forgetAddress"));
        m_navit->set_destination(nullptr, nullptr, 0);
        m_layout->setState("");
        QTRY_VERIFY(!m_drawer->isVisible() && !m_layout->findChild<QQuickItem *>("overlay")->isVisible());
        QVERIFY(!m_pad->isVisible());
        m_navit->setMaps(
            MapCollection({IndexMap::package(IndexMap::sampleTown(), "Sampleland", {.lat = 47.6, .lng = 11}, 1)}));
        QTRY_VERIFY(m_controller->results()->isAvailable());
        setLayout(shipped("qwerty"));
    }

    void cleanup() { QCOMPARE(m_gui.warnings.join('\n'), ""); }

    /** Only a device that has no other way to type gets it by itself */
    void isNeeded_data() {
        QTest::addColumn<QString>("setting");
        QTest::addColumn<bool>("has_other");
        QTest::addColumn<bool>("needed");
        for (const char *platform : {"eglfs", "linuxfb", "vkkhrdisplay"}) {
            QTest::addRow("%s auto", platform) << "auto" << false << true;
            QTest::addRow("%s auto, another keyboard", platform) << "auto" << true << false;
            QTest::addRow("%s off", platform) << "off" << false << false;
            QTest::addRow("%s on", platform) << "on" << true << true;
        }
        for (const char *platform :
             {"windows", "direct2d", "android", "cocoa", "ios", "xcb", "wayland", "wayland-egl", "offscreen", "minimal",
              "vnc", "invented", ""}) {
            QTest::addRow("%s auto", platform) << "auto" << false << false;
            QTest::addRow("%s on", platform) << "on" << false << true;
            QTest::addRow("%s off", platform) << "off" << false << false;
        }
    }
    void isNeeded() {
        QFETCH(QString, setting);
        QFETCH(bool, has_other);
        const QString platform = QString(QTest::currentDataTag()).section(' ', 0, 0);
        QTEST(OnScreenKeyboard::isNeeded(setting, platform, has_other), "needed");
    }

#ifdef NAVIT_TEST_LOCALE_DIR
    /** What the program does at the start, there are no translations for most of the countries */
    void hasTheLayoutOfTheCountry_data() {
        QTest::addColumn<QString>("first"); /**< The first letters */
        QTest::addColumn<QString>("third"); /**< The first letter of the third row */
        QTest::newRow("en_GB") << "qwerty" << "z";
        QTest::newRow("de_AT") << "qwertz" << "y";
        QTest::newRow("fr_FR.UTF-8") << "azerty" << "w";
        QTest::newRow("fr_CA.UTF-8") << "qwerty" << "z";
        QTest::newRow("fr_CH") << "qwertz" << "y";
        QTest::newRow("nl_NL") << "qwerty" << "z";
        QTest::newRow("nl_BE") << "azerty" << "w";
        QTest::newRow("it_IT") << "qwerty" << "z";
        QTest::newRow("it_CH") << "qwertz" << "y";
    }
    void hasTheLayoutOfTheCountry() {
        const QByteArray language = qgetenv("LC_ALL"), folder = qgetenv("NAVIT_LOCALEDIR");
        const bool had_language = qEnvironmentVariableIsSet("LC_ALL");
        const bool had_folder = qEnvironmentVariableIsSet("NAVIT_LOCALEDIR");
        const auto finished = qScopeGuard([&] {
            had_language ? qputenv("LC_ALL", language) : qunsetenv("LC_ALL");
            had_folder ? qputenv("NAVIT_LOCALEDIR", folder) : qunsetenv("NAVIT_LOCALEDIR");
            Translations::load("C");
        });
        qputenv("LC_ALL", QTest::currentDataTag());
        qputenv("NAVIT_LOCALEDIR", NAVIT_TEST_LOCALE_DIR);
        Translations::loadForUser();
        const std::unique_ptr<OnScreenKeyboard> keyboard(OnScreenKeyboard::create(nullptr, nullptr));
        QVERIFY(keyboard->isAvailable());
        QString first, third;
        for (const QVariant &key : keyboard->pages().value(0).toMap().value("keys").toList()) {
            const int row = key.toMap().value("row").toInt();
            const QString text = key.toMap().value("text").toString();
            if (row == 0 && first.size() < 6) first += text;
            if (row == 2 && third.isEmpty()) third = text;
        }
        QTEST(first, "first");
        QTEST(third, "third");
    }
#endif

    void typesEveryKey_data() {
        QTest::addColumn<QByteArray>("json");
        for (const char *name : {"qwerty", "qwertz", "azerty", "hebrew", "arabic", "persian"})
            QTest::newRow(name) << read_keyboard(name);
        QTest::newRow("invented") << invented_keyboard();
    }
    void typesEveryKey() {
        QFETCH(QByteArray, json);
        QString error;
        const std::optional<KeyboardLayout> layout = KeyboardLayout::parse(json, &error);
        QVERIFY2(layout, qPrintable(error));
        setLayout(layout);
        openField();
        if (QTest::currentTestFailed()) return;
        const auto closed = qScopeGuard([this] { m_field->setProperty("focus", false); });
        for (int page = 0; page < int(layout->pages.size()); page++) {
            m_pad->setProperty("page", page);
            m_gui.window->grabWindow();
            const QList<QQuickItem *> all = keys();
            QCOMPARE(all.size(), qsizetype(layout->pages[page].keys.size()));
            QRegion covered;
            for (QQuickItem *key : all) {
                /* they are beside each other, and none is outside */
                const QRect area = rect(key).adjusted(1, 1, -1, -1).toRect();
                QVERIFY(rect(m_pad).contains(rect(key).adjusted(0.01, 0.01, -0.01, -0.01)));
                QVERIFY(!covered.intersects(area));
                covered += area;
                const QString text = valueOf(key, "text").toString();
                if (text.isEmpty()) continue;
                QVERIFY(QMetaObject::invokeMethod(m_field, "clear"));
                const QPoint place = rect(key).center().toPoint();
                touch().press(0, place);
                touch().release(0, place);
                QCOMPARE(this->text(), text);
            }
        }
    }

    /** The next key is touched before the last one is released */
    void typesWithTwoFingers() {
        openField();
        if (QTest::currentTestFailed()) return;
        const QString word = "neustadt near neudorf";
        for (qsizetype i = 0; i < word.size(); i++) {
            const int finger = int(i % 2);
            auto event = touch();
            event.press(finger, placeOf(word[i]));
            if (i > 0) event.stationary(1 - finger);
            event.commit();
            QCOMPARE(text(), word.first(i + 1));
            if (i > 0) touch().release(1 - finger, placeOf(word[i - 1])).stationary(finger);
        }
        touch().release(int((word.size() - 1) % 2), placeOf(word.back()));
        QCOMPARE(text(), word);
        QCOMPARE(m_pad->property("held").toMap().size(), 0);

        /* both at once, and the one that came first is released first */
        QVERIFY(QMetaObject::invokeMethod(m_field, "clear"));
        QTRY_COMPARE(shownLetters(), QStringList());
        touch().press(0, placeOf("a")).press(1, placeOf("l"));
        QCOMPARE(text().size(), 2);
        QCOMPARE(shownLetters(), (QStringList{"a", "l"}));
        touch().release(0, placeOf("a")).stationary(1);
        touch().press(0, placeOf("p")).stationary(1);
        QCOMPARE(text().last(1), "p");
        touch().release(0, placeOf("p")).release(1, placeOf("l"));
        QCOMPARE(text().size(), 3);
        QTRY_COMPARE(shownLetters(), QStringList());
    }

    void isTypedWhenTouched() {
        openField();
        if (QTest::currentTestFailed()) return;
        touch().press(0, placeOf("g"));
        QCOMPARE(text(), "g");
        QCOMPARE(shownLetters(), QStringList{"g"});
        /* the finger slides to another key, and leaves the keys */
        touch().move(0, placeOf("h"));
        touch().move(0, QPoint(400, 20));
        QCOMPARE(text(), "g");
        QTest::qWait(150);
        QCOMPARE(shownLetters(), QStringList{"g"});
        touch().release(0, QPoint(400, 20));
        QCOMPARE(text(), "g");
        QTRY_COMPARE(shownLetters(), QStringList());

        /* beside the first and the last letter of the second row, and at the edge of the screen */
        QVERIFY(QMetaObject::invokeMethod(m_field, "clear"));
        const int y = placeOf("a").y();
        for (const QPoint &place : {QPoint(1, y), QPoint(798, y), QPoint(1, placeOf("z").y()), QPoint(400, 479)}) {
            touch().press(0, place);
            touch().release(0, place);
        }
        QCOMPARE(text(), "alz ");
    }

    /** Also somebody with a mouse */
    void worksWithTheMouse() {
        openField();
        if (QTest::currentTestFailed()) return;
        for (const char *name : {"o", "o", "o", "x"})
            QTest::mouseClick(m_gui.window, Qt::LeftButton, {}, placeOf(name));
        QCOMPARE(text(), "ooox");
        QTest::mouseClick(m_gui.window, Qt::RightButton, {}, placeOf("x"));
        QCOMPARE(text(), "ooox");
    }

    void repeatsBackspace() {
        openField();
        if (QTest::currentTestFailed()) return;
        const QString all = "neustadt neustadt neustadt";
        tapAll(all);
        QElapsedTimer held;
        held.start();
        touch().press(0, placeOf("backspace"));
        QCOMPARE(text(), all.chopped(1));
        QTest::qWait(200);
        if (held.elapsed() < 380) QCOMPARE(text(), all.chopped(1));
        QTRY_VERIFY(text().size() < all.size() - 5);
        touch().release(0, placeOf("backspace"));
        const QString rest = text();
        /* the first one comes after 400 ms, and then one each 70 ms */
        QVERIFY(all.size() - rest.size() <= 2 + std::max(0LL, held.elapsed() - 400) / 70 + 1);
        QTest::qWait(600);
        QCOMPARE(text(), rest);
        tap("backspace");
        QCOMPARE(text(), rest.chopped(1));

        /* the keys disappear below the finger */
        touch().press(0, placeOf("backspace"));
        m_keyboard->hide();
        QVERIFY(!m_pad->isVisible());
        const QString last = text();
        QTest::qWait(600);
        QCOMPARE(text(), last);
        touch().release(0, QPoint(700, 400));
        touchField();
        QTest::qWait(600);
        QCOMPARE(text(), last);
        /* nothing happens in an empty field */
        QVERIFY(QMetaObject::invokeMethod(m_field, "clear"));
        tap("backspace");
        QCOMPARE(text(), "");
        QCOMPARE(m_layout->state(), "searchDrawerSearchActive");
    }

    /** The field doesn't know that the keys aren't real */
    void editsLikeARealKeyboard() {
        openField();
        if (QTest::currentTestFailed()) return;
        tapAll("nustadt");
        m_field->setProperty("cursorPosition", 1);
        tap("e");
        QCOMPARE(text(), "neustadt");
        QCOMPARE(m_field->property("cursorPosition").toInt(), 2);
        QVERIFY(QMetaObject::invokeMethod(m_field, "select", Q_ARG(int, 3), Q_ARG(int, 8)));
        tap("d");
        QCOMPARE(text(), "neud");
        /* a real one still works, and nothing is hidden */
        QTest::keyClick(m_gui.window, 'o');
        QTest::keyClick(m_gui.window, Qt::Key_Left);
        tap("r");
        QCOMPARE(text(), "neudro");
        QVERIFY(m_pad->isVisible());
        QTest::keyClick(m_gui.window, Qt::Key_Backspace);
        QCOMPARE(text(), "neudo");
        QVERIFY(QMetaObject::invokeMethod(m_field, "selectAll"));
        tap("backspace");
        QCOMPARE(text(), "");

        tapAll("neu");
        waitForResults("neu");
        m_keyboard->hide();
        m_gui.clickSettled([&] { return m_drawer->findChild<QQuickItem *>("clearButton"); }, "clear");
        QCOMPARE(text(), "");
        QVERIFY(m_field->hasActiveFocus() && m_pad->isVisible());
    }

    void closes() {
        search("neu");
        if (QTest::currentTestFailed()) return;
        /* its own key. What is there afterwards isn't for a second tap. */
        const QPoint place = placeOf("hide");
        tap("hide");
        QVERIFY(!m_pad->isVisible() && m_field->hasActiveFocus());
        QVERIFY(m_gui.isSettling());
        QTest::mouseClick(m_gui.window, Qt::LeftButton, {}, place);
        QCOMPARE(m_drawer->state(), "resultsOpen");
        QVERIFY(m_drawer->isVisible() && !m_gui.findItem("PlaceSheet")->isVisible());
        QCOMPARE(m_drawer->height(), 480);
        touchField();

        /* the list is moved */
        moveList(list());
        QCOMPARE(text(), "neu");
        touchField();

        /* a result is chosen, and somebody goes back to the others */
        QVERIFY(QMetaObject::invokeMethod(list(), "positionViewAtBeginning"));
        m_gui.clickSettled([&] { return findRow("Neustadt"); }, "Neustadt");
        QTRY_VERIFY(m_gui.findItem("PlaceSheet")->isVisible());
        QVERIFY(!m_pad->isVisible());
        clickButton("md-arrow-back.svg");
        QTRY_COMPARE(m_drawer->x(), 0);
        QVERIFY(!m_pad->isVisible());
        touchField();

        /* the first result with the key for it */
        tap("enter");
        QTRY_VERIFY(m_gui.findItem("PlaceSheet")->isVisible());
        QVERIFY(!m_pad->isVisible());
        clickButton("md-arrow-back.svg");
        QTRY_COMPARE(m_drawer->x(), 0);
        touchField();

        /* the page is left */
        clickButton("md-arrow-back.svg");
        QTRY_VERIFY(!m_pad->isVisible());
        QVERIFY(!m_field->hasActiveFocus());
    }

    /** What is behind the keys never gets the finger, neither the map nor a result */
    void keepsTheFinger_data() {
        QTest::addColumn<bool>("mouse");
        QTest::newRow("finger") << false;
        QTest::newRow("mouse") << true;
    }
    void keepsTheFinger() {
        QFETCH(bool, mouse);
        const auto press = [&](const QPoint &place) {
            if (mouse)
                QTest::mousePress(m_gui.window, Qt::LeftButton, {}, place);
            else
                touch().press(0, place);
        };
        const auto release = [&](const QPoint &place) {
            if (mouse)
                QTest::mouseRelease(m_gui.window, Qt::LeftButton, {}, place);
            else
                touch().release(0, place);
        };
        search("neu");
        if (QTest::currentTestFailed()) return;
        QPoint place = placeOf("hide");
        press(place);
        QVERIFY(m_pad->isVisible());
        QTest::qWait(300);
        release(place);
        QVERIFY(!m_pad->isVisible());
        QTest::qWait(300);
        QVERIFY(m_drawer->isVisible() && m_drawer->state() == "resultsOpen");
        touchField();

        place = placeOf("enter");
        press(place);
        QTest::qWait(1000); /* a long press on the map would be another place */
        QVERIFY(m_pad->isVisible() && m_drawer->isVisible());
        release(place);
        QTRY_VERIFY(m_gui.findItem("PlaceSheet")->isVisible());
        QVERIFY(!m_pad->isVisible());
        QTest::qWait(500);
        QVERIFY(m_gui.findItem("PlaceSheet")->isVisible());
        QCOMPARE(m_layout->findChild<PlaceController *>()->title(), "Neustadt");
    }

    /**
     * Something else was found than what was typed, so the first Enter only shows it and the second one opens the best
     * result. The keys were hidden before, and the second tap has opened the result that was there then.
     */
    void entersACorrection_data() {
        QTest::addColumn<bool>("mouse");
        QTest::addColumn<int>("pause");
        QTest::newRow("finger") << false << 150;
        QTest::newRow("finger, slow") << false << 900;
        QTest::newRow("mouse") << true << 150;
        QTest::newRow("mouse, slow") << true << 900;
    }
    void entersACorrection() {
        QFETCH(bool, mouse);
        QFETCH(int, pause);
        search("neudrf");
        if (QTest::currentTestFailed()) return;
        const NavitResultsModel *results = m_controller->results();
        QCOMPARE(results->correctedText(), "neudorf");
        QTRY_VERIFY(findRow("Neudorf 1"));
        /* the upper half, there is a row behind it without the keys */
        const QPoint place = placeOf("enter") - QPoint(0, 12);
        const auto tap_enter = [&] {
            if (mouse) {
                QTest::mouseClick(m_gui.window, Qt::LeftButton, {}, place);
                return;
            }
            touch().press(0, place);
            touch().release(0, place);
        };
        tap_enter();
        m_gui.window->grabWindow();
        QTest::qWait(pause);
        QVERIFY(!m_gui.findItem("PlaceSheet")->isVisible());
        QVERIFY(m_pad->isVisible() && m_field->hasActiveFocus());
        /* what was found is still there to read */
        QVERIFY(findRow("Neudorf 1") && rect(findRow("Neudorf 1")).bottom() <= rect(m_pad).top());
        tap_enter();
        QTRY_VERIFY(m_gui.findItem("PlaceSheet")->isVisible());
        QCOMPARE(m_layout->findChild<PlaceController *>()->title(), "Neudorf 1");
        QVERIFY(!m_pad->isVisible());
    }

    void closesWithTheDrawer() {
        openField();
        if (QTest::currentTestFailed()) return;
        clickButton("md-close.svg");
        QTRY_VERIFY(!m_drawer->isVisible());
        QVERIFY(!m_pad->isVisible());
        QCOMPARE(m_layout->property("keyboard").toRectF(), QRectF());
    }

    /** Taps on letters aren't ignored while everything else is */
    void neverWaits() {
        openField();
        if (QTest::currentTestFailed()) return;
        QVERIFY(QMetaObject::invokeMethod(m_drawer, "entriesMoved"));
        QVERIFY(m_gui.isSettling());
        tapAll("neu");
        QCOMPARE(text(), "neu");
    }

    /** Digits come first for the number of a house */
    void beginsWithDigits() {
        search("neue");
        if (QTest::currentTestFailed()) return;
        QVERIFY(key("q") && !key("1"));
        m_gui.clickSettled([&] { return findRow("Neue Straße"); }, "Neue Straße");
        QCOMPARE(m_drawer->state(), "numbersOpen");
        QVERIFY(!m_pad->isVisible());
        QTest::qWait(500);
        touchField();
        QVERIFY(!key("q") && key("1"));
        tap("7");
        tap("a"); /* many houses have one of the first letters */
        QCOMPARE(m_controller->houses()->filter(), "7a");
        tap("abc");
        QVERIFY(key("q"));
        tap("123");
        tap("backspace");
        QCOMPARE(text(), "7");
        QTRY_VERIFY(m_controller->houses()->isLoaded());
        tap("enter");
        QTRY_VERIFY(m_gui.findItem("PlaceSheet")->isVisible());
        QCOMPARE(m_layout->findChild<PlaceController *>()->title(), "Neue Straße 7");
        clickButton("md-arrow-back.svg");
        QTRY_COMPARE(m_drawer->x(), 0);
        /* and letters for everything else */
        clickButton("md-arrow-back.svg");
        QCOMPARE(m_drawer->state(), "resultsOpen");
        touchField();
        QVERIFY(key("q"));
    }

    /** The rule for drivers is the one for every keyboard, see TestDriving::keepsWhatWasTyped() */
    void isGoneWhileDriving() {
        search("neu");
        if (QTest::currentTestFailed()) return;
        touch().press(0, placeOf("backspace"));
        drive();
        if (QTest::currentTestFailed()) return;
        QVERIFY(!m_pad->isVisible());
        const QString rest = text();
        QTest::qWait(500);
        QCOMPARE(text(), rest);
        touch().release(0, QPoint(700, 400));
        QTest::mouseClick(m_gui.window, Qt::LeftButton, {}, rect(m_field).center().toPoint());
        QVERIFY(!m_pad->isVisible());
        QCOMPARE(m_layout->property("keyboard").toRectF(), QRectF());
        /* the field had the focus, so it goes on where it was */
        park();
        QTRY_VERIFY(m_pad->isVisible());
        tap("x");
        QCOMPARE(text(), rest + "x");
    }

    /** Somebody has hidden the keys to see more, so only he brings them back */
    void staysHidden() {
        const auto touch_again = [this] {
            touchField();
            if (QTest::currentTestFailed()) return;
            /* the touch was in the middle of the text */
            m_field->setProperty("cursorPosition", text().size());
            tap("backspace");
        };
        search("neus");
        if (QTest::currentTestFailed()) return;
        tap("hide");
        drive();
        if (QTest::currentTestFailed()) return;
        park();
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY(m_field->hasActiveFocus());
        QVERIFY(!m_pad->isVisible());
        touch_again();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(text(), "neu");

        waitForResults("neu");
        if (QTest::currentTestFailed()) return;
        moveList(list());
        drive();
        if (QTest::currentTestFailed()) return;
        park();
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY(m_field->hasActiveFocus());
        QVERIFY(!m_pad->isVisible());
        touch_again();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(text(), "ne");

        /* the next search begins with the keys */
        tap("hide");
        clickButton("md-close.svg");
        QTRY_VERIFY(!m_drawer->isVisible());
        openField();
    }

    /** A menu is in front of everything, and the keys don't come back after it. The rows would move twice. */
    void staysHiddenAfterAMenu_data() {
        QTest::addColumn<bool>("hidden");
        QTest::newRow("keys") << false;
        QTest::newRow("no keys") << true;
    }
    void staysHiddenAfterAMenu() {
        QFETCH(bool, hidden);
        pcoord place = GuiFixture::place(48.1, 11.5);
        m_navit->set_destination(&place, "Hill", 0);
        m_navit->set_destination(nullptr, nullptr, 0);
        /* the interface shows the route to it as soon as it hears of it, which would close the field again */
        CoreThread::run([] {}, true);
        QCoreApplication::processEvents();
        QTRY_COMPARE(m_layout->state(), "");
        openField();
        if (QTest::currentTestFailed()) return;
        if (hidden) tap("hide");
        QTRY_VERIFY(findRow("Hill"));
        m_gui.window->grabWindow();
        QTRY_VERIFY(!m_gui.isSettling());
        QTest::mouseClick(m_gui.window, Qt::RightButton, {}, rect(findRow("Hill")).center().toPoint());
        QTRY_VERIFY(!m_field->hasActiveFocus());
        QVERIFY(!m_pad->isVisible());
        QTest::keyClick(m_gui.window, Qt::Key_Escape);
        QTRY_VERIFY(m_field->hasActiveFocus());
        QVERIFY(!m_pad->isVisible());
        QCOMPARE(m_drawer->height(), 480);
        touchField();
    }

    void leavesSpace_data() {
        QTest::addColumn<QSize>("size");
        QTest::addColumn<double>("density");
        QTest::addColumn<double>("rows");
        QTest::newRow("7 inches") << QSize(800, 480) << 5.2 << 2.5;
        QTest::newRow("7 inches, 1024x600") << QSize(1024, 600) << 6.7 << 2.3;
        QTest::newRow("10 inches") << QSize(1280, 720) << 5.7 << 5.3;
        QTest::newRow("upright") << QSize(480, 800) << 5.2 << 7.5;
    }
    void leavesSpace() {
        QFETCH(QSize, size);
        QFETCH(double, density);
        QFETCH(double, rows);
        const auto finished = useSmallScreen(size, density);
        QTRY_COMPARE(m_layout->size().toSize(), size);
        search("neu");
        if (QTest::currentTestFailed()) return;
        const QRectF keyboard = m_layout->property("keyboard").toRectF();
        QCOMPARE(keyboard, rect(m_pad));
        QCOMPARE(keyboard.bottomRight(), QPointF(size.width(), size.height()));
        QCOMPARE(m_drawer->height(), keyboard.y());
        QTRY_VERIFY(findRow("Neustadt") && rect(list()).bottom() <= keyboard.y());
        const double visible = list()->height() / findRow("Neustadt")->height();
        qInfo() << size << "rows above the keys:" << visible;
        QVERIFY2(visible >= rows, qPrintable(QString::number(visible)));
        /* a finger needs 12 mm, only a narrow screen has less */
        const QSizeF key = this->key("q")->size();
        qInfo() << "a key has" << key.width() / density << "x" << key.height() / density << "mm";
        QVERIFY(key.width() / density >= (size.width() < size.height() ? 9 : 12) && key.height() / density >= 11.8);

        tap("hide");
        QCOMPARE(m_layout->property("keyboard").toRectF(), QRectF());
        QCOMPARE(m_drawer->height(), size.height());
    }

    /** The search step by step for the other maps has the same field */
    void worksStepByStep() {
        m_navit->setMaps(m_binfile);
        QTRY_VERIFY(!m_controller->results()->isAvailable());
        openField();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_drawer->state(), "searchOpen");
        QCOMPARE(m_drawer->height(), rect(m_pad).top());
        tapAll("ger");
        QCOMPARE(m_controller->addresses()->getSearchQuery(), "ger");
        QVERIFY(key("q"));
        /* only the last step is a number */
        NavitSearchModel *addresses = m_controller->addresses();
        addresses->setSearchType(NavitSearchModel::SearchCountry);
        for (const char *place : {"Ger", "Al", "Ha"}) {
            QVERIFY(key("q") && !key("1"));
            addresses->setSearchQuery(place);
            const auto first = [&] {
                return addresses->data(addresses->index(0, 0), NavitSearchModel::NameRole).toString();
            };
            QTRY_VERIFY2(first().startsWith(place), qPrintable(place + (": " + first())));
            if (qstrcmp(place, "Al") == 0) {
                m_gui.window->grabWindow();
                moveList(GuiFixture::findItems(m_gui.findItem("SearchSteps"), "GlanceList").value(0));
                touchField();
            }
            addresses->select(0);
        }
        QCOMPARE(addresses->getSearchType(), NavitSearchModel::SearchHouse);
        QTRY_VERIFY(key("1") && !key("q"));
        addresses->setSearchType(NavitSearchModel::SearchTown);
        QTRY_VERIFY(key("q"));
    }

    /** Like "off", or "auto" on a desktop: nothing is different from before */
    void canBeOff() {
        m_keyboard->setLayout({});
        QVERIFY(!m_keyboard->isAvailable());
        m_gui.clickSettled(
            [&] { return GuiFixture::findItems(m_gui.findItem("MapNavigationBar"), "QQuickMouseArea").value(0); },
            "search");
        QTRY_COMPARE(m_drawer->x(), 0);
        m_gui.clickSettled([&] { return m_field; }, "field");
        QTRY_VERIFY(m_field->hasActiveFocus());
        QVERIFY(!m_pad->isVisible() && keys().isEmpty());
        QCOMPARE(m_layout->property("keyboard").toRectF(), QRectF());
        QCOMPARE(m_drawer->height(), 480);
        QTest::keyClick(m_gui.window, 'n');
        QCOMPARE(text(), "n");
        m_keyboard->show();
        QVERIFY(!m_keyboard->isShown());
        m_keyboard->hide();
    }

    /** All types of fields work, also the ones that somebody adds later. Not one that can only be read. */
    void worksForOtherFields() {
        QQmlComponent component(m_gui.engine.get());
        component.setData(
            "import QtQuick\nColumn { TextInput { objectName: 'name' }\n"
            "TextEdit { inputMethodHints: Qt.ImhDigitsOnly }\nTextInput { readOnly: true } }",
            {});
        const std::unique_ptr<QObject> object(component.create());
        auto *column = qobject_cast<QQuickItem *>(object.get());
        QVERIFY2(column, qPrintable(component.errorString()));
        column->setParentItem(m_layout);
        const QList<QQuickItem *> fields = column->childItems();
        fields[0]->forceActiveFocus();
        QVERIFY(m_pad->isVisible());
        m_gui.window->grabWindow();
        tapAll("home");
        QCOMPARE(fields[0]->property("text").toString(), "home");
        fields[1]->forceActiveFocus();
        QVERIFY(m_pad->isVisible());
        tapAll("42");
        QCOMPARE(fields[1]->property("text").toString(), "42");
        fields[2]->forceActiveFocus();
        QVERIFY(!m_pad->isVisible());
        fields[0]->forceActiveFocus();
        QVERIFY(m_pad->isVisible() && key("q"));
        /* it was hidden for this one, and not for the other */
        m_keyboard->hide();
        fields[1]->forceActiveFocus();
        QVERIFY(m_pad->isVisible());
        fields[0]->forceActiveFocus();
        QVERIFY(m_pad->isVisible());
        /* it doesn't exist any more */
        const QSignalSpy hidden(m_keyboard, SIGNAL(shownChanged()));
        column->setParentItem(nullptr);
        QVERIFY(!m_pad->isVisible());
        QCOMPARE(hidden.size(), 1);
        m_keyboard->type("x");
    }

    void cleanupTestCase() { m_gui.stop(); }
};

int main(int argc, char *argv[]) {
    GuiFixture::prepareEnvironment();
    QGuiApplication app(argc, argv);
    GuiFixture::prepareApplication(app);
    TestKeyboard test;
    return run_test_part(test);
}
#include "testKeyboard.moc"
