/**
 * @file
 * @brief The user interface in a language that is written from right to left
 *
 * All of its pages are in testScreens.cpp, and the texts themselves in testShownText.cpp.
 */

#include <QClipboard>
#include <QQmlProperty>
#include <QQuickItemGrabResult>
#include <QSignalSpy>
#include <algorithm>
#include <map>

#include "core/bookmarks_store.h"
#include "core/open_requests.h"
#include "core/shown_text.h"
#include "core/translations.h"
#include "graphics/gui/keynavigator.h"
#include "graphics/gui/linkcontroller.h"
#include "graphics/gui/navigationstate.h"
#include "graphics/gui/navitpoimodel.h"
#include "graphics/gui/placecontroller.h"
#include "graphics/gui/searchcontroller.h"
#include "graphics/gui/tourcontroller.h"
#include "gui_fixture.h"
#include "indexed_package.h"
#include "lane_text.h"
#include "test_parts.h"
#include "text_order.h"

/** An invented street and an invented shop in Hebrew */
static const QString street = QString::fromUtf8("\u05e8\u05d7\u05d5\u05d1 \u05d4\u05e0\u05de\u05dc"),
                     shop = QString::fromUtf8("\u05e9\u05d5\u05e7 (Harbour)");

class TestRightToLeft : public QObject {
    Q_OBJECT

    GuiFixture m_gui;
    KeyNavigator *m_keys = nullptr;
    QQuickItem *m_layout = nullptr, *m_search = nullptr, *m_menu = nullptr, *m_field = nullptr;

    QString state() const { return m_layout->state(); }
    BookmarksStore &store() const { return m_gui.navit->getBookmarks(); }
    static QRectF rect(const QQuickItem *item) { return GuiFixture::rect(item); }
    QRectF window() const { return {QPointF(), m_gui.window->size()}; }

    /** At the two ends of the bar at the bottom */
    QQuickItem *searchButton() const {
        return m_gui.findItem("MapNavigationBar")->property("searchButton").value<QQuickItem *>();
    }
    QQuickItem *menuButton() const {
        return GuiFixture::findItems(m_gui.findItem("MapNavigationBar"), "QQuickMouseArea").value(1);
    }

    /** Use another language, like all of Navit would do it if there were a setting for that */
    void setLanguage(const char *language) {
        Translations::load(language, NAVIT_TEST_LOCALE_DIR);
        m_gui.engine->retranslate();
        QCoreApplication::processEvents();
    }
    /** Nothing has moved for a moment, and the taps aren't ignored any more */
    void settle() const {
        QList<QRectF> last;
        QElapsedTimer rests;
        const auto is_ready = [&] {
            m_gui.window->grabWindow();
            QList<QRectF> now;
            for (const char *type : {"SearchDrawer", "MenuDrawer", "MapNavigationBar", "PlaceSheet", "RoutePreview"}) {
                const QQuickItem *item = m_gui.findItem(type);
                now << (item->isVisible() ? rect(item) : QRectF());
            }
            if (now != last || m_gui.isSettling()) rests.start();
            last = now;
            return rests.elapsed() > 200;
        };
        QTRY_VERIFY(is_ready());
    }
    void key(Qt::Key key, int count = 1) {
        for (int i = 0; i < count; i++) {
            QTest::keyClick(m_gui.window, key);
            QCoreApplication::processEvents();
        }
    }
    void tap(const QPointF &place) const { QTest::mouseClick(m_gui.window, Qt::LeftButton, {}, place.toPoint()); }
    void type(const QString &text) const {
        for (const QChar c : text) QTest::sendKeyEvent(QTest::Click, m_gui.window, Qt::Key_unknown, c, {});
    }
    /** The row of a place in the lists of the search */
    QQuickItem *findRow(const QString &name) const {
        for (QQuickItem *row : GuiFixture::findItems(m_search, "PlaceRow")) {
            if (row->isVisible() && row->property("name").toString() == name) return row;
        }
        return nullptr;
    }
    static bool hasMarks(const QString &text) {
        return std::ranges::any_of(text, [](QChar c) { return c.category() == QChar::Other_Format; });
    }
    /** A picture of only this item, wherever it is on the screen. Null if there is nothing on it. */
    static QImage pictureOf(QQuickItem *item) {
        item->window()->grabWindow(); /* it isn't complete before it was drawn */
        const QSharedPointer<QQuickItemGrabResult> result = item->grabToImage();
        if (!result) return {};
        QSignalSpy ready(result.data(), &QQuickItemGrabResult::ready);
        for (int i = 0; i < 100 && ready.isEmpty(); i++) {
            item->window()->update();
            ready.wait(100);
        }
        const QImage ret = result->image().convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QImage empty(ret.size(), ret.format());
        empty.fill(Qt::transparent);
        return ret == empty ? QImage() : ret;
    }

   private slots:
    void initTestCase() {
        QVERIFY(Translations::load("ckb", NAVIT_TEST_LOCALE_DIR)); /* before the interface, like in main() */
        m_gui.start([this](QJsonObject &config) {
            m_gui.addRoads(config);
            config["on_screen_keyboard"] = "on";
            config["keyboard_layout"] = "hebrew";
            m_gui.addSearchWords();
        });
        if (QTest::currentTestFailed()) return;
        m_layout = m_gui.layout;
        m_keys = m_layout->findChild<KeyNavigator *>();
        m_search = m_gui.findItem("SearchDrawer");
        m_menu = m_gui.findItem("MenuDrawer");
        QVERIFY(m_keys && m_search && m_menu);
        m_field = GuiFixture::findItems(m_search, "TextField").value(0);
        QVERIFY(m_field);

        auto places = std::make_shared<MemoryPlaceIndex>();
        PlaceIndex::Row row;
        row.type = PlaceIndex::Type::Poi;
        row.tag = "shop=supermarket";
        row.names = {shop.toUtf8()};
        row.street = street.toUtf8();
        row.town = "Alphastadt";
        row.position = {.lat = 51.5002, .lng = 2.08};
        places->add(std::move(row));
        std::vector<Map> maps;
        const MapCollection now = m_gui.navit->getMaps();
        for (const Map &map : now.all()) maps.push_back(map);
        maps.push_back(IndexedPackage::of(places, {{{.lat = 51.4, .lng = 1.9}, {.lat = 51.6, .lng = 2.2}}}));
        m_gui.navit->setMaps(MapCollection(std::move(maps)));
        QTRY_VERIFY(m_search->findChild<SearchController *>()->results()->isAvailable());
    }

    void init() {
        QVERIFY(m_gui.setVehicle("Village"));
        QTRY_VERIFY(m_gui.navit->getVehicleState().valid);
        settle();
    }

    void cleanup() {
        setLanguage("ckb");
        QVERIFY(QMetaObject::invokeMethod(m_layout, "leavePlace"));
        QVERIFY(QMetaObject::invokeMethod(m_menu, "close"));
        QVERIFY(QMetaObject::invokeMethod(m_search, "close"));
        QVERIFY(QMetaObject::invokeMethod(m_search, "forgetAddress"));
        m_gui.navit->set_destination(nullptr, nullptr, 0);
        m_layout->setState("");
        m_keys->setUsed(false);
        QTRY_VERIFY(!m_search->isVisible() && !m_menu->isVisible());
        QTRY_COMPARE(m_gui.destinationCount(), 0);
        QVERIFY(QMetaObject::invokeMethod(m_gui.findItem("MapNavigationBar"), "setNormalState"));
        QCOMPARE(m_gui.warnings.join('\n'), "");
    }

    /** Each one opens at the side of its button, and a tap beside it closes it */
    void drawersChangeSides() {
        const auto *overlay = m_layout->findChild<QQuickItem *>("overlay");
        QVERIFY(overlay && searchButton() && menuButton());
        QVERIFY(rect(searchButton()).left() > window().center().x());
        QVERIFY(rect(menuButton()).right() < window().center().x());

        m_gui.click(searchButton());
        QTRY_COMPARE(state(), "searchDrawerOpen");
        QTRY_COMPARE(rect(m_search).right(), window().right());
        QVERIFY(rect(m_search).left() > 100);
        settle();
        tap({30, 200});
        QTRY_VERIFY(state().isEmpty() && !overlay->isVisible());
        QVERIFY(rect(m_search).left() >= window().right());
        settle();

        m_gui.click(menuButton());
        QTRY_COMPARE(state(), "menuDrawerOpen");
        QTRY_COMPARE(rect(m_menu).left(), 0);
        QVERIFY(rect(m_menu).right() < window().right() - 100);
        settle();
        tap({window().right() - 30, 200});
        QTRY_VERIFY(state().isEmpty() && !overlay->isVisible());
        QVERIFY(rect(m_menu).right() <= 0);
    }

    /** The vehicle is shown on the part of the map that isn't covered */
    void mapIsBesideTheDrawer() {
        const auto *map = m_layout->property("navit1").value<QObject *>();
        for (const auto &[name, drawer] : {std::pair("menuDrawerOpen", m_menu), {"searchDrawerOpen", m_search}}) {
            m_layout->setState(name);
            settle();
            const QRectF free = map->property("freeArea").toRectF();
            QVERIFY(free.width() > 100 && window().contains(free));
            QVERIFY(!free.intersects(rect(drawer).adjusted(1, 1, -1, -1)));
            m_layout->setState("");
            settle();
        }
    }

    /** Turning the knob goes on in the order in which somebody reads, and an arrow goes where it points to */
    void keysFollowTheReading() {
        key(Qt::Key_Return);
        QTRY_COMPARE(state(), "mapControlsVisible");
        QTRY_COMPARE(m_keys->current(), searchButton());
        settle();
        const auto x = [&] { return rect(m_keys->current()).center().x(); };
        const double first = x();
        /* to the button at the other end */
        for (int i = 0; i < 20 && m_keys->current() != menuButton(); i++) key(Qt::Key_Tab);
        QCOMPARE(m_keys->current(), menuButton());
        QVERIFY(x() < first);
        for (int i = 0; i < 20 && m_keys->current() != searchButton(); i++) key(Qt::Key_Right);
        QCOMPARE(x(), first);
        for (int i = 0; i < 20 && m_keys->current() != menuButton(); i++) key(Qt::Key_Left);
        QVERIFY(x() < first);
        /* the key to go back doesn't have a side */
        key(Qt::Key_Escape);
        QTRY_VERIFY(state().isEmpty());

        /* the keys on the screen are at the same places as on every other keyboard */
        key(Qt::Key_Search);
        QTRY_COMPARE(m_keys->current(), m_field);
        settle();
        key(Qt::Key_Return);
        QTRY_COMPARE(m_keys->current()->objectName(), "key");
        settle();
        const QQuickItem *letter = m_keys->current();
        const double begin = x();
        key(Qt::Key_Tab);
        QVERIFY(m_keys->current() != letter && x() > begin);
        key(Qt::Key_Left);
        QCOMPARE(m_keys->current(), letter);
    }

    /** Both scripts in one search, with the cursor where the next letter will be */
    void typesBothScripts() {
        m_layout->setState("searchDrawerOpen");
        settle();
        m_gui.click(m_field);
        QTRY_VERIFY(m_field->hasActiveFocus() && m_gui.findItem("KeyPad")->isVisible());
        settle();
        const auto cursor = [&] { return m_field->property("cursorRectangle").toRectF().x(); };
        const QString word = shop.section(' ', 0, 0);
        const double empty = cursor();
        QVERIFY(empty > m_field->width() / 2);
        type(word);
        QCOMPARE(m_field->property("text").toString(), word);
        const double after_hebrew = cursor();
        QVERIFY(after_hebrew < empty);
        type(" Har");
        QCOMPARE(m_field->property("text").toString(), word + " Har");
        type("b" + word);
        QCOMPARE(m_field->property("text").toString(), word + " Harb" + word);
        QVERIFY(cursor() < after_hebrew);
        QTest::keyClick(m_gui.window, Qt::Key_Backspace);
        QCOMPARE(m_field->property("text").toString(), word + " Harb" + word.chopped(1));

        /* the button that clears it is behind the text */
        QQuickItem *clear = m_gui.findButton("md-close.svg");
        QVERIFY(clear);
        QVERIFY(rect(clear).center().x() < rect(m_field).center().x());
        m_gui.click(clear);
        QCOMPARE(m_field->property("text").toString(), "");

        /* English words also begin at the right */
        type("Harb");
        QVERIFY(m_field->property("effectiveHorizontalAlignment").toInt() == Qt::AlignRight);
        QTRY_COMPARE(m_search->findChild<SearchController *>()->results()->searchedText(), "Harb");
        QTRY_VERIFY(findRow(shop));
    }

    /** What is shown has invisible marks. They must not get into a file, into the search or to other programs. */
    void savesNoMarks() {
        m_layout->setState("searchDrawerOpen");
        settle();
        auto *controller = m_search->findChild<SearchController *>();
        m_gui.click(m_field);
        QTRY_VERIFY(m_field->hasActiveFocus());
        type(shop.section(' ', 0, 0));
        QTRY_COMPARE(controller->results()->searchedText(), shop.section(' ', 0, 0));
        m_gui.clickSettled([&] { return findRow(shop); }, "row");
        const auto *place = m_layout->findChild<PlaceController *>();
        QTRY_VERIFY(!place->label().isEmpty());
        QVERIFY(place->label().contains(shop) && place->label().contains(street));
        QVERIFY(!hasMarks(place->label()));
        /* the line below the name has two directions */
        QVERIFY(hasMarks(place->where()) || hasMarks(place->kind()));

        m_gui.clickSettled([&] { return m_gui.findButton("Save"); }, "Save");
        QTRY_VERIFY(!store().favourites().isEmpty());
        m_gui.clickSettled([&] { return m_gui.findButton("More"); }, "More");
        QGuiApplication::clipboard()->clear();
        m_gui.clickSettled([&] { return m_gui.findButton("Copy coordinates"); }, "Copy");
        QTRY_VERIFY(!QGuiApplication::clipboard()->text().isEmpty());
        QVERIFY(!hasMarks(QGuiApplication::clipboard()->text()));
        m_gui.clickSettled([&] { return m_gui.findButton("Back"); }, "Back");
        m_gui.clickSettled([&] { return m_gui.findButton("Navigate"); }, "Navigate");
        QTRY_COMPARE(state(), "routeOverview");
        m_gui.clickSettled([&] { return m_gui.findButton("Start"); }, "Start");
        QTRY_VERIFY(store().destination());

        for (const SavedPlace &saved : store().favourites()) QVERIFY(!hasMarks(saved.label));
        for (const SavedPlace &saved : store().recents()) QVERIFY(!hasMarks(saved.label));
        const QString path = m_gui.dir.filePath("bookmarks.json");
        const auto saved = [&] {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
        };
        QTRY_VERIFY(saved().contains(street));
        QVERIFY(!hasMarks(saved()));
        /* JSON could also have them as escapes */
        QVERIFY(!saved().contains("\\u20", Qt::CaseInsensitive));
        store().removeFavourite(0);
        store().clearRecents();
    }

    /** The name of a street is read before its number. It is the same line as in every other language. */
    void numbersAreBehindTheStreet() {
        const auto shown = [](const QString &name, const QString &number) {
            Maneuver maneuver;
            maneuver.streetName = name;
            maneuver.streetNameSystematic = number;
            return NavigationReader::describe(maneuver, false);
        };
        for (const char *language : {"ckb", "he", "C"}) {
            setLanguage(language);
            for (const char *number : {"A7", "A7;B 2", "42"}) {
                const QString hebrew = shown(street, number), latin = shown("Harbour Road", number);
                QVERIFY2(place_of(hebrew, street) > place_of(hebrew, number), number);
                QVERIFY2(place_of(latin, "Harbour") < place_of(latin, number), number);
            }
            QVERIFY(hasMarks(shown("Harbour Road", "A7")) == (qstrcmp(language, "C") != 0));
            QCOMPARE(shown(street, ""), street);
        }
    }

    /** The list of the places nearby has the address in the same order as the card of a place */
    void addressesOfPlacesNearby() {
        const pcoord here = GuiFixture::place(51.5002, 2.08);
        auto *pois = m_search->findChild<SearchController *>()->pois();
        pois->searchCategories({"supermarket"}, {here.x, here.y});
        const auto text = [&](int row, int role) { return pois->data(pois->index(row), role).toString(); };
        const auto row_of_shop = [&] {
            for (int i = 0; i < pois->rowCount(); i++) {
                if (text(i, NavitPOIModel::NameRole) == shop) return i;
            }
            return -1;
        };
        QTRY_VERIFY(row_of_shop() >= 0);
        const int row = row_of_shop();
        const QString address = text(row, NavitPOIModel::DetailRole);
        QCOMPARE(address, ShownText::address({"Near " + street, "Alphastadt"}));
        QVERIFY(hasMarks(address));
        QVERIFY(place_of(address, street) > place_of(address, "Alphastadt"));
        const QString label = text(row, NavitPOIModel::LabelRole);
        QVERIFY(label.contains(street) && !hasMarks(label));
    }

    /** A list puts its rows at the left edge, and they leave a space for the mark of the list */
    void filesBeginAtTheRight() {
        const QString path = m_gui.dir.filePath("places.gpx");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(
            "<gpx version='1.1' creator='test' xmlns='http://www.topografix.com/GPX/1/1'>"
            "<wpt lat='51.49' lon='2.05'><name>Old Oak</name></wpt></gpx>");
        file.close();
        QVERIFY(m_gui.navit->getOpenRequests().add(path));
        QTRY_COMPARE(state(), "tourOpen");
        QQuickItem *list = m_layout->findChild<QQuickItem *>("tourList");
        QVERIFY(list);
        const auto button = [&]() -> const QQuickItem * {
            for (const QQuickItem *text : GuiFixture::findItems(list, "QQuickText")) {
                const QQuickItem *row = text;
                while (row && !row->property("chosen").isValid()) row = row->parentItem();
                if (row && row->isVisible()) return row;
            }
            return nullptr;
        };
        QTRY_VERIFY(button());
        QTRY_COMPARE(rect(button()).right(), rect(list).right());
        QVERIFY(rect(button()).left() > rect(list).left() + 1);
        setLanguage("C");
        QTRY_COMPARE(rect(button()).left(), rect(list).left());
        QVERIFY(rect(button()).right() < rect(list).right() - 1);
        setLanguage("ckb");
        m_layout->findChild<TourController *>()->close();
        QTRY_VERIFY(state().isEmpty());
    }

    /** Signs, lanes and arrows are about the road. A mirrored one would send the driver to the wrong side. */
    void roadIsNotMirrored() {
        QVERIFY(QMetaObject::invokeMethod(m_gui.findItem("MapNavigationBar"), "setNavigationState"));
        const auto set = [&](const char *type, const char *name, const QVariant &value) {
            QVERIFY2(QQmlProperty::write(m_gui.findItem(type), name, value), name);
        };
        set("Instructions", "distance", "600 m");
        set("Instructions", "street", "Harbour Street");
        const Signpost sign{
            .exit = "33",
            .roads = {{"A4232", RoadClass::Trunk}},
            .places = {"Cardiff West", "Barry"},
            .road = RoadClass::Motorway,
            .country = 826};
        const Lanes lanes = LaneText::lanes("*sl|?sl|T|R");
        set("JunctionInfo", "sign", NavigationState::describe(sign, true));
        set("JunctionInfo", "hasLanes", true);
        set("JunctionInfo", "lanesLeft", 1);
        set("JunctionInfo", "lanesRight", 0);
        set("JunctionInfo", "lanes", NavigationState::describe(lanes, visible_lanes(lanes, NavigationState::maxLanes)));
        for (const char *name : {"image", "distance"}) set("AlertSign", name, *name == 'i' ? "bend-left" : "150 m");
        set("AlertSign", "visible", true);

        const auto pictures = [&] {
            std::map<QString, QImage> ret;
            for (const char *type : {"LaneBar", "RoadSign", "AlertSign"}) {
                QQuickItem *item = m_gui.findItem(type);
                if (item && item->isVisible()) ret[type] = pictureOf(item);
            }
            return ret;
        };
        for (const char *arrow :
             {"nav_left_2_bk.svg", "nav_exit_right_bk.svg", "nav_roundabout_l3_bk.svg", "nav_roundabout_r6_bk.svg"}) {
            const QString path = QString(NAVIT_TEST_ICONS_DIR "/") + arrow;
            QVERIFY2(QFile::exists(path), arrow);
            set("Instructions", "icon", QUrl::fromLocalFile(path));
            QQuickItem *icon = GuiFixture::findItems(m_gui.findItem("Instructions"), "Icon").value(0);
            QVERIFY(icon);
            const QImage mirrored = pictureOf(icon);
            setLanguage("C");
            const QImage usual = pictureOf(icon);
            setLanguage("ckb");
            QVERIFY(!usual.isNull());
            QVERIFY2(mirrored == usual, arrow);
        }
        const auto mirrored = pictures();
        QCOMPARE(mirrored.size(), 3);
        setLanguage("C");
        const auto usual = pictures();
        QCOMPARE(usual.size(), 3);
        for (const auto &[type, picture] : usual) {
            QVERIFY2(!picture.isNull(), qPrintable(type));
            QCOMPARE(mirrored.at(type).size(), picture.size());
            QVERIFY2(mirrored.at(type) == picture, qPrintable(type));
        }
        set("AlertSign", "visible", false);
        set("JunctionInfo", "sign", QVariantMap());
        set("JunctionInfo", "lanes", QVariantList());
        set("JunctionInfo", "hasLanes", false);
    }

    /** Only the arrows that point along the text are turned */
    void iconsFollowTheReading() {
        QQmlComponent component(m_gui.engine.get());
        component.setData("import NavitGUI\nIcon { width: 40; height: 40; color: \"black\" }", QUrl());
        const std::unique_ptr<QObject> object(component.create());
        auto *icon = qobject_cast<QQuickItem *>(object.get());
        QVERIFY2(icon, qPrintable(component.errorString()));
        icon->setParentItem(m_layout);
        for (const auto &[name, is_turned] :
             {std::pair("md-arrow-back", true),
              {"ios-arrow-forward", true},
              {"md-volume-high", false},
              {"md-search", false}}) {
            icon->setProperty("source", QUrl(QString("qrc:/NavitGUI/assets/ionicons/%1.svg").arg(name)));
            setLanguage("C");
            const QImage usual = pictureOf(icon);
            setLanguage("ckb");
            const QImage now = pictureOf(icon);
            QVERIFY2(!usual.isNull() && usual.size() == now.size(), name);
            QCOMPARE(now == usual, !is_turned);
            if (is_turned) {
                /* the edges are rounded another way */
                const auto weight = [](const QImage &picture) {
                    double sum = 0, moment = 0;
                    for (int y = 0; y < picture.height(); y++) {
                        for (int x = 0; x < picture.width(); x++) {
                            sum += picture.pixelColor(x, y).alphaF();
                            moment += picture.pixelColor(x, y).alphaF() * (x + 0.5);
                        }
                    }
                    return moment / sum;
                };
                QVERIFY(std::abs(weight(usual) + weight(now) - usual.width()) < 1);
            }
        }
        icon->setParentItem(nullptr);
    }

    /** Nobody has to start Navit again, and everything is where it was afterwards */
    void languageChanges() {
        const auto places = [&] {
            settle();
            return QList<QRectF>{
                rect(m_gui.findItem("MapNavigationBar")), rect(searchButton()), rect(m_gui.findItem("SpeedGauge")),
                rect(m_menu)};
        };
        const QList<QRectF> before = places();
        setLanguage("C");
        QVERIFY(!m_gui.engine->singletonInstance<QObject *>("NavitGUI", "Theme")->property("mirrored").toBool());
        const QList<QRectF> usual = places();
        QVERIFY(usual[1].right() < window().center().x());
        QVERIFY(usual[3].left() >= window().right());
        for (int i = 0; i < 4; i++) QVERIFY(std::abs(before[i].left() + usual[i].right() - window().right()) < 1);
        setLanguage("he");
        QCOMPARE(places(), before);
        setLanguage("ar");
        QCOMPARE(places(), before);

        /* with a drawer that is open */
        m_layout->setState("searchDrawerOpen");
        settle();
        QCOMPARE(rect(m_search).right(), window().right());
        setLanguage("de");
        settle();
        QCOMPARE(rect(m_search).left(), 0);
        QVERIFY(m_field->property("effectiveHorizontalAlignment").toInt() == Qt::AlignLeft);
    }

    void cleanupTestCase() { m_gui.stop(); }
};

int main(int argc, char **argv) {
    GuiFixture::prepareEnvironment();
    QGuiApplication app(argc, argv);
    GuiFixture::prepareApplication(app);
    TestRightToLeft test;
    return run_test_part(test);
}

#include "testRightToLeft.moc"
